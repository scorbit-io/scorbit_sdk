/*
 * Scorbit SDK
 *
 * (c) 2025 Spinner Systems, Inc. (DBA Scorbit), scorbit.io, All Rights Reserved
 *
 * MIT License
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */

#include "app_bundle.h"

#include <logger/logger.h>

#include <boost/filesystem.hpp>
#include <boost/predef.h>
#include <fmt/format.h>
#include <fstream>
#include <iterator>
#include <memory>
#include <type_traits>

#if !BOOST_OS_WINDOWS
#    include <cerrno>
#    include <cstring>
#    include <fcntl.h>
#    include <sys/file.h>
#    include <unistd.h>
#endif

#if BOOST_OS_MACOS
#    include <CoreFoundation/CoreFoundation.h>
#    include <Security/Security.h>
#    include <cstdio> // renamex_np
#    include <sys/attr.h>
#    include <sys/mount.h>
#endif

namespace fs = boost::filesystem;

namespace scorbit {
namespace detail {

namespace {

constexpr auto SELF_UPDATE_DIR = ".scorbit-selfupdate";
constexpr auto LOCK_FILE = "lock";
constexpr auto KEPT_MARKER = "original-kept";
constexpr auto REQUIREMENT_FILE = "requirement";

bool isBundleName(const fs::path &name)
{
    return name.extension() == ".app" && name.stem() != "";
}

#if BOOST_OS_MACOS
template<typename T>
struct CfRelease {
    void operator()(T ref) const
    {
        if (ref) {
            CFRelease(ref);
        }
    }
};
template<typename T>
using CfPtr = std::unique_ptr<std::remove_pointer_t<T>, CfRelease<T>>;

std::string osStatusMessage(OSStatus status)
{
    CfPtr<CFStringRef> text {SecCopyErrorMessageString(status, nullptr)};
    char buffer[256] = {};
    if (text && CFStringGetCString(text.get(), buffer, sizeof buffer, kCFStringEncodingUTF8)) {
        return fmt::format("{} ({})", buffer, status);
    }
    return fmt::format("OSStatus {}", status);
}
#endif

} // namespace

std::optional<fs::path> enclosingAppBundle(const fs::path &binary)
{
    const auto macos = binary.parent_path();
    const auto contents = macos.parent_path();
    const auto bundle = contents.parent_path();
    if (macos.filename() == "MacOS" && contents.filename() == "Contents"
        && isBundleName(bundle.filename())) {
        return bundle;
    }
    return std::nullopt;
}

bool isInsideAppBundle(const fs::path &path)
{
    fs::path previous;
    for (auto p = path.parent_path(); !p.empty() && p != p.parent_path(); p = p.parent_path()) {
        if (isBundleName(p.filename()) && previous.filename() == "Contents") {
            return true;
        }
        previous = p;
    }
    return false;
}

fs::path selfUpdateDir(const fs::path &bundle)
{
    return bundle.parent_path() / SELF_UPDATE_DIR;
}

#if BOOST_OS_WINDOWS

SelfUpdateLock::SelfUpdateLock(int fd)
    : m_fd {fd}
{
}

SelfUpdateLock::~SelfUpdateLock() = default;

std::unique_ptr<SelfUpdateLock> SelfUpdateLock::acquire(const fs::path &, std::string &error)
{
    error = "a bundle self-update isn't supported on this platform";
    return nullptr;
}

bool selfUpdateInProgress(const fs::path &)
{
    return false;
}

void removeStaleSelfUpdateDir(const fs::path &)
{
}

bool markSelfUpdateDirKept(const fs::path &, const std::string &)
{
    return false;
}

std::string keptRequirement(const fs::path &)
{
    return {};
}

bool clearSelfUpdateDirKept(const fs::path &)
{
    return true;
}

bool isSelfUpdateDirKept(const fs::path &)
{
    return false;
}

#else

SelfUpdateLock::SelfUpdateLock(int fd)
    : m_fd {fd}
{
}

SelfUpdateLock::~SelfUpdateLock()
{
    ::close(m_fd); // drops the flock
}

std::unique_ptr<SelfUpdateLock> SelfUpdateLock::acquire(const fs::path &dir, std::string &error)
{
    boost::system::error_code ec;
    fs::create_directories(dir, ec);
    if (ec) {
        error = fmt::format("can't create {}: {}", dir.string(), ec.message());
        return nullptr;
    }
    const auto lockPath = dir / LOCK_FILE;
    const int fd = ::open(lockPath.c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0644);
    if (fd < 0) {
        error = fmt::format("can't open {}: {}", lockPath.string(), std::strerror(errno));
        return nullptr;
    }
    if (::flock(fd, LOCK_EX | LOCK_NB) != 0) {
        const int err = errno;
        ::close(fd);
        error = err == EWOULDBLOCK
                      ? std::string {"another live process is updating this bundle"}
                      : fmt::format("can't lock {}: {}", lockPath.string(), std::strerror(err));
        return nullptr;
    }
    return std::unique_ptr<SelfUpdateLock>(new SelfUpdateLock(fd));
}

bool selfUpdateInProgress(const fs::path &executable)
{
    const auto bundle = enclosingAppBundle(executable);
    if (!bundle) {
        return false;
    }
    const auto lockPath = selfUpdateDir(*bundle) / LOCK_FILE;
    const int fd = ::open(lockPath.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return false;
    }
    const bool held = ::flock(fd, LOCK_SH | LOCK_NB) != 0 && errno == EWOULDBLOCK;
    ::close(fd); // releases the shared lock if it was taken
    return held;
}

void removeStaleSelfUpdateDir(const fs::path &bundle)
{
    const auto dir = selfUpdateDir(bundle);
    boost::system::error_code ec;
    if (!fs::exists(dir, ec)) {
        return;
    }
    std::string error;
    const auto lock = SelfUpdateLock::acquire(dir, error);
    if (!lock) {
        DBG("Updater: self-update directory kept: {}", error);
        return;
    }
    // Checked under the lock, so a marker its owner wrote before it exited is always seen
    if (isSelfUpdateDirKept(bundle)) {
        ERR("Updater: {} is kept after a self-update swap that wasn't confirmed: the bundle at {} "
            "is what is installed, {} holds the other one; updates stay blocked until the "
            "directory is removed",
            dir.string(), bundle.string(), (dir / "new").string());
        return;
    }
    fs::remove_all(dir, ec);
    if (ec) {
        WRN("Updater: can't remove the self-update directory {}: {}", dir.string(), ec.message());
    } else {
        INF("Updater: removed the self-update directory {}", dir.string());
    }
}

bool markSelfUpdateDirKept(const fs::path &bundle, const std::string &requirement)
{
    const auto dir = selfUpdateDir(bundle);
    {
        std::ofstream file((dir / REQUIREMENT_FILE).string());
        file << requirement;
        if (!file) {
            return false;
        }
    }
    std::ofstream marker((dir / KEPT_MARKER).string());
    marker << fmt::format("A self-update swap was under way. The bundle at {} is what is "
                          "installed; {} holds the other one, which may not have been checked.\n",
                          bundle.string(), (dir / "new").string());
    return static_cast<bool>(marker);
}

std::string keptRequirement(const fs::path &bundle)
{
    std::ifstream file((selfUpdateDir(bundle) / REQUIREMENT_FILE).string());
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

bool clearSelfUpdateDirKept(const fs::path &bundle)
{
    boost::system::error_code ec;
    fs::remove(selfUpdateDir(bundle) / KEPT_MARKER, ec);
    return !ec;
}

bool isSelfUpdateDirKept(const fs::path &bundle)
{
    boost::system::error_code ec;
    return fs::exists(selfUpdateDir(bundle) / KEPT_MARKER, ec);
}

#endif

#if BOOST_OS_MACOS

namespace {

bool checkSignature(const fs::path &bundle, SecRequirementRef requirement, std::string &error)
{
    const auto &native = bundle.string();
    CfPtr<CFURLRef> url {CFURLCreateFromFileSystemRepresentation(
            kCFAllocatorDefault, reinterpret_cast<const UInt8 *>(native.data()),
            static_cast<CFIndex>(native.size()), true)};
    if (!url) {
        error = fmt::format("bad bundle path: {}", native);
        return false;
    }

    SecStaticCodeRef codeRef = nullptr;
    if (const auto st = SecStaticCodeCreateWithPath(url.get(), kSecCSDefaultFlags, &codeRef);
        st != errSecSuccess) {
        error = fmt::format("can't read {}'s code: {}", native, osStatusMessage(st));
        return false;
    }
    CfPtr<SecStaticCodeRef> code {codeRef};

    const auto flags = kSecCSStrictValidate | kSecCSCheckAllArchitectures | kSecCSCheckNestedCode;
    if (const auto st = SecStaticCodeCheckValidity(code.get(), flags, requirement);
        st != errSecSuccess) {
        error = fmt::format("{} fails its signature check: {}", native, osStatusMessage(st));
        return false;
    }
    return true;
}

} // namespace

std::string runningCodeRequirement(std::string &error)
{
    SecCodeRef selfRef = nullptr;
    if (const auto st = SecCodeCopySelf(kSecCSDefaultFlags, &selfRef); st != errSecSuccess) {
        error = fmt::format("can't read the running program's code: {}", osStatusMessage(st));
        return {};
    }
    CfPtr<SecCodeRef> self {selfRef};

    SecRequirementRef requirementRef = nullptr;
    if (const auto st =
                SecCodeCopyDesignatedRequirement(self.get(), kSecCSDefaultFlags, &requirementRef);
        st != errSecSuccess) {
        // An unsigned running program has none: it accepts no bundle
        error = fmt::format("the running program has no designated requirement: {}",
                            osStatusMessage(st));
        return {};
    }
    CfPtr<SecRequirementRef> requirement {requirementRef};

    CFStringRef textRef = nullptr;
    if (const auto st = SecRequirementCopyString(requirement.get(), kSecCSDefaultFlags, &textRef);
        st != errSecSuccess) {
        error = fmt::format("can't read the running program's requirement: {}",
                            osStatusMessage(st));
        return {};
    }
    CfPtr<CFStringRef> text {textRef};
    const auto length =
            CFStringGetMaximumSizeForEncoding(CFStringGetLength(text.get()), kCFStringEncodingUTF8)
            + 1;
    std::string out(static_cast<std::size_t>(length), '\0');
    if (!CFStringGetCString(text.get(), out.data(), length, kCFStringEncodingUTF8)) {
        error = "can't convert the running program's requirement";
        return {};
    }
    out.resize(std::strlen(out.c_str()));
    return out;
}

BundleCheck requirementCheck(const std::string &requirement, std::string &error)
{
    CfPtr<CFStringRef> text {CFStringCreateWithBytes(
            kCFAllocatorDefault, reinterpret_cast<const UInt8 *>(requirement.data()),
            static_cast<CFIndex>(requirement.size()), kCFStringEncodingUTF8, false)};
    SecRequirementRef requirementRef = nullptr;
    if (const auto st = text ? SecRequirementCreateWithString(text.get(), kSecCSDefaultFlags,
                                                              &requirementRef)
                             : errSecParam;
        st != errSecSuccess) {
        error = fmt::format("can't read the requirement \"{}\": {}", requirement,
                            osStatusMessage(st));
        return nullptr;
    }
    std::shared_ptr<std::remove_pointer_t<SecRequirementRef>> shared {
            requirementRef, CfRelease<SecRequirementRef> {}};
    return [shared](const fs::path &bundle, std::string &e) {
        return checkSignature(bundle, shared.get(), e);
    };
}

BundleCheck runningCodeCheck(std::string &error)
{
    const auto requirement = runningCodeRequirement(error);
    return requirement.empty() ? nullptr : requirementCheck(requirement, error);
}

SwapRefusal swapRefusal(const fs::path &bundle, std::string &why)
{
    // Gatekeeper runs a quarantined app from a read-only copy; swapping that changes nothing
    if (bundle.string().find("/AppTranslocation/") != std::string::npos) {
        why = fmt::format("{} runs from a translocated copy", bundle.string());
        return SwapRefusal::Translocated;
    }
    // "A.app" relative to the current directory has an empty parent, which access() rejects
    const auto dir = bundle.has_parent_path() ? bundle.parent_path() : fs::path {"."};
    if (::access(dir.c_str(), W_OK) != 0) {
        why = fmt::format("can't write in {}: {}", dir.string(), std::strerror(errno));
        return SwapRefusal::FolderNotWritable;
    }
    struct statfs volume {
    };
    if (::statfs(dir.c_str(), &volume) != 0) {
        why = fmt::format("can't read {}'s volume: {}", dir.string(), std::strerror(errno));
        return SwapRefusal::VolumeUnreadable;
    }
    struct {
        u_int32_t length;
        vol_capabilities_attr_t caps;
    } __attribute__((aligned(4), packed)) attrs {};
    attrlist request {};
    request.bitmapcount = ATTR_BIT_MAP_COUNT;
    request.volattr = ATTR_VOL_INFO | ATTR_VOL_CAPABILITIES;
    if (::getattrlist(volume.f_mntonname, &request, &attrs, sizeof attrs, 0) != 0) {
        why = fmt::format("can't read the capabilities of {}: {}", volume.f_mntonname,
                          std::strerror(errno));
        return SwapRefusal::VolumeUnreadable;
    }
    const auto i = VOL_CAPABILITIES_INTERFACES;
    if (!(attrs.caps.valid[i] & attrs.caps.capabilities[i] & VOL_CAP_INT_RENAME_SWAP)) {
        why = fmt::format("the volume {} ({}) can't swap two names in one step", volume.f_mntonname,
                          volume.f_fstypename);
        return SwapRefusal::VolumeCantSwap;
    }
    return SwapRefusal::None;
}

bool canSwapInPlace(const fs::path &bundle, std::string &why)
{
    return swapRefusal(bundle, why) == SwapRefusal::None;
}

int selfUpdateRefusal(const fs::path &executable)
{
    // Only a relative path reads the current directory: its bundle name may come from there
    const auto bundle =
            enclosingAppBundle(executable.is_absolute() ? executable : fs::absolute(executable));
    std::string why;
    return static_cast<int>(bundle ? swapRefusal(*bundle, why) : SwapRefusal::None);
}

SwapResult swapAppBundle(const fs::path &target, const fs::path &candidate,
                         const BundleCheck &check, std::string &error,
                         const std::function<bool(std::string &)> &beforeSwap)
{
    if (!check(candidate, error)) {
        return SwapResult::NotSwapped;
    }
    if (beforeSwap && !beforeSwap(error)) {
        return SwapResult::NotSwapped;
    }
    if (::renamex_np(candidate.c_str(), target.c_str(), RENAME_SWAP) != 0) {
        error = fmt::format("can't swap {} in: {}", target.string(), std::strerror(errno));
        return SwapResult::NotSwapped;
    }
    std::string afterError;
    if (check(target, afterError)) {
        return SwapResult::Swapped;
    }
    error = fmt::format("the swapped-in bundle fails its check: {}", afterError);
    if (::renamex_np(candidate.c_str(), target.c_str(), RENAME_SWAP) != 0) {
        error += fmt::format("; swapping the original back failed too: {}", std::strerror(errno));
        return SwapResult::OriginalStranded;
    }
    return SwapResult::NotSwapped;
}

#else

std::string runningCodeRequirement(std::string &error)
{
    error = "bundle signatures are only checked on macOS";
    return {};
}

BundleCheck requirementCheck(const std::string &, std::string &error)
{
    error = "bundle signatures are only checked on macOS";
    return nullptr;
}

BundleCheck runningCodeCheck(std::string &error)
{
    error = "bundle signatures are only checked on macOS";
    return nullptr;
}

int selfUpdateRefusal(const fs::path &)
{
    return static_cast<int>(SwapRefusal::None);
}

SwapRefusal swapRefusal(const fs::path &, std::string &why)
{
    why = "a bundle swap is only supported on macOS";
    return SwapRefusal::NotMacOS;
}

bool canSwapInPlace(const fs::path &bundle, std::string &why)
{
    return swapRefusal(bundle, why) == SwapRefusal::None;
}

SwapResult swapAppBundle(const fs::path &, const fs::path &, const BundleCheck &,
                         std::string &error, const std::function<bool(std::string &)> &)
{
    error = "a bundle swap is only supported on macOS";
    return SwapResult::NotSwapped;
}

#endif

} // namespace detail
} // namespace scorbit

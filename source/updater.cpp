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

#include "updater.h"
#include "identifiers.h"
#include <logger/logger.h>
#include "utils/archiver.h"
#include "utils/binary_installer.h"
#include "utils/app_bundle.h"
#include <platform_id.h>
#include <utils/fs_read_write.h>
#include <scorbit_sdk/version.h>

#include <fmt/chrono.h>
#include <nlohmann/json.hpp>
#include <boost/dll/runtime_symbol_info.hpp>
#include <boost/predef.h>
#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <regex>

#if !BOOST_OS_WINDOWS
#    include <pwd.h>
#    include <unistd.h>
#endif

#ifndef SCORBIT_SDK_PRODUCTION_KEY_HASH
#    define SCORBIT_SDK_PRODUCTION_KEY_HASH "unknown1"
#endif

#ifndef SCORBIT_SDK_THIS_KEY_HASH
#    define SCORBIT_SDK_THIS_KEY_HASH "unknown2"
#endif

namespace {

constexpr auto UPDATE_DIR = "scorbit_update";
constexpr auto SCORBITD_PATTERN = R"(^scorbitd(\.exe)?$)";
constexpr auto SDK_LIBRARY_PATTERN = R"(^(lib)?scorbit_sdk\.(so(\.\d+)*|(\d+\.)*dylib|dll)$)";
constexpr auto SDK_URL_PATTERN = R"(^.*scorbit_sdk-((\d+\.?)+)-(\w+)\.(tar\.gz|tgz)$)";
constexpr auto SCORBITD_NAME_PATTERN = R"(^scorbitd-((\d+\.?)+)-(\w+)\.(tar\.gz|tgz)$)";

namespace fs = boost::filesystem;
using namespace scorbit;
using namespace detail;

// Call right after the failed remount, while errno still says why
void warnRemountFailed(const std::string &mountPoint)
{
    const int err = errno;
    WRN("Updater: failed to remount read-only: {}, {} (errno {})", mountPoint, std::strerror(err),
        err);
}

// Finds a file in @p dir itself, not a symlink, which could lead anywhere, even to the binary
// being replaced
fs::path findFile(const fs::path &dir, const std::regex &pattern)
{
    for (const auto &entry : fs::recursive_directory_iterator(dir)) {
        if (fs::is_regular_file(entry.symlink_status())
            && std::regex_search(entry.path().filename().string(), pattern)) {
            return entry.path().string();
        }
    }

    return {};
}

std::string homeDir()
{
#if BOOST_OS_WINDOWS
    const char *home = std::getenv("USERPROFILE");
#else
    const char *home = std::getenv("HOME");
#endif
    if (home && *home) {
        return home;
    }
#if !BOOST_OS_WINDOWS
    // A service may start without HOME
    passwd pw {};
    passwd *found = nullptr;
    std::vector<char> buf(16384);
    if (::getpwuid_r(::getuid(), &pw, buf.data(), buf.size(), &found) == 0 && found
        && found->pw_dir) {
        return found->pw_dir;
    }
#endif
    return {};
}

} // namespace

namespace scorbit {
namespace detail {

std::string withoutHome(std::string_view text, std::string_view home)
{
    while (home.size() > 1 && (home.back() == '/' || home.back() == '\\')) {
        home.remove_suffix(1);
    }
    std::string out {text};
    if (home.size() < 2) {
        return out;
    }
    // Only a whole path from its start, set off the way a message sets off a path: "/Users/al"
    // leaves "/Users/alice", "/Users/al+x" and "/Volumes/B(old)/Users/al" alone
    const auto opens = [](char c) {
        return std::isspace(static_cast<unsigned char>(c)) || c == '\'' || c == '"' || c == '`'
            || c == '(' || c == '[' || c == '<' || c == '=' || c == ',';
    };
    const auto closes = [](char c) {
        return std::isspace(static_cast<unsigned char>(c)) || c == '/' || c == '\\' || c == ':'
            || c == '\'' || c == '"' || c == '`' || c == ')' || c == ']' || c == '>' || c == ','
            || c == ';';
    };
    const auto isWholePath = [&](std::size_t pos) {
        const auto end = pos + home.size();
        return (pos == 0 || opens(out[pos - 1])) && (end == out.size() || closes(out[end]));
    };
    for (auto pos = out.find(home); pos != std::string::npos; pos = out.find(home, pos)) {
        if (isWholePath(pos)) {
            out.replace(pos, home.size(), "~");
            pos += 1;
        } else {
            pos += home.size();
        }
    }
    return out;
}

std::string withoutHome(std::string_view text)
{
    const auto home = homeDir();
    std::string out {text};
    if (home.empty()) {
        return out;
    }
    // Reasons may hold resolved paths: a symlinked home must not leave its target's name behind
    boost::system::error_code ec;
    const auto resolved = fs::canonical(home, ec).string();
    if (!ec && resolved != home) {
        out = withoutHome(out, resolved);
    }
    return withoutHome(out, home);
}

Updater::Updater(NetBase &net, bool useEncryptedKey, const std::string &scorbitdVersion,
                 const std::string &scorbitdPlatformId)
    : m_net {net}
    , m_useEncryptedKey {useEncryptedKey}
    , m_scorbitdVersion {scorbitdVersion}
    , m_scorbitdPlatformId {scorbitdPlatformId}
{
}

fs::path Updater::getSdkLibraryPath() const
{
    // Get the current library path, but if it's symlink, follow it to find the real path
    return fs::canonical(boost::dll::this_line_location());
}

fs::path Updater::getProcessExecutablePath() const
{
    // Get the current process binary path, but if it's symlink, follow it to find the real path
    return fs::canonical(boost::dll::program_location());
}

utils::MakeWritableResult Updater::makeWritable(const fs::path &dir) const
{
    return utils::fsMakeWritable(dir.native());
}

bool Updater::remountReadOnly(const std::string &mountPoint) const
{
    return utils::fsRemountReadOnly(mountPoint);
}

std::string Updater::runningRequirement(std::string &error) const
{
    return runningCodeRequirement(error);
}

BundleCheck Updater::checkAgainst(const std::string &requirement, std::string &error) const
{
    return requirementCheck(requirement, error);
}

// A swap cut short (a crash, a logout) leaves the directory kept although both bundles may be
// fine. If the bundle in place passes against the requirement recorded before the swap, the
// install is sound: clear the marker so the directory goes as stale and updates resume.
void Updater::healKeptSelfUpdateDir(const fs::path &bundle) const
{
    if (!isSelfUpdateDirKept(bundle)) {
        return;
    }
    const auto dir = selfUpdateDir(bundle);
    std::string error;
    const auto lock = SelfUpdateLock::acquire(dir, error);
    if (!lock) {
        DBG("Updater: kept self-update directory not checked: {}", error);
        return;
    }
    const auto requirement = keptRequirement(bundle);
    const auto check = requirement.empty() ? BundleCheck {} : checkAgainst(requirement, error);
    if (requirement.empty()) {
        error = "no requirement was recorded";
    }
    if (!check || !check(bundle, error)) {
        ERR("Updater: updates stay blocked: the bundle at {} fails its check after a self-update "
            "swap that wasn't confirmed ({}); {} holds the other one",
            bundle.string(), error, (dir / "new").string());
        return;
    }
    if (!clearSelfUpdateDirKept(bundle)) {
        ERR("Updater: can't clear the marker in {}", dir.string());
        return;
    }
    WRN("Updater: the bundle at {} passes its check after an interrupted self-update; clearing {}",
        bundle.string(), dir.string());
}

void Updater::checkNewVersionAndUpdate(const nlohmann::json &json,
                                       std::shared_ptr<EventManager> eventManager,
                                       const RecheckCallback &recheck)
{
    if (m_updateInProgress) {
        if (recheck) {
            recheck(RecheckResult::Failed, "update in progress");
        }
        return;
    }

    m_updateInProgress = true;
    // Cleared on a throw too, or no later release track reply would update
    std::shared_ptr<void> done(nullptr, [this](void *) { m_updateInProgress = false; });
    m_feedback.clear();

    std::string logs;
    bool success = false;
    // A recheck is asked for on purpose: it tries a version that failed before, too
    const bool deliberate = static_cast<bool>(recheck);

    // Check for SDK update
    if (const auto it = json.find(JKEY_TRACK_SDK); it != json.end() && it->is_object()) {
        const auto urlInfo = parseUrls(*it);
        const BinaryInfo binaryInfo {getSdkLibraryPath(), std::regex {SDK_LIBRARY_PATTERN}};

        if (isInstalledThisSession(urlInfo.version, m_sdkInstalledVersion)) {
            DBG("Updater: SDK {} is installed, waiting for a restart", urlInfo.version);
        } else if (!deliberate && isHeldBack(m_sdkFailedVersion, urlInfo.version)) {
            DBG("Updater: SDK {} could not be installed, not trying it again yet", urlInfo.version);
        } else if (canUpdateSdk(urlInfo, binaryInfo)) {
            if (const auto why = whyCantInstall(binaryInfo); !why.empty()) {
                noteRefusal(urlInfo.version, why, m_sdkRefusal, "SDK", deliberate);
            } else {
                m_sdkRefusal.clear();
                INF("Updater: trying to update SDK to version: {}", urlInfo.version);
                const auto outcome = downloadAndupdateTgz(urlInfo, binaryInfo);
                success = outcome == Outcome::Updated;
                if (success) {
                    m_sdkInstalledVersion = urlInfo.version;
                }
                rememberFailure(outcome, urlInfo.version, m_sdkFailedVersion, "SDK");
            }
        }

        if (!m_feedback.empty() || success) {
            const auto timestamp = std::chrono::system_clock::now();
            logs.append(fmt::format("----- SDK ----- {:%Y-%m-%d %H:%M:%S}\n\n{}", timestamp,
                                    m_feedback));
        }
    }

    m_feedback.clear();

    // Check for Scorbitd update
    if (const auto it = json.find(JKEY_TRACK_SCORBITD); it != json.end() && it->is_object()) {
        const auto urlInfo = parseUrls(*it);
        const BinaryInfo binaryInfo {getProcessExecutablePath(), std::regex {SCORBITD_PATTERN}};

        // The swap a previous process made, or one a crash or a removal cut short. Once only: a
        // swap this process makes later must keep its directory until it exits.
        if (!m_staleSelfUpdateChecked) {
            m_staleSelfUpdateChecked = true;
            if (const auto bundle = enclosingAppBundle(binaryInfo.path)) {
                healKeptSelfUpdateDir(*bundle);
                removeStaleSelfUpdateDir(*bundle);
            }
        }
        const auto idIt = json.find("id");
        const auto track = idIt == json.end() ? std::string {"?"}
                         : idIt->is_string()  ? idIt->get<std::string>()
                                              : idIt->dump();
        const auto detail = fmt::format("track {} running {} offers {}", track, m_scorbitdVersion,
                                        urlInfo.version);

        if (isInstalledThisSession(urlInfo.version, m_scorbitdInstalledVersion)) {
            DBG("Updater: scorbitd {} is installed, waiting for a restart", urlInfo.version);
            if (recheck) {
                recheck(RecheckResult::Updating, detail);
            }
        } else if (!deliberate && isHeldBack(m_scorbitdFailedVersion, urlInfo.version)) {
            DBG("Updater: scorbitd {} could not be installed, not trying it again yet",
                urlInfo.version);
        } else if (canUpdateScorbitd(urlInfo, binaryInfo)) {
            if (const auto why = whyCantInstall(binaryInfo); !why.empty()) {
                noteRefusal(urlInfo.version, why, m_scorbitdRefusal, "scorbitd", deliberate);
                if (recheck) {
                    recheck(RecheckResult::Failed, fmt::format("{}: {}", detail, why));
                }
            } else {
                m_scorbitdRefusal.clear();
                INF("Updater: trying to update Scorbitd to version: {}", urlInfo.version);
                // Before the replacement, which may end in a restart the host schedules
                if (recheck) {
                    recheck(RecheckResult::Updating, detail);
                }
                const auto outcome = downloadAndupdateTgz(urlInfo, binaryInfo);
                success = outcome == Outcome::Updated;

                if (success) {
                    m_scorbitdInstalledVersion = urlInfo.version;
                }
                rememberFailure(outcome, urlInfo.version, m_scorbitdFailedVersion, "scorbitd");
                if (success && eventManager) {
                    eventManager->push(std::make_shared<ScorbitdUpdatedEvent>(
                            urlInfo.version, binaryInfo.path.string()));
                }
            }
        } else if (recheck && !m_scorbitdVersion.empty() && urlInfo.version == m_scorbitdVersion) {
            recheck(RecheckResult::UpToDate, detail);
        } else if (recheck) {
            recheck(RecheckResult::Failed,
                    m_feedback.empty() ? detail : fmt::format("{}: {}", detail, m_feedback));
        }

        if (!m_feedback.empty() || success) {
            const auto timestamp = std::chrono::system_clock::now();
            logs.append(fmt::format("----- scorbitd ----- {:%Y-%m-%d %H:%M:%S}\n\n{}", timestamp,
                                    m_feedback));
        }
    } else if (recheck) {
        recheck(RecheckResult::Failed, "release track offers no scorbitd");
    }

    if (!logs.empty()) {
        m_net.updateConfig("sdk", SCORBIT_SDK_VERSION, success, logs);
    }
}

// Without this, a version this host can never install (e.g. a signed macOS bundle refusing the
// extraction) would be downloaded again, and fail again, on every track fetch.
void Updater::rememberFailure(Outcome outcome, const std::string &version, FailedVersion &failed,
                              std::string_view what) const
{
    if (outcome == Outcome::FailedForVersion) {
        failed = {version, now()};
        WRN("Updater: {} {} could not be installed; not trying it again for {}h unless the track "
            "offers another version or a recheck asks for it",
            what, version, FAILED_VERSION_HOLD.count());
    } else {
        // Updated, or a failure worth retrying, e.g. a recheck's download error: routine fetches
        // try again
        failed = {};
    }
}

bool Updater::isHeldBack(const FailedVersion &failed, const std::string &version) const
{
    return !failed.version.empty() && failed.version == version
        && now() - failed.at < FAILED_VERSION_HOLD;
}

std::chrono::steady_clock::time_point Updater::now() const
{
    return std::chrono::steady_clock::now();
}

// The running binary reports its own version until a restart, so the version it installed would
// be offered again on every config fetch. Installing it again would only repeat the work; on
// Windows it would fail, the backup of the running binary being locked.
bool Updater::isInstalledThisSession(const std::string &version, const std::string &installed)
{
    return !installed.empty() && version == installed;
}

Updater::UrlInfo Updater::parseUrls(const nlohmann::json &obj) const
{
    UrlInfo info;

    try {
        info.version = obj["version"].get<std::string>();
        const auto assets = obj["assets_json"];

        // Find the first asset with the correct platform
        for (const auto &asset : assets) {
            // SDK is just a URL string
            if (asset.is_string()) {
                std::string url = asset.get<std::string>();
                static const std::regex re(SDK_URL_PATTERN);
                std::smatch match;
                if (!std::regex_match(url, match, re)) {
                    continue;
                }
                const auto url_version = match[1].str();
                if (url_version != info.version) {
                    continue;
                }
                const auto platformId = match[3].str();
                if (platformId == SCORBIT_SDK_PLATFORM_ID) {
                    info.url = url;
                    return info;
                }
            } else if (asset.is_object()) {
                // Scorbitd is an object with name, url, download_url, content_type, size
                const auto name = asset["name"].get<std::string>();
                static const std::regex re(SCORBITD_NAME_PATTERN);
                std::smatch match;
                if (!std::regex_match(name, match, re)) {
                    continue;
                }
                const auto url_version = match[1].str();
                if (url_version != info.version) {
                    continue;
                }

                const auto platformId = match[3].str();
                // To transition between u20 <=> u18
                const auto u18Equivalent =
                        m_scorbitdPlatformId.substr(0, m_scorbitdPlatformId.size() - 3) + "u18";
                const auto u20Equivalent =
                        m_scorbitdPlatformId.substr(0, m_scorbitdPlatformId.size() - 3) + "u20";
                if (platformId == m_scorbitdPlatformId || platformId == u18Equivalent
                    || platformId == u20Equivalent) {
                    asset["download_url"].get_to(info.url);
                    asset["content_type"].get_to(info.contentType);
                    asset["size"].get_to(info.size);
                    return info;
                }
            }
        }
    } catch (const std::exception &e) {
        const auto msg = fmt::format("Error parsing: {}, in json: {}", e.what(), obj.dump());
        feedback(msg);
        ERR("Updater: {}", msg);
    }

    return info;
}

bool Updater::update(const std::string &archive, const BinaryInfo &binaryInfo) const
{
#if BOOST_OS_MACOS
    if (const auto bundle = enclosingAppBundle(binaryInfo.path)) {
        return updateAppBundle(archive, *bundle);
    }
#endif
    const auto tempDir = binaryInfo.path.parent_path() / UPDATE_DIR;

    // RAII cleanup guard
    auto cleanup = [&tempDir]() {
        boost::system::error_code ec;
        fs::remove_all(tempDir, ec);
        if (ec) {
            ERR("Updater: error removing temp update directory: {}", ec.message());
        }
    };
    std::shared_ptr<void> guard(nullptr, [&](void *) { cleanup(); });

    try {
        // An interrupted earlier update may have left files here, none may be taken for this one's
        boost::system::error_code ec;
        fs::remove_all(tempDir, ec);
        if (ec) {
            const auto msg = fmt::format("Can't clear the update directory: {}, {}",
                                         tempDir.string(), ec.message());
            feedback(msg);
            ERR("Updater: {}", msg);
            return false;
        }

        // The last update's backup first, to free its space for the extracted files
        removeInstallBackup(binaryInfo.path);

        // update from tgz archive
        const auto archivePath = fs::path {archive};

        // Extract the archive to a temporary directory
        if (!extract(archivePath.string(), tempDir.string())) {
            const auto msg = fmt::format("Failed to extract archive: {}", archivePath.string());
            feedback(msg);
            ERR("Updater: {}", msg);
            return false;
        }

        const auto candidatePath = findFile(tempDir, binaryInfo.re);
        if (candidatePath.empty()) {
            const auto msg = fmt::format("File is not found in the archive");
            feedback(msg);
            ERR("Updater: {}", msg);
            return false;
        }
        const auto newLibPath = fs::canonical(candidatePath);

        // Replace the binary with the new one; on any failure the current one stays
        INF("Updater: replacing current file: {} by: {}", binaryInfo.path.string(),
            newLibPath.string());
        std::string error;
        if (!installBinary(binaryInfo.path, newLibPath, error)) {
            const auto msg = fmt::format("Failed to replace binary: {}", error);
            feedback(msg);
            ERR("Updater: {}", msg);
            return false;
        }
        return true;

    } catch (fs::filesystem_error &e) {
        const auto msg = fmt::format("Error occurred while updating library: {}", e.what());
        feedback(msg);
        ERR("Updater: {}", msg);
    }

    return false;
}

bool Updater::updateAppBundle(const std::string &archive, const fs::path &bundle) const
{
    const auto dir = selfUpdateDir(bundle);
    const auto fail = [this](const std::string &msg) {
        feedback(msg);
        ERR("Updater: {}", msg);
        return false;
    };

    std::string error;
    // Before anything moves: after the swap, the running program's code on disk is the new one
    const auto requirement = runningRequirement(error);
    const auto check = requirement.empty() ? BundleCheck {} : checkAgainst(requirement, error);
    if (!check) {
        return fail(fmt::format("Can't check the new bundle's signature: {}", error));
    }
    auto lock = SelfUpdateLock::acquire(dir, error);
    if (!lock) {
        return fail(fmt::format("Can't take the self-update lock: {}", error));
    }
    // Again under the lock: another process may have stranded the original here since the check
    // before the download, and `new/` may now hold it
    if (isSelfUpdateDirKept(bundle)) {
        return fail(fmt::format("{} is kept after a self-update swap that wasn't confirmed; not "
                                "updating",
                                dir.string()));
    }
    // Unless the swap succeeds: then the directory holds the old bundle, and the lock tells
    // others an update is under way, until this process exits
    bool keep = false;
    std::shared_ptr<void> cleanup(nullptr, [&](void *) {
        if (keep) {
            return;
        }
        boost::system::error_code ec;
        fs::remove_all(dir, ec);
        if (ec) {
            ERR("Updater: error removing {}: {}", dir.string(), ec.message());
        }
    });

    try {
        const auto staging = dir / "new";
        boost::system::error_code ec;
        fs::remove_all(staging, ec); // an earlier attempt's, its lock no longer held
        if (ec) {
            return fail(fmt::format("Can't clear the update directory: {}, {}", staging.string(),
                                    ec.message()));
        }
        if (!extract(archive, staging.string())) {
            return fail(fmt::format("Failed to extract archive: {}", archive));
        }
        const auto candidate = staging / bundle.filename();
        if (!fs::is_directory(fs::symlink_status(candidate))) {
            return fail(fmt::format("The archive has no {} at its top level",
                                    bundle.filename().string()));
        }

        // Marked kept once the new bundle has passed its check and before anything moves, so that
        // whatever happens next (a swap back that fails, a crash) the directory never goes as
        // stale while it may hold the only good bundle. Cleared once the swap is confirmed.
        const auto markKept = [&](std::string &e) {
            if (!markSelfUpdateDirKept(bundle, requirement)) {
                e = fmt::format("can't write the marker in {}, not swapping", dir.string());
                return false;
            }
            return true;
        };
        INF("Updater: swapping in the new bundle: {}", bundle.string());
        switch (swapAppBundle(bundle, candidate, check, error, markKept)) {
        case SwapResult::Swapped:
            keep = true;
            m_selfUpdateLock = std::move(lock);
            if (!clearSelfUpdateDirKept(bundle)) {
                // Safe: the next start keeps the directory and reports updates blocked
                ERR("Updater: can't clear the marker in {}", dir.string());
            }
            return true;
        case SwapResult::NotSwapped:
            // The original is in place; the directory, marker included, is removed on return
            return fail(fmt::format("Failed to replace the bundle: {}", error));
        case SwapResult::OriginalStranded:
            // The only good copy is in the directory: never remove it, and update no more
            keep = true;
            m_selfUpdateLock = std::move(lock);
            return fail(fmt::format("Failed to replace the bundle: {}. The bundle at {} is what is "
                                    "installed, the previous one is at {}; updates stay blocked "
                                    "until {} is removed",
                                    error, bundle.string(), candidate.string(), dir.string()));
        }
        return false;
    } catch (const fs::filesystem_error &e) {
        return fail(fmt::format("Error occurred while updating the bundle: {}", e.what()));
    }
}

bool Updater::canUpdateSdk(const UrlInfo &urlInfo, const BinaryInfo &binaryInfo) const
{
    try {
        if (binaryInfo.path == getProcessExecutablePath()) {
            // SDK is statically linked into the executable, skip update
            return false;
        }
        if (isInsideAppBundle(binaryInfo.path)) {
            // Replacing it would break the bundle's signature; it comes with the bundle's update
            DBG("Updater: the SDK is inside an application bundle, not updated on its own");
            return false;
        }

        if (!isPlatformIdValid(SCORBIT_SDK_PLATFORM_ID)) {
            return false;
        }

        if (urlInfo.url.empty()) {
            const auto msg = fmt::format("Couldn't find update file in assets for the platform: {}",
                                         SCORBIT_SDK_PLATFORM_ID);
            feedback(msg);
            WRN("Updater: {}", msg);
            return false;
        }

        if (!isBinaryObjectValid(binaryInfo)) {
            return false;
        }

        if (!isEncryptedKeyValid()) {
            return false;
        }

        if (!isSdkVersionCompatible(urlInfo.version)) {
            return false;
        }
    } catch (const std::exception &e) {
        const auto msg = fmt::format("Error in 'sdk': {}", e.what());
        feedback(msg);
        ERR("Updater: {}", msg);
        return false;
    }

    return true;
}

bool Updater::canUpdateScorbitd(const UrlInfo &urlInfo, const BinaryInfo &binaryInfo) const
{
    if (!isScorbitdVersionCompatible(urlInfo.version)) {
        return false;
    }

    if (!isBinaryObjectValid(binaryInfo)) {
        return false;
    }

    if (!isPlatformIdValid(m_scorbitdPlatformId)) {
        return false;
    }

    if (urlInfo.url.empty()) {
        const auto msg = fmt::format("Couldn't find update file in assets for the platform: {}",
                                     m_scorbitdPlatformId);
        feedback(msg);
        WRN("Updater: {}", msg);
        return false;
    }

    return true;
}

bool Updater::isPlatformIdValid(std::string_view platformId) const
{
    const auto rv = !platformId.empty() && platformId.find("unknown") == std::string_view::npos;

    if (!rv) {
        const auto msg = fmt::format("Invalid platform ID: {}", platformId);
        feedback(msg);
        WRN("Updater: {}", msg);
    }
    return rv;
}

bool Updater::isBinaryObjectValid(const BinaryInfo &binaryInfo) const
{
    const auto rv = std::regex_match(binaryInfo.path.filename().string(), binaryInfo.re);

    if (!rv) {
        const auto msg = fmt::format("Binary path doesn't match the pattern, path: {}",
                                     binaryInfo.path.string());
        feedback(msg);
        WRN("Updater: {}", msg);
    }
    return rv;
}

bool Updater::isEncryptedKeyValid() const
{
    if (m_useEncryptedKey
        && std::string_view {SCORBIT_SDK_THIS_KEY_HASH}
                   != std::string_view {SCORBIT_SDK_PRODUCTION_KEY_HASH}) {
        const auto msg = fmt::format(
                "Using encrypted key, production key hash mismatch: expected {}, found {}",
                SCORBIT_SDK_PRODUCTION_KEY_HASH, SCORBIT_SDK_THIS_KEY_HASH);
        feedback(msg);
        WRN("Updater: {}", msg);
        return false;
    }
    return true;
}

bool Updater::isSdkVersionCompatible(const std::string &newVersion) const
{
    if (newVersion == SCORBIT_SDK_VERSION) {
        return false;
    }

    // Check if current version is x.y.z then it updates only by x.y.*
    const auto majorMinor =
            fmt::format("{}.{}.", SCORBIT_SDK_VERSION_MAJOR, SCORBIT_SDK_VERSION_MINOR);
    if (!newVersion.starts_with(majorMinor)) {
        const auto msg = fmt::format("Version mismatch: can only update by {}x, found: {}",
                                     majorMinor, newVersion);
        feedback(msg);
        WRN("Updater: {}", msg);
        return false;
    }

    return true;
}

bool Updater::isScorbitdVersionCompatible(const std::string &newVersion) const
{
    return !m_scorbitdVersion.empty() && newVersion != m_scorbitdVersion;
}

// Writable only for the install, never during the download: a host script may remount the
// filesystem read-only behind our back while a slow download runs.
Updater::Outcome Updater::remountAndUpdate(const std::string &archive,
                                           const BinaryInfo &binaryInfo) const
{
    const auto mountResult = makeWritable(binaryInfo.path.parent_path());
    if (!mountResult.ok) {
        const auto msg =
                fmt::format("Failed to make filesystem writable: {}", mountResult.mountPoint);
        feedback(msg);
        WRN("Updater: {}", msg);
        return Outcome::Failed;
    }

    // Released on a throw too, or the holder would keep the mount writable for good
    std::shared_ptr<void> release(nullptr, [this, &mountResult](void *) {
        if (!remountReadOnly(mountResult.mountPoint)) {
            warnRemountFailed(mountResult.mountPoint);
        }
    });
    // A good download that can't be installed won't install next time either
    return update(archive, binaryInfo) ? Outcome::Updated : Outcome::FailedForVersion;
}

fs::path Updater::downloadDir() const
{
    return fs::temp_directory_path();
}

std::string Updater::whyCantMakeWritable(const BinaryInfo &binaryInfo) const
{
    const auto probe = makeWritable(binaryInfo.path.parent_path());
    if (!probe.ok) {
        return fmt::format("Failed to make filesystem writable: {}", probe.mountPoint);
    }
    if (!remountReadOnly(probe.mountPoint)) {
        warnRemountFailed(probe.mountPoint);
    }
    return {};
}

// What would stop the install for good, checked before downloading: otherwise each track fetch
// would download, then fail the same way.
std::string Updater::whyBundleCantUpdate(const fs::path &bundle, const fs::path &binary) const
{
    if (m_selfUpdateLock) {
        return "a new bundle is installed, waiting for the restart";
    }
    if (isSelfUpdateDirKept(bundle)) {
        return fmt::format("a self-update swap that wasn't confirmed left {} kept; updates stay "
                           "blocked until it is removed",
                           selfUpdateDir(bundle).string());
    }
    if (selfUpdateInProgress(binary)) {
        return "another live process is updating this bundle";
    }
    std::string why;
    if (!canSwapInPlace(bundle, why) || runningRequirement(why).empty()) {
        return why;
    }
    return {};
}

// Before any download: a host that can't install would otherwise download on every track fetch
std::string Updater::whyCantInstall(const BinaryInfo &binaryInfo) const
{
#if BOOST_OS_MACOS
    if (const auto bundle = enclosingAppBundle(binaryInfo.path)) {
        return withoutHome(whyBundleCantUpdate(*bundle, binaryInfo.path));
    }
#endif
    return withoutHome(whyCantMakeWritable(binaryInfo));
}

// Each track fetch checks again, so the cause clearing lets the next one update. Logged and sent
// once per version and reason, not on every fetch; a recheck always logs.
void Updater::noteRefusal(const std::string &version, const std::string &why, std::string &last,
                          std::string_view what, bool deliberate) const
{
    auto key = fmt::format("{}\n{}", version, why);
    if (!deliberate && key == last) {
        DBG("Updater: {} {} still can't be installed: {}", what, version, why);
        return;
    }
    last = std::move(key);
    feedback(why);
    WRN("Updater: {} {} can't be installed: {}, not downloading", what, version, why);
}

Updater::Outcome Updater::downloadAndupdateTgz(const UrlInfo &urlInfo,
                                               const BinaryInfo &binaryInfo) const
{
    auto tempFile = downloadDir() / fs::unique_path();
    tempFile.replace_extension(".tar.gz");

    // The download dir is normally tmpfs, so the install's filesystem stays read-only during the
    // download. Where it isn't writable, hold its mount writable for the download instead.
    utils::MakeWritableResult downloadMount {true, {}};
    if (!std::ofstream(tempFile.string(), std::ios::binary)) {
        downloadMount = makeWritable(tempFile.parent_path());
        if (!downloadMount.ok) {
            const auto msg = withoutHome(
                    fmt::format("Can't write the download to {}", tempFile.parent_path().string()));
            feedback(msg);
            WRN("Updater: {}", msg);
            return Outcome::Failed;
        }
    }
    std::shared_ptr<void> releaseDownloadMount(nullptr, [this, &downloadMount](void *) {
        if (!downloadMount.mountPoint.empty() && !remountReadOnly(downloadMount.mountPoint)) {
            warnRemountFailed(downloadMount.mountPoint);
        }
    });

    INF("Updater: downloading to temp file: {}", tempFile.string());
    auto outcome = Outcome::Failed;

    m_net.download(
            false, // Must be synced download, block until download finished
            [this, &binaryInfo, &urlInfo, &outcome,
             filename = tempFile.string()](Error error, const std::string &message) {
                outcome = Outcome::Failed;
                if (error == Error::Success) {
                    INF("Updater: downloaded successfully: {}", filename);

                    // Only scorbitd assets announce their size
                    boost::system::error_code ec;
                    const auto downloaded = fs::file_size(filename, ec);
                    if (urlInfo.size > 0
                        && (ec || downloaded != static_cast<std::uintmax_t>(urlInfo.size))) {
                        const auto msg =
                                fmt::format("Downloaded size mismatch: expected {}, found {}",
                                            urlInfo.size, ec ? 0 : downloaded);
                        feedback(msg);
                        ERR("Updater: {}", msg);
                    } else {
                        outcome = remountAndUpdate(filename, binaryInfo);
                    }

                    if (outcome == Outcome::Updated) {
                        const auto msg =
                                fmt::format("Updated successfully, ver: {}", urlInfo.version);
                        feedback(msg);
                        INF("Updater: {}", msg);
                    }

                    // Cleanup downloaded archive
                    fs::remove(filename, ec);
                    if (ec) {
                        WRN("Updater: failed to remove temp file: {}, {}", filename, ec.message());
                    }
                } else {
                    const auto msg = fmt::format("Updater: download failed: {}, {}",
                                                 static_cast<int>(error), message);
                    feedback(msg);
                    ERR("Updater: download failed: {}", msg);
                    boost::system::error_code ec;
                    fs::remove(filename, ec); // a partial download, or the empty probe file
                }
            },
            urlInfo.url, tempFile.string(), {{HDR_KEY_ACCEPT_CONTENT, HDR_VAL_CONTENT_OCTET}});

    return outcome;
}

// Sent to the server: never with the user's home folder in it
void Updater::feedback(std::string_view out) const
{
    if (m_feedback.empty()) {
        m_feedback = withoutHome(out);
    } else {
        m_feedback = fmt::format("{}\n\n{}", m_feedback, withoutHome(out));
    }
}

} // namespace detail
} // namespace scorbit

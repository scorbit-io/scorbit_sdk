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

#pragma once

// A program inside a macOS application bundle is updated by swapping the whole bundle: replacing
// only its binary would break the bundle's signature.

#include <boost/filesystem/path.hpp>
#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace scorbit {
namespace detail {

/// The bundle @p binary runs from, if it is `<name>.app/Contents/MacOS/<binary>`.
std::optional<boost::filesystem::path> enclosingAppBundle(const boost::filesystem::path &binary);

/// True if @p path is anywhere inside a `<name>.app/Contents/` directory.
bool isInsideAppBundle(const boost::filesystem::path &path);

/// Where a bundle's update is staged: next to it, so the swap is a rename on one volume. While an
/// update is under way it holds the lock file and the new bundle; after the swap, the old one.
boost::filesystem::path selfUpdateDir(const boost::filesystem::path &bundle);

/// An exclusive flock on the lock file in selfUpdateDir(). The kernel drops it when its holder
/// dies, so a lock that can be taken means no live update owns the directory.
class SelfUpdateLock
{
public:
    /// Creates @p dir and takes its lock; nothing if another live process holds it, or on error.
    static std::unique_ptr<SelfUpdateLock> acquire(const boost::filesystem::path &dir,
                                                   std::string &error);
    ~SelfUpdateLock();
    SelfUpdateLock(const SelfUpdateLock &) = delete;
    SelfUpdateLock &operator=(const SelfUpdateLock &) = delete;

private:
    explicit SelfUpdateLock(int fd);
    int m_fd;
};

/// Whether a live process holds the self-update lock of the bundle @p executable runs from.
/// Read-only: it never creates or removes anything. False off macOS-style bundles.
bool selfUpdateInProgress(const boost::filesystem::path &executable);

/// Removes @p bundle's self-update directory if no live process owns it: left by a crash, by a
/// removal mid-update, or by the update this process restarted after. Never a kept one.
void removeStaleSelfUpdateDir(const boost::filesystem::path &bundle);

/// Marks @p bundle's self-update directory as kept for the length of a swap, recording
/// @p requirement, the one both bundles are checked against. A kept directory is never removed as
/// stale and blocks updates. Cleared after a confirmed swap or rollback; after an interrupted one,
/// a later start clears it if the bundle in place passes a check against @p requirement.
bool markSelfUpdateDirKept(const boost::filesystem::path &bundle, const std::string &requirement);
bool clearSelfUpdateDirKept(const boost::filesystem::path &bundle);
bool isSelfUpdateDirKept(const boost::filesystem::path &bundle);
/// The requirement markSelfUpdateDirKept() recorded, or empty.
std::string keptRequirement(const boost::filesystem::path &bundle);

/// Checks a bundle before it is used; on failure @p error says why.
using BundleCheck = std::function<bool(const boost::filesystem::path &bundle, std::string &error)>;

/// The running program's designated requirement, as text. Read it before a swap: after it, the
/// running program's code on disk is the new bundle. Empty, with @p error saying why, for an
/// unsigned running program or off macOS.
std::string runningCodeRequirement(std::string &error);

/// A check of a bundle's code signature (strict, every architecture, nested code) against
/// @p requirement, as runningCodeRequirement() gives it. Nothing, with @p error saying why, for a
/// requirement that can't be parsed or off macOS.
BundleCheck requirementCheck(const std::string &requirement, std::string &error);

/// requirementCheck() against the running program's requirement: only a bundle signed as this
/// program passes.
BundleCheck runningCodeCheck(std::string &error);

/// Why @p bundle can't be swapped where it is; the values are sb_self_update_refusal_t's.
enum class SwapRefusal {
    None = 0,
    Translocated = 1,
    FolderNotWritable = 2,
    VolumeCantSwap = 3,
    VolumeUnreadable = 4,
    NotMacOS = 5, // not a public value: off macOS the probe reports nothing
};

/// Whether @p bundle can be swapped where it is: not a translocated copy, in a writable directory,
/// on a volume that can swap two names in one step. Otherwise @p why says why, with paths.
SwapRefusal swapRefusal(const boost::filesystem::path &bundle, std::string &why);
bool canSwapInPlace(const boost::filesystem::path &bundle, std::string &why);

/// swapRefusal() for the bundle @p executable runs from, as sb_self_update_refusal_t: None outside
/// a bundle and off macOS. Read-only.
int selfUpdateRefusal(const boost::filesystem::path &executable);

enum class SwapResult {
    Swapped,    // the new bundle is at the target, the old one where the candidate was
    NotSwapped, // nothing changed
    // The swapped-in bundle failed its check and swapping back failed too: the original is where
    // the candidate was, and must not be removed
    OriginalStranded,
};

/// Exchanges @p target and @p candidate in one step (renamex_np with RENAME_SWAP), so @p target
/// always names a complete bundle. @p check runs on @p candidate first and on @p target after the
/// swap; a failed second check swaps back. @p beforeSwap, if given, runs after the first check and
/// can stop the swap. macOS only. Unless swapped, @p error says why.
SwapResult swapAppBundle(const boost::filesystem::path &target,
                         const boost::filesystem::path &candidate, const BundleCheck &check,
                         std::string &error,
                         const std::function<bool(std::string &error)> &beforeSwap = {});

} // namespace detail
} // namespace scorbit

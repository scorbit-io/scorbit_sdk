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

/// Marks @p bundle's self-update directory as holding the only good copy of the bundle, after a
/// swap that could not be undone. A kept directory is never removed and blocks every update until
/// someone moves the bundle back by hand.
bool markSelfUpdateDirKept(const boost::filesystem::path &bundle);
bool clearSelfUpdateDirKept(const boost::filesystem::path &bundle);
bool isSelfUpdateDirKept(const boost::filesystem::path &bundle);

/// Checks a bundle before it is used; on failure @p error says why.
using BundleCheck = std::function<bool(const boost::filesystem::path &bundle, std::string &error)>;

/// A check of a bundle's code signature (strict, every architecture, nested code) against the
/// running program's designated requirement, so only a bundle signed as this one passes. The
/// requirement is read now: once the bundle is swapped, the running program's code on disk is the
/// new one. Nothing, with @p error saying why, for an unsigned running program or off macOS.
BundleCheck runningCodeCheck(std::string &error);

/// Whether @p bundle can be swapped where it is: not a translocated copy, in a writable directory,
/// on a volume that can swap two names in one step. macOS only; otherwise @p why says why not.
bool canSwapInPlace(const boost::filesystem::path &bundle, std::string &why);

enum class SwapResult {
    Swapped,    // the new bundle is at the target, the old one where the candidate was
    NotSwapped, // nothing changed
    // The swapped-in bundle failed its check and swapping back failed too: the original is where
    // the candidate was, and must not be removed
    OriginalStranded,
};

/// Exchanges @p target and @p candidate in one step (renamex_np with RENAME_SWAP), so @p target
/// always names a complete bundle. @p check runs on @p candidate first and on @p target after the
/// swap; a failed second check swaps back. macOS only. Unless swapped, @p error says why.
SwapResult swapAppBundle(const boost::filesystem::path &target,
                         const boost::filesystem::path &candidate, const BundleCheck &check,
                         std::string &error);

} // namespace detail
} // namespace scorbit

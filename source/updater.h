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

#include "event_manager.h"
#include "net_base.h"
#include <nlohmann/json_fwd.hpp>
#include <utils/fs_read_write.h>
#include "utils/app_bundle.h"
#include <boost/filesystem.hpp>
#include <string>
#include <atomic>
#include <chrono>
#include <memory>
#include <regex>
#include <string_view>

namespace scorbit {
namespace detail {

class Updater
{
    struct UrlInfo {
        std::string url;
        std::string version;
        std::string contentType;
        int size {-1};
    };

    struct BinaryInfo {
        boost::filesystem::path path;
        std::regex re;
    };

public:
    Updater(NetBase &net, bool useEncryptedKey, const std::string &scorbitdVersion,
            const std::string &scorbitdPlatformId);

    /// @p recheck, when given, hears the outcome for scorbitd: Updating before the replacement.
    /// It may be left uncalled (e.g. on a throw); the caller ensures one answer.
    void checkNewVersionAndUpdate(const nlohmann::json &json,
                                  std::shared_ptr<EventManager> eventManager,
                                  const RecheckCallback &recheck = {});

private:
    static bool isInstalledThisSession(const std::string &version, const std::string &installed);
    UrlInfo parseUrls(const nlohmann::json &sdk) const;
    bool update(const std::string &archivePath, const BinaryInfo &binaryInfo) const;
    // A program inside a macOS .app: the whole bundle is swapped, see utils/app_bundle.h
    bool updateAppBundle(const std::string &archivePath,
                         const boost::filesystem::path &bundle) const;

    bool canUpdateSdk(const UrlInfo &urlInfo, const BinaryInfo &binaryInfo) const;
    bool canUpdateScorbitd(const UrlInfo &urlInfo, const BinaryInfo &binaryInfo) const;

    bool isPlatformIdValid(std::string_view platformId) const;
    bool isBinaryObjectValid(const BinaryInfo &binaryInfo) const;
    bool isEncryptedKeyValid() const;
    bool isSdkVersionCompatible(const std::string &newVersion) const;
    bool isScorbitdVersionCompatible(const std::string &newVersion) const;

    // FailedForVersion: the download was complete and good, but installing it failed, so trying
    // the same version again would fail the same way.
    enum class Outcome { Updated, Failed, FailedForVersion };
    Outcome remountAndUpdate(const std::string &archive, const BinaryInfo &binaryInfo) const;
    std::string whyCantMakeWritable(const BinaryInfo &binaryInfo) const;
    // Why an install can't run, checked before downloading; empty if it can
    std::string whyCantInstall(const BinaryInfo &binaryInfo) const;
    void noteRefusal(const std::string &version, const std::string &why, std::string &last,
                     std::string_view what, bool deliberate) const;
    std::string whyBundleCantUpdate(const boost::filesystem::path &bundle,
                                    const boost::filesystem::path &binary) const;
    void healKeptSelfUpdateDir(const boost::filesystem::path &bundle) const;
    Outcome downloadAndupdateTgz(const UrlInfo &urlInfo, const BinaryInfo &binaryInfo) const;
    // A version whose good download could not be installed, and when
    struct FailedVersion {
        std::string version;
        std::chrono::steady_clock::time_point at;
    };
    void rememberFailure(Outcome outcome, const std::string &version, FailedVersion &failed,
                         std::string_view what) const;
    bool isHeldBack(const FailedVersion &failed, const std::string &version) const;

    void feedback(std::string_view out) const;

public:
    // How long a routine track fetch skips such a version. It may have failed for a reason that
    // passes (a full disk), so it is tried again after this, not never.
    static constexpr std::chrono::hours FAILED_VERSION_HOLD {1};

protected:
    // Virtual so tests can move time on
    virtual std::chrono::steady_clock::time_point now() const;
    virtual boost::filesystem::path getSdkLibraryPath() const;
    virtual boost::filesystem::path getProcessExecutablePath() const;
    // Remount around the replacement; virtual so tests never touch the host's mounts (SB-6104).
    virtual utils::MakeWritableResult makeWritable(const boost::filesystem::path &dir) const;
    virtual bool remountReadOnly(const std::string &mountPoint) const;
    // Where archives are downloaded to; virtual so tests can give one that can't be written
    virtual boost::filesystem::path downloadDir() const;
    // The running program's signature requirement, and a bundle check against one; virtual so
    // tests need no signed bundles.
    virtual std::string runningRequirement(std::string &error) const;
    virtual BundleCheck checkAgainst(const std::string &requirement, std::string &error) const;

private:
    NetBase &m_net;
    std::atomic_bool m_updateInProgress {false};

    const bool m_useEncryptedKey;

    const std::string m_scorbitdVersion;
    const std::string m_scorbitdPlatformId;

    // Versions installed by this process, they run after a restart
    std::string m_sdkInstalledVersion;
    std::string m_scorbitdInstalledVersion;
    // Versions whose good download this process could not install: not fetched again for
    // FAILED_VERSION_HOLD, unless the track offers another version or a recheck asks for it
    FailedVersion m_sdkFailedVersion;
    FailedVersion m_scorbitdFailedVersion;

    mutable std::string m_feedback;

    // The last version and reason an install was refused before downloading, logged once
    std::string m_sdkRefusal;
    std::string m_scorbitdRefusal;

    // Held from a bundle swap until this process exits: the restarted one finds it released
    mutable std::unique_ptr<SelfUpdateLock> m_selfUpdateLock;
    bool m_staleSelfUpdateChecked {false};
};

/// @p text with each path under @p home written from "~", so a reason or a report doesn't name
/// the user. A @p home of "/" or empty changes nothing.
std::string withoutHome(std::string_view text, std::string_view home);
/// withoutHome() for this process's home folder
std::string withoutHome(std::string_view text);

} // namespace detail
} // namespace scorbit

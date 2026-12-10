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
#include <boost/filesystem.hpp>
#include <string>
#include <atomic>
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
    Outcome tryToRemountAndUpdate(const UrlInfo &urlInfo, const BinaryInfo &binaryInfo);
    Outcome downloadAndupdateTgz(const UrlInfo &urlInfo, const BinaryInfo &binaryInfo) const;
    static void rememberFailure(Outcome outcome, const std::string &version, std::string &failed,
                                std::string_view what);

    void feedback(std::string_view out) const;

protected:
    virtual boost::filesystem::path getSdkLibraryPath() const;
    virtual boost::filesystem::path getProcessExecutablePath() const;
    // Remount around the replacement; virtual so tests never touch the host's mounts (SB-6104).
    virtual utils::MakeWritableResult makeWritable(const boost::filesystem::path &dir) const;
    virtual bool remountReadOnly(const std::string &mountPoint) const;

private:
    NetBase &m_net;
    std::atomic_bool m_updateInProgress {false};

    const bool m_useEncryptedKey;

    const std::string m_scorbitdVersion;
    const std::string m_scorbitdPlatformId;

    // Versions installed by this process, they run after a restart
    std::string m_sdkInstalledVersion;
    std::string m_scorbitdInstalledVersion;
    // Versions whose good download this process could not install: not fetched again until the
    // track offers another version, or a recheck asks for it
    std::string m_sdkFailedVersion;
    std::string m_scorbitdFailedVersion;

    mutable std::string m_feedback;
};


} // namespace detail
} // namespace scorbit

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

#include <scorbit_sdk/version.h>
#include <updater.h>
#include "device_info.h"
#include "net_util.h"
#include "trompeloeil_printer.h"
#include "executable_bytes.h"
#include <utils/archiver.h>
#include <utils/app_bundle.h>
#include <event_manager.h>
#include <scorbit_sdk/self_update.h>
#include <boost/asio.hpp>
#include <algorithm>

#include <nlohmann/json.hpp>
#include <catch2/catch_test_macros.hpp>
#include <trompeloeil.hpp>
#include <boost/filesystem.hpp>
#include <boost/predef.h>
#include <cstdlib>
#include <fstream>
#include <iterator>

#if !BOOST_OS_WINDOWS
#    include <unistd.h>
#endif

using namespace scorbit;
using namespace scorbit::detail;
using namespace trompeloeil;

namespace {

class MockNetBase : public NetBase
{
public:
    virtual ~MockNetBase() = default;
    AuthStatus status() const override { return AuthStatus::NotAuthenticated; };
    void requestPairCode(StringCallback) override {};
    const std::string &getMachineUuid() const override
    {
        static std::string rv;
        return rv;
    };
    std::uint64_t getMachineSerial() const override { return 0; };
    const std::string &getPairDeeplink() const override
    {
        static std::string rv;
        return rv;
    };
    const DeviceInfo &deviceInfo() const override
    {
        static DeviceInfo info;
        info.gameCodeVersion = "1.2.3";
        return info;
    };
    void requestTopScores(LeaderboardScope, LeaderboardPeriod, const std::string &,
                          LeaderboardVpinFilter, LeaderboardHandleCallback) override {};
    void requestUnpair(StringCallback) override {};
    void authenticate() override {};
    void sessionCreate(const scorbit::detail::GameData &, GameStartOrigin,
                       scorbit::detail::SessionCreatedCallback) override {};
    void submitGameData(const GameData &, SessionFlags) override {};
    void getConfig() override {};

    MAKE_MOCK5(updateConfig,
               void(const std::string &, const std::string &, bool, std::optional<std::string>,
                    HttpStatusCallback),
               override);
    MAKE_MOCK5(download,
               void(bool isAsync, StringCallback, const std::string &, const std::string &,
                    const HttpHeaders &),
               override);

    void downloadBuffer(bool isAsync, VectorCallback, const std::string &, size_t,
                        const HttpHeaders &) override {};
    PlayerProfilesManager &playersManager() override { return m_playersManager; };
    void patchScorbitron(std::string, StringCallback, std::vector<AuthStatus>) override {};
    std::string consumeNonce() override { return {}; };
    void requestPairMachine(const std::string &, const std::string &, StringCallback) override {};
    void setCapabilities(Capabilities capabilities) override {};
    void setCreditsDropped(int, const std::string &, bool) override {};
    void setCreditsStatus(bool, int, int, const char *) override {};
    void submitHardwareProbeResult(const std::string &, const std::string &,
                                   HttpStatusCallback) override {};

private:
    PlayerProfilesManager m_playersManager;
};

class TestableUpdater : public Updater
{
public:
    using Updater::Updater;

protected:
    boost::filesystem::path getSdkLibraryPath() const override
    {
        return "/fake/libscorbit_sdk.dylib";
    }
    boost::filesystem::path getProcessExecutablePath() const override
    {
        return "/fake/test_binary";
    }
    // On Linux the real ones look up and remount /fake's filesystem, which does not exist; tests
    // must never remount the host's (SB-6104).
    utils::MakeWritableResult makeWritable(const boost::filesystem::path &) const override
    {
        return {true, {}};
    }
    bool remountReadOnly(const std::string &) const override { return true; }
};

// Updates a library that really exists, in a temp dir
class TempDirUpdater : public Updater
{
public:
    TempDirUpdater(NetBase &net, boost::filesystem::path library)
        : Updater(net, false, "1.99.30", "test_platform")
        , m_library {std::move(library)}
    {
    }

protected:
    boost::filesystem::path getSdkLibraryPath() const override { return m_library; }
    boost::filesystem::path getProcessExecutablePath() const override
    {
        return "/fake/test_binary";
    }
    // As TestableUpdater: never remount the host's /tmp (SB-6104).
    utils::MakeWritableResult makeWritable(const boost::filesystem::path &) const override
    {
        return {true, {}};
    }
    bool remountReadOnly(const std::string &) const override { return true; }

private:
    boost::filesystem::path m_library;
};

// Holds a mount while updating, recording when it is taken and released
class HoldingUpdater : public TestableUpdater
{
public:
    using TestableUpdater::TestableUpdater;
    mutable int releases = 0;
    mutable std::vector<std::string> steps;
    bool mountOk = true;
    boost::filesystem::path downloads = boost::filesystem::temp_directory_path();

protected:
    utils::MakeWritableResult makeWritable(const boost::filesystem::path &p) const override
    {
        steps.emplace_back(p == downloads ? "downloads writable" : "writable");
        return {mountOk, "/held"};
    }
    boost::filesystem::path downloadDir() const override { return downloads; }
    bool remountReadOnly(const std::string &mountPoint) const override
    {
        CHECK(mountPoint == "/held");
        steps.emplace_back("read-only");
        ++releases;
        return true;
    }
};

std::string readFile(const boost::filesystem::path &path)
{
    std::ifstream ifs(path.string(), std::ios::binary);
    return {std::istreambuf_iterator<char>(ifs), std::istreambuf_iterator<char>()};
}

} // namespace

TEST_CASE("Updater")
{
    nlohmann::json json = nlohmann::json::parse(R"(
            {
                "sdk": {
                    "version": "1.0.2",
                    "assets_json": [
                        "https://example.com/scorbit_sdk-1.0.2-arm64_testabi.tgz",
                        "https://example.com/scorbit_sdk-1.0.2-arm_testabi.tgz",
                        "https://example.com/scorbit_sdk-1.0.2-testarch_testabi.tgz",
                        "https://example.com/scorbit_sdk-1.0.2-amd64_testabi.tgz"
                    ]
                }
            }
        )");

    auto mockNet = std::make_unique<MockNetBase>();
    auto &mockNetRef = *mockNet; // mockNet will be moved into Updater, so we keep the ref

    // Create Updater object with mocked NetBase
    TestableUpdater updater(*mockNet, false, "1.99.30", "test_platform");

    SECTION("happy path")
    {
        REQUIRE_CALL(mockNetRef,
                     download(false, _,
                              "https://example.com/scorbit_sdk-1.0.2-testarch_testabi.tgz", _, _))
                .TIMES(1);

        updater.checkNewVersionAndUpdate(json, nullptr);
    }

    SECTION("download error")
    {
        REQUIRE_CALL(mockNetRef,
                     download(false, _,
                              "https://example.com/scorbit_sdk-1.0.2-testarch_testabi.tgz", _, _))
                .LR_SIDE_EFFECT(_2(Error::ApiError, "some_temp_file.tar.gz");)
                .TIMES(1);

        REQUIRE_CALL(mockNetRef, updateConfig(eq("sdk"), eq("1.0.1"), eq(false), _, _))
                .WITH(_4.has_value()
                      && _4->find("Updater: download failed: 4, some_temp_file.tar.gz")
                                 != std::string::npos)
                .TIMES(1);

        updater.checkNewVersionAndUpdate(json, nullptr);
    }

    SECTION("incorrect version, can't find download")
    {
        json["sdk"]["version"] = "1.0.0";
        REQUIRE_CALL(mockNetRef, updateConfig(eq("sdk"), eq(SCORBIT_SDK_VERSION), eq(false),
                                              ANY(std::optional<std::string>), _))
                .TIMES(1);

        updater.checkNewVersionAndUpdate(json, nullptr);
    }

    SECTION("empty assets")
    {
        json["sdk"]["assets_json"].clear();
        REQUIRE_CALL(mockNetRef, updateConfig(eq("sdk"), eq(SCORBIT_SDK_VERSION), eq(false), _, _))
                .WITH(_4.has_value()
                      && _4->find("Couldn't find update file in assets") != std::string::npos)
                .TIMES(1);

        updater.checkNewVersionAndUpdate(json, nullptr);
    }
}

// Make sure that if current version is x.y.z then it updates only by x.y.*
TEST_CASE("Updater major.minor version mismatch")
{
    nlohmann::json json = nlohmann::json::parse(R"(
            {
                "sdk": {
                    "version": "1.1.0",
                    "assets_json": [
                        "https://example.com/scorbit_sdk-1.1.0-testarch_testabi.tgz"
                    ]
                }
            }
        )");

    auto mockNet = std::make_unique<MockNetBase>();
    auto &mockNetRef = *mockNet;

    // Create Updater object with mocked NetBase
    TestableUpdater updater(*mockNet, false, "1.99.30", "test_platform");

    REQUIRE_CALL(mockNetRef, updateConfig(eq("sdk"), eq(SCORBIT_SDK_VERSION), eq(false), _, _))
            .WITH(_4.has_value()
                  && _4->find("Version mismatch: can only update by 1.0.x, found: 1.1.0")
                             != std::string::npos)
            .TIMES(1);

    updater.checkNewVersionAndUpdate(json, nullptr);
}

// Make sure that if using encrypted key, sdk key hash and prod key hash should match
TEST_CASE("Updater prod key hash check")
{
    nlohmann::json json = nlohmann::json::parse(R"(
            {
                "sdk": {
                    "version": "1.0.2",
                    "assets_json": [
                        "https://example.com/scorbit_sdk-1.0.2-testarch_testabi.tgz"
                    ]
                }
            }
        )");

    auto mockNet = std::make_unique<MockNetBase>();
    auto &mockNetRef = *mockNet;

    SECTION("Mismatch while using encrypted key")
    {
        // Create Updater object with mocked NetBase
        TestableUpdater updater(*mockNet, true, "1.99.30", "test_platform");

        REQUIRE_CALL(mockNetRef, updateConfig(eq("sdk"), eq(SCORBIT_SDK_VERSION), eq(false), _, _))
                .WITH(_4.has_value()
                      && _4->find("Using encrypted key, production key hash mismatch: "
                                  "expected unknown1, found unknown2")
                                 != std::string::npos)
                .TIMES(1);

        updater.checkNewVersionAndUpdate(json, nullptr);
    }

    SECTION("No problem with mismatch while not using encrypted key")
    {
        // Create Updater object with mocked NetBase
        TestableUpdater updater(*mockNet, false, "1.99.30", "test_platform");

        REQUIRE_CALL(mockNetRef,
                     download(false, _,
                              "https://example.com/scorbit_sdk-1.0.2-testarch_testabi.tgz", _, _))
                .TIMES(1);

        updater.checkNewVersionAndUpdate(json, nullptr);
    }
}

TEST_CASE("Updater replaces the library only with a good one")
{
    namespace fs = boost::filesystem;

    nlohmann::json json = nlohmann::json::parse(R"(
            {
                "sdk": {
                    "version": "1.0.2",
                    "assets_json": [
                        "https://example.com/scorbit_sdk-1.0.2-testarch_testabi.tgz"
                    ]
                }
            }
        )");

    const auto dir = fs::temp_directory_path() / fs::unique_path("test_updater_%%%%-%%%%");
    fs::create_directories(dir);
    std::shared_ptr<void> removeDir(nullptr, [&dir](void *) { fs::remove_all(dir); });

    const auto library = dir / "libscorbit_sdk.so";
    const auto original = executableBytes("version 1.0.1");
    {
        std::ofstream ofs(library.string(), std::ios::binary);
        ofs << original;
    }

    MockNetBase mockNet;
    TempDirUpdater updater(mockNet, library);

    SECTION("Good archive replaces the library")
    {
        const auto updated = executableBytes("version 1.0.2");

        REQUIRE_CALL(mockNet, download(false, _, _, _, _))
                .LR_SIDE_EFFECT(REQUIRE(createTarGz(_4, {}, {{"lib/libscorbit_sdk.so", updated}}));
                                _2(Error::Success, "");)
                .TIMES(1);
        REQUIRE_CALL(mockNet, updateConfig(eq("sdk"), eq(SCORBIT_SDK_VERSION), eq(true), _, _))
                .WITH(_4.has_value() && _4->find("Updated successfully") != std::string::npos)
                .TIMES(1);

        updater.checkNewVersionAndUpdate(json, nullptr);

        CHECK(readFile(library) == updated);
    }

    SECTION("The installed version offered again before a restart is left alone")
    {
        const auto updated = executableBytes("version 1.0.2");

        // Once only: the second offer neither downloads nor reports
        REQUIRE_CALL(mockNet, download(false, _, _, _, _))
                .LR_SIDE_EFFECT(REQUIRE(createTarGz(_4, {}, {{"lib/libscorbit_sdk.so", updated}}));
                                _2(Error::Success, "");)
                .TIMES(1);
        REQUIRE_CALL(mockNet, updateConfig(eq("sdk"), eq(SCORBIT_SDK_VERSION), eq(true), _, _))
                .TIMES(1);

        updater.checkNewVersionAndUpdate(json, nullptr);
        updater.checkNewVersionAndUpdate(json, nullptr);

        CHECK(readFile(library) == updated);
    }

    SECTION("Archive with an empty library keeps the current one")
    {
        REQUIRE_CALL(mockNet, download(false, _, _, _, _))
                .LR_SIDE_EFFECT(REQUIRE(createTarGz(_4, {}, {{"lib/libscorbit_sdk.so", ""}}));
                                _2(Error::Success, "");)
                .TIMES(1);
        REQUIRE_CALL(mockNet, updateConfig(eq("sdk"), eq(SCORBIT_SDK_VERSION), eq(false), _, _))
                .WITH(_4.has_value() && _4->find("Empty file") != std::string::npos)
                .TIMES(1);

        updater.checkNewVersionAndUpdate(json, nullptr);

        CHECK(readFile(library) == original);
    }

    // Nothing visible is left next to the library; Linux keeps a hidden backup
    CHECK_FALSE(fs::exists(dir / "scorbit_update"));
    CHECK_FALSE(fs::exists(library.string() + ".old"));
    CHECK_FALSE(fs::exists(library.string() + ".new"));
}

#if !BOOST_OS_WINDOWS
// Files left by an interrupted update could be taken for the new ones
TEST_CASE("Updater stops when it can't clear the update directory")
{
    namespace fs = boost::filesystem;

    if (::geteuid() == 0) {
        SKIP("root can remove from a read-only directory");
    }

    nlohmann::json json = nlohmann::json::parse(R"(
            {
                "sdk": {
                    "version": "1.0.2",
                    "assets_json": [
                        "https://example.com/scorbit_sdk-1.0.2-testarch_testabi.tgz"
                    ]
                }
            }
        )");

    const auto dir = fs::temp_directory_path() / fs::unique_path("test_updater_%%%%-%%%%");
    const auto locked = dir / "scorbit_update" / "lib";
    fs::create_directories(locked);
    {
        std::ofstream ofs((locked / "libscorbit_sdk.so").string(), std::ios::binary);
        ofs << executableBytes("version 1.0.0, left by an interrupted update");
    }
    fs::permissions(locked, fs::owner_read | fs::owner_exe);
    std::shared_ptr<void> removeDir(nullptr, [&dir, &locked](void *) {
        fs::permissions(locked, fs::owner_all);
        fs::remove_all(dir);
    });

    const auto library = dir / "libscorbit_sdk.so";
    const auto original = executableBytes("version 1.0.1");
    {
        std::ofstream ofs(library.string(), std::ios::binary);
        ofs << original;
    }

    MockNetBase mockNet;
    TempDirUpdater updater(mockNet, library);

    REQUIRE_CALL(mockNet, download(false, _, _, _, _))
            .LR_SIDE_EFFECT(REQUIRE(createTarGz(_4, {}, {{"README", "no library in here"}}));
                            _2(Error::Success, "");)
            .TIMES(1);
    REQUIRE_CALL(mockNet, updateConfig(eq("sdk"), eq(SCORBIT_SDK_VERSION), eq(false), _, _))
            .WITH(_4.has_value()
                  && _4->find("Can't clear the update directory") != std::string::npos)
            .TIMES(1);

    updater.checkNewVersionAndUpdate(json, nullptr);

    CHECK(readFile(library) == original);
}
#endif

TEST_CASE("Updater makes the filesystem writable only after the download")
{
    // A host script may remount it read-only while a slow download runs
    const auto json = nlohmann::json::parse(R"(
            {
                "sdk": {
                    "version": "1.0.2",
                    "assets_json": ["https://example.com/scorbit_sdk-1.0.2-testarch_testabi.tgz"]
                }
            }
        )");

    MockNetBase mockNet;
    HoldingUpdater updater(mockNet, false, "1.99.30", "test_platform");
    ALLOW_CALL(mockNet, updateConfig(_, _, _, _, _));

    // First a check that the filesystem can be made writable at all, released at once
    const std::vector<std::string> probe {"writable", "read-only"};

    SECTION("a good download: writable around the install only")
    {
        REQUIRE_CALL(mockNet, download(false, _, _, _, _))
                .LR_SIDE_EFFECT(updater.steps.emplace_back("download");
                                std::ofstream(_4, std::ios::binary) << "not an archive";
                                _2(Error::Success, "");)
                .TIMES(1);
        updater.checkNewVersionAndUpdate(json, nullptr);
        CHECK(updater.steps
              == std::vector<std::string> {"writable", "read-only", "download", "writable",
                                           "read-only"});
    }

    SECTION("a failed download: never writable during or after it")
    {
        REQUIRE_CALL(mockNet, download(false, _, _, _, _))
                .LR_SIDE_EFFECT(updater.steps.emplace_back("download");
                                _2(Error::ApiError, "timed out");)
                .TIMES(1);
        updater.checkNewVersionAndUpdate(json, nullptr);
        CHECK(updater.steps == std::vector<std::string> {"writable", "read-only", "download"});
    }

    SECTION("a filesystem that can't be made writable is not downloaded for")
    {
        updater.mountOk = false;
        FORBID_CALL(mockNet, download(false, _, _, _, _));
        updater.checkNewVersionAndUpdate(json, nullptr);
        updater.checkNewVersionAndUpdate(json, nullptr);
        CHECK(updater.releases == 0);
    }

    SECTION("a download dir that can't be written is held writable for the download")
    {
        updater.downloads = "/nonexistent-download-dir";
        REQUIRE_CALL(mockNet, download(false, _, _, _, _))
                .LR_SIDE_EFFECT(updater.steps.emplace_back("download");
                                _2(Error::ApiError, "timed out");)
                .TIMES(1);
        updater.checkNewVersionAndUpdate(json, nullptr);
        CHECK(updater.steps
              == std::vector<std::string> {"writable", "read-only", "downloads writable",
                                           "download", "read-only"});
    }
}

TEST_CASE("Updater is not left in progress when the download throws")
{
    const auto json = nlohmann::json::parse(R"(
            {
                "sdk": {
                    "version": "1.0.2",
                    "assets_json": ["https://example.com/scorbit_sdk-1.0.2-testarch_testabi.tgz"]
                }
            }
        )");

    MockNetBase mockNet;
    HoldingUpdater updater(mockNet, false, "1.99.30", "test_platform");

    {
        REQUIRE_CALL(mockNet, download(false, _, _, _, _))
                .THROW(std::runtime_error("download threw"))
                .TIMES(1);
        CHECK_THROWS_AS(updater.checkNewVersionAndUpdate(json, nullptr), std::runtime_error);
    }
    // Only the check before the download made it writable, and released it
    CHECK(updater.steps == std::vector<std::string> {"writable", "read-only"});

    // Not left "in progress": the next reply updates again
    REQUIRE_CALL(mockNet, download(false, _, _, _, _)).TIMES(1);
    updater.checkNewVersionAndUpdate(json, nullptr);
}

namespace {

// Updates a scorbitd named as the real one, so the update is not refused for its path
class ScorbitdUpdater : public TestableUpdater
{
public:
    using TestableUpdater::TestableUpdater;
    std::chrono::steady_clock::time_point clock {std::chrono::hours {1000}};

protected:
    boost::filesystem::path getProcessExecutablePath() const override { return "/fake/scorbitd"; }
    std::chrono::steady_clock::time_point now() const override { return clock; }
};

nlohmann::json scorbitdTrack(const std::string &version, const std::string &platform)
{
    return {{"id", "lab"},
            {"scorbitd",
             {{"version", version},
              {"assets_json",
               {{{"name", "scorbitd-" + version + "-" + platform + ".tgz"},
                 {"download_url", "https://example.com/scorbitd.tgz"},
                 {"content_type", "application/gzip"},
                 {"size", 10}}}}}}};
}

} // namespace

TEST_CASE("A recheck hears Updating before the scorbitd download starts")
{
    MockNetBase mockNet;
    ScorbitdUpdater updater(mockNet, false, "0.8.5", "test_platform");

    std::vector<std::string> order;
    std::string detail;
    REQUIRE_CALL(mockNet, download(false, _, "https://example.com/scorbitd.tgz", _, _))
            .LR_SIDE_EFFECT(order.push_back("download"))
            .TIMES(1);
    ALLOW_CALL(mockNet, updateConfig(_, _, _, _, _));

    updater.checkNewVersionAndUpdate(scorbitdTrack("0.8.6", "test_platform"), nullptr,
                                     [&](RecheckResult result, const std::string &d) {
                                         CHECK(result == RecheckResult::Updating);
                                         order.push_back("updating");
                                         detail = d;
                                     });

    CHECK(order == std::vector<std::string> {"updating", "download"});
    CHECK(detail == "track lab running 0.8.5 offers 0.8.6");
}

TEST_CASE("A recheck hears why a track's scorbitd could not be installed")
{
    MockNetBase mockNet;
    ScorbitdUpdater updater(mockNet, false, "0.8.5", "test_platform");
    ALLOW_CALL(mockNet, updateConfig(_, _, _, _, _));

    std::vector<std::pair<RecheckResult, std::string>> heard;
    updater.checkNewVersionAndUpdate(
            scorbitdTrack("0.8.6", "other_platform"), nullptr,
            [&](RecheckResult result, const std::string &d) { heard.emplace_back(result, d); });
    REQUIRE(heard.size() == 1);
    CHECK(heard[0].first == RecheckResult::Failed);
    CHECK(heard[0].second.find("track lab running 0.8.5 offers 0.8.6") == 0);
    CHECK(heard[0].second.find("Couldn't find update file") != std::string::npos);
}

TEST_CASE("A recheck fails when the track offers no scorbitd")
{
    MockNetBase mockNet;
    ScorbitdUpdater updater(mockNet, false, "0.8.5", "test_platform");
    ALLOW_CALL(mockNet, updateConfig(_, _, _, _, _));

    std::vector<std::pair<RecheckResult, std::string>> heard;
    updater.checkNewVersionAndUpdate(
            nlohmann::json {{"id", "lab"}}, nullptr,
            [&](RecheckResult result, const std::string &d) { heard.emplace_back(result, d); });
    REQUIRE(heard.size() == 1);
    CHECK(heard[0].first == RecheckResult::Failed);
    CHECK(heard[0].second == "release track offers no scorbitd");
}

TEST_CASE("A version whose good download can't be installed isn't fetched again")
{
    // As a signed macOS bundle refusing the extraction: every track fetch downloaded the asset
    // again and failed again.
    MockNetBase mockNet;
    ScorbitdUpdater updater(mockNet, false, "0.8.5", "test_platform");
    ALLOW_CALL(mockNet, updateConfig(_, _, _, _, _));

    // The announced 10 bytes, so the download is good; /fake can't be extracted into.
    int downloads = 0;
    bool downloadFails = false;
    ALLOW_CALL(mockNet, download(false, _, "https://example.com/scorbitd.tgz", _, _))
            .LR_SIDE_EFFECT(
                    ++downloads; if (downloadFails) { _2(Error::ApiError, "timed out"); } else {
                        {
                            std::ofstream ofs(_4, std::ios::binary);
                            ofs << "0123456789";
                        }
                        _2(Error::Success, "");
                    });

    updater.checkNewVersionAndUpdate(scorbitdTrack("0.8.6", "test_platform"), nullptr);
    REQUIRE(downloads == 1);

    SECTION("not on the next track fetches")
    {
        updater.checkNewVersionAndUpdate(scorbitdTrack("0.8.6", "test_platform"), nullptr);
        updater.checkNewVersionAndUpdate(scorbitdTrack("0.8.6", "test_platform"), nullptr);
        CHECK(downloads == 1);
    }

    SECTION("but when the track offers another version")
    {
        updater.checkNewVersionAndUpdate(scorbitdTrack("0.8.7", "test_platform"), nullptr);
        CHECK(downloads == 2);
    }

    SECTION("and when a recheck asks for it")
    {
        std::vector<RecheckResult> heard;
        updater.checkNewVersionAndUpdate(
                scorbitdTrack("0.8.6", "test_platform"), nullptr,
                [&](RecheckResult result, const std::string &) { heard.push_back(result); });
        CHECK(downloads == 2);
        CHECK(heard == std::vector<RecheckResult> {RecheckResult::Updating});
    }

    SECTION("and once the hold has passed, as the failure may have been a full disk")
    {
        updater.clock += Updater::FAILED_VERSION_HOLD - std::chrono::minutes {1};
        updater.checkNewVersionAndUpdate(scorbitdTrack("0.8.6", "test_platform"), nullptr);
        CHECK(downloads == 1);

        updater.clock += std::chrono::minutes {1};
        updater.checkNewVersionAndUpdate(scorbitdTrack("0.8.6", "test_platform"), nullptr);
        CHECK(downloads == 2);

        // Failed again: held back again
        updater.checkNewVersionAndUpdate(scorbitdTrack("0.8.6", "test_platform"), nullptr);
        CHECK(downloads == 2);
    }

    SECTION("a recheck whose download fails lets routine fetches retry")
    {
        downloadFails = true;
        updater.checkNewVersionAndUpdate(scorbitdTrack("0.8.6", "test_platform"), nullptr,
                                         [](RecheckResult, const std::string &) {});
        CHECK(downloads == 2);

        downloadFails = false;
        updater.checkNewVersionAndUpdate(scorbitdTrack("0.8.6", "test_platform"), nullptr);
        CHECK(downloads == 3);
    }
}

TEST_CASE("A failed download is tried again on the next track fetch")
{
    // It may succeed next time, unlike a good download that can't be installed.
    MockNetBase mockNet;
    ScorbitdUpdater updater(mockNet, false, "0.8.5", "test_platform");
    ALLOW_CALL(mockNet, updateConfig(_, _, _, _, _));

    SECTION("a download error")
    {
        REQUIRE_CALL(mockNet, download(false, _, "https://example.com/scorbitd.tgz", _, _))
                .LR_SIDE_EFFECT(_2(Error::ApiError, "timed out");)
                .TIMES(2);
        updater.checkNewVersionAndUpdate(scorbitdTrack("0.8.6", "test_platform"), nullptr);
        updater.checkNewVersionAndUpdate(scorbitdTrack("0.8.6", "test_platform"), nullptr);
    }

    SECTION("a short download")
    {
        REQUIRE_CALL(mockNet, download(false, _, "https://example.com/scorbitd.tgz", _, _))
                .LR_SIDE_EFFECT({
                    std::ofstream ofs(_4, std::ios::binary);
                    ofs << "01234";
                } _2(Error::Success, "");)
                .TIMES(2);
        updater.checkNewVersionAndUpdate(scorbitdTrack("0.8.6", "test_platform"), nullptr);
        updater.checkNewVersionAndUpdate(scorbitdTrack("0.8.6", "test_platform"), nullptr);
    }
}

TEST_CASE("An SDK version that can't be installed isn't fetched again")
{
    namespace fs = boost::filesystem;

    const auto json = nlohmann::json::parse(R"(
            {
                "sdk": {
                    "version": "1.0.2",
                    "assets_json": ["https://example.com/scorbit_sdk-1.0.2-testarch_testabi.tgz"]
                }
            }
        )");

    const auto dir = fs::temp_directory_path() / fs::unique_path("test_updater_%%%%-%%%%");
    fs::create_directories(dir);
    std::shared_ptr<void> removeDir(nullptr, [&dir](void *) { fs::remove_all(dir); });
    const auto library = dir / "libscorbit_sdk.so";
    {
        std::ofstream ofs(library.string(), std::ios::binary);
        ofs << executableBytes("version 1.0.1");
    }

    MockNetBase mockNet;
    TempDirUpdater updater(mockNet, library);

    // No library in the archive: reported once, not downloaded again
    REQUIRE_CALL(mockNet, download(false, _, _, _, _))
            .LR_SIDE_EFFECT(REQUIRE(createTarGz(_4, {}, {{"README", "no library in here"}}));
                            _2(Error::Success, "");)
            .TIMES(1);
    REQUIRE_CALL(mockNet, updateConfig(eq("sdk"), eq(SCORBIT_SDK_VERSION), eq(false), _, _))
            .WITH(_4.has_value() && _4->find("File is not found") != std::string::npos)
            .TIMES(1);

    updater.checkNewVersionAndUpdate(json, nullptr);
    updater.checkNewVersionAndUpdate(json, nullptr);
}

namespace {
// Backslashes go through a function, not a CHECK argument (MSVC 2022, C2017)
void checkWithoutHome(const std::string &text, const std::string &home, const std::string &expected)
{
    CHECK(withoutHome(text, home) == expected);
}
} // namespace

TEST_CASE("A reason names the home folder as ~, and only a whole path from its start")
{
    checkWithoutHome("can't write in /Users/al/Library/vpin: Permission denied", "/Users/al",
                     "can't write in ~/Library/vpin: Permission denied");
    checkWithoutHome("can't write in /Users/al: Permission denied", "/Users/al/",
                     "can't write in ~: Permission denied");
    checkWithoutHome("/Users/al/a and /Users/al/b", "/Users/al", "~/a and ~/b");
    checkWithoutHome("/Users/alice/a", "/Users/al", "/Users/alice/a");
    checkWithoutHome("/Volumes/X/Users/al/a", "/Users/al", "/Volumes/X/Users/al/a");
    checkWithoutHome("/Users/al+other/a", "/Users/al", "/Users/al+other/a");
    checkWithoutHome("/Volumes/Backup(old)/Users/al", "/Users/al", "/Volumes/Backup(old)/Users/al");
    checkWithoutHome("can't open '/Users/al/a' (/Users/al)", "/Users/al", "can't open '~/a' (~)");
    checkWithoutHome("C:\\Users\\al\\AppData\\x", "C:\\Users\\al", "~\\AppData\\x");
    checkWithoutHome("/var/x", "/", "/var/x");
    checkWithoutHome("/var/x", "", "/var/x");
}

#if !BOOST_OS_WINDOWS
TEST_CASE("A home folder reached through a symlink is written as ~ in its resolved form too")
{
    namespace fs = boost::filesystem;
    const auto root = fs::canonical(fs::temp_directory_path()) / fs::unique_path("home_%%%%-%%%%");
    const auto real = root / "srv" / "al";
    const auto link = root / "al";
    fs::create_directories(real);
    fs::create_symlink(real, link);
    std::shared_ptr<void> cleanup(nullptr, [&](void *) {
        boost::system::error_code ec;
        fs::remove_all(root, ec);
    });
    const char *previous = std::getenv("HOME");
    const std::string saved = previous ? previous : "";
    ::setenv("HOME", link.c_str(), 1);
    std::shared_ptr<void> restoreHome(nullptr, [&](void *) {
        if (previous) {
            ::setenv("HOME", saved.c_str(), 1);
        } else {
            ::unsetenv("HOME");
        }
    });

    const auto text = withoutHome("in " + real.string() + "/a and " + link.string() + "/b");
    CHECK(text == "in ~/a and ~/b");
}
#endif

#if BOOST_OS_MACOS
namespace {

// A scorbitd running from a bundle in a temp dir; the signature check is the test's
class BundleUpdater : public TestableUpdater
{
public:
    BundleUpdater(NetBase &net, boost::filesystem::path binary, bool signatureOk = true)
        : TestableUpdater(net, false, "0.8.12", "test_platform")
        , m_binary {std::move(binary)}
        , m_signatureOk {signatureOk}
    {
    }
    mutable std::vector<boost::filesystem::path> verified;
    bool runningSigned = true;
    // The result of the n-th check, from 1; by default m_signatureOk
    std::function<bool(std::size_t)> checkResult;

protected:
    boost::filesystem::path getProcessExecutablePath() const override { return m_binary; }
    std::string runningRequirement(std::string &error) const override
    {
        if (!runningSigned) {
            error = "the running program has no designated requirement";
            return {};
        }
        return "test requirement";
    }
    BundleCheck checkAgainst(const std::string &requirement, std::string &error) const override
    {
        if (requirement != "test requirement") {
            error = "unexpected requirement: " + requirement;
            return nullptr;
        }
        return [this](const boost::filesystem::path &bundle, std::string &e) {
            verified.push_back(bundle);
            const bool ok = checkResult ? checkResult(verified.size()) : m_signatureOk;
            if (!ok) {
                e = "not signed as this one";
            }
            return ok;
        };
    }

private:
    boost::filesystem::path m_binary;
    bool m_signatureOk;
};

struct BundleFixture {
    boost::filesystem::path dir {boost::filesystem::temp_directory_path()
                                 / boost::filesystem::unique_path("test_bundle_%%%%-%%%%")};
    boost::filesystem::path bundle {dir / "Scorbit Helper.app"};
    boost::filesystem::path binary {bundle / "Contents" / "MacOS" / "scorbitd"};

    BundleFixture()
    {
        boost::filesystem::create_directories(binary.parent_path());
        std::ofstream(binary.string()) << "0.8.12";
        std::ofstream((bundle / "Contents" / "Info.plist").string()) << "0.8.12";
    }
    ~BundleFixture()
    {
        boost::system::error_code ec;
        boost::filesystem::remove_all(dir, ec);
    }
};

nlohmann::json bundleTrack(const std::string &version)
{
    return {{"id", "lab"},
            {"scorbitd",
             {{"version", version},
              {"assets_json",
               {{{"name", "scorbitd-" + version + "-test_platform.tar.gz"},
                 {"download_url", "https://example.com/helper.tgz"},
                 {"content_type", "application/gzip"},
                 {"size", -1}}}}}}};
}

} // namespace

TEST_CASE("A program in a bundle is updated by swapping in the whole new bundle")
{
    namespace fs = boost::filesystem;
    BundleFixture f;
    MockNetBase mockNet;
    ALLOW_CALL(mockNet, updateConfig(_, _, _, _, _));
    boost::asio::io_context io;
    std::vector<scorbit::EventType> types;
    auto events = std::make_shared<EventManager>(
            boost::asio::make_strand(io), [&](const EventBase &e) { types.push_back(e.type()); });

    SECTION("a good bundle is swapped in, and the update stays marked until this process ends")
    {
        REQUIRE_CALL(mockNet, download(false, _, "https://example.com/helper.tgz", _, _))
                .LR_SIDE_EFFECT(REQUIRE(createTarGz(
                        _4, {},
                        {{"Scorbit Helper.app/Contents/MacOS/scorbitd", "0.8.13"},
                         {"Scorbit Helper.app/Contents/Info.plist", "0.8.13"}}));
                                _2(Error::Success, "");)
                .TIMES(1);
        {
            BundleUpdater updater(mockNet, f.binary);
            updater.checkNewVersionAndUpdate(bundleTrack("0.8.13"), events);

            CHECK(readFile(f.binary) == "0.8.13");
            CHECK(readFile(f.bundle / "Contents" / "Info.plist") == "0.8.13");
            // Checked before the swap at the staging path, and after it at the real one
            REQUIRE(updater.verified.size() == 2);
            CHECK(updater.verified[1] == f.bundle);
            CHECK(scorbit::selfUpdateInProgress(f.binary.string()));
            // The marker set before the swap is cleared once it succeeded
            CHECK_FALSE(isSelfUpdateDirKept(f.bundle));
            CHECK_FALSE(scorbit::selfUpdateBlocked(f.binary.string()));
            // The old bundle is the backup, out of the way of anything scanning the bundle's dir
            CHECK(readFile(selfUpdateDir(f.bundle) / "new" / "Scorbit Helper.app" / "Contents"
                           / "MacOS" / "scorbitd")
                  == "0.8.12");
            CHECK_FALSE(fs::exists(f.dir / "Scorbit Helper.app.old"));
            CHECK_FALSE(fs::exists(f.dir / "Scorbit Helper.app.new"));

            // The host restarts on this
            io.run_for(std::chrono::milliseconds(50));
            CHECK(std::find(types.begin(), types.end(), scorbit::EventType::ScorbitdUpdated)
                  != types.end());

            // Another version before the restart waits for it, without a download
            FORBID_CALL(mockNet, download(false, _, _, _, _));
            updater.checkNewVersionAndUpdate(bundleTrack("0.8.14"), events);
            CHECK(readFile(f.binary) == "0.8.13");
        }

        // This process gone: no longer in progress, and the restarted one clears the directory
        CHECK_FALSE(scorbit::selfUpdateInProgress(f.binary.string()));
        CHECK(fs::exists(selfUpdateDir(f.bundle)));
        BundleUpdater restarted(mockNet, f.binary);
        restarted.checkNewVersionAndUpdate(bundleTrack("0.8.12"), nullptr);
        CHECK_FALSE(fs::exists(selfUpdateDir(f.bundle)));
    }

    SECTION("a bundle that fails its signature check leaves everything as it was")
    {
        REQUIRE_CALL(mockNet, download(false, _, _, _, _))
                .LR_SIDE_EFFECT(REQUIRE(createTarGz(
                        _4, {}, {{"Scorbit Helper.app/Contents/MacOS/scorbitd", "evil"}}));
                                _2(Error::Success, "");)
                .TIMES(1); // and not again: remembered as failed
        BundleUpdater updater(mockNet, f.binary, false);
        updater.checkNewVersionAndUpdate(bundleTrack("0.8.13"), events);
        updater.checkNewVersionAndUpdate(bundleTrack("0.8.13"), events);

        CHECK(readFile(f.binary) == "0.8.12");
        CHECK_FALSE(fs::exists(selfUpdateDir(f.bundle)));
        CHECK_FALSE(scorbit::selfUpdateInProgress(f.binary.string()));
        CHECK_FALSE(scorbit::selfUpdateBlocked(f.binary.string()));
        io.run_for(std::chrono::milliseconds(50));
        CHECK(types.empty());
    }

    SECTION("an unsigned running program downloads nothing")
    {
        FORBID_CALL(mockNet, download(false, _, _, _, _));
        BundleUpdater updater(mockNet, f.binary);
        updater.runningSigned = false;
        updater.checkNewVersionAndUpdate(bundleTrack("0.8.13"), events);
        CHECK(readFile(f.binary) == "0.8.12");
        CHECK_FALSE(fs::exists(selfUpdateDir(f.bundle)));
    }

    SECTION("a bundle another live process is updating downloads nothing")
    {
        std::string error;
        const auto other = SelfUpdateLock::acquire(selfUpdateDir(f.bundle), error);
        REQUIRE(other);
        FORBID_CALL(mockNet, download(false, _, _, _, _));
        BundleUpdater updater(mockNet, f.binary);
        updater.checkNewVersionAndUpdate(bundleTrack("0.8.13"), events);
        CHECK(readFile(f.binary) == "0.8.12");
    }

    SECTION("an original stranded by another process during the download is left untouched")
    {
        const auto stranded = selfUpdateDir(f.bundle) / "new" / "Scorbit Helper.app";
        REQUIRE_CALL(mockNet, download(false, _, _, _, _))
                .LR_SIDE_EFFECT(
                        // That process swapped, failed to swap back, marked the dir and exited
                        fs::create_directories(stranded / "Contents");
                        std::ofstream((stranded / "Contents" / "Info.plist").string()) << "orig";
                        REQUIRE(markSelfUpdateDirKept(f.bundle, "test requirement"));
                        REQUIRE(createTarGz(
                                _4, {},
                                {{"Scorbit Helper.app/Contents/MacOS/scorbitd", "0.8.13"}}));
                        _2(Error::Success, "");)
                .TIMES(1);
        BundleUpdater updater(mockNet, f.binary);
        updater.checkNewVersionAndUpdate(bundleTrack("0.8.13"), events);

        CHECK(readFile(f.binary) == "0.8.12");
        CHECK(updater.verified.empty());
        CHECK(readFile(stranded / "Contents" / "Info.plist") == "orig");
        CHECK(isSelfUpdateDirKept(f.bundle));
        CHECK(scorbit::selfUpdateBlocked(f.binary.string()));
    }

    SECTION("when swapping back fails, the original is kept and no update runs again")
    {
        REQUIRE_CALL(mockNet, download(false, _, _, _, _))
                .LR_SIDE_EFFECT(REQUIRE(createTarGz(
                        _4, {}, {{"Scorbit Helper.app/Contents/MacOS/scorbitd", "0.8.13"}}));
                                _2(Error::Success, "");)
                .TIMES(1);
        const auto staging = selfUpdateDir(f.bundle) / "new";
        {
            BundleUpdater updater(mockNet, f.binary);
            // The swapped-in bundle fails its check, and its directory can't be renamed in any
            // more, so the swap back fails
            updater.checkResult = [&](std::size_t n) {
                // Marked after the new bundle's check, before anything moved
                CHECK(isSelfUpdateDirKept(f.bundle) == (n == 2));
                if (n == 2) {
                    fs::permissions(staging, fs::owner_read | fs::owner_exe);
                    return false;
                }
                return true;
            };
            updater.checkNewVersionAndUpdate(bundleTrack("0.8.13"), events);
            fs::permissions(staging, fs::owner_all);

            CHECK(readFile(staging / "Scorbit Helper.app" / "Contents" / "MacOS" / "scorbitd")
                  == "0.8.12");
            CHECK(isSelfUpdateDirKept(f.bundle));
        }

        // After this process: no longer in progress, but blocked for good
        CHECK_FALSE(scorbit::selfUpdateInProgress(f.binary.string()));
        CHECK(scorbit::selfUpdateBlocked(f.binary.string()));

        // Not removed at the next start, and nothing downloaded while it is there
        removeStaleSelfUpdateDir(f.bundle);
        CHECK(fs::exists(staging / "Scorbit Helper.app"));
        FORBID_CALL(mockNet, download(false, _, _, _, _));
        BundleUpdater restarted(mockNet, f.binary);
        // The bundle in place still fails, so the start doesn't clear the block
        restarted.checkResult = [](std::size_t) { return false; };
        restarted.checkNewVersionAndUpdate(bundleTrack("0.8.14"), events);
        CHECK(fs::exists(staging / "Scorbit Helper.app"));
        CHECK(scorbit::selfUpdateBlocked(f.binary.string()));
    }

    SECTION("an archive without this bundle at its top level is refused")
    {
        REQUIRE_CALL(mockNet, download(false, _, _, _, _))
                .LR_SIDE_EFFECT(REQUIRE(createTarGz(
                        _4, {}, {{"Other.app/Contents/MacOS/scorbitd", "0.8.13"}}));
                                _2(Error::Success, "");)
                .TIMES(1);
        BundleUpdater updater(mockNet, f.binary);
        updater.checkNewVersionAndUpdate(bundleTrack("0.8.13"), events);

        CHECK(readFile(f.binary) == "0.8.12");
        CHECK(updater.verified.empty());
        CHECK_FALSE(fs::exists(selfUpdateDir(f.bundle)));
    }

    // Never the scorbit_update directory inside the bundle, which macOS refuses
    CHECK_FALSE(fs::exists(f.binary.parent_path() / "scorbit_update"));
}

TEST_CASE("A bundle that can't be written is refused before downloading, and logged once")
{
    namespace fs = boost::filesystem;
    BundleFixture f;
    MockNetBase mockNet;
    boost::asio::io_context io;
    auto events =
            std::make_shared<EventManager>(boost::asio::make_strand(io), [](const EventBase &) {});
    std::vector<std::string> sent;
    ALLOW_CALL(mockNet, updateConfig(_, _, _, _, _))
            .LR_SIDE_EFFECT(sent.push_back(_4.value_or("")));
    BundleUpdater updater(mockNet, f.binary);
    fs::permissions(f.dir, fs::owner_read | fs::owner_exe);
    std::shared_ptr<void> restore(nullptr, [&](void *) { fs::permissions(f.dir, fs::owner_all); });

    {
        FORBID_CALL(mockNet, download(false, _, _, _, _));
        updater.checkNewVersionAndUpdate(bundleTrack("0.8.13"), events);
        updater.checkNewVersionAndUpdate(bundleTrack("0.8.13"), events);
        // Sent once for this version, not on every track fetch
        REQUIRE(sent.size() == 1);
        CHECK(sent[0].find("can't write in") != std::string::npos);

        // Another version is reported again
        updater.checkNewVersionAndUpdate(bundleTrack("0.8.14"), events);
        CHECK(sent.size() == 2);

        // A recheck is told why, and logs again
        std::vector<std::pair<scorbit::RecheckResult, std::string>> results;
        updater.checkNewVersionAndUpdate(bundleTrack("0.8.14"), events,
                                         [&](scorbit::RecheckResult r, const std::string &d) {
                                             results.emplace_back(r, d);
                                         });
        REQUIRE(results.size() == 1);
        CHECK(results[0].first == scorbit::RecheckResult::Failed);
        CHECK(results[0].second.find("can't write in") != std::string::npos);
        CHECK(sent.size() == 3);
        CHECK(updater.verified.empty());
    }

    // The cause fixed: the next track fetch updates
    fs::permissions(f.dir, fs::owner_all);
    REQUIRE_CALL(mockNet, download(false, _, _, _, _))
            .LR_SIDE_EFFECT(REQUIRE(createTarGz(
                    _4, {}, {{"Scorbit Helper.app/Contents/MacOS/scorbitd", "0.8.14"}}));
                            _2(Error::Success, "");)
            .TIMES(1);
    updater.checkNewVersionAndUpdate(bundleTrack("0.8.14"), events);
    CHECK(readFile(f.binary) == "0.8.14");
}

TEST_CASE("A refusal names the home folder as ~ in the report and the recheck")
{
    namespace fs = boost::filesystem;
    BundleFixture f;
    const char *previous = std::getenv("HOME");
    const std::string saved = previous ? previous : "";
    ::setenv("HOME", f.dir.c_str(), 1);
    std::shared_ptr<void> restoreHome(nullptr, [&](void *) {
        if (previous) {
            ::setenv("HOME", saved.c_str(), 1);
        } else {
            ::unsetenv("HOME");
        }
    });
    MockNetBase mockNet;
    std::vector<std::string> sent;
    ALLOW_CALL(mockNet, updateConfig(_, _, _, _, _))
            .LR_SIDE_EFFECT(sent.push_back(_4.value_or("")));
    FORBID_CALL(mockNet, download(false, _, _, _, _));
    BundleUpdater updater(mockNet, f.binary);
    fs::permissions(f.dir, fs::owner_read | fs::owner_exe);
    std::shared_ptr<void> restore(nullptr, [&](void *) { fs::permissions(f.dir, fs::owner_all); });

    std::vector<std::string> reasons;
    updater.checkNewVersionAndUpdate(
            bundleTrack("0.8.13"), nullptr,
            [&](scorbit::RecheckResult, const std::string &d) { reasons.push_back(d); });
    REQUIRE(sent.size() == 1);
    REQUIRE(reasons.size() == 1);
    for (const auto &text : {sent[0], reasons[0]}) {
        CHECK(text.find("can't write in ~:") != std::string::npos);
        CHECK(text.find(f.dir.string()) == std::string::npos);
    }
}

TEST_CASE("A swap cut short is cleared at the next start if the bundle in place passes")
{
    namespace fs = boost::filesystem;
    BundleFixture f;
    MockNetBase mockNet;
    ALLOW_CALL(mockNet, updateConfig(_, _, _, _, _));
    FORBID_CALL(mockNet, download(false, _, _, _, _));
    const auto dir = selfUpdateDir(f.bundle);
    const auto other = dir / "new" / "Scorbit Helper.app" / "Contents" / "MacOS" / "scorbitd";

    // What a process killed mid-swap leaves: the lock free, the marker and requirement written
    const auto leaveInterrupted = [&](const std::string &inPlace, const std::string &inNew) {
        fs::create_directories(other.parent_path());
        std::ofstream(other.string()) << inNew;
        std::ofstream(f.binary.string()) << inPlace;
        REQUIRE(markSelfUpdateDirKept(f.bundle, "test requirement"));
        REQUIRE(scorbit::selfUpdateBlocked(f.binary.string()));
    };

    BundleUpdater restarted(mockNet, f.binary);

    SECTION("killed before the swap: the old bundle is in place")
    {
        leaveInterrupted("0.8.12", "0.8.13");
        restarted.checkNewVersionAndUpdate(bundleTrack("0.8.12"), nullptr);
        REQUIRE(restarted.verified == std::vector<fs::path> {f.bundle});
        CHECK_FALSE(scorbit::selfUpdateBlocked(f.binary.string()));
        CHECK_FALSE(fs::exists(dir));
        CHECK(readFile(f.binary) == "0.8.12");
    }

    SECTION("killed after a good swap, before the marker was cleared")
    {
        leaveInterrupted("0.8.13", "0.8.12");
        restarted.checkNewVersionAndUpdate(bundleTrack("0.8.12"), nullptr);
        CHECK_FALSE(scorbit::selfUpdateBlocked(f.binary.string()));
        CHECK_FALSE(fs::exists(dir));
        CHECK(readFile(f.binary) == "0.8.13");
    }

    SECTION("the bundle in place fails its check: still blocked, nothing removed")
    {
        leaveInterrupted("0.8.13", "0.8.12");
        restarted.checkResult = [](std::size_t) { return false; };
        restarted.checkNewVersionAndUpdate(bundleTrack("0.8.12"), nullptr);
        CHECK(scorbit::selfUpdateBlocked(f.binary.string()));
        CHECK(fs::exists(other));
    }

    SECTION("a live process owns the directory: left alone")
    {
        leaveInterrupted("0.8.12", "0.8.13");
        std::string error;
        const auto live = SelfUpdateLock::acquire(dir, error);
        REQUIRE(live);
        restarted.checkNewVersionAndUpdate(bundleTrack("0.8.12"), nullptr);
        CHECK(restarted.verified.empty());
        CHECK(scorbit::selfUpdateBlocked(f.binary.string()));
    }
}
#endif

TEST_CASE("Updater relies on host-based internal download auth (not device provider)")
{
    // Real Net attaches auth to same-host downloads for SDK tarball URLs. Non-Scorbitron
    // clients must still be treated as internal when the asset URL is on the API host;
    // see isInternalDownloadForAuth in net_util.
    DeviceInfo nonScorbit;
    nonScorbit.provider = "not_scorbitron";

    const std::string apiBase = "https://api.scorbit.io:443";
    CHECK(isInternalDownloadForAuth(
            "https://api.scorbit.io/v2/releases/scorbit_sdk-1.0.2-testarch_testabi.tgz", apiBase,
            nonScorbit));
}

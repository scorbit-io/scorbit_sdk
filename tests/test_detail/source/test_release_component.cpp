/*
 * Scorbit SDK
 *
 * (c) 2026 Spinner Systems, Inc. (DBA Scorbit), scorbit.io, All Rights Reserved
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

// Release track components the host installs itself: each declared key is handed over, as the
// server sent it, after every read of the release track.

#include "net.h"
#include "device_info.h"
#include <scorbit_sdk/scorbit_sdk.h>
#include <boost/asio/io_context.hpp>
#include <boost/asio/strand.hpp>
#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>
#include <chrono>
#include <string>
#include <utility>
#include <vector>

using namespace scorbit;
using namespace scorbit::detail;
using json = nlohmann::json;
using namespace std::chrono_literals;

namespace {

struct IoHolder {
    boost::asio::io_context io;
};

DeviceInfo declaring(std::vector<std::string> keys)
{
    DeviceInfo info;
    info.releaseComponents = std::move(keys);
    info.scorbitdVersion = "0.8.7";
    return info;
}

/// A Net that records the ReleaseComponent events it raises.
struct ComponentNet : IoHolder, Net {
    explicit ComponentNet(DeviceInfo info)
        : Net(std::move(info), {})
    {
        NetTestAccess::setEventManager(
                *this, std::make_shared<EventManager>(
                               boost::asio::make_strand(io), [this](const EventBase &event) {
                                   std::string key;
                                   std::string component;
                                   if (Event(&event).eventReleaseComponent(key, component)) {
                                       raised.emplace_back(key, component);
                                   }
                               }));
    }

    /// A release track reply, read as the SDK reads every one, then the events it raised.
    void read(Error error, const std::string &reply, RecheckCallback report = {})
    {
        NetTestAccess::checkReleaseTrackReply(*this, error, reply, report);
        io.run_for(50ms);
        io.restart();
    }

    // A recheck's PATCH and track read are recorded, so a test can answer them itself
    void sendScorbitronObjectThen(
            std::function<void(bool sent, const std::string &reply)> after) override
    {
        patches.push_back(std::move(after));
    }
    void requestReleaseTrackFor(std::string, RecheckCallback report) override
    {
        trackReads.push_back(std::move(report));
    }

    std::vector<std::pair<std::string, std::string>> raised;
    std::vector<std::function<void(bool, const std::string &)>> patches;
    std::vector<RecheckCallback> trackReads;
};

const json COMPANION = {
        {"version", "2.2.16"},
        {"assets",
         {{{"name", "companion_2.2.16_arm64.deb"},
           {"download_url", "https://api.example.com/api/v2/companion/2.2.16/assets/x.deb"},
           {"size", 123456},
           {"sha256", "ab12"}}}}};

/// A track that offers only what each test adds; the SDK's own update finds nothing to do.
json track(json extra = json::object())
{
    json t {{"id", "lab"}, {"scorbitd", {{"version", "0.8.7"}, {"assets_json", json::array()}}}};
    t.update(extra);
    return t;
}

} // namespace

TEST_CASE("The declared release components are kept in order, once each")
{
    auto *config = sb_config_create();
    sb_config_add_release_component(config, "companion");
    sb_config_add_release_component(config, "other");
    sb_config_add_release_component(config, "companion");
    sb_config_add_release_component(config, "");
    sb_config_add_release_component(config, nullptr);
    const DeviceInfo info = static_cast<DeviceInfo &>(*config);
    sb_config_destroy(config);
    CHECK(info.releaseComponents == std::vector<std::string> {"companion", "other"});
}

TEST_CASE("The keys the SDK updates itself can't be declared, so they are never handed over")
{
    auto *config = sb_config_create();
    sb_config_add_release_component(config, "sdk");
    sb_config_add_release_component(config, "scorbitd");
    sb_config_add_release_component(config, "companion");
    const DeviceInfo info = static_cast<DeviceInfo &>(*config);
    sb_config_destroy(config);
    REQUIRE(info.releaseComponents == std::vector<std::string> {"companion"});

    ComponentNet net(info);
    net.read(Error::Success, track({{"companion", COMPANION}}).dump());
    REQUIRE(net.raised.size() == 1);
    CHECK(net.raised[0].first == "companion");
}

TEST_CASE("Each declared key is handed over as the server sent it, or empty when absent")
{
    ComponentNet net(declaring({"companion", "missing", "nulled"}));
    net.read(Error::Success, track({{"companion", COMPANION}, {"nulled", nullptr}}).dump());

    REQUIRE(net.raised.size() == 3);
    CHECK(net.raised[0].first == "companion");
    CHECK(json::parse(net.raised[0].second) == COMPANION);
    CHECK(net.raised[1] == std::pair<std::string, std::string> {"missing", ""});
    CHECK(net.raised[2] == std::pair<std::string, std::string> {"nulled", ""});
}

TEST_CASE("A key the host did not declare is never handed over")
{
    ComponentNet none(declaring({}));
    none.read(Error::Success, track({{"companion", COMPANION}}).dump());
    CHECK(none.raised.empty());

    ComponentNet other(declaring({"other"}));
    other.read(Error::Success, track({{"companion", COMPANION}}).dump());
    REQUIRE(other.raised.size() == 1);
    CHECK(other.raised[0] == std::pair<std::string, std::string> {"other", ""});
}

TEST_CASE("The component is handed over on every read, not only when it changes")
{
    ComponentNet net(declaring({"companion"}));
    const auto reply = track({{"companion", COMPANION}}).dump();
    net.read(Error::Success, reply);
    net.read(Error::Success, reply);
    REQUIRE(net.raised.size() == 2);
    CHECK(net.raised[0] == net.raised[1]);
}

TEST_CASE("A track that could not be read or understood hands nothing over")
{
    ComponentNet net(declaring({"companion"}));
    net.read(Error::ApiError, "");
    net.read(Error::Success, "not json");
    CHECK(net.raised.empty());

    // A reply that is JSON but not an object still says there is nothing to install
    net.read(Error::Success, "[]");
    REQUIRE(net.raised.size() == 1);
    CHECK(net.raised[0] == std::pair<std::string, std::string> {"companion", ""});
}

TEST_CASE("A recheck hands the component over as well as answering the recheck")
{
    ComponentNet net(declaring({"companion"}));
    std::vector<RecheckResult> answers;
    net.recheckReleaseTrack(
            [&answers](RecheckResult result, const std::string &) { answers.push_back(result); });
    REQUIRE(net.patches.size() == 1);
    net.patches[0](
            true,
            R"({"release_track":{"id":"lab","url":"https://example.com/release-tracks/lab/"}})");
    REQUIRE(net.trackReads.size() == 1);

    net.read(Error::Success, track({{"companion", COMPANION}}).dump(), net.trackReads[0]);
    CHECK(answers == std::vector<RecheckResult> {RecheckResult::UpToDate});
    REQUIRE(net.raised.size() == 1);
    CHECK(json::parse(net.raised[0].second) == COMPANION);
}

TEST_CASE("sb_event_release_component reads only its own event")
{
    const ReleaseComponentEvent component("companion", COMPANION.dump());
    const char *key = nullptr;
    const char *componentJson = nullptr;
    REQUIRE(sb_event_release_component(&component, &key, &componentJson));
    CHECK(std::string(key) == "companion");
    CHECK(json::parse(componentJson) == COMPANION);

    const PrepareRunRequestedEvent other("run", "{}");
    CHECK_FALSE(sb_event_release_component(&other, &key, &componentJson));
    CHECK_FALSE(sb_event_release_component(nullptr, &key, &componentJson));
    CHECK_FALSE(sb_event_release_component(&component, nullptr, &componentJson));
}

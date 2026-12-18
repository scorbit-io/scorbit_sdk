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

// A challenge reveal (solo.reveal on control_machine:) reaches the app unparsed, once per id.

#include "net.h"
#include "game_data.h"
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

namespace {

constexpr auto VM = "7a1c9e52-0d3b-4f6a-9c11-5e2b8d4f0a77";
constexpr auto SESSION = "11111111-2222-3333-4444-555555555555";
constexpr auto EARLIER = "66666666-7777-8888-9999-000000000000";
constexpr auto LATER = "aaaaaaaa-bbbb-cccc-dddd-eeeeeeeeeeee";

/// A Net whose events run on a local io_context, recording the reveals it raises; an unprovisioned
/// Net never starts its worker. io is declared first so it outlives the net's event manager.
struct RevealNet {
    boost::asio::io_context io;
    std::vector<std::pair<std::string, std::string>> reveals;
    int other = 0;
    Net net {DeviceInfo {}, {}};

    RevealNet()
    {
        auto onEvent = [this](const EventBase &base) {
            const Event event(&base);
            std::string vm;
            std::string doc;
            if (event.getChallengeReveal(vm, doc)) {
                reveals.emplace_back(vm, doc);
            } else {
                ++other;
            }
        };
        NetTestAccess::setEventManager(
                net, std::make_shared<EventManager>(boost::asio::make_strand(io), onEvent));
        // The game the reveals follow: finished, its final update answered
        play(1, SESSION);
        finish(1);
        NetTestAccess::eraseFinishedSession(net, 1);
    }

    /// Game @p id starts and its session gets @p uuid (empty: none yet).
    void play(int id, const std::string &uuid)
    {
        GameData data;
        data.id = id;
        data.isGameActive = true;
        net.sessionCreate(data, GameStartOrigin::StartButton, {});
        NetTestAccess::seedGameSession(net, id, uuid, true);
    }
    /// Game @p id ends, through the game data path the host's last commit takes.
    void finish(int id)
    {
        GameData data;
        data.id = id;
        data.isGameActive = false;
        NetTestAccess::applyGameData(net, data, {});
    }

    void publish(const std::string &channel, const json &data)
    {
        NetTestAccess::handlePublication(net, channel, data);
    }
    void publish(const json &data) { publish(std::string("control_machine:") + VM, data); }
    void drain()
    {
        io.restart(); // an earlier drain that ran out of work left it stopped
        io.run_for(std::chrono::milliseconds(50));
    }
};

json reveal(json revealId, const std::string &session = SESSION)
{
    json payload = {{"type", "solo.reveal"},
                    {"kind", "challenge"},
                    {"session", session},
                    {"position", 1},
                    {"lines", json::array({{{"tier", "beat"},
                                            {"line", "par"},
                                            {"target", 23058984},
                                            {"fee_cents", 200},
                                            {"prize_cents", 400},
                                            {"prize_kind", "cash"},
                                            {"prize_text", "$4"}}})},
                    {"final_score", 21500000},
                    {"near_miss_by", 1558984},
                    {"expires_at", 1797598500}};
    if (!revealId.is_null()) {
        payload["reveal_id"] = std::move(revealId);
    }
    return {{"type", "solo.reveal"}, {"payload", std::move(payload)}};
}

} // namespace

TEST_CASE("A challenge reveal reaches the app whole, with the venue machine from the channel")
{
    RevealNet n;
    const auto data = reveal("r-1");
    n.publish(data);
    n.drain();
    REQUIRE(n.reveals.size() == 1);
    CHECK(n.reveals[0].first == VM);
    CHECK(json::parse(n.reveals[0].second) == data);
    CHECK(n.other == 0);
}

TEST_CASE("A challenge reveal is raised once per reveal_id")
{
    RevealNet n;
    n.publish(reveal("r-1"));
    n.publish(reveal("r-1")); // a redelivery after a reconnect
    n.publish(reveal("r-2"));
    n.publish(reveal(7));
    n.publish(reveal(7));
    n.drain();
    REQUIRE(n.reveals.size() == 3);
    CHECK(json::parse(n.reveals[0].second)["payload"]["reveal_id"] == "r-1");
    CHECK(json::parse(n.reveals[1].second)["payload"]["reveal_id"] == "r-2");
    CHECK(json::parse(n.reveals[2].second)["payload"]["reveal_id"] == 7);
}

TEST_CASE("A challenge reveal without a reveal_id is passed on every time")
{
    RevealNet n;
    n.publish(reveal(nullptr));
    n.publish(reveal(nullptr));
    n.drain();
    CHECK(n.reveals.size() == 2);
}

TEST_CASE("A challenge reveal without a venue machine or a payload object raises nothing")
{
    RevealNet n;
    n.publish("control_machine", reveal("r-1"));
    n.publish(json {{"type", "solo.reveal"}, {"kind", "challenge"}, {"reveal_id", "r-2"}});
    n.publish(json {{"type", "solo.reveal"}, {"payload", "r-3"}});
    n.drain();
    CHECK(n.reveals.empty());
    CHECK(n.other == 0);

    // The one without a venue machine was not remembered as raised
    n.publish(reveal("r-1"));
    n.drain();
    CHECK(n.reveals.size() == 1);
}

TEST_CASE("sb_event_challenge_reveal reads only its own event")
{
    const VenueMachineDocumentEvent reveal(EventType::ChallengeRevealReceived, VM, "{\"a\":1}");
    const VenueMachineDocumentEvent lobby(EventType::LobbyReceived, VM, "{}");
    const char *vm = nullptr;
    const char *doc = nullptr;

    REQUIRE(sb_event_challenge_reveal(&reveal, &vm, &doc));
    CHECK(std::string(vm) == VM);
    CHECK(std::string(doc) == "{\"a\":1}");
    CHECK_FALSE(sb_event_challenge_reveal(&lobby, &vm, &doc));
    CHECK_FALSE(sb_event_lobby(&reveal, &vm, &doc));
    CHECK_FALSE(sb_event_challenge_reveal(nullptr, &vm, &doc));
    CHECK_FALSE(sb_event_challenge_reveal(&reveal, nullptr, &doc));
    CHECK_FALSE(sb_event_challenge_reveal(&reveal, &vm, nullptr));
}

TEST_CASE("A challenge reveal is raised only for the last game this process finished")
{
    RevealNet n;
    n.publish(reveal("r-1", EARLIER)); // a game before the last one
    n.publish(reveal("r-2", ""));
    n.publish(reveal("r-3", SESSION));
    n.drain();
    REQUIRE(n.reveals.size() == 1);
    CHECK(json::parse(n.reveals[0].second)["payload"]["reveal_id"] == "r-3");

    // A later game that finished, its final update not yet answered, is the last one at once
    n.play(2, LATER);
    n.finish(2);
    n.publish(reveal("r-4", SESSION));
    n.publish(reveal("r-5", LATER));
    n.drain();
    REQUIRE(n.reveals.size() == 2);
    CHECK(json::parse(n.reveals[1].second)["payload"]["reveal_id"] == "r-5");
}

TEST_CASE("A challenge reveal is dropped while a later game is running")
{
    RevealNet n;
    n.play(2, LATER);
    n.publish(reveal("r-1", SESSION));
    n.drain();
    CHECK(n.reveals.empty());
}

TEST_CASE("An earlier game whose final update failed doesn't block later reveals")
{
    RevealNet n;
    // Game 2 finishes but its final update never succeeds, so its session stays held
    n.play(2, EARLIER);
    n.finish(2);
    n.play(3, LATER);
    n.finish(3);
    NetTestAccess::eraseFinishedSession(n.net, 3);
    n.publish(reveal("r-1", LATER));
    n.drain();
    CHECK(n.reveals.size() == 1);
}

TEST_CASE("A finished game with no session uuid yet makes reveals for the game before it stale")
{
    RevealNet n;
    n.play(2, "");
    n.finish(2);
    n.publish(reveal("r-1", SESSION));
    n.drain();
    CHECK(n.reveals.empty());
}

TEST_CASE("A challenge reveal whose session is not a string raises nothing, and doesn't throw")
{
    RevealNet n;
    auto numeric = reveal("r-1");
    numeric["payload"]["session"] = 5;
    auto null = reveal("r-2");
    null["payload"]["session"] = nullptr;
    CHECK_NOTHROW(n.publish(numeric));
    CHECK_NOTHROW(n.publish(null));
    n.drain();
    CHECK(n.reveals.empty());
}

TEST_CASE("A challenge reveal after a restart, with no game finished, raises nothing")
{
    boost::asio::io_context io;
    int raised = 0;
    Net net {DeviceInfo {}, {}};
    NetTestAccess::setEventManager(
            net, std::make_shared<EventManager>(boost::asio::make_strand(io),
                                                [&raised](const EventBase &) { ++raised; }));
    NetTestAccess::handlePublication(net, std::string("control_machine:") + VM, reveal("r-1"));
    io.run_for(std::chrono::milliseconds(50));
    CHECK(raised == 0);
}

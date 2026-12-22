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

// Support logging reaches the host from a control signal and from each config reply; a device's
// own diagnostics request raises the same event a Scorbit request does, rate-limited.

#include "net.h"
#include "support_logging.h"
#include <scorbit_sdk/scorbit_sdk.h>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/read_until.hpp>
#include <boost/asio/strand.hpp>
#include <boost/asio/streambuf.hpp>
#include <boost/asio/write.hpp>
#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>
#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using namespace scorbit;
using namespace scorbit::detail;
using json = nlohmann::json;

namespace {

// Far enough ahead that the test never sees it pass
constexpr std::int64_t FUTURE = 4102444800; // 2100-01-01
constexpr std::int64_t PAST = 1000000000;   // 2001-09-09

json signal(json metadata, std::string name = "scorbitronSupportLogging")
{
    json message = {{"type", "action"},
                    {"payload", {{"name", std::move(name)}, {"method", "SIGNAL"}}}};
    if (!metadata.is_discarded()) {
        message["metadata"] = std::move(metadata);
    }
    return message;
}

/// A Net whose events run on a local io_context; io is declared first so it outlives the net's
/// event manager. An unprovisioned Net never starts its worker.
struct SupportNet {
    boost::asio::io_context io;
    std::vector<std::pair<bool, std::int64_t>> logging;
    std::vector<bool> uploads; // includeRecordings of each DiagnosticsUploadRequested
    int other = 0;
    Net net;

    explicit SupportNet(DeviceInfo info = {})
        : net {std::move(info), {}}
    {
        auto onEvent = [this](const EventBase &base) {
            const Event event(&base);
            bool enabled = false;
            std::int64_t until = -1;
            bool recordings = true;
            if (event.getSupportLogging(enabled, until)) {
                logging.emplace_back(enabled, until);
            } else if (event.getDiagnosticsUploadRequested(recordings)) {
                uploads.push_back(recordings);
            } else {
                ++other;
            }
        };
        NetTestAccess::setEventManager(
                net, std::make_shared<EventManager>(boost::asio::make_strand(io), onEvent));
    }

    void handle(const json &message) { NetTestAccess::handleControlScorbitron(net, message); }
    void config(const json &reply)
    {
        NetTestAccess::configReplyAt(net, reply.dump(), NetTestAccess::machineGen(net));
    }
    void drain()
    {
        io.restart();
        io.run_for(std::chrono::milliseconds(50));
    }
};

/// Answers the nth request on a local port with the nth body, so the real config GET runs.
class ConfigServer
{
    using tcp = boost::asio::ip::tcp;

public:
    explicit ConfigServer(std::vector<std::string> bodies)
        : m_bodies {std::move(bodies)}
    {
        accept();
        m_thread = std::thread([this] { m_io.run(); });
    }
    ~ConfigServer()
    {
        m_io.stop();
        m_thread.join();
    }

    DeviceInfo device() const
    {
        DeviceInfo info;
        info.hostname = "http://127.0.0.1:" + std::to_string(m_acceptor.local_endpoint().port());
        return info;
    }

private:
    void accept()
    {
        m_acceptor.async_accept([this](boost::system::error_code ec, tcp::socket s) {
            if (ec || m_next == m_bodies.size()) {
                return;
            }
            const auto &body = m_bodies[m_next++];
            auto reply = std::make_shared<std::string>(
                    "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: "
                    + std::to_string(body.size()) + "\r\n\r\n" + body);
            auto socket = std::make_shared<tcp::socket>(std::move(s));
            auto request = std::make_shared<boost::asio::streambuf>();
            boost::asio::async_read_until(
                    *socket, *request, "\r\n\r\n",
                    [socket, request, reply](boost::system::error_code ec, std::size_t) {
                        if (!ec) {
                            boost::asio::async_write(
                                    *socket, boost::asio::buffer(*reply),
                                    [socket, reply](boost::system::error_code, std::size_t) {});
                        }
                    });
            accept();
        });
    }

    std::vector<std::string> m_bodies;
    std::size_t m_next {0};
    boost::asio::io_context m_io;
    tcp::acceptor m_acceptor {m_io, {boost::asio::ip::make_address("127.0.0.1"), 0}};
    std::thread m_thread;
};

} // namespace

TEST_CASE("A support logging until is on while ahead, and off when null or passed")
{
    const auto on = parseSupportLogging(json(FUTURE), 2000);
    REQUIRE(on);
    CHECK(on->enabled);
    CHECK(on->until == FUTURE);

    const auto off = parseSupportLogging(json(nullptr), 2000);
    REQUIRE(off);
    CHECK_FALSE(off->enabled);
    CHECK(off->until == 0);

    // A time that has passed, or is now, is off: the api never sends one, but a clock may differ
    for (const std::int64_t until : {std::int64_t {1999}, std::int64_t {2000}}) {
        const auto passed = parseSupportLogging(json(until), 2000);
        REQUIRE(passed);
        CHECK_FALSE(passed->enabled);
        CHECK(passed->until == 0);
    }

    CHECK_FALSE(parseSupportLogging(json("4102444800"), 2000));
    CHECK_FALSE(parseSupportLogging(json(4102444800.5), 2000));
    CHECK_FALSE(parseSupportLogging(json::object(), 2000));
    CHECK_FALSE(parseSupportLogging(json(true), 2000));
    // Past int64: garbage, not a negative time that reads as off
    CHECK_FALSE(parseSupportLogging(json(std::uint64_t {18446744073709551615ULL}), 2000));
    const auto maxed = parseSupportLogging(json(std::uint64_t {9223372036854775807ULL}), 2000);
    REQUIRE(maxed);
    CHECK(maxed->enabled);
}

TEST_CASE("The support logging signal raises the state it carries, on and then off")
{
    SupportNet n;
    n.handle(signal({{"until", FUTURE}}));
    n.handle(signal({{"until", nullptr}}));
    n.handle(signal({{"until", PAST}}));
    n.drain();

    REQUIRE(n.logging.size() == 3);
    CHECK(n.logging[0] == std::make_pair(true, FUTURE));
    CHECK(n.logging[1] == std::make_pair(false, std::int64_t {0}));
    CHECK(n.logging[2] == std::make_pair(false, std::int64_t {0}));
    CHECK(n.uploads.empty());
    CHECK(n.other == 0);
}

TEST_CASE("A support logging signal without a valid until raises nothing")
{
    SupportNet n;
    n.handle(signal(json::value_t::discarded));                  // no metadata
    n.handle(signal(json::object()));                            // no until
    n.handle(signal({{"until", "soon"}}));                       // not a time
    n.handle(signal(json::array({FUTURE})));                     // metadata not an object
    n.handle(signal({{"until", FUTURE}}, "scorbitronLiveDmdX")); // another signal
    n.drain();

    CHECK(n.logging.empty());
    CHECK(n.uploads.empty());
}

TEST_CASE("Each config reply carrying support logging raises its state, so a restart resyncs")
{
    SupportNet n;
    n.config({{"config", json::object()}, {"support_logging_until", FUTURE}});
    n.config({{"config", json::object()}, {"support_logging_until", FUTURE}}); // the same again
    n.config({{"config", json::object()}, {"support_logging_until", nullptr}});
    n.drain();

    REQUIRE(n.logging.size() == 3);
    CHECK(n.logging[0] == std::make_pair(true, FUTURE));
    CHECK(n.logging[1] == std::make_pair(true, FUTURE));
    CHECK(n.logging[2] == std::make_pair(false, std::int64_t {0}));
}

TEST_CASE("A config reply sent before a support logging signal does not undo it")
{
    SupportNet n;
    const auto before = NetTestAccess::supportSignals(n.net);
    n.handle(signal({{"until", FUTURE}}));
    // Requested before the signal, so the api may have read the state the signal replaced
    NetTestAccess::configReplyAt(n.net, json {{"support_logging_until", nullptr}}.dump(),
                                 NetTestAccess::machineGen(n.net), before);
    // One requested after it carries the newer state again
    n.config({{"support_logging_until", nullptr}});
    n.drain();

    REQUIRE(n.logging.size() == 2);
    CHECK(n.logging[0] == std::make_pair(true, FUTURE));
    CHECK(n.logging[1] == std::make_pair(false, std::int64_t {0}));
}

TEST_CASE("A support logging signal that arrives while a stale config reply is handled wins")
{
    SupportNet n;
    const auto before = NetTestAccess::supportSignals(n.net);
    const auto gen = NetTestAccess::machineGen(n.net);
    std::thread config;
    // The reply is current when its handling starts; the signal lands before it can raise
    NetTestAccess::supportSignalAfter(n.net, {true, FUTURE}, [&] {
        config = std::thread([&] {
            NetTestAccess::configReplyAt(n.net, json {{"support_logging_until", nullptr}}.dump(),
                                         gen, before);
        });
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    });
    config.join();
    n.drain();

    REQUIRE(n.logging.size() == 1);
    CHECK(n.logging[0] == std::make_pair(true, FUTURE));
}

TEST_CASE("Overlapping config replies: an older request's state never follows a newer one's")
{
    SupportNet n;
    const auto signals = NetTestAccess::supportSignals(n.net);
    const auto older = NetTestAccess::sendConfigRequest(n.net);
    const auto newer = NetTestAccess::sendConfigRequest(n.net);
    auto reply = [&](std::uint64_t sequence, json until) {
        NetTestAccess::configReplyAt(n.net,
                                     json {{"support_logging_until", std::move(until)}}.dump(),
                                     NetTestAccess::machineGen(n.net), signals, sequence);
    };
    const auto on = std::make_pair(true, FUTURE);
    const auto off = std::make_pair(false, std::int64_t {0});

    SECTION("newer first: the older is dropped")
    {
        reply(newer, FUTURE);
        reply(older, nullptr);
        n.drain();
        CHECK(n.logging == std::vector {on});
    }
    SECTION("older first: both are raised, the newer last")
    {
        reply(older, nullptr);
        reply(newer, FUTURE);
        n.drain();
        CHECK(n.logging == std::vector {off, on});
    }
    SECTION("a signal since both requests beats both")
    {
        n.handle(signal({{"until", FUTURE}}));
        reply(newer, nullptr);
        reply(older, nullptr);
        n.drain();
        CHECK(n.logging == std::vector {on});
    }
    SECTION("a signal between the replies beats the later one")
    {
        reply(older, nullptr);
        n.handle(signal({{"until", FUTURE}}));
        reply(newer, nullptr);
        n.drain();
        CHECK(n.logging == std::vector {off, on});
    }
    SECTION("a newer reply without a valid state does not drop the older")
    {
        reply(newer, "soon");
        reply(older, FUTURE);
        n.drain();
        CHECK(n.logging == std::vector {on});
    }
}

TEST_CASE("A config request counts from when it is sent, not when it was created")
{
    ConfigServer server({json {{"support_logging_until", nullptr}}.dump(),
                         json {{"support_logging_until", FUTURE}}.dump()});
    SupportNet n {server.device()};
    NetTestAccess::setStatus(n.net, AuthStatus::AuthenticatedPaired);
    const auto createdFirst = NetTestAccess::configTask(n.net);
    const auto createdSecond = NetTestAccess::configTask(n.net);
    createdSecond();
    createdFirst(); // as one that waited for authentication: the api's newest answer
    // Two were numbered, so a reply to a request sent before them is out of date
    CHECK(NetTestAccess::sendConfigRequest(n.net) == 3);
    NetTestAccess::configReplyAt(n.net, json {{"support_logging_until", nullptr}}.dump(),
                                 NetTestAccess::machineGen(n.net),
                                 NetTestAccess::supportSignals(n.net), 1);
    n.drain();

    REQUIRE(n.logging.size() == 2);
    CHECK(n.logging[0] == std::make_pair(false, std::int64_t {0}));
    CHECK(n.logging[1] == std::make_pair(true, FUTURE));
}

TEST_CASE("A malformed support logging signal does not make a config reply stale")
{
    SupportNet n;
    const auto before = NetTestAccess::supportSignals(n.net);
    n.handle(signal({{"until", "soon"}}));
    NetTestAccess::configReplyAt(n.net, json {{"support_logging_until", FUTURE}}.dump(),
                                 NetTestAccess::machineGen(n.net), before);
    n.drain();

    REQUIRE(n.logging.size() == 1);
    CHECK(n.logging[0] == std::make_pair(true, FUTURE));
}

TEST_CASE("A config reply for a machine the device has left raises no support logging")
{
    SupportNet n;
    NetTestAccess::configReplyAt(n.net, json {{"support_logging_until", FUTURE}}.dump(),
                                 NetTestAccess::machineGen(n.net) + 1);
    n.drain();
    CHECK(n.logging.empty());
}

TEST_CASE("A config reply without support logging, or with a malformed one, raises none")
{
    SupportNet n;
    n.config({{"config", json::object()}}); // an older api: nothing is known
    n.config({{"config", json::object()}, {"support_logging_until", "x"}});
    n.drain();

    CHECK(n.logging.empty());
    CHECK(n.other == 2); // each still raises ConfigReceived
}

TEST_CASE("A device's diagnostics request raises the Scorbit request's event, without recordings")
{
    SupportNet n;
    CHECK(NetTestAccess::requestDiagnosticsUploadAt(n.net, std::chrono::steady_clock::now()));
    n.drain();

    REQUIRE(n.uploads.size() == 1);
    CHECK_FALSE(n.uploads[0]);
}

TEST_CASE("A device's diagnostics requests are accepted at most once per interval")
{
    SupportNet n;
    const auto start = std::chrono::steady_clock::now();
    const auto request = [&](std::chrono::steady_clock::duration after) {
        return NetTestAccess::requestDiagnosticsUploadAt(n.net, start + after);
    };

    CHECK(request({}));
    CHECK_FALSE(request(std::chrono::seconds(1)));
    CHECK_FALSE(request(DIAGNOSTICS_REQUEST_INTERVAL - std::chrono::seconds(1)));
    // A refused request doesn't restart the interval
    CHECK(request(DIAGNOSTICS_REQUEST_INTERVAL));
    CHECK_FALSE(request(DIAGNOSTICS_REQUEST_INTERVAL + std::chrono::minutes(1)));
    CHECK(request(2 * DIAGNOSTICS_REQUEST_INTERVAL));
    n.drain();

    CHECK(n.uploads.size() == 3);
}

TEST_CASE("A Scorbit diagnostics request is never rate-limited by a device's own")
{
    SupportNet n;
    CHECK(NetTestAccess::requestDiagnosticsUploadAt(n.net, std::chrono::steady_clock::now()));
    n.handle({{"type", "action"},
              {"payload", {{"name", "scorbitronUploadDiagnostics"}, {"method", "SIGNAL"}}}});
    n.drain();

    CHECK(n.uploads.size() == 2);
}

TEST_CASE("The interval is five minutes")
{
    CHECK(DIAGNOSTICS_REQUEST_INTERVAL == std::chrono::minutes(5));
}

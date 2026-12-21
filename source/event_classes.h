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

#include "session_players.h"
#include "scorbit_sdk/event_types.h"
#include "player_profiles_manager.h"
#include "identifiers.h"
#include <logger/logger.h>
#include <nlohmann/json.hpp>
#include <atomic>
#include <cstdint>
#include <string>
#include <functional>
#include <optional>
#include <iterator>
#include <vector>

struct sb_event_t {
    virtual ~sb_event_t() = default;

protected:
    sb_event_t() = default;
};

namespace scorbit {
namespace detail {

enum EventPriority {
    Normal,
    High,
    Highest,
};

class EventBase : public sb_event_t
{
public:
    auto type() const -> EventType { return m_type; }

    // To use in std::priority_queue
    auto operator<(const EventBase &other) const -> bool
    {
        if (m_priority == other.m_priority) {
            return m_order > other.m_order; // Lower number has higher priority
        }
        return m_priority < other.m_priority; // Higher priority value has higher priority
    }

protected:
    explicit EventBase(EventType type, EventPriority priority)
        : m_type {type}
        , m_priority {priority}
    {
    }

private:
    EventType m_type;

    EventPriority m_priority;
    // Incremental order to maintain FIFO for same priority. Events are constructed from whichever
    // thread reports them, so the counter has to be atomic; relaxed is enough because only the
    // uniqueness and monotonicity of the value matter, not ordering against other memory.
    size_t m_order {s_orderCounter.fetch_add(1, std::memory_order_relaxed) + 1};

    static std::atomic<size_t> s_orderCounter;
};

inline std::atomic<size_t> EventBase::s_orderCounter {0};

using EventCallback = std::function<void(const EventBase &event)>;

// --------------- GameStartRequestedEvent implementations ----------------

class GameStartRequestedEvent : public EventBase
{
public:
    explicit GameStartRequestedEvent(int playersCount)
        : EventBase(EventType::GameStartRequested, EventPriority::Highest)
        , m_playersCount {playersCount}
    {
    }

    auto playersCount() const -> int { return m_playersCount; }

private:
    int m_playersCount;
};

// ---------------- CreditsAddRequested implementations ----------------

class CreditsAddRequestedEvent : public EventBase
{
public:
    explicit CreditsAddRequestedEvent(int creditsToAdd, std::string transaction)
        : EventBase(EventType::CreditsAddRequested, EventPriority::High)
        , m_creditsToAdd {creditsToAdd}
        , m_transaction {std::move(transaction)}
    {
    }

    auto credits() const -> int { return m_creditsToAdd; }
    auto transaction() const -> const std::string & { return m_transaction; }

private:
    int m_creditsToAdd;
    std::string m_transaction;
};

// ---------------- CreditsStatusRequestedEvent implementations ----------------

class CreditsStatusRequestedEvent : public EventBase
{
public:
    explicit CreditsStatusRequestedEvent()
        : EventBase(EventType::CreditsStatusRequested, EventPriority::High)
    {
    }
};

// ---------------- ConfigReceived implementation ----------------

class ConfigReceivedEvent : public EventBase
{
public:
    explicit ConfigReceivedEvent(nlohmann::json configJson)
        : EventBase(EventType::ConfigReceived, EventPriority::Normal)
        // Important: do not use braces in initializion of m_configJson! It will create json array
        , m_configJson(std::move(configJson))
    {
    }

    auto configJson() const -> const nlohmann::json & { return m_configJson; }

    auto configJsonCStr() const -> const char *
    {
        if (m_configJsonStr.empty()) {
            m_configJsonStr = m_configJson.dump();
        }
        return m_configJsonStr.c_str();
    }

private:
    nlohmann::json m_configJson;
    mutable std::string m_configJsonStr;
};

// ---------------- ScorbitdUpdateReceived implementation ----------------

class ScorbitdUpdateReceivedEvent : public EventBase
{
public:
    explicit ScorbitdUpdateReceivedEvent(const std::string &updateJson)
        : EventBase(EventType::ScorbitdUpdateReceived, EventPriority::Normal)
        , m_updateJson {updateJson}
    {
    }

    auto updateJson() const -> const std::string & { return m_updateJson; }

private:
    std::string m_updateJson;
};

// ---------------- ScorbitdUpdated implementation ----------------

class ScorbitdUpdatedEvent : public EventBase
{
public:
    explicit ScorbitdUpdatedEvent(const std::string &version, const std::string &executable)
        : EventBase(EventType::ScorbitdUpdated, EventPriority::Normal)
        , m_version {version}
        , m_executable {executable}
    {
    }

    auto version() const -> const std::string & { return m_version; }
    auto executable() const -> const std::string & { return m_executable; }

private:
    std::string m_version;
    std::string m_executable;
};

// ---------------- FirmwaresListReceived implementation ----------------

class FirmwaresListReceivedEvent : public EventBase
{
public:
    explicit FirmwaresListReceivedEvent(const std::string &firmwaresList)
        : EventBase(EventType::FirmwaresListReceived, EventPriority::Normal)
        , m_firmwaresList {firmwaresList}
    {
    }

    auto firmwaresList() const -> const std::string & { return m_firmwaresList; }

private:
    std::string m_firmwaresList;
};

// ---------------- HardwareProbeRequested implementation ----------------

class HardwareProbeRequestedEvent : public EventBase
{
public:
    HardwareProbeRequestedEvent(const std::string &runId, bool forceReDetect)
        : EventBase(EventType::HardwareProbeRequested, EventPriority::Normal)
        , m_runId {runId}
        , m_forceReDetect {forceReDetect}
    {
    }

    auto runId() const -> const std::string & { return m_runId; }
    auto forceReDetect() const -> bool { return m_forceReDetect; }

private:
    std::string m_runId;
    bool m_forceReDetect;
};

// ---------------- ProbeFlashRequested implementation ----------------

class ProbeFlashRequestedEvent : public EventBase
{
public:
    ProbeFlashRequestedEvent(const std::string &runId, const std::string &requestJson)
        : EventBase(EventType::ProbeFlashRequested, EventPriority::Normal)
        , m_runId {runId}
        , m_requestJson {requestJson}
    {
    }

    auto runId() const -> const std::string & { return m_runId; }
    auto requestJson() const -> const std::string & { return m_requestJson; }

private:
    std::string m_runId;
    std::string m_requestJson;
};

// ---------------- PrepareRunRequested implementation ----------------

class PrepareRunRequestedEvent : public EventBase
{
public:
    PrepareRunRequestedEvent(std::string runId, std::string requestJson)
        : EventBase(EventType::PrepareRunRequested, EventPriority::Normal)
        , m_runId {std::move(runId)}
        , m_requestJson {std::move(requestJson)}
    {
    }

    auto runId() const -> const std::string & { return m_runId; }
    auto requestJson() const -> const std::string & { return m_requestJson; }

private:
    std::string m_runId;
    std::string m_requestJson;
};

// ---------------- ReleaseComponent implementation ----------------

class ReleaseComponentEvent : public EventBase
{
public:
    ReleaseComponentEvent(std::string key, std::string componentJson)
        : EventBase(EventType::ReleaseComponent, EventPriority::Normal)
        , m_key {std::move(key)}
        , m_componentJson {std::move(componentJson)}
    {
    }

    auto key() const -> const std::string & { return m_key; }
    /// The key's object as the server sent it, or empty when the track has none.
    auto componentJson() const -> const std::string & { return m_componentJson; }

private:
    std::string m_key;
    std::string m_componentJson;
};

// ---------------- PlayersUpdated implementation ----------------

class PlayersUpdatedEvent : public EventBase
{
public:
    explicit PlayersUpdatedEvent(std::vector<PlayerProfile> players)
        : EventBase(EventType::PlayersUpdated, EventPriority::Normal)
        , m_players {std::move(players)}
    {
    }

    auto playersCount() const -> int { return static_cast<int>(m_players.size()); }

    auto playerByNumber(sb_player_t player) const -> const PlayerProfile *
    {
        if (player == 0 || player > m_players.size()) {
            ERR("Player number out of range: {}, players count: {}", player, playersCount());
            return nullptr;
        }
        return &m_players[player - 1];
    }

private:
    std::vector<PlayerProfile> m_players;
};

// ---------------- PlayerPictureReady implementation ----------------

class PlayerPictureReadyEvent : public EventBase
{
public:
    explicit PlayerPictureReadyEvent(sb_player_t player, std::vector<uint8_t> picture)
        : EventBase(EventType::PlayerPictureReady, EventPriority::Normal)
        , m_player {player}
        , m_picture {std::move(picture)}
    {
    }

    auto player() const -> sb_player_t { return m_player; }
    auto pictureData() const -> const uint8_t * { return m_picture.data(); }
    auto pictureSize() const -> size_t { return m_picture.size(); }

private:
    sb_player_t m_player;
    std::vector<uint8_t> m_picture;
};

// ---------------- DiagnosticsUploadRequested implementation ----------------

class DiagnosticsUploadRequestedEvent : public EventBase
{
public:
    explicit DiagnosticsUploadRequestedEvent(bool includeRecordings)
        : EventBase(EventType::DiagnosticsUploadRequested, EventPriority::Normal)
        , m_includeRecordings {includeRecordings}
    {
    }

    auto includeRecordings() const -> bool { return m_includeRecordings; }

private:
    bool m_includeRecordings;
};

// ---------------- DiagnosticsUploaded implementation ----------------

class DiagnosticsUploadedEvent : public EventBase
{
public:
    explicit DiagnosticsUploadedEvent(bool success)
        : EventBase(EventType::DiagnosticsUploaded, EventPriority::Normal)
        , m_success {success}
    {
    }

    auto success() const -> bool { return m_success; }

private:
    bool m_success;
};

// ---------------- PricingReceived implementation ----------------

class PricingReceivedEvent : public EventBase
{
public:
    struct Bundle {
        int credits {0};
        std::string price;
        std::string regularPrice;
        std::string salePrice;
    };

    explicit PricingReceivedEvent(const nlohmann::json &pricingJson)
        : EventBase(EventType::PricingReceived, EventPriority::Normal)
    {
        m_freePlay = pricingJson.value("free_play", false);
        m_paymentsEnabled = pricingJson.value("payments_enabled", false);

        if (const auto pricesIt = pricingJson.find("prices");
            pricesIt != pricingJson.end() && pricesIt->is_object()) {
            const auto &prices = *pricesIt;

            if (const auto creditIt = prices.find("credit");
                creditIt != prices.end() && creditIt->is_object()) {
                m_creditPrice = creditIt->value("price", "");
                m_creditRegularPrice = creditIt->value("regular_price", "");
                if (const auto sp = creditIt->find("sale_price");
                    sp != creditIt->end() && sp->is_string()) {
                    m_creditSalePrice = sp->get<std::string>();
                }
            }

            if (const auto bundlesIt = prices.find("bundles");
                bundlesIt != prices.end() && bundlesIt->is_array()) {
                m_bundles.reserve(bundlesIt->size());
                for (const auto &b : *bundlesIt) {
                    if (!b.is_object()) {
                        continue;
                    }
                    Bundle bundle;
                    bundle.credits = b.value("credits", 0);
                    bundle.price = b.value("price", "");
                    bundle.regularPrice = b.value("regular_price", "");
                    if (const auto sp = b.find("sale_price"); sp != b.end() && sp->is_string()) {
                        bundle.salePrice = sp->get<std::string>();
                    }
                    m_bundles.push_back(std::move(bundle));
                }
            }
        }
    }

    auto freePlay() const -> bool { return m_freePlay; }
    auto paymentsEnabled() const -> bool { return m_paymentsEnabled; }

    auto hasPrices() const -> bool { return !m_creditPrice.empty(); }

    auto creditPrice() const -> const std::string & { return m_creditPrice; }
    auto creditRegularPrice() const -> const std::string & { return m_creditRegularPrice; }
    auto creditSalePrice() const -> const std::string & { return m_creditSalePrice; }

    auto bundlesCount() const -> int { return static_cast<int>(m_bundles.size()); }
    auto bundle(int index) const -> const Bundle *
    {
        if (index < 0 || index >= static_cast<int>(m_bundles.size())) {
            return nullptr;
        }
        return &m_bundles[index];
    }

private:
    bool m_freePlay {false};
    bool m_paymentsEnabled {false};
    std::string m_creditPrice;
    std::string m_creditRegularPrice;
    std::string m_creditSalePrice;
    std::vector<Bundle> m_bundles;
};

// ---------------- PairingStatusChanged implementation ----------------

class PairingStatusChangedEvent : public EventBase
{
public:
    explicit PairingStatusChangedEvent(bool isPaired)
        : EventBase(EventType::PairingStatusChanged, EventPriority::High)
        , m_isPaired {isPaired}
    {
    }

    auto isPaired() const -> bool { return m_isPaired; }

private:
    bool m_isPaired;
};

// ---------------- TableMappingsUpdated implementation ----------------

class TableMappingsUpdatedEvent : public EventBase
{
public:
    TableMappingsUpdatedEvent()
        : EventBase(EventType::TableMappingsUpdated, EventPriority::Normal)
    {
    }
};

// ---------------- MachineChanged implementation ----------------

class MachineChangedEvent : public EventBase
{
public:
    explicit MachineChangedEvent(std::string venueMachine)
        : EventBase(EventType::MachineChanged, EventPriority::High)
        , m_venueMachine {std::move(venueMachine)}
    {
    }

    auto venueMachine() const -> const std::string & { return m_venueMachine; }

private:
    std::string m_venueMachine;
};

// ---------------- LiveDmdRequested implementation ----------------

class LiveDmdRequestedEvent : public EventBase
{
public:
    LiveDmdRequestedEvent(std::string channel, int64_t until)
        : EventBase(EventType::LiveDmdRequested, EventPriority::Normal)
        , m_channel {std::move(channel)}
        , m_until {until}
    {
    }

    auto channel() const -> const std::string & { return m_channel; }
    auto until() const -> int64_t { return m_until; }

private:
    std::string m_channel;
    int64_t m_until;
};

// ---------------- SupportLoggingChanged implementation ----------------

class SupportLoggingChangedEvent : public EventBase
{
public:
    SupportLoggingChangedEvent(bool enabled, int64_t until)
        : EventBase(EventType::SupportLoggingChanged, EventPriority::Normal)
        , m_enabled {enabled}
        , m_until {until}
    {
    }

    auto enabled() const -> bool { return m_enabled; }
    auto until() const -> int64_t { return m_until; }

private:
    bool m_enabled;
    int64_t m_until;
};

// ------- AttractDocumentReceived / LobbyReceived / ChallengeRevealReceived implementation -------

/// A publication for a venue machine (attract:, lobby:, or a control_machine: challenge reveal),
/// handed to the app unparsed.
class VenueMachineDocumentEvent : public EventBase
{
public:
    VenueMachineDocumentEvent(EventType type, std::string venueMachine, std::string json)
        : EventBase(type, EventPriority::Normal)
        , m_venueMachine {std::move(venueMachine)}
        , m_json {std::move(json)}
    {
    }

    auto venueMachine() const -> const std::string & { return m_venueMachine; }
    auto json() const -> const std::string & { return m_json; }

private:
    std::string m_venueMachine;
    std::string m_json;
};

// ---------------- SessionPlayersChanged implementation ----------------

class SessionPlayersChangedEvent : public EventBase
{
public:
    SessionPlayersChangedEvent(std::string venueMachine, std::string sessionUuid, bool isFirst,
                               bool gameActive, std::vector<SessionPlayerState> players)
        : EventBase(EventType::SessionPlayersChanged, EventPriority::Normal)
        , m_venueMachine {std::move(venueMachine)}
        , m_sessionUuid {std::move(sessionUuid)}
        , m_isFirst {isFirst}
        , m_gameActive {gameActive}
        , m_players {std::move(players)}
    {
    }

    /// The machine whose game the session is, so an app that switched away can ignore it
    auto venueMachine() const -> const std::string & { return m_venueMachine; }
    auto sessionUuid() const -> const std::string & { return m_sessionUuid; }
    auto isFirst() const -> bool { return m_isFirst; }
    auto gameActive() const -> bool { return m_gameActive; }
    auto count() const -> int { return static_cast<int>(m_players.size()); }

    // Position 1..count, or nullptr
    auto position(sb_player_t position) const -> const SessionPlayerState *
    {
        if (position == 0 || position > m_players.size()) {
            return nullptr;
        }
        return &m_players[position - 1];
    }

private:
    std::string m_venueMachine;
    std::string m_sessionUuid;
    bool m_isFirst;
    bool m_gameActive;
    std::vector<SessionPlayerState> m_players;
};

// ---------------- AchievementUnlocked implementation ----------------

class AchievementUnlockedEvent : public EventBase
{
public:
    AchievementUnlockedEvent(std::string key, sb_player_t player, std::string name,
                             std::string description, std::vector<uint8_t> artwork)
        : EventBase(EventType::AchievementUnlocked, EventPriority::High)
        , m_key {std::move(key)}
        , m_player {player}
        , m_name {std::move(name)}
        , m_description {std::move(description)}
        , m_artwork {std::move(artwork)}
    {
    }

    auto key() const -> const std::string & { return m_key; }
    auto player() const -> sb_player_t { return m_player; }
    auto name() const -> const std::string & { return m_name; }
    auto description() const -> const std::string & { return m_description; }
    auto artwork() const -> const std::vector<uint8_t> & { return m_artwork; }

private:
    std::string m_key;
    sb_player_t m_player;
    std::string m_name;
    std::string m_description;
    std::vector<uint8_t> m_artwork;
};

// ---------------- CompetitionGoalReceived implementation ----------------

class CompetitionGoalReceivedEvent : public EventBase
{
public:
    CompetitionGoalReceivedEvent(std::string attempt, std::string player, int position,
                                 std::string name)
        : EventBase(EventType::CompetitionGoalReceived, EventPriority::Normal)
        , m_attempt {std::move(attempt)}
        , m_player {std::move(player)}
        , m_position {position}
        , m_name {std::move(name)}
    {
    }

    auto attempt() const -> const std::string & { return m_attempt; }
    auto player() const -> const std::string & { return m_player; }
    auto position() const -> int { return m_position; }
    auto name() const -> const std::string & { return m_name; }

private:
    std::string m_attempt;
    std::string m_player;
    int m_position;
    std::string m_name;
};

} // namespace detail
} // namespace scorbit

/****************************************************************************
 *
 * @author Dilshod Mukhtarov <dilshodm(at)gmail.com>
 * Sep 2025
 *
 ****************************************************************************/

#pragma once

#include "event_types.h"
#include "achievements.h"
#include "player_info.h"
#include "pricing_info.h"
#include <scorbit_sdk/event_helpers_c.h>
#include <string>
#include <map>
#include <vector>

namespace scorbit {

class Event
{
public:
    Event(const sb_event_t *event)
        : m_event(event)
    {
    }

    /**
     * @brief This function returns the type of the given event.
     * @return The type of the event as an @ref scorbit::Event::EventType value.
     */
    EventType type() const { return static_cast<EventType>(::sb_event_type(m_event)); }

    /**
     * @brief Helper function to process a game start requested event.
     *
     * This function processes an event representing a game start request.
     * The event type must be @ref scorbit::Type::GameStartRequested, otherwise the function
     * returns an error.
     *
     * @param playersCount [OUT] A reference to an integer that will receive the number of players.
     * @return Returns true on success, or false if an error occurs (e.g., wrong event type was
     * given).
     */
    bool getGameStartRequested(int &playersCount) const
    {
        return ::sb_event_game_start_requested(m_event, &playersCount);
    }

    /**
     * @brief Helper function to process a credits add requested event.
     *
     * This function processes an event representing a credits add request.
     * The event type must be @ref scorbit::Type::CreditsAddRequested, otherwise the function
     * returns an error.
     *
     * @param credits [OUT] A reference to an integer that will receive the number of credits to
     * add.
     * @param transaction [OUT] A reference to a string that will receive the transaction ID.
     * @return Returns true on success, or false if an error occurs (e.g., wrong event type was
     * given).
     */
    bool getCreditsAddRequested(int &credits, std::string &transaction) const
    {
        const char *transactionCStr = nullptr;
        if (!::sb_event_credits_add_requested(m_event, &credits, &transactionCStr)) {
            return false;
        }
        transaction = transactionCStr ? std::string(transactionCStr) : std::string {};
        return true;
    }

    /**
     * @brief Helper function to process a pricing received event.
     *
     * Populates a @ref PricingInfo struct with free_play, payments_enabled, credit prices,
     * and bundle data from the event.
     *
     * The event type must be @ref scorbit::EventType::PricingReceived, otherwise the function
     * returns false.
     *
     * @param info [OUT] A reference to a PricingInfo that will receive the pricing data.
     * @return Returns true on success, or false if an error occurs (e.g., wrong event type).
     */
    bool getPricingReceived(PricingInfo &info) const
    {
        if (!::sb_event_pricing_free_play(m_event, &info.freePlay)) {
            return false;
        }
        ::sb_event_pricing_payments_enabled(m_event, &info.paymentsEnabled);

        const char *str = nullptr;
        if (::sb_event_pricing_credit_price(m_event, &str) && str) {
            info.creditPrice = str;
        }
        if (::sb_event_pricing_credit_regular_price(m_event, &str) && str) {
            info.creditRegularPrice = str;
        }
        if (::sb_event_pricing_credit_sale_price(m_event, &str) && str) {
            info.creditSalePrice = str;
        }

        int count = 0;
        ::sb_event_pricing_bundles_count(m_event, &count);
        info.bundles.clear();
        for (int i = 0; i < count; ++i) {
            BundlePrice bundle;
            ::sb_event_pricing_bundle_credits(m_event, i, &bundle.credits);
            if (::sb_event_pricing_bundle_price(m_event, i, &str) && str) {
                bundle.price = str;
            }
            if (::sb_event_pricing_bundle_regular_price(m_event, i, &str) && str) {
                bundle.regularPrice = str;
            }
            if (::sb_event_pricing_bundle_sale_price(m_event, i, &str) && str) {
                bundle.salePrice = str;
            }
            info.bundles.push_back(std::move(bundle));
        }
        return true;
    }

    // ------------------------------------------------------------------
    // Pairing
    // ------------------------------------------------------------------

    /**
     * @brief Helper function to process a pairing status changed event.
     *
     * The event type must be @ref scorbit::EventType::PairingStatusChanged, otherwise the function
     * returns false.
     *
     * @param isPaired [OUT] Whether the device is now paired.
     * @return Returns true on success, or false if the event type does not match.
     */
    bool getPairingStatusChanged(bool &isPaired) const
    {
        return ::sb_event_pairing_status_changed(m_event, &isPaired);
    }

    // ------------------------------------------------------------------
    // Achievements
    // ------------------------------------------------------------------

    /**
     * @brief Helper function to process an achievement unlocked event.
     *
     * The event type must be @ref scorbit::EventType::AchievementUnlocked, otherwise the function
     * returns false. See @ref sb_event_achievement_unlocked.
     *
     * @param unlock [OUT] The achievement, the player it was granted to, and its artwork.
     * @return Returns true on success, or false if the event type does not match.
     */
    bool getAchievementUnlocked(AchievementUnlock &unlock) const
    {
        const char *key = nullptr;
        if (!::sb_event_achievement_unlocked(m_event, &key, &unlock.player)) {
            return false;
        }

        const char *name = nullptr;
        const char *description = nullptr;
        ::sb_event_achievement_name(m_event, &name);
        ::sb_event_achievement_description(m_event, &description);
        unlock.key = key ? key : "";
        unlock.name = name ? name : "";
        unlock.description = description ? description : "";

        const uint8_t *data = nullptr;
        size_t size = 0;
        if (::sb_event_achievement_artwork(m_event, &data, &size) && data) {
            unlock.artwork.assign(data, data + size);
        } else {
            unlock.artwork.clear();
        }
        return true;
    }

    // ------------------------------------------------------------------
    // Competitions
    // ------------------------------------------------------------------

    /**
     * @brief Helper function to process a competition goal event.
     *
     * The event type must be @ref scorbit::EventType::CompetitionGoalReceived, otherwise the
     * function returns false. See @ref sb_event_competition_goal.
     *
     * @param goal [OUT] The goal's attempt, player, position and name.
     * @return Returns true on success, or false if the event type does not match.
     */
    bool getCompetitionGoal(CompetitionGoal &goal) const
    {
        const char *attempt = nullptr;
        const char *player = nullptr;
        if (!::sb_event_competition_goal(m_event, &attempt, &player, &goal.position)) {
            return false;
        }
        const char *name = nullptr;
        ::sb_event_competition_goal_name(m_event, &name);
        goal.attempt = attempt ? attempt : "";
        goal.player = player ? player : "";
        goal.name = name ? name : "";
        return true;
    }

    /**
     * @brief Helper function to process a machine changed event.
     *
     * The event type must be @ref scorbit::EventType::MachineChanged, otherwise the function
     * returns false. @ref scorbit::EventType::TableMappingsUpdated carries no payload: call
     * @ref GameState::tableMappings instead.
     *
     * @param venueMachine [OUT] The new VenueMachine uuid.
     * @return Returns true on success, or false if the event type does not match.
     */
    bool getMachineChanged(std::string &venueMachine) const
    {
        const char *venueMachineCStr = nullptr;
        if (!::sb_event_machine_changed(m_event, &venueMachineCStr)) {
            return false;
        }
        venueMachine = venueMachineCStr ? std::string(venueMachineCStr) : std::string {};
        return true;
    }

    /**
     * @brief Helper function to process a players updated event.
     *
     * Populates a map of player numbers to @ref PlayerInfo structs from the event data.
     * Each player slot is either claimed (profile info populated) or unclaimed
     * (claimDeeplink populated).
     *
     * The event type must be @ref scorbit::EventType::PlayersUpdated, otherwise the function
     * returns false.
     *
     * @param players [OUT] A reference to a map that will receive the player data.
     * @return Returns true on success, or false if an error occurs (e.g., wrong event type).
     */
    bool getPlayersUpdated(std::map<sb_player_t, PlayerInfo> &players) const
    {
        int count = 0;
        if (!::sb_event_players_updated(m_event, &count)) {
            return false;
        }
        players.clear();
        for (sb_player_t p = 1; p <= static_cast<sb_player_t>(count); ++p) {
            PlayerInfo info;
            const char *str = nullptr;
            if (::sb_event_player_id(m_event, p, &str) && str) {
                info.id = str;
            }
            if (::sb_event_player_preferred_name(m_event, p, &str) && str) {
                info.preferredName = str;
            }
            if (::sb_event_player_name(m_event, p, &str) && str) {
                info.name = str;
            }
            if (::sb_event_player_initials(m_event, p, &str) && str) {
                info.initials = str;
            }
            if (::sb_event_player_picture_url(m_event, p, &str) && str) {
                info.pictureUrl = str;
            }
            if (::sb_event_player_claim_deeplink(m_event, p, &str) && str) {
                info.claimDeeplink = str;
            }
            players.emplace(p, std::move(info));
        }
        return true;
    }

    /**
     * @brief Helper function to process a player picture ready event.
     *
     * Retrieves the player number and picture binary data from the event.
     * The event type must be @ref scorbit::EventType::PlayerPictureReady, otherwise the function
     * returns false.
     *
     * @param player [OUT] A reference to receive the player number.
     * @param picture [OUT] A reference to a vector that will receive the picture bytes (JPEG).
     * @return Returns true on success, or false if an error occurs (e.g., wrong event type).
     */
    bool getPlayerPictureReady(sb_player_t &player, std::vector<uint8_t> &picture) const
    {
        const uint8_t *data = nullptr;
        size_t size = 0;
        if (!::sb_event_player_picture_ready(m_event, &player, &data, &size)) {
            return false;
        }
        picture.assign(data, data + size);
        return true;
    }

    // ------------------------------------------------------------------
    // Diagnostics
    // ------------------------------------------------------------------

    /**
     * @brief Helper function to process a diagnostics upload requested event.
     *
     * @param includeRecordings [OUT] Whether recordings should be included.
     * @return Returns true on success, or false if the event type does not match.
     */
    bool getDiagnosticsUploadRequested(bool &includeRecordings) const
    {
        return ::sb_event_diagnostics_upload_requested(m_event, &includeRecordings);
    }

    /**
     * @brief Helper function to process a diagnostics uploaded event.
     *
     * @param success [OUT] Whether the upload succeeded.
     * @return Returns true on success, or false if the event type does not match.
     */
    bool getDiagnosticsUploaded(bool &success) const
    {
        return ::sb_event_diagnostics_uploaded(m_event, &success);
    }

    // ---------------- OEM providers can ignore the events below ----------------

    const sb_event_t *event() const { return m_event; }

    bool eventConfigReceived(std::string &configJson) const
    {
        const char *configCStr = nullptr;
        if (!::sb_event_config_received(m_event, &configCStr)) {
            return false;
        }
        configJson = configCStr ? std::string(configCStr) : std::string {};
        return true;
    }

    bool eventScorbitdUpdateReceived(std::string &updateJson) const
    {
        const char *updateCStr = nullptr;
        if (!::sb_event_scorbitd_update_received(m_event, &updateCStr)) {
            return false;
        }
        updateJson = updateCStr ? std::string(updateCStr) : std::string {};
        return true;
    }

    bool eventScorbitdUpdated(std::string &version, std::string &executablePath) const
    {
        const char *versionCStr = nullptr;
        const char *exePathCStr = nullptr;
        if (!::sb_event_scorbitd_updated(m_event, &versionCStr, &exePathCStr)) {
            return false;
        }
        version = versionCStr ? std::string(versionCStr) : std::string {};
        executablePath = exePathCStr ? std::string(exePathCStr) : std::string {};
        return true;
    }

    bool eventFirmwaresListReceived(std::string &firmwaresList) const
    {
        const char *firmwaresListCStr = nullptr;
        if (!::sb_event_firmwares_list_received(m_event, &firmwaresListCStr)) {
            return false;
        }
        firmwaresList = firmwaresListCStr ? std::string(firmwaresListCStr) : std::string {};
        return true;
    }

    bool eventHardwareProbeRequested(std::string &runId, bool &forceReDetect) const
    {
        const char *runIdCStr = nullptr;
        if (!::sb_event_hardware_probe_requested(m_event, &runIdCStr, &forceReDetect)) {
            return false;
        }
        runId = runIdCStr ? std::string(runIdCStr) : std::string {};
        return true;
    }

    bool eventProbeFlashRequested(std::string &runId, std::string &requestJson) const
    {
        const char *runIdCStr = nullptr;
        const char *requestJsonCStr = nullptr;
        if (!::sb_event_probe_flash_requested(m_event, &runIdCStr, &requestJsonCStr)) {
            return false;
        }
        runId = runIdCStr ? std::string(runIdCStr) : std::string {};
        requestJson = requestJsonCStr ? std::string(requestJsonCStr) : std::string {};
        return true;
    }

    /// @copydoc sb_event_prepare_run_requested
    bool eventPrepareRunRequested(std::string &runId, std::string &requestJson) const
    {
        const char *runIdCStr = nullptr;
        const char *requestJsonCStr = nullptr;
        if (!::sb_event_prepare_run_requested(m_event, &runIdCStr, &requestJsonCStr)) {
            return false;
        }
        runId = runIdCStr ? std::string(runIdCStr) : std::string {};
        requestJson = requestJsonCStr ? std::string(requestJsonCStr) : std::string {};
        return true;
    }

    /// @copydoc sb_event_release_component
    bool eventReleaseComponent(std::string &key, std::string &componentJson) const
    {
        const char *keyCStr = nullptr;
        const char *componentJsonCStr = nullptr;
        if (!::sb_event_release_component(m_event, &keyCStr, &componentJsonCStr)) {
            return false;
        }
        key = keyCStr ? std::string(keyCStr) : std::string {};
        componentJson = componentJsonCStr ? std::string(componentJsonCStr) : std::string {};
        return true;
    }

    /**
     * @brief Internal use. Read a support logging change; see @ref sb_event_support_logging.
     *
     * @param enabled [OUT] True while support logging is on.
     * @param until [OUT] When it ends, in wall-clock Unix seconds; 0 when off.
     * @return Returns true on success, or false if the event type does not match.
     */
    bool getSupportLogging(bool &enabled, std::int64_t &until) const
    {
        return ::sb_event_support_logging(m_event, &enabled, &until);
    }

    /**
     * @brief Helper function to process a live DMD request; see @ref sb_event_live_dmd_requested.
     *
     * @param channel [OUT] The channel to publish the display to.
     * @param until [OUT] Publish until this wall-clock time, in Unix seconds.
     * @return Returns true on success, or false if the event type does not match.
     */
    bool eventLiveDmdRequested(std::string &channel, std::int64_t &until) const
    {
        const char *channelCStr = nullptr;
        if (!::sb_event_live_dmd_requested(m_event, &channelCStr, &until)) {
            return false;
        }
        channel = channelCStr ? std::string(channelCStr) : std::string {};
        return true;
    }

    /**
     * @brief Helper function to read an attract mode document; see @ref sb_event_attract_document.
     *
     * @param venueMachine [OUT] The venue machine's uuid, from the channel name.
     * @param json [OUT] The whole publication as JSON, unparsed by the SDK.
     * @return Returns true on success, or false if the event type does not match.
     */
    bool getAttractDocument(std::string &venueMachine, std::string &json) const
    {
        const char *vm = nullptr;
        const char *doc = nullptr;
        if (!::sb_event_attract_document(m_event, &vm, &doc)) {
            return false;
        }
        venueMachine = vm ? std::string(vm) : std::string {};
        json = doc ? std::string(doc) : std::string {};
        return true;
    }

    /**
     * @brief Helper function to read a lobby; see @ref sb_event_lobby.
     *
     * @param venueMachine [OUT] The venue machine's uuid, from the channel name.
     * @param json [OUT] The whole publication as JSON, unparsed by the SDK.
     * @return Returns true on success, or false if the event type does not match.
     */
    bool getLobby(std::string &venueMachine, std::string &json) const
    {
        const char *vm = nullptr;
        const char *doc = nullptr;
        if (!::sb_event_lobby(m_event, &vm, &doc)) {
            return false;
        }
        venueMachine = vm ? std::string(vm) : std::string {};
        json = doc ? std::string(doc) : std::string {};
        return true;
    }

    /**
     * @brief Helper function to read a challenge reveal; see @ref sb_event_challenge_reveal.
     *
     * @param venueMachine [OUT] The venue machine's uuid, from the channel name.
     * @param json [OUT] The whole publication as JSON, unparsed by the SDK.
     * @return Returns true on success, or false if the event type does not match.
     */
    bool getChallengeReveal(std::string &venueMachine, std::string &json) const
    {
        const char *vm = nullptr;
        const char *doc = nullptr;
        if (!::sb_event_challenge_reveal(m_event, &vm, &doc)) {
            return false;
        }
        venueMachine = vm ? std::string(vm) : std::string {};
        json = doc ? std::string(doc) : std::string {};
        return true;
    }

    /**
     * @brief Helper function to read a session players change; see
     * @ref sb_event_session_players and @ref sb_event_session_player.
     *
     * @param out [OUT] The venue machine, the session, whether this is its baseline, whether the
     * game is active, and every position.
     * @return Returns true on success, or false if the event type does not match.
     */
    bool getSessionPlayers(SessionPlayers &out) const
    {
        const char *vm = nullptr;
        const char *uuid = nullptr;
        bool isFirst = false;
        bool gameActive = false;
        int count = 0;
        if (!::sb_event_session_players(m_event, &vm, &uuid, &isFirst, &gameActive, &count)) {
            return false;
        }
        out.venueMachine = vm ? std::string(vm) : std::string {};
        out.sessionUuid = uuid ? std::string(uuid) : std::string {};
        out.isFirst = isFirst;
        out.gameActive = gameActive;
        out.players.clear();
        for (int p = 1; p <= count; ++p) {
            SessionPlayer player;
            const char *id = nullptr;
            const char *name = nullptr;
            if (!::sb_event_session_player(m_event, static_cast<sb_player_t>(p), &player.claimed,
                                           &id, &name)) {
                continue;
            }
            player.position = static_cast<unsigned>(p);
            player.playerId = id ? std::string(id) : std::string {};
            player.displayName = name ? std::string(name) : std::string {};
            out.players.push_back(std::move(player));
        }
        return true;
    }

private:
    const sb_event_t *m_event;
};

} // namespace scorbit

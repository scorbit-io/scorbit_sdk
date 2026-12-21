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

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// IMPORTANT: always add new event types at the end of the list and sync with scorbit::EventType
typedef enum {

    /**
     * @brief A game start has been requested from the mobile app.
     * Use @ref sb_event_game_start_requested to process this event.
     */
    SB_EVT_GAME_START_REQUESTED,

    /**
     * @brief A request to add credits has been received from the mobile app.
     * Use @ref sb_event_credits_add_requested to process this event.
     */
    SB_EVT_CREDITS_ADD_REQUESTED,

    /**
     * @brief A request to get the number of credits, max credits, etc.
     * There is no processing function for this event, the game should send current credits number
     * using @ref sb_send_credits_number.
     * After credits added, @ref sb_set_credits_dropped shoult be called
     */
    SB_EVT_CREDITS_STATUS_REQUESTED,

    /**
     * @brief A configuration has been received from the Scorbit system. This event is
     * typically sent after SDK connected to backend and received configuration.
     * Use @ref sb_event_config_received to get config JSON string.
     */
    SB_EVT_CONFIG_RECEIVED,

    /**
     * @brief Player profiles have been updated.
     * Use @ref sb_event_players_updated and index-based getters to retrieve player data.
     */
    SB_EVT_PLAYERS_UPDATED,

    /**
     * @brief A player's profile picture has been downloaded and is ready.
     * Use @ref sb_event_player_picture_ready to get the player number and picture data.
     */
    SB_EVT_PLAYER_PICTURE_READY,

    /**
     * @brief A request to upload diagnostics has been received.
     * Use @ref sb_event_diagnostics_upload_requested to check if recordings should be included.
     */
    SB_EVT_DIAGNOSTICS_UPLOAD_REQUESTED,

    /**
     * @brief Diagnostics upload has completed.
     * Use @ref sb_event_diagnostics_uploaded to check whether the upload succeeded.
     */
    SB_EVT_DIAGNOSTICS_UPLOADED,

    /**
     * @brief Pricing information has been received from the Scorbit system.
     * Use @ref sb_event_pricing_free_play, @ref sb_event_pricing_payments_enabled,
     * and credit/bundle accessors to retrieve pricing data.
     */
    SB_EVT_PRICING_RECEIVED,

    /**
     * @brief The pairing status of the device has changed.
     * Use @ref sb_event_pairing_status_changed to check the new pairing state.
     */
    SB_EVT_PAIRING_STATUS_CHANGED,

    /**
     * @brief The VPIN table mappings, or how their last read ended, have changed.
     * No payload: call @ref sb_get_table_mappings.
     */
    SB_EVT_TABLE_MAPPINGS_UPDATED,

    /**
     * @brief The device moved to another venue machine through @ref sb_switch_machine.
     * Use @ref sb_event_machine_changed to get the new VenueMachine uuid. The SDK has forgotten
     * the old machine's player profiles: reset any player display.
     */
    SB_EVT_MACHINE_CHANGED,

    /**
     * @brief Scorbit granted a claimed player an achievement; the game may present it.
     * Use @ref sb_event_achievement_unlocked and the achievement getters to process this event.
     */
    SB_EVT_ACHIEVEMENT_UNLOCKED,

    /**
     * @brief Scorbit admitted a player to a competition game, the SDK installed its goal and
     * Scorbit confirmed it. Raised once per attempt; a refused goal raises nothing. The game
     * only shows it: the SDK starts and reports the attempt itself.
     * Use @ref sb_event_competition_goal and @ref sb_event_competition_goal_name.
     */
    SB_EVT_COMPETITION_GOAL_RECEIVED,

    /**
     * @brief Scorbit offers a challenge to a player of the game that just ended, for the game to
     * show at game over. Optional: a game with no screen for it can ignore the event. The SDK
     * raises a reveal only for the last game it finished, and drops a repeated delivery. Use
     * @ref sb_event_challenge_reveal to get the venue machine and the whole publication as JSON.
     */
    SB_EVT_CHALLENGE_REVEAL_RECEIVED,

    // ------------------ OEM providers can ignore the events below ------------------

    SB_EVT_NONE = 1000, // This event shoud not be used

    SB_EVT_SCORBITD_UPDATE_RECEIVED,

    SB_EVT_SCORBITD_UPDATED,

    SB_EVT_FIRMWARES_LIST_RECEIVED,

    /**
     * @brief The Scorbit backend requested a hardware probe snapshot.
     * Use @ref sb_event_hardware_probe_requested, then @ref sb_submit_hardware_probe_result.
     */
    SB_EVT_HARDWARE_PROBE_REQUESTED,

    /**
     * @brief The Scorbit backend requested a probe firmware flash that the host runs.
     * Use @ref sb_event_probe_flash_requested, then @ref sb_submit_probe_flash_stage and
     * @ref sb_submit_probe_flash_result.
     */
    SB_EVT_PROBE_FLASH_REQUESTED,

    /**
     * @brief Someone is watching this machine's display live: publish it until a deadline.
     * Use @ref sb_event_live_dmd_requested to get the channel and the deadline, and
     * @ref sb_publish to send frames. Each arrival replaces both; there is no stop signal.
     */
    SB_EVT_LIVE_DMD_REQUESTED,

    /**
     * @brief Scorbit published this machine's attract mode document, or the SDK recovered the
     * latest one on (re)connect. Use @ref sb_event_attract_document to get the venue machine and
     * the whole publication as JSON; the SDK does not parse it.
     */
    SB_EVT_ATTRACT_DOCUMENT_RECEIVED,

    /**
     * @brief Scorbit published this machine's lobby, or the SDK recovered the latest one on
     * (re)connect. Use @ref sb_event_lobby to get the venue machine and the whole publication as
     * JSON; the SDK does not parse it.
     */
    SB_EVT_LOBBY_RECEIVED,

    /**
     * @brief The running session's players became known, or a position's player changed. The first
     * event for a session is its baseline; later ones come only when a position's claim or display
     * name changes. Each names the venue machine whose game it is; ignore it when that is not the
     * current machine. Use @ref sb_event_session_players and @ref sb_event_session_player.
     */
    SB_EVT_SESSION_PLAYERS_CHANGED,

    /**
     * @brief Internal use. A Prepare run is waiting for this unit's steps. Raised once per run per
     * process, whether the run was announced or found pending at start or on a reconnect; only for
     * a unit that declared steps with @ref sb_config_add_prepare_step. Use
     * @ref sb_event_prepare_run_requested, then @ref sb_submit_prepare_step for each step.
     */
    SB_EVT_PREPARE_RUN_REQUESTED,

    /**
     * @brief Internal use. The release track was read; raised once per key declared with
     * @ref sb_config_add_release_component, after every read (at start, after each token refresh
     * and on @ref sb_recheck_release_track), whether or not the SDK updated itself. It is queued
     * before the SDK's own update check, but a host that restarts at once may not see it; the next
     * read raises it again. Use @ref sb_event_release_component.
     */
    SB_EVT_RELEASE_COMPONENT,

    /**
     * @brief Internal use. Scorbit support turned full logging on for this device until a time, or
     * turned it off. Raised when support changes it, and again with the current state each time the
     * SDK reads the device config, which it does often, so the same state can arrive many
     * times. No event is raised when Scorbit sends no state. The SDK raises nothing when
     * the time passes: the host switches off itself. Use @ref sb_event_support_logging.
     */
    SB_EVT_SUPPORT_LOGGING_CHANGED,

} sb_event_type_t;

typedef struct sb_event_t sb_event_t;

/**
 * @brief Event callback function type.
 *
 * This callback function is invoked when an event occurs. The function receives a pointer to an
 * sb_event_t structure containing the event data, and a user_data pointer that was provided when
 * setting the callback using @ref sb_config_set_event_callback.
 *
 * - **event**: A pointer to an sb_event_t structure containing the event data.
 * - **user_data**: The user data pointer provided when setting the callback by @ref
 * sb_config_set_event_callback. It can be used to pass context or NULL if not needed.
 *
 * @note The event data is valid only during the callback execution. Use specific event helper
 * functions to parse data (e.g. @ref sb_event_game_start_requested, etc).
 */
typedef void (*sb_event_callback_t)(const sb_event_t *event, void *user_data);

#ifdef __cplusplus
}
#endif

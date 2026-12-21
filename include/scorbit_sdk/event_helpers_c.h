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

#include "scorbit_sdk/event_types_c.h"
#include "scorbit_sdk/common_types_c.h"
#include <scorbit_sdk/export.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Retrieves the type of an event.
 *
 * This function returns the type of the given event.
 *
 * @param [IN] event A pointer to an sb_event_t structure containing the event data.
 * @return The type of the event as an sb_event_type_t value.
 */
SCORBIT_SDK_EXPORT
sb_event_type_t sb_event_type(const sb_event_t *event);

/**
 * @brief Helper function to process a game start requested event.
 *
 * This function processes an event representing a game start request.
 * The event type must be @ref SB_EVT_GAME_START_REQUESTED, otherwise the function
 * returns an error.
 *
 * @param [IN] event A pointer to an sb_event_t structure containing the event data.
 * @param [OUT] players_count A pointer to an integer that will receive the number of players.
 * @return Returns true on success, or false if an error occurs (e.g., wrong event type was given).
 */
SCORBIT_SDK_EXPORT
bool sb_event_game_start_requested(const sb_event_t *event, int *players_count);

/**
 * @brief Helper function to process a credits add requested event.
 *
 * This function processes an event representing a credits add request.
 * The event type must be @ref SB_EVT_CREDITS_ADD_REQUESTED, otherwise the function
 * returns an error.
 *
 * @note After credits are added, @ref sb_set_credits_dropped should be called to notify the system.
 *
 * @param [IN] event A pointer to an sb_event_t structure containing the event data.
 * @param [OUT] credits A pointer to an integer that will receive the number of credits to
 * add.
 * @param [OUT] transaction A pointer to a string that will receive the transaction ID.
 * @return Returns true on success, or false if an error occurs (e.g., wrong event type was given).
 */
SCORBIT_SDK_EXPORT
bool sb_event_credits_add_requested(const sb_event_t *event, int *credits,
                                    const char **transaction);

/**
 * @brief Helper function to process a players updated event.
 *
 * Retrieves the total number of player slots in the event. Each slot corresponds to a player
 * number from 1 to count (inclusive). Use @ref sb_event_player_has_info to determine whether
 * a slot has been claimed (profile info available) or is unclaimed (claim deeplink available).
 *
 * The event type must be @ref SB_EVT_PLAYERS_UPDATED, otherwise the function returns false.
 *
 * @param [IN] event A pointer to an sb_event_t structure containing the event data.
 * @param [OUT] count A pointer to an integer that will receive the number of player slots.
 * @return Returns true on success, or false if an error occurs (e.g., wrong event type was given).
 */
SCORBIT_SDK_EXPORT
bool sb_event_players_updated(const sb_event_t *event, int *count);

/**
 * @brief Checks whether a player slot has profile info (i.e., the slot has been claimed).
 *
 * @param [IN] event A pointer to an sb_event_t structure containing the event data.
 * @param [IN] player The player number (1-based).
 * @param [OUT] has_info A pointer to a bool that will receive true if claimed, false if unclaimed.
 * @return Returns true on success, or false if an error occurs.
 */
SCORBIT_SDK_EXPORT
bool sb_event_player_has_info(const sb_event_t *event, sb_player_t player, bool *has_info);

/**
 * @brief Retrieves the player's ID for the given player number from a players updated event.
 *
 * @param [IN] event A pointer to an sb_event_t structure containing the event data.
 * @param [IN] player The player number (1-based).
 * @param [OUT] id A pointer to a string pointer that will receive the player's ID.
 * @return Returns true on success, or false if an error occurs.
 */
SCORBIT_SDK_EXPORT
bool sb_event_player_id(const sb_event_t *event, sb_player_t player, const char **id);

/**
 * @brief Retrieves the player's preferred display name for the given player number.
 *
 * @param [IN] event A pointer to an sb_event_t structure containing the event data.
 * @param [IN] player The player number (1-based).
 * @param [OUT] name A pointer to a string pointer that will receive the preferred name.
 * @return Returns true on success, or false if an error occurs.
 */
SCORBIT_SDK_EXPORT
bool sb_event_player_preferred_name(const sb_event_t *event, sb_player_t player, const char **name);

/**
 * @brief Retrieves the player's name for the given player number.
 *
 * @param [IN] event A pointer to an sb_event_t structure containing the event data.
 * @param [IN] player The player number (1-based).
 * @param [OUT] name A pointer to a string pointer that will receive the player's name.
 * @return Returns true on success, or false if an error occurs.
 */
SCORBIT_SDK_EXPORT
bool sb_event_player_name(const sb_event_t *event, sb_player_t player, const char **name);

/**
 * @brief Retrieves the player's initials for the given player number.
 *
 * @param [IN] event A pointer to an sb_event_t structure containing the event data.
 * @param [IN] player The player number (1-based).
 * @param [OUT] initials A pointer to a string pointer that will receive the initials.
 * @return Returns true on success, or false if an error occurs.
 */
SCORBIT_SDK_EXPORT
bool sb_event_player_initials(const sb_event_t *event, sb_player_t player, const char **initials);

/**
 * @brief Retrieves the player's profile picture URL for the given player number.
 *
 * @param [IN] event A pointer to an sb_event_t structure containing the event data.
 * @param [IN] player The player number (1-based).
 * @param [OUT] url A pointer to a string pointer that will receive the picture URL.
 * @return Returns true on success, or false if an error occurs.
 */
SCORBIT_SDK_EXPORT
bool sb_event_player_picture_url(const sb_event_t *event, sb_player_t player, const char **url);

/**
 * @brief Retrieves the claim deeplink URL for an unclaimed player slot.
 *
 * @param [IN] event A pointer to an sb_event_t structure containing the event data.
 * @param [IN] player The player number (1-based).
 * @param [OUT] url A pointer to a string pointer that will receive the claim deeplink URL.
 * @return Returns true on success, or false if an error occurs.
 */
SCORBIT_SDK_EXPORT
bool sb_event_player_claim_deeplink(const sb_event_t *event, sb_player_t player, const char **url);

/**
 * @brief Helper function to process a player picture ready event.
 *
 * Retrieves the player number and the downloaded picture data from the event.
 * The event type must be @ref SB_EVT_PLAYER_PICTURE_READY, otherwise the function returns false.
 *
 * @param [IN] event A pointer to an sb_event_t structure containing the event data.
 * @param [OUT] player A pointer that will receive the player number.
 * @param [OUT] data A pointer to a uint8_t pointer that will receive the picture data.
 * @param [OUT] size A pointer to a size_t that will receive the picture data size.
 * @return Returns true on success, or false if an error occurs.
 */
SCORBIT_SDK_EXPORT
bool sb_event_player_picture_ready(const sb_event_t *event, sb_player_t *player,
                                   const uint8_t **data, size_t *size);

/**
 * @brief Helper function to process a diagnostics upload requested event.
 *
 * The event type must be @ref SB_EVT_DIAGNOSTICS_UPLOAD_REQUESTED, otherwise the function
 * returns false.
 *
 * @param [IN] event A pointer to an sb_event_t structure containing the event data.
 * @param [OUT] include_recordings A pointer to a bool that will receive whether recordings
 * should be included.
 * @return Returns true on success, or false if an error occurs (e.g., wrong event type was given).
 */
SCORBIT_SDK_EXPORT
bool sb_event_diagnostics_upload_requested(const sb_event_t *event, bool *include_recordings);

/**
 * @brief Helper function to process a diagnostics uploaded event.
 *
 * The event type must be @ref SB_EVT_DIAGNOSTICS_UPLOADED, otherwise the function returns false.
 *
 * @param [IN] event A pointer to an sb_event_t structure containing the event data.
 * @param [OUT] success A pointer to a bool that will receive whether the upload succeeded.
 * @return Returns true on success, or false if an error occurs (e.g., wrong event type was given).
 */
SCORBIT_SDK_EXPORT
bool sb_event_diagnostics_uploaded(const sb_event_t *event, bool *success);

// -------------------------------- Pricing helpers --------------------------------

/**
 * @brief Extract the free_play flag from a @ref SB_EVT_PRICING_RECEIVED event.
 *
 * @param [IN] event A pointer to an sb_event_t structure containing the event data.
 * @param [OUT] free_play A pointer to a bool that will receive the free play value.
 * @return Returns true on success, or false if the event type does not match.
 */
SCORBIT_SDK_EXPORT
bool sb_event_pricing_free_play(const sb_event_t *event, bool *free_play);

/**
 * @brief Extract the payments_enabled flag from a @ref SB_EVT_PRICING_RECEIVED event.
 *
 * @param [IN] event A pointer to an sb_event_t structure containing the event data.
 * @param [OUT] payments_enabled A pointer to a bool that will receive the payments enabled value.
 * @return Returns true on success, or false if the event type does not match.
 */
SCORBIT_SDK_EXPORT
bool sb_event_pricing_payments_enabled(const sb_event_t *event, bool *payments_enabled);

/**
 * @brief Get the effective price per credit as a decimal string (e.g. "0.75").
 *
 * Returns false when the event type does not match or the machine is in free play
 * (prices are null).
 *
 * @param [IN] event A pointer to an sb_event_t structure containing the event data.
 * @param [OUT] price A pointer to a string pointer that will receive the price.
 * @return Returns true on success, or false if unavailable.
 */
SCORBIT_SDK_EXPORT
bool sb_event_pricing_credit_price(const sb_event_t *event, const char **price);

/**
 * @brief Get the regular (non-discounted) price per credit as a decimal string.
 *
 * @param [IN] event A pointer to an sb_event_t structure containing the event data.
 * @param [OUT] price A pointer to a string pointer that will receive the regular price.
 * @return Returns true on success, or false if unavailable.
 */
SCORBIT_SDK_EXPORT
bool sb_event_pricing_credit_regular_price(const sb_event_t *event, const char **price);

/**
 * @brief Get the sale price per credit as a decimal string, if a discount is active.
 *
 * @param [IN] event A pointer to an sb_event_t structure containing the event data.
 * @param [OUT] price A pointer to a string pointer that will receive the sale price.
 * @return Returns true on success, or false if there is no active sale or the event type
 *         does not match.
 */
SCORBIT_SDK_EXPORT
bool sb_event_pricing_credit_sale_price(const sb_event_t *event, const char **price);

/**
 * @brief Get the number of credit bundles available.
 *
 * @param [IN] event A pointer to an sb_event_t structure containing the event data.
 * @param [OUT] count A pointer to an int that will receive the bundle count.
 * @return Returns true on success, or false if the event type does not match.
 */
SCORBIT_SDK_EXPORT
bool sb_event_pricing_bundles_count(const sb_event_t *event, int *count);

/**
 * @brief Get the number of credits in a bundle at the given index.
 *
 * @param [IN] event A pointer to an sb_event_t structure containing the event data.
 * @param [IN] index The 0-based bundle index.
 * @param [OUT] credits A pointer to an int that will receive the number of credits.
 * @return Returns true on success, or false if the index is out of range.
 */
SCORBIT_SDK_EXPORT
bool sb_event_pricing_bundle_credits(const sb_event_t *event, int index, int *credits);

/**
 * @brief Get the effective price for a bundle as a decimal string (e.g. "3.00").
 *
 * @param [IN] event A pointer to an sb_event_t structure containing the event data.
 * @param [IN] index The 0-based bundle index.
 * @param [OUT] price A pointer to a string pointer that will receive the price.
 * @return Returns true on success, or false if the index is out of range.
 */
SCORBIT_SDK_EXPORT
bool sb_event_pricing_bundle_price(const sb_event_t *event, int index, const char **price);

/**
 * @brief Get the regular (non-discounted) price for a bundle as a decimal string.
 *
 * @param [IN] event A pointer to an sb_event_t structure containing the event data.
 * @param [IN] index The 0-based bundle index.
 * @param [OUT] price A pointer to a string pointer that will receive the regular price.
 * @return Returns true on success, or false if the index is out of range.
 */
SCORBIT_SDK_EXPORT
bool sb_event_pricing_bundle_regular_price(const sb_event_t *event, int index, const char **price);

/**
 * @brief Get the sale price for a bundle as a decimal string, if a discount is active.
 *
 * @param [IN] event A pointer to an sb_event_t structure containing the event data.
 * @param [IN] index The 0-based bundle index.
 * @param [OUT] price A pointer to a string pointer that will receive the sale price.
 * @return Returns true on success, or false if there is no active sale or index is out of range.
 */
SCORBIT_SDK_EXPORT
bool sb_event_pricing_bundle_sale_price(const sb_event_t *event, int index, const char **price);

/**
 * @brief Helper function to process a pairing status changed event.
 *
 * The event type must be @ref SB_EVT_PAIRING_STATUS_CHANGED, otherwise the function
 * returns false.
 *
 * @param [IN] event A pointer to an sb_event_t structure containing the event data.
 * @param [OUT] is_paired A pointer to a bool that will receive the new pairing state
 *              (true = paired, false = unpaired).
 * @return Returns true on success, or false if an error occurs (e.g., wrong event type was given).
 */
SCORBIT_SDK_EXPORT
bool sb_event_pairing_status_changed(const sb_event_t *event, bool *is_paired);

/**
 * @brief Helper function to process a @ref SB_EVT_MACHINE_CHANGED event.
 *
 * @param [IN] event A pointer to an sb_event_t structure containing the event data.
 * @param [OUT] venuemachine Receives the new VenueMachine uuid; valid only during the event
 * callback.
 * @return Returns true on success, or false if the event type is wrong.
 */
SCORBIT_SDK_EXPORT
bool sb_event_machine_changed(const sb_event_t *event, const char **venuemachine);

/**
 * @brief Helper function to process an achievement unlocked event.
 *
 * The event type must be @ref SB_EVT_ACHIEVEMENT_UNLOCKED, otherwise the function returns false.
 * It is raised once Scorbit granted the achievement, so it can be presented at once. Any output
 * pointer may be NULL.
 *
 * @param [IN] event A pointer to an sb_event_t structure containing the event data.
 * @param [OUT] key The achievement key; valid during the callback only.
 * @param [OUT] player The player number the achievement was granted to.
 * @return Returns true on success, or false if an error occurs (e.g., wrong event type was given).
 */
SCORBIT_SDK_EXPORT
bool sb_event_achievement_unlocked(const sb_event_t *event, const char **key, sb_player_t *player);

/**
 * @brief Reads the name of the achievement of an achievement unlocked event.
 *
 * @param [IN] event The event.
 * @param [OUT] name The name; valid during the callback only.
 * @return Returns true on success, or false for a wrong event type.
 */
SCORBIT_SDK_EXPORT
bool sb_event_achievement_name(const sb_event_t *event, const char **name);

/**
 * @brief Reads the description of the achievement of an achievement unlocked event.
 *
 * @param [IN] event The event.
 * @param [OUT] description The description; valid during the callback only.
 * @return Returns true on success, or false for a wrong event type.
 */
SCORBIT_SDK_EXPORT
bool sb_event_achievement_description(const sb_event_t *event, const char **description);

/**
 * @brief Reads the artwork of the achievement of an achievement unlocked event.
 *
 * The artwork is of the kind chosen with @ref sb_config_set_achievement_artwork.
 *
 * @param [IN] event The event.
 * @param [OUT] data The artwork's bytes; valid during the callback only.
 * @param [OUT] size Their size.
 * @return Returns false for a wrong event type, or when there is no artwork: none was chosen, the
 * achievement has none of that kind, or it couldn't be downloaded.
 */
SCORBIT_SDK_EXPORT
bool sb_event_achievement_artwork(const sb_event_t *event, const uint8_t **data, size_t *size);

/**
 * @brief Helper function to process a competition goal event.
 *
 * The event type must be @ref SB_EVT_COMPETITION_GOAL_RECEIVED, otherwise the function returns
 * false. The SDK installs the goal itself: held in memory, then confirmed to Scorbit; a restart
 * ends the attempt. The event is raised once Scorbit has confirmed it. The attempt starts in the
 * first game after it was installed in which its player holds a slot; the game does nothing for
 * it. Any output pointer may be NULL.
 *
 * @param [IN] event A pointer to an sb_event_t structure containing the event data.
 * @param [OUT] attempt The attempt token; valid during the callback only.
 * @param [OUT] player The admitted player's user uuid; valid during the callback only.
 * @param [OUT] position The position Scorbit expects the player at, or 0 when it gave none.
 * @return Returns true on success, or false if the event type is wrong.
 */
SCORBIT_SDK_EXPORT
bool sb_event_competition_goal(const sb_event_t *event, const char **attempt, const char **player,
                               int *position);

/**
 * @brief Reads the name of a competition goal: the goal achievement's, to show the player.
 *
 * @param [IN] event The event.
 * @param [OUT] name The name, empty when Scorbit sent none; valid during the callback only.
 * @return Returns true on success, or false for a wrong event type.
 */
SCORBIT_SDK_EXPORT
bool sb_event_competition_goal_name(const sb_event_t *event, const char **name);

/**
 * @brief Reads a challenge reveal: the whole publication from Scorbit, unparsed.
 *
 * After a game ends, Scorbit may offer a player of that game a challenge, or invite an unclaimed
 * seat to sign up, for the game to show; showing it is optional. The JSON is the publication on
 * the machine's control channel, `{"type":"solo.reveal","payload":{...}}`, re-serialized as for
 * @ref sb_event_attract_document. The payload holds:
 * - `kind`: `"challenge"`, or `"signup"` for a seat with no player.
 * - `reveal_id`: the reveal's id. The SDK drops a repeated delivery of a reveal it has raised.
 * - `session`: the uuid of the game that just ended.
 * - `position`: the seat, from 1; for `"signup"`, the first seat with no player.
 * - `lines`: the challenges on offer, lowest target first; empty for `"signup"`. Each has `tier`
 *   (`"beat"` for the lowest, `"crush"` for the next: show the tier, not `line`), `line` (for
 *   logs only), `target` (a score of at least this wins), `fee_cents` (0 when free),
 *   `prize_cents`, `prize_kind` (`"cash"` or `"credit"`) and `prize_text`, the prize formatted to
 *   show (`"$4"`, `"FREE GAME"`).
 * - `final_score`: the seat's final score, or null for `"signup"`.
 * - `near_miss_by`: how far the score fell short of the lowest target when it came close, or null.
 * - `expires_at`: when the offer ends, in Unix seconds. The cabinet clock may be off, so stop
 *   showing it at the earlier of `expires_at` and 300 s after it arrived.
 *
 * The SDK raises a reveal only for the last game this process finished, and only until a later
 * game starts: one that names an earlier game, or arrives after a restart, is dropped. Show it a
 * few seconds after game over, and take it down when the next game starts. Ignore a
 * reveal whose venue machine is not the current one, and ignore keys you don't know: Scorbit may
 * add more.
 *
 * @param [IN] event The event, of type @ref SB_EVT_CHALLENGE_REVEAL_RECEIVED.
 * @param [OUT] venue_machine The venue machine's uuid, from the channel name; valid during the
 * callback only.
 * @param [OUT] json The publication as JSON; valid during the callback only.
 * @return Returns true on success, or false for a wrong event type.
 */
SCORBIT_SDK_EXPORT
bool sb_event_challenge_reveal(const sb_event_t *event, const char **venue_machine,
                               const char **json);

// ------------------ OEM providers can ignore the event helpers below ------------------

SCORBIT_SDK_EXPORT
bool sb_event_config_received(const sb_event_t *event, const char **config_json);

SCORBIT_SDK_EXPORT
bool sb_event_scorbitd_update_received(const sb_event_t *event, const char **update_json);

SCORBIT_SDK_EXPORT
bool sb_event_scorbitd_updated(const sb_event_t *event, const char **version,
                               const char **executable_path);

SCORBIT_SDK_EXPORT
bool sb_event_firmwares_list_received(const sb_event_t *event, const char **firmwares_list);

/**
 * @brief Helper function to process a @ref SB_EVT_HARDWARE_PROBE_REQUESTED event.
 *
 * @param [IN] event A pointer to an sb_event_t structure containing the event data.
 * @param [OUT] run_id Receives the probe run id; valid only during the event callback.
 * @param [OUT] force_re_detect Receives whether cached hardware detection must be bypassed.
 * @return Returns true on success, or false if the event type is wrong.
 */
SCORBIT_SDK_EXPORT
bool sb_event_hardware_probe_requested(const sb_event_t *event, const char **run_id,
                                       bool *force_re_detect);

/**
 * @brief Helper function to process a @ref SB_EVT_PROBE_FLASH_REQUESTED event.
 *
 * @param [IN] event A pointer to an sb_event_t structure containing the event data.
 * @param [OUT] run_id Receives the flash run id; valid only during the event callback.
 * @param [OUT] request_json Receives the run as a JSON object: probe, target_build, sha256, size,
 * deadline and image_url; valid only during the event callback.
 * @return Returns true on success, or false if the event type is wrong.
 */
SCORBIT_SDK_EXPORT
bool sb_event_probe_flash_requested(const sb_event_t *event, const char **run_id,
                                    const char **request_json);

/**
 * @brief Internal use. Helper function to process a @ref SB_EVT_PREPARE_RUN_REQUESTED event.
 *
 * @param [IN] event A pointer to an sb_event_t structure containing the event data.
 * @param [OUT] run_id Receives the run id, lower case; valid only during the event callback.
 * @param [OUT] request_json Receives the run as the server sent it: run_id, deadline (ISO 8601)
 * and steps, a list of {name} still waiting for this unit, in run order; valid only during the
 * event callback.
 * @return Returns true on success, or false if the event type is wrong.
 */
SCORBIT_SDK_EXPORT
bool sb_event_prepare_run_requested(const sb_event_t *event, const char **run_id,
                                    const char **request_json);

/**
 * @brief Internal use. Helper function to process a @ref SB_EVT_RELEASE_COMPONENT event.
 *
 * @param [IN] event A pointer to an sb_event_t structure containing the event data.
 * @param [OUT] key Receives the release track key, as declared with
 * @ref sb_config_add_release_component; valid only during the event callback.
 * @param [OUT] component_json Receives that key's object as the server sent it (for example a
 * version and a list of assets), or an empty string when the track has none for this key; valid
 * only during the event callback. An empty string means there is nothing to install, not that an
 * installed component should be removed.
 * @return Returns true on success, or false if the event type is wrong.
 */
SCORBIT_SDK_EXPORT
bool sb_event_release_component(const sb_event_t *event, const char **key,
                                const char **component_json);

/**
 * @brief Internal use. Reads a @ref SB_EVT_SUPPORT_LOGGING_CHANGED event.
 *
 * While support logging is on, the host keeps its full log so that a diagnostics upload carries
 * it. The state is passed on as Scorbit sent it, so treat each event as the whole state: the same
 * state can arrive again. Persist it, and switch off yourself once @p until has passed; the SDK
 * raises no event then.
 *
 * @param [IN] event The event, of type @ref SB_EVT_SUPPORT_LOGGING_CHANGED.
 * @param [OUT] enabled Receives true while support logging is on.
 * @param [OUT] until Receives when it ends, in wall-clock Unix seconds; 0 when off.
 * @return Returns true on success, or false for a wrong event type.
 */
SCORBIT_SDK_EXPORT
bool sb_event_support_logging(const sb_event_t *event, bool *enabled, int64_t *until);

/**
 * @brief Helper function to process a @ref SB_EVT_LIVE_DMD_REQUESTED event.
 *
 * Both values are passed on as the server sent them. Publish the display to @p channel with
 * @ref sb_publish until @p until; each new event replaces both.
 *
 * @param [IN] event A pointer to an sb_event_t structure containing the event data.
 * @param [OUT] channel Receives the channel to publish to; valid only during the event callback.
 * @param [OUT] until Receives the deadline, in wall-clock Unix seconds.
 * @return Returns true on success, or false if the event type is wrong.
 */
SCORBIT_SDK_EXPORT
bool sb_event_live_dmd_requested(const sb_event_t *event, const char **channel, int64_t *until);

/**
 * @brief Reads an attract mode document: the whole publication from Scorbit, unparsed.
 *
 * The JSON is the publication on `attract:{venue_machine}`, for example
 * `{"type":"attract_document","payload":{...},"metadata":{...}}`, re-serialized by the SDK: the
 * same JSON, though not necessarily byte for byte. Ignore a document whose venue machine is not the
 * current one.
 *
 * @param [IN] event The event, of type @ref SB_EVT_ATTRACT_DOCUMENT_RECEIVED.
 * @param [OUT] venue_machine The venue machine's uuid, from the channel name; valid during the
 * callback only.
 * @param [OUT] json The publication as JSON; valid during the callback only.
 * @return Returns true on success, or false for a wrong event type.
 */
SCORBIT_SDK_EXPORT
bool sb_event_attract_document(const sb_event_t *event, const char **venue_machine,
                               const char **json);

/**
 * @brief Reads a lobby: the whole publication from Scorbit, unparsed.
 *
 * The JSON is the publication on `lobby:{venue_machine}`, for example
 * `{"type":"setup_game","payload":{"players":[...]},"metadata":{...}}`; a cleared lobby has an
 * empty payload. Re-serialized as for @ref sb_event_attract_document.
 *
 * @param [IN] event The event, of type @ref SB_EVT_LOBBY_RECEIVED.
 * @param [OUT] venue_machine The venue machine's uuid, from the channel name; valid during the
 * callback only.
 * @param [OUT] json The publication as JSON; valid during the callback only.
 * @return Returns true on success, or false for a wrong event type.
 */
SCORBIT_SDK_EXPORT
bool sb_event_lobby(const sb_event_t *event, const char **venue_machine, const char **json);

/**
 * @brief Reads which session a players change is for, and how many positions it has.
 *
 * The first event for a session (`is_first`) is its baseline; later ones come only when a
 * position's claim or display name changes. A claim is a position going from unclaimed to claimed
 * against the previous event for the same session. Read each position with @ref
 * sb_event_session_player.
 *
 * @param [IN] event The event, of type @ref SB_EVT_SESSION_PLAYERS_CHANGED.
 * @param [OUT] venue_machine The venue machine whose game the session is, as in
 * @ref sb_event_lobby; ignore the event when it is not the current machine (one queued before a
 * machine switch can arrive after it). Valid during the callback only.
 * @param [OUT] session_uuid The session's uuid; valid during the callback only.
 * @param [OUT] is_first True for the session's first event, its baseline.
 * @param [OUT] game_active True while the game is in progress.
 * @param [OUT] count The number of positions, numbered 1 to count.
 * @return Returns true on success, or false for a wrong event type.
 */
SCORBIT_SDK_EXPORT
bool sb_event_session_players(const sb_event_t *event, const char **venue_machine,
                              const char **session_uuid, bool *is_first, bool *game_active,
                              int *count);

/**
 * @brief Reads one position of a players change.
 *
 * @param [IN] event The event, of type @ref SB_EVT_SESSION_PLAYERS_CHANGED.
 * @param [IN] position The position, 1 to the count from @ref sb_event_session_players.
 * @param [OUT] claimed True when a player has claimed the position.
 * @param [OUT] player_id The player's id, empty when unclaimed; valid during the callback only.
 * @param [OUT] display_name The player's display name (the same as the lobby's), empty when
 * unclaimed or when Scorbit sent none; valid during the callback only.
 * @return Returns true on success, or false for a wrong event type or position.
 */
SCORBIT_SDK_EXPORT
bool sb_event_session_player(const sb_event_t *event, sb_player_t position, bool *claimed,
                             const char **player_id, const char **display_name);

#ifdef __cplusplus
}
#endif

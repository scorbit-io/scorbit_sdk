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

#include <scorbit_sdk/export.h>
#include "common_types_c.h"
#include "config_c.h"
#include "leaderboard_c.h"
#include "table_mappings_c.h"
#include "net_types_c.h"
#include "event_types_c.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Create a game state.
 *
 * Creates and initializes a game state using the provided configuration object.
 * Use this function at the start of the application. When the application terminates,
 * call @ref sb_destroy_game_state to release the allocated resources.
 *
 * Before calling this function, you must:
 * 1. Create a config with @ref sb_config_create
 * 2. Set required properties (provider, machine_id, game_code_version)
 * 3. Set authentication: either @ref sb_config_set_encrypted_key (for non-TPM machines)
 *    or @ref sb_config_set_signer (for TPM machines)
 *
 * @note Normally, one game state per application is sufficient.
 *
 * @param config The configuration object created by @ref sb_config_create.
 *               Must have authentication configured (encrypted key or signer).
 *
 * @return A handle to the game state, or NULL if creation fails or config is invalid.
 *
 * Example:
 * @code
 * sb_config_t config = sb_config_create();
 * sb_config_set_provider(config, "myprovider");
 * sb_config_set_machine_id(config, 4419);
 * sb_config_set_game_code_version(config, "1.0.0");
 * sb_config_set_encrypted_key(config, encrypted_key);
 *
 * sb_game_handle_t handle = sb_create_game_state(config);
 * sb_config_destroy(config);
 * @endcode
 */
SCORBIT_SDK_EXPORT
sb_game_handle_t sb_create_game_state(sb_config_t config);

/**
 * @brief Destroy the game state.
 *
 * Frees the resources associated with the game state created by @ref sb_create_game_state.
 * This function should be called when the application finishes.
 *
 * @param handle The game handle created by @ref sb_create_game_state. If the handle is NULL,
 * the function does nothing.
 */
SCORBIT_SDK_EXPORT
void sb_destroy_game_state(sb_game_handle_t handle);

/**
 * @brief Mark the game as started.
 *
 * This function sets the game session active, resetting the game state. It initializes the
 * active player to Player 1 with a score of 0, and sets the current ball to 1.
 *
 * If the game is already in progress, this function has no effect.
 *
 * @note After starting the game, @ref sb_commit must be called to notify the cloud. Optionally,
 * before calling @ref sb_commit, the active player, scores, modes, or current ball can be
 * modified.
 *
 * @param handle The game handle created by @ref sb_create_game_state.
 * @param origin The origin of the game start. This indicates how the game was started, such as
 * by pressing the start button or via a request from the lobby. See
 * @ref sb_game_start_origin_t for details and @ref SB_EVENT_GAME_START_REQUESTED
 * event.
 */
SCORBIT_SDK_EXPORT
void sb_set_game_started(sb_game_handle_t handle, sb_game_start_origin_t origin);

/**
 * @brief Mark the game as finished.
 *
 * Marks the game as completed. Call this function when the game ends.
 *
 * @note This function automatically commits changes with @ref sb_commit.
 *
 * @warning After the game is finished, you can't add any mode or change the players' scores.
 *
 * @param handle The game handle created by @ref sb_create_game_state.
 */
SCORBIT_SDK_EXPORT
void sb_set_game_finished(sb_game_handle_t handle);

/**
 * @brief Report loss of physical score input during the current game.
 *
 * Call before passing any recovered game state. For goals judged on values a gap can't fake (score;
 * in a one-player game, also session time and mode counts of at least N), the current player's
 * competition timing continues through the gap: a goal met during it counts from the first state
 * passed after it, so their time can only get longer. Any other player's timing stops, as a turn
 * of theirs may have been lost. Goals measuring balls, mode activations, ball numbers, calendar
 * windows or event registers stop timing at a gap. Each gap is reported to Scorbit as evidence
 * for each competition attempt in this game. Game state and ordinary scoring are unaffected.
 *
 * @param handle The game handle created by @ref sb_create_game_state.
 */
SCORBIT_SDK_EXPORT
void sb_report_competition_input_gap(sb_game_handle_t handle);

/**
 * @brief Set the current ball number.
 *
 * Updates the current ball number in the game. When the game starts, the ball number is
 * automatically set to 1.
 *
 * @param handle The game handle created by @ref sb_create_game_state.
 * @param ball The ball number [1-9]. If the ball number is out of range, the function does
 * nothing.
 */
SCORBIT_SDK_EXPORT
void sb_set_current_ball(sb_game_handle_t handle, sb_ball_t ball);

/**
 * @brief Set the active player.
 *
 * Updates the current active player in the game. By default, player 1 is the active player.
 *
 * @note If active player was set while player is not yet exists, new player will be added with
 * score 0 and set active.
 *
 * @param handle The game handle created by @ref sb_create_game_state.
 * @param player The player's number [1-9]. Typically, up to 6 players are supported in pinball.
 * If the player number is out of range, the function does nothing.
 */
SCORBIT_SDK_EXPORT
void sb_set_active_player(sb_game_handle_t handle, sb_player_t player);

/**
 * @brief Set the player's score.
 *
 * Updates the specified player's score. If the new score is the same as the current score,
 * no update is made.
 *
 * @param handle The game handle created by @ref sb_create_game_state.
 * @param player The player's number [1-9]. If the player number is out of range, the function
 * does nothing.
 * @param score The player's new score.
 * @param feature The score feature (i.e. what game feature caused score bump, like spinner, etc.).
 * If the feature is not set, it is 0.
 */
SCORBIT_SDK_EXPORT
void sb_set_score(sb_game_handle_t handle, sb_player_t player, sb_score_t score,
                  sb_score_feature_t feature);

/**
 * @brief Add a mode to the game.
 *
 * Adds a mode to the game's active mode list. If the mode already exists, the function skips it.
 * To remove a mode, use @ref sb_remove_mode. All modes can be cleared at once using
 * @ref sb_clear_modes.
 *
 * @param handle The game handle created by @ref sb_create_game_state.
 * @param mode The mode to add (e.g., "MB:Multiball").
 */
SCORBIT_SDK_EXPORT
void sb_add_mode(sb_game_handle_t handle, const char *mode);

/**
 * @brief Add a mode that expires automatically after a duration.
 *
 * Adds a mode to the game's active mode list. The SDK removes it when the duration elapses; you do
 * not need to call @ref sb_remove_mode for that (though you may still call it to remove the mode
 * early). If the same mode is added again before it expires, it is moved to the front of the mode
 * list and the expiration time is reset using the new duration.
 *
 * @param duration_seconds Unsigned duration in whole seconds. **0** is normalized to **3** seconds
 * (recommended default for transient UI modes). Values **greater than 10** are clamped to **10**
 * seconds (maximum). Values **1-10** are used as-is. **3** seconds is the recommended duration.
 *
 * @param handle The game handle created by @ref sb_create_game_state.
 * @param mode The mode to add (e.g., "MB:Multiball").
 * @param duration_seconds See normalization rules above.
 *
 * Example (recommended 3 second duration):
 * @code
 * sb_add_mode_expiring(handle, "MB:Multiball", 3);
 * @endcode
 */
SCORBIT_SDK_EXPORT
void sb_add_mode_expiring(sb_game_handle_t handle, const char *mode, uint32_t duration_seconds);

/**
 * @brief Mark a mode as completed.
 *
 * Reports that the player has *completed* (achieved, finished, beaten) a mode, as opposed to
 * merely being in it. Regular modes added with @ref sb_add_mode or @ref sb_add_mode_expiring
 * describe what is happening right now; a completed mode is a one-shot event telling what the
 * player accomplished, e.g. the multiball was won rather than just started.
 *
 * Completed modes are meant to be used by achievements: the game marks the moments it considers
 * noteworthy, and those marks are matched against achievement conditions.
 *
 * A completed mode is not a regular mode: it is not added to the active mode list, it is not
 * affected by @ref sb_remove_mode or @ref sb_clear_modes, and it is not published as a current
 * game mode.
 *
 * @note Being events and not a state, completed modes are reported only in the update which
 * follows the call, i.e. in a single history row, and are not repeated in the subsequent ones. If
 * several modes are marked as completed before the next update, they are all reported together in
 * that one row. Marking a mode as completed makes the game state changed, so the next
 * @ref sb_commit sends an update even if nothing else has changed.
 *
 * @param handle The game handle created by @ref sb_create_game_state.
 * @param mode The completed mode (e.g., "NA:The Tale of the Forty Thieves").
 *
 * Example:
 * @code
 * sb_add_mode(handle, "NA:The Tale of the Forty Thieves");     // the mode started
 * sb_commit(handle);
 * // ... player beats the mode ...
 * sb_set_mode_completed(handle, "NA:The Tale of the Forty Thieves");
 * sb_remove_mode(handle, "NA:The Tale of the Forty Thieves");  // the mode is over
 * sb_commit(handle);
 * @endcode
 */
SCORBIT_SDK_EXPORT
void sb_set_mode_completed(sb_game_handle_t handle, const char *mode);

/**
 * @brief Add a value to a named game event register.
 *
 * A game event is a named 64-bit counter that the game accumulates: spinner spins, ramps, targets
 * hit. Unlike a mode, which is a state with a lifetime, a game event is a running total the game
 * adds to. Game events are matched against achievement conditions (e.g. "10,000 spins, for
 * life"). They are unrelated to the SDK's events (@ref sb_event_t), which the SDK raises.
 *
 * @note Like completed modes, game event operations are one-shot: each call is recorded in the
 * `events` column of the history row produced by the next @ref sb_commit only, and is not
 * repeated afterwards. Several calls before a commit are all recorded in that one row. Adding a
 * game event makes the game state changed, so the next @ref sb_commit sends an update even if
 * nothing else has changed.
 *
 * @param handle The game handle created by @ref sb_create_game_state.
 * @param name The event name (e.g., "spins"). It must not be empty and must not contain `;`,
 * `=`, `,`, `"` or a newline; such a call is ignored. Names are case-sensitive.
 * @param value The amount to add; it may be negative to reduce the register.
 *
 * Example:
 * @code
 * sb_add_game_event(handle, "spins", 3);
 * sb_commit(handle);
 * @endcode
 */
SCORBIT_SDK_EXPORT
void sb_add_game_event(sb_game_handle_t handle, const char *name, int64_t value);

/**
 * @brief Remove a mode from the game.
 *
 * Removes a mode from the game's active mode list. If the mode does not exist, the function skips
 * it. To remove all modes at once, use @ref sb_clear_modes.
 *
 * @param handle The game handle created by @ref sb_create_game_state.
 * @param mode The mode to remove (e.g., "MB:Multiball"). If the mode doesn't exist, the
 * function does nothing.
 */
SCORBIT_SDK_EXPORT
void sb_remove_mode(sb_game_handle_t handle, const char *mode);

/**
 * @brief Clear all modes.
 *
 * Removes all modes from the game's active mode list.
 *
 * @param handle The game handle created by @ref sb_create_game_state.
 */
SCORBIT_SDK_EXPORT
void sb_clear_modes(sb_game_handle_t handle);

/**
 * @brief Commit changes to the game state.
 *
 * Applies all changes made to the game state. This function should be called after
 * any modifications to the game state, such as @ref sb_set_active_player, @ref sb_set_score, @ref
 * sb_add_mode, @ref sb_add_mode_expiring, @ref sb_remove_mode, or @ref sb_clear_modes.
 *
 * If nothing was changed, this function does nothing.
 *
 * @param handle The game handle created by @ref sb_create_game_state.
 */
SCORBIT_SDK_EXPORT
void sb_commit(sb_game_handle_t handle);

// ----------------------------------------------------------------

/**
 * @brief Retrieves the current authentication status.
 *  * Key statuses to consider:
 * - @ref SB_NET_AUTHENTICATED_UNPAIRED: Authentication succeeded, but pairing is not
 * established.
 * - @ref SB_NET_AUTHENTICATED_PAIRED: Authentication succeeded, and pairing is established.
 * - @ref SB_NET_AUTHENTICATION_FAILED: The authentication process failed, indicating a
 * signing error.
 *
 *  * @return The current authentication status as an @ref sb_auth_status_t value.
 */
SCORBIT_SDK_EXPORT
sb_auth_status_t sb_get_status(sb_game_handle_t handle);

/*
 * Connectivity evidence. sb_get_status() changes after the network is lost only when the token next
 * refreshes, so a host that wants to report "offline" sooner polls these instead and applies
 * its own thresholds. All are cheap, non-blocking and safe from any thread.
 */

/**
 * @brief Whether the realtime (Centrifugo) connection is up.
 * @param handle The game handle created by @ref sb_create_game_state.
 * @return true only while connected; false while connecting or disconnected.
 */
SCORBIT_SDK_EXPORT
bool sb_realtime_connected(sb_game_handle_t handle);

/**
 * @brief Seconds since the last REST call that got a 2xx or 304 answer, on a monotonic clock.
 *
 * REST calls here and in @ref sb_rest_transport_failures are the requests to the Scorbit API that
 * authenticate the device and use its session, the realtime token's included. Not counted:
 * soft-key provisioning, which runs only while the device has no identity yet, and file and
 * artwork downloads, which may be served from other hosts.
 * @param handle The game handle created by @ref sb_create_game_state.
 * @return The seconds, or -1 if no REST call has succeeded yet.
 */
SCORBIT_SDK_EXPORT
int64_t sb_seconds_since_rest_success(sb_game_handle_t handle);

/**
 * @brief Consecutive REST attempts that got no HTTP response at all, since the last success.
 *
 * A transport failure is an attempt with no response: DNS, connect, TLS or timeout. Any HTTP
 * response, whatever its status (401 and 5xx included), neither counts nor resets the count;
 * only a 2xx or 304 resets it to 0. Every attempt counts, the SDK's own retries included, across
 * all REST calls (see @ref sb_seconds_since_rest_success).
 * @param handle The game handle created by @ref sb_create_game_state.
 * @return The count.
 */
SCORBIT_SDK_EXPORT
uint32_t sb_rest_transport_failures(sb_game_handle_t handle);

/**
 * @brief Seconds since the last reply from the heartbeat server, on a monotonic clock.
 *
 * Keeps counting after the heartbeat stops (the SDK stops it after an authentication failure and
 * restarts it on the next success); it never returns to -1. -1 means no reply has arrived yet,
 * which is no evidence either way, not evidence of lost connectivity.
 * @param handle The game handle created by @ref sb_create_game_state.
 * @return The seconds, or -1 if no reply has arrived yet.
 */
SCORBIT_SDK_EXPORT
int64_t sb_seconds_since_heartbeat_reply(sb_game_handle_t handle);

/**
 * @brief Retrieve the machine's UUID.
 *
 * If the machine UUID was not explicitly provided, it will be derived from the MAC address.
 *
 * @note The pointer to the string remains valid until this function is called again or the handle
 * is destroyed.
 *
 * @param handle The game handle created using @ref sb_create_game_state.
 * @return A pointer to the machine's UUID string.
 */
SCORBIT_SDK_EXPORT
const char *sb_get_machine_uuid(sb_game_handle_t handle);

/**
 * @brief Retrieve the machine serial number.
 *
 * The value matches @ref sb_device_info_t::serial_number (TPM / provisioning): a 64-bit unsigned
 * integer. It comes from the device configuration (@ref sb_config_set_serial_number) and may be
 * updated after key resolution / provisioning when applicable.
 *
 * @param handle The game handle created using @ref sb_create_game_state.
 * @return The serial number, or ``0`` if unset.
 */
SCORBIT_SDK_EXPORT
uint64_t sb_get_machine_serial(sb_game_handle_t handle);

/**
 * @brief Retrieve the pairing deeplink.
 *
 * @note The pointer to the string remains valid until this function is called again or the handle
 * is destroyed.
 *
 * @param handle The game handle created using @ref sb_create_game_state.
 * @return A pointer to the pairing deeplink string. If the machine is not paired or the SDK is not
 * yet authenticated, an empty string is returned.
 */
SCORBIT_SDK_EXPORT
const char *sb_get_pair_deeplink(sb_game_handle_t handle);

/**
 * @brief Retrieves the top scores from the leaderboard.
 *
 * @note The callback function is invoked asynchronously when the operation completes, running in
 * a separate thread from the main calling thread. It is recommended to use appropriate locks (e.g.,
 * a mutex) when accessing shared data.
 *
 * @param handle The game handle created using @ref sb_create_game_state.
 * @param scope Selects whether the request targets the paired venue machine leaderboard, the
 * variant-wide leaderboard for the paired title, or the shared game leaderboard.
 * @param period Selects the backend time bucket. Use @ref SB_LEADERBOARD_PERIOD_ALL_TIME for the
 * unfiltered all-time leaderboard.
 * @param since Optional UTC ISO-8601 lower-bound time filter. When set, only scores created at or
 * after this timestamp are returned and the @p period parameter is ignored by the backend.
 * Pass NULL to omit this filter.
 * @param vpin_filter Controls whether virtual pinball scores are included. Use
 * @ref SB_LEADERBOARD_VPIN_ANY to include both virtual and physical scores.
 * @param callback A callback function of @ref sb_leaderboard_callback_t. On success,
 * @p leaderboard is non-NULL and valid only during the callback; do not store it or free it.
 * Otherwise, @p leaderboard is NULL. Error codes include @ref SB_EC_NOT_PAIRED,
 * @ref SB_EC_AUTH_FAILED, and @ref SB_EC_API_ERROR.
 *
 * If pairing or machine context required for @p scope is not available yet, the SDK defers the
 * HTTP request and retries automatically until the context is ready or a terminal error occurs.
 * The callback is invoked only when the request completes or fails terminally.
 * @param user_data Optional user data to pass to the callback. Pass NULL if not used.
 */
SCORBIT_SDK_EXPORT
void sb_request_top_scores(sb_game_handle_t handle, sb_leaderboard_scope_t scope,
                           sb_leaderboard_period_t period, const char *since,
                           sb_leaderboard_vpin_filter_t vpin_filter,
                           sb_leaderboard_callback_t callback, void *user_data);

/**
 * @brief A copy of the VPIN table mappings the SDK holds.
 *
 * The SDK reads the mappings only when @ref sb_config_set_vpin_table_mappings enabled it. It
 * refreshes them once authenticated, when the server signals a change, after a failed
 * @ref sb_switch_machine and every 15 minutes, each time asking only for a changed list. Until the
 * first read the result is @ref SB_TABLE_MAPPINGS_NONE and the list is empty; the SDK never
 * invents one. On @ref SB_TABLE_MAPPINGS_UNAVAILABLE the last good list is kept.
 *
 * @ref SB_EVT_TABLE_MAPPINGS_UPDATED is raised whenever the list or the result changes.
 *
 * @param handle The game handle created using @ref sb_create_game_state.
 * @return A copy, never NULL; release it with @ref sb_table_mappings_free.
 */
SCORBIT_SDK_EXPORT
sb_table_mappings_t sb_get_table_mappings(sb_game_handle_t handle);

/**
 * @brief Re-read the VPIN table mappings now, without blocking.
 *
 * Also resumes reading after the server answered that the device is not a VPIN device or has no
 * owner. @ref SB_EVT_TABLE_MAPPINGS_UPDATED follows only if something changed. Does nothing
 * unless @ref sb_config_set_vpin_table_mappings enabled reading.
 *
 * @param handle The game handle created using @ref sb_create_game_state.
 */
SCORBIT_SDK_EXPORT
void sb_refresh_table_mappings(sb_game_handle_t handle);

/**
 * @brief Copy the VenueMachine uuid the device is on, "" when unpaired.
 *
 * This is the scorbitron object's machine id, the value @ref sb_switch_machine takes; it differs
 * from @ref sb_get_machine_uuid, the device's own uuid. A host may skip a switch when it equals
 * the target; the server treats that as a no-op too.
 *
 * @param handle The game handle created using @ref sb_create_game_state.
 * @param buffer Receives the uuid, NUL-terminated and truncated to fit. May be NULL.
 * @param buffer_size The size of @p buffer in bytes.
 * @return The uuid's full length, excluding the NUL; a larger buffer is needed if it is not less
 * than @p buffer_size.
 */
SCORBIT_SDK_EXPORT
size_t sb_get_venue_machine(sb_game_handle_t handle, char *buffer, size_t buffer_size);

/**
 * @brief Move this VPIN device to another of its owner's VPIN machines.
 *
 * Refused at once, with @ref SB_SWITCH_MACHINE_GAME_ACTIVE between @ref sb_set_game_started and
 * @ref sb_set_game_finished, @ref SB_SWITCH_MACHINE_BUSY while another switch is in flight, and
 * @ref SB_SWITCH_MACHINE_NOT_AUTHENTICATED before the device has a session with the server.
 *
 * Otherwise the SDK waits up to 10 seconds for the finished game's posts to go out, holds new
 * session posts, asks the server to switch, adopts the new connection and machine context and
 * clears the players. It then raises @ref SB_EVT_MACHINE_CHANGED (and
 * @ref SB_EVT_PAIRING_STATUS_CHANGED if the device was unpaired), releases the held posts and only
 * then calls @p callback with @ref SB_SWITCH_MACHINE_OK. A game started after the callback lands
 * on the new machine. On an error nothing changes, the SDK re-reads the table mappings, and the
 * callback receives the error.
 *
 * Works whether or not table-mapping reads are enabled.
 *
 * @param handle The game handle created using @ref sb_create_game_state.
 * @param venuemachine_uuid The target VenueMachine uuid.
 * @param callback Receives the result; see @ref sb_switch_machine_callback_t. May be NULL.
 * @param user_data Optional user data passed to @p callback.
 */
SCORBIT_SDK_EXPORT
void sb_switch_machine(sb_game_handle_t handle, const char *venuemachine_uuid,
                       sb_switch_machine_callback_t callback, void *user_data);

/**
 * @brief Ask the server which VPIN machine a table maps to, without blocking.
 *
 * A lookup only: the SDK sends one request per call and never retries, caches, switches, raises
 * an event or touches the table mappings. Calls run concurrently and each gets its own callback.
 * To move to the answer's machine, pass @ref sb_table_match_venuemachine to
 * @ref sb_switch_machine.
 *
 * Refused at once with @ref SB_TABLE_MATCH_INVALID, without sending anything, when @p request
 * carries both signatures and a reason they are unavailable, when its signatures are not a
 * non-empty JSON array, or when it is NULL. A call made before the device has a session with the
 * server waits for one, and is answered @ref SB_TABLE_MATCH_NOT_AUTHENTICATED only if
 * authentication fails for good or the wait times out.
 *
 * Works whether or not table-mapping reads are enabled. Neither the request nor the reply body
 * is logged above debug level.
 *
 * @param handle The game handle created using @ref sb_create_game_state.
 * @param request The request; copied, so it may be freed as soon as this returns.
 * @param callback Receives the result; see @ref sb_table_match_callback_t. May be NULL.
 * @param user_data Optional user data passed to @p callback.
 */
SCORBIT_SDK_EXPORT
void sb_match_table_mapping(sb_game_handle_t handle, sb_table_match_request_t request,
                            sb_table_match_callback_t callback, void *user_data);

/**
 * @brief Request a pairing short code (6 alphanumeric characters).
 *
 * Requests a pairing short code from the server. The short code is used to pair the device with
 * the Scorbit service where on machines which can display only aplhanumric characters. This is
 * alternative to @ref sb_get_pair_deeplink.
 *
 * @note The callback function is invoked asynchronously when the operation completes, running in
 * a separate thread from the main calling thread. It is recommended to use appropriate locks (e.g.,
 * a mutex) when accessing shared data.
 *
 * @param handle The game handle created using @ref sb_create_game_state.
 * @param callback A callback function of @ref sb_string_callback_t that receives the short code.
 * Returns @ref SB_EC_SUCCESS if the request was successful. Otherwise, it returns an error code:
 * @ref SB_EC_API_ERROR if the API call failed.
 * @param user_data Optional user data to pass to the callback. Pass NULL if not used.
 */
SCORBIT_SDK_EXPORT
void sb_request_pair_code(sb_game_handle_t handle, sb_string_callback_t callback, void *user_data);

/**
 * @brief Request to unpair a device.
 *
 * Sends a request to unpair the device from the Scorbit service. This function should be called
 * when the device is being reset by a (new) owner.
 *
 * The returned data string is the raw reply from the API and can be safely ignored. On a successful
 * unpairing, it will return @ref SB_EC_SUCCESS.
 *
 * @note The callback function is invoked asynchronously when the operation completes, running in
 * a separate thread from the main calling thread. It is recommended to use appropriate locks (e.g.,
 * a mutex) when accessing shared data.
 *
 * @param handle The game handle created using @ref sb_create_game_state.
 * @param callback A callback function of type @ref sb_string_callback_t to receive the error code.
 * Returns @ref SB_EC_SUCCESS if the request is successful, or an error code otherwise:
 * @ref SB_EC_API_ERROR if the API call fails.
 * @param user_data Optional user data to pass to the callback. Pass NULL if not needed.
 */
SCORBIT_SDK_EXPORT
void sb_request_unpair(sb_game_handle_t handle, sb_string_callback_t callback, void *user_data);

// -------------------------- SETTINGS ----------------------------------

/**
 * @brief Sets the device capabilities.
 *
 * Configures the device with the features it supports. The @p capabilities
 * argument should contain a bitwise OR of one or more values of @ref sb_capability_t.
 *
 * @note If this function is not called, all capabilities are assumed to be disabled by default.
 *
 * @param capabilities Bitwise OR of capability flags supported by the device.
 */
SCORBIT_SDK_EXPORT
void sb_set_capabilities(sb_game_handle_t handle, sb_capabilities_t capabilities);

// -------------------------- CREDITS / STATUS ----------------------------------

/**
 * @brief Sets the number of credits dropped into the machine.
 *
 * This function should be called when @ref SB_EVT_CREDITS_ADD_REQUESTED event received and credits
 * added to machine. It notifies the Scorbit cloud service and mobile app dropped credits count and
 * if it was successful.
 *
 * @note it should not be called if physical coins dropped in to machine.
 *
 * @param handle The game handle created by @ref sb_create_game_state.
 * @param credits The number of credits dropped into the machine.
 * @param transaction The transaction ID associated with the credit drop (passed in the event).
 * @param success true if the credit drop was successful; false otherwise.
 */
SCORBIT_SDK_EXPORT
void sb_set_credits_dropped(sb_game_handle_t handle, int credits, const char *transaction,
                            bool success);

/**
 * @brief Sets the current credits status.
 *
 * This function should be called:
 * 1. when @ref SB_EVT_CREDITS_STATUS_REQUESTED event received
 * 2. when credits number changed in machine (added or subtracted)
 *
 * @param handle The game handle created by @ref sb_create_game_state.
 * @param free_play true if the machine is in free play mode; false otherwise.
 * @param credits The current number of credits available in the machine.
 * @param max_credits The maximum number of credits allowed in the machine.
 * @param pricing For future use. Currently should be set to NULL or an empty string.
 */
SCORBIT_SDK_EXPORT
void sb_set_credits_status(sb_game_handle_t handle, bool free_play, int credits, int max_credits,
                           const char *pricing);

/**
 * @brief Upload diagnostics (logs, recordings, and arbitrary text) to the Scorbit API.
 *
 * Gathers the provided files and text, creates a tar.gz archive, and uploads it.
 * The SDK enforces size limits: max 5 log files (each <= 10 MB), max 2 recording files
 * (each <= 20 MB), and log string truncated to 10 MB. Files exceeding limits are skipped.
 *
 * When the upload completes, a @ref SB_EVT_DIAGNOSTICS_UPLOADED event is fired.
 *
 * @param handle The game handle created by @ref sb_create_game_state.
 * @param log_paths Array of file paths to log files. Pass NULL if no log files.
 * @param log_count Number of entries in log_paths.
 * @param recording_paths Array of file paths to recording files. Pass NULL if no recordings.
 * @param recording_count Number of entries in recording_paths.
 * @param log_string Arbitrary log text to include. Pass NULL or empty if not needed.
 */
SCORBIT_SDK_EXPORT
void sb_upload_diagnostics(sb_game_handle_t handle, const char **log_paths, size_t log_count,
                           const char **recording_paths, size_t recording_count,
                           const char *log_string);

/**
 * @brief Upload diagnostics, echoing back the request generation that asked for them.
 *
 * Identical to @ref sb_upload_diagnostics, but also sends @p request_generation so the API can
 * tell which request this upload answers.
 *
 * @param handle The game handle created by @ref sb_create_game_state.
 * @param log_paths Array of file paths to log files. Pass NULL if no log files.
 * @param log_count Number of entries in log_paths.
 * @param recording_paths Array of file paths to recording files. Pass NULL if no recordings.
 * @param recording_count Number of entries in recording_paths.
 * @param log_string Arbitrary log text to include. Pass NULL or empty if not needed.
 * @param request_generation Pointer to the generation this upload answers, or NULL when the
 * caller has none. When NULL the field is omitted from the upload entirely — the SDK never
 * invents a value.
 */
SCORBIT_SDK_EXPORT
void sb_upload_diagnostics_ex(sb_game_handle_t handle, const char **log_paths, size_t log_count,
                              const char **recording_paths, size_t recording_count,
                              const char *log_string, const uint64_t *request_generation);

/**
 * @brief Internal use. Ask for a diagnostics upload from the device itself, as when the user asks
 * to send diagnostics to Scorbit support.
 *
 * Raises the same @ref SB_EVT_DIAGNOSTICS_UPLOAD_REQUESTED that a request from Scorbit raises,
 * with recordings not included, so the host builds and uploads the same bundle, to the same
 * place, with @ref sb_upload_diagnostics. Answer it with no request generation.
 *
 * At most one request is accepted every 5 minutes per game state; a refused one raises
 * nothing. Scorbit may also refuse an upload that no request of its own asked for when they come
 * too often; @ref SB_EVT_DIAGNOSTICS_UPLOADED then reports a failure.
 *
 * @param handle The game handle created by @ref sb_create_game_state.
 * @return true if the request was accepted and the event raised, false if it was refused.
 */
SCORBIT_SDK_EXPORT
bool sb_request_diagnostics_upload(sb_game_handle_t handle);

/**
 * @brief Report a typed piece of this device's own state to the Scorbit API.
 *
 * @note Unrelated to @ref sb_config_t and the sb_config_* functions, which configure the SDK
 * locally before startup. This reports a runtime fact about the device to the service. The
 * endpoint it happens to use is named config on the wire, which is why the JSON keys below
 * look the way they do.
 *
 * Sends `{"type": ..., "version": ..., "installed": ..., "log": ...}` to the device's config
 * endpoint. The SDK does not interpret @p type or @p version: any type the API understands can be
 * reported through this call, and @p version is sent verbatim as a JSON string.
 *
 * @note A blank @p version is sent as `"version": ""` rather than omitted. That is meaningful —
 * it is how a caller withdraws a report it made earlier.
 *
 * @note The SDK does not retry a 4xx or 5xx, with one exception: a 401 is answered by
 * re-authenticating and trying again, because the SDK owns authentication. If that still fails
 * the result is @ref SB_EC_AUTH_FAILED rather than a status. Callers must not add a retry of
 * their own; a re-send should be a fresh report of current state, not a retry of a failed
 * message.
 *
 * @param handle The game handle created by @ref sb_create_game_state.
 * @param type The update type, e.g. "sdk". Passed through unchanged.
 * @param version The version being reported. Pass an empty string to withdraw a prior report.
 * @param installed Whether the reported item is installed. Ignored by types that do not read it.
 * @param log Optional log text to attach, or NULL to omit the field.
 * @param callback Optional callback receiving the error, the HTTP status of the final attempt
 * (0 when no HTTP response was received) and the raw reply. Pass NULL if not needed.
 * @param user_data User data passed back to @p callback.
 */
SCORBIT_SDK_EXPORT
void sb_report_device_state(sb_game_handle_t handle, const char *type, const char *version,
                            bool installed, const char *log, sb_http_status_callback_t callback,
                            void *user_data);

// -------------------------- INTERNAL FOR SCORBIT  --------------------------------------

SCORBIT_SDK_EXPORT
void sb_game_request_pair_machine(sb_game_handle_t handle, const char *machine_uuid,
                                  const char *owner_uuid, sb_string_callback_t callback,
                                  void *user_data);

/**
 * @brief Report a probe's installed firmware after startup, e.g. after flashing it.
 *
 * Updates the Scorbitron object and, once authenticated, sends the change at once. The startup
 * value comes from @ref sb_config_set_probe_firmware.
 *
 * Call it again when the probe resets, too: its boot reason and watchdog count are part of the
 * report. Unchanged values send nothing.
 *
 * @param probe "cpu", "dmd" or "link"; anything else is ignored (the SDK reports the NFC pad
 * itself).
 * @param present false when the probe is not attached; the other values are then ignored.
 * @param timestamp_utc The firmware's build number; 0 when the firmware does not report one.
 * @param uid The probe's UID.
 * @param boot_reason The firmware's BootReason byte; 0 (unknown) when it reports no boot info.
 * @param watchdog_count The probe's watchdog reset count; 0 when it reports no boot info.
 */
SCORBIT_SDK_EXPORT
void sb_set_probe_firmware(sb_game_handle_t handle, const char *probe, bool present,
                           uint64_t timestamp_utc, uint32_t uid, uint8_t boot_reason,
                           uint32_t watchdog_count);

/**
 * @brief Report the game firmware ID the installed Spike communication firmware targets, after
 * startup, e.g. after replacing that firmware.
 *
 * Updates the Scorbitron object and, once authenticated, sends the change at once. NULL or ""
 * changes nothing. The startup value comes from @ref sb_config_set_pbspkcomm_firmware_id.
 */
SCORBIT_SDK_EXPORT
void sb_set_pbspkcomm_firmware_id(sb_game_handle_t handle, const char *firmware_id);

/**
 * @brief Report the CPU map and DMD pattern now active, whenever either changes.
 *
 * Sent with the Scorbitron object as cpu_map_sha256 and dmd_pattern_sha256. Until the first
 * call both are left out, which the API reads as unknown. A change, or a report after a failed
 * send, sends the whole build identity with this boot's id once authenticated, and again until
 * it is sent.
 *
 * @param cpu_map_sha256 The active CPU map's SHA-256, 64 hex digits; NULL or "" reports that
 * none is active. A malformed value is left out, which the API reads as unknown.
 * @param dmd_pattern_sha256 As @p cpu_map_sha256, for the DMD pattern.
 */
SCORBIT_SDK_EXPORT
void sb_set_mapping_identity(sb_game_handle_t handle, const char *cpu_map_sha256,
                             const char *dmd_pattern_sha256);

/**
 * @brief Submit the result of a hardware probe requested by @ref SB_EVT_HARDWARE_PROBE_REQUESTED.
 *
 * POSTs @p result_json verbatim, with device authentication, to the result endpoint derived from
 * @p run_id. Nothing is sent when @p run_id is empty or invalid or @p result_json is not a JSON
 * object; @p callback then gets @ref SB_EC_UNKNOWN with HTTP status 0.
 *
 * @note The SDK retries only transport failures and a 401 (by re-authenticating). The caller owns
 * any further retry or queueing policy; the API accepts an identical resubmission (same
 * end_reason) idempotently. Typical statuses: 202 accepted, 409 conflicting end_reason, 404
 * unknown or foreign run, 400 invalid, 413 too large, 0 no response.
 *
 * @param handle The game handle created by @ref sb_create_game_state.
 * @param run_id The run id from @ref sb_event_hardware_probe_requested.
 * @param result_json The serialized result object.
 * @param callback Optional callback receiving the error, the HTTP status of the final attempt and
 * the raw reply. Pass NULL if not needed.
 * @param user_data User data passed back to @p callback.
 */
SCORBIT_SDK_EXPORT
void sb_submit_hardware_probe_result(sb_game_handle_t handle, const char *run_id,
                                     const char *result_json, sb_http_status_callback_t callback,
                                     void *user_data);

/**
 * @brief Internal use. Report a stage of a probe flash requested by
 * @ref SB_EVT_PROBE_FLASH_REQUESTED.
 *
 * POSTs @p stage_json, a JSON object with "stage", to the stage endpoint derived from @p run_id,
 * adding "at" (the current UTC time) when it is missing. Best effort: one attempt, and the run's
 * result is what counts. Nothing is sent when @p run_id is not a UUID or @p stage_json is not a
 * JSON object; @p callback then gets @ref SB_EC_UNKNOWN with HTTP status 0.
 *
 * @param handle The game handle created by @ref sb_create_game_state.
 * @param run_id The run id from @ref sb_event_probe_flash_requested.
 * @param stage_json The serialized stage object.
 * @param callback Optional callback receiving the error, the HTTP status and the raw reply.
 * @param user_data User data passed back to @p callback.
 */
SCORBIT_SDK_EXPORT
void sb_submit_probe_flash_stage(sb_game_handle_t handle, const char *run_id,
                                 const char *stage_json, sb_http_status_callback_t callback,
                                 void *user_data);

/**
 * @brief Internal use. Submit the result of a probe flash requested by
 * @ref SB_EVT_PROBE_FLASH_REQUESTED.
 *
 * POSTs @p result_json verbatim to the result endpoint derived from @p run_id, and ends the unit's
 * running flash so the next request is accepted. Any UUID run id is accepted, including one from
 * before a restart. Nothing is sent when @p run_id is not a UUID or @p result_json is not a JSON
 * object; @p callback then gets @ref SB_EC_UNKNOWN with HTTP status 0.
 *
 * @note The SDK resends after no response, 429, 5xx, or an attempt authentication held back,
 * backing off, for up to 30 attempts, until the API answers otherwise (within an attempt a request
 * that gets no response is tried up to 3 times, and a 401 re-authenticates once); @p callback
 * gets that final answer. 2xx means accepted, and 409 a different result already
 * recorded for the run: both are final, as is any other status. The API accepts an identical
 * resubmission.
 *
 * @param handle The game handle created by @ref sb_create_game_state.
 * @param run_id The run id from @ref sb_event_probe_flash_requested.
 * @param result_json The serialized result object.
 * @param callback Optional callback receiving the error, the HTTP status of the final attempt and
 * the raw reply. Pass NULL if not needed.
 * @param user_data User data passed back to @p callback.
 */
SCORBIT_SDK_EXPORT
void sb_submit_probe_flash_result(sb_game_handle_t handle, const char *run_id,
                                  const char *result_json, sb_http_status_callback_t callback,
                                  void *user_data);

/**
 * @brief Internal use. Submit the result of one step of a Prepare run announced by
 * @ref SB_EVT_PREPARE_RUN_REQUESTED.
 *
 * POSTs @p step_json verbatim (name, status, detail, changed, at, and facts where the step has
 * them) to the step endpoint derived from @p run_id. Nothing is sent when @p run_id is not a UUID
 * or @p step_json is not a JSON object; @p callback then gets @ref SB_EC_UNKNOWN with HTTP status
 * 0.
 *
 * @note The SDK resends after no response, 429, 5xx, or an attempt authentication held back,
 * backing off, until the run's deadline (or about 2 h for a run this process was not handed);
 * @p callback gets the final answer. 2xx means accepted, and 409 a different result already
 * recorded for the step: both are final, as is any other status. @p callback runs once, or not at
 * all if the game state is destroyed first.
 *
 * @param handle The game handle created by @ref sb_create_game_state.
 * @param run_id The run id from @ref sb_event_prepare_run_requested.
 * @param step_json The serialized step result object.
 * @param callback Optional callback receiving the error, the HTTP status of the final attempt and
 * the raw reply. Pass NULL if not needed.
 * @param user_data User data passed back to @p callback.
 */
SCORBIT_SDK_EXPORT
void sb_submit_prepare_step(sb_game_handle_t handle, const char *run_id, const char *step_json,
                            sb_http_status_callback_t callback, void *user_data);

/**
 * @brief Internal use. Re-read the unit's release track now rather than at the next start.
 *
 * Re-sends the Scorbitron object, which returns the current release track, then checks that track
 * and updates as at start. @p callback reports the outcome for the running scorbitd, once:
 * @ref SB_RECHECK_UPDATING as soon as an update is decided on, before the binary is replaced and
 * before @ref SB_EVT_SCORBITD_UPDATED, or when this process already installed the offered version.
 * An update already in progress is reported as @ref SB_RECHECK_FAILED. The SDK does not wait for
 * the game to end: check that no game is active before calling, as restarting after an update is
 * the host's to schedule.
 *
 * @note @ref SB_RECHECK_UPDATING means the update was started, not that it succeeded: only
 * @ref SB_EVT_SCORBITD_UPDATED confirms the new binary is in place, so restart only after it. An
 * update that fails afterwards is reported by no second callback; the version the unit reports
 * after its next start shows it.
 * @note @p callback runs on an SDK thread; do not block in it. It runs once, or not at all if the
 * game state is destroyed first.
 *
 * @param handle The game handle created by @ref sb_create_game_state.
 * @param callback Optional callback receiving the result and its detail. Pass NULL if not needed.
 * @param user_data User data passed back to @p callback.
 */
SCORBIT_SDK_EXPORT
void sb_recheck_release_track(sb_game_handle_t handle, sb_recheck_callback_t callback,
                              void *user_data);

/**
 * @brief Internal use. Publish @p json_data to @p channel on the device's realtime connection,
 * e.g. the live display for @ref SB_EVT_LIVE_DMD_REQUESTED.
 *
 * No subscription is needed: the server decides whether this device may publish there. Data over
 * @ref SB_PUBLISH_MAX_BYTES or not valid JSON, and an empty channel, are refused before anything
 * is sent.
 *
 * @note The SDK never retries. Every result but @ref SB_PUBLISH_OK is a plain failure, including a
 * refusal the server marks temporary; the caller drops that data. The callback runs at most once,
 * on an SDK thread, and not at all once the game state is being destroyed. Keep it short.
 *
 * @param handle The game handle created by @ref sb_create_game_state.
 * @param channel The channel, e.g. from @ref sb_event_live_dmd_requested.
 * @param json_data The publication, as JSON text.
 * @param callback Optional callback receiving the result. Pass NULL if not needed.
 * @param user_data User data passed back to @p callback.
 */
SCORBIT_SDK_EXPORT
void sb_publish(sb_game_handle_t handle, const char *channel, const char *json_data,
                sb_publish_callback_t callback, void *user_data);

/**
 * @brief Download a file from a URL and save it to local storage.
 *
 * @note The callback function is invoked asynchronously when the operation completes, running in
 * a separate thread from the main calling thread.
 *
 * @param handle The game handle created using @ref sb_create_game_state.
 * @param url The URL to download from.
 * @param filename The local filename to save the downloaded file to.
 * The file at @p filename is replaced only when the download succeeds; on failure it is left
 * unchanged.
 * @param headers Optional array of HTTP headers to include in the request. Pass NULL if not used.
 * @param headers_count Number of elements in the @p headers array. Pass 0 if not used.
 * @param callback A callback function of @ref sb_string_callback_t that receives the result.
 * Returns @ref SB_EC_SUCCESS if the download was successful. On success, the reply string contains
 * the path to the downloaded file. Otherwise, it returns an error code.
 * @param user_data Optional user data to pass to the callback. Pass NULL if not used.
 */
SCORBIT_SDK_EXPORT
void sb_download(sb_game_handle_t handle, const char *url, const char *filename,
                 const sb_http_header_t *headers, size_t headers_count,
                 sb_string_callback_t callback, void *user_data);

/**
 * @brief Internal use. @ref sb_download under limits.
 *
 * @p options_json is a JSON object; NULL or "" means none, and the download is exactly
 * @ref sb_download. Keys:
 * - "max_bytes" (unsigned integer): the most bytes the body may have. A larger body is aborted
 *   during the transfer, as soon as its announced size or the bytes received pass the limit;
 *   no file is left and @p callback gets @ref SB_EC_LIMIT_EXCEEDED. It is not retried.
 * - "redirect": "follow" (the default: any redirect, as @ref sb_download), "none" (none), or
 *   "hosts" (only to a host in "redirect_hosts", an array of host names, and never from https to
 *   http; up to 5). A refused redirect is not followed and nothing from its target is written;
 *   @p callback gets @ref SB_EC_LIMIT_EXCEEDED and the reply names the refused host.
 * - "sha256" (string, 64 hex digits, any case): the body's expected sha256. It is checked on the
 *   complete body before @p filename is replaced; a body that differs leaves no file, and
 *   @p callback gets @ref SB_EC_LIMIT_EXCEEDED with "sha256 mismatch" in the reply. It is not
 *   retried. If the downloaded body cannot be read back to check, the download fails with
 *   @ref SB_EC_FILE_ERROR instead. A value that is not exactly 64 hex digits refuses the download
 *   as an unknown key does.
 *
 * With options the reply also gives the final URL, after any redirects followed.
 *
 * An unknown key, or a known one of the wrong type, refuses the whole download with
 * @ref SB_EC_UNKNOWN before anything is sent, so a limit an older SDK can't apply is never
 * silently dropped.
 */
SCORBIT_SDK_EXPORT
void sb_download_with_options(sb_game_handle_t handle, const char *url, const char *filename,
                              const sb_http_header_t *headers, size_t headers_count,
                              const char *options_json, sb_string_callback_t callback,
                              void *user_data);

/**
 * @brief Download data from a URL into a memory buffer.
 *
 * @note The callback function is invoked asynchronously when the operation completes, running in
 * a separate thread from the main calling thread.
 *
 * @param handle The game handle created using @ref sb_create_game_state.
 * @param url The URL to download from.
 * @param reserve_buffer_size The initial buffer size to reserve for the download.
 * @param headers Optional array of HTTP headers to include in the request. Pass NULL if not used.
 * @param headers_count Number of elements in the @p headers array. Pass 0 if not used.
 * @param callback A callback function of @ref sb_buffer_callback_t that receives the downloaded
 * data. Returns @ref SB_EC_SUCCESS if the download was successful. The data pointer is valid only
 * during the callback execution.
 * @param user_data Optional user data to pass to the callback. Pass NULL if not used.
 */
SCORBIT_SDK_EXPORT
void sb_download_buffer(sb_game_handle_t handle, const char *url, size_t reserve_buffer_size,
                        const sb_http_header_t *headers, size_t headers_count,
                        sb_buffer_callback_t callback, void *user_data);

#ifdef __cplusplus
}
#endif

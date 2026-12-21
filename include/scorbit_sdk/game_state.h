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

#include "achievements.h"
#include "leaderboard.h"
#include "table_mappings.h"
#include "net_types.h"
#include "game_state_c.h"
#include "event.h"
#include "config.h"

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <list>
#include <mutex>
#include <functional>
#include <string>
#include <memory>
#include <vector>

namespace scorbit {

/**
 * @brief Game state class.
 *
 * This class provides an interface to modify the game state. The game state is a collection of
 * information about the current state of the game, such as the active player, score, and active
 * modes. The game state can be modified by setting the active player, updating the player's score,
 * and adding or removing modes.
 *
 * The game must be marked as started by calling @ref setGameStarted before any modifications to the
 * state can be made.
 *
 * @note To apply changes to the game state, the @ref commit function must be called. This function
 * finalizes all modifications made to the game state. Until @ref commit is invoked, the game state
 * remains unchanged. Ideally, @ref commit should be called at the end of each frame cycle.
 *
 * @warning If the game is not active, all calls to modify the game state, as well as @ref commit,
 * will be ignored.
 */
class GameState
{
public:
    GameState(sb_game_handle_t handle, Config &config)
        : m_handle(handle, sb_destroy_game_state)
    {
        // Move callback ownership from Config to GameState.
        // unique_ptr move preserves the underlying pointer address, so the raw pointers
        // captured in the C bridge lambdas remain valid for the lifetime of the game state.
        m_eventCallbackStorage = std::move(config.m_eventCallbackStorage);
        m_saveKeyCallbackStorage = std::move(config.m_saveKeyCallbackStorage);
        m_loadKeyCallbackStorage = std::move(config.m_loadKeyCallbackStorage);
    }

    GameState(const GameState &) = delete;
    GameState &operator=(const GameState &) = delete;
    GameState(GameState &&) = default;

    /// Destroys this object's SDK instance, joining its threads, before taking over @p other's
    /// callback storage: the old instance's callbacks may run until then.
    GameState &operator=(GameState &&other) noexcept
    {
        if (this != &other) {
            m_handle.reset();
            m_eventCallbackStorage = std::move(other.m_eventCallbackStorage);
            m_saveKeyCallbackStorage = std::move(other.m_saveKeyCallbackStorage);
            m_loadKeyCallbackStorage = std::move(other.m_loadKeyCallbackStorage);
            m_pendingSwitches = std::move(other.m_pendingSwitches);
            m_pendingMatches = std::move(other.m_pendingMatches);
            m_pendingPublishes = std::move(other.m_pendingPublishes);
            m_pendingRechecks = std::move(other.m_pendingRechecks);
            m_pendingPrepareSteps = std::move(other.m_pendingPrepareSteps);
            m_handle = std::move(other.m_handle);
        }
        return *this;
    }

    /**
     * @brief Mark the game as started.
     *
     * This function sets the game session active, resetting the game state. It initializes the
     * active player to Player 1 with a score of 0, and sets the current ball to 1.
     *
     * If the game is already in progress, this function has no effect.
     *
     * @note After starting the game, @ref commit must be called to notify the cloud. Optionally,
     * before calling @ref commit, the active player, scores, modes, or current ball can be
     * modified.
     *
     * @param origin The origin of the game start. This indicates how the game was started, such as
     * by pressing the start button or via a request from the lobby (mobile app). See
     * @ref scorbit::GameStartOrigin for details and @ref scobit::EventType::GameStartRequested
     * event.
     */
    void setGameStarted(GameStartOrigin origin)
    {
        sb_set_game_started(m_handle.get(), static_cast<sb_game_start_origin_t>(origin));
    }

    /**
     * @brief Mark the game as finished.
     *
     * Marks the game as completed. Call this function when the game ends.
     *
     * @note This function automatically commits changes using @ref commit.
     *
     * @warning After the game is finished, you can't add any modes or change players' scores.
     */
    void setGameFinished() { sb_set_game_finished(m_handle.get()); }

    /// @copydoc sb_report_competition_input_gap
    void reportCompetitionInputGap() { sb_report_competition_input_gap(m_handle.get()); }

    /**
     * @brief Set the current ball number.
     *
     * Updates the current ball number in the game. When game starts, the ball number is
     * automatically set to 1.
     *
     * @param ball The ball number [1-9]. If the ball number is out of range, the function does
     * nothing.
     */
    void setCurrentBall(sb_ball_t ball) { sb_set_current_ball(m_handle.get(), ball); }

    /**
     * @brief Set the active player.
     *
     * Updates the current active player in the game. By default, player 1 is the active player.
     *
     * @note If active player was set while player is not yet exists, new player will be added with
     * score 0 and set active.
     *
     * @param player The player's number [1-9]. Typically, up to 6 players are supported in
     * pinball. If the player number is out of range, the function does nothing.
     */
    void setActivePlayer(sb_player_t player) { sb_set_active_player(m_handle.get(), player); }

    /**
     * @brief Set the player's score.
     *
     * Updates the specified player's score. If the new score is the same as the current score,
     * no update is made.
     * If the player does not exist, a new player is added with the specified score.
     *
     * @param player The player's number [1-9]. If the player number is out of range, the function
     * does nothing.
     * @param score The player's new score.
     * @param feature The score feature (i.e., what game feature caused the score bump, like
     * spinner, etc.). If the feature is not set, it is 0.
     */
    void setScore(sb_player_t player, sb_score_t score, sb_score_feature_t feature = 0)
    {
        sb_set_score(m_handle.get(), player, score, feature);
    }

    /**
     * @brief Add a mode to the game.
     *
     * Adds a mode to the game's active mode list. If the mode already exists, it is skipped.
     * To remove a mode, use @ref removeMode. All modes can be cleared at once using
     * @ref clearModes.
     *
     * @param mode The mode to add (e.g., "MB:Multiball").
     */
    void addMode(const std::string &mode) { sb_add_mode(m_handle.get(), mode.c_str()); }

    /**
     * @brief Add a mode that expires automatically after a duration (seconds).
     *
     * Duration rules: **0** becomes **3** seconds (recommended default); values **> 10** clamp to
     * **10**; **1-10** unchanged. **3** seconds is recommended. No need to call @ref removeMode
     * when the timer elapses; calling again with the same mode before expiry promotes it to the
     * front and resets the timer.
     *
     * @code
     * game.addModeExpiring("MB:Multiball", 3); // recommended duration
     * @endcode
     */
    void addModeExpiring(const std::string &mode, uint32_t durationSeconds)
    {
        sb_add_mode_expiring(m_handle.get(), mode.c_str(), durationSeconds);
    }

    /**
     * @brief Mark a mode as completed.
     *
     * Reports that the player has *completed* (achieved, finished, beaten) a mode, as opposed to
     * merely being in it. Regular modes added with @ref addMode or @ref addModeExpiring describe
     * what is happening right now; a completed mode is a one-shot event telling what the player
     * accomplished, e.g. the multiball was won rather than just started.
     *
     * Completed modes are meant to be used by achievements: the game marks the moments it
     * considers noteworthy, and those marks are matched against achievement conditions.
     *
     * A completed mode is not a regular mode: it is not added to the active mode list, it is not
     * affected by @ref removeMode or @ref clearModes, and it is not published as a current game
     * mode.
     *
     * @note Being events and not a state, completed modes are reported only in the update which
     * follows the call, i.e. in a single history row, and are not repeated in the subsequent
     * ones. If several modes are marked as completed before the next update, they are all
     * reported together in that one row. Marking a mode as completed makes the game state
     * changed, so the next @ref commit sends an update even if nothing else has changed.
     *
     * @param mode The completed mode (e.g., "NA:The Tale of the Forty Thieves").
     *
     * @code
     * game.addMode("NA:The Tale of the Forty Thieves");     // the mode started
     * game.commit();
     * // ... player beats the mode ...
     * game.setModeCompleted("NA:The Tale of the Forty Thieves");
     * game.removeMode("NA:The Tale of the Forty Thieves");  // the mode is over
     * game.commit();
     * @endcode
     */
    void setModeCompleted(const std::string &mode)
    {
        sb_set_mode_completed(m_handle.get(), mode.c_str());
    }

    /**
     * @brief Add a value to a named game event register.
     *
     * A game event is a named 64-bit counter that the game accumulates: spinner spins, ramps,
     * targets hit. Game events are matched against achievement conditions (e.g. "10,000 spins, for
     * life").
     *
     * @note Game event operations are one-shot, like completed modes: each call is recorded only
     * in the history row produced by the next @ref commit. Adding a game event makes the game state
     * changed.
     *
     * @param name The event name (e.g., "spins"). It must not be empty and must not contain `;`,
     * `=`, `,`, `"` or a newline; such a call is ignored. Names are case-sensitive.
     * @param value The amount to add; it may be negative to reduce the register.
     */
    void addGameEvent(const std::string &name, int64_t value)
    {
        sb_add_game_event(m_handle.get(), name.c_str(), value);
    }

    /**
     * @brief Remove a mode from the game.
     *
     * Removes a mode from the game's active mode list. If the mode does not exist, it is skipped.
     * To remove all modes at once, use @ref clearModes.
     *
     * @param mode The mode to remove (e.g., "MB:Multiball"). If the mode doesn't exist, the
     * function does nothing.
     */
    void removeMode(const std::string &mode) { sb_remove_mode(m_handle.get(), mode.c_str()); }

    /**
     * @brief Clear all modes.
     *
     * Removes all modes from the game's active mode list.
     */
    void clearModes() { sb_clear_modes(m_handle.get()); }

    /**
     * @brief Commit changes to the game state.
     *
     * Applies all changes made to the game state. This function should be called after
     * any modifications to the game state, such as @ref setActivePlayer, @ref setScore, @ref
     * addMode, @ref addModeExpiring, @ref removeMode, or @ref clearModes.
     *
     * If nothing was changed, this function does nothing.
     */
    void commit() { sb_commit(m_handle.get()); }

    // ----------------------------------------------------------------

    /**
     * @brief Retrieves the current authentication status.
     *
     * Key statuses to consider:
     * - @ref AuthStatus::AuthenticatedUnpaired: Authentication succeeded, but pairing is not
     * established.
     * - @ref AuthStatus::AuthenticatedPaired: Authentication succeeded, and pairing is established.
     * - @ref AuthStatus::AuthenticationFailed: The authentication process failed, indicating a
     * signing error.
     *
     * @return The current authentication status as an @ref AuthStatus value.
     */
    AuthStatus getStatus() const { return static_cast<AuthStatus>(sb_get_status(m_handle.get())); }

    /// @copydoc sb_realtime_connected
    bool realtimeConnected() const { return sb_realtime_connected(m_handle.get()); }

    /// @copydoc sb_seconds_since_rest_success
    std::int64_t secondsSinceRestSuccess() const
    {
        return sb_seconds_since_rest_success(m_handle.get());
    }

    /// @copydoc sb_rest_transport_failures
    std::uint32_t restTransportFailures() const
    {
        return sb_rest_transport_failures(m_handle.get());
    }

    /// @copydoc sb_seconds_since_heartbeat_reply
    std::int64_t secondsSinceHeartbeatReply() const
    {
        return sb_seconds_since_heartbeat_reply(m_handle.get());
    }

    /**
     * @brief Retrieve the machine's UUID.
     *
     * If machine UUID was not provided and it was derived from MAC address
     *
     * @return The machine UUID.
     */
    std::string getMachineUuid() const { return std::string {sb_get_machine_uuid(m_handle.get())}; }

    /**
     * @brief Retrieve the machine serial number.
     *
     * @return The serial number (see @ref sb_get_machine_serial).
     */
    std::uint64_t getMachineSerial() const { return sb_get_machine_serial(m_handle.get()); }

    // -------------------------- VPIN table mappings and machine switch ---------------------

    /// Receives the outcome of @ref switchMachine and the target as passed.
    using SwitchMachineCallback =
            std::function<void(SwitchMachineResult result, const std::string &venueMachine)>;

    /// A copy of the VPIN table mappings; see @ref sb_get_table_mappings.
    TableMappings tableMappings() const
    {
        auto *m = sb_get_table_mappings(m_handle.get());
        auto out = TableMappings::fromC(m);
        sb_table_mappings_free(m);
        return out;
    }

    /// Re-read the VPIN table mappings now; see @ref sb_refresh_table_mappings.
    void refreshTableMappings() { sb_refresh_table_mappings(m_handle.get()); }

    /**
     * @brief The current VenueMachine uuid, "" when unpaired.
     *
     * A host may skip @ref switchMachine when this equals the target; the server treats that as
     * a no-op too.
     */
    std::string venueMachine() const
    {
        std::string uuid(sb_get_venue_machine(m_handle.get(), nullptr, 0), '\0');
        if (!uuid.empty()) {
            const auto n = sb_get_venue_machine(m_handle.get(), &uuid[0], uuid.size() + 1);
            uuid.resize(std::min(n, uuid.size()));
        }
        return uuid;
    }

    /**
     * @brief Move this VPIN device to another of its owner's VPIN machines; see
     * @ref sb_switch_machine for the sequence and the refusals.
     *
     * @note The callback runs at most once, on an SDK thread, after @ref EventType::MachineChanged;
     * not at all if the game state is destroyed first, which then releases it.
     */
    void switchMachine(const std::string &venueMachineUuid, SwitchMachineCallback callback)
    {
        // Owned here rather than by the callback, which shutdown may cut short.
        PendingSwitch *pending = nullptr;
        {
            std::lock_guard<std::mutex> lock(m_pendingSwitches->mutex);
            m_pendingSwitches->list.emplace_back();
            pending = &m_pendingSwitches->list.back();
            pending->owner = m_pendingSwitches.get();
            pending->self = std::prev(m_pendingSwitches->list.end());
            pending->callback = std::move(callback);
        }
        sb_switch_machine(m_handle.get(), venueMachineUuid.c_str(),
                          &GameState::switch_machine_callback_c, pending);
    }

    /// Receives the outcome of @ref matchTableMapping and a copy of the answer.
    using TableMatchCallback =
            std::function<void(TableMatchResult result, const TableMatch &match)>;

    /**
     * @brief Ask the server which VPIN machine a table maps to; see @ref sb_match_table_mapping
     * for the refusals and the wait for authentication.
     *
     * @note The callback runs at most once, on an SDK thread. Once the game state is being
     * destroyed it runs with TableMatchResult::Failed or not at all, and is then released.
     */
    void matchTableMapping(const TableMatchRequest &request, TableMatchCallback callback)
    {
        auto *r = sb_table_match_request_create();
        sb_table_match_request_set_key(r, request.keyType.c_str(), request.tableKey.c_str());
        sb_table_match_request_set_firmware_id(r, request.firmwareId.c_str());
        if (!request.signaturesJson.empty()) {
            sb_table_match_request_set_signatures_json(r, request.signaturesJson.c_str());
        }
        if (!request.signatureUnavailable.empty()) {
            sb_table_match_request_set_signature_unavailable(r,
                                                             request.signatureUnavailable.c_str());
        }

        // Owned here rather than by the callback, which shutdown may cut short.
        PendingMatch *pending = nullptr;
        {
            std::lock_guard<std::mutex> lock(m_pendingMatches->mutex);
            m_pendingMatches->list.emplace_back();
            pending = &m_pendingMatches->list.back();
            pending->owner = m_pendingMatches.get();
            pending->self = std::prev(m_pendingMatches->list.end());
            pending->callback = std::move(callback);
        }
        sb_match_table_mapping(m_handle.get(), r, &GameState::table_match_callback_c, pending);
        sb_table_match_request_free(r);
    }

    /**
     * @brief Retrieve the pairing deeplink.
     *
     * This link has to be encoded and displayed as QR code, so that the user can scan it with
     * mobile app to do pairing.
     *
     * @return The pairing deeplink. If the machine is not paired or the SDK is not yet
     * authenticated, an empty string is returned.
     */
    std::string getPairDeeplink() const
    {
        return std::string {sb_get_pair_deeplink(m_handle.get())};
    }

    /**
     * @brief Retrieves the top scores from the leaderboard.
     *
     * @note The callback function is invoked asynchronously when the operation completes, running
     * in a separate thread from the main calling thread. It is recommended to use appropriate locks
     * (e.g., a mutex) when accessing shared data.
     *
     * @param scope Selects whether the request targets the paired venue machine leaderboard, the
     * variant-wide leaderboard for the paired title, or the shared game leaderboard.
     * @param period Selects the backend time bucket. Use @ref LeaderboardPeriod::AllTime for the
     * unfiltered all-time leaderboard.
     * @param since Optional UTC ISO-8601 lower-bound time filter. When non-empty, the backend uses
     * this value instead of @p period.
     * @param vpinFilter Controls whether virtual pinball scores are included. Use
     * @ref LeaderboardVpinFilter::Any to include both virtual and physical scores.
     * @param callback Receives a @ref LeaderboardResult built from the API response. The SDK
     * copies leaderboard data before your callback runs; you do not receive a raw handle to free.
     *
     * If pairing or machine context (machine UUID, variant UUID, or game slug, depending on
     * @p scope) is not available yet, the SDK defers the HTTP request and retries automatically
     * until the context is ready or a terminal error occurs. The callback is invoked only when
     * the request completes or fails terminally.
     */
    void requestTopScores(LeaderboardScope scope, LeaderboardPeriod period,
                          const std::string &since, LeaderboardVpinFilter vpinFilter,
                          LeaderboardCallback callback)
    {
        auto cbPair = prepareLeaderboardCallback(std::move(callback));
        sb_request_top_scores(m_handle.get(), static_cast<sb_leaderboard_scope_t>(scope),
                              static_cast<sb_leaderboard_period_t>(period),
                              since.empty() ? nullptr : since.c_str(),
                              static_cast<sb_leaderboard_vpin_filter_t>(vpinFilter), cbPair.first,
                              cbPair.second);
    }

    /**
     * @brief Request a pairing short code (6 alphanumeric characters).
     *
     * Requests a pairing short code from the server. The short code is used to pair the device with
     * the Scorbit service where on machines which can display only aplhanumric characters. This is
     * alternative to @ref getPairDeeplink.
     *
     * @note The callback function is invoked asynchronously when the operation completes, running
     * in a separate thread from the main calling thread. It is recommended to use appropriate locks
     * (e.g., a mutex) when accessing shared data.
     *
     * @param callback A callback function of @ref StringCallbak that receives the short code.
     * Returns @ref Error::Success if the request was successful. Otherwise, it returns an error
     * code: @ref Error::ApiError if the API call failed.
     */
    void requestPairCode(StringCallback callback) const
    {
        auto cbPair = prepareStringCallback(std::move(callback));
        sb_request_pair_code(m_handle.get(), cbPair.first, cbPair.second);
    }

    /**
     * @brief Request to unpair a device.
     *
     * Sends a request to unpair the device from the Scorbit service. This function should be called
     * when the device is being reset by a (new) owner.
     *
     * The returned data string is the raw reply from the API and can be safely ignored. On a
     * successful unpairing, it will return @ref SB_EC_SUCCESS.
     *
     * @note The callback function is invoked asynchronously when the operation completes, running
     * in a separate thread from the main calling thread. It is recommended to use appropriate locks
     * (e.g., a mutex) when accessing shared data.
     *
     * @param callback A callback function of @ref StringCallbak that receives the error code.
     * Returns @ref Error::Success if the request was successful. Otherwise, it returns an error
     * code: @ref Error::ApiError if the API call failed.
     */
    void requestUnpair(StringCallback callback) const
    {
        auto cbPair = prepareStringCallback(std::move(callback));
        sb_request_unpair(m_handle.get(), cbPair.first, cbPair.second);
    }

    /**
     * @brief Sets the device capabilities.
     *
     * Configures the device with the features it supports. The @p capabilities
     * argument should contain a bitwise OR of one or more values from @ref scorbit::Capability.
     *
     * @note If this function is not called, all capabilities are assumed to be disabled by default.
     *
     * @param capabilities Bitwise OR of capability flags supported by the device.
     */
    void setCapabilities(Capabilities capabilities)
    {
        sb_set_capabilities(m_handle.get(), capabilities);
    }

    // -------------------------- CREDITS / STATUS ----------------------------------

    /**
     * @brief Sets the number of credits dropped into the machine.
     *
     * This function should be called when @ref scorbit::EventType::CreditsAddRequested event
     * received and credits added to machine. It notifies the Scorbit cloud service and mobile app
     * dropped credits count and if it was successful.
     *
     * @note it should not be called if physical coins dropped in to machine.
     *
     * @param credits The number of credits dropped into the machine.
     * @param transaction The transaction identifier associated with the credit drop (passed in the
     * event).
     * @param success true if the credit drop was successful; false otherwise.
     */
    void setCreditsDropped(int credits, const std::string &transaction, bool success)
    {
        sb_set_credits_dropped(m_handle.get(), credits, transaction.c_str(), success);
    }

    /**
     * @brief Sets the current credits status.
     *
     * This function should be called:
     * 1. when @ref scorbit::EventType::CreditsStatusRequested event received
     * 2. when credits number changed in machine (added or subtracted)
     *
     * @param freePlay true if the machine is in free play mode; false otherwise.
     * @param credits The current number of credits available in the machine.
     * @param maxCredits The maximum number of credits allowed in the machine.
     * @param pricing For future use. Currently should be set to nullptr or an empty string.
     */
    void setCreditsStatus(bool freePlay, int credits, int maxCredits, const char *pricing = nullptr)
    {
        sb_set_credits_status(m_handle.get(), freePlay, credits, maxCredits, pricing);
    }

    /**
     * @brief Upload diagnostics (logs, recordings, and arbitrary text) to the Scorbit API.
     *
     * Creates a tar.gz archive from the provided files and text, then uploads it.
     * The SDK enforces limits: max 5 log files (each <= 10 MB), max 2 recordings
     * (each <= 20 MB), and log string truncated to 10 MB. Files exceeding limits are skipped.
     *
     * When the upload completes, a @ref EventType::DiagnosticsUploaded event is fired.
     *
     * @param logPaths List of file paths to log files.
     * @param recordingPaths List of file paths to recording files.
     * @param logString Arbitrary log text to include.
     */
    void uploadDiagnostics(const std::vector<std::string> &logPaths,
                           const std::vector<std::string> &recordingPaths = {},
                           const std::string &logString = {})
    {
        uploadDiagnosticsImpl(logPaths, recordingPaths, logString, nullptr);
    }

    /**
     * @brief Upload diagnostics, echoing back the request generation that asked for them.
     *
     * As @ref uploadDiagnostics, but also sends @p requestGeneration so the API can tell which
     * request this upload answers. Use the overload without it when there is no such request —
     * the SDK never invents a value.
     *
     * @param logPaths List of file paths to log files.
     * @param recordingPaths List of file paths to recording files.
     * @param logString Arbitrary log text to include.
     * @param requestGeneration The generation this upload answers.
     */
    void uploadDiagnostics(const std::vector<std::string> &logPaths,
                           const std::vector<std::string> &recordingPaths,
                           const std::string &logString, uint64_t requestGeneration)
    {
        uploadDiagnosticsImpl(logPaths, recordingPaths, logString, &requestGeneration);
    }

    /// @copydoc sb_request_diagnostics_upload
    bool requestDiagnosticsUpload() { return sb_request_diagnostics_upload(m_handle.get()); }

    /**
     * @brief Report a typed piece of this device's own state to the Scorbit API.
     *
     * @note Unrelated to @ref scorbit::Config, which configures the SDK locally before startup.
     * This reports a runtime fact about the device to the service. The endpoint it happens to
     * use is named config on the wire, which is why the JSON keys below look the way they do.
     *
     * Sends `{"type": ..., "version": ..., "installed": ..., "log": ...}` to the device's config
     * endpoint. The SDK does not interpret @p type or @p version: any type the API understands can
     * be reported through this call, and @p version is sent verbatim as a JSON string.
     *
     * @note A blank @p version is sent as `"version": ""` rather than omitted. That is meaningful —
     * it is how a caller withdraws a report it made earlier.
     *
     * @note The SDK does not retry a 4xx or 5xx, with one exception: a 401 is answered by
     * re-authenticating and trying again, because the SDK owns authentication. If that still
     * fails the result is @ref Error::AuthFailed rather than a status. Callers must not add a
     * retry of their own; a re-send should be a fresh report of current state, not a retry of a
     * failed message.
     *
     * @note The callback is invoked asynchronously when the operation completes, running in a
     * separate thread from the main calling thread. It is recommended to use appropriate locks
     * (e.g., a mutex) when accessing shared data.
     *
     * @param type The update type, e.g. "sdk". Passed through unchanged.
     * @param version The version being reported. Pass an empty string to withdraw a prior report.
     * @param installed Whether the reported item is installed. Ignored by types that do not read
     * it.
     * @param callback Optional callback of @ref HttpStatusCallback receiving the error, the HTTP
     * status of the final attempt (0 when no HTTP response was received) and the raw reply.
     */
    void reportDeviceState(const std::string &type, const std::string &version,
                           bool installed = true, HttpStatusCallback callback = {})
    {
        reportDeviceStateImpl(type, version, installed, nullptr, std::move(callback));
    }

    /**
     * @brief Report a typed piece of device state, attaching a log.
     *
     * As @ref reportDeviceState, but also sends @p log. An empty @p log is still sent as a field;
     * use the overload without it to omit the field entirely.
     *
     * @param type The update type, e.g. "sdk". Passed through unchanged.
     * @param version The version being reported. Pass an empty string to withdraw a prior report.
     * @param installed Whether the reported item is installed.
     * @param log Log text to attach.
     * @param callback Optional callback of @ref HttpStatusCallback.
     */
    void reportDeviceState(const std::string &type, const std::string &version, bool installed,
                           const std::string &log, HttpStatusCallback callback = {})
    {
        reportDeviceStateImpl(type, version, installed, log.c_str(), std::move(callback));
    }

    // -------------------------- INTERNAL FOR SCORBIT  --------------------------------------

    void requestPairMachine(const std::string &machineUuid, const std::string &ownerUuid,
                            StringCallback callback)
    {
        auto cbPair = prepareStringCallback(std::move(callback));
        sb_game_request_pair_machine(m_handle.get(), machineUuid.c_str(), ownerUuid.c_str(),
                                     cbPair.first, cbPair.second);
    }

    /// @copydoc sb_set_probe_firmware
    void setProbeFirmware(const std::string &probe, bool present, uint64_t timestampUtc,
                          uint32_t uid, uint8_t bootReason, uint32_t watchdogCount)
    {
        sb_set_probe_firmware(m_handle.get(), probe.c_str(), present, timestampUtc, uid, bootReason,
                              watchdogCount);
    }

    /// @copydoc sb_set_pbspkcomm_firmware_id
    void setPbspkcommFirmwareId(const std::string &firmwareId)
    {
        sb_set_pbspkcomm_firmware_id(m_handle.get(), firmwareId.c_str());
    }

    /// @copydoc sb_set_mapping_identity
    void setMappingIdentity(const std::string &cpuMapSha256, const std::string &dmdPatternSha256)
    {
        sb_set_mapping_identity(m_handle.get(), cpuMapSha256.c_str(), dmdPatternSha256.c_str());
    }

    /**
     * @brief Submit the result of a hardware probe requested by
     * @ref EventType::HardwareProbeRequested.
     *
     * POSTs @p resultJson verbatim, with device authentication, to the result endpoint derived
     * from @p runId. Nothing is sent when @p runId is invalid or @p resultJson is not a JSON
     * object; @p callback then gets @ref Error::Unknown with HTTP status 0.
     *
     * @note The SDK retries only transport failures and a 401 (by re-authenticating). The caller
     * owns any further retry or queueing policy; the API accepts an identical resubmission (same
     * end_reason) idempotently. Typical statuses: 202 accepted, 409 conflicting end_reason, 404
     * unknown or foreign run, 400 invalid, 413 too large, 0 no response.
     *
     * @note The callback is invoked asynchronously, on a thread other than the caller's.
     */
    void submitHardwareProbeResult(const std::string &runId, const std::string &resultJson,
                                   HttpStatusCallback callback = {})
    {
        auto cbPair = prepareHttpStatusCallback(std::move(callback));
        sb_submit_hardware_probe_result(m_handle.get(), runId.c_str(), resultJson.c_str(),
                                        cbPair.first, cbPair.second);
    }

    /// @copydoc sb_submit_probe_flash_stage
    void submitProbeFlashStage(const std::string &runId, const std::string &stageJson,
                               HttpStatusCallback callback = {})
    {
        auto cbPair = prepareHttpStatusCallback(std::move(callback));
        sb_submit_probe_flash_stage(m_handle.get(), runId.c_str(), stageJson.c_str(), cbPair.first,
                                    cbPair.second);
    }

    /// @copydoc sb_submit_probe_flash_result
    void submitProbeFlashResult(const std::string &runId, const std::string &resultJson,
                                HttpStatusCallback callback = {})
    {
        auto cbPair = prepareHttpStatusCallback(std::move(callback));
        sb_submit_probe_flash_result(m_handle.get(), runId.c_str(), resultJson.c_str(),
                                     cbPair.first, cbPair.second);
    }

    /// @copydoc sb_submit_prepare_step
    void submitPrepareStep(const std::string &runId, const std::string &stepJson,
                           HttpStatusCallback callback = {})
    {
        // Owned here rather than by the callback, which destruction may cut short
        auto *pending = m_pendingPrepareSteps->add(std::move(callback));
        sb_submit_prepare_step(m_handle.get(), runId.c_str(), stepJson.c_str(),
                               &GameState::prepare_step_callback_c, pending);
    }

    /// @copydoc sb_recheck_release_track
    void recheckReleaseTrack(RecheckCallback callback = {})
    {
        // Owned here rather than by the callback, which destruction may cut short
        auto *pending = m_pendingRechecks->add(std::move(callback));
        sb_recheck_release_track(m_handle.get(), &GameState::recheck_callback_c, pending);
    }

    /**
     * @brief Internal use. Publish @p jsonData to @p channel on the realtime connection; see
     * @ref sb_publish.
     *
     * @note The callback runs at most once, on an SDK thread; not at all if the game state is
     * destroyed first, which then releases it. Never retried.
     */
    void publish(const std::string &channel, const std::string &jsonData,
                 PublishCallback callback = {})
    {
        // Owned here rather than by the callback, which shutdown may cut short.
        PendingPublish *pending = nullptr;
        {
            std::lock_guard<std::mutex> lock(m_pendingPublishes->mutex);
            m_pendingPublishes->list.emplace_back();
            pending = &m_pendingPublishes->list.back();
            pending->owner = m_pendingPublishes.get();
            pending->self = std::prev(m_pendingPublishes->list.end());
            pending->callback = std::move(callback);
        }
        sb_publish(m_handle.get(), channel.c_str(), jsonData.c_str(),
                   &GameState::publish_callback_c, pending);
    }

    /**
     * @brief Download a file from a URL and save it to local storage.
     *
     * @note The callback function is invoked asynchronously when the operation completes, running
     * in a separate thread from the main calling thread.
     *
     * @param url The URL to download from.
     * @param filename The local filename to save the downloaded file to.
     * The file at @p filename is replaced only when the download succeeds; on failure it is left
     * unchanged.
     * @param headers Optional HTTP headers to include in the request.
     * @param callback A callback function of type @ref StringCallback that receives the result.
     * Returns @ref Error::Success if the download was successful. On success, the reply string
     * contains the path to the downloaded file.
     */
    void download(const std::string &url, const std::string &filename, const HttpHeaders &headers,
                  StringCallback callback)
    {
        auto cHeaders = toCHeaders(headers);
        auto cbPair = prepareStringCallback(std::move(callback));
        sb_download(m_handle.get(), url.c_str(), filename.c_str(), cHeaders.data(), cHeaders.size(),
                    cbPair.first, cbPair.second);
    }

    /// @copydoc sb_download_with_options
    void downloadWithOptions(const std::string &url, const std::string &filename,
                             const HttpHeaders &headers, const std::string &optionsJson,
                             StringCallback callback)
    {
        auto cHeaders = toCHeaders(headers);
        auto cbPair = prepareStringCallback(std::move(callback));
        sb_download_with_options(m_handle.get(), url.c_str(), filename.c_str(), cHeaders.data(),
                                 cHeaders.size(), optionsJson.c_str(), cbPair.first, cbPair.second);
    }

    /**
     * @brief Download data from a URL into a memory buffer.
     *
     * @note The callback function is invoked asynchronously when the operation completes, running
     * in a separate thread from the main calling thread.
     *
     * @param url The URL to download from.
     * @param reserveBufferSize The initial buffer size to reserve for the download.
     * @param headers Optional HTTP headers to include in the request.
     * @param callback A callback function of type @ref VectorCallback that receives the downloaded
     * data. Returns @ref Error::Success if the download was successful.
     */
    void downloadBuffer(const std::string &url, size_t reserveBufferSize,
                        const HttpHeaders &headers, VectorCallback callback)
    {
        auto cHeaders = toCHeaders(headers);
        auto cbPair = prepareBufferCallback(std::move(callback));
        sb_download_buffer(m_handle.get(), url.c_str(), reserveBufferSize, cHeaders.data(),
                           cHeaders.size(), cbPair.first, cbPair.second);
    }

    // -------------------------- END OF PUBLIC INTERFACE  --------------------------------------

private:
    struct PendingSwitches;
    struct PendingSwitch {
        PendingSwitches *owner {nullptr};
        std::list<PendingSwitch>::iterator self;
        SwitchMachineCallback callback;
    };
    /// Switch callbacks not yet answered; whatever shutdown leaves here is freed with this object.
    struct PendingSwitches {
        std::mutex mutex;
        std::list<PendingSwitch> list;
    };

    static void switch_machine_callback_c(sb_switch_machine_result_t result,
                                          const char *venuemachine, void *user_data)
    {
        auto *pending = static_cast<PendingSwitch *>(user_data);
        auto *owner = pending->owner;
        SwitchMachineCallback callback;
        {
            std::lock_guard<std::mutex> lock(owner->mutex);
            callback = std::move(pending->callback);
            owner->list.erase(pending->self);
        }
        if (callback) {
            callback(static_cast<SwitchMachineResult>(result),
                     venuemachine ? std::string(venuemachine) : std::string {});
        }
    }

    /// Callbacks not yet answered, of one kind; whatever destruction leaves here is freed with this
    /// object, as the C side then never calls back.
    template<typename Callback>
    struct PendingCallbacks {
        struct Entry {
            PendingCallbacks *owner {nullptr};
            typename std::list<Entry>::iterator self;
            Callback callback;
        };
        std::mutex mutex;
        std::list<Entry> list;

        /// The user data to pass the C call: its entry, which @ref take later releases.
        Entry *add(Callback callback)
        {
            std::lock_guard<std::mutex> lock(mutex);
            list.emplace_back();
            auto *entry = &list.back();
            entry->owner = this;
            entry->self = std::prev(list.end());
            entry->callback = std::move(callback);
            return entry;
        }

        /// The callback of @p userData's entry, which is released.
        static Callback take(void *userData)
        {
            auto *entry = static_cast<Entry *>(userData);
            auto *owner = entry->owner;
            std::lock_guard<std::mutex> lock(owner->mutex);
            Callback callback = std::move(entry->callback);
            owner->list.erase(entry->self);
            return callback;
        }
    };

    struct PendingPublishes;
    struct PendingPublish {
        PendingPublishes *owner {nullptr};
        std::list<PendingPublish>::iterator self;
        PublishCallback callback;
    };
    /// Publish callbacks not yet answered; whatever shutdown leaves here is freed with this object.
    struct PendingPublishes {
        std::mutex mutex;
        std::list<PendingPublish> list;
    };

    static void publish_callback_c(sb_publish_result_t result, int code, void *user_data)
    {
        auto *pending = static_cast<PendingPublish *>(user_data);
        auto *owner = pending->owner;
        PublishCallback callback;
        {
            std::lock_guard<std::mutex> lock(owner->mutex);
            callback = std::move(pending->callback);
            owner->list.erase(pending->self);
        }
        if (callback) {
            callback(static_cast<PublishResult>(result), code);
        }
    }

    struct PendingMatches;
    struct PendingMatch {
        PendingMatches *owner {nullptr};
        std::list<PendingMatch>::iterator self;
        TableMatchCallback callback;
    };
    /// Lookup callbacks not yet answered; whatever shutdown leaves here is freed with this object.
    struct PendingMatches {
        std::mutex mutex;
        std::list<PendingMatch> list;
    };

    static void table_match_callback_c(sb_table_match_result_t result, sb_table_match_t match,
                                       void *user_data)
    {
        auto *pending = static_cast<PendingMatch *>(user_data);
        auto *owner = pending->owner;
        TableMatchCallback callback;
        {
            std::lock_guard<std::mutex> lock(owner->mutex);
            callback = std::move(pending->callback);
            owner->list.erase(pending->self);
        }
        if (callback) {
            callback(static_cast<TableMatchResult>(result), TableMatch::fromC(match));
        }
    }

private:
    static void leaderboard_callback_c(sb_error_t error, sb_leaderboard_t *leaderboard,
                                       void *user_data)
    {
        auto *cb = static_cast<LeaderboardCallback *>(user_data);
        auto result = leaderboard ? LeaderboardResult::fromC(leaderboard) : LeaderboardResult {};
        (*cb)(static_cast<Error>(error), result);
        delete cb;
    }

    static std::pair<sb_leaderboard_callback_t, void *>
    prepareLeaderboardCallback(LeaderboardCallback callback)
    {
        auto *userData = new LeaderboardCallback(std::move(callback));
        return std::make_pair(&GameState::leaderboard_callback_c, userData);
    }

    static void string_callback_c(sb_error_t error, const char *reply, void *user_data)
    {
        auto *cb = static_cast<StringCallback *>(user_data);
        (*cb)(static_cast<Error>(error), reply ? std::string(reply) : std::string {});
        delete cb;
    }

    static std::pair<sb_string_callback_t, void *> prepareStringCallback(StringCallback callback)
    {
        auto *userData = new StringCallback(std::move(callback));
        return std::make_pair(&GameState::string_callback_c, userData);
    }

    /// @p log and @p requestGeneration are NULL when the field is to be omitted entirely.
    void reportDeviceStateImpl(const std::string &type, const std::string &version, bool installed,
                               const char *log, HttpStatusCallback callback)
    {
        auto cbPair = prepareHttpStatusCallback(std::move(callback));
        sb_report_device_state(m_handle.get(), type.c_str(), version.c_str(), installed, log,
                               cbPair.first, cbPair.second);
    }

    void uploadDiagnosticsImpl(const std::vector<std::string> &logPaths,
                               const std::vector<std::string> &recordingPaths,
                               const std::string &logString, const uint64_t *requestGeneration)
    {
        std::vector<const char *> logArr;
        logArr.reserve(logPaths.size());
        for (const auto &p : logPaths) {
            logArr.push_back(p.c_str());
        }

        std::vector<const char *> recArr;
        recArr.reserve(recordingPaths.size());
        for (const auto &p : recordingPaths) {
            recArr.push_back(p.c_str());
        }

        sb_upload_diagnostics_ex(
                m_handle.get(), logArr.empty() ? nullptr : const_cast<const char **>(logArr.data()),
                logArr.size(), recArr.empty() ? nullptr : const_cast<const char **>(recArr.data()),
                recArr.size(), logString.c_str(), requestGeneration);
    }

    static void recheck_callback_c(sb_recheck_result_t result, const char *detail, void *user_data)
    {
        if (auto callback = PendingCallbacks<RecheckCallback>::take(user_data)) {
            callback(static_cast<RecheckResult>(result),
                     detail ? std::string(detail) : std::string {});
        }
    }

    static void prepare_step_callback_c(sb_error_t error, int http_status, const char *reply,
                                        void *user_data)
    {
        if (auto callback = PendingCallbacks<HttpStatusCallback>::take(user_data)) {
            callback(static_cast<Error>(error), http_status,
                     reply ? std::string(reply) : std::string {});
        }
    }

    static void http_status_callback_c(sb_error_t error, int http_status, const char *reply,
                                       void *user_data)
    {
        auto *cb = static_cast<HttpStatusCallback *>(user_data);
        if (*cb) {
            (*cb)(static_cast<Error>(error), http_status,
                  reply ? std::string(reply) : std::string {});
        }
        delete cb;
    }

    static std::pair<sb_http_status_callback_t, void *>
    prepareHttpStatusCallback(HttpStatusCallback callback)
    {
        auto *userData = new HttpStatusCallback(std::move(callback));
        return std::make_pair(&GameState::http_status_callback_c, userData);
    }

    static void buffer_callback_c(sb_error_t error, const uint8_t *data, size_t size,
                                  void *user_data)
    {
        auto *cb = static_cast<VectorCallback *>(user_data);

        if (data == nullptr) {
            size = 0;
        }
        (*cb)(static_cast<Error>(error), std::vector<uint8_t>(data, data + size));
        delete cb;
    }

    static std::pair<sb_buffer_callback_t, void *> prepareBufferCallback(VectorCallback callback)
    {
        auto *userData = new VectorCallback(std::move(callback));
        return std::make_pair(&GameState::buffer_callback_c, userData);
    }

    static std::vector<sb_http_header_t> toCHeaders(const HttpHeaders &headers)
    {
        std::vector<sb_http_header_t> out;
        out.reserve(headers.size());
        for (const auto &header : headers) {
            out.push_back({header.first.c_str(), header.second.c_str()});
        }
        return out;
    }

private:
    // Callback storage - ownership moved from Config in createGameState().
    // Declared before m_handle so they are destroyed AFTER the handle (C++ destroys
    // members in reverse declaration order). This ensures SDK internals are fully
    // torn down before the callbacks are freed.
    std::unique_ptr<std::function<void(const Event &)>> m_eventCallbackStorage;
    std::unique_ptr<SaveKeyCallback> m_saveKeyCallbackStorage;
    std::unique_ptr<LoadKeyCallback> m_loadKeyCallbackStorage;
    std::unique_ptr<PendingSwitches> m_pendingSwitches {new PendingSwitches};
    std::unique_ptr<PendingMatches> m_pendingMatches {new PendingMatches};
    std::unique_ptr<PendingPublishes> m_pendingPublishes {new PendingPublishes};
    std::unique_ptr<PendingCallbacks<RecheckCallback>> m_pendingRechecks {
            new PendingCallbacks<RecheckCallback>};
    std::unique_ptr<PendingCallbacks<HttpStatusCallback>> m_pendingPrepareSteps {
            new PendingCallbacks<HttpStatusCallback>};

    std::unique_ptr<std::remove_pointer<sb_game_handle_t>::type, void (*)(sb_game_handle_t)>
            m_handle;
};

} // namespace scorbit

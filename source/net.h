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

#include <scorbit_sdk/net_types.h>
#include "session_players.h"
#include "leaderboard_internal.h"
#include "net_base.h"
#include "key_resolver.h"
#include <tpm/hardware_key_marker.h>
#include "game_data.h"
#include "worker.h"
#include "serial_task_queue.h"
#include "support_logging.h"
#include "updater.h"
#include "identifiers.h"
#include "event_manager.h"
#include "heartbeat.h"
#include "utils/machine_fingerprint.h"
#include <diagnostics/wifi/network_monitor.h>
#include <centrifugo.h>
#include <fmt/format.h>
#include <cpr/cpr.h>
#include <nlohmann/json.hpp>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <functional>
#include <chrono>
#include <deque>
#include <map>
#include <memory>
#include <set>
#include <shared_mutex>
#include <unordered_map>
#include <unordered_set>
#include "net_util.h"
#include <atomic>
#include <optional>
#include <thread>

namespace scorbit {
namespace detail {

namespace nfc_flash {
class Flasher;
class RecordStore;
}

std::string getSignature(const SignerCallback &signer, const std::string &uuid,
                         const std::string &timestamp);

class SafeMultipart;

/**
 * Builds the JSON body of a typed config update.
 *
 * Split out from the request task because the exact wire format is a contract with the API and is
 * worth pinning directly: @p version is always serialised as a JSON string, so a blank one goes
 * out as `"version": ""` rather than being omitted, and @p type is never validated against a list.
 */
std::string buildConfigUpdatePayload(const std::string &type, const std::string &version,
                                     bool installed, const std::optional<std::string> &log);

/**
 * Builds the multipart body of a diagnostics upload.
 *
 * Split out for the same reason: the `request_generation` field must be absent, not empty or
 * zero, when the caller supplied no generation.
 */
cpr::Multipart buildDiagnosticsMultipart(const std::string &archivePath,
                                         const std::optional<std::uint64_t> &requestGeneration);

class Net;

/// How an authentication attempt that did not succeed is tried again (SB-5165).
enum class AuthRetryKind {
    /// Server or network trouble: retry on the backoff. A first authentication waits in
    /// NotAuthenticated; a token refresh keeps the session it has.
    Transient,
    /// The signer gave up: as Transient, but a first authentication reports AuthenticationFailed
    /// while it waits (SB-4407).
    SignerFailure,
    /// Credentials rejected or no usable key: report AuthenticationFailed and re-check slowly.
    Recheck,
};

/// How often a device-requested diagnostics upload is accepted (sb_request_diagnostics_upload).
inline constexpr std::chrono::minutes DIAGNOSTICS_REQUEST_INTERVAL {5};

/**
 * Test seam for Net's request plumbing.
 *
 * createHttpRequestTask's retry loop and HTTP-status reporting have no other observable seam: the
 * transport is reached through non-virtual HttpSessionPool templates, so the only way to drive a
 * specific status or a transport failure is to supply httpMethod directly. The template is defined
 * in net.cpp, so these overloads take concrete std::function types and are instantiated there.
 * Tests are the only caller.
 */
struct NetTestAccess {
    using TestTransport = std::function<cpr::Response(
            const cpr::Url &, const cpr::Body &, const cpr::Header &, const cpr::Timeout &, bool)>;

    /// Stands in for cpr::Download: writes the body to the stream and returns the response.
    using DownloadTransport =
            std::function<cpr::Response(std::ofstream &, const cpr::Url &, const cpr::Header &)>;

    /// Builds the production file-download task, reaching @p transport instead of the network.
    static task_t downloadFile(Net &net, StringCallback callback, std::string url,
                               std::string filename, DownloadTransport transport,
                               DownloadOptions options = {}, HttpHeaders headers = {});
    /// Builds a PATCH-shaped request task that reaches @p transport instead of the network.
    static task_t request(Net &net, HttpStatusCallback callback, TestTransport transport,
                          std::string payload);
    static task_t request(Net &net, StringCallback callback, TestTransport transport,
                          std::string payload);
    /// Sets the auth status to @p from, then runs the signer-failure retry's state change.
    static bool rearmAuthAfterFailure(Net &net, AuthStatus from);
    static AuthStatus status(const Net &net);
    static KeyResolution resolveKeys(Net &net, const std::string &serverTimestamp);
    /// The deferral path of an authentication attempt, without the network round trips before it.
    static void deferAuthentication(Net &net);
    /// What an authentication attempt does after the signer returned an empty signature.
    static void onEmptySignature(Net &net, bool normalAuthentication);
    static void setSignerBusyCheck(Net &net, std::function<bool()> busy);
    static void setStatus(Net &net, AuthStatus status);
    /// Stands in for the Centrifugo client's connection callbacks: Connected or Disconnected.
    static void setRealtimeConnected(Net &net, bool connected);
    /// What a REST call made outside the shared helper (the Centrifugo token) does with its reply.
    static void noteRestOutcome(Net &net, const cpr::Response &r);
    /// Disarms the auth retry a test armed (the test Net's worker never runs it anyway).
    static void cancelAuthRetry(Net &net);
    /// Records a deferral at @p now; true the one time deferrals have spanned the threshold.
    static bool noteKeyResolutionDeferred(Net &net, std::chrono::steady_clock::time_point now);
    static void setEventManager(Net &net, std::shared_ptr<EventManager> eventManager);
    static void handleHardwareProbe(Net &net, const nlohmann::json &payload);
    static void handleControlScorbitron(Net &net, const nlohmann::json &message);
    static bool requestDiagnosticsUploadAt(Net &net, std::chrono::steady_clock::time_point now);
    static void handleProbeFlash(Net &net, const nlohmann::json &payload);
    static void handleCompetitionGoal(Net &net, const nlohmann::json &payload);
    static void handleAttemptControl(Net &net, const nlohmann::json &payload);
    static void requestOpenProbeFlash(Net &net, bool startup);
    static void onProbeFlashOpenReply(Net &net, Error error, int httpStatus,
                                      const std::string &body);
    static void markProbeFlashRunSeen(Net &net, const std::string &runId);
    static void requestPreparePending(Net &net, bool startup);
    static void checkReleaseTrackReply(Net &net, Error error, const std::string &reply,
                                       RecheckCallback report);
    static void markKnownNfcRunsSeen(Net &net);
    static void setNfcFlashable(Net &net, bool flashable);
    static bool nfcFlashIdle(Net &net);
    /// Runs the result resend pass as if the clock read @p now.
    static void resendDueProbeFlashResults(Net &net, std::chrono::steady_clock::time_point now);
    /// How many probe_flash results are waiting to be resent.
    static size_t pendingProbeFlashResults(Net &net);
    /// Keeps the NFC flash's record and results in @p dirs instead of the user's state directory.
    static void setNfcStateDirs(Net &net, std::vector<std::filesystem::path> dirs);
    static void submitNfcFlashResult(Net &net, const std::string &runId,
                                     const nlohmann::json &result);
    static void resendKeptNfcFlashResults(Net &net, const std::string &skipRunId);
    /// When the result retry timer is armed to fire; nullopt when it is not.
    static std::optional<std::chrono::steady_clock::time_point> probeFlashRetryAt(Net &net);
    /// Ends the running flash's hold, as if its deadline and flash window had passed.
    static void expireProbeFlashRun(Net &net);
    /// The production hardware probe result request, sent through @p transport.
    static task_t hardwareProbeResult(Net &net, const std::string &runId, std::string body,
                                      HttpStatusCallback callback, TestTransport transport);
    /// The production SDK-section request (reads the probe manager), sent through @p transport.
    static task_t hardwareProbeSdkResult(Net &net, const std::string &runId,
                                         TestTransport transport, bool forceReDetect = false);
    /// How many SDK-section posts handleHardwareProbe() has queued.
    static int hardwareProbeSdkPosts(const Net &net);
    static void updateDiscoveryDescription(Net &net);
    /// Installs @p manager without starting the NFC timers that setProbesManager() starts.
    static void setProbesManager(Net &net, std::shared_ptr<nfc::ProbesManager> manager);
    /// One reattach after a flash, with @p attemptsLeft retries left; true if a retag is queued.
    static bool reattachNfc(Net &net, int attemptsLeft);
    static bool nfcCapable(const Net &net);
    static void setNfcCapable(Net &net, bool capable);
    static void setNfcNonces(Net &net, std::vector<std::string> nonces);
    static void setNfcTag(Net &net);

    /// Stands in for every network call the authentication task makes.
    struct AuthTransport {
        /// The server-time GET.
        std::function<cpr::Response(const cpr::Url &)> noop;
        /// The token POST.
        std::function<cpr::Response(const cpr::Url &, const cpr::Body &, const cpr::Header &)>
                token;
        /// The Centrifugo JWT fetch that follows a successful authentication.
        std::function<std::string(const std::string &url, const std::string &authToken)>
                centrifugoToken;
        /// Stands in for setting the system clock (Unix seconds), so no test can move the real one.
        std::function<bool(std::int64_t)> setSystemTime;
    };
    /// Stands in for the AuthRetry timer: @c start in place of arming it, @c stop of cancelling it.
    /// @c random, if set, replaces the retry jitter's random draw in [0, 1); 0 means no jitter.
    struct AuthRetryTimer {
        std::function<void(AuthRetryKind, std::chrono::seconds, task_t)> start;
        std::function<void()> stop;
        std::function<double()> random;
    };

    static void setAuthTransport(Net &net, AuthTransport transport, AuthRetryTimer timer);
    /// What every successful REST reply does with its headers.
    static void noteRestSuccess(Net &net, const cpr::Header &header);
    /// Holds the lock a normal authentication holds for its whole run.
    static std::unique_lock<std::mutex> holdAuthLock(Net &net);
    /// Runs the production authentication task on the calling thread.
    static void runAuthentication(Net &net);
    /// What a request's 401 does, on the calling thread.
    static void reauthenticateAfterUnauthorized(Net &net);
    static void setSigner(Net &net, SignerCallback signer);
    /// Puts @p net mid token refresh, as the TokenRefresh timer does, holding @p token.
    static void startTokenRefresh(Net &net, AuthStatus status, std::string token);
    /// Puts @p net mid token refresh while keeping the token, and the deadline, it already has.
    static void markRefreshing(Net &net);
    static void setStopping(Net &net);
    static bool isRefreshingToken(const Net &net);
    static std::string token(const Net &net);
    static std::size_t keyResolverCount(const Net &net);
    /// How many times authentication was reported failed (which also stops the heartbeat).
    static int authFailures(const Net &net);
    /// Records an api not-found as if an attempt at @p at had received one.
    static bool noteApiNotFound(Net &net, std::chrono::steady_clock::time_point at);
    /// Whether Net last started the heartbeat rather than stopped it.
    static bool heartbeatOn(const Net &net);
    static void setCentrifugoToken(Net &net, std::string token);
    static std::string cachedCentrifugoToken(const Net &net);
    static bool centrifugoTokenFetchInFlight(const Net &net);
    static void onCentrifugoError(Net &net, const centrifugo::Error &error);
    static void scheduleCentrifugoTokenRefresh(Net &net, const std::string &token,
                                               std::int64_t serverNow);
    /// The delay the last Centrifugo token refresh was armed with, or nothing if none was.
    static std::optional<std::chrono::seconds> centrifugoTokenRefreshArmedIn(const Net &net);
    /// The delay the last token refresh timer was armed with, or nothing if none was armed.
    static std::optional<std::chrono::seconds> tokenRefreshArmedIn(const Net &net);
    static std::optional<std::chrono::seconds>
    tokenRefreshDelay(std::optional<std::chrono::seconds> left);
    /// The Scorbitron object as initScorbitronObject() builds it from the DeviceInfo.
    static nlohmann::json scorbitronObject(Net &net);
    /// The Scorbitron object as it stands, without rebuilding it.
    static nlohmann::json currentScorbitronObject(Net &net);
    /// The body the full Scorbitron object's PATCH sends now.
    static std::string scorbitronObjectBody(const Net &net);
    /// One run of the NFC pad's periodic check, as its timer would fire it.
    static void checkNfcBootReason(Net &net);
    /// Makes every failed Scorbitron field's retry due, as if its backoff had passed.
    static void expireScorbitronRetries(Net &net);
    /// The build identity's retry, as its timer would fire it.
    static void retryBuildIdentity(Net &net);
    /// How the full object's PATCH ending as @p sent is recorded.
    static void scorbitronObjectSendDone(Net &net, bool sent);
    /// The backoff a failed Scorbitron @p field waits out, or nullopt if it is not owed.
    static std::optional<std::chrono::seconds> scorbitronRetryBackoff(Net &net,
                                                                      const std::string &field);
    /// What submitGameData() does on the worker, run on the calling thread.
    static void applyGameData(Net &net, const detail::GameData &data, SessionFlags flags);
    static task_t sessionCreateTask(Net &net, int sessionId);
    static task_t sessionUpdateTask(Net &net, int sessionId, SessionFlags flags);
    static bool hasGameSession(Net &net, int sessionId);
    /// Feeds a session reply's @p scores array to session @p sessionId's score cache.
    static void processScores(Net &net, int sessionId, const nlohmann::json &scores);
    static void handlePublication(Net &net, const std::string &channel, const nlohmann::json &data);
    /// A non-empty @p machineUuid becomes the game's own machine, as its first post would set.
    static void seedGameSession(Net &net, int sessionId, const std::string &sessionUuid,
                                bool active, const std::string &machineUuid = {});
    static std::string activeSessionUuid(Net &net);
    /// Session @p sessionId's final update was answered: erases it as that callback does.
    static void eraseFinishedSession(Net &net, int sessionId);
    /// The entry fields score_update and game_end publish for @p player's cached score.
    static nlohmann::json scoreEntryFields(Net &net, int sessionId, sb_player_t player);

    /// Stands in for the table-mappings GET, and the switch-machine and table-lookup POSTs.
    struct VpinTransport {
        std::function<cpr::Response(const cpr::Url &, const cpr::Header &)> get;
        std::function<cpr::Response(const cpr::Url &, const cpr::Body &, const cpr::Header &)> post;
        /// The scorbitron PATCH a switch of unknown outcome reconciles with.
        std::function<cpr::Response(const cpr::Url &, const cpr::Body &, const cpr::Header &)>
                patch;
    };
    static void setVpinTransport(Net &net, VpinTransport transport);
    /// The production table-mappings read, run on the calling thread.
    static void fetchTableMappingsNow(Net &net);
    /// Whether a mappings read is in flight or queued (the re-read a reply started).
    static bool tableMappingsFetchQueued(Net &net);
    /// Starts @p net's worker, which a test Net never starts, so posted work and parked requests
    /// run as in production.
    static void startWorker(Net &net);
    /// Sets the auth status to @p status and re-evaluates every request parked on the gate.
    static void setStatusAndNotify(Net &net, AuthStatus status);
    /// Wires @p net's switch steps up to its own production code, except @p adopt, which stands in
    /// for adopting the token and refreshing the context.
    static void runSwitchMachine(
            Net &net, const std::string &venueMachine, MachineSwitch::Callback callback,
            std::function<void(const std::string &, const std::string &, MachineSwitch::Done)>
                    adopt);
    /// Whether session posts are held for a switch, and how many are held.
    static bool switchGateHeld(Net &net);
    static std::size_t switchHeldPosts(Net &net);
    static void postOrHoldForSwitch(Net &net, int sessionId, task_t post);
    static void releaseSwitchGate(Net &net);
    static void holdSwitchGate(Net &net);
    /// As a pairing signal arriving during a switch: true if the switch folded it in.
    static bool foldIntoSwitch(Net &net);
    static void setMachineUuid(Net &net, std::string machineUuid);
    /// As a scorbitron reply to a request made before the switch, naming @p venueMachine.
    static void staleScorbitronReply(Net &net, const std::string &venueMachine);
    /// What game session @p sessionId was stamped with; nullopt if not yet.
    static std::optional<std::string> sessionMachine(Net &net, int sessionId);
    /// A switch's adoption as production does it, without the requests it queues.
    static void adoptForTest(Net &net, const std::string &target);
    /// Whether sendScorbitronObject() has been called since the Net was made.
    static bool scorbitronObjectQueued(const Net &net);
    static int machineObjectRequests(const Net &net);
    static int creditsStatusRequests(const Net &net);
    /// As a config reply at generation @p gen, requested when m_supportSignals was
    /// @p supportSignals and sent as number @p sequence (default for both: now).
    static void configReplyAt(Net &net, const std::string &reply, std::uint64_t gen,
                              std::optional<std::uint64_t> supportSignals = std::nullopt,
                              std::optional<std::uint64_t> sequence = std::nullopt);
    /// The production config GET, to run on the caller's thread.
    static task_t configTask(Net &net);
    /// The sequence number of a config request sent now.
    static std::uint64_t sendConfigRequest(Net &net);
    static std::uint64_t supportSignals(const Net &net);
    /// A support logging signal that holds its lock while @p whileHeld runs, then raises @p state.
    static void supportSignalAfter(Net &net, const SupportLogging &state,
                                   const std::function<void()> &whileHeld);
    static std::int32_t deviceMachineId(const Net &net);
    static std::uint64_t machineGen(const Net &net);
    /// An unpair signal outside any switch.
    static void unpairForTest(Net &net);
    /// As a scorbitron PATCH reply carrying @p body, at the current generation.
    static void scorbitronRawReply(Net &net, const std::string &body);
    /// As a scorbitron PATCH that got no usable reply.
    static void scorbitronReplyFailed(Net &net);
    /// The delay the next scorbitron PATCH retry will wait.
    static std::chrono::seconds scorbitronRetryBackoff(const Net &net);
    /// As a scorbitron reply to a request made at generation @p gen, naming @p venueMachine.
    static void scorbitronReplyAt(Net &net, const std::string &venueMachine, std::uint64_t gen);
    /// Seeds the Centrifugo token as a machine switch does.
    static void seedSwitchToken(Net &net, std::string token);
    static void fetchCentrifugoTokenNow(Net &net, std::optional<std::uint64_t> asOf = std::nullopt);
    static std::uint64_t centrifugoTokenGeneration(const Net &net);
    /// As a Centrifugo restart does; the connect itself is queued, and runs only with a worker.
    static void setupAndConnectCentrifugo(Net &net, bool fetchFreshToken,
                                          std::optional<std::uint64_t> requestedAt = std::nullopt);
    /// The strand step of a restart, run directly; whether it built a client.
    static bool connectCentrifugoFor(Net &net, std::uint64_t gen);
    /// The step after a rebuild's fetch, run directly, as its task does.
    static int finishCentrifugoRebuild(Net &net, std::uint64_t gen);
    static constexpr int REBUILD_CONNECTED = 0;
    static constexpr int REBUILD_SUPERSEDED = 1;
    static constexpr int REBUILD_RETRY_SCHEDULED = 2;
    /// The delay the last tokenless rebuild's retry was armed with, or nothing if none was.
    static std::optional<std::chrono::seconds> centrifugoRebuildRetryArmedIn(const Net &net);
    /// The retry timer's step, run directly.
    static void retryCentrifugoRebuild(Net &net, std::uint64_t gen);
    /// Whether a client exists, read on the Centrifugo strand (needs the worker running).
    static bool hasCentrifugoClientOnStrand(Net &net);
    static bool hasCentrifugoClient(const Net &net);
    static std::string machineUuid(const Net &net);

private:
    template<typename CallbackT>
    static task_t make(Net &net, CallbackT callback, TestTransport transport, std::string payload);
};

class Net : public NetBase
{
    using deferred_get_setup_t = std::function<std::tuple<cpr::Url, cpr::Parameters>()>;
    using deferred_post_setup_t = std::function<std::tuple<cpr::Url, cpr::Body>()>;
    using deferred_post_multipart_setup_t = std::function<std::tuple<cpr::Url, SafeMultipart>()>;
    using deferred_patch_setup_t = std::function<std::tuple<cpr::Url, cpr::Body>()>;
    using deferred_patch_multipart_setup_t = std::function<std::tuple<cpr::Url, SafeMultipart>()>;

    struct ScoreMetadata {
        uint64_t id {0}; // score id
        bool isNfcVerified {false};
        std::optional<std::string> tournamentUuid;
        std::optional<std::string> competitionUuid;

        /// The slot's Entry: its competition, else tournament_id, where older replies put both.
        const std::optional<std::string> &entryUuid() const
        {
            return competitionUuid ? competitionUuid : tournamentUuid;
        }

        void readEntryFields(const nlohmann::json &score);
        void writeEntryFields(nlohmann::json &score) const;
    };

    struct MachineInfo {
        std::string opdbId;
        std::string machineUuid;
        std::optional<std::string> variantUuid;
        std::optional<std::string> gameSlug;
        std::optional<std::string> venueUuid;
        std::string title;
        std::string channel; ///< "machine:<machineUuid>", "" when unpaired
    };

    struct GameSession {
        int sessionCounter {0};
        std::string sessionUuid;
        GameData gameData;
        std::chrono::time_point<std::chrono::steady_clock> startedTime {
                std::chrono::steady_clock::now()};
        std::chrono::time_point<std::chrono::system_clock> startedSystemTime {
                std::chrono::system_clock::now()};
        GameHistory history;
        std::unordered_map<sb_player_t, ScoreMetadata> scoresMetadata;
        /// The create request has finished, with or without a UUID: none can arrive after this.
        bool createDone {false};
        /// The machine context this game's posts carry: the one current when its first post was
        /// let out, never a later one (a switch holds the posts of a game it would move).
        std::optional<MachineInfo> machine;
    };

    // Test seam. createHttpRequestTask's retry loop and HTTP-status reporting have no other
    // observable seam: the transport is reached through non-virtual HttpSessionPool templates,
    // so the only way to drive a 400 or a transport failure is to supply the httpMethod directly.
    // Declared unconditionally so the shipping build and the test build share one class layout.
    friend struct NetTestAccess;

public:
    /// @p hardwareKeyMarker, if given, records a hardware key the api accepted and blocks soft-key
    /// re-provisioning while it holds a marker (SB-6133).
    Net(DeviceInfo deviceInfo, std::vector<std::unique_ptr<IKeyResolver>> resolvers,
        std::shared_ptr<const HardwareKeyMarker> hardwareKeyMarker = {});
    ~Net() override;

    AuthStatus status() const override;
    bool realtimeConnected() const override;
    int64_t secondsSinceRestSuccess() const override;
    uint32_t restTransportFailures() const override;
    int64_t secondsSinceHeartbeatReply() const override;
    bool requestDiagnosticsUpload() override;

    const std::string &hostname() const;
    const std::string &cfHostname() const; // Centrifugo hostname
    void setHostname(std::string hostname, std::string cfHostname = std::string {});
    bool isAuthenticated() const;

    void authenticate() override;
    void updateConfig(const std::string &type, const std::string &version, bool installed,
                      std::optional<std::string> log = std::nullopt,
                      HttpStatusCallback callback = {}) override;
    void sessionCreate(const detail::GameData &data, GameStartOrigin origin,
                       SessionCreatedCallback onCreated) override;
    void submitGameData(const detail::GameData &data, SessionFlags flags) override;
    void getConfig() override;
    void requestPairCode(StringCallback callback) override;

    const std::string &getMachineUuid() const override;
    std::uint64_t getMachineSerial() const override;
    const std::string &getPairDeeplink() const override;

    const DeviceInfo &deviceInfo() const override;

    void requestTopScores(LeaderboardScope scope, LeaderboardPeriod period,
                          const std::string &since, LeaderboardVpinFilter vpinFilter,
                          LeaderboardHandleCallback callback) override;
    void requestUnpair(StringCallback callback) override;

    void download(bool isAsync, StringCallback callback, const std::string &url,
                  const std::string &filename, const HttpHeaders &headers) override;
    void downloadWithOptions(bool isAsync, StringCallback callback, const std::string &url,
                             const std::string &filename, const HttpHeaders &headers,
                             const DownloadOptions &options) override;
    void downloadBuffer(bool isAsync, VectorCallback callback, const std::string &url,
                        size_t reserveBufferSize, const HttpHeaders &headers) override;

    PlayerProfilesManager &playersManager() override;

    void patchScorbitron(std::string body, StringCallback callback,
                         std::vector<AuthStatus> allowedStatuses = {
                                 AuthStatus::AuthenticatedPaired}) override;

    std::string consumeNonce() override;
    void setProbesManager(std::shared_ptr<nfc::ProbesManager> manager) override;

    void requestPairMachine(const std::string &machineUuid, const std::string &ownerUuid,
                            StringCallback callback) override;

    void setCapabilities(Capabilities capabilities) override;
    void setProbeFirmware(const std::string &probe, std::optional<ProbeFirmware> firmware) override;
    void setPbspkcommFirmwareId(const std::string &firmwareId) override;
    void setMappingIdentity(MappingHash cpuMap, MappingHash dmdPattern) override;
    /// Reads the NFC pad's firmware and reports it, e.g. after flashing the pad. Blocks on the
    /// probe read. A failed read reports nothing.
    void refreshNfcFirmware();

    void setCreditsDropped(int credits, const std::string &transaction, bool success) override;
    void setCreditsStatus(bool freePlay, int credits, int maxCredits, const char *pricing) override;

    void scheduleDelayedOnWorker(std::chrono::steady_clock::duration delay,
                                 std::function<void()> fn) override;
    void cancelModeExpiryTimer() override;

    void uploadDiagnostics(std::vector<std::string> logPaths,
                           std::vector<std::string> recordingPaths, std::string logString,
                           std::optional<std::uint64_t> requestGeneration = std::nullopt) override;

    void submitHardwareProbeResult(const std::string &runId, const std::string &resultJson,
                                   HttpStatusCallback callback = {}) override;
    void submitProbeFlashStage(const std::string &runId, const std::string &stageJson,
                               HttpStatusCallback callback = {}) override;
    void publishRealtime(const std::string &channel, const std::string &data,
                         PublishCallback callback) override;

    std::string venueMachine() const override;
    TableMappingsSnapshot tableMappings() const override;
    void refreshTableMappings() override;
    void switchMachine(const std::string &venueMachine, MachineSwitch::Callback callback) override;
    void matchTableMapping(TableMatchRequestData request, TableMatchCallback callback) override;
    void submitProbeFlashResult(const std::string &runId, const std::string &resultJson,
                                HttpStatusCallback callback = {}) override;
    void submitPrepareStep(const std::string &runId, const std::string &stepJson,
                           HttpStatusCallback callback = {}) override;
    void recheckReleaseTrack(RecheckCallback callback = {}) override;

    void fetchAchievementDefinitions(std::string etag, ApiReplyCallback callback) override;
    void fetchAchievementProgress(std::string userId, ApiReplyCallback callback) override;
    void postAchievementReport(std::string body, ApiReplyCallback callback) override;
    void downloadAchievementArtwork(std::string url, VectorCallback callback) override;
    void scheduleAchievementRetry(std::chrono::steady_clock::duration delay,
                                  std::function<void()> fn) override;
    void scheduleDefinitionsRevalidation(std::chrono::steady_clock::duration delay,
                                         std::function<void()> fn) override;
    void setPlayersChangedCallback(PlayersChangedCallback callback) override;
    void setTokenRefreshedCallback(TokenRefreshedCallback callback) override;
    void setCompetitionGoalCallback(CompetitionGoalCallback callback) override;
    void setAttemptReleaseCallback(AttemptReleaseCallback callback) override;
    void setSessionPlayersCallback(SessionPlayersCallback callback) override;
    void postCompetitionMessage(competitions::MessageKind kind, std::string body,
                                ApiReplyCallback callback) override;
    void scheduleCompetitionRetry(std::chrono::steady_clock::duration delay,
                                  std::function<void()> fn) override;
    void publishEvent(EventPtr event) override;
    bool isClockSynchronised() const override;
    const std::string &bootId() const override { return m_bootId; }

private:
    task_t createAuthenticateTask();
    task_t updateConfigTask(const std::string &type, const std::string &version, bool installed,
                            std::optional<std::string> log, HttpStatusCallback callback);
    task_t createSessionCreateTask(int sessionId, GameStartOrigin origin,
                                   SessionCreatedCallback onCreated);
    task_t createSessionUpdateTask(int sessionId, SessionFlags flags);

    void sessionUpdate(int sessionId, SessionFlags flags);
    /// submitGameData()'s work, on the worker.
    void applyGameData(const detail::GameData &data, SessionFlags flags);

    /// Come online because the heartbeat server has work waiting. Runs on the heartbeat strand.
    void onHeartbeatWake();

    /// Arms the refresh for a token with @p timeUntilExpiration left, as judged when it arrived.
    void startTokenRefreshTimer(std::chrono::seconds timeUntilExpiration);
    void stopTokenRefreshTimer();

    void sendLatestGameData(int sessionId);
    /// sendLatestGameData()'s post once the switch gate lets it through.
    void commitLatestGameData(int sessionId);

    void initializeConnectionState();
    void initScorbitronObject();
    /// Puts @p fields into the Scorbitron object, probe_firmware probe by probe, and sends them at
    /// once when authenticated; until then the object's first send carries them. @p what names
    /// the change in the log.
    void updateScorbitronObject(const nlohmann::json &fields, const char *what);

protected:
    /// Sends a Scorbitron PATCH carrying only @p body's changes, in order behind the full
    /// object's. Virtual so tests can capture it.
    virtual void sendScorbitronUpdate(std::string body, std::string what);
    /// Records how a sendScorbitronUpdate() of @p body ended: a failed field is sent again by
    /// the next report of it, even an unchanged one.
    void scorbitronUpdateDone(const nlohmann::json &body, bool sent);
    /// @p fields with each value replaced by the object's current one: what a queued PATCH of
    /// them sends when it finally runs.
    nlohmann::json currentScorbitronFields(const nlohmann::json &fields) const;
    /// Records how the full object's PATCH ended: a failure leaves each of its fields owed.
    void scorbitronObjectSendDone(bool sent);
    /// Sends the whole build identity with boot_id now.
    void resendBuildIdentity();
    /// The retry timer's work: resends the build identity only while a send of it is owed.
    void retryBuildIdentity();

private:
    void sendScorbitronObject();
    /// The full Scorbitron object's PATCH body, as it stands when the request runs.
    std::string scorbitronObjectBody() const;

    void requestReleaseTrackInfo();
    void requestMachineObject();
    /// What dates a config request against support logging signals and other config requests.
    struct ConfigRequest {
        std::uint64_t supportSignals {0}; ///< m_supportSignals when it was created
        std::uint64_t sequence {0};       ///< From m_configRequests, when it was last sent
    };
    /// The config GET's reply, for a request made at machine generation @p gen.
    void onConfigReply(std::uint64_t gen, ConfigRequest request, Error error,
                       const std::string &reply);

    /// @p inFlight is held until the request's task is gone, for a RefreshGate.
    void requestSessionData(const std::string &sessionUuid, std::shared_ptr<void> inFlight = {});

    void postUploadHistoryTask(const GameHistory &history, const std::string &sessionUuid);
    task_t createUploadHistoryTask(const GameHistory &history, const std::string &sessionUuid);

    task_t createUploadTask(const std::string &endpoint, const std::string &name,
                            SafeMultipart &&multipart);

    /// @p gen: machineGen() when the request was made.
    void parseScorbitronObject(Error error, const std::string &reply, std::uint64_t gen);
    /// Re-send the scorbitron PATCH on a backoff while the pairing status is still unresolved.
    void retryScorbitronObjectIfPairingUnresolved();

    // The post-authentication startup requests, as tasks, so they can be queued on one strand
    // instead of racing each other. The two that depend on device capability or provider return
    // an empty task when they do not apply.
    /// @p after, when given, hears whether the PATCH succeeded, after its reply is applied.
    task_t createSendScorbitronObjectTask(
            std::function<void(bool sent, const std::string &reply)> after = {});
    /// From @p url, or the url the last Scorbitron reply gave when empty.
    task_t createRequestReleaseTrackInfoTask(RecheckCallback report = {}, std::string url = {});
    task_t createGetConfigTask();
    task_t createRequestFirmwaresListTask();
    task_t createNfcNoncesTask();
    task_t createRequestMachineObjectTask();

    // Generic HTTP request task creator.
    //
    // @p replyCallback is either a StringCallback or an HttpStatusCallback; the latter also
    // receives the HTTP status of the final attempt. Callers passing a StringCallback are
    // unaffected — the status is simply discarded for them.
    template<typename DeferredSetupT, typename HttpMethodT, typename CallbackT = StringCallback>
    task_t createHttpRequestTask(
            const char *requestType, CallbackT replyCallback, DeferredSetupT deferredSetup,
            HttpMethodT httpMethod,
            std::vector<AuthStatus> allowedStatuses = {AuthStatus::AuthenticatedPaired},
            bool includeFingerprintHash = false, bool resilientTransferTimeouts = false,
            bool logReply = true, bool retryNoResponse = true);

    // Specialized methods for different HTTP methods
    task_t createGetRequestTask(StringCallback replyCallback, deferred_get_setup_t deferredSetup,
                                std::vector<AuthStatus> allowedStatuses = {
                                        AuthStatus::AuthenticatedPaired});
    /// Accepts a StringCallback or an HttpStatusCallback; see @ref createHttpRequestTask.
    /// Templated for the same reason createPatchRequestTask is: the capture-ingest callbacks need
    /// the HTTP status to recognise a 410, which SPEC-0007 makes terminal for a capture run.
    template<typename CallbackT = StringCallback>
    task_t createPostRequestTask(
            CallbackT replyCallback, deferred_post_setup_t deferredSetup,
            std::vector<AuthStatus> allowedStatuses = {AuthStatus::AuthenticatedPaired},
            bool includeFingerprintHash = false);
    task_t createPostMultipartRequestTask(StringCallback replyCallback,
                                          deferred_post_multipart_setup_t deferredSetup,
                                          std::vector<AuthStatus> allowedStatuses = {
                                                  AuthStatus::AuthenticatedPaired});
    /// Accepts a StringCallback or an HttpStatusCallback; see @ref createHttpRequestTask.
    template<typename CallbackT = StringCallback>
    task_t createPatchRequestTask(CallbackT replyCallback, deferred_patch_setup_t deferredSetup,
                                  std::vector<AuthStatus> allowedStatuses = {
                                          AuthStatus::AuthenticatedPaired});
    task_t createPatchMultipartRequestTask(
            StringCallback replyCallback, deferred_patch_multipart_setup_t deferredSetup,
            std::vector<AuthStatus> allowedStatuses = {AuthStatus::AuthenticatedPaired},
            bool includeFingerprintHash = false);
    task_t createDownloadFileTask(StringCallback replyCallback, std::string url,
                                  std::string filename, HttpHeaders extraHeaders,
                                  DownloadOptions options = {},
                                  NetTestAccess::DownloadTransport transport = {});
    task_t createDownloadBufferTask(VectorCallback replyCallback, std::string url,
                                    size_t reserveBufferSize, HttpHeaders extraHeaders);

    cpr::Header header() const;
    cpr::Header authHeader() const;
    cpr::SslOptions sslOptions() const;

    bool checkAllowedStatuses(const std::vector<AuthStatus> &allowedStatuses) const;

    bool isLeaderboardContextReady(LeaderboardScope scope, const MachineInfo &m) const;
    std::optional<Error> leaderboardRequestTerminalError() const;
    void requestTopScoresImpl(LeaderboardScope scope, LeaderboardPeriod period,
                              const std::string &since, LeaderboardVpinFilter vpinFilter,
                              LeaderboardHandleCallback callback, int deferAttempt);
    void processScoresAndPlayersProfiles(const nlohmann::json &val, GameSession &gameSession);
    /// Act on a publication from any subscribed channel; unknown channels are ignored.
    void handlePublication(const std::string &channel, const nlohmann::json &data);
    /// Hand an attract: or lobby: publication to the app, unparsed (SPEC-0034 REQ-1.1, REQ-1.3).
    void pushVenueMachineDocument(EventType type, const std::string &channel,
                                  std::size_t prefixLength, const nlohmann::json &data);
    /// The live machine's running game's session uuid, or empty. Takes m_gameSessionsMutex.
    std::string activeSessionUuid();
    /// Erases a finished game's session, keeping its uuid if it is the last game to finish. Call
    /// with m_gameSessionsMutex held.
    void eraseFinishedSession(std::map<int, GameSession>::iterator it);
    /// Whether a challenge reveal for @p sessionUuid may be raised: it is the last game this
    /// process finished, and no later game is running.
    bool isLastFinishedSession(const std::string &sessionUuid);
    /// Refetch the running game's session, so a claim that sent no refresh still reaches the app.
    void refetchActiveSession();
    /// (Re)arm the fallback refetch of the running game's session (SPEC-0034 REQ-9.1). It serves
    /// whichever game is running when it fires, so a reply for an older session can't steal it.
    void armSessionPlayersRefresh();

    /// Run @p task on the Centrifugo strand. Runs inline when the caller is already on it, so
    /// callers reached from a client callback keep their existing ordering.
    ///
    /// centrifugo::Transport holds its connection state, write buffer and websocket as plain
    /// members driven by the strand's own handlers (read loop, ping timer, flush), with no
    /// internal locking. Every call into the client therefore has to reach it through here.
    void onCentrifugoStrand(task_t task);

    bool isActiveCentrifugoClient(const centrifugo::Client *client) const;
    void pruneRetiredCentrifugoClients();
    void retireCentrifugoClient();
    void centrifugoSetup(bool fetchFreshToken = false);
    void centrifugoConnect();
    /// Tell the client which of the current token's channels to recover on a first connect, so
    /// the device gets the latest lobby and attract document. Runs on the Centrifugo strand.
    void applyFirstConnectRecoverChannels();
    void centrifugoDisconnect();
    /// Publish to the machine channel. @p what names the payload for the failure log.
    void publishToMachineChannel(std::string what, nlohmann::json payload, std::string channel);

    /// @return The Centrifugo JWT held in the cache, empty if none is ready yet.
    std::string cachedCentrifugoToken() const;
    /// Fetch a Centrifugo JWT and store it in the cache. Blocks; call only on the blocking
    /// executor, never on the Centrifugo strand.
    /// @p asOf: the token generation the fetch answers for; a newer one makes it write nothing.
    void fetchCentrifugoTokenNow(std::optional<std::uint64_t> asOf = std::nullopt);
    /// Ask for a cache refresh without blocking the caller. At most one fetch is in flight.
    void refreshCentrifugoToken();
    /// Arm the next refresh from the token's own expiry, staying ahead of the client's request.
    /// @p serverNow is the server's time (Unix seconds) from the fetch, or 0 to use the local
    /// clock.
    void scheduleCentrifugoTokenRefresh(const std::string &token, std::int64_t serverNow);
    /// The Centrifugo client reported an error; an expired token drops the cached one and fetches.
    void onCentrifugoError(const centrifugo::Error &error);

    /// Arm the idle disconnect for a Centrifugo connection that a heartbeat wake just opened.
    void startCentrifugoIdleTimer();
    /// Give the idle window a full extension, but only when it is already armed.
    void resetCentrifugoIdleTimerIfArmed();
    void stopCentrifugoIdleTimer();
    /// @p requestedAt: the token generation when the restart was asked for; a switch's token or a
    /// newer restart since then supersedes it.
    void setupAndConnectCentrifugo(bool fetchFreshToken = false,
                                   std::optional<std::uint64_t> requestedAt = std::nullopt);
    /// On the Centrifugo strand: builds and connects the client, unless @p gen is outdated.
    void connectCentrifugoFor(std::uint64_t gen);
    enum class RebuildStep { Connected, Superseded, RetryScheduled, Stopped };
    /// On the Centrifugo strand, after a rebuild's fetch: connects, or with no token arms a retry.
    RebuildStep finishCentrifugoRebuild(std::uint64_t gen);
    /// The retry timer's step: connects with a token fetched meanwhile, else rebuilds again.
    void retryCentrifugoRebuild(std::uint64_t gen);
    /// The next rebuild retry's delay, jittered; advances the backoff, which a connect resets.
    std::chrono::seconds nextCentrifugoRebuildRetryDelay();
    /// @p fetchFreshToken false keeps the cached token, which a switch has just seeded.
    void restartCentrifugo(bool fetchFreshToken = true);

    void clearPairedMachineContext();

    // VPIN table mappings and machine switch
    /// Reads the mappings unless disabled, suspended (and not @p resume) or already in flight.
    void fetchTableMappings(bool resume);
    /// A copy of the machine context, safe from any thread.
    MachineInfo machine() const;
    std::uint64_t machineGen() const;
    /// Sets which machine the device is on ("" for none): its uuid and channel, clearing the
    /// rest when it changes. @p authoritative (a switch, its resolution, an unpair) bumps the
    /// generation, making replies to earlier requests stale. Returns false only when
    /// @p expectedGen is stale and nothing was written.
    bool setMachineIdentity(const std::string &venueMachine, bool authoritative,
                            std::optional<std::uint64_t> expectedGen = std::nullopt);
    /// Applies @p fn (variant, venue, slug, title...) unless the identity changed since @p gen.
    bool refineMachine(std::uint64_t gen, const std::function<void(MachineInfo &)> &fn);
    /// Whether a scorbitron reply to a request made at @p gen, naming @p replyMachine, may write
    /// the pairing. Never while a switch holds the gate (news there only marks it dirty); never
    /// once an authoritative change has come after the request.
    bool acceptPairingReply(std::uint64_t gen, const std::string &replyMachine);
    task_t createTableMappingsTask();
    void armTableMappingsRefresh();
    MachineSwitch::Steps machineSwitchSteps();
    /// Runs @p post now, or holds it while a switch holds posts for sessions from @p sessionId on.
    void postOrHoldForSwitch(int sessionId, task_t post);
    /// Gives session @p sessionId the current machine context, unless it has one already.
    void stampSession(int sessionId);
    void holdSwitchGate(bool hold);
    /// A pairing signal while a switch holds the gate: marks it dirty. False if none is.
    bool foldIntoSwitch();
    bool switchGateHeld() const;
    /// MachineSwitch::Steps::resolve: resolveSwitchNow() on the Centrifugo strand.
    void resolveSwitch(const MachineSwitch::Outcome &outcome, const std::string &target,
                       const std::string &start, MachineSwitch::Resolved done);
    /// The one place a switch ends: if anything raced it (dirty) or its outcome is unknown, the
    /// server is asked where the device is (again, while news keeps arriving, up to a bound) and
    /// that answer is applied; then the final result is reported. @p askServer reports the
    /// server's venue machine ("" unpaired, nullopt unreachable).
    void
    resolveSwitchNow(const MachineSwitch::Outcome &outcome, const std::string &target,
                     const std::string &start,
                     std::function<void(std::function<void(std::optional<std::string>)>)> askServer,
                     MachineSwitch::Resolved done, int tries = 0);
    /// Puts the device on the server's answer: @p venueMachine ("" unpaired) or, if unknown,
    /// clears it and asks again. The machine and channel are in place on return.
    void applyServerPairing(const std::optional<std::string> &venueMachine);
    std::uint64_t lastGameDataSeq() const;
    /// The oldest submitGameData() sequence not yet applied; max() when none is pending.
    std::uint64_t oldestPendingGameData() const;
    void drainSessionPosts(MachineSwitch::Done done);
    task_t createSwitchReconcileTask(std::function<void(std::optional<std::string>)> done);
    task_t createSwitchMachineTask(const std::string &target,
                                   std::function<void(int, const std::string &)> reply);
    void postSwitchMachine(const std::string &target,
                           std::function<void(int, const std::string &)> reply);
    /// The lookup's POST of @p body, already checked; @p callback gets its mapped result.
    /// @p waitUntil: set by the first re-wait on the auth gate after a 401, and carried across the
    /// later ones, so none starts once it has passed (see the definition).
    task_t createTableMatchTask(
            std::string body, TableMatchCallback callback,
            std::optional<std::chrono::steady_clock::time_point> waitUntil = std::nullopt);
    void adoptSwitchedMachine(const std::string &target, const std::string &token,
                              MachineSwitch::Done done);
    void adoptSwitchedMachineNow(const std::string &target, const std::string &token,
                                 MachineSwitch::Done done);
    void emitPairingStatusEventIfChanged(bool isPaired);
    void onPaired();
    void onUnpaired();
    /// Enter AuthenticationFailed and stop work that a non-authenticating machine should not do.
    void onAuthenticationFailed();
    void startHeartbeat();
    void stopHeartbeat();
    /// AuthenticationFailed -> NotAuthenticated, so a retry is not turned away as already handled.
    bool rearmAuthAfterFailure();
    /// A key's hardware is busy: retry on the transient backoff (a first authentication waits as
    /// NotAuthenticated, a refresh keeps its session), escalating once if a first authentication
    /// stays deferred for KEY_DEFERRAL_ESCALATE_AFTER.
    void deferAuthentication(bool normalAuthentication);
    /// The signer returned no signature: defer if its hardware is busy, otherwise retry as a
    /// signer failure.
    void onEmptySignature(bool normalAuthentication);
    bool noteKeyResolutionDeferred(std::chrono::steady_clock::time_point now);
    void clearKeyResolutionDeferral();
    /**
     * What a request's 401 does: authenticate again from scratch, as at startup, unless an
     * authentication is already under way or has failed. Runs on the calling thread.
     */
    void reauthenticateAfterUnauthorized();
    /**
     * Schedule the next authentication attempt after one that did not succeed (SB-5165). Sets the
     * status @p kind calls for, picks the delay (the backoff, at least @p retryAfter, or the slow
     * re-check) and arms the AuthRetry timer. @p refresh says the attempt was a token refresh.
     * Does nothing once stopping.
     */
    void retryAuthenticationLater(AuthRetryKind kind, bool refresh,
                                  std::optional<std::chrono::seconds> retryAfter = std::nullopt,
                                  bool serverError = false);
    /// A uniform draw in [0, 1) for retry jitter (the test seam's, if one is set).
    double authRetryRandom() const;
    /// Arms the AuthRetry timer to run runAuthRetry(@p kind) after @p delay.
    void armAuthRetry(AuthRetryKind kind, std::chrono::seconds delay);
    /// The AuthRetry timer's body. Never blocks: a busy lock re-arms it shortly instead.
    void runAuthRetry(AuthRetryKind kind);

    std::optional<std::chrono::seconds> getTimeUntilTokenExpiration() const;

    /// @return The error to report for a request the gate will never let through.
    Error authGateError() const;
    /**
     * Hold a request until the authentication status lets it run.
     *
     * The request is not allowed to occupy a thread while it waits: a handful of requests
     * arriving before authentication settles would otherwise take every thread the SDK has and
     * leave nothing to finish authenticating with. @p resume runs on @p executor once the gate
     * opens; if it never does, @p callback is invoked with an error at the deadline, so a caller
     * always gets an answer.
     */
    void parkOnAuthGate(task_t resume, StringCallback callback,
                        std::vector<AuthStatus> allowedStatuses);
    /// Re-evaluate every parked request. Called on every authentication status change.
    void notifyAuthStatusChanged();
    /// Arm the deadline timer for the earliest waiter. Caller must hold m_authGateMutex.
    void armAuthGateTimer();

    /// Hand the pair code to everyone waiting for it, or fail those whose deadline has passed.
    void notifyShortCodeChanged();
    /// Arm the deadline timer for the earliest waiter. Caller must hold m_shortCodeMutex.
    void armPairCodeTimer();

    void createNfcNonces();
    void startNfcCheckTimer();
    void setNfcTag();
    void checkNfcBootReason();

    void requestCreditsStatusEvent();
    /// Request credits status from the app only when Centrifugo is connected and
    /// `m_machineChannel` is set (must match a server-side subscription from the JWT).
    void requestCreditsStatusIfReady();

    void requestFirmwaresList();

    // Diagnostic probe (SB-3363) — dispatched from the control_machine branch
    // of onPublication. handleDiagnosticProbe validates the payload, dedupes
    // duplicate trace_ids, and hands the publish + ack work off to the worker
    // strand via the two helpers below.
    void handleDiagnosticProbe(const nlohmann::json &payload);
    // deadline is the probe's budget, resolved to a monotonic instant at receipt and re-checked
    // when the worker actually runs each task -- the delay being guarded against is the queue.
    void publishDiagnosticPacket(const std::string &traceId, uint64_t sequence,
                                 const std::string &createdAt,
                                 std::optional<std::chrono::steady_clock::time_point> deadline);
    void postDiagnosticAck(const std::string &traceId, uint64_t sequence,
                           const std::string &createdAt,
                           std::optional<std::chrono::steady_clock::time_point> deadline);
    void handleDiagnosticCaptureStart(const nlohmann::json &payload);
    void handleDiagnosticCaptureStop(const nlohmann::json &payload);
    void handleHardwareProbe(const nlohmann::json &payload);
    /// Dispatches a publication on the device's control_scorbitron channel.
    void handleControlScorbitron(const nlohmann::json &message);
    /// Raises SupportLoggingChanged from an api `until` (Unix seconds, or null for off); a
    /// malformed value raises nothing. A config reply passes its request, and is dropped if a
    /// signal has come since, or a later request's state was raised; a signal passes nullopt.
    void pushSupportLogging(const nlohmann::json &until,
                            std::optional<ConfigRequest> request = std::nullopt);
    /// The part of pushSupportLogging under m_supportMutex; false if the state was dropped.
    bool raiseSupportLoggingLocked(const SupportLogging &state,
                                   std::optional<ConfigRequest> request);
    // Held from the staleness check until the event is queued, so a signal can't land in between.
    // Never log under it: a host's log callback may call back into the SDK.
    std::mutex m_supportMutex;
    std::atomic<std::uint64_t> m_supportSignals {0}; // valid signals; written under m_supportMutex
    std::uint64_t m_supportConfigRaised {0}; // sequence last raised from; under m_supportMutex
    std::atomic<std::uint64_t> m_configRequests {0};
    bool requestDiagnosticsUploadAt(std::chrono::steady_clock::time_point now);

    // probe_flash (SB-5764): the router, and the result POSTs it and the host make
    // Also carries Prepare step results, which share the resend queue and its timer
    struct PendingProbeFlashResult {
        std::string runId;
        std::string body;
        int failures {0};
        std::chrono::steady_clock::time_point due;
        HttpStatusCallback callback;
        const char *path {URL_DIAGNOSTICS_PROBE_FLASH_RESULT_PATH};
        /// Resent until then rather than for a fixed number of attempts, when set
        std::optional<std::chrono::steady_clock::time_point> giveUpAt {};
        bool prepareStep {false}; ///< For the logs: a Prepare step result, not a probe flash one
        // The last failed attempt's answer, given to the callback if the run expires while queued
        Error lastError {Error::Unknown};
        int lastStatus {0};
        std::string lastReply {};
    };
    /// Asks for this unit's pending Prepare run, if it declared steps.
    void requestPreparePending(bool startup);
    void onPreparePendingReply(Error error, int httpStatus, const std::string &body);
    /// The steady-clock time a step result for @p runId is resent until; nullopt if unknown.
    std::optional<std::chrono::steady_clock::time_point> prepareGiveUpAt(const std::string &runId);
    /// After the Scorbitron PATCH of a recheck: the release track check, answering @p report.
    void recheckTrackAfterPatch(bool patched, const std::string &reply, RecheckCallback report);
    /// A release track reply, checked and updated from as at start; @p report (if any) answered.
    void checkReleaseTrackReply(Error error, const std::string &reply,
                                const RecheckCallback &report);
    /// ReleaseComponentEvent for each key the host declared, from a release track just read.
    void raiseReleaseComponents(const nlohmann::json &track);
    /// The probes the API may send probe_flash for: the host's, plus NFC when the SDK runs it.
    std::vector<std::string> probeFlashProbes() const;
    void handleProbeFlash(const nlohmann::json &payload);
    /// A `competition.goal` from control_machine: parsed, then handed over or refused.
    void handleCompetitionGoal(const nlohmann::json &payload);
    /// A `competition.attempt_control` from control_machine: a release is handed over.
    void handleAttemptControl(const nlohmann::json &payload);
    /// A challenge reveal from control_machine: handed to the app unparsed, once per id.
    void handleChallengeReveal(const std::string &channel, const nlohmann::json &data);
    /// Asks the api for the open probe flash run a missed push left (after auth, on reconnect).
    void requestOpenProbeFlash(bool startup);
    /// A 200 is the probe_flash control message: its payload goes through handleProbeFlash.
    void onProbeFlashOpenReply(Error error, int httpStatus, const std::string &body);
    /// A run this process already holds, so a redelivery of it is ignored without a result.
    void markProbeFlashRunSeen(const std::string &runId);
    /// Marks seen the NFC run a restart will resume and those whose kept result is undelivered.
    void markKnownNfcRunsSeen();
    /// Queues @p result for @p runId and sends it, resending with backoff until a final answer.
    void sendProbeFlashResult(const std::string &runId, const nlohmann::json &result,
                              HttpStatusCallback callback);
    void resendDueProbeFlashResults(std::chrono::steady_clock::time_point now);
    void probeFlashResultAnswered(PendingProbeFlashResult pending, Error error, int httpStatus,
                                  const std::string &reply);
    /// Arms the retry timer for the earliest waiting result, under m_probeFlashMutex.
    void armProbeFlashResultRetryLocked();
    /// Gives every result still waiting for a retry its final callback; for shutdown.
    void finishPendingProbeFlashResults();

    // SB-5759: the SDK's own NFC tap pad flash
    /** Carries out an nfc run on this thread and submits its result. */
    void runNfcFlash(const nlohmann::json &request);
    /** Finishes a run a restart cut short; posted to the worker by setProbesManager. */
    void resumeNfcFlash();
    /**
     * Writes an nfc run's result down before submitting it, and drops it once the api has
     * settled it, so a restart before authentication resends it (SB-6130).
     */
    void submitNfcFlashResult(const std::string &runId, const nlohmann::json &result);
    /** Submits a written-down result, dropping its file once the api has settled it. */
    void sendKeptNfcFlashResult(const std::string &runId, const std::string &body);
    /** Resubmits results an earlier process wrote down but never delivered, except @p skipRunId. */
    void resendKeptNfcFlashResults(const std::string &skipRunId);
    /** Where kept NFC results are written: the user's state directory, or a test's. */
    nfc_flash::RecordStore nfcResultStore() const;
    /** Re-decides whether this process can flash the pad, and re-advertises if that changed. */
    void refreshNfcFlashable();
    /** No game running, and none for long enough. */
    bool nfcFlashIdle();
    /**
     * Runs @p body with a Flasher over this Net and the real pad, flagging the flash as running.
     * False, without running it, if another flash of the pad is running.
     */
    bool withNfcFlasher(const std::function<void(nfc_flash::Flasher &)> &body);
    /** Finds the pad again after a flash, which made the SDK forget it, and reports it. */
    void reattachNfc();
    /**
     * Runs @p work on the SDK's own NFC flash thread, not the worker pool: a flash may wait hours
     * for idle. False, without running it, while that thread is busy or the SDK is stopping.
     */
    bool runOnNfcThread(std::function<void()> work);
    void joinNfcThread();

protected:
    /** Starts an nfc run (@p request as runNfcFlash takes it) off the caller's thread. */
    virtual void startNfcFlash(nlohmann::json request);

    /// One POST of @p body to @p pathTemplate's endpoint for @p runId. Virtual so tests capture it.
    virtual void postProbeFlash(const char *pathTemplate, const std::string &runId,
                                std::string body, HttpStatusCallback callback);

    /// One GET of the unit's open, unstarted probe flash run, while paired; on the startup queue
    /// when @p startup, so after the scorbitron PATCH. Virtual so tests capture it.
    virtual void getProbeFlashOpen(HttpStatusCallback callback, bool startup);

    /// One GET of the unit's pending Prepare run, paired or not; on the startup queue when
    /// @p startup, so after the scorbitron PATCH. Virtual so tests capture it.
    virtual void getPreparePending(HttpStatusCallback callback, bool startup);

    /// The recheck's Scorbitron PATCH then, given whether it was sent, @p after. Virtual so tests
    /// capture it.
    virtual void
    sendScorbitronObjectThen(std::function<void(bool sent, const std::string &reply)> after);
    /// The release track GET, its reply checked as at start and reported to @p report. Virtual so
    /// tests capture it.
    virtual void requestReleaseTrackFor(std::string url, RecheckCallback report);

private:
    // Halves of the result POST, split so NetTestAccess can run them over a scripted transport.
    HttpStatusCallback hardwareProbeResultReply(const std::string &runId,
                                                HttpStatusCallback callback) const;
    deferred_post_setup_t hardwareProbeResultSetup(const std::string &runId,
                                                   std::string body) const;
    // The SDK's own NFC section of a hardware probe result. The setup reads the probe, so it
    // must run on the worker, never on the dispatcher.
    void postHardwareProbeSdkResult(const std::string &runId, bool forceReDetect);
    HttpStatusCallback hardwareProbeSdkResultReply(const std::string &runId) const;
    deferred_post_setup_t hardwareProbeSdkResultSetup(const std::string &runId,
                                                      bool forceReDetect) const;
    /**
     * POST a capture sample. @p runClosed is the run's shared closed-flag: a 410 from ingest sets
     * it, which is how the sampler learns the server has ended this run (SPEC-0007: 410 is
     * terminal). Passed per call rather than held as a member so it is scoped to its own run and
     * needs no synchronisation against a capture that has since been replaced.
     */
    void postWifiCaptureSample(const std::string &runId, const wifi::Sample &sample,
                               std::shared_ptr<std::atomic_bool> runClosed);
    void postWifiCaptureEvent(const std::string &runId, const wifi::Event &event,
                              std::shared_ptr<std::atomic_bool> runClosed);
    void recoverNetworkMonitorState();
    /// End the current capture without blocking: ownership moves out under the mutex, the worker
    /// does the joining. Safe from the Centrifugo dispatcher, which must never block.
    void retireNetworkMonitor(const std::string &reason);
    /**
     * Record that a REST call just succeeded, and what the server thinks the time is.
     *
     * Called from the single point in createHttpRequestTask() where a 2xx is recognised, so every
     * REST call feeds it without touching any call site. Feeds the rest443 and clock chips of
     * dependency_checks passively -- SPEC-0007 forbids fresh handshakes for those.
     */
    void noteRestSuccess(const cpr::Header &header);
    /// A REST attempt that got no HTTP response at all (status 0), at the noteRestSuccess() sites.
    void noteRestTransportFailure()
    {
        m_restTransportFailures.fetch_add(1, std::memory_order_relaxed);
    }
    /// Either of the above for a REST call made outside the shared helper; any other HTTP status
    /// is neither.
    void noteRestOutcome(const cpr::Response &r)
    {
        if ((r.status_code >= 200 && r.status_code < 300) || r.status_code == 304) {
            noteRestSuccess(r.header);
        } else if (r.status_code == 0) {
            noteRestTransportFailure();
        }
    }

    void checkSystemTimeAccuracy(int64_t timestamp) const;
    void updateDiscoveryDescription();

    // Make url() a variadic template that forwards all args to fmt::format
    template<typename... Args>
    cpr::Url url(std::string_view endpoint, Args &&...args) const
    {
        return urlFor(machine().machineUuid, endpoint, std::forward<Args>(args)...);
    }

    /// As url(), for @p machineUuid rather than the live machine: for a request whose readiness
    /// or reply was judged against a snapshot taken earlier.
    template<typename... Args>
    cpr::Url urlFor(const std::string &machineUuid, std::string_view endpoint, Args &&...args) const
    {
        const auto formattedEndpoint = fmt::format(fmt::runtime(endpoint),
                                                   fmt::arg(ARG_SCORBITRON_UUID, m_deviceInfo.uuid),
                                                   fmt::arg(ARG_MACHINE_UUID, machineUuid),
                                                   std::forward<Args>(args)...); // Pass extra args

        if (formattedEndpoint.starts_with("http://") || formattedEndpoint.starts_with("https://")) {
            return cpr::Url {formattedEndpoint};
        }

        const auto myurl = fmt::format("{}/{}", m_hostname, formattedEndpoint);
        return cpr::Url {myurl};
    }

private:
    bool validateDeviceInfo() const;
    KeyResolution resolveKeys(const std::string &serverTimestamp);
    /// When key resolution was first deferred in the current run of deferrals. Invariant: these
    /// two are only touched by the non-refresh authentication task, under m_authMutex.
    std::optional<std::chrono::steady_clock::time_point> m_keyDeferredSince;
    bool m_keyDeferralEscalated {false};
    bool reprovisionSoftKey(const std::string &serverTimestamp);
    /// Counts one authentication attempt answered by the api's own "Scorbitron does not exist".
    /// True once that has held for API_NOT_FOUND_ATTEMPTS attempts spanning API_NOT_FOUND_MIN_SPAN,
    /// so a replica, failover or restore that is briefly wrong costs no identity.
    bool noteApiNotFound(std::chrono::steady_clock::time_point now);
    /// Any other reply from the api ends the run of not-founds.
    void clearApiNotFound();
    // A device-requested diagnostics upload is accepted at most once per interval
    std::mutex m_diagRequestMutex;
    std::optional<std::chrono::steady_clock::time_point> m_lastDiagRequest;
    std::mutex m_apiNotFoundMutex;
    int m_apiNotFoundCount {0}; // guarded by m_apiNotFoundMutex
    std::optional<std::chrono::steady_clock::time_point> m_apiNotFoundSince; // likewise

    SignerCallback m_signer;
    /// From the resolver that made m_signer: whether an empty signature meant "busy". May be empty.
    std::function<bool()> m_signerBusy;
    std::vector<std::unique_ptr<IKeyResolver>> m_keyResolvers;
    std::shared_ptr<const HardwareKeyMarker> m_hardwareKeyMarker;
    /// m_signer's key lives in the tap pad's TPM. Touched only by the authentication task.
    bool m_keyIsHardware {false};

    /// A request waiting for the authentication status to allow it.
    struct AuthGateWaiter {
        task_t resume;
        StringCallback callback;
        std::vector<AuthStatus> allowedStatuses;
        std::chrono::steady_clock::time_point deadline;
        /// Strand the request came from, so it resumes where its ordering guarantees hold.
        boost::asio::any_io_executor executor;
    };

    /// A caller waiting for the pair code to arrive with the scorbitron reply.
    struct ShortCodeWaiter {
        StringCallback callback;
        std::chrono::steady_clock::time_point deadline;
        boost::asio::any_io_executor executor;
    };

    std::atomic<AuthStatus> m_status {AuthStatus::NotAuthenticated};
    std::mutex m_authGateMutex;
    std::vector<AuthGateWaiter> m_authGateWaiters;
    std::vector<ShortCodeWaiter> m_shortCodeWaiters; // guarded by m_shortCodeMutex
    mutable std::mutex m_authMutex;
    std::mutex m_gameSessionsMutex;
    std::mutex m_shortCodeMutex;
    mutable std::shared_mutex m_tokenMutex;
    std::atomic_bool m_isGameDataInQueue {false};
    std::atomic_bool m_stop {false};
    std::atomic_bool m_isRefreshingToken {false};
    // Seconds. Atomic: a token refresh and a 401-triggered authentication can step it at once.
    std::atomic<std::chrono::seconds::rep> m_authRetryBackoff;
    // onAuthenticationFailed() calls; observed by tests only
    std::atomic<int> m_authFailures {0};
    // Test seams; empty in production. Set only through NetTestAccess.
    NetTestAccess::AuthTransport m_authTransport;
    /// Set once checkSystemTimeAccuracy() has run, whatever it decided.
    mutable std::atomic_bool m_systemTimeChecked {false};
    NetTestAccess::AuthRetryTimer m_authRetryTimer;
    std::chrono::seconds m_scorbitronRetryBackoff;

    // The Centrifugo client asks for a JWT from its own strand, through a callback that has to
    // return synchronously. Fetching it there would stall the websocket, the ping timer and every
    // subscription for the length of an HTTP request, so the token is kept ready here instead and
    // refreshed ahead of when the client will ask.
    mutable std::mutex m_cfTokenMutex;
    std::string m_cfToken;
    std::atomic_bool m_cfTokenFetchInFlight {false};
    /// Bumped when a machine switch seeds m_cfToken, so an older fetch does not overwrite it.
    std::atomic<std::uint64_t> m_cfTokenGeneration {0};
    /// The delay the last Centrifugo token refresh was armed with; read by tests only.
    std::optional<std::chrono::seconds> m_cfTokenRefreshDelay;
    /// The next tokenless rebuild's retry delay before jitter, in seconds.
    std::atomic<std::chrono::seconds::rep> m_cfRebuildBackoff;
    /// The delay the last rebuild retry was armed with; read by tests only.
    std::optional<std::chrono::seconds> m_cfRebuildRetryDelay;

    std::string m_hostname;
    std::string m_cfHostname;
    std::string m_stoken;
    /// When m_stoken expires, on the monotonic clock, from the server-judged lifetime it had on
    /// arrival; empty when it was set without one. Guarded by m_tokenMutex.
    std::optional<std::chrono::steady_clock::time_point> m_tokenDeadline;
    std::chrono::system_clock::time_point m_tokenExpiration;
    std::string m_cachedShortCode; // As short code for the pairing is permanent, we can cache it
    mutable std::string m_cachedPairDeeplink;

    std::string m_releaseTrackUrl;

    std::string m_lastNfcBootReason;
    MachineFingerprint m_fingerprint;
    std::string m_fingerprintHash;

    DeviceInfo m_deviceInfo;
    MachineInfo m_machineInfo;
    std::map<int, GameSession> m_gameSessions; // key: session id
    // The last game to finish, for a challenge reveal that follows it: its id from the moment it
    // finishes, and its uuid once its session is erased. Guarded by m_gameSessionsMutex.
    int m_lastFinishedSessionId {-1};
    std::string m_lastFinishedSessionUuid;
    std::atomic<bool> m_isNfcCapable {false};
    // SDK-section posts queued by handleHardwareProbe(); observed by tests only
    std::atomic<int> m_hardwareProbeSdkPosts {0};

    std::vector<std::string> m_nonces;
    mutable std::mutex m_noncesMutex;

    const std::string m_bootId;
    mutable std::mutex m_scorbitronObjectMutex;
    nlohmann::json m_scorbitronObject;
    /// A field whose last update failed: its next report resends it once retryAt has passed.
    struct UnsentScorbitronField {
        std::chrono::steady_clock::time_point retryAt; // max() while its retry is in flight
        std::chrono::seconds backoff;
    };
    /// Keyed "key" or "probe_firmware/<probe>"; under the mutex.
    std::map<std::string, UnsentScorbitronField> m_unsentScorbitronFields;
    /// The active CPU map and DMD pattern, as the host last reported them (unknown until then);
    /// under the object's mutex.
    MappingHash m_cpuMapSha256;
    MappingHash m_dmdPatternSha256;

    // Diagnostic probe (SB-3363). m_diagProbeSequence is a per-process
    // counter for the JKEY_SCR_SEQUENCE field on outbound probe publications;
    // it is intentionally independent of GameSession::sessionCounter so a
    // diag_probe never perturbs game-session state. m_seenDiagTraceIds is a
    // bounded in-memory dedupe so a duplicate probe (Centrifugo history
    // replay after a restart, etc.) cannot double-publish.
    std::atomic<uint64_t> m_diagProbeSequence {0};
    RecentIds m_seenDiagTraceIds {10};
    mutable std::mutex m_seenDiagTraceIdsMutex;
    // Same bounded dedupe for firmware_probe run_ids.
    RecentIds m_seenHardwareProbeRunIds {10};
    std::mutex m_seenHardwareProbeRunIdsMutex;
    // Same bounded dedupe for probe_flash run_ids.
    RecentIds m_seenProbeFlashRunIds {10};
    std::mutex m_seenProbeFlashRunIdsMutex;
    // Same bounded dedupe for challenge reveal ids (a reconnect can replay one).
    RecentIds m_seenChallengeRevealIds {10};
    std::mutex m_seenChallengeRevealIdsMutex;
    // Every Prepare run handed to the host this process, never forgotten (runs are few), with the
    // steady-clock time its step results are resent until
    std::mutex m_prepareMutex;
    std::map<std::string, std::chrono::steady_clock::time_point> m_prepareRuns;
    /// Guards the two below. In memory only: a restart forgets a running flash.
    std::mutex m_probeFlashMutex;
    std::optional<std::string> m_probeFlashRunId; ///< The flash running on the unit, if any
    std::chrono::steady_clock::time_point m_probeFlashRunExpires;
    /// When the retry timer next fires; nullopt when no result is waiting.
    std::optional<std::chrono::steady_clock::time_point> m_probeFlashRetryAt;
    std::vector<PendingProbeFlashResult> m_probeFlashResults;
    /// Whether this process can flash the pad, which is when nfc is advertised (SB-5759)
    std::atomic<bool> m_nfcFlashable {false};
    /// Set while the SDK flashes the pad, which then reads as absent
    std::atomic<bool> m_nfcFlashRunning {false};
    /// The thread runOnNfcThread() uses, joined at shutdown
    std::mutex m_nfcThreadMutex;
    std::thread m_nfcThread;
    std::atomic<bool> m_nfcThreadDone {true};
    /// Rescans left to find the pad again after a flash
    std::atomic<int> m_nfcReattachLeft {0};
    /// The pad was flashed or rebooted: program its tag again once it is found
    std::atomic<bool> m_nfcRetag {false};
    /// Where kept NFC results live; empty for the user's state directory. Set only by tests.
    std::vector<std::filesystem::path> m_nfcStateDirs;
    /// Last game data from the host; with m_createdAt, how long the unit has been idle
    std::atomic<std::chrono::steady_clock::time_point> m_lastGameActivity {};
    const std::chrono::steady_clock::time_point m_createdAt {std::chrono::steady_clock::now()};
    /// Guards the pointer only. Never held across stop() or the destructor -- both join.
    std::mutex m_networkMonitorMutex;
    std::unique_ptr<wifi::NetworkMonitor> m_networkMonitor;
    bool m_networkMonitorStateRecovered {false};

    Updater m_updater;
    PlayerProfilesManager m_playersManager;
    PlayersChangedCallback m_playersChangedCallback;
    std::mutex m_playersChangedCallbackMutex;
    TokenRefreshedCallback m_tokenRefreshedCallback;
    std::mutex m_tokenRefreshedCallbackMutex;
    CompetitionGoalCallback m_competitionGoalCallback;
    std::mutex m_competitionGoalCallbackMutex;
    AttemptReleaseCallback m_attemptReleaseCallback;
    std::mutex m_attemptReleaseCallbackMutex;
    SessionPlayersCallback m_sessionPlayersCallback;
    std::mutex m_sessionPlayersCallbackMutex;
    /// Which session replies become SessionPlayersChanged events; thread-safe on its own.
    SessionPlayersTracker m_sessionPlayersTracker;
    /// The refresh timer is armed under it after checking m_stop, as the probe flash retry is
    std::mutex m_sessionRefreshMutex;
    RefreshGate m_sessionRefreshGate;

    std::shared_ptr<nfc::ProbesManager> m_probesManager;

    // -----------------------------------------------------------------------

    // This must be last element, as it has to be destroyed first, otherwise it will try to access
    // already destroyed member variables
    Worker m_worker;

    // Runs on m_worker's heartbeat strand, so it has to be created after m_worker and destroyed
    // before m_worker
    Heartbeat m_heartbeat;
    std::atomic_bool m_heartbeatOn {false}; // last call made to m_heartbeat was start()
    /// What the last startTokenRefreshTimer() armed, or nothing; written on the blocking executor.
    std::optional<std::chrono::seconds> m_tokenRefreshDelay;

    // Keeps config updates for one type in order across an auth-gate park, which would otherwise
    // let a later update overtake a parked one and re-assert state the caller already withdrew.
    // Dispatches through m_worker, so like m_heartbeat it is created after m_worker and destroyed
    // before it.
    SerialTaskQueue m_configUpdates {[this](task_t task) { m_worker.postQueue(std::move(task)); }};

    // Centrifugo client for real-time updates, it depends on m_worker's strand and has to be
    // created after m_worker and destroyed before m_worker
    std::unique_ptr<centrifugo::Client> m_centrifugo;
    struct RetiredCentrifugoClient {
        std::chrono::steady_clock::time_point retiredAt;
        std::unique_ptr<centrifugo::Client> client;
    };
    // Keep restarted clients alive for a short grace period so pending transport callbacks can
    // unwind safely without retaining every historical client for the rest of the process.
    std::deque<RetiredCentrifugoClient> m_retiredCentrifugoClients;
    // Mirrors the active client's state, published from the strand's own connection callbacks.
    // Lets work that only needs to decide whether publishing is worth preparing read the state
    // without touching the client off its strand.
    std::atomic<centrifugo::ConnectionState> m_cfState {centrifugo::ConnectionState::Disconnected};
    /// steady_clock seconds at the last REST 2xx; 0 means none has succeeded yet. Written from
    /// whichever worker thread ran the request, read from the capture sampler thread.
    std::atomic<int64_t> m_lastRestSuccessSteady {0};
    /// REST attempts with no HTTP response since the last 2xx/304 (sb_rest_transport_failures).
    std::atomic<uint32_t> m_restTransportFailures {0};
    /// Server time minus local time, in seconds, from the most recent REST response's Date header.
    std::atomic<int64_t> m_clockDeltaSeconds {0};
    std::atomic<bool> m_haveClockDelta {false};
    std::atomic_bool m_restartCentrifugoPending {false};
    // True only while a heartbeat-wake-opened connection is on its idle countdown. Gates the
    // activity reset so a connection we did not open never acquires an idle disconnect.
    std::atomic_bool m_isCentrifugoIdleTimerArmed {false};

    std::optional<bool> m_lastEmittedPairingState;

    /// The one machine context. Written only through setMachineIdentity() and refineMachine(),
    /// read through machine(), all under the mutex.
    mutable std::mutex m_machineMutex;
    /// Bumped by every authoritative identity change (a switch, the server's answer to one, an
    /// unpair); a reply to a request made before a bump is stale and writes nothing.
    std::uint64_t m_machineGen {0};
    TableMappingsStore m_tableMappings;
    /// Guards the three below and the store's suspension: a read's trigger and its completion.
    std::mutex m_tableMappingsFetchMutex;
    bool m_tableMappingsFetchInFlight {false};
    bool m_tableMappingsFetchAgain {false};
    bool m_tableMappingsResumeAgain {false};      ///< the queued re-read resumes reads
    NetTestAccess::VpinTransport m_vpinTransport; // test seam; empty in production
    /// Guards the two below: session posts held while a switch runs, released in order.
    mutable std::mutex m_switchGateMutex;
    bool m_switchGateHeld {false};
    int m_switchGateFromSession {0}; ///< sessions from this id on are held
    /// Pairing news (a signal, or a scorbitron reply naming another machine) that arrived while
    /// a switch held the gate. Signals carry no machine, so any is a reason to ask the server.
    std::atomic<std::uint64_t> m_switchDirty {0};
    std::atomic<int> m_scorbitronObjectSends {0}; ///< sendScorbitronObject() calls; tests only
    std::atomic<int> m_machineObjectRequests {0}; ///< requestMachineObject() calls; tests only
    std::atomic<int> m_creditsStatusRequests {0}; ///< requestCreditsStatusIfReady(); tests only
    /// submitGameData() posts by sequence, and those not yet applied; the drain waits for every
    /// one made before the gate closed.
    mutable std::mutex m_gameDataMutex;
    std::uint64_t m_gameDataSeq {0};
    std::set<std::uint64_t> m_gameDataPending;
    std::uint64_t m_switchGateGameData {0}; ///< m_gameDataSeq when the gate closed
    std::vector<task_t> m_switchHeldPosts;
    /// Fetch the next Centrifugo client's token (false: a switch seeded it); see restartCentrifugo.
    std::atomic_bool m_restartFetchFreshToken {true};
    std::atomic<std::uint64_t> m_restartRequestedAt {
            0}; ///< token generation of the pending restart
    /// Its steps only capture this; none runs before the worker starts.
    MachineSwitch m_machineSwitch {machineSwitchSteps()};

    std::shared_ptr<EventManager> m_eventManager;
};

/// The channels of a Centrifugo token to recover on a first connect: its lobby: and attract:
/// channels only.
std::vector<std::string> firstConnectRecoverChannels(const std::string &cfToken);

} // namespace detail
} // namespace scorbit

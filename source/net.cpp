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

#include "net.h"
#include "net_util.h"
#include "live_dmd.h"
#include "support_logging.h"
#include "nfc_flash.h"
#include "nfc_flash_pad.h"
#include "http_session_pool.h"
#include "soft_key_resolver.h"
#include "fmt_formatters.h"
#include <logger/logger.h>
#include "updater.h"
#include "safe_multipart.h"
#include "utils/machine_fingerprint.h"
#include "utils/date_time_parser.h"
#include "utils/jwt_parser.h"
#include "utils/archiver.h"
#include <diagnostics/lan_ip.h>
#include <utils/bytearray.h>
#include <scorbit_sdk/net_types.h>
#include <scorbit_sdk/version.h>
#include <nfc/probes_manager.h>
#include <cmrc/cmrc.hpp>
#include <fmt/format.h>
#include <fmt/chrono.h>
#include <openssl/sha.h>
#include <cpr/cpr.h>
#include <boost/algorithm/string/predicate.hpp>
#include <boost/asio/dispatch.hpp>
#include <boost/asio/post.hpp>
#include <boost/uuid.hpp>
#include <boost/filesystem.hpp>
#include <boost/url/url_view.hpp>
#include <boost/url/parse.hpp>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <stdexcept>
#include <ranges>
#include <fstream>
#include <optional>
#include <limits>
#include <set>
#include <utility>
#include <future>
#include <random>

CMRC_DECLARE(scorbit);

using namespace std;
using namespace std::chrono_literals;
using namespace std::chrono;
namespace fs = boost::filesystem;
using json = nlohmann::json;

namespace scorbit {
namespace detail {

constexpr auto SESSION_CSV_URL {"session_log/"};

/// Upper bound for an NFC tag URI. ProbeNFC::SetUri() writes the length as a uint8_t
/// (libs/nfc/include/nfc/Probe.h), so anything longer wraps and silently corrupts the tag.
constexpr std::size_t MAX_NFC_TAG_URI_LENGTH = 255;

constexpr auto NET_TIMEOUT = 14s;
/// Connect-phase limit for large uploads/downloads (TLS + TCP); separate from transfer duration.
constexpr auto NET_CONNECT_TIMEOUT = 60s;
/// No hard cap on total transfer time; stalled transfers abort via NET_TRANSFER_LOW_SPEED_*.
constexpr auto NET_TRANSFER_TOTAL_TIMEOUT = 0ms;
constexpr std::int32_t NET_TRANSFER_LOW_SPEED_BPS = 32;
constexpr auto NET_TRANSFER_LOW_SPEED_STALL_TIME = 120s;
constexpr auto NUM_RETRIES = 3;
/// SPEC-0031 REQ-8: the floor on how often the device re-reads its table mappings.
constexpr auto TABLE_MAPPINGS_REFRESH_INTERVAL = 15min;
/// SPEC-0009 REQ-4.2: how long a switch waits for the finished game's posts.
constexpr auto SWITCH_DRAIN_BOUND = 10s;
constexpr auto SWITCH_DRAIN_POLL = 20ms;
/// How many times a switch asks the server while pairing news keeps arriving during the question.
constexpr int SWITCH_RESOLVE_TRIES = 3;
/// Whether the SDK flashes its own NFC pad (SB-5759). With it off, NFC is never in
/// probe_flash_probes, so the API never sends an NFC probe_flash.
constexpr bool SDK_NFC_FLASH_ROUTINE = true;
/// A probe_flash deadline counts at most this far ahead, so a skewed clock can't hold the unit.
constexpr auto PROBE_FLASH_DEADLINE_HORIZON = 24h;
constexpr auto AUTH_RETRY_INITIAL_BACKOFF = 2s;
constexpr auto AUTH_RETRY_MAX_BACKOFF = 1min;
// A busy hardware key defers authentication indefinitely; this long into it, say so once.
constexpr auto KEY_DEFERRAL_ESCALATE_AFTER = 5min;
// A soft key is replaced only once the api's own not-found has persisted this long.
constexpr int API_NOT_FOUND_ATTEMPTS = 3;
constexpr auto API_NOT_FOUND_MIN_SPAN = 10min;
/// Backoff cap after a 429 or 5xx: a long outage settles to one attempt every few minutes per
/// device rather than one a minute, so the fleet does not pile onto a struggling server.
constexpr auto AUTH_RETRY_MAX_BACKOFF_SERVER_ERROR = 5min;
/// Each backoff delay is drawn uniformly from [delay * (1 - this), delay].
constexpr double AUTH_RETRY_JITTER = 0.5;
/// The slow re-check is drawn from [interval * (1 - this), interval].
constexpr double AUTH_RECHECK_JITTER = 0.2;
/// A Retry-After is honoured, then spread up to this fraction later.
constexpr double AUTH_RETRY_AFTER_JITTER = 0.25;
/// Re-check after rejected credentials or no usable key: slow, but a server-side fix or a key
/// that appears later still recovers the device without a restart (SB-5165).
constexpr auto AUTH_RECHECK_AFTER_REJECTION = 15min;
/// Cap on a token endpoint's Retry-After, so one bad header cannot park the device for days.
constexpr auto AUTH_RETRY_AFTER_MAX = 1h;
/// A retry that finds the authentication lock busy tries again after this long.
constexpr auto AUTH_RETRY_BUSY_DELAY = 2s;
/// A Centrifugo rebuild that got no token tries again on this backoff, jittered like the auth one.
constexpr auto CF_REBUILD_RETRY_INITIAL = 2s;
constexpr auto CF_REBUILD_RETRY_MAX = 1min;

constexpr auto SCORBITRON_RETRY_INITIAL_BACKOFF = 2s;
constexpr auto SCORBITRON_RETRY_MAX_BACKOFF = 1min;
/// A field whose update failed is resent no sooner than this, doubling per failure, so a periodic
/// re-report cannot turn an API that refuses or never answers into a request every period.
constexpr auto SCORBITRON_UPDATE_RETRY_INITIAL_BACKOFF = 30s;
constexpr auto SCORBITRON_UPDATE_RETRY_MAX_BACKOFF = 10min;

/// Calls @p f with each field of a Scorbitron update @p body, keyed as m_unsentScorbitronFields.
template<typename F>
void forEachScorbitronField(const nlohmann::json &body, F &&f)
{
    if (!body.is_object()) {
        return;
    }
    for (const auto &[key, value] : body.items()) {
        if (key == JKEY_SOBJ_PROBE_FIRMWARE && value.is_object()) {
            for (const auto &[probe, entry] : value.items()) {
                f(key + "/" + probe);
            }
        } else {
            f(key);
        }
    }
}

constexpr auto REFRESH_TOKEN_BEFORE_EXPIRY = 5min; // Refresh token when 5 minutes remain

constexpr size_t DIAG_MAX_LOGS = 5;
constexpr size_t DIAG_MAX_RECORDINGS = 2;
constexpr uintmax_t DIAG_MAX_LOG_SIZE = 10 * 1024 * 1024 + 100;       // 10 MB
constexpr uintmax_t DIAG_MAX_RECORDING_SIZE = 20 * 1024 * 1024 + 100; // 20 MB
constexpr size_t DIAG_MAX_LOG_STRING_SIZE = 10 * 1024 * 1024 + 100;   // 10 MB

constexpr auto GAME_DATA_UPDATE_INTERVAL = 2000ms;
constexpr auto SESSION_UPDATE_ADD_PLAYER_DEBOUNCE = 300ms;
constexpr auto SESSION_UPDATE_NO_UUID_RETRY = 1000ms;
// The API's session refresh pushes are best effort, so a running game's players are refetched at
// least this often (SPEC-0034 REQ-9.1 asks for 30 s at most)
constexpr auto SESSION_PLAYERS_REFRESH_INTERVAL = 25s;
constexpr auto TOP_SCORES_DEFER_RETRY = 1000ms;
constexpr int TOP_SCORES_DEFER_MAX_ATTEMPTS = 30;
constexpr auto CF_RETIRED_CLIENT_GRACE_PERIOD = 30s;
/// How long a wake-triggered Centrifugo connection is kept alive without a game or a command.
constexpr auto CF_IDLE_DISCONNECT_TIME = 5min;

constexpr auto NFC_CHECK_TIME = 2000ms;    // Check NFC nonces every 1000 milliseconds
constexpr auto NFC_BOOT_REASON_DELAY = 5s; // Check NFC boot reason every 5 seconds

constexpr auto MAX_BUFFER_DOWNLOAD_SIZE = 10 * 1024 * 1024; // 10 MB max size to download to memory
constexpr auto PICTURE_BUFFER_RESERVE = 300 * 1024;         // 300 KB reserve for picture download

constexpr auto MAX_SYSTEM_TIME_DRIFT_SECONDS = 20;
/// A server Date earlier than this (2026-02-03) is not trusted as a clock reading.
constexpr std::int64_t MIN_VIABLE_SERVER_TIME = 1770153380;

/// How long a request waits for the authentication status to allow it before giving up. Long
/// enough to ride out a slow start or a brief outage, bounded so a caller always gets an answer.
constexpr auto AUTH_GATE_TIMEOUT = 2min;

/// How long a pair-code request waits for the code to arrive with the scorbitron reply.
constexpr auto PAIR_CODE_TIMEOUT = 2min;

auto noop_task = []() { };

/// When to refresh a token with @p left before it expires, or nothing for one already expired or
/// unreadable. A token that lives no longer than the refresh margin is refreshed halfway through,
/// not never, so the session cannot simply run out with nothing armed to renew it.
static std::optional<std::chrono::seconds>
tokenRefreshDelay(std::optional<std::chrono::seconds> left)
{
    if (!left || *left <= 0s) {
        return std::nullopt;
    }
    if (*left > REFRESH_TOKEN_BEFORE_EXPIRY) {
        return *left - REFRESH_TOKEN_BEFORE_EXPIRY;
    }
    return std::max<std::chrono::seconds>(*left / 2, AUTH_RETRY_INITIAL_BACKOFF);
}

/// True when @p CallbackT wants the HTTP status alongside the reply (@ref HttpStatusCallback),
/// false for a plain @ref StringCallback.
template<typename CallbackT>
inline constexpr bool wantsHttpStatus =
        std::is_invocable_v<const CallbackT &, Error, int, const std::string &>;

/// True when @p callback can be empty and is. A std::function can be; a bare lambda cannot, and is
/// always safe to call.
template<typename CallbackT>
bool isUnset(const CallbackT &callback)
{
    if constexpr (requires { static_cast<bool>(callback); }) {
        return !callback;
    } else {
        return false;
    }
}

/// Invokes a reply callback, passing the HTTP status only to callbacks that take one. This is what
/// lets a status-carrying callback share createHttpRequestTask with every StringCallback caller.
template<typename CallbackT>
void invokeReply(const CallbackT &callback, Error error, std::string reply, int httpStatus)
{
    if (isUnset(callback)) {
        return;
    }
    if constexpr (wantsHttpStatus<CallbackT>) {
        callback(error, httpStatus, reply);
    } else {
        callback(error, std::move(reply));
    }
}

/// Adapts a reply callback to the StringCallback that the auth gate parks. A status-carrying
/// callback is reported a status of 0: a request parked on the gate never produced an HTTP
/// response.
template<typename CallbackT>
StringCallback asStringCallback(CallbackT callback)
{
    if constexpr (wantsHttpStatus<CallbackT>) {
        if (isUnset(callback)) {
            return {};
        }
        return [cb = std::move(callback)](Error error, const std::string &reply) {
            cb(error, 0, reply);
        };
    } else {
        return callback;
    }
}

std::optional<std::string_view> leaderboardPeriodParam(LeaderboardPeriod period)
{
    switch (period) {
    case LeaderboardPeriod::AllTime:
        return std::string_view {};
    case LeaderboardPeriod::Days14:
        return "14d";
    case LeaderboardPeriod::Days30:
        return "30d";
    case LeaderboardPeriod::Days90:
        return "90d";
    case LeaderboardPeriod::Days180:
        return "180d";
    case LeaderboardPeriod::Days365:
        return "365d";
    }

    return std::nullopt;
}

std::string elideUrl(const std::string &url, size_t keep = 20)
{
    if (url.size() <= keep * 2 + 3) {
        return url;
    }
    return url.substr(0, keep) + "..." + url.substr(url.size() - keep);
}

std::string buildConfigUpdatePayload(const std::string &type, const std::string &version,
                                     bool installed, const std::optional<std::string> &log)
{
    // `version` is serialised as a JSON string in every case, so a blank one goes out verbatim as
    // "version": "" — that is how a caller withdraws a previous report. Nothing here inspects
    // `type`: any type the API understands passes through unchanged.
    json j {
            {JKEY_SCFG_VERSION, version},
            {JKEY_SCFG_TYPE, type},
            {JKEY_SCFG_INSTALLED, installed},
    };
    if (log) {
        j[JKEY_SCFG_LOG] = *log;
    }
    return j.dump();
}

cpr::Multipart buildDiagnosticsMultipart(const std::string &archivePath,
                                         const std::optional<std::uint64_t> &requestGeneration)
{
    // Streamed from disk by CPR; the whole archive is never loaded into memory.
    cpr::Multipart parts {
            {MPART_DIAG_FILE, cpr::Files {cpr::File {archivePath, "diagnostics.tar.gz"}}},
    };

    // Only sent when the caller supplied one. An absent field means "this upload does not answer
    // a specific request"; the SDK never invents a value.
    if (requestGeneration) {
        parts.parts.emplace_back(MPART_DIAG_REQUEST_GENERATION, std::to_string(*requestGeneration));
    }

    return parts;
}

string getSignature(const SignerCallback &signer, const std::string &uuid,
                    const std::string &timestamp)
{
    utils::ByteArray message(removeSymbols(uuid, "-{}"));
    utils::ByteArray timestampBytes(timestamp.cbegin(), timestamp.cend());
    message.insert(message.end(), timestampBytes.cbegin(), timestampBytes.cend());

    Digest digest;
    SHA256(message.data(), message.size(), digest.data());

    Signature signature = signer(digest);
    if (signature.empty()) {
        ERR("Can't sign message, signer callback returned error");
        return string {};
    }

    return utils::ByteArray(signature).hex();
}

/// @p serverNow, when given, receives the reply's Date as Unix seconds, or 0 if it has none.
/// @p onResponse, when given, sees the raw response first (connectivity accounting).
std::string getJwtToken(const std::string &url, const std::string &authToken,
                        const cpr::SslOptions &&sslOptions, std::int64_t *serverNow = nullptr,
                        const std::function<void(const cpr::Response &)> &onResponse = {})
{
    INF("API-CF getting JWT token from: {}", url);

    // Note: This is synchronous as required by centrifugo library callback.
    // Goes through the pool so it resumes the connection the authentication POST just opened to
    // this origin. A bare cpr::Get here paid a full handshake instead, and on a single-core board
    // that burn (~1s at half the core) is long enough to starve the host's audio thread.
    const auto r = HttpSessionPool::instance().Get(
            cpr::Url {url}, cpr::Header {{HDR_KEY_AUTHORIZATION, HDR_VAL_BEARER + authToken}},
            cpr::Timeout {NET_TIMEOUT}, sslOptions);
    if (onResponse) {
        onResponse(r);
    }

    if (r.status_code != 200) {
        ERR("API-CF failed to get JWT token: HTTP {} - {}", r.status_code, r.error.message);
        return {};
    }
    if (serverNow) {
        const auto date = r.header.find(HDR_KEY_DATE);
        *serverNow = date != r.header.end()
                           ? std::max<std::int64_t>(0, parseHttpDateToUnixTimestamp(date->second))
                           : 0;
    }

    try {
        const auto json = json::parse(r.text);
        if (const auto it = json.find(JKEY_CF_TOKEN); it != json.end() && it->is_string()) {
            const auto token = it->get<std::string>();
            INF("API-CF received JWT token successfully");
            return token;
        }
        ERR("API-CF JWT token not found in response");
    } catch (const std::exception &e) {
        ERR("API-CF failed to parse JWT token response: {}", e.what());
    }

    return {};
}

/// The delay a Retry-After header asks for, in delta-seconds or HTTP-date form (RFC 9110
/// §10.2.3). Empty when the header is absent or unreadable.
static std::optional<seconds> retryAfterDelay(const cpr::Header &header)
{
    const auto it = header.find(HDR_KEY_RETRY_AFTER);
    if (it == header.end() || it->second.empty()) {
        return std::nullopt;
    }

    const auto &value = it->second;
    if (std::ranges::all_of(value, [](unsigned char c) { return std::isdigit(c) != 0; })) {
        // Saturates at the cap rather than overflowing, so any length of digits is accepted.
        const auto max = seconds {AUTH_RETRY_AFTER_MAX}.count();
        seconds::rep delta = 0;
        for (const unsigned char c : value) {
            delta = std::min<seconds::rep>(delta * 10 + (c - '0'), max);
        }
        return seconds {delta};
    }

    const auto retryAt = parseHttpDateToUnixTimestamp(value);
    if (retryAt <= 0) {
        return std::nullopt;
    }

    // Measured against the server's clock when it sent one, so a wrong device clock cannot skew it.
    auto now = duration_cast<seconds>(system_clock::now().time_since_epoch()).count();
    if (const auto date = header.find(HDR_KEY_DATE); date != header.end()) {
        if (const auto serverNow = parseHttpDateToUnixTimestamp(date->second); serverNow > 0) {
            now = serverNow;
        }
    }
    return seconds {std::max<int64_t>(retryAt - now, 0)};
}

// --------------------------------------------------------------------------------

Net::Net(DeviceInfo deviceInfo, std::vector<std::unique_ptr<IKeyResolver>> resolvers,
         std::shared_ptr<const HardwareKeyMarker> hardwareKeyMarker)
    : m_keyResolvers(std::move(resolvers))
    , m_hardwareKeyMarker(std::move(hardwareKeyMarker))
    , m_authRetryBackoff(seconds {AUTH_RETRY_INITIAL_BACKOFF}.count())
    , m_scorbitronRetryBackoff(SCORBITRON_RETRY_INITIAL_BACKOFF)
    , m_cfRebuildBackoff(CF_REBUILD_RETRY_INITIAL.count())
    , m_deviceInfo(std::move(deviceInfo))
    , m_bootId(detail::generateBootId())
    , m_updater(*this, m_deviceInfo.usesEncryptedKey(), m_deviceInfo.scorbitdVersion,
                m_deviceInfo.scorbitdPlatformId)
    , m_worker(m_deviceInfo.threadsNice, m_deviceInfo.workerThreadCount)
    , m_heartbeat(
              m_worker.heartbeatStrand(), m_deviceInfo.heartbeatHost, m_deviceInfo.heartbeatPort,
              [this] { onHeartbeatWake(); }, defaultHeartbeatHost(m_deviceInfo.hostname))
    , m_eventManager(std::make_shared<EventManager>(m_worker.eventsStrand(),
                                                    std::move(m_deviceInfo.m_eventCallback)))
{
    setHostname(m_deviceInfo.hostname, m_deviceInfo.cfHostname);

    if (!validateDeviceInfo()) {
        return;
    }

    // Collect fingerprints once for use in provisioning and authentication
    m_fingerprint = collectFingerprints(m_deviceInfo.extraFingerprint);
    m_fingerprintHash = m_fingerprint.computeHash();
    INF("API fingerprint hash: {}", m_fingerprintHash);

    initScorbitronObject();
    centrifugoSetup();
    m_worker.start();
}

bool Net::validateDeviceInfo() const
{
    if (m_deviceInfo.provider.empty()) {
        ERR("Provider is not set");
        return false;
    }

    if (!isScorbitronClass(m_deviceInfo.provider)) {
        if (m_deviceInfo.machineId == 0) {
            ERR("Machine ID not set");
            return false;
        }
    }

    return true;
}

KeyResolution Net::resolveKeys(const std::string &serverTimestamp)
{
    // Provide the normalized hostname to resolvers so provisioning can use it directly
    m_deviceInfo.hostname = m_hostname;

    for (auto &resolver : m_keyResolvers) {
        if (resolver->tryResolve(m_deviceInfo, serverTimestamp)) {
            // Validated before anything is committed, so a missing or bad uuid leaves no signer
            // behind and the resolvers in place for the re-check.
            const auto uuid = parseUuid(m_deviceInfo.uuid);
            if (uuid.empty()) {
                ERR("Key resolver set invalid UUID: '{}'", m_deviceInfo.uuid);
                continue;
            }
            m_deviceInfo.uuid = uuid;

            m_signer = resolver->createSigner();
            m_signerBusy = resolver->createBusyCheck();
            m_keyIsHardware = resolver->isHardwareKey();
            m_keyResolvers.clear();

            clearKeyResolutionDeferral();
            INF("Key resolution succeeded, serial: {}, uuid: {}", m_deviceInfo.serialNumber,
                m_deviceInfo.uuid);
            return KeyResolution::Resolved;
        }
        // Product decision: a busy hardware key (the TPM's tap pad held by another process) defers
        // authentication for as long as it stays busy and NEVER falls through to a weaker key, e.g.
        // provisioning a soft key, which would change the device's identity for good. A long
        // deferral is escalated once instead (deferAuthentication()). README-tappad-lock.md.
        // Likewise a hardware key that is absent while its marker says the device uses one
        // (SB-6133).
        if (resolver->shouldRetryLater()) {
            WRN("Key resolution deferred: a hardware key is busy or absent, will retry");
            return KeyResolution::Deferred;
        }
    }

    // Resolvers are kept, so the slow re-check can pick up a key that appears later (SB-5165).
    ERR("No authentication resolver succeeded");
    return KeyResolution::Failed;
}

void Net::onEmptySignature(bool normalAuthentication)
{
    if (m_signerBusy && m_signerBusy()) {
        // Busy, not broken: the same decision as a busy key at resolution (see resolveKeys()).
        WRN("Can't sign: TPM tap pad busy, will retry");
        deferAuthentication(normalAuthentication);
        return;
    }
    // The signer gives up after a bounded time (SPEC-0006), so try again later: a TPM
    // that reappears must bring the device back without a restart (SB-4407).
    ERR("Can't authenticate, signature is empty");
    retryAuthenticationLater(AuthRetryKind::SignerFailure, !normalAuthentication);
}

void Net::deferAuthentication(bool normalAuthentication)
{
    if (m_stop) {
        return;
    }
    // A busy key is transient: a first authentication waits as NotAuthenticated, a refresh keeps
    // its session. Only a first authentication counts towards the one-time escalation.
    if (normalAuthentication) {
        noteKeyResolutionDeferred(std::chrono::steady_clock::now());
    }
    retryAuthenticationLater(AuthRetryKind::Transient, !normalAuthentication);
}

bool Net::noteKeyResolutionDeferred(std::chrono::steady_clock::time_point now)
{
    if (!m_keyDeferredSince) {
        m_keyDeferredSince = now;
    }
    if (m_keyDeferralEscalated || now - *m_keyDeferredSince < KEY_DEFERRAL_ESCALATE_AFTER) {
        return false;
    }
    m_keyDeferralEscalated = true;
    // Logged once per run of deferrals. The SDK has no error-reporting channel beyond its log
    // (the host's logger callback), so this ERR is the escalation.
    ERR("TPM tap pad busy for over {} min; authentication deferred",
        std::chrono::duration_cast<std::chrono::minutes>(KEY_DEFERRAL_ESCALATE_AFTER).count());
    return true;
}

void Net::clearKeyResolutionDeferral()
{
    m_keyDeferredSince.reset();
    m_keyDeferralEscalated = false;
}

bool Net::noteApiNotFound(std::chrono::steady_clock::time_point now)
{
    std::scoped_lock lock(m_apiNotFoundMutex);
    if (!m_apiNotFoundSince) {
        m_apiNotFoundSince = now;
    }
    ++m_apiNotFoundCount;
    const auto persisted = m_apiNotFoundCount >= API_NOT_FOUND_ATTEMPTS
                        && now - *m_apiNotFoundSince >= API_NOT_FOUND_MIN_SPAN;
    if (!persisted) {
        WRN("API reports this Scorbitron does not exist ({} of {} attempts); keeping the key",
            m_apiNotFoundCount, API_NOT_FOUND_ATTEMPTS);
    }
    return persisted;
}

void Net::clearApiNotFound()
{
    std::scoped_lock lock(m_apiNotFoundMutex);
    m_apiNotFoundCount = 0;
    m_apiNotFoundSince.reset();
}

bool Net::reprovisionSoftKey(const std::string &serverTimestamp)
{
    if (!m_deviceInfo.hasSoftKeyProvisioning()) {
        return false;
    }
    // SB-6133: a soft key would replace the hardware identity for good.
    if (m_keyIsHardware || (m_hardwareKeyMarker && m_hardwareKeyMarker->load())) {
        ERR("Scorbitron not found in API, but its key is a hardware key; not re-provisioning a "
            "soft key");
        return false;
    }

    INF("Scorbitron not found in API, clearing stale key and re-provisioning...");

    // From here the signer and the saved key go away. Any exit before a replacement signer is
    // committed -- a failure or a throw from a callback -- must leave a soft-key resolver for the
    // next attempt to provision with; otherwise the device has no key until restarted.
    struct RestoreResolverUnlessCommitted {
        Net &net;
        bool committed = false;
        ~RestoreResolverUnlessCommitted()
        {
            if (!committed) {
                net.m_keyResolvers.clear();
                net.m_keyResolvers.push_back(
                        std::make_unique<SoftKeyResolver>(net.m_hardwareKeyMarker));
            }
        }
    } guard {*this};

    m_signer = {};

    // Clear the stale saved key so the next load returns empty
    m_deviceInfo.saveKeyCallback("");

    m_deviceInfo.hostname = m_hostname;

    SoftKeyResolver resolver {m_hardwareKeyMarker};
    if (!resolver.tryResolve(m_deviceInfo, serverTimestamp)) {
        ERR("Re-provisioning failed");
        return false;
    }

    const auto uuid = parseUuid(m_deviceInfo.uuid);
    if (uuid.empty()) {
        ERR("Re-provisioned key resolver set invalid UUID: '{}'", m_deviceInfo.uuid);
        return false;
    }
    m_deviceInfo.uuid = uuid;

    m_signer = resolver.createSigner();
    m_signerBusy = {};
    m_keyIsHardware = false;
    guard.committed = true;

    INF("Re-provisioning succeeded, new uuid={}", m_deviceInfo.uuid);
    return true;
}

Net::~Net()
{
    // Set m_stop FIRST: onPublication() gates on it, so this stops a diag_capture_start from
    // creating a monitor after the retire below has already run. Exchanged into a local to keep
    // the once-only semantics the block below relies on.
    const bool alreadyStopping = m_stop.exchange(true);
    {
        // The probe flash retry is armed under this lock after checking m_stop, so once it is
        // taken here no arm can land after the worker cancels its timers below.
        std::lock_guard<std::mutex> lock(m_probeFlashMutex);
    }
    {
        // Likewise for the session players refresh
        std::lock_guard<std::mutex> lock(m_sessionRefreshMutex);
    }
    {
        // Likewise for the build identity retry
        std::lock_guard<std::mutex> lock(m_scorbitronObjectMutex);
    }
    // With m_stop set an NFC flash winds down at its next wait; its last posts need the worker.
    joinNfcThread();

    // m_worker.stop() below drains the posted teardown, so the join still happens in this dtor.
    retireNetworkMonitor("shutdown");

    if (!alreadyStopping) {
        stopHeartbeat();
        stopCentrifugoIdleTimer();
        stopTokenRefreshTimer();
        m_eventManager->stop();
        notifyAuthStatusChanged();
        notifyShortCodeChanged();
    }

    // Disconnect centrifugo on its strand to stop new I/O but do NOT destroy it here.
    // Transport must stay alive so pending async handlers (async_close, timer cancels,
    // async_read completion) don't access freed memory.
    if (m_worker.isRunning()) {
        auto done = std::make_shared<std::promise<void>>();
        auto wait = done->get_future();
        onCentrifugoStrand([this, done]() {
            if (m_centrifugo) {
                m_centrifugo->disconnect();
            }
            done->set_value();
        });
        wait.wait();
    }

    // Drains all queued handlers while Transport is still alive.
    m_worker.stop();

    // A request that parked on the auth gate after the wake-up above is still here. Its strand
    // executor must go while the worker's io_context lives: m_authGateWaiters is declared before
    // m_worker, so member destruction would free it after the context, which crashed.
    {
        std::scoped_lock lock(m_authGateMutex);
        m_authGateWaiters.clear();
    }

    // A probe flash result still waiting for its retry gets a final answer, so its host can keep
    // it for replay instead of losing it with this object.
    finishPendingProbeFlashResults();

    // After worker stops, io_context is idle and all threads joined.
    // m_centrifugo is destroyed safely by member destruction order.
}

AuthStatus Net::status() const
{
    return m_status;
}

namespace {
/// Seconds from a steady_clock stamp in seconds to now; -1 for 0, which means never.
int64_t secondsSinceSteady(int64_t stamp)
{
    if (stamp <= 0) {
        return -1;
    }
    const auto now = std::chrono::duration_cast<std::chrono::seconds>(
                             std::chrono::steady_clock::now().time_since_epoch())
                             .count();
    return std::max<int64_t>(0, now - stamp);
}
} // namespace

bool Net::realtimeConnected() const
{
    return m_cfState.load(std::memory_order_relaxed) == centrifugo::ConnectionState::Connected;
}

int64_t Net::secondsSinceRestSuccess() const
{
    return secondsSinceSteady(m_lastRestSuccessSteady.load(std::memory_order_relaxed));
}

uint32_t Net::restTransportFailures() const
{
    return m_restTransportFailures.load(std::memory_order_relaxed);
}

int64_t Net::secondsSinceHeartbeatReply() const
{
    return secondsSinceSteady(m_heartbeat.lastReplySteadySeconds());
}

const string &Net::hostname() const
{
    return m_hostname;
}

const string &Net::cfHostname() const
{
    return m_cfHostname;
}

void Net::setHostname(std::string hostname, std::string cfHostname)
{
    if (hostname == PRODUCTION_LABEL || hostname.empty()) {
        hostname = PRODUCTION_HOSTNAME;
        if (cfHostname.empty()) {
            cfHostname = PRODUCTION_CENTRIFUGO;
        }
    } else if (hostname == STAGING_LABEL) {
        hostname = STAGING_HOSTNAME;
        if (cfHostname.empty()) {
            cfHostname = STAGING_CENTRIFUGO;
        }
    } else if (cfHostname.empty()) {
        // Default centrifugo URL if not specified
        cfHostname = hostname;
    }

    {
        const auto host = exctractHostAndPort(hostname);
        m_hostname = fmt::format("{}://{}:{}", host.protocol, host.hostname, host.port);
    }

    {
        auto host = exctractHostAndPort(cfHostname);
        if (cfHostname == hostname) {
            if (host.protocol == PROTO_HTTPS) {
                host.protocol = PROTO_WSS;
            } else if (host.protocol == PROTO_HTTP) {
                host.protocol = PROTO_WS;
            }
        }
        m_cfHostname = fmt::format("{}://{}:{}", host.protocol, host.hostname, host.port);
    }
}

bool Net::isAuthenticated() const
{
    return m_status == AuthStatus::AuthenticatedPaired
        || m_status == AuthStatus::AuthenticatedUnpaired;
}

void Net::authenticate()
{
    INF("API post authentication");
    m_worker.post(createAuthenticateTask());
}

void Net::updateConfig(const std::string &type, const std::string &version, bool installed,
                       std::optional<string> log, HttpStatusCallback callback)
{
    INF("API post queue installed, type: {}, version: {}", type, version);
    // Serialised per type rather than posted straight to the queue: see SerialTaskQueue. Two
    // updates for one type must reach the API in the order the caller made them, and posting both
    // to the same strand does not guarantee that once the auth gate parks one of them.
    m_configUpdates.submit(type, updateConfigTask(type, version, std::move(installed),
                                                  std::move(log), std::move(callback)));
}

void Net::sessionCreate(const GameData &data, GameStartOrigin origin,
                        SessionCreatedCallback onCreated)
{
    {
        std::scoped_lock lock(m_gameSessionsMutex);
        auto &session = m_gameSessions[data.id];
        session.gameData = data;
        session.history.push_back(data);
    }

    // The game session owns the Centrifugo connection from here on, so a wake-armed idle
    // disconnect must not fire mid-game
    stopCentrifugoIdleTimer();

    INF("API post create session, id: {}", data.id);
    postOrHoldForSwitch(data.id, [this, task = createSessionCreateTask(
                                                data.id, origin, std::move(onCreated))]() mutable {
        m_worker.postSessionQueue(std::move(task));
    });
}

void Net::submitGameData(const GameData &data, SessionFlags flags)
{
    // Queue in worker, so that it will not block the caller while waiting for lock
    // Counted so a machine switch can wait for the finished game's last data (see drain).
    std::uint64_t seq = 0;
    {
        std::scoped_lock lock(m_gameDataMutex);
        seq = ++m_gameDataSeq;
        m_gameDataPending.insert(seq);
    }
    m_worker.post([this, data, flags, seq]() {
        struct Applied {
            Net &net;
            std::uint64_t seq;
            ~Applied()
            {
                std::scoped_lock lock(net.m_gameDataMutex);
                net.m_gameDataPending.erase(seq);
            }
        } applied {*this, seq};
        applyGameData(data, flags);
    });
}

void Net::applyGameData(const GameData &data, SessionFlags flags)
{
    m_lastGameActivity = std::chrono::steady_clock::now();
    int sessionCounterAfterUpdate = 0;
    {
        std::scoped_lock lock(m_gameSessionsMutex);
        // Only sessionCreate() makes a session. Inserting here would make one no create request
        // exists for, whose update then waits forever for a UUID (SB-5673).
        const auto it = m_gameSessions.find(data.id);
        if (it == m_gameSessions.end()) {
            WRN("API ignoring game data for unknown session id: {}", data.id);
            return;
        }
        auto &session = it->second;
        session.gameData = data;
        session.history.push_back(data);
        sessionCounterAfterUpdate = session.sessionCounter;
        if (!data.isGameActive && data.id >= m_lastFinishedSessionId) {
            m_lastFinishedSessionId = data.id;
        }
    }

    const auto sessionId = data.id;

    // If this is first data submission or it's finished send data right away
    if (!data.isGameActive || sessionCounterAfterUpdate == 1) {
        sendLatestGameData(sessionId);
    }

    if (flags) {
        sessionUpdate(sessionId, flags);
    }
}

void Net::getConfig()
{
    m_worker.post(createGetConfigTask());
}

void Net::pushSupportLogging(const json &until, std::optional<ConfigRequest> request)
{
    using namespace std::chrono;
    const auto nowS = duration_cast<seconds>(system_clock::now().time_since_epoch()).count();
    const auto state = parseSupportLogging(until, nowS);
    if (!state) {
        WRN("API support logging: until is neither a time nor null: {}", until.dump());
        return;
    }
    const bool raised = [&] {
        std::scoped_lock lock(m_supportMutex);
        return raiseSupportLoggingLocked(*state, request);
    }();
    if (raised) {
        INF("API support logging {}, until {}", state->enabled ? "on" : "off", state->until);
    } else {
        INF("API get config: support logging superseded by newer state, ignored");
    }
}

bool Net::raiseSupportLoggingLocked(const SupportLogging &state,
                                    std::optional<ConfigRequest> request)
{
    if (!request) {
        ++m_supportSignals;
    } else if (request->supportSignals != m_supportSignals.load()
               || request->sequence < m_supportConfigRaised) {
        return false;
    } else {
        m_supportConfigRaised = request->sequence;
    }
    // Made here, not by the caller: events are delivered in the order they are constructed
    m_eventManager->push(std::make_shared<SupportLoggingChangedEvent>(state.enabled, state.until));
    return true;
}

bool Net::requestDiagnosticsUpload()
{
    return requestDiagnosticsUploadAt(std::chrono::steady_clock::now());
}

bool Net::requestDiagnosticsUploadAt(std::chrono::steady_clock::time_point now)
{
    {
        std::scoped_lock lock(m_diagRequestMutex);
        if (m_lastDiagRequest && now - *m_lastDiagRequest < DIAGNOSTICS_REQUEST_INTERVAL) {
            WRN("Diagnostics upload request refused: one was accepted {} s ago",
                std::chrono::duration_cast<std::chrono::seconds>(now - *m_lastDiagRequest).count());
            return false;
        }
        m_lastDiagRequest = now;
    }
    // The same event a Scorbit request raises, so the host builds and uploads the same bundle
    INF("Diagnostics upload requested on the device");
    m_eventManager->push(std::make_shared<DiagnosticsUploadRequestedEvent>(false));
    return true;
}

void Net::onConfigReply(std::uint64_t gen, ConfigRequest request, Error error,
                        const std::string &reply)
{
    if (error != Error::Success) {
        WRN("API get config error: {}", static_cast<int>(error));
        return;
    }
    INF("API get config: {}", reply);

    try {
        json json = json::parse(reply);

        // A reply for a machine the device has since left is stale as a whole: its
        // machine id, config and pricing all belong to that machine.
        if (!refineMachine(gen, [&json](MachineInfo &m) {
                if (const auto it = json.find(JKEY_SCFG_VARIANT_ID);
                    it != json.end() && it->is_string()) {
                    m.variantUuid = it->get<std::string>();
                }
                if (const auto it = json.find(JKEY_SCFG_VENUE_ID);
                    it != json.end() && it->is_string()) {
                    m.venueUuid = it->get<std::string>();
                }
                if (const auto configIt = json.find(JKEY_SCFG_CONFIG);
                    configIt != json.end() && configIt->is_object()) {
                    if (const auto it = configIt->find(JKEY_SCFG_OPDB_ID);
                        it != configIt->end() && it->is_string()) {
                        it->get_to(m.opdbId);
                    }
                }
            })) {
            WRN("API get config: reply for a machine since left, discarded");
            return;
        }

        if (const auto configIt = json.find(JKEY_SCFG_CONFIG);
            configIt != json.end() && configIt->is_object()) {

            if (const auto it = configIt->find(JKEY_SCFG_MACHINE_ID);
                it != configIt->end() && it->is_number_integer()) {
                it->get_to(m_deviceInfo.machineId);
            }
        }

        m_eventManager->push(std::make_shared<ConfigReceivedEvent>(json));

        // Absent from an older api: nothing is known, so nothing is raised. A signal received
        // since the request was sent is newer than this reply.
        if (const auto it = json.find(JKEY_SCFG_SUPPORT_LOGGING_UNTIL); it != json.end()) {
            pushSupportLogging(*it, request);
        }

        if (const auto pricingIt = json.find(JKEY_SCFG_PRICING);
            pricingIt != json.end() && pricingIt->is_object()) {
            m_eventManager->push(std::make_shared<PricingReceivedEvent>(*pricingIt));
        }

    } catch (const std::exception &e) {
        ERR("API error parsing config reply: {}", e.what());
    }
}

task_t Net::createGetConfigTask()
{
    const auto gen = machineGen();
    const auto request = std::make_shared<ConfigRequest>();
    request->supportSignals = m_supportSignals.load();
    return createGetRequestTask(
            [this, gen, request](Error error, const std::string &reply) {
                onConfigReply(gen, *request, error, reply);
            },
            [this, request]() {
                INF("API get config");
                // Per attempt: a request can wait for authentication long after it was created
                request->sequence = ++m_configRequests;
                const auto endpoint = url(URL_SCORBITRON_CONFIG);
                cpr::Parameters parameters;
                return make_tuple(endpoint, parameters);
            },
            {
                    AuthStatus::AuthenticatedUnpaired,
                    AuthStatus::AuthenticatedPaired,
            });
}

void Net::requestPairCode(StringCallback callback)
{
    std::string shortCode;
    {
        std::scoped_lock lock(m_shortCodeMutex);

        if (m_cachedShortCode.empty()) {
            // The pair code arrives with the scorbitron reply, which may not have landed yet.
            // Register for it instead of waiting: this runs on a strand, and a strand parked on
            // a code that never arrives is parked for the life of the process.
            m_shortCodeWaiters.push_back({
                    .callback = std::move(callback),
                    .deadline = steady_clock::now() + PAIR_CODE_TIMEOUT,
                    .executor = m_worker.currentStrandExecutor(),
            });
            armPairCodeTimer();
            return;
        }

        shortCode = m_cachedShortCode;
    }

    callback(Error::Success, shortCode);
}

void Net::armPairCodeTimer()
{
    if (m_shortCodeWaiters.empty()) {
        m_worker.stopTimer(Worker::Timer::PairCode);
        return;
    }

    const auto earliest =
            std::ranges::min(m_shortCodeWaiters, {}, &ShortCodeWaiter::deadline).deadline;
    m_worker.startTimer(Worker::Timer::PairCode,
                        std::max(earliest - steady_clock::now(), steady_clock::duration::zero()),
                        [this] { notifyShortCodeChanged(); });
}

void Net::notifyShortCodeChanged()
{
    std::vector<ShortCodeWaiter> completed;
    std::string shortCode;

    {
        std::scoped_lock lock(m_shortCodeMutex);
        shortCode = m_cachedShortCode;

        if (!shortCode.empty() || m_stop) {
            completed = std::move(m_shortCodeWaiters);
            m_shortCodeWaiters.clear();
        } else {
            // Nothing to hand out yet; drop only the callers that ran out of time.
            const auto now = steady_clock::now();
            std::vector<ShortCodeWaiter> stillWaiting;
            stillWaiting.reserve(m_shortCodeWaiters.size());

            for (auto &waiter : m_shortCodeWaiters) {
                (waiter.deadline <= now ? completed : stillWaiting).push_back(std::move(waiter));
            }
            m_shortCodeWaiters = std::move(stillWaiting);
        }

        armPairCodeTimer();
    }

    if (m_stop || shortCode.empty()) {
        shortCode.clear();
    }
    const auto error = shortCode.empty() ? Error::ApiError : Error::Success;

    // Outside the lock: these are application callbacks and may call straight back in.
    for (auto &waiter : completed) {
        boost::asio::post(waiter.executor, [callback = std::move(waiter.callback), error,
                                            shortCode] { callback(error, shortCode); });
    }
}

const string &Net::getMachineUuid() const
{
    return m_deviceInfo.uuid;
}

std::uint64_t Net::getMachineSerial() const
{
    return m_deviceInfo.serialNumber;
}

const string &Net::getPairDeeplink() const
{
    m_cachedPairDeeplink =
            fmt::format(PAIRING_DEEPLINK, fmt::arg("manufacturer_prefix", m_deviceInfo.provider),
                        fmt::arg("scorbit_machine_id", m_deviceInfo.machineId),
                        fmt::arg("scorbitron_uuid", m_deviceInfo.uuid));
    return m_cachedPairDeeplink;
}

const DeviceInfo &Net::deviceInfo() const
{
    return m_deviceInfo;
}

bool Net::isLeaderboardContextReady(LeaderboardScope scope, const MachineInfo &m) const
{
    return detail::isLeaderboardContextReady(m_status, scope, m.machineUuid, m.variantUuid,
                                             m.gameSlug);
}

std::optional<Error> Net::leaderboardRequestTerminalError() const
{
    return detail::leaderboardRequestTerminalError(m_status);
}

void Net::requestTopScores(LeaderboardScope scope, LeaderboardPeriod period,
                           const std::string &since, LeaderboardVpinFilter vpinFilter,
                           LeaderboardHandleCallback callback)
{
    requestTopScoresImpl(scope, period, since, vpinFilter, std::move(callback), 0);
}

void Net::requestTopScoresImpl(LeaderboardScope scope, LeaderboardPeriod period,
                               const std::string &since, LeaderboardVpinFilter vpinFilter,
                               LeaderboardHandleCallback callback, int deferAttempt)
{
    m_worker.postQueue([this, scope, period, since, vpinFilter, deferAttempt,
                        callback = std::move(callback)]() mutable {
        if (scope != LeaderboardScope::Machine && scope != LeaderboardScope::Variant
            && scope != LeaderboardScope::Game) {
            callback(Error::ApiError, nullptr);
            return;
        }

        std::string_view periodParam;
        if (since.empty()) {
            const auto mappedPeriod = leaderboardPeriodParam(period);
            if (!mappedPeriod.has_value()) {
                callback(Error::ApiError, nullptr);
                return;
            }
            periodParam = *mappedPeriod;
        }

        if (vpinFilter != LeaderboardVpinFilter::Any
            && vpinFilter != LeaderboardVpinFilter::VpinOnly
            && vpinFilter != LeaderboardVpinFilter::RealOnly) {
            callback(Error::ApiError, nullptr);
            return;
        }

        if (const auto terminalError = leaderboardRequestTerminalError()) {
            callback(*terminalError, nullptr);
            return;
        }

        // One snapshot: the request is judged ready and addressed for the same machine, never
        // judged against one and sent for another a switch has put in its place since.
        const auto ctx = machine();
        if (!isLeaderboardContextReady(scope, ctx)) {
            if (deferAttempt >= TOP_SCORES_DEFER_MAX_ATTEMPTS) {
                ERR("API request top scores gave up after {} defer attempts (scope={})",
                    TOP_SCORES_DEFER_MAX_ATTEMPTS, static_cast<int>(scope));
                callback(Error::ApiError, nullptr);
                return;
            }

            INF("API request top scores deferred (scope={}), attempt {}/{}, retry in {}ms...",
                static_cast<int>(scope), deferAttempt + 1, TOP_SCORES_DEFER_MAX_ATTEMPTS,
                std::chrono::duration_cast<std::chrono::milliseconds>(TOP_SCORES_DEFER_RETRY)
                        .count());
            m_worker.startTimer(Worker::Timer::LeaderboardDeferred, TOP_SCORES_DEFER_RETRY,
                                [this, scope, period, since, vpinFilter, deferAttempt,
                                 callback = std::move(callback)]() mutable {
                                    requestTopScoresImpl(scope, period, since, vpinFilter,
                                                         std::move(callback), deferAttempt + 1);
                                });
            return;
        }

        auto deferredSetup = [this, scope, periodParam, since, vpinFilter,
                              ctx]() -> std::tuple<cpr::Url, cpr::Parameters> {
            cpr::Parameters parameters;
            if (!since.empty()) {
                parameters.Add({"since", since});
            } else if (!periodParam.empty()) {
                parameters.Add({"period", std::string {periodParam}});
            }

            switch (vpinFilter) {
            case LeaderboardVpinFilter::Any:
                break;
            case LeaderboardVpinFilter::VpinOnly:
                parameters.Add({"vpin", "true"});
                break;
            case LeaderboardVpinFilter::RealOnly:
                parameters.Add({"vpin", "false"});
                break;
            }

            switch (scope) {
            case LeaderboardScope::Variant:
                return make_tuple(urlFor(ctx.machineUuid, URL_VARIANT_LEADERS,
                                         fmt::arg(ARG_VARIANT_UUID, ctx.variantUuid.value_or(""))),
                                  std::move(parameters));
            case LeaderboardScope::Game:
                return make_tuple(urlFor(ctx.machineUuid, URL_GAME_LEADERS,
                                         fmt::arg(ARG_GAME_SLUG, ctx.gameSlug.value_or(""))),
                                  std::move(parameters));
            case LeaderboardScope::Machine:
            default:
                return make_tuple(urlFor(ctx.machineUuid, URL_MACHINE_LEADERS),
                                  std::move(parameters));
            }
        };

        auto replyCallback = [callback = std::move(callback)](Error error,
                                                              std::string reply) mutable {
            if (error != Error::Success) {
                callback(error, nullptr);
                return;
            }

            std::unique_ptr<sb_leaderboard_t> leaderboard;
            try {
                leaderboard.reset(parseLeaderboardJson(reply));
            } catch (const std::exception &e) {
                ERR("API request top scores parse error: {}, reply: {}", e.what(), reply);
                callback(Error::ApiError, nullptr);
                return;
            }

            if (!leaderboard) {
                ERR("API request top scores parse failed, reply: {}", reply);
                callback(Error::ApiError, nullptr);
                return;
            }

            callback(Error::Success, leaderboard.release());
        };

        createGetRequestTask(std::move(replyCallback), std::move(deferredSetup))();
    });
}

void Net::requestUnpair(StringCallback callback)
{
    json j {
            {JKEY_SCFG_SCORBITRON_MACHINE, nullptr},
    };

    patchScorbitron(j.dump(),
                    [this, callback = std::move(callback)](Error error, std::string reply) {
                        if (error == Error::Success || error == Error::NotPaired) {
                            m_status = AuthStatus::AuthenticatedUnpaired;
                            error = Error::Success;
                        }
                        callback(error, reply);
                    });
}

void Net::download(bool isAsync, StringCallback callback, const std::string &url,
                   const std::string &filename, const HttpHeaders &headers)
{
    downloadWithOptions(isAsync, std::move(callback), url, filename, headers, {});
}

void Net::downloadWithOptions(bool isAsync, StringCallback callback, const std::string &url,
                              const std::string &filename, const HttpHeaders &headers,
                              const DownloadOptions &options)
{
    auto task = createDownloadFileTask(std::move(callback), url, filename, HttpHeaders(headers),
                                       options);
    if (isAsync) {
        m_worker.postQueue(std::move(task));
    } else {
        std::invoke(task);
    }
}

void Net::downloadBuffer(bool isAsync, VectorCallback callback, const std::string &url,
                         size_t reserveBufferSize, const HttpHeaders &headers)
{
    if (isAsync) {
        m_worker.postQueue(createDownloadBufferTask(std::move(callback), url, reserveBufferSize,
                                                    HttpHeaders(headers)));
    } else {
        std::invoke(createDownloadBufferTask(std::move(callback), url, reserveBufferSize,
                                             HttpHeaders(headers)));
    }
}

PlayerProfilesManager &Net::playersManager()
{
    return m_playersManager;
}

void Net::patchScorbitron(std::string body, StringCallback callback,
                          std::vector<AuthStatus> allowedStatuses)
{
    m_worker.post(createPatchRequestTask(
            [this, callback = std::move(callback), gen = machineGen()](Error error,
                                                                       std::string reply) {
                parseScorbitronObject(error, reply, gen);
                callback(error, reply);
            },
            [this, body = std::move(body)]() {
                const auto endpoint = url(URL_SCORBITRON_OBJECT);
                INF("API patching Scorbitron with {}", body);

                return make_tuple(endpoint, cpr::Body {body});
            },
            std::move(allowedStatuses)));
}

std::string Net::consumeNonce()
{
    std::scoped_lock lock(m_noncesMutex);

    if (m_nonces.empty()) {
        WRN("No NFC nonces available");
        createNfcNonces();
        return {}; // RVO applies here
    }

    // 1. If there are 10 nonces, then create new ones. This is normal path, so we avoid double
    //    creating nonces if it was 10 and then quickly 9, while already creating nonces
    // 2. Safety net, if there are 5 or less nonces, create more even if it's double creating
    if (m_nonces.size() == 10 || m_nonces.size() <= 5) {
        INF("NFC nonces running low, creating more");
        createNfcNonces();
    }

    auto nonce = std::move(m_nonces.back());
    m_nonces.pop_back();
    return nonce;
}

void Net::setProbesManager(std::shared_ptr<nfc::ProbesManager> manager)
{
    m_probesManager = manager;
    m_isNfcCapable = (m_probesManager && m_probesManager->hasNfc());

    {
        std::scoped_lock lock(m_scorbitronObjectMutex);
        m_scorbitronObject[JKEY_SOBJ_NFC_CAPABLE] = m_isNfcCapable.load();
    }

    if (m_isNfcCapable) {
        startNfcCheckTimer();
    }

    checkNfcBootReason();
    updateDiscoveryDescription();
    refreshNfcFirmware();
    refreshNfcFlashable();
    if (SDK_NFC_FLASH_ROUTINE && m_probesManager) {
        // Before the resume is queued: a redelivery that arrives while it waits for the pad must
        // not start the run beside it, nor one whose result is still being delivered.
        markKnownNfcRunsSeen();
        // Off the host's thread: its startup may run under a watchdog.
        runOnNfcThread([this] { resumeNfcFlash(); });
    }
}

void Net::refreshNfcFirmware()
{
    // No manager: this host does not use the NFC pad at all, so there is nothing to report.
    if (!m_probesManager) {
        return;
    }
    const auto entry = nfcProbeFirmwareEntry(m_probesManager->nfcProbeInfo());
    if (!entry) {
        WRN("NFC probe firmware not reported: the probe read failed");
        return;
    }
    updateScorbitronObject({{JKEY_SOBJ_PROBE_FIRMWARE, {{JVAL_PROBE_NFC, *entry}}}},
                           "probe firmware");
}

void Net::setProbeFirmware(const std::string &probe, std::optional<ProbeFirmware> firmware)
{
    if (!isHostReportedProbe(probe)) {
        WRN("Probe firmware for '{}' ignored: only cpu, dmd and link are reported by the host",
            probe);
        return;
    }
    updateScorbitronObject({{JKEY_SOBJ_PROBE_FIRMWARE, {{probe, probeFirmwareEntry(firmware)}}}},
                           "probe firmware");
}

void Net::setPbspkcommFirmwareId(const std::string &firmwareId)
{
    if (firmwareId.empty()) {
        return;
    }
    updateScorbitronObject({{JKEY_SOBJ_PBSPKCOMM_FIRMWARE_ID, firmwareId}},
                           "pbspkcomm firmware id");
}

void Net::setMappingIdentity(MappingHash cpuMap, MappingHash dmdPattern)
{
    bool owed = false;
    {
        std::scoped_lock lock(m_scorbitronObjectMutex);
        m_cpuMapSha256 = std::move(cpuMap);
        m_dmdPatternSha256 = std::move(dmdPattern);
        const auto identity = buildIdentityFields(m_deviceInfo, sdkCommit(), m_cpuMapSha256,
                                                  m_dmdPatternSha256, m_bootId);
        for (const auto *key : {JKEY_SOBJ_CPU_MAP_SHA256, JKEY_SOBJ_DMD_PATTERN_SHA256}) {
            const auto now = identity.find(key);
            const auto stored = m_scorbitronObject.find(key);
            const bool known = now != identity.end();
            if (known != (stored != m_scorbitronObject.end()) || (known && *now != *stored)) {
                owed = true;
            }
            if (known) {
                m_scorbitronObject[key] = *now;
            } else {
                m_scorbitronObject.erase(key);
            }
        }
        // An unchanged set that failed to send goes again with this report once its backoff has
        // passed, as other fields do; not while a send of it is in flight (retryAt max)
        if (const auto unsent = m_unsentScorbitronFields.find(JKEY_SOBJ_BOOT_ID);
            unsent != m_unsentScorbitronFields.end()
            && steady_clock::now() >= unsent->second.retryAt) {
            owed = true;
        }
    }
    if (owed) {
        resendBuildIdentity();
    }
}

void Net::retryBuildIdentity()
{
    {
        // A later send may have landed since the timer was armed
        std::scoped_lock lock(m_scorbitronObjectMutex);
        if (!m_unsentScorbitronFields.contains(JKEY_SOBJ_BOOT_ID)) {
            return;
        }
    }
    resendBuildIdentity();
}

void Net::resendBuildIdentity()
{
    // Before authentication the full object's first send carries the set
    if (!isAuthenticated() && m_status != AuthStatus::AuthenticatedCheckingPairing) {
        return;
    }
    nlohmann::json identity;
    {
        std::scoped_lock lock(m_scorbitronObjectMutex);
        identity = buildIdentityFields(m_deviceInfo, sdkCommit(), m_cpuMapSha256,
                                       m_dmdPatternSha256, m_bootId);
        forEachScorbitronField(identity, [this](const std::string &field) {
            if (const auto unsent = m_unsentScorbitronFields.find(field);
                unsent != m_unsentScorbitronFields.end()) {
                unsent->second.retryAt = steady_clock::time_point::max();
            }
        });
    }
    // Every key, changed or not: the API reads a body with boot_id as the whole set
    sendScorbitronUpdate(identity.dump(), "build identity");
}

void Net::updateScorbitronObject(const nlohmann::json &fields, const char *what)
{
    // Only what differs from the object, or failed to send and is due a retry, is stored and
    // sent, so a repeated report (the pad's periodic re-read, an unchanged host report) sends
    // nothing.
    nlohmann::json changes = nlohmann::json::object();
    {
        std::scoped_lock lock(m_scorbitronObjectMutex);
        const auto retryDue = [this, now = steady_clock::now()](const std::string &field) {
            const auto unsent = m_unsentScorbitronFields.find(field);
            return unsent != m_unsentScorbitronFields.end() && now >= unsent->second.retryAt;
        };
        for (const auto &[key, value] : fields.items()) {
            if (key == JKEY_SOBJ_PROBE_FIRMWARE) {
                // Probe by probe: one probe's report must not drop the others.
                for (const auto &[probe, entry] : value.items()) {
                    auto &stored = m_scorbitronObject[key];
                    if (!stored.contains(probe) || stored[probe] != entry
                        || retryDue(key + "/" + probe)) {
                        stored[probe] = entry;
                        changes[key][probe] = entry;
                    }
                }
            } else if (!m_scorbitronObject.contains(key) || m_scorbitronObject[key] != value
                       || retryDue(key)) {
                m_scorbitronObject[key] = value;
                changes[key] = value;
            }
        }
    }
    if (changes.empty()) {
        return;
    }

    // While pairing is checked the full object may already be on its way without this change, so
    // that status sends too; before authentication the full object's first send carries it.
    if (!isAuthenticated() && m_status != AuthStatus::AuthenticatedCheckingPairing) {
        return;
    }
    {
        // A retry in flight holds off the next: a request outlasting the report period must not
        // queue another behind it.
        std::scoped_lock lock(m_scorbitronObjectMutex);
        forEachScorbitronField(changes, [this](const std::string &field) {
            if (const auto unsent = m_unsentScorbitronFields.find(field);
                unsent != m_unsentScorbitronFields.end()) {
                unsent->second.retryAt = steady_clock::time_point::max();
            }
        });
    }
    sendScorbitronUpdate(changes.dump(), what);
}

void Net::sendScorbitronUpdate(std::string body, std::string what)
{
    // The startup strand runs one request at a time, in order, and carries the full object's
    // PATCH, so two quick changes, or a change and the full object, reach the API as made.
    // Copied into both lambdas, which are built in no fixed order.
    const auto fields = nlohmann::json::parse(body, nullptr, false);
    m_worker.postStartupQueue(createPatchRequestTask(
            [this, what = std::move(what), fields, gen = machineGen()](Error error,
                                                                       std::string reply) {
                if (error == Error::Success) {
                    INF("API set {}: ok, {}", what, reply);
                } else {
                    ERR("API set {}: failed, error code: {}, reply: {}", what,
                        static_cast<int>(error), reply);
                }
                scorbitronUpdateDone(fields, error == Error::Success);
                parseScorbitronObject(error, reply, gen);
            },
            [this, fields]() {
                // Read when the request runs: one parked on the auth gate can resume after the
                // full object went out, and must not overwrite a newer value with its own.
                const auto body = currentScorbitronFields(fields).dump();
                const auto endpoint = url(URL_SCORBITRON_OBJECT);
                INF("API patching Scorbitron with {}", body);
                return make_tuple(endpoint, cpr::Body {body});
            },
            {
                    AuthStatus::AuthenticatedCheckingPairing,
                    AuthStatus::AuthenticatedUnpaired,
                    AuthStatus::AuthenticatedPaired,
            }));
}

nlohmann::json Net::currentScorbitronFields(const nlohmann::json &fields) const
{
    if (!fields.is_object()) {
        return fields;
    }
    auto current = fields;
    std::scoped_lock lock(m_scorbitronObjectMutex);
    if (fields.contains(JKEY_SOBJ_BOOT_ID)) {
        // The build identity is a whole set: rebuilt as it stands now, so a hash erased or
        // learned while the request was queued is neither kept nor missed
        return buildIdentityFields(m_deviceInfo, sdkCommit(), m_cpuMapSha256, m_dmdPatternSha256,
                                   m_bootId);
    }
    for (auto it = current.begin(); it != current.end(); ++it) {
        if (!m_scorbitronObject.contains(it.key())) {
            continue; // the object was rebuilt without it: send what was queued
        }
        const auto &stored = m_scorbitronObject.at(it.key());
        if (it.key() == JKEY_SOBJ_PROBE_FIRMWARE && it.value().is_object()) {
            for (auto probe = it.value().begin(); probe != it.value().end(); ++probe) {
                if (stored.is_object() && stored.contains(probe.key())) {
                    probe.value() = stored.at(probe.key());
                }
            }
        } else {
            it.value() = stored;
        }
    }
    return current;
}

void Net::scorbitronUpdateDone(const nlohmann::json &body, bool sent)
{
    const auto now = steady_clock::now();
    {
        std::scoped_lock lock(m_scorbitronObjectMutex);
        forEachScorbitronField(body, [this, sent, now](const std::string &field) {
            if (sent) {
                m_unsentScorbitronFields.erase(field);
                return;
            }
            auto [unsent, first] = m_unsentScorbitronFields.try_emplace(
                    field, UnsentScorbitronField {{}, SCORBITRON_UPDATE_RETRY_INITIAL_BACKOFF});
            if (!first) {
                unsent->second.backoff = std::min<seconds>(unsent->second.backoff * 2,
                                                           SCORBITRON_UPDATE_RETRY_MAX_BACKOFF);
            }
            unsent->second.retryAt = now + unsent->second.backoff;
        });
        // Unlike other fields, no later report is sure to come: the build identity retries
        // itself, since the API counts only a set sent under the current boot. Armed under the
        // lock after checking m_stop, which the destructor takes once it is set, so no arm lands
        // after the worker cancels its timers.
        if (!sent && !m_stop && body.is_object() && body.contains(JKEY_SOBJ_BOOT_ID)) {
            m_worker.startTimer(Worker::Timer::BuildIdentityRetry,
                                m_unsentScorbitronFields.at(JKEY_SOBJ_BOOT_ID).backoff,
                                [this] { retryBuildIdentity(); });
        }
    }
}

void Net::scorbitronObjectSendDone(bool sent)
{
    nlohmann::json object;
    {
        std::scoped_lock lock(m_scorbitronObjectMutex);
        if (sent) {
            // The whole object went out, so nothing is still waiting to be resent.
            m_unsentScorbitronFields.clear();
            return;
        }
        object = m_scorbitronObject;
    }
    // Every field it carried is owed: a change made while unauthenticated was left to it.
    scorbitronUpdateDone(object, false);
}

void Net::requestPairMachine(const std::string &machineUuid, const std::string &ownerUuid,
                             StringCallback callback)
{
    json j {
            {JKEY_SCFG_SCORBITRON_MACHINE, machineUuid},
            {JKEY_SCFG_OWNER, ownerUuid},
    };

    patchScorbitron(j.dump(),
                    [this, callback = std::move(callback)](Error error, const std::string &reply) {
                        if (error == Error::Success) {
                            initializeConnectionState();
                        }
                        if (callback) {
                            callback(error, reply);
                        }
                    },
                    {AuthStatus::AuthenticatedUnpaired, AuthStatus::AuthenticatedPaired});
}

void Net::setCapabilities(Capabilities capabilities)
{
    bool startGame = capabilities & Capability::StartGame;
    bool creditDrop = capabilities & Capability::CreditDrop;

    {
        // Update scorbitron object, so it can be sent once authenticated
        std::scoped_lock lock(m_scorbitronObjectMutex);
        m_scorbitronObject[JKEY_SOBJ_START_GAME_CAPABLE] = startGame;
        m_scorbitronObject[JKEY_SOBJ_CREDIT_DROP_CAPABLE] = creditDrop;
    }

    if (!isAuthenticated()) {
        return;
    }

    // Send updated capabilities right away, because it's already authenticated
    json j {
            {JKEY_SOBJ_START_GAME_CAPABLE, startGame},
            {JKEY_SOBJ_CREDIT_DROP_CAPABLE, creditDrop},
    };

    patchScorbitron(j.dump(),
                    [](Error error, std::string reply) {
                        if (error == Error::Success) {
                            INF("API set capabilities: ok, {}", reply);
                        } else {
                            ERR("API set capabilities: failed, error code: {}, reply: {}",
                                static_cast<int>(error), reply);
                        }
                    },
                    {
                            AuthStatus::AuthenticatedUnpaired,
                            AuthStatus::AuthenticatedPaired,
                    });
}

void Net::setCreditsDropped(int credits, const std::string &transaction, bool success)
{
    json j {
            {JKEY_CREDITS_DROPPED, credits},
            {JKEY_CREDITS_TRANSACTION, transaction},
            {JKEY_CREDITS_SUCCESS, success},
    };

    m_worker.post(createPostRequestTask(
            [](Error error, std::string reply) {
                if (error == Error::Success) {
                    INF("API credits dropped: ok, {}", reply);
                } else {
                    ERR("API credits dropped: failed, error code: {}, reply: {}",
                        static_cast<int>(error), reply);
                }
            },
            [this, body = j.dump()]() {
                INF("API sending credits dropped: {}", body);
                return std::make_tuple(url(URL_SCORBITRON_CREDIT_DROP_CREATE), cpr::Body {body});
            }));
}

void Net::setCreditsStatus(bool freePlay, int credits, int maxCredits, const char * /*pricing*/)
{
    m_worker.post([this, freePlay, credits, maxCredits]() {
        if (m_stop || m_cfState != centrifugo::ConnectionState::Connected) {
            return;
        }

        const auto createdAt = to_iso8601(chrono::system_clock::now());
        // One snapshot: a switch must not mix two machines within one packet.
        const auto ctx = machine();

        json j {{JKEY_CHN_TYPE, JVAL_CURRENT_MACHINE_STATE},
                {JKEY_CHN_PAYLOAD,
                 {
                         {JKEY_CREDITS_FREE_PLAY, freePlay},
                 }},
                {JKEY_SCR_METADATA,
                 {
                         {JKEY_SCR_MACHINE, ctx.machineUuid},
                         {JKEY_SCR_VARIANT, ctx.variantUuid},
                         {JKEY_SCR_VENUE, ctx.venueUuid},
                         {JKEY_SCR_CREATED_AT, createdAt},
                         {JKEY_SCR_UPDATED_AT, createdAt},
                 }}};

        if (!freePlay) {
            j[JKEY_CHN_PAYLOAD][JKEY_CREDITS_CURRENT] = credits;
            if (maxCredits > 0) {
                j[JKEY_CHN_PAYLOAD][JKEY_CREDITS_MAX] = maxCredits;
            }
        }

        INF("API-CF sending credits status: {}", j.dump());
        publishToMachineChannel("credits status", std::move(j), ctx.channel);
    });
}

void Net::handleDiagnosticProbe(const nlohmann::json &payload)
{
    // SB-3363 — see eng_docs/plans/scorbitd_diagnostic_implementation_plan.md.
    // Inbound shape: {"type":"diag_probe","payload":{"trace_id":"...",
    // "deadline_seconds":15}}.  Validate, dedupe defensively (a Centrifugo
    // history replay after reconnect could deliver the same probe twice),
    // then hand the publish + ack off to the worker strand so the centrifugo
    // dispatcher thread is never blocked on network I/O.
    std::string traceId;
    int deadlineSeconds = 0;
    try {
        traceId = payload.value(JKEY_DIAG_TRACE_ID, std::string {});
        deadlineSeconds = payload.value(JKEY_DIAG_DEADLINE_SECONDS, 0);
    } catch (const std::exception &e) {
        WRN("DIAG: probe payload error: {}", e.what());
        return;
    }
    if (traceId.empty()) {
        WRN("DIAG: probe missing trace_id, dropping");
        return;
    }

    {
        std::lock_guard<std::mutex> lock(m_seenDiagTraceIdsMutex);
        if (!m_seenDiagTraceIds.insert(traceId)) {
            WRN("DIAG: probe trace_id={} already seen, refusing duplicate", traceId);
            return;
        }
    }

    const auto sequence = m_diagProbeSequence.fetch_add(1, std::memory_order_relaxed);
    const auto createdAt = to_iso8601(chrono::system_clock::now());

    INF("DIAG: received probe trace_id={} sequence={} channel={}", traceId, sequence,
        machine().channel);

    // Resolved here, at receipt, so the budget covers the queue wait that follows -- not from
    // inside the worker, where it would restart the clock after the delay it is meant to catch.
    const auto deadline = diagProbeDeadline(deadlineSeconds, steady_clock::now());

    publishDiagnosticPacket(traceId, sequence, createdAt, deadline);
    postDiagnosticAck(traceId, sequence, createdAt, deadline);
}

void Net::publishDiagnosticPacket(const std::string &traceId, uint64_t sequence,
                                  const std::string &createdAt,
                                  std::optional<steady_clock::time_point> deadline)
{
    m_worker.post([this, traceId, sequence, createdAt, deadline]() {
        if (m_stop || m_cfState != centrifugo::ConnectionState::Connected) {
            return;
        }
        // A probe whose budget has already elapsed is worthless to the synthetic subscriber --
        // the API has timed the trace out. Publishing anyway would still burn one of the 20
        // history slots on machine:<uuid> that real score updates share.
        if (diagProbeDeadlinePassed(deadline, steady_clock::now())) {
            WRN("DIAG: deadline passed before publish, dropping trace_id={}", traceId);
            return;
        }
        // One snapshot: a switch must not mix two machines within one packet.
        const auto ctx = machine();
        if (ctx.channel.empty()) {
            WRN("DIAG: machine channel not ready, dropping publish for trace_id={}", traceId);
            return;
        }

        json j {{JKEY_CHN_TYPE, JVAL_CHN_TYPE_DIAG_PROBE},
                {JKEY_CHN_PAYLOAD,
                 {
                         {JKEY_DIAG_TRACE_ID, traceId},
                 }},
                {JKEY_SCR_METADATA,
                 {
                         {JKEY_SCR_MACHINE, ctx.machineUuid},
                         {JKEY_SCR_VARIANT, ctx.variantUuid},
                         {JKEY_SCR_VENUE, ctx.venueUuid},
                         {JKEY_SCR_SEQUENCE, sequence},
                         {JKEY_SCR_CREATED_AT, createdAt},
                         {JKEY_SCR_UPDATED_AT, createdAt},
                 }}};

        INF("API-CF sending diag probe: {}", j.dump());
        publishToMachineChannel("diag probe", std::move(j), ctx.channel);
    });
}

void Net::postDiagnosticAck(const std::string &traceId, uint64_t sequence,
                            const std::string &createdAt,
                            std::optional<steady_clock::time_point> deadline)
{
    auto task = createPostRequestTask(
            [traceId](Error error, std::string reply) {
                if (error == Error::Success) {
                    INF("API diag ack: ok, trace_id={}, {}", traceId, reply);
                } else {
                    // Ack is best-effort — the synthetic subscriber's primary
                    // signal is the machine: channel publish above. Log and
                    // move on so a failing ack POST never throws or blocks
                    // subsequent dispatches.
                    WRN("API diag ack: failed, trace_id={}, error code: {}, reply: {}", traceId,
                        static_cast<int>(error), reply);
                }
            },
            [this, traceId, sequence, createdAt]() {
                json j {{JKEY_DIAG_TRACE_ID, traceId},
                        {JKEY_DIAG_HOP, JVAL_DIAG_HOP_DEVICE_EGRESS},
                        {JKEY_DIAG_TS, createdAt},
                        {JKEY_DIAG_PAYLOAD, {{JKEY_DIAG_SEQUENCE, sequence}}}};
                const auto endpoint = url(URL_DIAGNOSTICS_ACK_PATH);
                INF("API sending diag ack: {}", j.dump());
                return std::make_tuple(endpoint, cpr::Body {j.dump()});
            });

    // Wrapped rather than posted directly so the deadline is tested when the worker RUNS the
    // task, not when it is enqueued -- the queue wait is the delay this exists to catch. A stale
    // ack is not merely useless: the API 404s an expired trace, and the POST would still spend a
    // 14s timeout and up to 3 retries getting there.
    m_worker.post([traceId, deadline, task = std::move(task)]() {
        if (diagProbeDeadlinePassed(deadline, steady_clock::now())) {
            WRN("DIAG: deadline passed before ack, dropping trace_id={}", traceId);
            return;
        }
        task();
    });
}

void Net::handleDiagnosticCaptureStart(const nlohmann::json &payload)
{
    std::string runId;
    int requestedDuration = 0;
    try {
        runId = payload.value(JKEY_DIAG_RUN_ID, std::string {});
        requestedDuration = payload.value(JKEY_DIAG_REQUESTED_DURATION,
                                          payload.value(JKEY_DIAG_DEADLINE_SECONDS, 0));
    } catch (const std::exception &e) {
        WRN("DIAG: capture start payload error: {}", e.what());
        return;
    }

    if (runId.empty() || requestedDuration <= 0) {
        WRN("DIAG: capture start missing run_id or duration, dropping");
        return;
    }

    {
        std::scoped_lock lock(m_networkMonitorMutex);
        if (m_networkMonitor && m_networkMonitor->isActive()) {
            WRN("DIAG: capture start refused: run_id={} active_run_id={}", runId,
                m_networkMonitor->runId());
            return;
        }
    }

    if (m_stop) {
        WRN("DIAG: capture start ignored, shutting down: run_id={}", runId);
        return;
    }

    // A deadline-expired capture is never retired, so assigning over it would join on the
    // dispatcher under the mutex. Retire first; the assignment below then destroys nothing.
    retireNetworkMonitor("superseded");

    wifi::NetworkMonitor::Options options;
    options.runId = runId;
    options.requestedDuration = std::chrono::seconds {requestedDuration};

    // Passive only: reads state this object already holds, opens nothing. Called from the sampler
    // thread, so every field it touches is atomic.
    options.dependencyProvider = [this]() {
        using namespace std::chrono;
        wifi::DependencySnapshot snapshot;

        snapshot.realtimeConnected =
                m_cfState.load(std::memory_order_relaxed) == centrifugo::ConnectionState::Connected;

        if (const auto last = m_lastRestSuccessSteady.load(std::memory_order_relaxed); last > 0) {
            const auto nowSteady = duration_cast<seconds>(steady_clock::now().time_since_epoch());
            snapshot.sinceLastRestSuccess = nowSteady - seconds {last};
        }

        // ACQUIRE, paired with the release in noteRestSuccess(): seeing the flag set guarantees
        // the delta store that preceded it is visible.
        if (m_haveClockDelta.load(std::memory_order_acquire)) {
            snapshot.clockDelta = seconds {m_clockDeltaSeconds.load(std::memory_order_relaxed)};
        }

        return snapshot;
    };

    // One flag per run, shared by the monitor and by every POST callback belonging to it. A 404 or
    // 410 on any ingest call retires the run (wifiIngestStatusEndsRun); see
    // NetworkMonitor::Options::runClosed for why this is a flag rather than a call into the monitor.
    auto runClosed = std::make_shared<std::atomic_bool>(false);
    options.runClosed = runClosed;

    wifi::NetworkMonitor::Callbacks callbacks;
    callbacks.onSample = [this, runId, runClosed](const wifi::Sample &sample) {
        postWifiCaptureSample(runId, sample, runClosed);
    };
    callbacks.onEvent = [this, runId, runClosed](const wifi::Event &event) {
        postWifiCaptureEvent(runId, event, runClosed);
    };

    // start() spawns threads -- never under the pointer's mutex.
    auto monitor =
            std::make_unique<wifi::NetworkMonitor>(std::move(options), std::move(callbacks));
    if (!monitor->start()) {
        WRN("DIAG: capture start failed: run_id={}", runId);
        return;
    }

    {
        // Pointer move only: the retire above guarantees nothing is destroyed here.
        std::scoped_lock lock(m_networkMonitorMutex);
        if (!m_stop) {
            m_networkMonitor = std::move(monitor);
        }
    }

    if (monitor) {
        // ~Net() started while this capture was starting, so nothing would ever retire it and its
        // callbacks would outlive m_worker. Blocking is fine here -- we are shutting down.
        monitor->stop("shutdown");
        WRN("DIAG: capture start abandoned, shutting down: run_id={}", runId);
        return;
    }

    INF("DIAG: capture started: run_id={} duration={}s", runId, requestedDuration);
}

void Net::handleDiagnosticCaptureStop(const nlohmann::json &payload)
{
    const auto runId = payload.value(JKEY_DIAG_RUN_ID, std::string {});
    {
        std::scoped_lock lock(m_networkMonitorMutex);
        if (!m_networkMonitor || !m_networkMonitor->isActive()
            || m_networkMonitor->runId() != runId) {
            WRN("DIAG: capture stop ignored: no matching active capture run_id={}", runId);
            return;
        }
    }

    // Returns immediately; the join happens on the worker, not the dispatcher.
    retireNetworkMonitor("manual_stop");
    INF("DIAG: capture stopped: run_id={}", runId);
}

void Net::handleHardwareProbe(const nlohmann::json &payload)
{
    std::string runId;
    std::string replyTo;
    bool forceReDetect = false;
    try {
        runId = payload.value(JKEY_DIAG_RUN_ID, std::string {});
        replyTo = payload.value(JKEY_DIAG_REPLY_TO, std::string {});
        forceReDetect = payload.value(JKEY_DIAG_FORCE_RE_DETECT, false);
    } catch (const std::exception &e) {
        WRN("DIAG: hardware probe payload error: {}", e.what());
        return;
    }
    if (!isValidHardwareProbeRunId(runId)) {
        WRN("DIAG: hardware probe missing or invalid run_id, dropping");
        return;
    }
    // Never POST where the wire says: the result path is derived from run_id alone, and a
    // reply_to naming anything else means this message did not come from the API.
    if (!hardwareProbeReplyToMatches(replyTo, runId)) {
        WRN("DIAG: hardware probe run_id={} has unexpected reply_to={}, dropping", runId, replyTo);
        return;
    }

    {
        std::lock_guard<std::mutex> lock(m_seenHardwareProbeRunIdsMutex);
        if (!m_seenHardwareProbeRunIds.insert(runId)) {
            WRN("DIAG: hardware probe run_id={} already seen, refusing duplicate", runId);
            return;
        }
    }

    INF("DIAG: hardware probe requested run_id={} force_re_detect={}", runId, forceReDetect);
    m_eventManager->push(std::make_shared<HardwareProbeRequestedEvent>(runId, forceReDetect));

    // The SDK reports the NFC probe itself, independently of the host's result
    postHardwareProbeSdkResult(runId, forceReDetect);
}

void Net::postHardwareProbeSdkResult(const std::string &runId, bool forceReDetect)
{
    ++m_hardwareProbeSdkPosts;
    m_worker.post(createPostRequestTask(hardwareProbeSdkResultReply(runId),
                                        hardwareProbeSdkResultSetup(runId, forceReDetect),
                                        {
                                                AuthStatus::AuthenticatedUnpaired,
                                                AuthStatus::AuthenticatedPaired,
                                        }));
}

HttpStatusCallback Net::hardwareProbeSdkResultReply(const std::string &runId) const
{
    return [runId](Error error, int httpStatus, const std::string &reply) {
        if (error == Error::Success) {
            INF("API hardware probe SDK result: ok, run_id={}, http status: {}", runId,
                httpStatus);
        } else {
            WRN("API hardware probe SDK result: failed, run_id={}, error code: {}, http status: "
                "{}, reply: {}",
                runId, static_cast<int>(error), httpStatus, reply);
        }
    };
}

Net::deferred_post_setup_t Net::hardwareProbeSdkResultSetup(const std::string &runId,
                                                            bool forceReDetect) const
{
    // Retries re-run the setup: read the probe once per request and resend the same body
    auto cachedBody = std::make_shared<std::optional<std::string>>();
    return [this, runId, forceReDetect, cachedBody]() {
        if (!*cachedBody) {
            // Runs on the worker: the probe read is a blocking USB exchange
            nfc::NfcProbeInfoResult result;
            result.status = nfc::NfcProbeInfoResult::Status::NotPresent;
            // Gate on the manager, not the startup-cached capability: a forced re-detection
            // must find a probe attached or replaced since start. A probe found this way is
            // reported here only; tag polling and nfc_capable still follow startup detection.
            if (m_probesManager) {
                if (forceReDetect) {
                    m_probesManager->rescanNfc();
                }
                result = m_probesManager->nfcProbeInfo();
            }
            *cachedBody = buildHardwareProbeSdkPayload(result, SCORBIT_SDK_VERSION).dump();
        }
        const auto &body = **cachedBody;

        const auto endpoint =
                url(URL_DIAGNOSTICS_HARDWARE_PROBE_SDK_RESULT_PATH, fmt::arg(ARG_RUN_ID, runId));
        INF("API sending hardware probe SDK result: run_id={}, {} bytes", runId, body.size());
        return std::make_tuple(endpoint, cpr::Body {body});
    };
}

void Net::submitHardwareProbeResult(const std::string &runId, const std::string &resultJson,
                                    HttpStatusCallback callback)
{
    const auto parsed = json::parse(resultJson, nullptr, false);
    if (!isValidHardwareProbeRunId(runId) || parsed.is_discarded() || !parsed.is_object()) {
        WRN("DIAG: hardware probe result not sent: invalid run_id or result JSON");
        if (callback) {
            callback(Error::Unknown, 0, "invalid run_id or result_json");
        }
        return;
    }

    INF("API post hardware probe result, run_id={}", runId);
    m_worker.post(createPostRequestTask(hardwareProbeResultReply(runId, std::move(callback)),
                                        hardwareProbeResultSetup(runId, resultJson),
                                        {
                                                AuthStatus::AuthenticatedUnpaired,
                                                AuthStatus::AuthenticatedPaired,
                                        }));
}

HttpStatusCallback Net::hardwareProbeResultReply(const std::string &runId,
                                                 HttpStatusCallback callback) const
{
    return [runId, callback = std::move(callback)](Error error, int httpStatus,
                                                   const std::string &reply) {
        if (error == Error::Success) {
            INF("API hardware probe result: ok, run_id={}, http status: {}", runId, httpStatus);
        } else {
            WRN("API hardware probe result: failed, run_id={}, error code: {}, http status: {}, "
                "reply: {}",
                runId, static_cast<int>(error), httpStatus, reply);
        }
        if (callback) {
            callback(error, httpStatus, reply);
        }
    };
}

Net::deferred_post_setup_t Net::hardwareProbeResultSetup(const std::string &runId,
                                                         std::string body) const
{
    return [this, runId, body = std::move(body)]() {
        const auto endpoint =
                url(URL_DIAGNOSTICS_HARDWARE_PROBE_RESULT_PATH, fmt::arg(ARG_RUN_ID, runId));
        INF("API sending hardware probe result: run_id={}, {} bytes", runId, body.size());
        return std::make_tuple(endpoint, cpr::Body {body});
    };
}

std::vector<std::string> Net::probeFlashProbes() const
{
    std::vector<std::string> probes(m_deviceInfo.probeFlashProbes.begin(),
                                    m_deviceInfo.probeFlashProbes.end());
    // Governing: SB-5759. The SDK flashes the pad itself wherever this process can open it;
    // probeFlashNfcTrigger plays no part.
    if (SDK_NFC_FLASH_ROUTINE && m_nfcFlashable) {
        probes.emplace_back(JVAL_PROBE_NFC);
    }
    return probes;
}

void Net::handleProbeFlash(const nlohmann::json &payload)
{
    // Governing: the probe_flash contract settled on SB-5762 (paths from run_id, no reply_to)
    std::string runId;
    try {
        runId = payload.value(JKEY_DIAG_RUN_ID, std::string {});
    } catch (const std::exception &e) {
        WRN("DIAG: probe flash payload error: {}", e.what());
        return;
    }
    if (!isUuid(runId)) {
        WRN("DIAG: probe flash missing or invalid run_id, dropping");
        return;
    }
    runId = toLowerAscii(runId);
    {
        std::lock_guard<std::mutex> lock(m_seenProbeFlashRunIdsMutex);
        // A push and a redelivery can both bring the same run: ignored, with no result
        if (!m_seenProbeFlashRunIds.insert(runId)) {
            INF("DIAG: probe flash run_id={} already seen, ignoring duplicate", runId);
            return;
        }
    }

    if (const auto field = probeFlashPayloadError(payload)) {
        WRN("DIAG: probe flash run_id={} has an invalid {}", runId, *field);
        sendProbeFlashResult(runId,
                             json {{JKEY_PF_STATUS, JVAL_PF_STATUS_FAILED},
                                   {JKEY_PF_STAGE, JVAL_PF_STAGE_IDLE_CHECK},
                                   {JKEY_PF_FAILURE, JVAL_PF_FAILURE_INVALID_POLICY}},
                             {});
        return;
    }
    const auto probe = payload.at(JKEY_PF_PROBE).get<std::string>();
    if (const auto flashProbes = probeFlashProbes();
        std::ranges::find(flashProbes, probe) == flashProbes.end()) {
        WRN("DIAG: probe flash run_id={} for {} refused: not flashed here", runId, probe);
        sendProbeFlashResult(runId,
                             json {{JKEY_PF_STATUS, JVAL_PF_STATUS_REFUSED},
                                   {JKEY_PF_REASON, JVAL_PF_REASON_UNSUPPORTED}},
                             {});
        return;
    }
    // A host that never submits a result must not block the unit for good: a run expires once
    // its deadline (at most a day off, so a skewed clock can't hold it) and the longest a flash
    // can take have passed. Measured on the steady clock; a past deadline still holds the window.
    constexpr auto MAX_FLASH_WINDOW = std::chrono::minutes {30};
    const auto deadline =
            parseProbeFlashDeadline(payload.at(JKEY_PF_DEADLINE).get_ref<const std::string &>());
    const auto untilDeadline = std::clamp<std::chrono::system_clock::duration>(
            deadline.value_or(std::chrono::system_clock::now()) - std::chrono::system_clock::now(),
            std::chrono::system_clock::duration::zero(), PROBE_FLASH_DEADLINE_HORIZON);
    const auto now = std::chrono::steady_clock::now();
    std::optional<std::string> running;
    {
        // One flash per unit, across probes, until its result is submitted
        std::lock_guard<std::mutex> lock(m_probeFlashMutex);
        if (m_probeFlashRunId && now > m_probeFlashRunExpires) {
            WRN("DIAG: probe flash run_id={} expired without a result", *m_probeFlashRunId);
            m_probeFlashRunId.reset();
        }
        running = m_probeFlashRunId;
        if (!running) {
            m_probeFlashRunId = runId;
            m_probeFlashRunExpires = now + untilDeadline + MAX_FLASH_WINDOW;
        }
    }
    if (running && *running == runId) {
        // The run this unit holds, e.g. one resumed at start: a refusal would end it on the api
        INF("DIAG: probe flash run_id={} is the run in progress, ignoring redelivery", runId);
        return;
    }
    if (running) {
        WRN("DIAG: probe flash run_id={} refused: run_id={} is still running", runId, *running);
        sendProbeFlashResult(runId,
                             json {{JKEY_PF_STATUS, JVAL_PF_STATUS_REFUSED},
                                   {JKEY_PF_REASON, JVAL_PF_REASON_ALREADY_RUNNING}},
                             {});
        return;
    }

    json request {{JKEY_DIAG_RUN_ID, runId},
                  {JKEY_PF_PROBE, probe},
                  {JKEY_PF_TARGET_BUILD, payload.at(JKEY_PF_TARGET_BUILD)},
                  {JKEY_PF_SHA256, payload.at(JKEY_PF_SHA256)},
                  {JKEY_PF_SIZE, payload.at(JKEY_PF_SIZE)},
                  {JKEY_PF_DEADLINE, payload.at(JKEY_PF_DEADLINE)},
                  {JKEY_PF_IMAGE_URL,
                   url(URL_DIAGNOSTICS_PROBE_FLASH_IMAGE_PATH, fmt::arg(ARG_RUN_ID, runId))}};
    INF("DIAG: probe flash requested run_id={} probe={}", runId, probe);
    if (probe == JVAL_PROBE_NFC) {
        // Governing: SB-5759. The SDK carries out an nfc run itself, on every host.
        startNfcFlash(std::move(request));
        return;
    }
    m_eventManager->push(std::make_shared<ProbeFlashRequestedEvent>(runId, request.dump()));
}

void Net::markProbeFlashRunSeen(const std::string &runId)
{
    std::lock_guard<std::mutex> lock(m_seenProbeFlashRunIdsMutex);
    m_seenProbeFlashRunIds.insert(toLowerAscii(runId));
}

void Net::markKnownNfcRunsSeen()
{
    try {
        const auto store = nfcResultStore();
        for (const auto &kept : store.pendingResults()) {
            markProbeFlashRunSeen(kept.runId); // finished, its result not yet delivered
        }
        // Last, so no number of kept results can push it out of the bounded seen set
        if (const auto pending = store.load()) {
            markProbeFlashRunSeen(pending->second.runId); // the run the resume will take up
        }
    } catch (const std::exception &e) {
        WRN("NFC flash: earlier runs not read, a redelivery of one is not recognised: {}",
            e.what());
    }
}

void Net::requestOpenProbeFlash(bool startup)
{
    if (m_stop) {
        return;
    }
    getProbeFlashOpen(
            [this](Error error, int httpStatus, const std::string &body) {
                onProbeFlashOpenReply(error, httpStatus, body);
            },
            startup);
}

void Net::getProbeFlashOpen(HttpStatusCallback callback, bool startup)
{
    auto task = createHttpRequestTask(
            REST_GET, std::move(callback),
            [this] { return make_tuple(url(URL_SCORBITRON_PROBE_FLASH_OPEN), cpr::Parameters {}); },
            [this](const cpr::Url &url, const cpr::Parameters &params, const cpr::Header &header,
                   const cpr::Timeout &timeout, bool /*resilient*/) {
                return HttpSessionPool::instance().Get(url, params, header, timeout, sslOptions());
            },
            // Only a paired unit has runs; a check still pending waits for its answer
            {AuthStatus::AuthenticatedPaired}, false, false, true,
            false); // no retry after no response: the next auth or reconnect asks again. A 401
                    // still refreshes the token and asks once more; a run it repeats is a dup.
    if (startup) {
        m_worker.postStartupQueue(std::move(task));
    } else {
        m_worker.post(std::move(task));
    }
}

void Net::onProbeFlashOpenReply(Error error, int httpStatus, const std::string &body)
{
    // Governing: the SB-6154 redelivery contract. Failure is silent; the next auth or
    // reconnect asks again.
    if (m_stop || error != Error::Success || httpStatus != 200) {
        DBG("DIAG: open probe flash run: none (HTTP {})", httpStatus);
        return;
    }
    const auto message = json::parse(body, nullptr, false);
    const auto payload = message.is_object() ? message.find(JKEY_CHN_PAYLOAD) : message.end();
    if (!message.is_object() || payload == message.end() || !payload->is_object()) {
        WRN("DIAG: open probe flash run: malformed reply, ignored");
        return;
    }
    INF("DIAG: open probe flash run redelivered");
    handleProbeFlash(*payload);
}

void Net::requestPreparePending(bool startup)
{
    // A unit that declared no steps takes no run: the API skips its device steps
    if (m_stop || m_deviceInfo.prepareSteps.empty()) {
        return;
    }
    getPreparePending(
            [this](Error error, int httpStatus, const std::string &body) {
                onPreparePendingReply(error, httpStatus, body);
            },
            startup);
}

void Net::getPreparePending(HttpStatusCallback callback, bool startup)
{
    auto task = createHttpRequestTask(
            REST_GET, std::move(callback),
            [this] {
                return make_tuple(url(URL_DIAGNOSTICS_PREPARE_PENDING_PATH), cpr::Parameters {});
            },
            [this](const cpr::Url &url, const cpr::Parameters &params, const cpr::Header &header,
                   const cpr::Timeout &timeout, bool /*resilient*/) {
                return HttpSessionPool::instance().Get(url, params, header, timeout, sslOptions());
            },
            // An unpaired unit is prepared too
            {AuthStatus::AuthenticatedUnpaired, AuthStatus::AuthenticatedPaired}, false, false,
            true,
            false); // no retry after no response: the next push or reconnect asks again
    if (startup) {
        m_worker.postStartupQueue(std::move(task));
    } else {
        m_worker.post(std::move(task));
    }
}

void Net::onPreparePendingReply(Error error, int httpStatus, const std::string &body)
{
    // 204 is no run waiting; a failure is silent, the next push or reconnect asks again
    if (m_stop || error != Error::Success || httpStatus != 200) {
        DBG("DIAG: pending Prepare run: none (HTTP {})", httpStatus);
        return;
    }
    const auto run = json::parse(body, nullptr, false);
    const auto runIdIt = run.is_object() ? run.find(JKEY_DIAG_RUN_ID) : run.end();
    if (!run.is_object() || runIdIt == run.end() || !runIdIt->is_string()
        || !isUuid(runIdIt->get_ref<const std::string &>())) {
        WRN("DIAG: pending Prepare run: malformed reply, ignored");
        return;
    }
    const auto runId = toLowerAscii(runIdIt->get<std::string>());
    const auto deadlineIt = run.find(JKEY_PREP_DEADLINE);
    const auto deadline =
            deadlineIt != run.end() && deadlineIt->is_string()
                    ? parseProbeFlashDeadline(deadlineIt->get_ref<const std::string &>())
                    : std::nullopt;
    const auto stepsIt = run.find(JKEY_PREP_STEPS);
    // Empty is no run at all: with nothing waiting the API answers 204
    const bool stepsOk =
            stepsIt != run.end() && stepsIt->is_array() && !stepsIt->empty()
            && std::ranges::all_of(*stepsIt, [](const json &step) {
                   return step.is_object() && step.contains("name") && step.at("name").is_string();
               });
    // Ignored, not recorded: a corrected reply for the same run is still handed over
    if (!deadline || !stepsOk) {
        WRN("DIAG: pending Prepare run_id={}: invalid deadline or steps, ignored", runId);
        return;
    }
    // Step results are resent until the deadline, at most a day off so a skewed clock can't keep
    // them going
    const auto left = std::clamp<std::chrono::system_clock::duration>(
            *deadline - std::chrono::system_clock::now(),
            std::chrono::system_clock::duration::zero(), PROBE_FLASH_DEADLINE_HORIZON);
    const auto giveUpAt = std::chrono::steady_clock::now()
                        + std::chrono::duration_cast<std::chrono::steady_clock::duration>(left);
    {
        std::lock_guard<std::mutex> lock(m_prepareMutex);
        // The API answers with the same run until its steps are final: the host hears it once
        if (!m_prepareRuns.emplace(runId, giveUpAt).second) {
            DBG("DIAG: pending Prepare run_id={} already handed over", runId);
            return;
        }
    }
    INF("DIAG: Prepare run requested run_id={}", runId);
    m_eventManager->push(std::make_shared<PrepareRunRequestedEvent>(runId, body));
}

std::optional<std::chrono::steady_clock::time_point> Net::prepareGiveUpAt(const std::string &runId)
{
    std::lock_guard<std::mutex> lock(m_prepareMutex);
    if (const auto it = m_prepareRuns.find(runId); it != m_prepareRuns.end()) {
        return it->second;
    }
    return std::nullopt;
}

namespace {

// As scorbitd's probe flash: a flash waits until the unit has seen no game for this long.
constexpr auto NFC_FLASH_IDLE_REQUIRED = std::chrono::minutes {10};
// A resumed run holds the unit like a requested one past its deadline.
constexpr auto NFC_FLASH_RESUME_WINDOW = std::chrono::minutes {30};
// After a flash, how often and how many times to look for a pad that has not come back yet.
constexpr auto NFC_REATTACH_RETRY = std::chrono::seconds {10};
constexpr int NFC_REATTACH_ATTEMPTS = 30;

/** nfc_flash::Host over callbacks, so the routine needs no access to Net's internals. */
class CallbackFlashHost : public nfc_flash::Host
{
public:
    std::function<bool()> stoppingFn;
    std::function<bool()> idleFn;
    std::function<void(const std::string &, nfc_flash::Stage)> stageFn;
    std::function<bool(const std::string &, const std::filesystem::path &, uint64_t)> downloadFn;

    bool stopping() override { return stoppingFn(); }
    bool idle() override { return idleFn(); }
    bool sleepFor(std::chrono::milliseconds duration) override
    {
        constexpr auto SLICE = std::chrono::milliseconds {100};
        while (duration.count() > 0 && !stoppingFn()) {
            const auto step = std::min(duration, SLICE);
            std::this_thread::sleep_for(step);
            duration -= step;
        }
        return !stoppingFn();
    }
    std::chrono::system_clock::time_point now() override
    {
        return std::chrono::system_clock::now();
    }
    void stage(const std::string &runId, nfc_flash::Stage stage) override { stageFn(runId, stage); }
    bool download(const std::string &url, const std::filesystem::path &to,
                  uint64_t maxBytes) override
    {
        return downloadFn(url, to, maxBytes);
    }
};

} // namespace

void Net::startNfcFlash(json request)
{
    const auto runId = request.value(JKEY_DIAG_RUN_ID, std::string {});
    if (!runOnNfcThread([this, request = std::move(request)] { runNfcFlash(request); })) {
        WRN("NFC flash run_id={}: another flash of the pad is running", runId);
        submitProbeFlashResult(
                runId,
                nfc_flash::resultJson({nfc_flash::Status::Failed, nfc_flash::Stage::IdleCheck,
                                       nfc_flash::Failure::Busy})
                        .dump(),
                {});
    }
}

bool Net::runOnNfcThread(std::function<void()> work)
{
    std::lock_guard<std::mutex> lock(m_nfcThreadMutex);
    if (m_stop) {
        return false;
    }
    if (m_nfcThread.joinable()) {
        if (!m_nfcThreadDone) {
            return false;
        }
        m_nfcThread.join();
    }
    m_nfcThreadDone = false;
    m_nfcThread = std::thread([this, work = std::move(work)] {
        try {
            work();
        } catch (const std::exception &e) {
            ERR("NFC flash: {}", e.what());
        } catch (...) {
            ERR("NFC flash: unknown error");
        }
        m_nfcThreadDone = true;
    });
    return true;
}

void Net::joinNfcThread()
{
    std::lock_guard<std::mutex> lock(m_nfcThreadMutex);
    if (m_nfcThread.joinable()) {
        m_nfcThread.join();
    }
}

bool Net::withNfcFlasher(const std::function<void(nfc_flash::Flasher &)> &body)
{
    CallbackFlashHost host;
    host.stoppingFn = [this] { return m_stop.load(); };
    host.idleFn = [this] { return nfcFlashIdle(); };
    host.stageFn = [this](const std::string &runId, nfc_flash::Stage stage) {
        submitProbeFlashStage(runId, json {{JKEY_PF_STAGE, nfc_flash::stageName(stage)}}.dump(),
                              {});
    };
    host.downloadFn = [this](const std::string &url, const std::filesystem::path &to,
                             uint64_t maxBytes) {
        DownloadOptions options;
        options.maxBytes = maxBytes;
        options.given = true;
        bool ok = false;
        downloadWithOptions(
                false,
                [&ok](Error error, const std::string &reply) {
                    ok = error == Error::Success;
                    if (!ok) {
                        WRN("NFC flash: image download failed: {}", reply);
                    }
                },
                url, to.string(), {}, options);
        return ok;
    };
    nfc_flash::SdkPad pad {m_probesManager};
    const nfc_flash::RecordStore store {nfc_flash::RecordStore::defaultDirs()};
    nfc_flash::Flasher flasher {host, pad, store};

    // A run can outlive its one-flash hold, so a second one must not start beside it.
    if (m_nfcFlashRunning.exchange(true)) {
        return false;
    }
    struct ClearOnExit {
        std::atomic<bool> &flag;
        ~ClearOnExit() { flag = false; }
    } clear {m_nfcFlashRunning};
    body(flasher);
    return true;
}

void Net::reattachNfc()
{
    if (!m_probesManager || m_stop) {
        return;
    }
    m_probesManager->rescanNfc();
    if (!m_probesManager->hasNfc()) {
        if (m_nfcReattachLeft.fetch_sub(1) > 0) {
            // A pad back from BOOTSEL, or power cycled out of it, can take a while to enumerate.
            m_worker.startTimer(Worker::Timer::NfcReattach, NFC_REATTACH_RETRY,
                                [this] { m_worker.post([this] { reattachNfc(); }); });
        } else if (m_isNfcCapable.exchange(false)) {
            WRN("NFC probe not found again after a flash; NFC is off until it is");
            m_worker.stopTimer(Worker::Timer::NfcCheckTag);
            updateScorbitronObject({{JKEY_SOBJ_NFC_CAPABLE, false}}, "nfc capable");
        }
    } else if (!m_isNfcCapable.exchange(true)) {
        // Absent at startup (in BOOTSEL, say) and back now: what setProbesManager would have run
        INF("NFC probe found after a flash");
        m_nfcRetag = false;
        updateScorbitronObject({{JKEY_SOBJ_NFC_CAPABLE, true}}, "nfc capable");
        startNfcCheckTimer();
        checkNfcBootReason();
        createNfcNonces(); // skipped at connect while not capable; its reply programs the tag
    } else if (m_nfcRetag.exchange(false)) {
        // A rebooted pad comes back with no tag programmed
        m_worker.post([this] { setNfcTag(); });
    }
    refreshNfcFirmware();
    refreshNfcFlashable();
}

void Net::runNfcFlash(const json &request)
{
    nfc_flash::Request flash;
    try {
        flash.runId = request.at(JKEY_DIAG_RUN_ID).get<std::string>();
        flash.targetBuild = request.at(JKEY_PF_TARGET_BUILD).get<uint64_t>();
        flash.sha256 = toLowerAscii(request.at(JKEY_PF_SHA256).get<std::string>());
        flash.size = request.at(JKEY_PF_SIZE).get<uint64_t>();
        flash.deadline = parseProbeFlashDeadline(
                request.at(JKEY_PF_DEADLINE).get_ref<const std::string &>());
        // Bounded as the one-flash guard is, so the guard cannot expire while this run waits.
        if (const auto horizon = std::chrono::system_clock::now() + PROBE_FLASH_DEADLINE_HORIZON;
            flash.deadline && *flash.deadline > horizon) {
            flash.deadline = horizon;
        }
        flash.imageUrl = request.at(JKEY_PF_IMAGE_URL).get<std::string>();
    } catch (const std::exception &e) {
        ERR("NFC flash: bad request: {}", e.what());
        return;
    }

    using nfc_flash::Failure;
    using nfc_flash::Outcome;
    using nfc_flash::Stage;
    using nfc_flash::Status;
    std::optional<Outcome> outcome;
    try {
        if (!m_probesManager) {
            outcome = Outcome {Status::Failed, Stage::IdleCheck, Failure::ProbeLost};
        } else if (!withNfcFlasher([&](nfc_flash::Flasher &f) { outcome = f.run(flash); })) {
            WRN("NFC flash run_id={}: another flash of the pad is running", flash.runId);
            outcome = Outcome {Status::Failed, Stage::IdleCheck, Failure::Busy};
        }
    } catch (const std::exception &e) {
        // Never into the worker, and so the host: a record already committed resumes next start.
        ERR("NFC flash run_id={}: {}", flash.runId, e.what());
        outcome = Outcome {Status::Failed, Stage::IdleCheck, Failure::Internal};
    }
    if (!outcome) {
        WRN("NFC flash run_id={}: stopped with the pad in BOOTSEL; the next start resumes it",
            flash.runId);
        return;
    }
    const auto result = nfc_flash::resultJson(*outcome);
    INF("NFC flash run_id={}: {}", flash.runId, result.dump());
    submitNfcFlashResult(flash.runId, result);
    m_nfcReattachLeft = NFC_REATTACH_ATTEMPTS;
    m_nfcRetag = true;
    reattachNfc();
}

void Net::resumeNfcFlash()
{
    const auto pending = nfc_flash::RecordStore {nfc_flash::RecordStore::defaultDirs()}.load();
    // After the resume, which a stuck pad needs first. Only a run the resume reported afresh is
    // skipped: one it left for the next start still has its kept result to deliver.
    std::string reported;
    const auto resendKept = [&] { resendKeptNfcFlashResults(reported); };
    if (!pending || !m_probesManager) {
        resendKept();
        return;
    }
    // The unit is busy with this run until it is finished, but only once the run is ours: a run
    // another process finishes first must not leave a hold here. A flash accepted meanwhile owns
    // the unit, so the resume waits for the next start rather than run beside it.
    const auto claimed = [this](const std::string &runId) {
        bool ours = false;
        {
            std::lock_guard<std::mutex> lock(m_probeFlashMutex);
            if (!m_probeFlashRunId) {
                m_probeFlashRunId = runId;
                m_probeFlashRunExpires = std::chrono::steady_clock::now() + NFC_FLASH_RESUME_WINDOW;
            }
            ours = m_probeFlashRunId == runId;
        }
        if (ours) {
            markProbeFlashRunSeen(runId); // a redelivery of the resumed run must not restart it
        }
        return ours;
    };
    std::optional<nfc_flash::Flasher::Resumed> resumed;
    try {
        withNfcFlasher([&](nfc_flash::Flasher &flasher) { resumed = flasher.resume(claimed); });
    } catch (const std::exception &e) {
        ERR("NFC flash: resume failed, record kept for the next start: {}", e.what());
    }
    if (resumed) {
        const auto result = nfc_flash::resultJson(resumed->outcome);
        INF("NFC flash run_id={}: resumed, {}", resumed->runId, result.dump());
        submitNfcFlashResult(resumed->runId, result);
        reported = resumed->runId;
        m_nfcRetag = true;
    }
    m_nfcReattachLeft = NFC_REATTACH_ATTEMPTS;
    reattachNfc();
    resendKept();
}

nfc_flash::RecordStore Net::nfcResultStore() const
{
    return nfc_flash::RecordStore {m_nfcStateDirs.empty() ? nfc_flash::RecordStore::defaultDirs()
                                                          : m_nfcStateDirs};
}

void Net::submitNfcFlashResult(const std::string &runId, const nlohmann::json &result)
{
    const auto run = toLowerAscii(runId);
    if (!nfcResultStore().keepResult(run, result.dump())) {
        WRN("NFC flash run_id={}: result not written down; a restart before it is sent loses it",
            run);
    }
    sendKeptNfcFlashResult(run, result.dump());
}

void Net::sendKeptNfcFlashResult(const std::string &runId, const std::string &body)
{
    // Only an answer that a retry cannot change settles it; running out of attempts or stopping
    // leaves the file for the next start.
    submitProbeFlashResult(
            runId, body,
            [store = nfcResultStore(), runId](Error error, int httpStatus, const std::string &) {
                if (!isProbeFlashResultRetryable(error, httpStatus)) {
                    store.dropResult(runId);
                }
            });
}

void Net::resendKeptNfcFlashResults(const std::string &skipRunId)
{
    const auto skip = toLowerAscii(skipRunId);
    try {
        // Not written again: the file's age, which bounds how long it is kept, is the run's.
        for (const auto &kept : nfcResultStore().pendingResults()) {
            if (kept.runId == skip) {
                continue;
            }
            INF("NFC flash run_id={}: resending the result an earlier start did not deliver",
                kept.runId);
            sendKeptNfcFlashResult(kept.runId, kept.body);
        }
    } catch (const std::exception &e) {
        ERR("NFC flash: kept results not resent: {}", e.what());
    }
}

void Net::refreshNfcFlashable()
{
    if (!SDK_NFC_FLASH_ROUTINE || !m_probesManager || m_nfcFlashRunning) {
        return; // mid-flash the pad reads as absent, which says nothing about access
    }
    const bool flashable = nfc_flash::nfcFlashable(*m_probesManager);
    if (m_nfcFlashRunning) {
        return; // a flash began while the pad was read
    }
    if (flashable == m_nfcFlashable.exchange(flashable)) {
        return;
    }
    INF("NFC flash: this process can {}flash the pad", flashable ? "" : "no longer ");
    const auto probes = probeFlashProbes();
    updateScorbitronObject({{JKEY_SOBJ_PROBE_FLASH_CAPABLE, !probes.empty()},
                            {JKEY_SOBJ_PROBE_FLASH_PROBES, probes}},
                           "probe flash probes");
}

bool Net::nfcFlashIdle()
{
    {
        std::scoped_lock lock(m_gameSessionsMutex);
        for (const auto &[id, session] : m_gameSessions) {
            if (session.gameData.isGameActive) {
                return false;
            }
        }
    }
    const auto since = std::max(m_lastGameActivity.load(), m_createdAt);
    return std::chrono::steady_clock::now() - since >= NFC_FLASH_IDLE_REQUIRED;
}

void Net::submitProbeFlashStage(const std::string &runId, const std::string &stageJson,
                                HttpStatusCallback callback)
{
    auto stage = json::parse(stageJson, nullptr, false);
    if (!isUuid(runId) || stage.is_discarded() || !stage.is_object()) {
        WRN("DIAG: probe flash stage not sent: invalid run_id or stage JSON");
        if (callback) {
            callback(Error::Unknown, 0, "invalid run_id or stage_json");
        }
        return;
    }
    if (!stage.contains(JKEY_PF_AT)) {
        stage[JKEY_PF_AT] = to_iso8601(std::chrono::system_clock::now());
    }
    postProbeFlash(URL_DIAGNOSTICS_PROBE_FLASH_STAGE_PATH, toLowerAscii(runId), stage.dump(),
                   std::move(callback));
}

void Net::submitProbeFlashResult(const std::string &runId, const std::string &resultJson,
                                 HttpStatusCallback callback)
{
    const auto result = json::parse(resultJson, nullptr, false);
    if (!isUuid(runId) || result.is_discarded() || !result.is_object()) {
        WRN("DIAG: probe flash result not sent: invalid run_id or result JSON");
        if (callback) {
            callback(Error::Unknown, 0, "invalid run_id or result_json");
        }
        return;
    }
    const auto run = toLowerAscii(runId);
    {
        std::lock_guard<std::mutex> lock(m_probeFlashMutex);
        if (m_probeFlashRunId == run) {
            m_probeFlashRunId.reset();
        }
    }
    sendProbeFlashResult(run, result, std::move(callback));
}

void Net::submitPrepareStep(const std::string &runId, const std::string &stepJson,
                            HttpStatusCallback callback)
{
    const auto step = json::parse(stepJson, nullptr, false);
    if (!isUuid(runId) || step.is_discarded() || !step.is_object()) {
        WRN("DIAG: Prepare step not sent: invalid run_id or step JSON");
        if (callback) {
            callback(Error::Unknown, 0, "invalid run_id or step_json");
        }
        return;
    }
    const auto run = toLowerAscii(runId);
    const auto now = std::chrono::steady_clock::now();
    const auto giveUpAt = prepareGiveUpAt(run); // before the queue's lock: never both held
    {
        std::lock_guard<std::mutex> lock(m_probeFlashMutex);
        m_probeFlashResults.push_back({run, step.dump(), 0, now, std::move(callback),
                                       URL_DIAGNOSTICS_PREPARE_STEPS_PATH, giveUpAt, true});
    }
    resendDueProbeFlashResults(now);
}

void Net::sendProbeFlashResult(const std::string &runId, const nlohmann::json &result,
                               HttpStatusCallback callback)
{
    const auto now = std::chrono::steady_clock::now();
    {
        std::lock_guard<std::mutex> lock(m_probeFlashMutex);
        m_probeFlashResults.push_back({runId, result.dump(), 0, now, std::move(callback)});
    }
    // Through the resend pass, so a first send and a retry take the same path
    resendDueProbeFlashResults(now);
}

void Net::resendDueProbeFlashResults(std::chrono::steady_clock::time_point now)
{
    std::vector<PendingProbeFlashResult> due;
    {
        std::lock_guard<std::mutex> lock(m_probeFlashMutex);
        auto split = std::ranges::stable_partition(
                m_probeFlashResults, [now](const auto &pending) { return pending.due > now; });
        due.assign(std::make_move_iterator(split.begin()), std::make_move_iterator(split.end()));
        m_probeFlashResults.erase(split.begin(), split.end());
        armProbeFlashResultRetryLocked(); // for whatever is not due yet
    }
    for (auto &pending : due) {
        // A resend that a late timer or a busy worker held past its run's deadline is not sent:
        // the last answer stands
        if (pending.failures > 0 && pending.giveUpAt && now >= *pending.giveUpAt) {
            WRN("API Prepare step: run_id={} expired before its resend, http status: {}",
                pending.runId, pending.lastStatus);
            if (pending.callback) {
                pending.callback(pending.lastError, pending.lastStatus, pending.lastReply);
            }
            continue;
        }
        auto body = pending.body;
        const auto runId = pending.runId;
        const auto *path = pending.path;
        postProbeFlash(path, runId, std::move(body),
                       [this, pending = std::move(pending)](Error error, int httpStatus,
                                                            const std::string &reply) mutable {
                           probeFlashResultAnswered(std::move(pending), error, httpStatus, reply);
                       });
    }
}

void Net::probeFlashResultAnswered(PendingProbeFlashResult pending, Error error, int httpStatus,
                                   const std::string &reply)
{
    constexpr int MAX_ATTEMPTS = 30; // about 2 h at the 5 min cap
    const auto *what = pending.prepareStep ? "Prepare step" : "probe flash result";
    ++pending.failures;
    const auto wait = probeFlashResultBackoff(pending.failures);
    // A run's deadline, when known, bounds the resends instead of the attempt count
    const bool outOfTime = pending.giveUpAt
                                 ? std::chrono::steady_clock::now() + wait > *pending.giveUpAt
                                 : pending.failures >= MAX_ATTEMPTS;
    // Stopping ends retries too: a timer armed after the worker cancelled its timers would hold
    // the shutdown until it fired.
    if (!isProbeFlashResultRetryable(error, httpStatus) || outOfTime || m_stop) {
        if (error == Error::Success) {
            INF("API {}: ok, run_id={}, http status: {}", what, pending.runId, httpStatus);
        } else {
            WRN("API {}: final failure, run_id={}, http status: {}, attempts: {}, reply: {}", what,
                pending.runId, httpStatus, pending.failures, reply);
        }
        if (pending.callback) {
            pending.callback(error, httpStatus, reply);
        }
        return;
    }

    WRN("API {}: run_id={}, http status: {}, resending in {}s", what, pending.runId, httpStatus,
        wait.count());
    {
        // Checked again under the lock: shutdown may have begun since the check above, and once
        // the destructor has passed its barrier nothing may be queued or armed any more.
        std::lock_guard<std::mutex> lock(m_probeFlashMutex);
        if (!m_stop) {
            pending.due = std::chrono::steady_clock::now() + wait;
            pending.lastError = error;
            pending.lastStatus = httpStatus;
            pending.lastReply = reply;
            m_probeFlashResults.push_back(std::move(pending));
            armProbeFlashResultRetryLocked();
            return;
        }
    }
    WRN("API {}: run_id={} not resent, the SDK is stopping", what, pending.runId);
    if (pending.callback) {
        pending.callback(error, httpStatus, reply);
    }
}

void Net::finishPendingProbeFlashResults()
{
    std::vector<PendingProbeFlashResult> pending;
    {
        std::lock_guard<std::mutex> lock(m_probeFlashMutex);
        pending.swap(m_probeFlashResults);
        m_probeFlashRetryAt.reset();
    }
    for (auto &result : pending) {
        WRN("API {}: run_id={} not sent, the SDK is stopping",
            result.prepareStep ? "Prepare step" : "probe flash result", result.runId);
        if (result.callback) {
            result.callback(Error::ApiError, 0, "SDK stopping");
        }
    }
}

void Net::armProbeFlashResultRetryLocked()
{
    if (m_stop || m_probeFlashResults.empty()) {
        m_probeFlashRetryAt.reset();
        return;
    }
    // Always re-armed, never skipped as a repeat: a timer that fired a little early must not
    // leave a result unsent.
    const auto earliest =
            std::ranges::min_element(m_probeFlashResults, {}, &PendingProbeFlashResult::due)->due;
    m_probeFlashRetryAt = earliest;
    m_worker.startTimer(Worker::Timer::ProbeFlashResultRetry,
                        std::max(earliest - std::chrono::steady_clock::now(),
                                 std::chrono::steady_clock::duration::zero()),
                        [this] { resendDueProbeFlashResults(std::chrono::steady_clock::now()); });
}

void Net::postProbeFlash(const char *pathTemplate, const std::string &runId, std::string body,
                         HttpStatusCallback callback)
{
    if (!callback) {
        callback = [](Error, int, const std::string &) {};
    }
    m_worker.post(createPostRequestTask(std::move(callback),
                                        [this, pathTemplate, runId, body = std::move(body)]() {
                                            const auto endpoint =
                                                    url(pathTemplate, fmt::arg(ARG_RUN_ID, runId));
                                            INF("API sending {}: run_id={}, {} bytes",
                                                endpoint.str(), runId, body.size());
                                            return std::make_tuple(endpoint, cpr::Body {body});
                                        },
                                        {
                                                AuthStatus::AuthenticatedUnpaired,
                                                AuthStatus::AuthenticatedPaired,
                                        }));
}

void Net::postWifiCaptureSample(const std::string &runId, const wifi::Sample &sample,
                               std::shared_ptr<std::atomic_bool> runClosed)
{
    m_worker.post(createPostRequestTask(
            [runId, runClosed](Error error, int httpStatus, const std::string &reply) {
                if (error == Error::Success) {
                    INF("API wifi capture sample: ok, run_id={}", runId);
                } else {
                    if (wifiIngestStatusEndsRun(httpStatus) && runClosed) {
                        INF("DIAG: ingest returned {}, retiring capture: run_id={}", httpStatus,
                            runId);
                        runClosed->store(true, std::memory_order_release);
                    }
                    WRN("API wifi capture sample: failed, run_id={}, error code: {}, reply: {}",
                        runId, static_cast<int>(error), reply);
                }
            },
            [this, runId, sample]() {
                // Shape lives in net_util so it can be tested; see buildWifiSamplePayload().
                const auto j = buildWifiSamplePayload(sample);

                const auto endpoint = url(URL_DIAGNOSTICS_WIFI_SAMPLE_PATH, fmt::arg(ARG_RUN_ID, runId));
                INF("API sending wifi capture sample: run_id={}, final={}", runId, sample.isFinal);
                return std::make_tuple(endpoint, cpr::Body {j.dump()});
            }));
}

void Net::postWifiCaptureEvent(const std::string &runId, const wifi::Event &event,
                              std::shared_ptr<std::atomic_bool> runClosed)
{
    m_worker.post(createPostRequestTask(
            [runId, runClosed, kind = event.kind](Error error, int httpStatus,
                                                  const std::string &reply) {
                if (error == Error::Success) {
                    INF("API wifi capture event: ok, run_id={}, kind={}", runId, kind);
                } else {
                    if (wifiIngestStatusEndsRun(httpStatus) && runClosed) {
                        INF("DIAG: ingest returned {}, retiring capture: run_id={}", httpStatus,
                            runId);
                        runClosed->store(true, std::memory_order_release);
                    }
                    WRN("API wifi capture event: failed, run_id={}, kind={}, error code: {}, "
                        "reply: {}",
                        runId, kind, static_cast<int>(error), reply);
                }
            },
            [this, runId, event]() {
                json payload = json::object();
                if (!event.payloadJson.empty()) {
                    try {
                        payload = json::parse(event.payloadJson);
                    } catch (const std::exception &) {
                        payload = event.payloadJson;
                    }
                }

                json j {{JKEY_DIAG_TS, to_iso8601(event.ts)},
                        {JKEY_DIAG_KIND, event.kind},
                        {JKEY_DIAG_PAYLOAD, payload}};
                if (event.reasonCode) {
                    j[JKEY_DIAG_REASON_CODE] = *event.reasonCode;
                }

                const auto endpoint = url(URL_DIAGNOSTICS_WIFI_EVENT_PATH, fmt::arg(ARG_RUN_ID, runId));
                INF("API sending wifi capture event: run_id={}, kind={}", runId, event.kind);
                return std::make_tuple(endpoint, cpr::Body {j.dump()});
            }));
}

void Net::retireNetworkMonitor(const std::string &reason)
{
    std::unique_ptr<wifi::NetworkMonitor> monitor;
    {
        std::scoped_lock lock(m_networkMonitorMutex);
        monitor = std::move(m_networkMonitor);
    }

    if (!monitor) {
        return;
    }

    // Non-blocking; the join happens in the task below.
    monitor->requestStop(reason);

    // task_t is a std::function and needs a copyable callable, hence shared_ptr.
    auto shared = std::shared_ptr<wifi::NetworkMonitor> {std::move(monitor)};

    if (!m_worker.isRunning()) {
        // Nothing would drain a posted task; join here rather than leak the thread.
        shared.reset();
        return;
    }

    m_worker.post([shared]() mutable { shared.reset(); });
}

void Net::noteRestSuccess(const cpr::Header &header)
{
    using namespace std::chrono;

    m_lastRestSuccessSteady.store(
            duration_cast<seconds>(steady_clock::now().time_since_epoch()).count(),
            std::memory_order_relaxed);
    m_restTransportFailures.store(0, std::memory_order_relaxed);

    // The Date header is a free server clock reading on every single REST call, which is what
    // lets the `clock` chip be passive. checkSystemTimeAccuracy() reads the same header but runs
    // exactly once per process and CORRECTS the clock rather than reporting it, so it cannot be
    // reused for a per-sample verdict.
    const auto it = header.find("Date");
    if (it == header.end() || it->second.empty()) {
        return;
    }

    const auto serverEpoch = parseHttpDateToUnixTimestamp(it->second);
    if (serverEpoch <= 0) {
        return;
    }

    // Corrects a wrong device clock from the first server reading that arrives by any path, not
    // only the boot-time noop, which can fail while the network comes up (SB-5609). Before the
    // delta below, so that a corrected clock is not reported as drifted. A reply carrying Age came
    // from a cache, whose Date can be hours old: never set the clock from one.
    if (serverEpoch > MIN_VIABLE_SERVER_TIME && header.find("Age") == header.end()) {
        checkSystemTimeAccuracy(serverEpoch);
    }

    const auto localEpoch = duration_cast<seconds>(system_clock::now().time_since_epoch()).count();
    m_clockDeltaSeconds.store(serverEpoch - localEpoch, std::memory_order_relaxed);
    // RELEASE, paired with the acquire in the provider. These are two separate atomics and the
    // flag publishes the value, so relaxed on both would let the sampler observe the flag set
    // while still reading a stale or zero delta -- and report a synchronised clock on a device
    // whose clock is wrong. Not theoretical on the Scorbitron: ARM is weakly ordered.
    m_haveClockDelta.store(true, std::memory_order_release);
}

void Net::recoverNetworkMonitorState()
{
    if (m_networkMonitorStateRecovered) {
        return;
    }
    m_networkMonitorStateRecovered = true;

    const auto state = wifi::NetworkMonitor::recoverState();
    if (!state || state->deadline <= std::chrono::system_clock::now()) {
        return;
    }

    nlohmann::json payload {
            {"started_at", to_iso8601(state->startedAt)},
            {"deadline", to_iso8601(state->deadline)},
            {"now", to_iso8601(std::chrono::system_clock::now())},
    };
    wifi::Event event;
    event.kind = "scorbitd_restart";
    event.payloadJson = payload.dump();
    // No run flag: this fires once on restart for a run that is already over, and
    // a 410 here is expected rather than something to retire.
    postWifiCaptureEvent(state->runId, event, nullptr);
}

void Net::scheduleDelayedOnWorker(std::chrono::steady_clock::duration delay,
                                  std::function<void()> fn)
{
    m_worker.stopTimer(Worker::Timer::ModeExpiry);
    m_worker.startTimer(Worker::Timer::ModeExpiry, delay, std::move(fn));
}

void Net::cancelModeExpiryTimer()
{
    m_worker.stopTimer(Worker::Timer::ModeExpiry);
}

void Net::fetchAchievementDefinitions(std::string etag, ApiReplyCallback callback)
{
    auto receivedEtag = std::make_shared<std::string>();

    auto replyCallback = [callback = std::move(callback), receivedEtag](Error error, int httpStatus,
                                                                        const std::string &reply) {
        if (error != Error::Success) {
            WRN("API achievement definitions: failed, error code: {}, status: {}, reply: {}",
                static_cast<int>(error), httpStatus, reply);
        } else if (httpStatus == 304) {
            INF("API achievement definitions: not modified");
        } else {
            INF("API achievement definitions: ok, status: {}, etag: {}, {} bytes", httpStatus,
                *receivedEtag, reply.size());
        }
        callback(ApiReply {error, httpStatus, reply, *receivedEtag});
    };

    auto deferredSetup = [this, etag] {
        INF("API fetching achievement definitions, etag: {}", etag.empty() ? "none" : etag);
        return std::make_tuple(url(URL_ACHIEVEMENTS_DEFINITIONS), cpr::Parameters {});
    };

    m_worker.post(createHttpRequestTask(
            REST_GET, HttpStatusCallback {std::move(replyCallback)}, std::move(deferredSetup),
            [this, etag = std::move(etag),
             receivedEtag](const cpr::Url &url, const cpr::Parameters &params, cpr::Header header,
                           const cpr::Timeout &timeout, bool /*resilient*/) {
                if (!etag.empty()) {
                    header[HDR_KEY_IF_NONE_MATCH] = etag;
                }
                auto r =
                        HttpSessionPool::instance().Get(url, params, header, timeout, sslOptions());
                if (const auto it = r.header.find(HDR_KEY_ETAG); it != r.header.end()) {
                    *receivedEtag = it->second;
                }
                return r;
            }));
}

void Net::fetchAchievementProgress(std::string userId, ApiReplyCallback callback)
{
    auto replyCallback = [callback = std::move(callback), userId](Error error, int httpStatus,
                                                                  const std::string &reply) {
        if (error == Error::Success) {
            INF("API achievement progress: ok, user_id={}, {}", userId, reply);
        } else {
            WRN("API achievement progress: failed, user_id={}, error code: {}, status: {}, "
                "reply: {}",
                userId, static_cast<int>(error), httpStatus, reply);
        }
        callback(ApiReply {error, httpStatus, reply, {}});
    };

    auto deferredSetup = [this, userId = std::move(userId)] {
        INF("API fetching achievement progress, user_id={}", userId);
        return std::make_tuple(url(URL_ACHIEVEMENTS_PROGRESS),
                               cpr::Parameters {{QUERY_ACHIEVEMENTS_USER_ID, userId}});
    };

    m_worker.post(createHttpRequestTask(
            REST_GET, HttpStatusCallback {std::move(replyCallback)}, std::move(deferredSetup),
            [this](const cpr::Url &url, const cpr::Parameters &params, const cpr::Header &header,
                   const cpr::Timeout &timeout, bool /*resilient*/) {
                return HttpSessionPool::instance().Get(url, params, header, timeout, sslOptions());
            }));
}

void Net::postAchievementReport(std::string body, ApiReplyCallback callback)
{
    auto replyCallback = [callback = std::move(callback)](Error error, int httpStatus,
                                                          const std::string &reply) {
        if (error == Error::Success) {
            INF("API achievement report: ok, {}", reply);
        } else {
            WRN("API achievement report: failed, error code: {}, status: {}, reply: {}",
                static_cast<int>(error), httpStatus, reply);
        }
        callback(ApiReply {error, httpStatus, reply, {}});
    };

    auto deferredSetup = [this, body = std::move(body)] {
        INF("API sending achievement report: {}", body);
        return std::make_tuple(url(URL_ACHIEVEMENTS_REPORT), cpr::Body {body});
    };

    m_worker.post(createPostRequestTask(HttpStatusCallback {std::move(replyCallback)},
                                        std::move(deferredSetup)));
}

void Net::downloadAchievementArtwork(std::string url, VectorCallback callback)
{
    // downloadBuffer() formats the URL as an endpoint: a root-relative media path is joined to the
    // API host, and a literal brace must survive the formatting
    if (url.starts_with('/')) {
        url.erase(0, 1);
    }
    std::string endpoint;
    endpoint.reserve(url.size());
    for (const char c : url) {
        endpoint += c;
        if (c == '{' || c == '}') {
            endpoint += c;
        }
    }

    // A signed storage URL carries its credentials in the query: only the elided form is logged
    INF("API downloading achievement artwork {}", elideUrl(url));
    downloadBuffer(true,
                   [callback = std::move(callback),
                    url = elideUrl(url)](Error error, const std::vector<uint8_t> &data) {
                       if (error == Error::Success) {
                           INF("API achievement artwork: ok, {}, {} bytes", url, data.size());
                       } else {
                           // The download task logged the status
                           WRN("API achievement artwork: failed, {}, error code: {}", url,
                               static_cast<int>(error));
                       }
                       callback(error, data);
                   },
                   endpoint, 0, {});
}

void Net::scheduleAchievementRetry(std::chrono::steady_clock::duration delay,
                                   std::function<void()> fn)
{
    m_worker.stopTimer(Worker::Timer::AchievementRetry);
    m_worker.startTimer(Worker::Timer::AchievementRetry, delay, std::move(fn));
}

void Net::scheduleDefinitionsRevalidation(std::chrono::steady_clock::duration delay,
                                          std::function<void()> fn)
{
    m_worker.stopTimer(Worker::Timer::AchievementDefinitions);
    m_worker.startTimer(Worker::Timer::AchievementDefinitions, delay, std::move(fn));
}

bool Net::isClockSynchronised() const
{
    // ACQUIRE, paired with the release in noteRestSuccess(), as in the dependency provider
    return m_haveClockDelta.load(std::memory_order_acquire)
        && std::abs(m_clockDeltaSeconds.load(std::memory_order_relaxed))
                   <= MAX_SYSTEM_TIME_DRIFT_SECONDS;
}

void Net::publishEvent(EventPtr event)
{
    m_eventManager->push(std::move(event));
}

void Net::setPlayersChangedCallback(PlayersChangedCallback callback)
{
    std::scoped_lock lock(m_playersChangedCallbackMutex);
    m_playersChangedCallback = std::move(callback);
}

void Net::setTokenRefreshedCallback(TokenRefreshedCallback callback)
{
    std::scoped_lock lock(m_tokenRefreshedCallbackMutex);
    m_tokenRefreshedCallback = std::move(callback);
}

void Net::setCompetitionGoalCallback(CompetitionGoalCallback callback)
{
    std::scoped_lock lock(m_competitionGoalCallbackMutex);
    m_competitionGoalCallback = std::move(callback);
}

void Net::setAttemptReleaseCallback(AttemptReleaseCallback callback)
{
    std::scoped_lock lock(m_attemptReleaseCallbackMutex);
    m_attemptReleaseCallback = std::move(callback);
}

void Net::setSessionPlayersCallback(SessionPlayersCallback callback)
{
    std::scoped_lock lock(m_sessionPlayersCallbackMutex);
    m_sessionPlayersCallback = std::move(callback);
}

void Net::handleCompetitionGoal(const json &payload)
{
    // Refused whole, never installed with a part skipped. Only logged: the host hears of a goal
    // once Scorbit has confirmed it is installed.
    std::string error;
    auto goal = competitions::parseGoal(payload, error);
    if (!goal) {
        WRN("API-CF competition.goal refused: {}", error);
        return;
    }

    INF("API-CF competition.goal for attempt {}", goal->identity.attempt);
    std::scoped_lock lock(m_competitionGoalCallbackMutex);
    if (m_competitionGoalCallback) {
        m_competitionGoalCallback(std::move(*goal));
    } else {
        WRN("API-CF competition.goal refused: nothing installs competition goals");
    }
}

void Net::handleAttemptControl(const json &payload)
{
    std::string error;
    auto release = competitions::parseAttemptControl(payload, error);
    if (!release) {
        WRN("API-CF competition.attempt_control refused: {}", error);
        return;
    }

    INF("API-CF competition.attempt_control release {} for attempt {}", release->control,
        release->identity.attempt);
    std::scoped_lock lock(m_attemptReleaseCallbackMutex);
    if (m_attemptReleaseCallback) {
        m_attemptReleaseCallback(std::move(*release));
    } else {
        WRN("API-CF competition.attempt_control refused: nothing applies releases");
    }
}

void Net::postCompetitionMessage(competitions::MessageKind kind, std::string body,
                                 ApiReplyCallback callback)
{
    const auto *endpoint = competitions::kindInfo(kind).endpoint;
    auto replyCallback = [callback = std::move(callback), endpoint](Error error, int httpStatus,
                                                                    const std::string &reply) {
        if (error == Error::Success) {
            INF("API {}: ok, {}", endpoint, reply);
        } else {
            WRN("API {}: failed, error code: {}, status: {}, reply: {}", endpoint,
                static_cast<int>(error), httpStatus, reply);
        }
        callback(ApiReply {error, httpStatus, reply, {}});
    };

    auto deferredSetup = [this, endpoint, body = std::move(body)] {
        INF("API sending {}: {}", endpoint, body);
        return std::make_tuple(url(endpoint), cpr::Body {body});
    };

    m_worker.post(createPostRequestTask(HttpStatusCallback {std::move(replyCallback)},
                                        std::move(deferredSetup)));
}

void Net::scheduleCompetitionRetry(std::chrono::steady_clock::duration delay,
                                   std::function<void()> fn)
{
    m_worker.stopTimer(Worker::Timer::CompetitionRetry);
    m_worker.startTimer(Worker::Timer::CompetitionRetry, delay, std::move(fn));
}

void Net::uploadDiagnostics(std::vector<std::string> logPaths,
                            std::vector<std::string> recordingPaths, std::string logString,
                            std::optional<std::uint64_t> requestGeneration)
{
    m_worker.post([this, logPaths = std::move(logPaths), recordingPaths = std::move(recordingPaths),
                   logString = std::move(logString), requestGeneration]() mutable {
        INF("API diagnostics upload: starting");

        std::vector<ArchiveFileEntry> archiveFiles;
        std::vector<ArchiveMemoryEntry> archiveMemory;

        auto filterPaths = [](std::vector<std::string> &paths, size_t maxCount, uintmax_t maxSize,
                              const char *label) {
            if (paths.size() > maxCount) {
                WRN("Diagnostics: truncating {} from {} to {}", label, paths.size(), maxCount);
                paths.resize(maxCount);
            }
            std::erase_if(paths, [maxSize, label](const std::string &path) {
                try {
                    if (!fs::exists(path)) {
                        WRN("Diagnostics: {} file does not exist, skipping: {}", label, path);
                        return true;
                    }
                    const auto size = fs::file_size(path);
                    if (size > maxSize) {
                        WRN("Diagnostics: {} file too large ({} bytes), skipping: {}", label, size,
                            path);
                        return true;
                    }
                } catch (const fs::filesystem_error &e) {
                    WRN("Diagnostics: error checking {} file, skipping: {}: {}", label, path,
                        e.what());
                    return true;
                }
                return false;
            });
        };

        filterPaths(logPaths, DIAG_MAX_LOGS, DIAG_MAX_LOG_SIZE, "log");
        filterPaths(recordingPaths, DIAG_MAX_RECORDINGS, DIAG_MAX_RECORDING_SIZE, "recording");

        for (const auto &path : logPaths) {
            const auto filename = fs::path(path).filename().string();
            archiveFiles.push_back({"logs/" + filename, path});
        }

        for (const auto &path : recordingPaths) {
            const auto filename = fs::path(path).filename().string();
            archiveFiles.push_back({"recordings/" + filename, path});
        }

        if (!logString.empty()) {
            if (logString.size() > DIAG_MAX_LOG_STRING_SIZE) {
                WRN("Diagnostics: log string too large ({} bytes), truncating to {} bytes",
                    logString.size(), DIAG_MAX_LOG_STRING_SIZE);
                logString.resize(DIAG_MAX_LOG_STRING_SIZE);
            }
            archiveMemory.push_back({"logs/extra.log", std::move(logString)});
        }

        if (archiveFiles.empty() && archiveMemory.empty()) {
            WRN("Diagnostics: no files to upload");
            m_eventManager->push(std::make_shared<DiagnosticsUploadedEvent>(false));
            return;
        }

        {
            std::string listing;
            for (const auto &f : archiveFiles) {
                if (!listing.empty()) {
                    listing += ", ";
                }
                listing += fmt::format("{} <- {}", f.archivePath, f.sourcePath);
            }
            for (const auto &m : archiveMemory) {
                if (!listing.empty()) {
                    listing += ", ";
                }
                listing += fmt::format("{} (in-memory, {} bytes)", m.archivePath, m.data.size());
            }
            INF("Diagnostics: archive will include: {}", listing);
        }

        const auto tempDir = fs::temp_directory_path();
        const auto unixTimeStamp = std::chrono::duration_cast<std::chrono::seconds>(
                                           std::chrono::system_clock::now().time_since_epoch())
                                           .count();
        const auto archivePath =
                (tempDir / fmt::format("diagnostics_{}.tar.gz", unixTimeStamp)).string();

        if (!createTarGz(archivePath, archiveFiles, archiveMemory)) {
            ERR("Diagnostics: failed to create archive");
            m_eventManager->push(std::make_shared<DiagnosticsUploadedEvent>(false));
            return;
        }

        INF("API diagnostics archive created: {}", archivePath);

        if (!fs::exists(archivePath)) {
            ERR("Diagnostics: archive missing after creation: {}", archivePath);
            m_eventManager->push(std::make_shared<DiagnosticsUploadedEvent>(false));
            return;
        }

        SafeMultipart multipart {buildDiagnosticsMultipart(archivePath, requestGeneration)};

        auto callback = [this, archivePath](Error error, std::string reply) {
            fs::remove(archivePath);
            if (error == Error::Success) {
                INF("API diagnostics upload: success");
                m_eventManager->push(std::make_shared<DiagnosticsUploadedEvent>(true));
            } else {
                ERR("API diagnostics upload: failed, error code: {}, reply: {}",
                    static_cast<int>(error), reply);
                m_eventManager->push(std::make_shared<DiagnosticsUploadedEvent>(false));
            }
        };

        auto deferredSetup = [this, multipart = std::move(multipart)]() {
            return std::make_tuple(url(URL_SCORBITRON_DIAGNOSTICS), std::move(multipart));
        };

        auto task = createPostMultipartRequestTask(std::move(callback), std::move(deferredSetup));
        task();
    });
}

task_t Net::createAuthenticateTask()
{
    auto attempt = [this]() {
        const auto normalAuthentication = !m_isRefreshingToken;
        std::unique_lock lock(m_authMutex, std::defer_lock);

        if (normalAuthentication) {
            lock.lock();
            if (m_status != AuthStatus::NotAuthenticated) {
                return;
            }
            m_status = AuthStatus::Authenticating;
            m_lastEmittedPairingState.reset();
        }

        m_isRefreshingToken = true;

        // Get server time first - provisioning and authentication both need accurate timestamps
        std::string timestamp;
        for (int i = 0; i < 10 && !m_stop; ++i) {
            INF("API getting noop to retrieve server time...");
            auto noopReply = m_authTransport.noop
                                   ? m_authTransport.noop(cpr::Url {NOOP_URL})
                                   : cpr::Get(cpr::Url {NOOP_URL}, cpr::Timeout {NET_TIMEOUT});
            std::string output =
                    fmt::format("code: {}, reply: {}", noopReply.status_code, noopReply.text);
            output += fmt::format("\nHEADER: [Date: {}]", noopReply.header["Date"]);
            const auto timestampUtc = parseHttpDateToUnixTimestamp(noopReply.header["Date"]);
            INF("API noop timestamp: {}, output {}", timestampUtc, output);
            if (noopReply.status_code >= 200 && noopReply.status_code < 300) {
                // This request does NOT go through createHttpRequestTask(), so the central hook
                // never sees it. Without this call a capture overlapping a token refresh could
                // age rest443 to intermittent while REST was demonstrably working.
                noteRestSuccess(noopReply.header);
            } else if (noopReply.status_code == 0) {
                noteRestTransportFailure(); // outside createHttpRequestTask() too
            }

            if (timestampUtc > MIN_VIABLE_SERVER_TIME) {
                timestamp = std::to_string(timestampUtc);
                // As in noteRestSuccess(): a cached reply's Date can be hours old.
                if (noopReply.header.find("Age") == noopReply.header.end()) {
                    checkSystemTimeAccuracy(timestampUtc);
                }
                break;
            }
            std::this_thread::sleep_for(1s);
        }

        if (timestamp.empty()) {
            // Fallback to local time
            timestamp = std::to_string(std::time(nullptr));
            WRN("API failed to get server time, falling back to local time: {}", timestamp);
        }

        // Resolve keys if we don't have a signer yet (async key resolver path).
        // Resolve keys via the resolver chain (signer, NFC TPM, soft key).
        // Done after obtaining server time so provisioning uses accurate timestamps.
        // With no resolvers left and no signer there is nothing to sign with: the same failure.
        if (!m_signer) {
            const auto resolution = resolveKeys(timestamp);
            if (resolution == KeyResolution::Deferred) {
                // Never falls through to a weaker key (see resolveKeys()); retry with backoff.
                deferAuthentication(normalAuthentication);
                return;
            }
            if (resolution == KeyResolution::Failed) {
                ERR("API there is no functional key to authenticate");
                retryAuthenticationLater(AuthRetryKind::Recheck, !normalAuthentication);
                return;
            }
        }

        bool reprovisioned = false;
        for (int i = 0;; ++i) {
            const auto signature = getSignature(m_signer, m_deviceInfo.uuid, timestamp);
            if (signature.empty()) {
                onEmptySignature(normalAuthentication);
                return;
            }

            // Create json string
            json j {
                    {JKEY_AUTH_PROVIDER, m_deviceInfo.provider},
                    {JKEY_AUTH_UUID, m_deviceInfo.uuid},
                    {JKEY_AUTH_TIMESTAMP, timestamp},
                    {JKEY_AUTH_SIGNATURE, signature},
                    {JKEY_AUTH_SERIAL_NUMBER, 0},
            };

            if (m_fingerprint.hasAny()) {
                j["fingerprint"] = m_fingerprint.toJson();
            }

            const auto payload = j.dump();
            INF("API authenticating to {}", m_hostname);

            // Use custom HTTP request since authentication has special retry logic
            cpr::Header authHeaders {{HDR_KEY_CONTENT_TYPE, HDR_VAL_CONTENT_JSON}};
            if (!m_fingerprintHash.empty()) {
                authHeaders[HDR_KEY_FINGERPRINT_HASH] = m_fingerprintHash;
            }
            auto r = m_authTransport.token
                           ? m_authTransport.token(url(URL_SCORBITRON_TOKEN), cpr::Body {payload},
                                                   authHeaders)
                           : HttpSessionPool::instance().Post(
                                   url(URL_SCORBITRON_TOKEN), cpr::Body {payload}, authHeaders,
                                   cpr::Timeout {NET_TIMEOUT}, sslOptions());

            if (m_stop) {
                onAuthenticationFailed();
                m_isRefreshingToken = false;
                notifyAuthStatusChanged();
                return;
            }
            const bool apiNotFound = r.status_code == 404 && isScorbitronNotFoundReply(r.text);
            // Only a reply showing the api knows this Scorbitron ends a run of not-founds: a token,
            // or a 401/403, which the api gives only after finding it. A 400 (often a stale
            // timestamp, retried in this same attempt), 5xx, 429, foreign 404 or no reply says
            // nothing about the identity.
            if (r.status_code == 200 || r.status_code == 401 || r.status_code == 403) {
                clearApiNotFound();
            }
            if (r.status_code == 0) {
                noteRestTransportFailure(); // outside createHttpRequestTask(), as the noop
            }

            // Check system time and timestamp from response header
            const auto parsedTimestamp = parseHttpDateToUnixTimestamp(r.header["Date"]);
            if (parsedTimestamp > 0) {
                timestamp = std::to_string(parsedTimestamp);
            }

            if (r.status_code == 200) {
                // Also outside createHttpRequestTask() -- see the noop above.
                noteRestSuccess(r.header);
                try {
                    const auto json = json::parse(r.text);
                    const auto token = json.at(JKEY_SCORBITRON_TOKEN).get<std::string>();
                    // A token with no future expiry would cancel the retry below and arm no
                    // refresh, and during a refresh it would replace one that still works. Its
                    // life is judged against the server's clock when the reply carries one, so a
                    // device whose own clock runs ahead does not take every token for expired.
                    const auto expiry = parseJwtExpiration(token);
                    if (!expiry) {
                        throw std::runtime_error("token has no readable expiry");
                    }
                    const auto now = parsedTimestamp > 0
                                           ? system_clock::time_point {seconds {parsedTimestamp}}
                                           : system_clock::now();
                    const auto left = duration_cast<seconds>(*expiry - now);
                    // Under the refresh floor it would expire before its first refresh.
                    if (left <= seconds {AUTH_RETRY_INITIAL_BACKOFF}) {
                        throw std::runtime_error("token has expired or is about to");
                    }
                    {
                        std::unique_lock tokenLock(m_tokenMutex);
                        m_stoken = token;
                        m_tokenDeadline = steady_clock::now() + left;
                    }

                    m_authRetryBackoff = seconds {AUTH_RETRY_INITIAL_BACKOFF}.count();
                    // A retry still pending from an earlier failure would only re-authenticate.
                    if (m_authRetryTimer.stop) {
                        m_authRetryTimer.stop();
                    } else {
                        m_worker.stopTimer(Worker::Timer::AuthRetry);
                    }
                    startTokenRefreshTimer(left); // Start/restart token refresh timer

                    // Recover a heartbeat that onAuthenticationFailed() stopped. Done here rather
                    // than only in initializeConnectionState() because a failure during a token
                    // refresh leaves m_isRefreshingToken set, and the recovering attempt would
                    // then take the refresh branch below and never reach that call.
                    startHeartbeat();

                    // Prime the Centrifugo JWT while we are already on the blocking executor, so
                    // the connect below finds one waiting. Fetching it lazily would leave the
                    // first connect racing this request and failing if it lost.
                    fetchCentrifugoTokenNow();

                    notifyAuthStatusChanged();

                    // SB-6133: only an identity the api accepted; a stray tap pad is not one.
                    // Every refresh too, so a store that failed is retried; an unchanged marker
                    // is not rewritten.
                    if (m_keyIsHardware && m_hardwareKeyMarker) {
                        m_hardwareKeyMarker->record({m_deviceInfo.serialNumber, m_deviceInfo.uuid});
                    }

                    if (normalAuthentication) {
                        clearKeyResolutionDeferral();
                        m_status = AuthStatus::AuthenticatedCheckingPairing;
                        INF("API authentication successful! Checking pairing status...");
                        initializeConnectionState();
                        fetchTableMappings(false); // parks until the pairing is resolved
                    } else {
                        INF("API token refreshed successful!");
                        requestReleaseTrackInfo();

                        std::scoped_lock lock(m_tokenRefreshedCallbackMutex);
                        if (m_tokenRefreshedCallback) {
                            m_tokenRefreshedCallback();
                        }
                    }
                    break;
                } catch (const std::exception &e) {
                    // A garbled 200 is the server misbehaving, not a verdict on the credentials.
                    ERR("Error parsing authentication reply: {}", e.what());
                    retryAuthenticationLater(AuthRetryKind::Transient, !normalAuthentication);
                    return;
                }
            } else if (r.status_code == 400) {
                // Retry with new timestamp parsed from reply header
                INF("API authentication failed: code {}, {}, {}, will retry with new timestamp",
                    r.status_code, r.error.message, r.text);
                if (i < 10) {
                    std::this_thread::sleep_for(1000ms);
                    continue;
                }
            } else if (apiNotFound && !reprovisioned
                       && noteApiNotFound(std::chrono::steady_clock::now())) {
                // The api has kept saying it has no record of this Scorbitron. Whatever comes of
                // re-provisioning (even a failure or a throw after the old key is gone), the
                // identity resolved next gets a window of its own.
                clearApiNotFound();
                if (reprovisionSoftKey(timestamp)) {
                    // Once per attempt, so a fresh identity a lagging api has not seen yet is not
                    // replaced too. Any other 404 falls through, keeping the saved key.
                    reprovisioned = true;
                    if (i < 10) {
                        continue;
                    }
                }
            }

            // Only a 4xx rejection of the credentials themselves (401, 403, or a 4xx not handled
            // above) is reported as a failure and re-checked slowly. Everything else -- no reply,
            // 400/404/408/429, 5xx, and any unexpected 1xx/2xx/3xx or out-of-range status -- is
            // something the server or network may get over, retried on the backoff (SB-5165).
            const auto code = r.status_code;
            // A 404 that leaves the key in place is expected during a deploy or a lagging api, so
            // it warns; only a not-found that outlived re-provisioning is an error.
            if (code == 404 && !(apiNotFound && reprovisioned)) {
                WRN("API authentication failed: code {}, {}", code, r.error.message);
                WRN("{}", r.text);
            } else {
                ERR("API authentication failed: code {}, {}", code, r.error.message);
                ERR("{}", r.text);
            }
            const auto rejected = code >= 400 && code < 500 && code != 400 && code != 404
                               && code != 408 && code != 429;
            if (rejected) {
                retryAuthenticationLater(AuthRetryKind::Recheck, !normalAuthentication);
            } else {
                if (apiNotFound && reprovisioned) {
                    ERR("API authentication: device not found even after re-provisioning");
                } else if (code == 404 && !apiNotFound) {
                    WRN("API authentication: a 404 that is not the api's own; keeping the key");
                }
                retryAuthenticationLater(AuthRetryKind::Transient, !normalAuthentication,
                                         retryAfterDelay(r.header),
                                         code == 429 || (code >= 500 && code < 600));
            }
            return;
        }
    };

    // The worker does not catch, so an exception escaping here would end the host process. Treated
    // as transient: the retry also moves a normal attempt off Authenticating.
    return [this, attempt = std::move(attempt)]() {
        const auto refresh = m_isRefreshingToken.load();
        try {
            attempt();
        } catch (const std::exception &e) {
            ERR("API authentication threw: {}", e.what());
            retryAuthenticationLater(AuthRetryKind::Transient, refresh);
        } catch (...) {
            ERR("API authentication threw an unknown exception");
            retryAuthenticationLater(AuthRetryKind::Transient, refresh);
        }
    };
}

void Net::reauthenticateAfterUnauthorized()
{
    {
        std::scoped_lock lock(m_authMutex);
        if (m_status == AuthStatus::NotAuthenticated || m_status == AuthStatus::Authenticating
            || m_status == AuthStatus::AuthenticationFailed) {
            return;
        }
        m_status = AuthStatus::NotAuthenticated;
    }
    stopTokenRefreshTimer();
    auto auth = createAuthenticateTask();
    auth();
}

void Net::retryAuthenticationLater(AuthRetryKind kind, bool refresh,
                                   std::optional<std::chrono::seconds> retryAfter, bool serverError)
{
    m_isRefreshingToken = false;
    if (m_stop) {
        return;
    }

    // Jitter spreads a fleet that failed together, so it does not come back in synchronised waves
    // when the server recovers.
    const auto r = authRetryRandom();
    // Rounded, not truncated: truncation would never shorten the first 2 s retry at all, leaving
    // the largest synchronised wave unspread.
    const auto shorten = [r](seconds d, double spread) {
        return d
             - seconds {static_cast<seconds::rep>(
                     std::llround(static_cast<double>(d.count()) * spread * r))};
    };

    auto delay = shorten(seconds {AUTH_RECHECK_AFTER_REJECTION}, AUTH_RECHECK_JITTER);
    if (kind != AuthRetryKind::Recheck) {
        // An overloaded or failing server backs off further than a device that simply got no reply.
        const auto cap = serverError ? seconds {AUTH_RETRY_MAX_BACKOFF_SERVER_ERROR}
                                     : seconds {AUTH_RETRY_MAX_BACKOFF};
        auto current = m_authRetryBackoff.load();
        while (!m_authRetryBackoff.compare_exchange_weak(current,
                                                         std::min(current * 2, cap.count()))) { }
        // Clamped here too, not only in what is stored: after server errors raised the backoff, a
        // failure of the other class must not wait longer than its own cap.
        delay = shorten(std::min(seconds {current}, cap), AUTH_RETRY_JITTER);
        if (retryAfter) {
            // Never earlier than the server asked; spread later than it instead.
            const auto asked = std::min<seconds>(*retryAfter, AUTH_RETRY_AFTER_MAX);
            const auto spread = seconds {static_cast<seconds::rep>(
                    static_cast<double>(asked.count()) * AUTH_RETRY_AFTER_JITTER * r)};
            delay = std::max(delay, std::min<seconds>(asked + spread, AUTH_RETRY_AFTER_MAX));
        }
    }

    // A refresh keeps the session it has while its token is still good, even on a rejection: an
    // edge 403 can be transient. It must not outlive the token, though: the retry runs no later
    // than the expiry and then falls back to a normal authentication, where a real rejection is
    // reported.
    if (refresh) {
        delay = std::min(delay, std::max(0s, getTimeUntilTokenExpiration().value_or(0s)));
    } else if (kind == AuthRetryKind::Transient) {
        m_status = AuthStatus::NotAuthenticated;
        notifyAuthStatusChanged();
    } else {
        onAuthenticationFailed();
        stopTokenRefreshTimer();
        notifyAuthStatusChanged();
    }

    WRN("API {} will be retried in {}s", refresh ? "token refresh" : "authentication",
        delay.count());

    armAuthRetry(kind, delay);
}

double Net::authRetryRandom() const
{
    if (m_authRetryTimer.random) {
        return m_authRetryTimer.random();
    }
    thread_local std::mt19937 generator {std::random_device {}()};
    return std::uniform_real_distribution<double> {0.0, 1.0}(generator);
}

void Net::armAuthRetry(AuthRetryKind kind, std::chrono::seconds delay)
{
    auto retry = [this, kind] { runAuthRetry(kind); };
    if (m_authRetryTimer.start) {
        m_authRetryTimer.start(kind, delay, std::move(retry));
        return;
    }
    m_worker.startTimer(Worker::Timer::AuthRetry, delay, std::move(retry));
}

void Net::runAuthRetry(AuthRetryKind kind)
{
    if (m_stop) {
        return;
    }

    // Runs on the async executor, which must not block. A busy lock is not proof that an
    // authentication is under way (other paths take it briefly), so try again shortly rather than
    // drop the retry: an authentication that is under way replaces or cancels this timer anyway.
    std::unique_lock lock(m_authMutex, std::try_to_lock);
    if (!lock.owns_lock()) {
        DBG("API authentication lock busy, retrying in {}s", AUTH_RETRY_BUSY_DELAY.count());
        armAuthRetry(kind, AUTH_RETRY_BUSY_DELAY);
        return;
    }

    auto tokenExpired = false;
    if (m_status == AuthStatus::AuthenticationFailed) {
        m_status = AuthStatus::NotAuthenticated; // as rearmAuthAfterFailure()
    } else if (isAuthenticated() || m_status == AuthStatus::AuthenticatedCheckingPairing) {
        const auto left = getTimeUntilTokenExpiration();
        tokenExpired = !left || *left <= 0s;
        if (tokenExpired) {
            m_status = AuthStatus::NotAuthenticated;
        } else {
            m_isRefreshingToken = true;
        }
    }
    lock.unlock();

    if (tokenExpired) {
        WRN("API token expired before it could be refreshed, authenticating again");
        stopTokenRefreshTimer();
        // The session is gone: no keepalive until an authentication succeeds and restarts it,
        // however long that takes.
        stopHeartbeat();
        notifyAuthStatusChanged();
    }
    authenticate();
}

task_t Net::updateConfigTask(const std::string &type, const std::string &version, bool installed,
                             std::optional<std::string> log, HttpStatusCallback callback)
{
    // Wrapped as an HttpStatusCallback, not left as a bare lambda: that is what selects the
    // status-carrying path through createHttpRequestTask.
    HttpStatusCallback replyCallback = [this, type,
                                        callback = std::move(callback)](Error error, int httpStatus,
                                                                        const std::string &reply) {
        // createHttpRequestTask invokes this exactly once on every terminal path — success,
        // API error, and the auth gate giving up — which makes it the one place that can
        // reliably release the type's slot. Released through a guard so that a caller whose
        // callback throws stalls nothing: the next update for this type still goes out.
        struct SlotGuard {
            Net *net;
            const std::string &type;
            ~SlotGuard() { net->m_configUpdates.finish(type); }
        } guard {this, type};

        if (error == Error::Success) {
            INF("API update config: ok, {}", reply);
        } else {
            ERR("API update config: failed, error code: {}, http status: {}, reply: {}",
                static_cast<int>(error), httpStatus, reply);
        }
        if (callback) {
            callback(error, httpStatus, reply);
        }
    };

    auto deferredSetup = [this, payload = buildConfigUpdatePayload(type, version, installed, log)] {
        INF("API sending update config: {}", payload);
        return std::make_tuple(url(URL_SCORBITRON_CONFIG), cpr::Body {payload});
    };

    return createPatchRequestTask(std::move(replyCallback), std::move(deferredSetup),
                                  {
                                          AuthStatus::AuthenticatedUnpaired,
                                          AuthStatus::AuthenticatedPaired,
                                  });
}

task_t Net::createSessionCreateTask(int sessionId, GameStartOrigin origin,
                                    SessionCreatedCallback onCreated)
{
    INF("API session create for id: {}, started by: {} ...", sessionId, origin);
    int sessionCounter;
    size_t playerCount = 0;
    int64_t elapsedMilliseconds = 0;
    {
        std::scoped_lock lock(m_gameSessionsMutex);
        if (m_gameSessions.count(sessionId) == 0) {
            // Nothing to do, session is already finished and removed
            ERR("API this error should not happen. Can't find session {} in game sessions",
                sessionId);
            return noop_task;
        }

        auto &gameSession = m_gameSessions[sessionId];
        sessionCounter = ++gameSession.sessionCounter;
        playerCount = gameSession.gameData.players.size();
        elapsedMilliseconds = chrono::duration_cast<chrono::milliseconds>(
                                      chrono::steady_clock::now() - gameSession.startedTime)
                                      .count();
    }
    const auto currentDateTime = to_iso8601(chrono::system_clock::now());

    const auto isUseLobby = (origin == GameStartOrigin::FromLobby);

    json j {
            {JKEY_SESS_PLAYER_COUNT, isUseLobby ? numberOfPlayersRequested() : playerCount},
            {JKEY_SESS_SEQUENCE_NUMBER, sessionCounter},
            {JKEY_SESS_SESSION_TIME, elapsedMilliseconds},
            {JKEY_SESS_ACTIVE_ON, currentDateTime},
            {JKEY_SESS_USE_LOBBY, isUseLobby},
    };

    auto deferredSetup = [this, body = j.dump()]() {
        return std::make_tuple(url(URL_SCORBITRON_SESSIONS), cpr::Body {body});
    };

    auto callback = [this, sessionId, onCreated = std::move(onCreated)](Error error,
                                                                        std::string reply) {
        if (error == Error::Success) {
            INF("API create session: ok, id: {}, {}", sessionId, reply);

            try {
                json json = json::parse(reply);

                if (const auto it = json.find(JKEY_SESS_UUID);
                    it != json.end() && it->is_string()) {

                    std::string newSessionUuid;
                    it->get_to(newSessionUuid);
                    const auto createdSessionUuid = newSessionUuid;

                    bool sessionUpdated = false;
                    {
                        std::scoped_lock lock(m_gameSessionsMutex);
                        const auto gsIt = m_gameSessions.find(sessionId);
                        if (gsIt == m_gameSessions.end()) {
                            ERR("API create session: session {} no longer in game sessions",
                                sessionId);
                        } else {
                            gsIt->second.sessionUuid = std::move(newSessionUuid);
                            sessionUpdated = true;

                            INF("API created session id: {}, uuid: {}, address: {:x}", sessionId,
                                gsIt->second.sessionUuid,
                                reinterpret_cast<std::uintptr_t>(&gsIt->second.gameData));

                            // Scores array will have players' profiles
                            if (const auto scoresIt = json.find(JKEY_SCR_SCORES);
                                scoresIt != json.end() && scoresIt->is_array()) {
                                processScoresAndPlayersProfiles(*scoresIt, gsIt->second);
                            } else {
                                WRN("API create session: can't find scores list in reply");
                            }
                        }
                    }

                    if (onCreated && !m_stop && sessionUpdated) {
                        try {
                            onCreated(createdSessionUuid);
                        } catch (const std::exception &e) {
                            ERR("API create session onCreated: {}", e.what());
                        }
                    }
                } else {
                    ERR("API create session: can't find session UUID in reply");
                }
            } catch (const std::exception &e) {
                ERR("API error parsing game data reply: {}", e.what());
            }
        }

        // Last, after any UUID above: an update waiting for one stops once this is set.
        std::scoped_lock lock(m_gameSessionsMutex);
        if (const auto it = m_gameSessions.find(sessionId); it != m_gameSessions.end()) {
            it->second.createDone = true;
        }
    };

    return createPostRequestTask(std::move(callback), std::move(deferredSetup),
                                 {AuthStatus::AuthenticatedPaired},
                                 true /* includeFingerprintHash */);
}

task_t Net::createSessionUpdateTask(int sessionId, SessionFlags flags)
{
    std::string sessionUuid;
    size_t playerCount = 0;
    int64_t elapsedMilliseconds = 0;
    bool isActive = false;
    int sessionCounterForForm = 0;
    std::string csv;

    {
        std::scoped_lock lock(m_gameSessionsMutex);
        const auto it = m_gameSessions.find(sessionId);
        if (it == m_gameSessions.end()) {
            // Nothing to do, session is already finished and removed
            ERR("API this error should not happen. Can't find session {} in game sessions",
                sessionId);
            return noop_task;
        }

        const auto &gameSession = it->second;
        if (gameSession.sessionUuid.empty() && gameSession.createDone) {
            // The create request finished without a UUID, so none is coming: retrying would loop
            // forever (SB-5673). A finished game has nothing left to send.
            WRN("API update session for id: {} dropped, its create request returned no uuid",
                sessionId);
            if (!gameSession.gameData.isGameActive) {
                eraseFinishedSession(it);
            }
            return noop_task;
        }
        sessionUuid = gameSession.sessionUuid;
        playerCount = gameSession.gameData.players.size();
        elapsedMilliseconds = chrono::duration_cast<chrono::milliseconds>(
                                      chrono::steady_clock::now() - gameSession.startedTime)
                                      .count();
        isActive = gameSession.gameData.isGameActive;
        sessionCounterForForm = gameSession.sessionCounter;
        if (flags.has(SessionFlag::UploadHistoryLogs)) {
            csv = gameHistoryToCsv(gameSession.history);
        }
    }
    if (sessionUuid.empty()) {
        // Try again later
        INF("API update session for id: {} will be retried in {}, session uuid not ready yet...",
            sessionId, chrono::duration_cast<chrono::milliseconds>(SESSION_UPDATE_NO_UUID_RETRY));
        m_worker.startTimer(Worker::Timer::SessionUpdate, SESSION_UPDATE_NO_UUID_RETRY,
                            [this, sessionId, flags]() { sessionUpdate(sessionId, flags); });

        // Session patch cancelled, session uuid is not ready yet
        return noop_task;
    }

    INF("API update session for id: {}, uuid: {}, upload logs: {}, players count: {} ...",
        sessionId, sessionUuid, flags.has(SessionFlag::UploadHistoryLogs), playerCount);

    const auto currentDateTime = to_iso8601(chrono::system_clock::now());

    const auto filename = fmt::format("{}.{}", sessionUuid, SESS_LOG_EXTENSION);

    // Here we can't use json in case of uploading session log file, so we are using multipart
    cpr::Multipart formData {
            {JKEY_SESS_PLAYER_COUNT, std::to_string(playerCount)},
            {JKEY_SESS_SEQUENCE_NUMBER, std::to_string(sessionCounterForForm)},
            {JKEY_SESS_SESSION_TIME, std::to_string(elapsedMilliseconds)},
            {(isActive ? JKEY_SESS_ACTIVE_ON : JKEY_SESS_SETTLED_ON), currentDateTime},
    };

    // If the game is finished, set "active off" time
    if (!isActive) {
        formData.parts.push_back({JKEY_SESS_SUCCESSFULLY_COMPLETED, "True"});
    }

    // History CSV logs - built under m_gameSessionsMutex from session.history (no GameHistory
    // copy). csv must outlive formData for cpr::Buffer; SafeMultipart copies buffers later.
    if (flags.has(SessionFlag::UploadHistoryLogs)) {
        formData.parts.push_back(
                {JKEY_SESS_LOG_FILE, cpr::Buffer(csv.cbegin(), csv.cend(), filename)});
    }

    const auto sessionUpdateUrl =
            url(URL_SCORBITRON_SESSION_UPDATE, fmt::arg(ARG_SESSION_UUID, sessionUuid));

    auto deferredSetup = [sessionUpdateUrl = std::move(sessionUpdateUrl),
                          safeFormData = SafeMultipart {std::move(formData)}]() {
        return std::make_tuple(sessionUpdateUrl, std::move(safeFormData));
    };

    auto callback = [this, sessionId](Error error, std::string reply) {
        if (error == Error::Success) {
            INF("API update session: ok, id: {}, {}", sessionId, reply);

            // Erase the session if the game is finished
            std::scoped_lock lock(m_gameSessionsMutex);
            const auto it = m_gameSessions.find(sessionId);
            if (it == m_gameSessions.end()) {
                return;
            }
            if (!it->second.gameData.isGameActive) {
                eraseFinishedSession(it);
            } else {
                try {
                    json json = json::parse(reply);
                    if (const auto scoresIt = json.find(JKEY_SCR_SCORES);
                        scoresIt != json.end() && scoresIt->is_array()) {
                        processScoresAndPlayersProfiles(*scoresIt, it->second);
                    }
                } catch (const std::exception &e) {
                    ERR("API update session error parsing game data reply: {}", e.what());
                }
            }
        } else {
            ERR("API update session: failed, id: {}, error code: {}", sessionId,
                static_cast<int>(error));
            // TODO: Sentry
            // FIXME: what to do with game session? Erase it or retry again?
        }
    };

    return createPatchMultipartRequestTask(std::move(callback), std::move(deferredSetup),
                                           {AuthStatus::AuthenticatedPaired},
                                           true /* includeFingerprintHash */);
}

void Net::onHeartbeatWake()
{
    if (m_stop) {
        return;
    }

    // centrifugoConnect() is a no-op unless the client is disconnected, so a wake while already
    // connected won't open a second connection. Both calls are moved off the heartbeat strand.
    // Reading the state and acting on it has to happen in one step on the Centrifugo strand,
    // otherwise the connection can change underneath the decision. getConfig() only queues a task.
    onCentrifugoStrand([this]() {
        // Only a connection this wake actually opened may be idle-disconnected later. If we were
        // already connected the link is not ours to tear down, and arming the timer here would
        // drop a healthy long-lived connection.
        const bool wasDisconnected =
                m_centrifugo && m_centrifugo->state() == centrifugo::ConnectionState::Disconnected;

        centrifugoConnect();
        getConfig();

        if (wasDisconnected) {
            startCentrifugoIdleTimer();
        }
    });
}

void Net::sessionUpdate(int sessionId, SessionFlags flags)
{
    if (m_stop) {
        return;
    }

    m_worker.stopTimer(Worker::Timer::SessionUpdate);

    if (!flags.has(SessionFlag::UploadHistoryLogs) && !flags.has(SessionFlag::Debounced)
        && flags.has(SessionFlag::PlayersAdd)) {
        // Debounce, wait some time before sending update, maybe another player will press Start
        // Button at this time
        INF("API post update session debounce, postpone to {}, id: {}, upload history logs: {}, "
            "player add: {}",
            chrono::duration_cast<chrono::milliseconds>(SESSION_UPDATE_ADD_PLAYER_DEBOUNCE),
            sessionId, flags.has(SessionFlag::UploadHistoryLogs),
            flags.has(SessionFlag::PlayersAdd));

        flags.set(SessionFlag::Debounced);
        m_worker.startTimer(Worker::Timer::SessionUpdate, SESSION_UPDATE_ADD_PLAYER_DEBOUNCE,
                            [this, sessionId, flags]() { sessionUpdate(sessionId, flags); });
        return;
    }

    INF("API post update session, id: {}, upload history logs: {}, player add: {}", sessionId,
        flags.has(SessionFlag::UploadHistoryLogs), flags.has(SessionFlag::PlayersAdd));
    postOrHoldForSwitch(sessionId,
                        [this, task = createSessionUpdateTask(sessionId, flags)]() mutable {
                            m_worker.postSessionQueue(std::move(task));
                        });
}

void Net::startTokenRefreshTimer(std::chrono::seconds timeUntilExpiration)
{
    const auto refreshDelay = tokenRefreshDelay(timeUntilExpiration);
    m_tokenRefreshDelay = refreshDelay;
    if (refreshDelay) {
        INF("API starting token refresh timer, will refresh in {} seconds", refreshDelay->count());

        m_worker.startTimer(Worker::Timer::TokenRefresh, *refreshDelay, [this] {
            INF("API token refresh timer triggered, requesting new token...");
            m_isRefreshingToken = true;
            authenticate();
        });
    } else {
        WRN("API token refresh timer not started: token expires too soon or is invalid");
    }
}

void Net::stopTokenRefreshTimer()
{
    m_worker.stopTimer(Worker::Timer::TokenRefresh);
    m_isRefreshingToken = false;
}

void Net::sendLatestGameData(int sessionId)
{
    postOrHoldForSwitch(sessionId, [this, sessionId] { commitLatestGameData(sessionId); });
}

void Net::ScoreMetadata::writeEntryFields(json &score) const
{
    // Older listeners use tournament_id to classify a tournament score.
    score[JKEY_SCR_TOURNAMENT_UUID] = competitionUuid ? std::nullopt : tournamentUuid;
    if (competitionUuid) {
        score[JKEY_SCR_COMPETITION_UUID] = *competitionUuid;
    }
}

void Net::commitLatestGameData(int sessionId)
{
    m_worker.postCommitTask([this, sessionId]() {
        // Cancel timer if any
        m_worker.stopTimer(Worker::Timer::GameData);

        // Deliberately not gated on the connection here: the skip path below still re-arms the
        // timer, so a session that starts while disconnected resumes publishing once it connects.
        if (m_stop) {
            return;
        }

        GameData data;
        std::string sessionUuid;
        int sessionCounter = 0;
        std::chrono::system_clock::time_point startedSystemTime {};
        std::unordered_map<sb_player_t, ScoreMetadata> scoresMetadataSnapshot;

        {
            std::scoped_lock lock(m_gameSessionsMutex);
            const auto it = m_gameSessions.find(sessionId);
            if (it == m_gameSessions.end()) {
                return;
            }
            GameSession &gameSession = it->second;
            data = gameSession.gameData;
            sessionUuid = gameSession.sessionUuid;
            startedSystemTime = gameSession.startedSystemTime;
            scoresMetadataSnapshot = gameSession.scoresMetadata;
        }

        const auto &gameData = data;

        // Ensure that only single task in the queue (while another can be running).
        // However, if game session is finished (not active), post task anyway, because this is the
        // last task for that game session.

        const bool isConnected = m_cfState == centrifugo::ConnectionState::Connected;
        if (sessionUuid.empty() || !isConnected) {
            INF("Skip publishing score yet: has session uuid: {}, centrifugo connected: {}",
                !sessionUuid.empty(), isConnected);
        } else {
            std::optional<MachineInfo> stamped;
            {
                std::scoped_lock lock(m_gameSessionsMutex);
                const auto it = m_gameSessions.find(sessionId);
                if (it == m_gameSessions.end()) {
                    return;
                }
                sessionCounter = ++it->second.sessionCounter;
                stamped = it->second.machine;
            }
            // The machine this game was let out under; a game from before a switch keeps its own.
            // While that is still the current machine, the live context carries the details
            // (variant, venue) that may have arrived since.
            const auto live = machine();
            const bool moved = stamped && stamped->machineUuid != live.machineUuid;
            const auto ctx = moved ? *stamped : live;
            const auto modes = json::parse(gameData.modes.jsonStr());
            const auto updatedAt = to_iso8601(chrono::system_clock::now());
            const auto createdAt = to_iso8601(startedSystemTime);

            json::array_t scores;
            for (const auto &[playerNum, playerState] : gameData.players) {
                json playerProfileJson = nullptr;
                // The live profiles are the current machine's: none for a game on one since left.
                if (const auto playerProfile =
                            moved ? std::nullopt : m_playersManager.profile(playerNum);
                    playerProfile.has_value() && playerProfile->hasInfo()) {
                    playerProfileJson = {
                            {JKEY_PLAYER_ID, playerProfile->id},
                            {JKEY_PLAYER_PREFER_INITIALS, playerProfile->preferInitials},
                            {JKEY_USERNAME, playerProfile->username},
                            {JKEY_PLAYER_DISPLAY_NAME, playerProfile->name},
                            {JKEY_PLAYER_INITIALS, playerProfile->initials},
                            {JKEY_AVATAR, playerProfile->pictureUrl}};
                }

                const auto valBallInProgress =
                        gameData.isGameActive && (gameData.activePlayer == playerNum);

                ScoreMetadata meta;
                if (const auto metaIt = scoresMetadataSnapshot.find(playerNum);
                    metaIt != scoresMetadataSnapshot.end()) {
                    meta = metaIt->second;
                }

                json playerScoreJson {{JKEY_SCR_POSITION, playerNum},
                                      {JKEY_SCR_ID, meta.id},
                                      {JKEY_SCR_IS_NFC_VERIFIED, meta.isNfcVerified},
                                      {JKEY_SCR_PLAYER, playerProfileJson},
                                      {JKEY_SCR_SCORE, playerState.score()},
                                      {JKEY_SCR_BALL, gameData.ball},
                                      {JKEY_SCR_BALL_IN_PROGRESS, valBallInProgress},
                                      {JKEY_SCR_MODES, modes}};
                meta.writeEntryFields(playerScoreJson);

                scores.emplace_back(playerScoreJson);
            }

            const auto valType = (data.isGameActive ? JVAL_SCR_SCORE_UPDATE : JVAL_SCR_GAME_END);
            const auto keyScores = (data.isGameActive ? JKEY_SCR_SCORES : JKEY_SCR_FINAL_SCORES);

            json j {{JKEY_CHN_TYPE, valType},
                    {JKEY_CHN_PAYLOAD,
                     {
                             {JKEY_SCR_GAME_IN_PROGRESS, data.isGameActive},
                             {keyScores, scores},
                     }},
                    {JKEY_SCR_METADATA,
                     {
                             {JKEY_SCR_GAME, sessionUuid},
                             {JKEY_SCR_MACHINE, ctx.machineUuid},
                             {JKEY_SCR_VARIANT, ctx.variantUuid},
                             {JKEY_SCR_VENUE, ctx.venueUuid},
                             {JKEY_SCR_SEQUENCE, sessionCounter},
                             {JKEY_SCR_CREATED_AT, createdAt},
                             {JKEY_SCR_UPDATED_AT, updatedAt},
                     }}};

            INF("API sending game data to channel: {}, data: {}", ctx.channel, j.dump());
            publishToMachineChannel("game data", std::move(j), ctx.channel);
        }

        // Set timer for the next game data send if the game is still active
        if (data.isGameActive) {
            m_worker.startTimer(Worker::Timer::GameData, GAME_DATA_UPDATE_INTERVAL,
                                [this, sessionId] { sendLatestGameData(sessionId); });
        } else {
            // It's game over, request from client the credits status as a capstone
            requestCreditsStatusEvent();
        }
    });
}

void Net::initializeConnectionState()
{
    // Posted together these are five requests racing each other, so up to a whole pool's worth of
    // TLS handshakes at once. On a single-core board that burst is what starves the host's game
    // loop. A dedicated strand runs them one at a time, in order, and keeps a slow one from
    // holding up leaderboard or session work on the other queues.
    m_worker.postStartupQueue(createSendScorbitronObjectTask());
    // After the PATCH, so the api answers from this unit's current probes and versions
    requestOpenProbeFlash(true);
    requestPreparePending(true);
    m_worker.postStartupQueue(createRequestReleaseTrackInfoTask());
    m_worker.postStartupQueue(createGetConfigTask()); // Get template
    if (auto task = createRequestFirmwaresListTask()) {
        m_worker.postStartupQueue(std::move(task));
    }
    if (auto task = createNfcNoncesTask()) {
        m_worker.postStartupQueue(std::move(task));
    }

    // Outside the queue: neither should wait for the startup burst to drain.
    startHeartbeat();
    restartCentrifugo();
    recoverNetworkMonitorState();
}

void Net::initScorbitronObject()
{
    std::scoped_lock lock(m_scorbitronObjectMutex);

    m_scorbitronObject = nlohmann::json::object();

    // Set versions
    m_scorbitronObject[JKEY_SOBJ_SDK_VERSION] = SCORBIT_SDK_VERSION;
    m_scorbitronObject[JKEY_SOBJ_SCORBITD_VERSION] = m_deviceInfo.scorbitdVersion;
    m_scorbitronObject[JKEY_SOBJ_GAME_CODE_VERSION] = m_deviceInfo.gameCodeVersion;
    // Build identity, with boot_id: the API stamps the set with this boot's id on every send
    m_scorbitronObject.update(buildIdentityFields(m_deviceInfo, sdkCommit(), m_cpuMapSha256,
                                                  m_dmdPatternSha256, m_bootId));

    // Only what the host set: an omitted key leaves the API's value alone (SB-4880).
    for (const auto &[key, value] : {
                 std::pair {JKEY_SOBJ_GAME_FIRMWARE_ID, &m_deviceInfo.gameFirmwareId},
                 std::pair {JKEY_SOBJ_GAME_FIRMWARE_VERSION, &m_deviceInfo.gameFirmwareVersion},
                 std::pair {JKEY_SOBJ_GAME_SERIAL, &m_deviceInfo.gameSerial},
                 std::pair {JKEY_SOBJ_PBSPKCOMM_FIRMWARE_ID, &m_deviceInfo.pbspkcommFirmwareId},
         }) {
        if (!value->empty()) {
            m_scorbitronObject[key] = *value;
        }
    }
    // The host's probes; the NFC pad is read once the probe manager is set (SB-5757).
    for (const auto &[probe, firmware] : m_deviceInfo.probeFirmware) {
        m_scorbitronObject[JKEY_SOBJ_PROBE_FIRMWARE][probe] = probeFirmwareEntry(firmware);
    }

    // Set capabilities
    m_scorbitronObject[JKEY_SOBJ_NFC_CAPABLE] = m_isNfcCapable.load();
    m_scorbitronObject[JKEY_SOBJ_START_GAME_CAPABLE] = false;
    m_scorbitronObject[JKEY_SOBJ_CREDIT_DROP_CAPABLE] = false;
    // SB-3363 — handler ships unconditionally; advertise so the API can gate
    // probe dispatch on this bool and avoid timing out old-SDK devices.
    m_scorbitronObject[JKEY_SOBJ_DIAG_PROBE_CAPABLE] = true;
    // Deliberately false until SB-3461 finishes the capture handlers. The code
    // below them lands here so that ticket has something to finish, but it does
    // True as of SB-3461: the four contract gaps are closed and teardown is off the dispatcher.
    // Inert until SB-3463 bumps scorbitd's SDK pin. brcmfmac reports no noise floor, so noise_dbm
    // is absent on current hardware -- see SB-3461.
    m_scorbitronObject[JKEY_SOBJ_DIAG_CAPTURE_CAPABLE] = true;
    // The API uses this to expect the SDK's own NFC section of a hardware probe result.
    m_scorbitronObject[JKEY_SOBJ_DIAG_SDK_PROBE_CAPABLE] = true;
    // What the API may send probe_flash for: capability, not which probes are attached.
    const auto flashProbes = probeFlashProbes();
    m_scorbitronObject[JKEY_SOBJ_PROBE_FLASH_CAPABLE] = !flashProbes.empty();
    m_scorbitronObject[JKEY_SOBJ_PROBE_FLASH_PROBES] = flashProbes;
    // The Prepare steps the host performs; empty tells the API it takes no Prepare run
    m_scorbitronObject[JKEY_SOBJ_PREPARE_STEPS] = m_deviceInfo.prepareSteps;

    if (const auto lanIp = getPrimaryLanIp(); !lanIp.empty()) {
        m_scorbitronObject[JKEY_SOBJ_LAN_IP] = lanIp;
    }
}

void Net::sendScorbitronObject()
{
    ++m_scorbitronObjectSends; // observed by tests only
    m_worker.postStartupQueue(createSendScorbitronObjectTask());
}

std::string Net::scorbitronObjectBody() const
{
    std::scoped_lock lock(m_scorbitronObjectMutex);
    return m_scorbitronObject.dump();
}

task_t
Net::createSendScorbitronObjectTask(std::function<void(bool sent, const std::string &reply)> after)
{
    return createPatchRequestTask(
            [this, gen = machineGen(), after = std::move(after)](Error error, std::string reply) {
                if (error == Error::Success) {
                    INF("API initial Scorbitron object sent: ok, {}", reply);
                } else {
                    ERR("API initial Scorbitron object sent: failed, error code: {}, "
                        "reply: {}",
                        static_cast<int>(error), reply);
                }
                scorbitronObjectSendDone(error == Error::Success);
                parseScorbitronObject(error, reply, gen);
                if (after) {
                    after(error == Error::Success, reply);
                }
            },
            [this]() {
                auto body = scorbitronObjectBody();
                const auto endpoint = url(URL_SCORBITRON_OBJECT);
                INF("API patching Scorbitron with {}", body);

                return make_tuple(endpoint, cpr::Body {body});
            },
            {
                    AuthStatus::AuthenticatedCheckingPairing,
                    AuthStatus::AuthenticatedUnpaired,
                    AuthStatus::AuthenticatedPaired,
            });
}

void Net::requestReleaseTrackInfo()
{
    m_worker.post(createRequestReleaseTrackInfoTask());
}

void Net::recheckReleaseTrack(RecheckCallback callback)
{
    // Exactly one answer, whichever step gives it
    auto answered = std::make_shared<std::atomic_bool>(false);
    RecheckCallback report = [answered, callback = std::move(callback)](RecheckResult result,
                                                                        const std::string &detail) {
        if (!answered->exchange(true)) {
            INF("API release track recheck: {} ({})", static_cast<int>(result), detail);
            if (callback) {
                callback(result, detail);
            }
        }
    };
    if (m_stop) {
        report(RecheckResult::Failed, "SDK stopping");
        return;
    }
    INF("API release track recheck requested");
    // The PATCH's reply carries the current release track url
    sendScorbitronObjectThen([this, report](bool sent, const std::string &reply) {
        recheckTrackAfterPatch(sent, reply, report);
    });
}

void Net::sendScorbitronObjectThen(std::function<void(bool sent, const std::string &reply)> after)
{
    ++m_scorbitronObjectSends; // observed by tests only
    m_worker.postStartupQueue(createSendScorbitronObjectTask(std::move(after)));
}

void Net::recheckTrackAfterPatch(bool patched, const std::string &reply, RecheckCallback report)
{
    if (!patched) {
        report(RecheckResult::Failed, "Scorbitron object not sent");
        return;
    }
    // From this reply only: a url kept from an earlier one may name a track the unit has left
    const auto object = json::parse(reply, nullptr, false);
    std::string url;
    if (object.is_object()) {
        if (const auto track = object.find(JKEY_SOBJ_RELEASE_TRACK);
            track != object.end() && track->is_object()) {
            if (const auto it = track->find(JKEY_SOBJ_RELEASE_URL);
                it != track->end() && it->is_string()) {
                url = it->get<std::string>();
            }
        }
    }
    if (url.empty()) {
        report(RecheckResult::Failed, "no release track");
        return;
    }
    // Read from this url, not the member: a reply cut short before it was written leaves that stale
    requestReleaseTrackFor(std::move(url), std::move(report));
}

void Net::requestReleaseTrackFor(std::string url, RecheckCallback report)
{
    m_worker.postStartupQueue(createRequestReleaseTrackInfoTask(std::move(report), std::move(url)));
}

void Net::raiseReleaseComponents(const json &track)
{
    if (!m_eventManager) {
        return;
    }
    for (const auto &key : m_deviceInfo.releaseComponents) {
        // Raw, so a field the server adds later reaches the host without an SDK change. Anything
        // but an object (absent, null) is "nothing to install", never "remove".
        const auto it = track.is_object() ? track.find(key) : track.end();
        auto component = it != track.end() && it->is_object() ? it->dump() : std::string {};
        m_eventManager->push(std::make_shared<ReleaseComponentEvent>(key, std::move(component)));
    }
}

void Net::checkReleaseTrackReply(Error error, const std::string &reply,
                                 const RecheckCallback &report)
{
    if (error == Error::Success) {
        INF("API get release track info: ok, {}", reply);
        try {
            json j = json::parse(reply);
            // Before the SDK's own update, which may end in a restart the host schedules
            raiseReleaseComponents(j);
            m_updater.checkNewVersionAndUpdate(j, m_eventManager, report);
        } catch (const std::exception &e) {
            ERR("API error parsing release track info reply: {}", e.what());
        }
        // m_eventManager->push(std::make_shared<ScorbitdUpdateReceivedEvent>(reply));
    } else {
        ERR("API get release track info: failed, error code: {}, reply: {}",
            static_cast<int>(error), reply);
    }
    // Answers only a report not answered above
    if (report) {
        report(RecheckResult::Failed,
               error == Error::Success
                       ? "release track reply not understood"
                       : fmt::format("release track not read, error {}", static_cast<int>(error)));
    }
}

task_t Net::createRequestReleaseTrackInfoTask(RecheckCallback report, std::string url)
{
    auto callback = [this, report = std::move(report)](Error error, std::string reply) {
        checkReleaseTrackReply(error, reply, report);
    };

    return createGetRequestTask(std::move(callback),
                                [this, url = std::move(url)]() {
                                    const auto &trackUrl = url.empty() ? m_releaseTrackUrl : url;
                                    INF("API request release track info using {}...", trackUrl);
                                    return make_tuple(cpr::Url {trackUrl}, cpr::Parameters {});
                                },
                                {
                                        AuthStatus::AuthenticatedUnpaired,
                                        AuthStatus::AuthenticatedPaired,
                                });
}

void Net::requestMachineObject()
{
    ++m_machineObjectRequests; // observed by tests only
    m_worker.postStartupQueue(createRequestMachineObjectTask());
}

task_t Net::createRequestMachineObjectTask()
{
    // Asked for, and applied to, the machine of this moment: a pairing reply may change the machine
    // without a new generation, and the object of one must never refine another.
    const auto gen = machineGen();
    const auto forMachine = venueMachine();
    auto callback = [this, gen, forMachine](Error error, std::string reply) {
        if (error == Error::Success) {
            INF("API request machine object: ok, {}", reply);
            try {
                const auto j = json::parse(reply);
                const auto name = j.value(JKEY_MOBJ_NAME, std::string {});
                const auto edition = j.value(JKEY_MOBJ_EDITION, std::string {});

                const bool applied = refineMachine(gen, [&](MachineInfo &m) {
                    if (m.machineUuid != forMachine) {
                        return;
                    }
                    m.gameSlug.reset();
                    if (const auto gameIt = j.find(JKEY_MOBJ_GAME);
                        gameIt != j.end() && gameIt->is_object()) {
                        if (const auto slugIt = gameIt->find(JKEY_MOBJ_SLUG);
                            slugIt != gameIt->end() && slugIt->is_string()) {
                            m.gameSlug = slugIt->get<std::string>();
                        }
                    }
                    m.title = fmt::format("{} ({})", name, edition);
                });
                if (applied) {
                    updateDiscoveryDescription();
                }
            } catch (const std::exception &e) {
                ERR("API reuquest machine object parse error: {}, reply: {}", e.what(), reply);
            }
        } else {
            ERR("API reuquest machine object: failed, error code: {}, reply: {}",
                static_cast<int>(error), reply);
        }
    };

    return createGetRequestTask(std::move(callback), [this, forMachine]() {
        INF("API request machine object...");
        return make_tuple(urlFor(forMachine, URL_MACHINE_OBJECT), cpr::Parameters {});
    });
}

void Net::requestSessionData(const std::string &sessionUuid, std::shared_ptr<void> inFlight)
{
    INF("API post queue request session data, uuid: {} ...", sessionUuid);

    auto callback = [this, sessionUuid, inFlight = std::move(inFlight)](Error error,
                                                                        std::string reply) {
        if (error == Error::Success) {
            INF("API get session data: ok, {}", reply);
            // Find out sessionId
            int sessionId = -1;
            {
                std::scoped_lock lock(m_gameSessionsMutex);
                for (const auto &[id, gameSession] : m_gameSessions) {
                    if (gameSession.sessionUuid == sessionUuid) {
                        sessionId = id;
                        break;
                    }
                }
            }

            if (sessionId >= 0) {
                json j = json::parse(reply);
                if (const auto scoresIt = j.find(JKEY_SCR_SCORES);
                    scoresIt != j.end() && scoresIt->is_array()) {
                    std::scoped_lock lock(m_gameSessionsMutex);
                    const auto gsIt = m_gameSessions.find(sessionId);
                    if (gsIt != m_gameSessions.end()) {
                        processScoresAndPlayersProfiles(*scoresIt, gsIt->second);
                    }
                }
            }
        } else {
            ERR("API get session data: failed, error code: {}, reply: {}", static_cast<int>(error),
                reply);
        }
    };

    auto deferredSetup = [this, sessionUuid]() {
        const auto endpoint =
                url(URL_SCORBITRON_SESSION_UPDATE, fmt::arg(ARG_SESSION_UUID, sessionUuid));
        cpr::Parameters parameters;
        return make_tuple(endpoint, parameters);
    };

    m_worker.postSessionQueue(createGetRequestTask(std::move(callback), std::move(deferredSetup)));
}

void Net::postUploadHistoryTask(const GameHistory &history, const std::string &sessionUuid)
{
    m_worker.postQueue(createUploadHistoryTask(history, sessionUuid));
}

task_t Net::createUploadHistoryTask(const GameHistory &history, const string &sessionUuid)
{
    const auto filename = fmt::format("{}.{}", sessionUuid, SESS_LOG_EXTENSION);
    const auto csv = gameHistoryToCsv(history);
    SafeMultipart multipart {cpr::Multipart {
            {JKEY_SESS_LOG_UUID, sessionUuid},
            {JKEY_SESS_LOG_FILE_DEPRECATED, cpr::Buffer(csv.cbegin(), csv.cend(), filename)},
    }};

    return createUploadTask(SESSION_CSV_URL, filename, std::move(multipart));
}

task_t Net::createUploadTask(const std::string &endpoint, const std::string &filename,
                             SafeMultipart &&multipart)
{
    auto callback = [filename](Error error, std::string reply) {
        if (error == Error::Success) {
            INF("API upload to backend finished: ok! {}", filename);
        } else {
            ERR("API upload to backend failed! {}, error code: {}, reply: {}", filename,
                static_cast<int>(error), reply);
        }
    };

    auto deferredSetup = [this, endpoint, multipart = std::move(multipart)]() {
        return std::make_tuple(url(endpoint), std::move(multipart));
    };

    return createPostMultipartRequestTask(std::move(callback), std::move(deferredSetup));
}

// ---------------------------- VPIN table mappings and machine switch ----------------------------
// Governing: SPEC-0031 REQ-8 (device read, ETag), REQ-9 (change signal), REQ-10 (error codes);
// SPEC-0009 REQ-4..6 (settle, re-pair, one round-trip context).

std::string Net::venueMachine() const
{
    return machine().machineUuid;
}

Net::MachineInfo Net::machine() const
{
    std::scoped_lock lock(m_machineMutex);
    return m_machineInfo;
}

std::uint64_t Net::machineGen() const
{
    std::scoped_lock lock(m_machineMutex);
    return m_machineGen;
}

bool Net::setMachineIdentity(const std::string &venueMachine, bool authoritative,
                             std::optional<std::uint64_t> expectedGen)
{
    bool changed = false;
    bool written = false;
    {
        std::scoped_lock lock(m_machineMutex);
        if (expectedGen && *expectedGen != m_machineGen) {
            return false; // an authoritative change landed since the reply was accepted
        }
        written = true;
        if (authoritative) {
            ++m_machineGen;
        }
        changed = venueMachine != m_machineInfo.machineUuid;
        if (changed || venueMachine.empty()) {
            m_machineInfo = MachineInfo {};
            m_machineInfo.machineUuid = venueMachine;
            if (venueMachine.empty()) {
                m_machineInfo.title = "not paired";
            } else {
                m_machineInfo.channel = fmt::format("machine:{}", venueMachine);
            }
        }
    }
    updateDiscoveryDescription();
    if (changed) {
        // Profiles belong to the machine they were claimed on, whatever moved the device.
        m_playersManager.clear();
        m_sessionPlayersTracker.clear();
    }
    return written;
}

bool Net::refineMachine(std::uint64_t gen, const std::function<void(MachineInfo &)> &fn)
{
    std::scoped_lock lock(m_machineMutex);
    if (gen != m_machineGen) {
        return false;
    }
    fn(m_machineInfo);
    return true;
}

bool Net::acceptPairingReply(std::uint64_t gen, const std::string &replyMachine)
{
    {
        std::scoped_lock lock(m_switchGateMutex);
        if (m_switchGateHeld) {
            // Only the switch writes the pairing while it runs. A reply that disagrees with the
            // machine it has is news it must check with the server before letting posts out.
            if (replyMachine != venueMachine()) {
                ++m_switchDirty;
            }
            return false;
        }
    }
    return gen == machineGen();
}

TableMappingsSnapshot Net::tableMappings() const
{
    return m_tableMappings.snapshot();
}

void Net::refreshTableMappings()
{
    fetchTableMappings(true);
}

void Net::fetchTableMappings(bool resume)
{
    if (m_stop || !m_deviceInfo.vpinTableMappings) {
        return;
    }
    {
        // With completion's reset under the same lock, a trigger is never lost between the two.
        std::scoped_lock lock(m_tableMappingsFetchMutex);
        if (resume) {
            m_tableMappings.resume();
        } else if (m_tableMappings.suspended()) {
            return;
        }
        // One read at a time; a trigger during it gets one more read after it. That read's
        // refusal may suspend reads again, so a resume asked for meanwhile is carried over.
        if (m_tableMappingsFetchInFlight) {
            m_tableMappingsFetchAgain = true;
            m_tableMappingsResumeAgain = m_tableMappingsResumeAgain || resume;
            return;
        }
        m_tableMappingsFetchInFlight = true;
    }
    m_worker.postQueue(createTableMappingsTask());
}

task_t Net::createTableMappingsTask()
{
    auto etag = std::make_shared<std::string>(); // the reply's ETag, set by the transport below

    auto reply = [this, etag](Error /*error*/, int httpStatus, const std::string &body) {
        struct Done {
            Net &net;
            ~Done()
            {
                bool again = false;
                bool resume = false;
                {
                    std::scoped_lock lock(net.m_tableMappingsFetchMutex);
                    net.m_tableMappingsFetchInFlight = false;
                    again = std::exchange(net.m_tableMappingsFetchAgain, false);
                    resume = std::exchange(net.m_tableMappingsResumeAgain, false);
                }
                net.armTableMappingsRefresh();
                if (again) {
                    net.fetchTableMappings(resume);
                }
            }
        } done {*this};
        if (m_tableMappings.apply(httpStatus, *etag, body)) {
            const auto snapshot = m_tableMappings.snapshot();
            INF("API table mappings updated: result {}, {} mappings",
                static_cast<int>(snapshot.result), snapshot.rows.size());
            m_eventManager->push(std::make_shared<TableMappingsUpdatedEvent>());
        }
    };

    return createHttpRequestTask(
            REST_GET, HttpStatusCallback {std::move(reply)},
            [this] { return make_tuple(url(URL_SCORBITRON_TABLE_MAPPINGS), cpr::Parameters {}); },
            [this, etag](const cpr::Url &url, const cpr::Parameters &params, cpr::Header header,
                         const cpr::Timeout &timeout, bool /*resilient*/) {
                if (const auto last = m_tableMappings.etag(); !last.empty()) {
                    header[HDR_KEY_IF_NONE_MATCH] = last;
                }
                auto r = m_vpinTransport.get ? m_vpinTransport.get(url, header)
                                             : HttpSessionPool::instance().Get(
                                                     url, params, header, timeout, sslOptions());
                if (const auto it = r.header.find(HDR_KEY_ETAG); it != r.header.end()) {
                    *etag = it->second;
                }
                return r;
            },
            {AuthStatus::AuthenticatedUnpaired, AuthStatus::AuthenticatedPaired});
}

void Net::armTableMappingsRefresh()
{
    if (m_stop || !m_deviceInfo.vpinTableMappings) {
        return;
    }
    m_worker.startTimer(Worker::Timer::TableMappingsRefresh, TABLE_MAPPINGS_REFRESH_INTERVAL,
                        [this] { fetchTableMappings(false); });
}

void Net::switchMachine(const std::string &venueMachine, MachineSwitch::Callback callback)
{
    const auto status = m_status.load();
    // Not while pairing is unresolved: the scorbitron reply still on its way would undo the switch.
    const bool authenticated = status == AuthStatus::AuthenticatedPaired
                            || status == AuthStatus::AuthenticatedUnpaired;
    m_machineSwitch.start(venueMachine, this->venueMachine(), authenticated, std::move(callback));
}

MachineSwitch::Steps Net::machineSwitchSteps()
{
    MachineSwitch::Steps steps;
    steps.gate = [this](bool hold) { holdSwitchGate(hold); };
    steps.drain = [this](MachineSwitch::Done done) { drainSessionPosts(std::move(done)); };
    steps.post = [this](const std::string &target,
                        std::function<void(int, const std::string &)> reply) {
        postSwitchMachine(target, std::move(reply));
    };
    steps.adopt = [this](const std::string &target, const std::string &token,
                         MachineSwitch::Done done) {
        adoptSwitchedMachine(target, token, std::move(done));
    };
    steps.refetch = [this] { fetchTableMappings(false); };
    steps.resolve = [this](const MachineSwitch::Outcome &outcome, const std::string &target,
                           const std::string &start, MachineSwitch::Resolved done) {
        resolveSwitch(outcome, target, start, std::move(done));
    };
    // Behind every event already pushed, so MACHINE_CHANGED reaches the host before the callback.
    steps.deliver = [this](MachineSwitch::Done fn) {
        boost::asio::post(m_worker.eventsStrand(), [this, fn = std::move(fn)] {
            if (!m_stop) {
                fn();
            }
        });
    };
    steps.stopping = [this] { return m_stop.load(); };
    return steps;
}

void Net::postOrHoldForSwitch(int sessionId, task_t post)
{
    // Posting only queues, so it is done under the lock to keep held and new posts in order.
    // A game from before the switch settles on the old machine; only later games wait.
    std::scoped_lock lock(m_switchGateMutex);
    // A game's machine is the one current when its first post is let out: for a held game, the
    // one the switch resolved to.
    auto stampThenPost = [this, sessionId, post = std::move(post)] {
        stampSession(sessionId);
        post();
    };
    if (m_switchGateHeld && sessionId >= m_switchGateFromSession) {
        m_switchHeldPosts.push_back(std::move(stampThenPost));
        return;
    }
    stampThenPost();
}

void Net::stampSession(int sessionId)
{
    const auto ctx = machine();
    if (ctx.machineUuid.empty()) {
        return; // no machine yet: the game publishes under whatever the pairing becomes
    }
    std::scoped_lock lock(m_gameSessionsMutex);
    if (const auto it = m_gameSessions.find(sessionId);
        it != m_gameSessions.end() && !it->second.machine) {
        it->second.machine = ctx;
    }
}

std::uint64_t Net::lastGameDataSeq() const
{
    std::scoped_lock lock(m_gameDataMutex);
    return m_gameDataSeq;
}

std::uint64_t Net::oldestPendingGameData() const
{
    std::scoped_lock lock(m_gameDataMutex);
    return m_gameDataPending.empty() ? std::numeric_limits<std::uint64_t>::max()
                                     : *m_gameDataPending.begin();
}

bool Net::switchGateHeld() const
{
    std::scoped_lock lock(m_switchGateMutex);
    return m_switchGateHeld;
}

bool Net::foldIntoSwitch()
{
    std::scoped_lock lock(m_switchGateMutex);
    if (!m_switchGateHeld) {
        return false;
    }
    ++m_switchDirty;
    return true;
}

void Net::resolveSwitch(const MachineSwitch::Outcome &outcome, const std::string &target,
                        const std::string &start, MachineSwitch::Resolved done)
{
    // On the Centrifugo strand, where pairing signals are handled, so a signal is either before
    // the dirty check or after the release, never between. The server is asked from the blocking
    // pool, and its answer acted on back on the strand.
    onCentrifugoStrand([this, outcome, target, start, done = std::move(done)]() mutable {
        if (m_stop) {
            return; // shutting down: no callback, and held posts go with the worker
        }
        resolveSwitchNow(
                outcome, target, start,
                [this](std::function<void(std::optional<std::string>)> answer) {
                    m_worker.post(
                            createSwitchReconcileTask([this, answer = std::move(answer)](
                                                              std::optional<std::string> onServer) {
                                onCentrifugoStrand([this, answer, onServer] {
                                    if (!m_stop) {
                                        answer(onServer);
                                    }
                                });
                            }));
                },
                std::move(done));
    });
}

void Net::resolveSwitchNow(
        const MachineSwitch::Outcome &outcome, const std::string &target, const std::string &start,
        std::function<void(std::function<void(std::optional<std::string>)>)> askServer,
        MachineSwitch::Resolved done, int tries)
{
    using Kind = MachineSwitch::Outcome::Kind;

    const auto conclude = [this, start, done](sb_switch_machine_result_t result) {
        const auto now = venueMachine();
        if (!now.empty() && now != start) {
            m_eventManager->push(std::make_shared<MachineChangedEvent>(now));
        }
        // Only a settled status: "checking" is neither (the re-ask below settles it), and a
        // re-authentication meanwhile settles and announces the pairing itself.
        if (const auto status = m_status.load(); status == AuthStatus::AuthenticatedPaired
                                                 || status == AuthStatus::AuthenticatedUnpaired) {
            emitPairingStatusEventIfChanged(status == AuthStatus::AuthenticatedPaired);
        }
        // A re-authentication during the switch left the pairing to a reply the switch held
        // back: ask for it again once the gate opens, or nothing resolves it.
        const bool unresolved = m_status == AuthStatus::AuthenticatedCheckingPairing;
        done(result);
        if (unresolved) {
            sendScorbitronObject();
        }
    };

    // Nothing raced a clear outcome: it stands as the switch saw it.
    if (tries == 0 && outcome.kind != Kind::Unknown && m_switchDirty.exchange(0) == 0) {
        conclude(outcome.result);
        return;
    }

    // Otherwise only the server knows where the device is: ask it, and again while news keeps
    // arriving during the question, up to a bound.
    const auto before = m_switchDirty.load();
    askServer([this, outcome, target, start, askServer, done, tries, before,
               conclude](std::optional<std::string> onServer) mutable {
        if (m_switchDirty.load() != before) {
            if (tries + 1 < SWITCH_RESOLVE_TRIES) {
                resolveSwitchNow(outcome, target, start, std::move(askServer), std::move(done),
                                 tries + 1);
                return;
            }
            // Still moving at the bound: this answer may already be stale, so it is no answer.
            // Cleared and left "checking", the re-ask after the gate settles it under backoff.
            onServer.reset();
        }
        m_switchDirty = 0;

        // Already where the server says (as after a switch adopted): nothing to apply.
        const bool onTarget = onServer && *onServer == target;
        if (!(onServer && *onServer == venueMachine() && !onServer->empty()
              && m_status == AuthStatus::AuthenticatedPaired)) {
            applyServerPairing(onServer);
        }

        sb_switch_machine_result_t result = outcome.result;
        if (onTarget) {
            result = (start == target) ? SB_SWITCH_MACHINE_ALREADY_ATTACHED : SB_SWITCH_MACHINE_OK;
        } else if (outcome.kind == Kind::Switched || outcome.kind == Kind::AlreadyAttached) {
            result = SB_SWITCH_MACHINE_FAILED; // the server has moved it elsewhere since
        }
        conclude(result);
    });
}

void Net::applyServerPairing(const std::optional<std::string> &venueMachine)
{
    // A re-authentication that began meanwhile settles the pairing itself; onPaired() and
    // onUnpaired() must not overwrite its status. Read without m_authMutex, which authentication
    // holds across network I/O and this strand must never wait on.
    if (const auto status = m_status.load();
        status != AuthStatus::AuthenticatedPaired && status != AuthStatus::AuthenticatedUnpaired
        && status != AuthStatus::AuthenticatedCheckingPairing) {
        setMachineIdentity(venueMachine.value_or(std::string {}), true);
        return;
    }
    if (!venueMachine) {
        // Unknown: nothing goes out under a guessed pairing, and it is not "unpaired" either.
        // "Checking" keeps the re-ask (sent by conclude once the gate opens) under the PATCH
        // retry and its backoff until a reply sets whatever the server holds.
        clearPairedMachineContext();
        m_status = AuthStatus::AuthenticatedCheckingPairing;
        notifyAuthStatusChanged();
        restartCentrifugo();
        return;
    }
    if (venueMachine->empty()) {
        onUnpaired();
        return;
    }
    // The machine and channel a post carries, in place now; onPaired() refreshes the rest (a
    // fresh token, config, machine object) behind it.
    setMachineIdentity(*venueMachine, true);
    onPaired();
}

void Net::holdSwitchGate(bool hold)
{
    int fromSession = 0;
    std::uint64_t gameDataSeq = 0;
    if (hold) {
        {
            std::scoped_lock lock(m_gameSessionsMutex);
            fromSession = m_gameSessions.empty() ? 0 : m_gameSessions.rbegin()->first + 1;
        }
        gameDataSeq = lastGameDataSeq();
    }
    std::scoped_lock lock(m_switchGateMutex);
    m_switchGateHeld = hold;
    if (hold) {
        m_switchGateFromSession = fromSession;
        m_switchGateGameData = gameDataSeq;
        m_switchDirty = 0;
    }
    if (hold || m_switchHeldPosts.empty()) {
        return;
    }
    INF("API switch machine: releasing {} held session posts", m_switchHeldPosts.size());
    for (auto &post : m_switchHeldPosts) {
        post();
    }
    m_switchHeldPosts.clear();
}

void Net::drainSessionPosts(MachineSwitch::Done done)
{
    struct Drain {
        std::atomic<int> left {2};
        std::atomic_bool fired {false};
        MachineSwitch::Done done;
    };
    auto drain = std::make_shared<Drain>();
    drain->done = std::move(done);

    auto fire = [this, drain](bool timedOut) {
        if (drain->fired.exchange(true)) {
            return;
        }
        if (timedOut) {
            WRN("API switch machine: session posts still pending after {}, going on",
                SWITCH_DRAIN_BOUND);
        } else {
            m_worker.stopTimer(Worker::Timer::SwitchDrain);
        }
        drain->done();
    };

    m_worker.startTimer(Worker::Timer::SwitchDrain, SWITCH_DRAIN_BOUND, [fire] { fire(true); });
    // Each strand runs its marker after every post queued on it before the switch. The finished
    // game's last data may still be on its way to those strands, so wait for it first.
    auto marker = [drain, fire] {
        if (--drain->left == 0) {
            fire(false);
        }
    };
    const auto deadline = steady_clock::now() + SWITCH_DRAIN_BOUND;
    std::uint64_t submittedBeforeGate = 0;
    {
        std::scoped_lock lock(m_switchGateMutex);
        submittedBeforeGate = m_switchGateGameData;
    }
    // Only data submitted before the gate: a game started since must not keep the drain waiting.
    m_worker.post([this, drain, marker, deadline, submittedBeforeGate] {
        // The pool runs submissions in any order, so a later one finishing proves nothing.
        while (oldestPendingGameData() <= submittedBeforeGate && !m_stop && !drain->fired
               && steady_clock::now() < deadline) {
            std::this_thread::sleep_for(SWITCH_DRAIN_POLL);
        }
        m_worker.postSessionQueue(marker);
        // A commit's publish runs on the Centrifugo strand, after the commit strand is done
        // with it, and reads the machine channel there: drained only once that is through too.
        m_worker.postCommitTask([this, marker] { onCentrifugoStrand(marker); });
    });
}

task_t Net::createSwitchMachineTask(const std::string &target,
                                    std::function<void(int, const std::string &)> reply)
{
    return createHttpRequestTask(
            REST_POST,
            HttpStatusCallback {[reply = std::move(reply)](Error /*error*/, int httpStatus,
                                                           const std::string &body) {
                reply(httpStatus, body);
            }},
            [this, target] {
                const json body {{JKEY_SWITCH_VENUEMACHINE, target}};
                return make_tuple(url(URL_SCORBITRON_SWITCH_MACHINE), cpr::Body {body.dump()});
            },
            [this](const cpr::Url &url, const cpr::Body &body, const cpr::Header &header,
                   const cpr::Timeout &timeout, bool /*resilient*/) {
                return m_vpinTransport.post ? m_vpinTransport.post(url, body, header)
                                            : HttpSessionPool::instance().Post(
                                                    url, body, header, timeout, sslOptions());
            },
            {AuthStatus::AuthenticatedCheckingPairing, AuthStatus::AuthenticatedUnpaired,
             AuthStatus::AuthenticatedPaired},
            false, false, false); // the reply carries a token: never logged
}

task_t Net::createSwitchReconcileTask(std::function<void(std::optional<std::string>)> done)
{
    // The scorbitron PATCH every startup sends: its reply is the server's view of the pairing.
    // Only read here; whatever it says is acted on by the switch, not by this request.
    return createHttpRequestTask(
            REST_PATCH,
            HttpStatusCallback {[done = std::move(done)](Error error, int /*httpStatus*/,
                                                         const std::string &reply) {
                if (error != Error::Success) {
                    done(std::nullopt);
                    return;
                }
                done(scorbitronMachine(reply));
            }},
            [this]() {
                return make_tuple(url(URL_SCORBITRON_OBJECT), cpr::Body {scorbitronObjectBody()});
            },
            [this](const cpr::Url &url, const cpr::Body &body, const cpr::Header &header,
                   const cpr::Timeout &timeout, bool /*resilient*/) {
                return m_vpinTransport.patch ? m_vpinTransport.patch(url, body, header)
                                             : HttpSessionPool::instance().Patch(
                                                     url, body, header, timeout, sslOptions());
            },
            {AuthStatus::AuthenticatedCheckingPairing, AuthStatus::AuthenticatedUnpaired,
             AuthStatus::AuthenticatedPaired});
}

void Net::postSwitchMachine(const std::string &target,
                            std::function<void(int, const std::string &)> reply)
{
    m_worker.post(createSwitchMachineTask(target, std::move(reply)));
}

void Net::matchTableMapping(TableMatchRequestData request, TableMatchCallback callback)
{
    auto body = tableMatchBody(request);
    if (!body) {
        WRN("API table match for key type '{}' refused: both kinds of evidence, or signatures "
            "that are not a non-empty JSON array",
            request.keyType);
        // Answered on the worker, as a sent request is, never on the caller's thread. Stopping
        // drains queued work, so a refusal run after shutdown began is FAILED, as a reply is.
        m_worker.post([this, callback = std::move(callback)] {
            if (callback) {
                callback(m_stop ? SB_TABLE_MATCH_FAILED : SB_TABLE_MATCH_INVALID,
                         TableMatchAnswer {});
            }
        });
        return;
    }
    DBG("API table match request: {}", *body);
    m_worker.post(createTableMatchTask(std::move(*body), std::move(callback)));
}

task_t Net::createTableMatchTask(std::string body, TableMatchCallback callback,
                                 std::optional<std::chrono::steady_clock::time_point> waitUntil)
{
    auto reply = [this, body, callback, waitUntil](Error error, int httpStatus,
                                                   const std::string &text) {
        // A 401 re-authenticates inline; if that failed only for now, authentication is still
        // pending and the lookup waits on the gate again. Every such wait shares one deadline,
        // the gate's own from the first, so a server that keeps answering 401 cannot hold it.
        const auto now = std::chrono::steady_clock::now();
        const auto until = waitUntil.value_or(now + AUTH_GATE_TIMEOUT);
        if (!m_stop && now < until && error == Error::NotPaired && httpStatus == 401
            && (m_status == AuthStatus::NotAuthenticated
                || m_status == AuthStatus::Authenticating)) {
            m_worker.post(createTableMatchTask(body, callback, until));
            return;
        }

        TableMatchAnswer answer;
        auto result = SB_TABLE_MATCH_FAILED;
        if (m_stop) {
            // Shutting down: whatever the gate or the request said, the lookup did not finish.
        } else if (error == Error::AuthFailed || error == Error::NotPaired) {
            // Authentication failed for good, or the gate's deadline passed.
            result = SB_TABLE_MATCH_NOT_AUTHENTICATED;
        } else if (httpStatus == 200) {
            if (auto parsed = parseTableMatch(text)) {
                answer = std::move(*parsed);
                result = SB_TABLE_MATCH_MAPPED;
            } else {
                ERR("API table match reply is malformed");
            }
        } else {
            result = tableMatchFailure(httpStatus, text);
        }
        if (httpStatus != 200) {
            // Whatever decided the result, a 401 included
            answer.errorCode = apiErrorCode(text);
            answer.errorAttr = apiErrorAttr(text);
        }
        answer.httpStatus = httpStatus;
        DBG("API table match reply: {}", text);
        INF("API table match: result {}, HTTP {}, code '{}'", static_cast<int>(result), httpStatus,
            answer.errorCode);
        if (callback) {
            callback(result, answer);
        }
    };

    return createHttpRequestTask(
            REST_POST, HttpStatusCallback {std::move(reply)},
            [this, body = std::move(body)] {
                return make_tuple(url(URL_SCORBITRON_TABLE_MAPPINGS), cpr::Body {body});
            },
            [this](const cpr::Url &url, const cpr::Body &body, const cpr::Header &header,
                   const cpr::Timeout &timeout, bool /*resilient*/) {
                return m_vpinTransport.post ? m_vpinTransport.post(url, body, header)
                                            : HttpSessionPool::instance().Post(
                                                    url, body, header, timeout, sslOptions());
            },
            {AuthStatus::AuthenticatedCheckingPairing, AuthStatus::AuthenticatedUnpaired,
             AuthStatus::AuthenticatedPaired},
            false, false,
            false,  // bodies are large: logged above, at debug level only
            false); // one request: no retry after no response
}

void Net::adoptSwitchedMachine(const std::string &target, const std::string &token,
                               MachineSwitch::Done done)
{
    // On the startup strand, where the scorbitron reply writes the same machine context.
    m_worker.postStartupQueue([this, target, token, done = std::move(done)]() mutable {
        adoptSwitchedMachineNow(target, token, std::move(done));
    });
}

void Net::adoptSwitchedMachineNow(const std::string &target, const std::string &token,
                                  MachineSwitch::Done done)
{
    // SPEC-0009 REQ-6.2: the reply's token is the new connection; no /socket/ request. Without
    // one (a switch confirmed after its reply was lost), the reconnect fetches a fresh token.
    const bool haveToken = !token.empty();
    {
        std::scoped_lock lock(m_cfTokenMutex);
        m_cfToken = token;
        ++m_cfTokenGeneration;
    }
    if (haveToken) {
        scheduleCentrifugoTokenRefresh(token, 0);
    }

    m_playersManager.clear();
    m_sessionPlayersTracker.clear();
    setMachineIdentity(target, true);

    bool nowPaired = false;
    {
        // As a 401 resets the status: never over a re-authentication that began meanwhile.
        std::scoped_lock lock(m_authMutex);
        if (m_status == AuthStatus::AuthenticatedUnpaired) {
            m_status = AuthStatus::AuthenticatedPaired;
            nowPaired = true;
        }
    }
    if (nowPaired) {
        notifyAuthStatusChanged();
    }

    restartCentrifugo(!haveToken);

    // The context initializeConnectionState() fetches. The scorbitron reply queues the machine
    // object behind these, so the last step re-queues itself to land after that too.
    m_worker.postStartupQueue(createSendScorbitronObjectTask());
    m_worker.postStartupQueue(createGetConfigTask());
    m_worker.postStartupQueue([this, done = std::move(done)]() mutable {
        m_worker.postStartupQueue(std::move(done));
    });
}

void Net::clearPairedMachineContext()
{
    setMachineIdentity({}, true);
}

void Net::emitPairingStatusEventIfChanged(bool isPaired)
{
    if (m_lastEmittedPairingState.has_value() && *m_lastEmittedPairingState == isPaired) {
        return;
    }
    m_lastEmittedPairingState = isPaired;
    m_eventManager->push(std::make_shared<PairingStatusChangedEvent>(isPaired));
}

void Net::onPaired()
{
    m_status = AuthStatus::AuthenticatedPaired;
    notifyAuthStatusChanged();
    initializeConnectionState();
    emitPairingStatusEventIfChanged(true);
    fetchTableMappings(true); // a pairing change lifts a refusal's stop
}

void Net::onUnpaired()
{
    m_status = AuthStatus::AuthenticatedUnpaired;
    clearPairedMachineContext();
    notifyAuthStatusChanged();
    emitPairingStatusEventIfChanged(false);
    restartCentrifugo();
    fetchTableMappings(true);
}

void Net::retryScorbitronObjectIfPairingUnresolved()
{
    if (m_stop || m_status != AuthStatus::AuthenticatedCheckingPairing) {
        return;
    }

    // This PATCH is the only request allowed to run while pairing is unresolved, and its reply is
    // the only thing that resolves it. Without a retry the status stays here for good, and every
    // other request waits out its deadline against a state nothing can change.
    WRN("API pairing still unresolved, retrying Scorbitron patch in {}s",
        m_scorbitronRetryBackoff.count());

    m_worker.startTimer(Worker::Timer::ScorbitronRetry, m_scorbitronRetryBackoff,
                        [this] { sendScorbitronObject(); });

    m_scorbitronRetryBackoff = std::min<std::chrono::seconds>(m_scorbitronRetryBackoff * 2,
                                                              SCORBITRON_RETRY_MAX_BACKOFF);
}

void Net::parseScorbitronObject(Error error, const std::string &reply, std::uint64_t gen)
{
    if (error != Error::Success) {
        retryScorbitronObjectIfPairingUnresolved();
        return;
    }

    try {
        json json = json::parse(reply);

        // "shortcode"
        if (const auto it = json.find(JKEY_SOBJ_SHORTCODE); it != json.end() && it->is_string()) {
            {
                std::scoped_lock lock(m_shortCodeMutex);
                it->get_to(m_cachedShortCode);
            }
            notifyShortCodeChanged();
        }

        // "machine"
        // A machine object without a usable id is no answer: it must not read as "unpaired".
        const auto parsedMachine = scorbitronMachine(reply);
        if (!parsedMachine) {
            ERR("API scorbitron reply has a machine with no id, pairing left as it is");
            retryScorbitronObjectIfPairingUnresolved();
            return;
        }
        const auto &replyMachine = *parsedMachine;
        const bool isPaired = !replyMachine.empty();

        // Stale (an authoritative change came after this request) or a switch is running: the
        // pairing here is not this reply's to write.
        // Accepted, and still current when written: an authoritative change in between refuses it.
        const bool accepted = acceptPairingReply(gen, replyMachine)
                           && setMachineIdentity(replyMachine, false, gen);
        // A reply that agrees with the machine a switch just adopted writes nothing (the switch
        // owns the context), but the machine object it would fetch is still owed.
        const bool agreesWithSwitch =
                !accepted && isPaired && replyMachine == venueMachine() && switchGateHeld();
        if ((accepted && isPaired) || agreesWithSwitch) {
            requestCreditsStatusIfReady();
            requestMachineObject();
        }
        if (accepted) {
        } else if (m_status == AuthStatus::AuthenticatedCheckingPairing && !switchGateHeld()) {
            // This reply would have settled the pairing; a newer change made it stale. Ask again,
            // or every request waiting on the pairing waits out its deadline.
            sendScorbitronObject();
        }

        const AuthStatus status =
                isPaired ? AuthStatus::AuthenticatedPaired : AuthStatus::AuthenticatedUnpaired;

        // Get release track url
        if (const auto configIt = json.find(JKEY_SOBJ_RELEASE_TRACK);
            configIt != json.end() && configIt->is_object()) {
            if (const auto urlIt = configIt->find(JKEY_SOBJ_RELEASE_URL);
                urlIt != configIt->end() && urlIt->is_string()) {
                urlIt->get_to(m_releaseTrackUrl);
            }
        }

        m_eventManager->push(std::make_shared<ConfigReceivedEvent>(json));

        m_scorbitronRetryBackoff = SCORBITRON_RETRY_INITIAL_BACKOFF;

        if (accepted && m_status != status) {
            m_status = status;
            notifyAuthStatusChanged();
            emitPairingStatusEventIfChanged(isPaired);
            fetchTableMappings(true); // a pairing change; a parked read may have given up
        }

    } catch (const std::exception &e) {
        ERR("API error parsing config reply: {}", e.what());
        retryScorbitronObjectIfPairingUnresolved();
    }
}

// Template implementation for generic HTTP request task
template<typename DeferredSetupT, typename HttpMethodT, typename CallbackT>
task_t Net::createHttpRequestTask(const char *requestType, CallbackT replyCallback,
                                  DeferredSetupT deferredSetup, HttpMethodT httpMethod,
                                  std::vector<AuthStatus> allowedStatuses,
                                  bool includeFingerprintHash, bool resilientTransferTimeouts,
                                  bool logReply, bool retryNoResponse)
{
    // A request that arrives before the status allows it is parked rather than run, and needs to
    // re-enter itself when the gate opens. The weak capture keeps the lambda from owning the
    // shared_ptr that owns the lambda.
    auto run = std::make_shared<task_t>();
    const std::weak_ptr<task_t> weakRun = run;

    *run = [this, weakRun, requestType, callback = std::move(replyCallback),
            deferredSetup = std::move(deferredSetup), httpMethod = std::move(httpMethod),
            allowedStatuses = std::move(allowedStatuses), includeFingerprintHash,
            resilientTransferTimeouts, logReply, retryNoResponse]() {
        switch (authGate(m_status, allowedStatuses, m_stop)) {
        case AuthGate::Ready:
            break;

        case AuthGate::Terminal:
            DBG("Can't send {} request, status does not allow it", requestType);
            invokeReply(callback, authGateError(), {}, 0);
            return;

        case AuthGate::Pending:
            // Give the thread back instead of holding it until the status settles. The whole
            // pool would otherwise end up parked here with nothing left to authenticate with.
            if (auto self = weakRun.lock()) {
                parkOnAuthGate([self] { (*self)(); }, asStringCallback(callback), allowedStatuses);
            }
            return;
        }

        Error error {Error::ApiError};
        std::string reply;
        // Status of the final attempt. Hoisted alongside `reply` because `r` below is scoped to
        // the retry loop; 0 means no HTTP response was ever received.
        int httpStatus = 0;

        for (int i = 0; i < NUM_RETRIES; ++i) {
            auto setupResult = deferredSetup();
            auto url = std::get<0>(setupResult);

            if (!checkAllowedStatuses(allowedStatuses)) {
                if (m_status == AuthStatus::AuthenticationFailed) {
                    DBG("Can't send {} request to {}, authentication failed!", requestType,
                        url.str());
                    error = Error::AuthFailed;
                } else {
                    DBG("Can't send {} request to {}, not paired!", requestType, url.str());
                    error = Error::NotPaired;
                }
                break;
            }

            INF("API {} request: {}", requestType, url.str());

            auto hdrs = authHeader();
            if (includeFingerprintHash && !m_fingerprintHash.empty()) {
                hdrs[HDR_KEY_FINGERPRINT_HASH] = m_fingerprintHash;
            }
            auto r = httpMethod(url, std::get<1>(setupResult), hdrs, cpr::Timeout {NET_TIMEOUT},
                                resilientTransferTimeouts);
            reply = std::move(r.text);
            httpStatus = r.status_code;

            // 304 answers only a conditional GET (the table mappings, the achievement
            // definitions), which asked for it.
            if ((r.status_code >= 200 && r.status_code < 300) || r.status_code == 304) {
                DBG("API {} request to {} OK, {}", requestType, url.str(),
                    logReply ? reply : std::string {"(reply not logged)"});
                error = Error::Success;
                noteRestSuccess(r.header);
                break;
            }

            if (logReply) {
                ERR("API {} request to {} FAILED: code={}, {}, reply: {}", requestType, url.str(),
                    r.status_code, r.error.message, reply);
            } else {
                // Its bodies stay at debug level, failures included
                ERR("API {} request to {} FAILED: code={}, {}", requestType, url.str(),
                    r.status_code, r.error.message);
                DBG("API {} request to {} FAILED, reply: {}", requestType, url.str(), reply);
            }

            if (r.status_code == 0) {
                noteRestTransportFailure();
                if (!retryNoResponse) {
                    break; // one attempt: the server may have acted on a request it never answered
                }
                std::this_thread::sleep_for(1000ms);
                continue;
            }

            if (r.status_code != 401) {
                break;
            }

            reauthenticateAfterUnauthorized();
        }

        invokeReply(callback, error, std::move(reply), httpStatus);
    };

    return [run] { (*run)(); };
}

// Test seam; see NetTestAccess in net.h. Instantiated here because createHttpRequestTask is
// defined in this translation unit.
template<typename CallbackT>
task_t NetTestAccess::make(Net &net, CallbackT callback, TestTransport transport,
                           std::string payload)
{
    return net.createHttpRequestTask(
            "TEST", std::move(callback),
            [payload = std::move(payload)] {
                return std::make_tuple(cpr::Url {"https://example.invalid/test/"},
                                       cpr::Body {payload});
            },
            [transport = std::move(transport)](const cpr::Url &url, const cpr::Body &body,
                                               const cpr::Header &header,
                                               const cpr::Timeout &timeout, bool resilient) {
                return transport(url, body, header, timeout, resilient);
            },
            // The status a freshly-constructed Net already has, so the auth gate opens without
            // authenticating.
            std::vector<AuthStatus> {AuthStatus::NotAuthenticated});
}

task_t NetTestAccess::request(Net &net, HttpStatusCallback callback, TestTransport transport,
                              std::string payload)
{
    return make(net, std::move(callback), std::move(transport), std::move(payload));
}

task_t NetTestAccess::request(Net &net, StringCallback callback, TestTransport transport,
                              std::string payload)
{
    return make(net, std::move(callback), std::move(transport), std::move(payload));
}

task_t NetTestAccess::downloadFile(Net &net, StringCallback callback, std::string url,
                                   std::string filename, DownloadTransport transport,
                                   DownloadOptions options, HttpHeaders headers)
{
    return net.createDownloadFileTask(std::move(callback), std::move(url), std::move(filename),
                                      std::move(headers), std::move(options), std::move(transport));
}

void NetTestAccess::setAuthTransport(Net &net, AuthTransport transport, AuthRetryTimer timer)
{
    net.m_authTransport = std::move(transport);
    net.m_authRetryTimer = std::move(timer);
}

void NetTestAccess::noteRestSuccess(Net &net, const cpr::Header &header)
{
    net.noteRestSuccess(header);
}

std::unique_lock<std::mutex> NetTestAccess::holdAuthLock(Net &net)
{
    return std::unique_lock(net.m_authMutex);
}

void NetTestAccess::runAuthentication(Net &net)
{
    net.createAuthenticateTask()();
}

void NetTestAccess::reauthenticateAfterUnauthorized(Net &net)
{
    net.reauthenticateAfterUnauthorized();
}

void NetTestAccess::setSigner(Net &net, SignerCallback signer)
{
    net.m_signer = std::move(signer);
}

void NetTestAccess::startTokenRefresh(Net &net, AuthStatus status, std::string token)
{
    net.m_status = status;
    {
        std::unique_lock lock(net.m_tokenMutex);
        net.m_stoken = std::move(token);
        net.m_tokenDeadline.reset();
    }
    net.m_isRefreshingToken = true;
}

void NetTestAccess::markRefreshing(Net &net)
{
    net.m_isRefreshingToken = true;
}

void NetTestAccess::setStopping(Net &net)
{
    net.m_stop = true;
}

bool NetTestAccess::isRefreshingToken(const Net &net)
{
    return net.m_isRefreshingToken;
}

std::string NetTestAccess::token(const Net &net)
{
    std::shared_lock lock(net.m_tokenMutex);
    return net.m_stoken;
}

std::size_t NetTestAccess::keyResolverCount(const Net &net)
{
    return net.m_keyResolvers.size();
}

int NetTestAccess::authFailures(const Net &net)
{
    return net.m_authFailures;
}

bool NetTestAccess::noteApiNotFound(Net &net, std::chrono::steady_clock::time_point at)
{
    return net.noteApiNotFound(at);
}

bool NetTestAccess::heartbeatOn(const Net &net)
{
    return net.m_heartbeatOn;
}

void NetTestAccess::setCentrifugoToken(Net &net, std::string token)
{
    std::scoped_lock lock(net.m_cfTokenMutex);
    net.m_cfToken = std::move(token);
}

std::string NetTestAccess::cachedCentrifugoToken(const Net &net)
{
    return net.cachedCentrifugoToken();
}

bool NetTestAccess::centrifugoTokenFetchInFlight(const Net &net)
{
    return net.m_cfTokenFetchInFlight;
}

void NetTestAccess::onCentrifugoError(Net &net, const centrifugo::Error &error)
{
    net.onCentrifugoError(error);
}

void NetTestAccess::scheduleCentrifugoTokenRefresh(Net &net, const std::string &token,
                                                   std::int64_t serverNow)
{
    net.scheduleCentrifugoTokenRefresh(token, serverNow);
}

std::optional<std::chrono::seconds> NetTestAccess::centrifugoTokenRefreshArmedIn(const Net &net)
{
    return net.m_cfTokenRefreshDelay;
}

std::optional<std::chrono::seconds> NetTestAccess::tokenRefreshArmedIn(const Net &net)
{
    return net.m_tokenRefreshDelay;
}

std::optional<std::chrono::seconds>
NetTestAccess::tokenRefreshDelay(std::optional<std::chrono::seconds> left)
{
    return detail::tokenRefreshDelay(left);
}

nlohmann::json NetTestAccess::scorbitronObject(Net &net)
{
    net.initScorbitronObject();
    return currentScorbitronObject(net);
}

std::string NetTestAccess::scorbitronObjectBody(const Net &net)
{
    return net.scorbitronObjectBody();
}

void NetTestAccess::checkNfcBootReason(Net &net)
{
    net.checkNfcBootReason();
}

nlohmann::json NetTestAccess::currentScorbitronObject(Net &net)
{
    std::scoped_lock lock(net.m_scorbitronObjectMutex);
    return net.m_scorbitronObject;
}

void NetTestAccess::scorbitronObjectSendDone(Net &net, bool sent)
{
    net.scorbitronObjectSendDone(sent);
}

void NetTestAccess::expireScorbitronRetries(Net &net)
{
    std::scoped_lock lock(net.m_scorbitronObjectMutex);
    for (auto &[field, unsent] : net.m_unsentScorbitronFields) {
        if (unsent.retryAt != steady_clock::time_point::max()) {
            unsent.retryAt = steady_clock::time_point::min();
        }
    }
}

void NetTestAccess::retryBuildIdentity(Net &net)
{
    net.retryBuildIdentity();
}

std::optional<seconds> NetTestAccess::scorbitronRetryBackoff(Net &net, const std::string &field)
{
    std::scoped_lock lock(net.m_scorbitronObjectMutex);
    const auto unsent = net.m_unsentScorbitronFields.find(field);
    if (unsent == net.m_unsentScorbitronFields.end()) {
        return std::nullopt;
    }
    return unsent->second.backoff;
}

void NetTestAccess::applyGameData(Net &net, const GameData &data, SessionFlags flags)
{
    net.applyGameData(data, flags);
}

task_t NetTestAccess::sessionCreateTask(Net &net, int sessionId)
{
    return net.createSessionCreateTask(sessionId, GameStartOrigin::StartButton, {});
}

task_t NetTestAccess::sessionUpdateTask(Net &net, int sessionId, SessionFlags flags)
{
    return net.createSessionUpdateTask(sessionId, flags);
}

bool NetTestAccess::hasGameSession(Net &net, int sessionId)
{
    std::scoped_lock lock(net.m_gameSessionsMutex);
    return net.m_gameSessions.count(sessionId) != 0;
}

void NetTestAccess::handlePublication(Net &net, const std::string &channel,
                                      const nlohmann::json &data)
{
    net.handlePublication(channel, data);
}

void NetTestAccess::seedGameSession(Net &net, int sessionId, const std::string &sessionUuid,
                                    bool active, const std::string &machineUuid)
{
    std::scoped_lock lock(net.m_gameSessionsMutex);
    auto &gameSession = net.m_gameSessions[sessionId];
    gameSession.sessionUuid = sessionUuid;
    gameSession.gameData.isGameActive = active;
    if (!machineUuid.empty()) {
        gameSession.machine = Net::MachineInfo {};
        gameSession.machine->machineUuid = machineUuid;
    }
}

void NetTestAccess::eraseFinishedSession(Net &net, int sessionId)
{
    std::scoped_lock lock(net.m_gameSessionsMutex);
    if (const auto it = net.m_gameSessions.find(sessionId); it != net.m_gameSessions.end()) {
        net.eraseFinishedSession(it);
    }
}

std::string NetTestAccess::activeSessionUuid(Net &net)
{
    return net.activeSessionUuid();
}

void NetTestAccess::processScores(Net &net, int sessionId, const nlohmann::json &scores)
{
    std::scoped_lock lock(net.m_gameSessionsMutex);
    net.processScoresAndPlayersProfiles(scores, net.m_gameSessions[sessionId]);
}

json NetTestAccess::scoreEntryFields(Net &net, int sessionId, sb_player_t player)
{
    std::scoped_lock lock(net.m_gameSessionsMutex);
    json score;
    net.m_gameSessions.at(sessionId).scoresMetadata.at(player).writeEntryFields(score);
    return score;
}

bool NetTestAccess::rearmAuthAfterFailure(Net &net, AuthStatus from)
{
    net.m_status = from;
    return net.rearmAuthAfterFailure();
}

KeyResolution NetTestAccess::resolveKeys(Net &net, const std::string &serverTimestamp)
{
    return net.resolveKeys(serverTimestamp);
}

void NetTestAccess::deferAuthentication(Net &net)
{
    net.deferAuthentication(true);
}

void NetTestAccess::onEmptySignature(Net &net, bool normalAuthentication)
{
    net.onEmptySignature(normalAuthentication);
}

void NetTestAccess::setSignerBusyCheck(Net &net, std::function<bool()> busy)
{
    net.m_signerBusy = std::move(busy);
}

void NetTestAccess::setStatus(Net &net, AuthStatus status)
{
    net.m_status = status;
}

void NetTestAccess::noteRestOutcome(Net &net, const cpr::Response &r)
{
    net.noteRestOutcome(r);
}

void NetTestAccess::setRealtimeConnected(Net &net, bool connected)
{
    net.m_cfState = connected ? centrifugo::ConnectionState::Connected
                              : centrifugo::ConnectionState::Disconnected;
}

void NetTestAccess::cancelAuthRetry(Net &net)
{
    net.m_worker.stopTimer(Worker::Timer::AuthRetry);
}

bool NetTestAccess::noteKeyResolutionDeferred(Net &net, std::chrono::steady_clock::time_point now)
{
    return net.noteKeyResolutionDeferred(now);
}

AuthStatus NetTestAccess::status(const Net &net)
{
    return net.m_status;
}

void NetTestAccess::setVpinTransport(Net &net, VpinTransport transport)
{
    net.m_vpinTransport = std::move(transport);
}

void NetTestAccess::setMachineUuid(Net &net, std::string machineUuid)
{
    net.setMachineIdentity(machineUuid, false);
}

void NetTestAccess::seedSwitchToken(Net &net, std::string token)
{
    std::scoped_lock lock(net.m_cfTokenMutex);
    net.m_cfToken = std::move(token);
    ++net.m_cfTokenGeneration;
}

void NetTestAccess::fetchCentrifugoTokenNow(Net &net, std::optional<std::uint64_t> asOf)
{
    net.fetchCentrifugoTokenNow(asOf);
}

std::uint64_t NetTestAccess::centrifugoTokenGeneration(const Net &net)
{
    return net.m_cfTokenGeneration.load();
}

void NetTestAccess::setupAndConnectCentrifugo(Net &net, bool fetchFreshToken,
                                              std::optional<std::uint64_t> requestedAt)
{
    net.setupAndConnectCentrifugo(fetchFreshToken, requestedAt);
}

int NetTestAccess::finishCentrifugoRebuild(Net &net, std::uint64_t gen)
{
    switch (net.finishCentrifugoRebuild(gen)) {
    case Net::RebuildStep::Connected:
        return REBUILD_CONNECTED;
    case Net::RebuildStep::Superseded:
        return REBUILD_SUPERSEDED;
    case Net::RebuildStep::RetryScheduled:
        return REBUILD_RETRY_SCHEDULED;
    case Net::RebuildStep::Stopped:
        break;
    }
    return -1;
}

std::optional<std::chrono::seconds> NetTestAccess::centrifugoRebuildRetryArmedIn(const Net &net)
{
    return net.m_cfRebuildRetryDelay;
}

void NetTestAccess::retryCentrifugoRebuild(Net &net, std::uint64_t gen)
{
    net.retryCentrifugoRebuild(gen);
}

bool NetTestAccess::hasCentrifugoClientOnStrand(Net &net)
{
    auto has = std::make_shared<std::promise<bool>>();
    auto result = has->get_future();
    net.onCentrifugoStrand([&net, has] { has->set_value(net.m_centrifugo != nullptr); });
    return result.wait_for(5s) == std::future_status::ready && result.get();
}

bool NetTestAccess::connectCentrifugoFor(Net &net, std::uint64_t gen)
{
    const auto *const before = net.m_centrifugo.get();
    net.connectCentrifugoFor(gen);
    return net.m_centrifugo && net.m_centrifugo.get() != before;
}

bool NetTestAccess::hasCentrifugoClient(const Net &net)
{
    return net.m_centrifugo != nullptr;
}

std::string NetTestAccess::machineUuid(const Net &net)
{
    return net.venueMachine();
}

void NetTestAccess::fetchTableMappingsNow(Net &net)
{
    {
        std::scoped_lock lock(net.m_tableMappingsFetchMutex);
        net.m_tableMappingsFetchInFlight = true;
    }
    net.createTableMappingsTask()();
}

bool NetTestAccess::tableMappingsFetchQueued(Net &net)
{
    std::scoped_lock lock(net.m_tableMappingsFetchMutex);
    return net.m_tableMappingsFetchInFlight;
}

void NetTestAccess::startWorker(Net &net)
{
    net.m_worker.start();
}

void NetTestAccess::setStatusAndNotify(Net &net, AuthStatus status)
{
    net.m_status = status;
    net.notifyAuthStatusChanged();
}

void NetTestAccess::runSwitchMachine(
        Net &net, const std::string &venueMachine, MachineSwitch::Callback callback,
        std::function<void(const std::string &, const std::string &, MachineSwitch::Done)> adopt)
{
    auto &steps = net.m_machineSwitch.steps();
    steps.drain = [](MachineSwitch::Done done) { done(); };
    steps.post = [&net](const std::string &target,
                        std::function<void(int, const std::string &)> reply) {
        net.createSwitchMachineTask(target, std::move(reply))();
    };
    steps.adopt = std::move(adopt);
    // Production's resolution, run inline as the steps above are, with the server asked inline.
    steps.resolve = [&net](const MachineSwitch::Outcome &outcome, const std::string &target,
                           const std::string &start, MachineSwitch::Resolved done) {
        net.resolveSwitchNow(
                outcome, target, start,
                [&net](std::function<void(std::optional<std::string>)> answer) {
                    net.createSwitchReconcileTask(std::move(answer))();
                },
                std::move(done));
    };
    steps.deliver = [](MachineSwitch::Done fn) { fn(); };
    net.switchMachine(venueMachine, std::move(callback));
}

bool NetTestAccess::switchGateHeld(Net &net)
{
    std::scoped_lock lock(net.m_switchGateMutex);
    return net.m_switchGateHeld;
}

std::size_t NetTestAccess::switchHeldPosts(Net &net)
{
    std::scoped_lock lock(net.m_switchGateMutex);
    return net.m_switchHeldPosts.size();
}

void NetTestAccess::postOrHoldForSwitch(Net &net, int sessionId, task_t post)
{
    net.postOrHoldForSwitch(sessionId, std::move(post));
}

bool NetTestAccess::foldIntoSwitch(Net &net)
{
    return net.foldIntoSwitch();
}

void NetTestAccess::staleScorbitronReply(Net &net, const std::string &venueMachine)
{
    const json reply =
            venueMachine.empty()
                    ? json {{JKEY_SOBJ_MACHINE_OBJ, nullptr}}
                    : json {{JKEY_SOBJ_MACHINE_OBJ, {{JKEY_SOBJ_MACHINE_UUID, venueMachine}}}};
    net.parseScorbitronObject(Error::Success, reply.dump(), net.machineGen());
}

std::optional<std::string> NetTestAccess::sessionMachine(Net &net, int sessionId)
{
    std::scoped_lock lock(net.m_gameSessionsMutex);
    const auto it = net.m_gameSessions.find(sessionId);
    if (it == net.m_gameSessions.end() || !it->second.machine) {
        return std::nullopt;
    }
    return it->second.machine->machineUuid;
}

std::uint64_t NetTestAccess::machineGen(const Net &net)
{
    return net.machineGen();
}

void NetTestAccess::unpairForTest(Net &net)
{
    net.onUnpaired();
}

void NetTestAccess::scorbitronRawReply(Net &net, const std::string &body)
{
    net.parseScorbitronObject(Error::Success, body, net.machineGen());
}

void NetTestAccess::scorbitronReplyFailed(Net &net)
{
    net.parseScorbitronObject(Error::ApiError, {}, net.machineGen());
}

std::chrono::seconds NetTestAccess::scorbitronRetryBackoff(const Net &net)
{
    return net.m_scorbitronRetryBackoff;
}

void NetTestAccess::scorbitronReplyAt(Net &net, const std::string &venueMachine, std::uint64_t gen)
{
    const json reply =
            venueMachine.empty()
                    ? json {{JKEY_SOBJ_MACHINE_OBJ, nullptr}}
                    : json {{JKEY_SOBJ_MACHINE_OBJ, {{JKEY_SOBJ_MACHINE_UUID, venueMachine}}}};
    net.parseScorbitronObject(Error::Success, reply.dump(), gen);
}

int NetTestAccess::machineObjectRequests(const Net &net)
{
    return net.m_machineObjectRequests;
}

int NetTestAccess::creditsStatusRequests(const Net &net)
{
    return net.m_creditsStatusRequests;
}

void NetTestAccess::configReplyAt(Net &net, const std::string &reply, std::uint64_t gen,
                                  std::optional<std::uint64_t> supportSignals,
                                  std::optional<std::uint64_t> sequence)
{
    const Net::ConfigRequest request {supportSignals.value_or(net.m_supportSignals.load()),
                                      sequence ? *sequence : sendConfigRequest(net)};
    net.onConfigReply(gen, request, Error::Success, reply);
}

task_t NetTestAccess::configTask(Net &net)
{
    return net.createGetConfigTask();
}

std::uint64_t NetTestAccess::sendConfigRequest(Net &net)
{
    return ++net.m_configRequests;
}

std::uint64_t NetTestAccess::supportSignals(const Net &net)
{
    return net.m_supportSignals.load();
}

void NetTestAccess::supportSignalAfter(Net &net, const SupportLogging &state,
                                       const std::function<void()> &whileHeld)
{
    std::scoped_lock lock(net.m_supportMutex);
    whileHeld();
    net.raiseSupportLoggingLocked(state, std::nullopt);
}

std::int32_t NetTestAccess::deviceMachineId(const Net &net)
{
    return net.m_deviceInfo.machineId;
}

bool NetTestAccess::scorbitronObjectQueued(const Net &net)
{
    return net.m_scorbitronObjectSends > 0;
}

void NetTestAccess::adoptForTest(Net &net, const std::string &target)
{
    net.setMachineIdentity(target, true);
    net.m_status = AuthStatus::AuthenticatedPaired;
}

void NetTestAccess::holdSwitchGate(Net &net)
{
    net.holdSwitchGate(true);
}

void NetTestAccess::releaseSwitchGate(Net &net)
{
    net.holdSwitchGate(false);
}

void NetTestAccess::setEventManager(Net &net, std::shared_ptr<EventManager> eventManager)
{
    net.m_eventManager = std::move(eventManager);
}

void NetTestAccess::handleHardwareProbe(Net &net, const nlohmann::json &payload)
{
    net.handleHardwareProbe(payload);
}

void NetTestAccess::handleControlScorbitron(Net &net, const nlohmann::json &message)
{
    net.handleControlScorbitron(message);
}

bool NetTestAccess::requestDiagnosticsUploadAt(Net &net, std::chrono::steady_clock::time_point now)
{
    return net.requestDiagnosticsUploadAt(now);
}

void NetTestAccess::handleProbeFlash(Net &net, const nlohmann::json &payload)
{
    net.handleProbeFlash(payload);
}

void NetTestAccess::handleCompetitionGoal(Net &net, const nlohmann::json &payload)
{
    net.handleCompetitionGoal(payload);
}

void NetTestAccess::handleAttemptControl(Net &net, const nlohmann::json &payload)
{
    net.handleAttemptControl(payload);
}

void NetTestAccess::requestOpenProbeFlash(Net &net, bool startup)
{
    net.requestOpenProbeFlash(startup);
}

void NetTestAccess::onProbeFlashOpenReply(Net &net, Error error, int httpStatus,
                                          const std::string &body)
{
    net.onProbeFlashOpenReply(error, httpStatus, body);
}

void NetTestAccess::markProbeFlashRunSeen(Net &net, const std::string &runId)
{
    net.markProbeFlashRunSeen(runId);
}

void NetTestAccess::requestPreparePending(Net &net, bool startup)
{
    net.requestPreparePending(startup);
}

void NetTestAccess::checkReleaseTrackReply(Net &net, Error error, const std::string &reply,
                                           RecheckCallback report)
{
    net.checkReleaseTrackReply(error, reply, report);
}

void NetTestAccess::markKnownNfcRunsSeen(Net &net)
{
    net.markKnownNfcRunsSeen();
}

void NetTestAccess::setNfcFlashable(Net &net, bool flashable)
{
    net.m_nfcFlashable = flashable;
}

bool NetTestAccess::nfcFlashIdle(Net &net)
{
    return net.nfcFlashIdle();
}

void NetTestAccess::resendDueProbeFlashResults(Net &net, std::chrono::steady_clock::time_point now)
{
    net.resendDueProbeFlashResults(now);
}

size_t NetTestAccess::pendingProbeFlashResults(Net &net)
{
    std::lock_guard<std::mutex> lock(net.m_probeFlashMutex);
    return net.m_probeFlashResults.size();
}

void NetTestAccess::setNfcStateDirs(Net &net, std::vector<std::filesystem::path> dirs)
{
    net.m_nfcStateDirs = std::move(dirs);
}

void NetTestAccess::submitNfcFlashResult(Net &net, const std::string &runId,
                                         const nlohmann::json &result)
{
    net.submitNfcFlashResult(runId, result);
}

void NetTestAccess::resendKeptNfcFlashResults(Net &net, const std::string &skipRunId)
{
    net.resendKeptNfcFlashResults(skipRunId);
}

std::optional<std::chrono::steady_clock::time_point> NetTestAccess::probeFlashRetryAt(Net &net)
{
    std::lock_guard<std::mutex> lock(net.m_probeFlashMutex);
    return net.m_probeFlashRetryAt;
}

void NetTestAccess::expireProbeFlashRun(Net &net)
{
    std::lock_guard<std::mutex> lock(net.m_probeFlashMutex);
    net.m_probeFlashRunExpires = std::chrono::steady_clock::time_point::min();
}

task_t NetTestAccess::hardwareProbeResult(Net &net, const std::string &runId, std::string body,
                                          HttpStatusCallback callback, TestTransport transport)
{
    return net.createHttpRequestTask(
            "TEST", net.hardwareProbeResultReply(runId, std::move(callback)),
            net.hardwareProbeResultSetup(runId, std::move(body)),
            [transport = std::move(transport)](const cpr::Url &url, const cpr::Body &body,
                                               const cpr::Header &header,
                                               const cpr::Timeout &timeout, bool resilient) {
                return transport(url, body, header, timeout, resilient);
            },
            std::vector<AuthStatus> {AuthStatus::NotAuthenticated});
}

task_t NetTestAccess::hardwareProbeSdkResult(Net &net, const std::string &runId,
                                             TestTransport transport, bool forceReDetect)
{
    return net.createHttpRequestTask(
            "TEST", net.hardwareProbeSdkResultReply(runId),
            net.hardwareProbeSdkResultSetup(runId, forceReDetect),
            [transport = std::move(transport)](const cpr::Url &url, const cpr::Body &body,
                                               const cpr::Header &header,
                                               const cpr::Timeout &timeout, bool resilient) {
                return transport(url, body, header, timeout, resilient);
            },
            std::vector<AuthStatus> {AuthStatus::NotAuthenticated});
}

int NetTestAccess::hardwareProbeSdkPosts(const Net &net)
{
    return net.m_hardwareProbeSdkPosts.load();
}

void NetTestAccess::updateDiscoveryDescription(Net &net)
{
    net.updateDiscoveryDescription();
}

void NetTestAccess::setProbesManager(Net &net, std::shared_ptr<nfc::ProbesManager> manager)
{
    net.m_isNfcCapable = manager && manager->hasNfc();
    net.m_probesManager = std::move(manager);
}

bool NetTestAccess::reattachNfc(Net &net, int attemptsLeft)
{
    net.m_nfcReattachLeft = attemptsLeft;
    net.m_nfcRetag = true;
    net.reattachNfc();
    return !net.m_nfcRetag; // consumed by a found pad
}

bool NetTestAccess::nfcCapable(const Net &net)
{
    return net.m_isNfcCapable;
}

void NetTestAccess::setNfcCapable(Net &net, bool capable)
{
    net.m_isNfcCapable = capable;
}

void NetTestAccess::setNfcNonces(Net &net, std::vector<std::string> nonces)
{
    std::scoped_lock lock(net.m_noncesMutex);
    net.m_nonces = std::move(nonces);
}

void NetTestAccess::setNfcTag(Net &net)
{
    net.setNfcTag();
}

task_t Net::createGetRequestTask(StringCallback replyCallback, deferred_get_setup_t deferredSetup,
                                 std::vector<AuthStatus> allowedStatuses)
{
    return createHttpRequestTask(
            REST_GET, std::move(replyCallback), std::move(deferredSetup),
            [this](const cpr::Url &url, const cpr::Parameters &params, const cpr::Header &header,
                   const cpr::Timeout &timeout, bool resilient) {
                auto &pool = HttpSessionPool::instance();
                if (resilient) {
                    return pool.Get(url, params, header, cpr::Timeout {NET_TRANSFER_TOTAL_TIMEOUT},
                                    cpr::ConnectTimeout {NET_CONNECT_TIMEOUT},
                                    cpr::LowSpeed {NET_TRANSFER_LOW_SPEED_BPS,
                                                   NET_TRANSFER_LOW_SPEED_STALL_TIME},
                                    sslOptions());
                }
                return pool.Get(url, params, header, timeout, sslOptions());
            },
            std::move(allowedStatuses));
}

template<typename CallbackT>
task_t Net::createPostRequestTask(CallbackT replyCallback, deferred_post_setup_t deferredSetup,
                                  std::vector<AuthStatus> allowedStatuses,
                                  bool includeFingerprintHash)
{
    return createHttpRequestTask(
            REST_POST, std::move(replyCallback), std::move(deferredSetup),
            [this](const cpr::Url &url, const cpr::Body &body, const cpr::Header &header,
                   const cpr::Timeout &timeout, bool resilient) {
                auto &pool = HttpSessionPool::instance();
                if (resilient) {
                    return pool.Post(url, body, header, cpr::Timeout {NET_TRANSFER_TOTAL_TIMEOUT},
                                     cpr::ConnectTimeout {NET_CONNECT_TIMEOUT},
                                     cpr::LowSpeed {NET_TRANSFER_LOW_SPEED_BPS,
                                                    NET_TRANSFER_LOW_SPEED_STALL_TIME},
                                     sslOptions());
                }
                return pool.Post(url, body, header, timeout, sslOptions());
            },
            std::move(allowedStatuses), includeFingerprintHash);
}

task_t Net::createPostMultipartRequestTask(StringCallback replyCallback,
                                           deferred_post_multipart_setup_t deferredSetup,
                                           std::vector<AuthStatus> allowedStatuses)
{
    return createHttpRequestTask(
            REST_POST, std::move(replyCallback), std::move(deferredSetup),
            [this](const cpr::Url &url, const SafeMultipart &multipart, cpr::Header header,
                   const cpr::Timeout &timeout, bool resilient) {
                header[HDR_KEY_CONTENT_TYPE] = HDR_VAL_CONTENT_MULTIPART;
                if (resilient) {
                    return cpr::Post(url, multipart.get(), header,
                                     cpr::Timeout {NET_TRANSFER_TOTAL_TIMEOUT},
                                     cpr::ConnectTimeout {NET_CONNECT_TIMEOUT},
                                     cpr::LowSpeed {NET_TRANSFER_LOW_SPEED_BPS,
                                                    NET_TRANSFER_LOW_SPEED_STALL_TIME},
                                     sslOptions());
                }
                return cpr::Post(url, multipart.get(), header, timeout, sslOptions());
            },
            std::move(allowedStatuses), false, true);
}

template<typename CallbackT>
task_t Net::createPatchRequestTask(CallbackT replyCallback, deferred_patch_setup_t deferredSetup,
                                   std::vector<AuthStatus> allowedStatuses)
{
    return createHttpRequestTask(
            REST_PATCH, std::move(replyCallback), std::move(deferredSetup),
            [this](const cpr::Url &url, const cpr::Body &body, const cpr::Header &header,
                   const cpr::Timeout &timeout, bool resilient) {
                auto &pool = HttpSessionPool::instance();
                if (resilient) {
                    return pool.Patch(url, body, header, cpr::Timeout {NET_TRANSFER_TOTAL_TIMEOUT},
                                      cpr::ConnectTimeout {NET_CONNECT_TIMEOUT},
                                      cpr::LowSpeed {NET_TRANSFER_LOW_SPEED_BPS,
                                                     NET_TRANSFER_LOW_SPEED_STALL_TIME},
                                      sslOptions());
                }
                return pool.Patch(url, body, header, timeout, sslOptions());
            },
            std::move(allowedStatuses));
}

task_t Net::createPatchMultipartRequestTask(StringCallback replyCallback,
                                            deferred_patch_multipart_setup_t deferredSetup,
                                            std::vector<AuthStatus> allowedStatuses,
                                            bool includeFingerprintHash)
{
    return createHttpRequestTask(
            REST_PATCH, std::move(replyCallback), std::move(deferredSetup),
            [this](const cpr::Url &url, const SafeMultipart &multipart, cpr::Header header,
                   const cpr::Timeout &timeout, bool resilient) {
                header[HDR_KEY_CONTENT_TYPE] = HDR_VAL_CONTENT_MULTIPART;
                if (resilient) {
                    return cpr::Patch(url, multipart.get(), header,
                                      cpr::Timeout {NET_TRANSFER_TOTAL_TIMEOUT},
                                      cpr::ConnectTimeout {NET_CONNECT_TIMEOUT},
                                      cpr::LowSpeed {NET_TRANSFER_LOW_SPEED_BPS,
                                                     NET_TRANSFER_LOW_SPEED_STALL_TIME},
                                      sslOptions());
                }
                return cpr::Patch(url, multipart.get(), header, timeout, sslOptions());
            },
            std::move(allowedStatuses), includeFingerprintHash, true);
}

task_t Net::createDownloadFileTask(StringCallback replyCallback, std::string url,
                                   std::string filename, HttpHeaders extraHeaders,
                                   DownloadOptions options,
                                   NetTestAccess::DownloadTransport transport)
{
    return [this, callback = std::move(replyCallback), url = std::move(url),
            filename = std::move(filename), extraHeaders = std::move(extraHeaders), options,
            transport = std::move(transport)]() {
        Error error {Error::ApiError};
        std::string reply;
        int statusCode = 0;
        bool openedFile = false;
        std::string limitBroken; // why the download was refused, for the reply

        const auto fullUrl = this->url(url);
        std::string finalUrl = fullUrl.str(); // where the last attempt ended, after any redirects

        const auto elidedUrl = elideUrl(fullUrl.str());

        // Download into a private sibling and rename on success, so @c filename is only ever
        // replaced by a complete file.
        boost::system::error_code pathEc;
        const auto suffix = fs::unique_path("%%%%-%%%%-%%%%-%%%%", pathEc);
        const std::string tempName = filename + ".part-" + suffix.string();
        if (pathEc) {
            ERR("API Can't name a temporary file for: {}, {}", filename, pathEc.message());
            error = Error::FileError;
        }

        // Under a redirect policy curl does not follow redirects; each is checked, and followed by
        // hand only to an allowed target, so no body from a refused host is ever written.
        constexpr int MAX_REDIRECTS = 5;
        const bool manualRedirects = options.redirect != RedirectPolicy::Follow;

        for (int i = 0; i < NUM_RETRIES && !pathEc; ++i) {
            std::ofstream file;
            std::optional<DownloadSink> sink;
            cpr::Response r;
            uint64_t written = 0;
            bool fileOpened = true;
            std::string target = fullUrl.str();

            for (int hop = 0;; ++hop) {
                // Truncate on every attempt and hop: neither a retry nor a redirect keeps bytes.
                file = std::ofstream(tempName, std::ios::binary | std::ios::trunc);
                if (!file.is_open()) {
                    ERR("API Can't open file for writing: {}", tempName);
                    fileOpened = false;
                    break;
                }
                openedFile = true;

                INF("API Download file: {}", elideUrl(target));

                // Device auth only ever goes to the API host, wherever a redirect leads
                auto headers = isInternalDownloadForAuth(target, m_hostname, m_deviceInfo)
                                     ? authHeader()
                                     : cpr::Header {};
                // The caller's own credentials stay with the origin they were meant for
                const bool sameOrigin = isSameOrigin(target, fullUrl.str());
                for (const auto &[k, v] : extraHeaders) {
                    if (!sameOrigin
                        && (boost::algorithm::iequals(k, "authorization")
                            || boost::algorithm::iequals(k, "proxy-authorization")
                            || boost::algorithm::iequals(k, "cookie"))) {
                        continue;
                    }
                    headers[k] = v;
                }

                // With a size limit the body goes through a sink that counts it as written,
                // after curl has decoded it, and aborts the transfer before a byte past the limit
                // is written. Without options this is the plain download it always was.
                sink.reset();
                if (options.maxBytes) {
                    sink.emplace(file, *options.maxBytes);
                }
                const auto fetch = [&](auto &&...extra) {
                    const auto timeouts =
                            std::make_tuple(cpr::Timeout {NET_TRANSFER_TOTAL_TIMEOUT},
                                            cpr::ConnectTimeout {NET_CONNECT_TIMEOUT},
                                            cpr::LowSpeed {NET_TRANSFER_LOW_SPEED_BPS,
                                                           NET_TRANSFER_LOW_SPEED_STALL_TIME});
                    // The announced Content-Length is not checked: it may be a redirect's own, or
                    // count encoded bytes where the limit counts decoded ones.
                    if (sink) {
                        return cpr::Download(
                                cpr::WriteCallback {[&sink](std::string_view data, intptr_t) {
                                    return sink->write(data);
                                }},
                                cpr::Url {target}, std::get<0>(timeouts), std::get<1>(timeouts),
                                std::get<2>(timeouts), headers, sslOptions(), extra...);
                    }
                    return cpr::Download(file, cpr::Url {target}, std::get<0>(timeouts),
                                         std::get<1>(timeouts), std::get<2>(timeouts), headers,
                                         sslOptions(), extra...);
                };
                if (transport) {
                    r = transport(file, cpr::Url {target}, headers);
                } else if (manualRedirects) {
                    r = fetch(cpr::Redirect {0L, false, false, cpr::PostRedirectFlags::NONE});
                } else {
                    r = fetch();
                }
                written = static_cast<uint64_t>(std::max<std::streamoff>(file.tellp(), 0));
                file.close();

                const auto location = r.header["location"];
                if (!manualRedirects || !isRedirectStatus(r.status_code) || location.empty()) {
                    break;
                }
                const auto next = resolveRedirect(target, location);
                if (next && hop >= MAX_REDIRECTS) {
                    limitBroken = fmt::format("more than {} redirects", MAX_REDIRECTS);
                    break;
                }
                if (!next || !redirectAllowed(options, target, *next)) {
                    limitBroken =
                            fmt::format("redirect to {}", hostForReply(next.value_or(location)));
                    break;
                }
                INF("API Download file: following redirect to {}", elideUrl(*next));
                target = *next;
            }
            if (!fileOpened) {
                error = Error::FileError;
                break;
            }
            reply = std::move(r.text);
            statusCode = r.status_code;
            // When curl followed the redirects itself, only the response knows where they led
            finalUrl = manualRedirects || r.url.str().empty() ? target : r.url.str();

            // Only a body the server sent as a success breaks the limit: an error page past it is
            // handled as the error it is, retried or not by its status. A test transport writes
            // straight to the file, so what was written is checked too.
            const bool success = statusCode >= 200 && statusCode < 300;
            if (limitBroken.empty() && options.maxBytes && success
                && ((sink && sink->limitHit()) || written > *options.maxBytes)) {
                limitBroken = fmt::format("body exceeds the {} byte limit", *options.maxBytes);
            }
            if (!limitBroken.empty()) {
                ERR("API Download file refused: {}, url: {}", limitBroken, elidedUrl);
                error = Error::LimitExceeded;
                break;
            }

            // cpr ignores write failures (e.g. disk full), so check the stream ourselves.
            if (file.fail()) {
                ERR("API Download file: write failed: {}, code={}", tempName, statusCode);
                error = Error::FileError;
                break;
            }

            // curl keeps the 200 when the connection drops mid-body, so the status alone is not
            // proof that the whole body arrived.
            if (statusCode == 200 && r.error.code == cpr::ErrorCode::OK) {
                // Checked on the complete file, so what is kept is exactly what was asked for
                if (options.sha256) {
                    const auto actual = nfc_flash::sha256File(tempName);
                    if (actual.empty()) { // our own read failed: not the server's fault
                        ERR("API Download file: can't hash {} to check its sha256", tempName);
                        error = Error::FileError;
                        break;
                    }
                    if (actual != *options.sha256) {
                        limitBroken = "sha256 mismatch";
                        ERR("API Download file refused: {}, url: {}", limitBroken, elidedUrl);
                        error = Error::LimitExceeded;
                        break;
                    }
                }
                boost::system::error_code ec;
                fs::rename(tempName, filename, ec);
                if (ec) {
                    ERR("API Can't move download into place: {}, {}", filename, ec.message());
                    error = Error::FileError;
                } else {
                    DBG("API Download file: ok, {}", reply);
                    error = Error::Success;
                }
                break;
            }

            error = Error::ApiError;
            ERR("API Download file failed: code={}, message: {}, reply: {}, url: {}", statusCode,
                r.error.message, reply, elidedUrl);

            if (statusCode >= 400) {
                break;
            }
        }

        if (error != Error::Success && openedFile) {
            boost::system::error_code ec;
            fs::remove(tempName, ec);
            if (ec) {
                WRN("API Can't remove partial download: {}, {}", tempName, ec.message());
            }
        }

        if (callback) {
            // Plain downloads keep their reply; with options it also names where the download
            // ended, so a caller can check the final URL.
            const auto ended =
                    options.given ? fmt::format(", final url: {}", finalUrl) : std::string {};
            callback(error, limitBroken.empty()
                                    ? fmt::format("HTTP CODE: {}, url: {}, to file: {}{}",
                                                  statusCode, url, filename, ended)
                                    : fmt::format("HTTP CODE: {}, url: {}, refused: {}{}",
                                                  statusCode, url, limitBroken, ended));
        }
    };
}

task_t Net::createDownloadBufferTask(VectorCallback replyCallback, std::string url,
                                     size_t reserveBufferSize, HttpHeaders extraHeaders)
{
    return [this, callback = std::move(replyCallback), url = std::move(url), reserveBufferSize,
            extraHeaders = std::move(extraHeaders)]() {
        Error error {Error::ApiError};
        std::vector<uint8_t> buffer;
        if (reserveBufferSize > 0) {
            try {
                buffer.reserve(reserveBufferSize);
            } catch (const std::exception &e) { // only a hint: an absurd size must not end the host
                WRN("API download buffer: can't reserve {} bytes ({}), continuing without",
                    reserveBufferSize, e.what());
            }
        }

        const auto fullUrl = this->url(url);
        const bool isInternal = isInternalDownloadForAuth(fullUrl.str(), m_hostname, m_deviceInfo);

        auto headers = isInternal ? authHeader() : cpr::Header {};
        for (const auto &[k, v] : extraHeaders) {
            headers[k] = v;
        }

        const auto elidedUrl = elideUrl(fullUrl.str());

        for (int i = 0; i < NUM_RETRIES; ++i) {
            INF("API Download buffer: {}", elidedUrl);

            // Pooled, so consecutive downloads from one origin (e.g. achievement artwork from the
            // CDN) share a connection instead of each paying a TLS handshake
            auto r = HttpSessionPool::instance().Get(
                    fullUrl, headers, cpr::Timeout {NET_TRANSFER_TOTAL_TIMEOUT},
                    cpr::ConnectTimeout {NET_CONNECT_TIMEOUT},
                    cpr::LowSpeed {NET_TRANSFER_LOW_SPEED_BPS, NET_TRANSFER_LOW_SPEED_STALL_TIME},
                    sslOptions());

            if (r.status_code == 200) {
                const auto *data = reinterpret_cast<const uint8_t *>(r.text.data());
                buffer.assign(data, data + r.text.size());

                if (buffer.size() > MAX_BUFFER_DOWNLOAD_SIZE) {
                    ERR("API Download buffer: too big, {} bytes", buffer.size());
                    buffer.clear();
                    error = Error::ApiError;
                    break;
                }

                DBG("API Download buffer: ok, {} bytes", buffer.size());
                error = Error::Success;
                break;
            }

            error = Error::ApiError;
            ERR("API Download buffer failed: code={}, message: {}, reply: {}, url: {}",
                r.status_code, r.error.message, r.text, elidedUrl);

            if (r.status_code >= 400) {
                break;
            }
        }

        if (callback) {
            callback(error, std::move(buffer));
        }
    };
}

cpr::Header Net::header() const
{
    return cpr::Header {{HDR_KEY_CACHE_CONTROL, HDR_VAL_NO_CACHE}};
}

cpr::Header Net::authHeader() const
{
    auto h = header();
    std::shared_lock tokenLock(m_tokenMutex);
    h[HDR_KEY_AUTHORIZATION] = HDR_VAL_BEARER + m_stoken;
    h[HDR_KEY_CONTENT_TYPE] = HDR_VAL_CONTENT_JSON;
    return h;
}

cpr::SslOptions Net::sslOptions() const
{
    return makeSslOptions();
}

bool Net::checkAllowedStatuses(const std::vector<AuthStatus> &allowedStatuses) const
{
    return std::ranges::any_of(allowedStatuses,
                               [this](AuthStatus status) { return status == m_status; });
}

Error Net::authGateError() const
{
    return m_status == AuthStatus::AuthenticationFailed ? Error::AuthFailed : Error::NotPaired;
}

void Net::parkOnAuthGate(task_t resume, StringCallback callback,
                         std::vector<AuthStatus> allowedStatuses)
{
    std::scoped_lock lock(m_authGateMutex);

    m_authGateWaiters.push_back({
            .resume = std::move(resume),
            .callback = std::move(callback),
            .allowedStatuses = std::move(allowedStatuses),
            .deadline = steady_clock::now() + AUTH_GATE_TIMEOUT,
            .executor = m_worker.currentStrandExecutor(),
    });

    armAuthGateTimer();
}

void Net::armAuthGateTimer()
{
    if (m_authGateWaiters.empty()) {
        m_worker.stopTimer(Worker::Timer::AuthGate);
        return;
    }

    const auto earliest =
            std::ranges::min(m_authGateWaiters, {}, &AuthGateWaiter::deadline).deadline;
    m_worker.startTimer(Worker::Timer::AuthGate,
                        std::max(earliest - steady_clock::now(), steady_clock::duration::zero()),
                        [this] { notifyAuthStatusChanged(); });
}

void Net::notifyAuthStatusChanged()
{
    std::vector<AuthGateWaiter> resumable;
    std::vector<AuthGateWaiter> giveUp;

    {
        std::scoped_lock lock(m_authGateMutex);

        const auto now = steady_clock::now();
        std::vector<AuthGateWaiter> stillWaiting;
        stillWaiting.reserve(m_authGateWaiters.size());

        for (auto &waiter : m_authGateWaiters) {
            switch (authGate(m_status, waiter.allowedStatuses, m_stop)) {
            case AuthGate::Ready:
                resumable.push_back(std::move(waiter));
                break;
            case AuthGate::Terminal:
                giveUp.push_back(std::move(waiter));
                break;
            case AuthGate::Pending:
                if (waiter.deadline <= now) {
                    giveUp.push_back(std::move(waiter));
                } else {
                    stillWaiting.push_back(std::move(waiter));
                }
                break;
            }
        }

        m_authGateWaiters = std::move(stillWaiting);
        armAuthGateTimer();
    }

    // Outside the lock: these run application callbacks, which are free to issue more requests
    // and park again.
    for (auto &waiter : resumable) {
        boost::asio::post(waiter.executor, std::move(waiter.resume));
    }

    for (auto &waiter : giveUp) {
        if (!waiter.callback) {
            continue;
        }
        boost::asio::post(waiter.executor,
                          [callback = std::move(waiter.callback), error = authGateError()] {
                              callback(error, std::string {});
                          });
    }
}

namespace {

std::optional<std::string> scoreEntryUuid(const json &score, const char *key)
{
    const auto it = score.find(key);
    if (it == score.end() || !it->is_string()) {
        return std::nullopt;
    }
    const auto &uuid = it->get_ref<const std::string &>();
    if (!isUuid(uuid)) {
        return std::nullopt;
    }
    return uuid;
}

} // namespace

void Net::ScoreMetadata::readEntryFields(const json &score)
{
    // A reply can clear the slot's entry while the game is still running.
    tournamentUuid = scoreEntryUuid(score, JKEY_SCR_TOURNAMENT_UUID);
    competitionUuid = scoreEntryUuid(score, JKEY_SCR_COMPETITION_UUID);
}

void Net::processScoresAndPlayersProfiles(const json &val, GameSession &gameSession)
{
    // Process scores
    try {
        for (const auto &obj : val) {
            sb_player_t playerNum = obj.at(JKEY_SCR_POSITION).get<sb_player_t>();

            // Create or get the metadata entry
            auto &metadata = gameSession.scoresMetadata[playerNum];

            obj.at(JKEY_SCR_ID).get_to(metadata.id);
            obj.at(JKEY_SCR_IS_NFC_VERIFIED).get_to(metadata.isNfcVerified);
            metadata.readEntryFields(obj);
        }
    } catch (const std::exception &e) {
        ERR("Error parsing player score: {}", e.what());
    }

    // Process players profiles. They belong to the machine this game ran on: a reply that outlives
    // a move (as past a switch's drain bound) adds none to the machine the device is on now.
    const auto live = machine().machineUuid;
    if (gameSession.machine && gameSession.machine->machineUuid != live) {
        return;
    }

    // Competition starts are decided from this session's own seats, never from the shared
    // profiles, which a reply for another session may rewrite meanwhile
    if (!gameSession.sessionUuid.empty() && val.is_array()) {
        SessionSeats seats;
        for (const auto &obj : val) {
            const auto position = obj.is_object() ? obj.find(JKEY_SCR_POSITION) : obj.end();
            const auto player = obj.is_object() ? obj.find(JKEY_SCR_PLAYER) : obj.end();
            if (position == obj.end() || !position->is_number_unsigned() || player == obj.end()
                || !player->is_object()) {
                continue;
            }
            if (const auto id = player->find(JKEY_PLAYER_ID);
                id != player->end() && id->is_string()) {
                // Read from the row itself: the loop above stops at a malformed row, which would
                // leave a later slot's cached entry from an earlier reply
                ScoreMetadata entry;
                entry.readEntryFields(obj);
                seats.emplace(position->get<sb_player_t>(),
                              SessionSeat {id->get<std::string>(), entry.entryUuid().value_or("")});
            }
        }
        std::scoped_lock lock(m_sessionPlayersCallbackMutex);
        if (m_sessionPlayersCallback) {
            m_sessionPlayersCallback(gameSession.sessionUuid, std::move(seats));
        }
    }

    if (!gameSession.sessionUuid.empty()) {
        if (auto change = m_sessionPlayersTracker.update(gameSession.sessionUuid,
                                                         sessionPlayersFromScores(val))) {
            // The game is on the live machine (checked above); naming it lets an app that has
            // switched away by the time this is delivered ignore it
            m_eventManager->push(std::make_shared<SessionPlayersChangedEvent>(
                    live, gameSession.sessionUuid, change->isFirst,
                    gameSession.gameData.isGameActive, std::move(change->players)));
        }
        // Only a running game arms it; a finished game's reply leaves it alone, and the timer
        // stops by itself once no game is running
        if (gameSession.gameData.isGameActive) {
            armSessionPlayersRefresh();
        }
    }

    if (auto changedProfiles = m_playersManager.setProfiles(val, live)) {
        {
            std::scoped_lock lock(m_playersChangedCallbackMutex);
            if (m_playersChangedCallback) {
                m_playersChangedCallback(*changedProfiles);
            }
        }
        m_eventManager->push(std::make_shared<PlayersUpdatedEvent>(std::move(*changedProfiles)));
    }

    if (m_deviceInfo.autoDownloadPlayerPics) {
        const auto toDownload = m_playersManager.picturesToDownload();
        for (const auto &[playerNum, pictureUrl] : toDownload) {
            m_playersManager.setPicture(pictureUrl, Picture {});
            downloadBuffer(true, // Async download
                           [this, playerNum = playerNum,
                            pictureUrl = pictureUrl](Error error, std::vector<uint8_t> data) {
                               if (error == Error::Success) {
                                   m_playersManager.setPicture(pictureUrl, data);
                                   m_eventManager->push(std::make_shared<PlayerPictureReadyEvent>(
                                           playerNum, std::move(data)));
                               } else {
                                   ERR("Picture download failed: {}", static_cast<int>(error));
                                   m_playersManager.removePicture(pictureUrl);
                               }
                           },
                           pictureUrl, PICTURE_BUFFER_RESERVE,
                           {{HDR_KEY_ACCEPT_CONTENT, HDR_VAL_CONTENT_OCTET}});
        }
    }
}

void Net::onCentrifugoStrand(task_t task)
{
    boost::asio::dispatch(m_worker.centrifugoStrand(), std::move(task));
}

bool Net::isActiveCentrifugoClient(const centrifugo::Client *client) const
{
    return client != nullptr && client == m_centrifugo.get();
}

void Net::pruneRetiredCentrifugoClients()
{
    const auto cutoff = steady_clock::now() - CF_RETIRED_CLIENT_GRACE_PERIOD;
    while (!m_retiredCentrifugoClients.empty()
           && m_retiredCentrifugoClients.front().retiredAt <= cutoff) {
        m_retiredCentrifugoClients.pop_front();
    }
}

void Net::retireCentrifugoClient()
{
    if (!m_centrifugo) {
        return;
    }

    pruneRetiredCentrifugoClients();
    m_retiredCentrifugoClients.push_back(
            {.retiredAt = steady_clock::now(), .client = std::move(m_centrifugo)});
}

std::string Net::cachedCentrifugoToken() const
{
    std::scoped_lock lock(m_cfTokenMutex);
    return m_cfToken;
}

void Net::fetchCentrifugoTokenNow(std::optional<std::uint64_t> asOf)
{
    if (m_stop) {
        return;
    }

    std::string authToken;
    {
        // Copy the API token out rather than holding the lock across the request below.
        std::shared_lock lock(m_tokenMutex);
        authToken = m_stoken;
    }
    const auto generation = asOf.value_or(m_cfTokenGeneration.load());

    std::string token;
    std::int64_t serverNow = 0;
    if (!authToken.empty()) {
        const auto cfUrl = url(URL_SCORBITRON_CF_TOKEN).str();
        token = m_authTransport.centrifugoToken
                      ? m_authTransport.centrifugoToken(cfUrl, authToken)
                      : getJwtToken(cfUrl, authToken, sslOptions(), &serverNow,
                                    [this](const cpr::Response &r) { noteRestOutcome(r); });
    }

    {
        std::scoped_lock lock(m_cfTokenMutex);
        // A machine switch seeded a newer token while this one was fetched: keep it.
        if (m_cfTokenGeneration != generation) {
            return;
        }
        // A failed refresh keeps a token that may still be good: emptying the cache leaves the
        // client's next reconnect nothing to connect with. Without an API session,
        // though, the old one is no use.
        if (!token.empty() || authToken.empty()) {
            m_cfToken = token;
        }
    }

    if (token.empty()) {
        WRN("API-CF token fetch failed{}", authToken.empty() ? " (not authenticated)" : "");
        return;
    }
    scheduleCentrifugoTokenRefresh(token, serverNow);
    onCentrifugoStrand([this] { applyFirstConnectRecoverChannels(); });
}

void Net::refreshCentrifugoToken()
{
    if (m_stop) {
        return;
    }

    // A reconnect storm would otherwise queue one identical request per attempt.
    if (m_cfTokenFetchInFlight.exchange(true)) {
        return;
    }

    m_worker.post([this] {
        fetchCentrifugoTokenNow();
        m_cfTokenFetchInFlight = false;
    });
}

void Net::onCentrifugoError(const centrifugo::Error &error)
{
    ERR("API-CF Error: ({}, {})", error.ec.value(), error.message);

    // The server rejected the token as expired. The client drops its copy and reconnects, asking
    // getToken again; without dropping the cached one too it would get the same expired token
    // back on every attempt, and live publications would stop until the late refresh (SB-5604).
    if (error.ec == centrifugo::ErrorType::TokenExpired) {
        {
            std::scoped_lock lock(m_cfTokenMutex);
            m_cfToken.clear();
        }
        WRN("API-CF token expired, fetching a new one");
        refreshCentrifugoToken();
    }
}

void Net::scheduleCentrifugoTokenRefresh(const std::string &token, std::int64_t serverNow)
{
    // Measured against the server's clock when the fetch returned one: a device clock that is far
    // off would otherwise put the refresh hours before or after the token's real expiry (SB-5604).
    std::optional<std::chrono::seconds> expiresIn;
    if (serverNow > 0) {
        if (const auto expiry = parseJwtExpiration(token)) {
            expiresIn = duration_cast<seconds>(*expiry
                                               - system_clock::time_point {seconds {serverNow}});
        }
    } else {
        expiresIn = getJwtTokenTimeUntilExpiration(token);
    }
    if (!expiresIn) {
        WRN("API-CF can't read JWT expiry, refresh will happen on the client's next request");
        return;
    }

    const auto delay = centrifugoTokenRefreshDelay(*expiresIn);
    m_cfTokenRefreshDelay = delay;
    m_worker.startTimer(Worker::Timer::CentrifugoTokenRefresh, delay,
                        [this] { refreshCentrifugoToken(); });
}

void Net::centrifugoSetup(bool fetchFreshToken)
{
    // Create centrifugo client
    centrifugo::ClientConfig config;
    config.name = "scorbit_sdk";
    config.version = SCORBIT_SDK_VERSION;
    config.refreshTokenBeforeExpiry = CF_CLIENT_REFRESH_BEFORE_EXPIRY;

    if (fetchFreshToken) {
        refreshCentrifugoToken();
    }

    config.getToken = [this]() -> centrifugo::outcome::result<std::string> {
        if (m_stop) {
            return std::make_error_code(std::errc::operation_canceled);
        }

        auto token = cachedCentrifugoToken();
        if (token.empty()) {
            // Nothing ready: fetch for a later attempt rather than here, which would block this
            // strand. The error keeps the client connecting on its backoff; it never connects
            // without a token.
            WRN("API-CF no cached JWT available, requesting one for the next attempt");
            refreshCentrifugoToken();
            return std::make_error_code(std::errc::resource_unavailable_try_again);
        }
        return token;
    };

    config.logHandler = [](centrifugo::LogEntry entry) {
        switch (entry.level) {
        case centrifugo::LogLevel::Debug:
            DBG("CF {}, {}", entry.message, entry.fields.dump());
            break;
        case centrifugo::LogLevel::Error:
            ERR("CF {}, {}", entry.message, entry.fields.dump());
            break;
        }
    };

    const auto cfUrl = fmt::format("{}/{}", m_cfHostname, URL_CENTRIFUGO);
    INF("API-CF centrifugo url: {}", cfUrl);
    m_centrifugo = std::make_unique<centrifugo::Client>(m_worker.centrifugoStrand(), cfUrl, config);
    m_cfState = centrifugo::ConnectionState::Disconnected;
    auto *const client = m_centrifugo.get();
    const auto withActiveClient = [this, client]<typename Callback>(Callback &&callback) {
        return [this, client, callback = std::forward<Callback>(callback)](auto &&...args) mutable {
            if (!isActiveCentrifugoClient(client)) {
                return;
            }
            callback(std::forward<decltype(args)>(args)...);
        };
    };
    INF("API-CF centrifugo debug 1");

    m_centrifugo->onSslContextConfigure([](boost::asio::ssl::context &ctx) {
        try {
            // Boost.Asio can parse PEM format directly from memory
            auto fs = cmrc::scorbit::get_filesystem();
            auto certFile = fs.open("cacert.pem");
            ctx.add_certificate_authority(boost::asio::buffer(certFile.begin(), certFile.size()));
            return true;
        } catch (const std::exception &e) {
            ERR("Failed to load embedded CA certificates: {}", e.what());
            return false;
        }
    });

    m_centrifugo->onError(
            withActiveClient([this](const centrifugo::Error &error) { onCentrifugoError(error); }));

    m_centrifugo->onConnecting(withActiveClient([this](centrifugo::Error const &error) {
        m_cfState = centrifugo::ConnectionState::Connecting;
        INF("API-CF Connecting to Centrifugo server... ({}, {})", error.ec.value(), error.message);
    }));

    m_centrifugo->onConnected(withActiveClient([this] {
        m_cfState = centrifugo::ConnectionState::Connected;
        m_cfRebuildBackoff = CF_REBUILD_RETRY_INITIAL.count();

        if (m_stop) {
            return;
        }

        INF("API-CF Connected to Centrifugo!");
        pruneRetiredCentrifugoClients();
        requestCreditsStatusIfReady();
        // A probe_flash pushed while the channel was down is otherwise lost (SB-6154 contract)
        requestOpenProbeFlash(false);
        requestPreparePending(false); // likewise a Prepare run's push
    }));

    m_centrifugo->onDisconnected(withActiveClient([this, client](centrifugo::Error const &error) {
        m_cfState = centrifugo::ConnectionState::Disconnected;
        WRN("API-CF Disconnected from Centrifugo ({}, {})", error.ec.value(), error.message);

        if (m_stop) {
            return;
        }

        constexpr auto RECONNECT_DELAY = 10s;
        constexpr auto RESTART_DELAY = 100ms;

        if (m_restartCentrifugoPending.exchange(false)) {
            INF("API-CF rebuilding centrifugo client after disconnect");
            retireCentrifugoClient();
            // Timers fire on an io_context thread, not on this strand, so the check on the client
            // has to be made after hopping back onto it.
            const bool fetchFreshToken = m_restartFetchFreshToken.exchange(true);
            const auto requestedAt = m_restartRequestedAt.load();
            m_worker.startTimer(Worker::Timer::CentrifugoReconnect, RESTART_DELAY,
                                [this, fetchFreshToken, requestedAt] {
                                    onCentrifugoStrand([this, fetchFreshToken, requestedAt] {
                                        if (m_stop) {
                                            return;
                                        }
                                        if (m_centrifugo) {
                                            INF("API-CF rebuild skipped: another restart already "
                                                "built a client");
                                            return;
                                        }
                                        setupAndConnectCentrifugo(fetchFreshToken, requestedAt);
                                    });
                                });
            return;
        }

        // Check CF codes here https://centrifugal.dev/docs/server/codes
        switch (error.ec.value()) {
        case 3500:
        case 3501:
        case 3502:
            if (!m_stop) {
                INF("API-CF reset and setup centrifugo client in {}", RECONNECT_DELAY);
                m_worker.startTimer(
                        Worker::Timer::CentrifugoReconnect, RECONNECT_DELAY,
                        [this, client, armedAt = m_cfTokenGeneration.load()] {
                            onCentrifugoStrand([this, client, armedAt] {
                                if (!isActiveCentrifugoClient(client)) {
                                    INF("API-CF rebuild after the server's disconnect skipped: "
                                        "the client was already replaced");
                                    return;
                                }
                                setupAndConnectCentrifugo(true, armedAt);
                            });
                        });
                // m_worker.post([this]() { m_centrifugo.reset(); }); // TODO: if we need to reset?
            }
            break;

        default:
            break;
        }
    }));

    m_centrifugo->onSubscribing(withActiveClient([](const std::string &channel) {
        INF("API-CF Subscribing to channel: {}...", channel);
    }));

    m_centrifugo->onSubscribed(withActiveClient([](const std::string &channel) {
        INF("API-CF Subscribed successfully to channel: {}", channel);
    }));

    m_centrifugo->onUnsubscribed(withActiveClient([](const std::string &channel) {
        INF("API-CF Unsubscribed from channel: {}", channel);
    }));

    m_centrifugo->onPublication(withActiveClient([this](const std::string &channel,
                                                        centrifugo::Publication const &pub) {
        if (m_stop) {
            return;
        }

        try {
            INF("API-CF Publication received on channel: {}, data: {}, offset: {}", channel,
                pub.data.dump(), pub.offset);
            if (pub.info) {
                INF("API-CF Publication info, from user: {}, client: {}", pub.info->user,
                    pub.info->client);
            }

            handlePublication(channel, pub.data);
        } catch (const std::exception &e) {
            ERR("API-CF Error parsing publication data: {}", e.what());
        }
    }));
}

void Net::handlePublication(const std::string &channel, const nlohmann::json &data)
{
    // Any command on a control channel counts as activity: if this connection was opened
    // by a heartbeat wake, give it another full idle window to finish the exchange.
    if (channel.starts_with(CF_CHN_CONTROL_MACHINE)
        || channel.starts_with(CF_CHN_CONTROL_SCORBITRON)) {
        resetCentrifugoIdleTimerIfArmed();
    }

    if (channel.starts_with(CF_CHN_CONTROL_MACHINE)) {
        const auto &j = data;
        if (const auto payloadIt = j.find(JKEY_CHN_PAYLOAD);
            payloadIt != j.end() && payloadIt->is_object()) {
            const auto type = j.value(JKEY_CHN_TYPE, "");

            if (type == JVAL_CHN_TYPE_START_GAME) {
                const int playerCount = payloadIt->value(JKEY_SESS_PLAYER_COUNT, 1);
                setNumberOfPlayersRequested(playerCount);
                m_eventManager->push(std::make_shared<GameStartRequestedEvent>(playerCount));
            } else if (type == JVAL_TYPE_ACTION) {
                const auto method = payloadIt->value(JKEY_METHOD, "");
                const auto name = payloadIt->value(JKEY_ACTION_NAME, "");
                if (method == JVAL_METHOD_GET) {
                    if (name == JVAL_ACITON_GET_SCORBITRON_SESSION) {
                        const auto url = payloadIt->value(JKEY_URL, "");
                        const auto sessionUuid = parseUrlUuid(url, URL_SESSIONS_ID);
                        requestSessionData(sessionUuid);
                    }
                } else if (method == JVAL_METHOD_MSG) {
                    requestCreditsStatusEvent(); // TODO add extra condition
                }
            } else if (type == JVAL_CHN_TYPE_ADD_CREDITS) {
                const int credits = payloadIt->value(JKEY_CREDITS_COUNT, 1);
                const auto transaction = payloadIt->value(JKEY_CREDITS_TRANSACTION, std::string {});
                m_eventManager->push(
                        std::make_shared<CreditsAddRequestedEvent>(credits, transaction));
            } else if (type == JVAL_CHN_TYPE_DIAG_PROBE) {
                handleDiagnosticProbe(*payloadIt);
            } else if (type == JVAL_CHN_TYPE_DIAG_CAPTURE_START) {
                handleDiagnosticCaptureStart(*payloadIt);
            } else if (type == JVAL_CHN_TYPE_DIAG_CAPTURE_STOP) {
                handleDiagnosticCaptureStop(*payloadIt);
            } else if (type == JVAL_CHN_TYPE_FIRMWARE_PROBE) {
                handleHardwareProbe(*payloadIt);
            } else if (type == JVAL_CHN_TYPE_PROBE_FLASH) {
                handleProbeFlash(*payloadIt);
            } else if (type == JVAL_CHN_TYPE_COMPETITION_GOAL) {
                handleCompetitionGoal(*payloadIt);
            } else if (type == JVAL_CHN_TYPE_COMPETITION_ATTEMPT_CONTROL) {
                handleAttemptControl(*payloadIt);
            } else if (type == JVAL_CHN_TYPE_ENTRY_ACTIVATED) {
                // A use-entry claim sends no session refresh of its own (SPEC-0034 REQ-9.1)
                INF("API-CF entry activated, refetching the running session");
                refetchActiveSession();
            } else if (type == JVAL_CHN_TYPE_CHALLENGE_REVEAL) {
                handleChallengeReveal(channel, j);
            } else {
                WRN("API-CF Unknown publication type: {}", type);
            }
        }
    } else if (channel.starts_with(CF_CHN_CONTROL_SCORBITRON)) {
        handleControlScorbitron(data);
    } else if (channel.starts_with(CF_CHN_ATTRACT_PREFIX)) {
        pushVenueMachineDocument(EventType::AttractDocumentReceived, channel,
                                 std::char_traits<char>::length(CF_CHN_ATTRACT_PREFIX), data);
    } else if (channel.starts_with(CF_CHN_LOBBY_PREFIX)) {
        pushVenueMachineDocument(EventType::LobbyReceived, channel,
                                 std::char_traits<char>::length(CF_CHN_LOBBY_PREFIX), data);
    }
}

void Net::handleControlScorbitron(const nlohmann::json &j)
{
    const auto payloadIt = j.find(JKEY_CHN_PAYLOAD);
    if (payloadIt == j.end() || !payloadIt->is_object()
        || j.value(JKEY_CHN_TYPE, "") != JVAL_TYPE_ACTION) {
        return;
    }
    const auto method = payloadIt->value(JKEY_METHOD, "");
    const auto name = payloadIt->value(JKEY_ACTION_NAME, "");
    if (method == JVAL_METHOD_SIGNAL && name == JVAL_ACTION_UPLOAD_DIAGNOSTICS) {
        INF("API-CF Diagnostics upload requested via control channel");
        m_eventManager->push(std::make_shared<DiagnosticsUploadRequestedEvent>(false));
    } else if (method == JVAL_METHOD_SIGNAL
               && (name == JVAL_ACTION_SCORBITRON_PAIRED || name == JVAL_ACTION_SCORBITRON_UNPAIRED)
               && foldIntoSwitch()) {
        // Most likely the switch's own re-pair, whose context it adopts itself; kept so a failed
        // switch can still act on it.
        INF("API-CF {} signal folded into the machine switch", name);
    } else if (method == JVAL_METHOD_SIGNAL && name == JVAL_ACTION_SCORBITRON_PAIRED) {
        INF("API-CF Scorbitron paired signal received");
        onPaired();
    } else if (method == JVAL_METHOD_SIGNAL && name == JVAL_ACTION_SCORBITRON_UNPAIRED) {
        INF("API-CF Scorbitron unpaired signal received");
        onUnpaired();
    } else if (method == JVAL_METHOD_SIGNAL && name == JVAL_ACTION_VPIN_TABLE_MAPPINGS_CHANGED) {
        INF("API-CF table mappings changed signal received");
        fetchTableMappings(false);
    } else if (method == JVAL_METHOD_SIGNAL && name == JVAL_ACTION_SUPPORT_LOGGING) {
        const auto metadata = j.find(JKEY_CHN_METADATA);
        if (metadata == j.end() || !metadata->is_object()
            || !metadata->contains(JKEY_SUPPORT_LOGGING_UNTIL)) {
            WRN("API-CF support logging signal without an until");
        } else {
            pushSupportLogging(metadata->at(JKEY_SUPPORT_LOGGING_UNTIL));
        }
    } else if (method == JVAL_METHOD_SIGNAL && name == JVAL_ACTION_LIVE_DMD) {
        if (auto signal = parseLiveDmdSignal(j)) {
            DBG("API-CF live DMD signal: channel {}, until {}", signal->channel, signal->until);
            m_eventManager->push(std::make_shared<LiveDmdRequestedEvent>(std::move(signal->channel),
                                                                         signal->until));
        } else {
            WRN("API-CF live DMD signal without a valid channel and until");
        }
    } else if (method == JVAL_METHOD_GET && name == JVAL_ACTION_CONFIG_REFRESH) {
        INF("API-CF Config refresh requested via control channel");
        getConfig();
    } else if (method == JVAL_METHOD_SIGNAL && name == JVAL_ACTION_PREPARE_RUN) {
        // Only a nudge: the run itself comes from the pending GET
        INF("API-CF Prepare run signal received");
        requestPreparePending(false);
    }
}

void Net::handleChallengeReveal(const std::string &channel, const nlohmann::json &data)
{
    const auto prefixLength = std::char_traits<char>::length(CF_CHN_CONTROL_MACHINE_PREFIX);
    if (!channel.starts_with(CF_CHN_CONTROL_MACHINE_PREFIX) || channel.size() == prefixLength) {
        WRN("API-CF challenge reveal on {} names no venue machine", channel);
        return;
    }
    // A reveal for an earlier game, late or replayed after a reconnect, would show the wrong offer
    const auto &payload = data.at(JKEY_CHN_PAYLOAD);
    const auto sessionIt = payload.find(JKEY_CHALLENGE_REVEAL_SESSION);
    const auto session = sessionIt != payload.end() && sessionIt->is_string()
                               ? sessionIt->get<std::string>()
                               : std::string {};
    if (!isLastFinishedSession(session)) {
        INF("API-CF challenge reveal for session {} ignored, not the last game finished", session);
        return;
    }
    // A reveal with no id can't be told from a repeat, so it is always passed on
    if (const auto it = payload.find(JKEY_CHALLENGE_REVEAL_ID);
        it != payload.end() && !it->is_null()) {
        const auto id = it->is_string() ? it->get<std::string>() : it->dump();
        std::scoped_lock lock(m_seenChallengeRevealIdsMutex);
        if (!m_seenChallengeRevealIds.insert(id)) {
            INF("API-CF challenge reveal {} already raised, ignored", id);
            return;
        }
    }
    pushVenueMachineDocument(EventType::ChallengeRevealReceived, channel, prefixLength, data);
}

void Net::pushVenueMachineDocument(EventType type, const std::string &channel,
                                   std::size_t prefixLength, const nlohmann::json &data)
{
    auto venueMachine = channel.substr(prefixLength);
    if (venueMachine.empty()) {
        WRN("API-CF publication on {} names no venue machine", channel);
        return;
    }
    // Live and recovered publications both come here; the app can't and needn't tell them apart
    m_eventManager->push(std::make_shared<VenueMachineDocumentEvent>(type, std::move(venueMachine),
                                                                     data.dump()));
}

std::string Net::activeSessionUuid()
{
    std::scoped_lock lock(m_gameSessionsMutex);
    const auto live = machine().machineUuid;
    std::string uuid;
    // The newest running game on the live machine; m_gameSessions is ordered by id
    for (const auto &[id, gameSession] : m_gameSessions) {
        if (gameSession.gameData.isGameActive && !gameSession.sessionUuid.empty()
            && (!gameSession.machine || gameSession.machine->machineUuid == live)) {
            uuid = gameSession.sessionUuid;
        }
    }
    return uuid;
}

void Net::eraseFinishedSession(std::map<int, GameSession>::iterator it)
{
    if (it->first == m_lastFinishedSessionId) {
        m_lastFinishedSessionUuid = it->second.sessionUuid;
    }
    m_gameSessions.erase(it);
}

bool Net::isLastFinishedSession(const std::string &sessionUuid)
{
    std::scoped_lock lock(m_gameSessionsMutex);
    if (sessionUuid.empty() || m_lastFinishedSessionId < 0) {
        return false;
    }
    // A later game has started: the reveal is stale, and must not show during it
    for (auto it = m_gameSessions.upper_bound(m_lastFinishedSessionId); it != m_gameSessions.end();
         ++it) {
        if (it->second.gameData.isGameActive) {
            return false;
        }
    }
    // Held until its final update is answered, which the reveal can beat; erased after that
    const auto it = m_gameSessions.find(m_lastFinishedSessionId);
    const auto &uuid =
            it != m_gameSessions.end() ? it->second.sessionUuid : m_lastFinishedSessionUuid;
    return uuid == sessionUuid;
}

void Net::refetchActiveSession()
{
    const auto uuid = activeSessionUuid();
    if (uuid.empty()) {
        INF("API no running session to refetch");
        return;
    }
    requestSessionData(uuid);
}

void Net::armSessionPlayersRefresh()
{
    // Checked under the lock ~Net takes after setting m_stop, so no arm lands after shutdown
    std::lock_guard<std::mutex> lock(m_sessionRefreshMutex);
    if (m_stop) {
        return;
    }
    m_worker.startTimer(Worker::Timer::SessionPlayersRefresh, SESSION_PLAYERS_REFRESH_INTERVAL,
                        [this] {
                            if (m_stop) {
                                return;
                            }
                            // The game running now, whichever reply armed the timer
                            const auto uuid = activeSessionUuid();
                            if (uuid.empty()) {
                                return; // no game running: the fallback ends here
                            }
                            if (auto inFlight = m_sessionRefreshGate.tryAcquire()) {
                                DBG("API session players refresh, uuid: {}", uuid);
                                requestSessionData(uuid, std::move(inFlight));
                            } else {
                                DBG("API session players refresh: the last one is still pending");
                            }
                            // Re-armed here too, so a failed fetch doesn't end the fallback
                            armSessionPlayersRefresh();
                        });
}

std::vector<std::string> firstConnectRecoverChannels(const std::string &cfToken)
{
    // Only these: on a first connect, recovery without a stored position would re-send the last
    // control_scorbitron command (cache recovery) and replay the stream channels' history
    std::vector<std::string> channels;
    for (auto &channel : parseJwtChannels(cfToken)) {
        if (channel.starts_with("lobby:") || channel.starts_with("attract:")) {
            channels.push_back(std::move(channel));
        }
    }
    return channels;
}

void Net::applyFirstConnectRecoverChannels()
{
    if (!m_centrifugo) {
        return;
    }
    auto channels = firstConnectRecoverChannels(cachedCentrifugoToken());
    DBG("API-CF first-connect recovery for {} channel(s)", channels.size());
    m_centrifugo->setFirstConnectRecoverChannels(std::move(channels));
}

void Net::centrifugoConnect()
{
    onCentrifugoStrand([this] {
        if (m_stop || !m_centrifugo) {
            return;
        }

        if (m_centrifugo->state() != centrifugo::ConnectionState::Disconnected) {
            DBG("API-CF connect skipped, current state={}",
                static_cast<int>(m_centrifugo->state()));
            return;
        }

        if (cachedCentrifugoToken().empty()) {
            // A connect without a token is refused with a terminal 3501, as a wake
            // during a rebuild's retry backoff would send: rebuild with a fresh one instead.
            INF("API-CF connect with no token held: rebuilding with a fresh one");
            m_worker.stopTimer(Worker::Timer::CentrifugoReconnect);
            retireCentrifugoClient();
            setupAndConnectCentrifugo(true);
            return;
        }

        applyFirstConnectRecoverChannels();
        if (auto const res = m_centrifugo->connect(); !res) {
            ERR("API-CF Failed to connect to Centrifugo: ({}, {})", res.error().ec.value(),
                res.error().message);
        }
    });
}

void Net::centrifugoDisconnect()
{
    onCentrifugoStrand([this] {
        if (m_centrifugo) {
            m_centrifugo->disconnect();
        }
    });
}

void Net::publishToMachineChannel(std::string what, nlohmann::json payload, std::string channel)
{
    // The payload is built by the caller, off the strand, so only the publish itself lands on the
    // io_context.
    onCentrifugoStrand([this, what = std::move(what), payload = std::move(payload),
                        channel = std::move(channel)] {
        if (m_stop || !m_centrifugo) {
            return;
        }

        if (const auto r = m_centrifugo->publish(channel, payload); !r) {
            WRN("API-CF failed to send {}: code:{}, error: {}", what, r.error().ec.value(),
                r.error().message);
        }
    });
}

void Net::publishRealtime(const std::string &channel, const std::string &data,
                          PublishCallback callback)
{
    auto done = [this, channel, callback = std::move(callback)](PublishResult result, int code) {
        // Shutdown fails every publish still in flight; the host may be tearing down already.
        if (m_stop) {
            return;
        }
        // Per frame and never retried, so only at debug level; the caller sees every result.
        if (result != PublishResult::Ok) {
            DBG("API-CF publish to {} failed: result {}, code {}", channel,
                static_cast<int>(result), code);
        }
        if (callback) {
            callback(result, code);
        }
    };

    json parsed;
    if (const auto checked = checkPublishData(channel, data, parsed);
        checked != PublishResult::Ok) {
        done(checked, 0);
        return;
    }

    onCentrifugoStrand([this, channel, parsed = std::move(parsed), done = std::move(done)] {
        if (m_stop || !m_centrifugo) {
            done(PublishResult::NotConnected, 0);
            return;
        }
        const auto sent = m_centrifugo->publish(
                channel, parsed,
                [done](const centrifugo::outcome::result<void, centrifugo::Error> &r) {
                    const auto [result, code] = toPublishResult(r ? nullptr : &r.error());
                    done(result, code);
                });
        if (!sent) {
            const auto [result, code] = toPublishResult(&sent.error());
            done(result, code);
        }
    });
}

void Net::connectCentrifugoFor(std::uint64_t gen)
{
    // One token generation only: a later restart or a switch's token supersedes it, and connects
    // itself, so this one must not replace the client that one made.
    if (m_stop) {
        return;
    }
    if (const auto current = m_cfTokenGeneration.load(); current != gen) {
        INF("API-CF connect for token generation {} skipped: {} supersedes it", gen, current);
        return;
    }
    if (auto *const old = m_centrifugo.get()) {
        retireCentrifugoClient(); // retired, not destroyed, as on the other restart paths
        if (old->state() != centrifugo::ConnectionState::Disconnected) {
            old->disconnect(); // or it stays subscribed until it is pruned
        }
    }
    pruneRetiredCentrifugoClients();
    centrifugoSetup(false);
    centrifugoConnect();
}

void Net::setupAndConnectCentrifugo(bool fetchFreshToken, std::optional<std::uint64_t> requestedAt)
{
    if (!fetchFreshToken) {
        onCentrifugoStrand([this, gen = m_cfTokenGeneration.load()] { connectCentrifugoFor(gen); });
        return;
    }
    // The server subscribes the channels the token names: connecting with the cached one, issued
    // for the pairing as it was, keeps the old set until the next reconnect. Drop it, outdate any
    // fetch already in flight, and connect once the fresh one is in.
    std::uint64_t gen = 0;
    {
        std::scoped_lock lock(m_cfTokenMutex);
        if (requestedAt && *requestedAt != m_cfTokenGeneration) {
            // A switch adopted its token, or a newer restart began, since this was asked for:
            // that one connects, and with its own token, which this must not clear.
            INF("API-CF rebuild asked for at token generation {} skipped: {} supersedes it",
                *requestedAt, m_cfTokenGeneration.load());
            return;
        }
        m_cfToken.clear();
        gen = ++m_cfTokenGeneration;
    }
    m_worker.post([this, gen] {
        fetchCentrifugoTokenNow(gen);
        onCentrifugoStrand([this, gen] { finishCentrifugoRebuild(gen); });
    });
}

Net::RebuildStep Net::finishCentrifugoRebuild(std::uint64_t gen)
{
    if (m_stop) {
        return RebuildStep::Stopped;
    }
    if (const auto current = m_cfTokenGeneration.load(); current != gen) {
        // Whatever moved the generation on (a newer rebuild or a switch) connects itself.
        INF("API-CF rebuild for token generation {} superseded by {}", gen, current);
        return RebuildStep::Superseded;
    }
    if (cachedCentrifugoToken().empty()) {
        // A connect without a token is refused with a terminal 3501, so nothing would reconnect:
        // fetch again instead, until one arrives.
        const auto delay = nextCentrifugoRebuildRetryDelay();
        WRN("API-CF rebuild got no token, retrying in {}s", delay.count());
        m_worker.startTimer(Worker::Timer::CentrifugoReconnect, delay, [this, gen] {
            onCentrifugoStrand([this, gen] { retryCentrifugoRebuild(gen); });
        });
        return RebuildStep::RetryScheduled;
    }
    connectCentrifugoFor(gen);
    return RebuildStep::Connected;
}

void Net::retryCentrifugoRebuild(std::uint64_t gen)
{
    if (m_stop) {
        return;
    }
    // A token fetched at this generation while the retry waited (auth success, or a fetch the
    // client's getToken asked for) already postdates the change: connect with it.
    if (m_cfTokenGeneration == gen && !cachedCentrifugoToken().empty()) {
        connectCentrifugoFor(gen);
        return;
    }
    setupAndConnectCentrifugo(true, gen);
}

std::chrono::seconds Net::nextCentrifugoRebuildRetryDelay()
{
    const auto current = seconds {m_cfRebuildBackoff.load()};
    m_cfRebuildBackoff = std::min(current * 2, seconds {CF_REBUILD_RETRY_MAX}).count();
    // Jittered down, as the auth retry is, so a fleet that lost the server together spreads out.
    const auto delay =
            current
            - seconds {static_cast<seconds::rep>(std::llround(
                    static_cast<double>(current.count()) * AUTH_RETRY_JITTER * authRetryRandom()))};
    m_cfRebuildRetryDelay = delay;
    return delay;
}

void Net::onAuthenticationFailed()
{
    m_status = AuthStatus::AuthenticationFailed;
    ++m_authFailures;

    // A machine that cannot authenticate is not one we want spending power and server capacity on
    // a keepalive it can do nothing with. It is restarted from the authentication success path
    // once it recovers.
    stopHeartbeat();
}

void Net::startHeartbeat()
{
    m_heartbeatOn = true;
    m_heartbeat.start(m_deviceInfo.uuid);
}

void Net::stopHeartbeat()
{
    m_heartbeatOn = false;
    m_heartbeat.stop();
}

bool Net::rearmAuthAfterFailure()
{
    // A normal authentication only starts from NotAuthenticated; anything else means another
    // path has already moved on, and this retry would only get in its way.
    std::scoped_lock lock(m_authMutex);
    if (m_status != AuthStatus::AuthenticationFailed) {
        return false;
    }
    m_status = AuthStatus::NotAuthenticated;
    return true;
}

void Net::startCentrifugoIdleTimer()
{
    return; // TODO: Currently CF disconnection is disabled. Revisit this when needed.

    m_isCentrifugoIdleTimerArmed = true;

    m_worker.startTimer(Worker::Timer::CentrifugoIdleDisconnect, CF_IDLE_DISCONNECT_TIME, [this] {
        m_isCentrifugoIdleTimerArmed = false;

        if (m_stop) {
            return;
        }

        // A game session owns the connection for its whole duration, so never cut it short.
        // sessionCreate() already stops this timer; this is a second guard against a session
        // that started between the timer firing and this handler running.
        {
            std::scoped_lock lock(m_gameSessionsMutex);
            if (!m_gameSessions.empty()) {
                DBG("API-CF idle disconnect skipped, game session active");
                return;
            }
        }

        if (m_cfState == centrifugo::ConnectionState::Disconnected) {
            return;
        }

        INF("API-CF idle for {}, disconnecting until next heartbeat wake", CF_IDLE_DISCONNECT_TIME);
        centrifugoDisconnect();
    });
}

void Net::resetCentrifugoIdleTimerIfArmed()
{
    // Deliberately does not arm a timer that isn't already running: a connection we did not open
    // via a heartbeat wake must not acquire an idle disconnect just because a command arrived.
    if (m_isCentrifugoIdleTimerArmed) {
        startCentrifugoIdleTimer();
    }
}

void Net::stopCentrifugoIdleTimer()
{
    m_isCentrifugoIdleTimerArmed = false;
    m_worker.stopTimer(Worker::Timer::CentrifugoIdleDisconnect);
}

void Net::restartCentrifugo(bool fetchFreshToken)
{
    // Taken here, not when the strand gets to it: a switch's token seeded in between wins.
    const auto requestedAt = m_cfTokenGeneration.load();
    onCentrifugoStrand([this, fetchFreshToken, requestedAt] {
        m_worker.stopTimer(Worker::Timer::CentrifugoReconnect);
        m_cfRebuildBackoff = CF_REBUILD_RETRY_INITIAL.count(); // a new cause starts afresh

        if (!m_centrifugo) {
            m_restartCentrifugoPending = false;
            setupAndConnectCentrifugo(fetchFreshToken, requestedAt);
            return;
        }

        if (m_centrifugo->state() == centrifugo::ConnectionState::Disconnected) {
            m_restartCentrifugoPending = false;
            retireCentrifugoClient();
            setupAndConnectCentrifugo(fetchFreshToken, requestedAt);
            return;
        }

        m_restartRequestedAt = requestedAt;
        m_restartFetchFreshToken = fetchFreshToken;
        m_restartCentrifugoPending = true;
        m_centrifugo->disconnect();
    });
}

std::optional<std::chrono::seconds> Net::getTimeUntilTokenExpiration() const
{
    std::shared_lock tokenLock(m_tokenMutex);
    // The deadline taken when the token arrived keeps every later check on the same, server-judged
    // footing as its acceptance, whatever the device clock does meanwhile.
    if (m_tokenDeadline) {
        return duration_cast<seconds>(*m_tokenDeadline - steady_clock::now());
    }
    return getJwtTokenTimeUntilExpiration(m_stoken);
}

void Net::createNfcNonces()
{
    if (auto task = createNfcNoncesTask()) {
        m_worker.post(std::move(task));
    }
}

task_t Net::createNfcNoncesTask()
{
    if (!m_isNfcCapable) {
        return {};
    }

    return createPostRequestTask(
            [this](Error error, std::string reply) {
                if (error == Error::Success) {
                    INF("API create NFC nonces: ok");
                    try {
                        json j = json::parse(reply);
                        if (const auto it = j.find(JVAL_NONCES); it != j.end() && it->is_array()) {
                            {
                                std::scoped_lock lock(m_noncesMutex);
                                it->get_to(m_nonces);
                            }
                            setNfcTag();
                            INF("API created {} NFC nonces", m_nonces.size());
                        } else {
                            ERR("API create NFC nonces: can't find nonces in reply");
                        }
                    } catch (const std::exception &e) {
                        ERR("API error parsing NFC nonces reply: {}", e.what());
                    }
                } else {
                    ERR("API create NFC nonces: failed, error code: {}, reply: {}",
                        static_cast<int>(error), reply);
                }
            },
            [this]() {
                const auto endpoint = url(URL_SCORBITRON_NFC_NONCE_CREATE);
                INF("API create NFC nonces: requesting new batch...");

                return make_tuple(endpoint, cpr::Body {});
            },
            {
                    AuthStatus::AuthenticatedUnpaired,
                    AuthStatus::AuthenticatedPaired,
            });
}

void Net::startNfcCheckTimer()
{
    m_worker.startTimer(Worker::Timer::NfcCheckTag, NFC_CHECK_TIME, [this] {
        startNfcCheckTimer();

        if (m_probesManager && m_probesManager->isNfcTagRead()) {
            setNfcTag();
        }
    });
}

void Net::setNfcTag()
{
    // A tag without a nonce opens a dead link (SB-6101). consumeNonce() has asked for a batch,
    // and its reply programs the tag.
    const auto nonce = consumeNonce();
    if (nonce.empty()) {
        return;
    }
    const auto tag = fmt::format(URL_NFC_TAG, fmt::arg("machine_uuid", machine().machineUuid),
                                 fmt::arg("nonce", nonce));

    // The probe stores the URI length in a single byte, so a longer URI is truncated on the
    // wire with no error signal. Skip programming rather than write a corrupt tag.
    if (tag.size() > MAX_NFC_TAG_URI_LENGTH) {
        ERR("NFC tag URI is {} bytes, exceeds the {} byte limit; skipping: {}", tag.size(),
            MAX_NFC_TAG_URI_LENGTH, tag);
        return;
    }

    if (m_probesManager->setNfcTag(tag)) {
        INF("NFC tag set ok: {}", tag);
    }
}

void Net::checkNfcBootReason()
{
    if (m_probesManager && m_isNfcCapable) {
        m_worker.stopTimer(Worker::Timer::NfcBootReason);

        std::optional<nfc::ProbeInformation> identity;
        const auto bootReason = m_probesManager->probesBootReason(nfc::ProbeType::NFC, &identity);

        if (bootReason && *bootReason != m_lastNfcBootReason) {
            INF("{}", *bootReason);
            m_lastNfcBootReason = *bootReason;
        }
        // The same read keeps the pad's firmware entry current: a pad that reset (its boot
        // reason or watchdog count moved) is reported, and an unchanged one sends nothing.
        if (identity) {
            updateScorbitronObject(
                    {{JKEY_SOBJ_PROBE_FIRMWARE,
                      {{JVAL_PROBE_NFC, probeFirmwareEntry(nfcProbeFirmware(*identity))}}}},
                    "probe firmware");
        }
        refreshNfcFlashable();

        m_worker.startTimer(Worker::Timer::NfcBootReason, NFC_BOOT_REASON_DELAY,
                            [this]() { checkNfcBootReason(); });
    }
}

void Net::requestCreditsStatusEvent()
{
    m_eventManager->push(std::make_shared<CreditsStatusRequestedEvent>());
}

void Net::requestCreditsStatusIfReady()
{
    ++m_creditsStatusRequests; // observed by tests only
    if (m_stop || machine().channel.empty()) {
        return;
    }
    if (m_cfState != centrifugo::ConnectionState::Connected) {
        return;
    }
    requestCreditsStatusEvent();
}

void Net::requestFirmwaresList()
{
    if (auto task = createRequestFirmwaresListTask()) {
        m_worker.postQueue(std::move(task));
    }
}

task_t Net::createRequestFirmwaresListTask()
{
    if (!isScorbitronClass(m_deviceInfo.provider))
        return {};

    return createGetRequestTask(
            [this](Error error, std::string reply) {
                if (error == Error::Success) {
                    INF("API request firmwares list: ok, {}", reply);
                    m_eventManager->push(std::make_shared<FirmwaresListReceivedEvent>(reply));
                } else {
                    ERR("API request firmwares list: failed, error code: {}, reply: {}",
                        static_cast<int>(error), reply);
                }
            },
            [this]() {
                const auto endpoint = url(URL_SCORBITRON_FIRMWARES_LIST);
                INF("API request firmwares list...");

                return make_tuple(endpoint, cpr::Parameters {{"per_page", "100"}});
            });
}
void Net::checkSystemTimeAccuracy(int64_t timestamp) const
{
    // At most once: the first server reading from any path decides. Atomic because REST replies
    // land on several worker threads.
    if (m_systemTimeChecked.exchange(true)) {
        return;
    }

    const auto systemTime = duration_cast<seconds>(system_clock::now().time_since_epoch()).count();
    const auto delta = std::abs(systemTime - timestamp);

    if (delta > MAX_SYSTEM_TIME_DRIFT_SECONDS) {
        INF("System time appears to be inaccurate! Net time: {}, system time: {}, drift: {} "
            "seconds. Setting new system date time",
            timestamp, systemTime, delta);

        const auto set = m_authTransport.setSystemTime ? m_authTransport.setSystemTime(timestamp)
                                                       : setSystemTime(timestamp);
        if (set) {
            INF("System date time set OK");
        } else {
            WRN("Couldn't set system date time");
        }
    }
}

void Net::updateDiscoveryDescription()
{
    const auto providerVersion = std::invoke([this]() {
        if (isScorbitronClass(m_deviceInfo.provider)) {
            return fmt::format("scorbitd {}", m_deviceInfo.scorbitdVersion);
        }
        return fmt::format("{} {}", m_deviceInfo.provider, m_deviceInfo.gameCodeVersion);
    });

    if (!m_probesManager) {
        return; // no pad on this host to describe
    }
    if (!m_deviceInfo.lanDiscovery) {
        return; // the host turned the responder off, so it is never started
    }
    const auto title = machine().title;
    if (m_probesManager->setDiscoveryDescription(m_deviceInfo.serialNumber, title, providerVersion,
                                                 m_deviceInfo.machineTitle)) {
        INF("Discovery description updated machine: {}, provider: {}, extra info: {}", title,
            providerVersion, m_deviceInfo.machineTitle);
    }
}

} // namespace detail
} // namespace scorbit

/****************************************************************************
 *
 * @author Dilshod Mukhtarov <dilshodm(at)gmail.com>
 * Sep 2025
 *
 ****************************************************************************/

#pragma once

#include <string_view>

namespace scorbit {
namespace detail {

constexpr auto ARG_SCORBITRON_UUID {"scorbitron_uuid"};
constexpr auto ARG_MACHINE_UUID {"machine_uuid"};
constexpr auto ARG_VARIANT_UUID {"variant_uuid"};
constexpr auto ARG_GAME_SLUG {"game_slug"};
constexpr auto ARG_SESSION_UUID {"session_uuid"};
constexpr auto ARG_SCORE_ID {"score_id"};
constexpr auto ARG_RUN_ID {"run_id"};

// URLs
constexpr auto NOOP_URL {"http://api.scorbit.io/api/noop/"};

constexpr auto URL_SCORBITRON_TOKEN {"api/v2/scorbitrons/{scorbitron_uuid}/token/"};
constexpr auto URL_SCORBITRON_CF_TOKEN {"api/v2/scorbitrons/{scorbitron_uuid}/socket/"};
constexpr auto URL_SCORBITRON_CONFIG {"api/v2/scorbitrons/{scorbitron_uuid}/config/"};
constexpr auto URL_SCORBITRON_SESSIONS {"api/v2/scorbitrons/{scorbitron_uuid}/sessions/"};
constexpr auto URL_SCORBITRON_SESSION_UPDATE {
        "api/v2/scorbitrons/{scorbitron_uuid}/sessions/{session_uuid}/"};
constexpr auto URL_SCORBITRON_OBJECT {"api/v2/scorbitrons/{scorbitron_uuid}/"};
constexpr auto URL_SCORBITRON_NFC_NONCE_CREATE {"api/v2/scorbitrons/{scorbitron_uuid}/nonce/"};
constexpr auto URL_SCORBITRON_CREDIT_DROP_CREATE {
        "api/v2/scorbitrons/{scorbitron_uuid}/credit-drop/"};
constexpr auto URL_SCORBITRON_FIRMWARES_LIST {"api/v2/scorbitrons/{scorbitron_uuid}/firmwares/"};
constexpr auto URL_MACHINE_OBJECT {"api/v2/machines/{machine_uuid}/"};
constexpr auto URL_MACHINE_LEADERS {"api/v2/machines/{machine_uuid}/leaders/"};
constexpr auto URL_VARIANT_LEADERS {"api/v2/variants/{variant_uuid}/leaders/"};
constexpr auto URL_GAME_LEADERS {"api/v2/games/{game_slug}/leaders/"};
constexpr auto URL_SCORBITRON_DIAGNOSTICS {"api/v2/scorbitrons/{scorbitron_uuid}/diagnostics/"};
constexpr auto URL_SCORBITRON_TABLE_MAPPINGS {
        "api/v2/scorbitrons/{scorbitron_uuid}/table-mappings/"};
constexpr auto URL_SCORBITRON_SWITCH_MACHINE {
        "api/v2/scorbitrons/{scorbitron_uuid}/switch-machine/"};
// The unit's open, unstarted probe flash run, redelivered after auth or a reconnect
constexpr auto URL_SCORBITRON_PROBE_FLASH_OPEN {
        "api/v2/scorbitrons/{scorbitron_uuid}/probe-flash-open/"};
constexpr auto URL_DIAGNOSTICS_ACK_PATH {"internal/api/diagnostics/ack/"};
constexpr auto URL_DIAGNOSTICS_WIFI_SAMPLE_PATH {
        "internal/api/diagnostics/wifi-sample/{run_id}/"};
constexpr auto URL_DIAGNOSTICS_WIFI_EVENT_PATH {"internal/api/diagnostics/wifi-event/{run_id}/"};
constexpr auto URL_DIAGNOSTICS_HARDWARE_PROBE_RESULT_PATH {
        "internal/api/diagnostics/hardware-probe-result/{run_id}/"};
// The SDK's own section of a hardware probe result (NFC probe), posted alongside the host's
constexpr auto URL_DIAGNOSTICS_HARDWARE_PROBE_SDK_RESULT_PATH {
        "internal/api/diagnostics/hardware-probe-result/{run_id}/sdk/"};
// Probe firmware flash run (SB-5764): every path derives from run_id, none comes off the wire
constexpr auto URL_DIAGNOSTICS_PROBE_FLASH_IMAGE_PATH {
        "internal/api/diagnostics/probe-flash/{run_id}/image/"};
constexpr auto URL_DIAGNOSTICS_PROBE_FLASH_STAGE_PATH {
        "internal/api/diagnostics/probe-flash-stage/{run_id}/"};
constexpr auto URL_DIAGNOSTICS_PROBE_FLASH_RESULT_PATH {
        "internal/api/diagnostics/probe-flash-result/{run_id}/"};
// Prepare run: the unit's pending run (the token names the unit), and one POST per step result
constexpr auto URL_DIAGNOSTICS_PREPARE_PENDING_PATH {"internal/api/diagnostics/prepare/pending/"};
constexpr auto URL_DIAGNOSTICS_PREPARE_STEPS_PATH {
        "internal/api/diagnostics/prepare/{run_id}/steps/"};

constexpr auto URL_V2_PROVISION {"api/v2/provision/"};

constexpr auto URL_ACHIEVEMENTS_DEFINITIONS {"api/v2/achievements/scorbitron/"};
constexpr auto URL_ACHIEVEMENTS_PROGRESS {"api/v2/achievements/scorbitron/progress/"};
constexpr auto URL_ACHIEVEMENTS_REPORT {"api/v2/achievements/report/"};
constexpr auto URL_COMPETITIONS_GOAL_INSTALLED {"api/v2/competitions/goal-installed/"};
constexpr auto URL_COMPETITIONS_ATTEMPT_STARTED {"api/v2/competitions/attempt-started/"};
constexpr auto URL_COMPETITIONS_ATTEMPT_RELEASED {"api/v2/competitions/attempt-released/"};
constexpr auto URL_COMPETITIONS_ATTEMPT_INTERRUPTED {"api/v2/competitions/attempt-interrupted/"};
constexpr auto URL_COMPETITIONS_QUALIFICATION {"api/v2/competitions/qualification/"};
constexpr auto URL_COMPETITIONS_GAME_OVER {"api/v2/competitions/game-over/"};
constexpr auto QUERY_ACHIEVEMENTS_USER_ID {"user_id"};

constexpr auto PAIRING_DEEPLINK {"https://scorbit.link/"
                                 "qrcode?$deeplink_path={manufacturer_prefix}"
                                 "&machineid={scorbit_machine_id}&uuid={scorbitron_uuid}"
                                 "&utm_medium=qr_code&utm_source=machine_pricing_card"
                                 "&utm_campaign=machine_pairing"};

constexpr auto URL_NFC_TAG {"https://scorbit.link/machines/{machine_uuid}?n={nonce}"
                            "&utm_medium=nfc&utm_source=machine_nfc_tag"
                            "&utm_campaign=anonymous_play_claim"};
constexpr auto URL_CLAIM_DEEPLINK {
        "https://scorbit.link/machines/{machine_uuid}/?score_id={score_id}"
        "&utm_medium=machine&utm_source=score_claim&utm_campaign=anonymous_play_claim"};

constexpr auto URL_SESSIONS_ID {"sessions"};

constexpr auto URL_CENTRIFUGO {"connection/websocket"};

// Hostnames
constexpr auto PRODUCTION_LABEL = "production";
constexpr auto PRODUCTION_HOSTNAME = "https://api.scorbit.io";
constexpr auto PRODUCTION_CENTRIFUGO = "wss://sws.scorbit.io";

constexpr auto STAGING_LABEL = "staging";
constexpr auto STAGING_HOSTNAME = "https://staging.scorbit.io";
// Governing: SB-3645 — ships as part of the staging broker cutover with api host + staging key.
constexpr auto STAGING_CENTRIFUGO = "wss://sws-staging.scorbit.io";
// Each api wakes devices through its own heartbeat server (SB-5158).
constexpr auto STAGING_HEARTBEAT = "heartbeat-staging.scorbit.io";

// Headers
constexpr auto HDR_KEY_AUTHORIZATION {"Authorization"};
constexpr auto HDR_VAL_BEARER {"Bearer "}; // note the space at the end

constexpr auto HDR_KEY_ACCEPT_CONTENT {"Accept"};
constexpr auto HDR_KEY_CONTENT_TYPE {"Content-Type"};
constexpr auto HDR_VAL_CONTENT_JSON {"application/json"};
constexpr auto HDR_VAL_CONTENT_MULTIPART {"multipart/form-data"};
constexpr auto HDR_VAL_CONTENT_OCTET {"application/octet-stream"};

constexpr auto HDR_KEY_CACHE_CONTROL {"Cache-Control"};
constexpr auto HDR_VAL_NO_CACHE {"no-cache"};

constexpr auto HDR_KEY_FINGERPRINT_HASH {"X-Fingerprint-Hash"};

constexpr auto HDR_KEY_DATE {"Date"};
constexpr auto HDR_KEY_RETRY_AFTER {"Retry-After"};
constexpr auto HDR_KEY_ETAG {"ETag"};
constexpr auto HDR_KEY_IF_NONE_MATCH {"If-None-Match"};

// Providers
constexpr auto PROVIDER_SCORBITRON {"scorbitron"};
constexpr auto PROVIDER_VSCORBITRON {"vscorbitron"};
constexpr auto PROVIDER_VPXPLUGIN {"vpxplugin"};

/// A device that is the user's own Scorbitron rather than one machine's game code: no fixed
/// machine id, the Scorbitron firmware list, scorbitd in its discovery string. The VPIN daemon
/// (vpxplugin) is one, switching machine per table.
inline bool isScorbitronClass(std::string_view provider)
{
    return provider == PROVIDER_SCORBITRON || provider == PROVIDER_VSCORBITRON
           || provider == PROVIDER_VPXPLUGIN;
}

// Protocols
constexpr auto PROTO_HTTPS {"https"};
constexpr auto PROTO_HTTP {"http"};
constexpr auto PROTO_WSS {"wss"};
constexpr auto PROTO_WS {"ws"};

// Rest
constexpr auto REST_GET {"GET"};
constexpr auto REST_POST {"POST"};
constexpr auto REST_PATCH {"PATCH"};
constexpr auto REST_PUT {"PUT"};

// Centrifugo
constexpr auto CF_CHN_MACHINE {"machine"};
constexpr auto CF_CHN_CONTROL_MACHINE {"control_machine"};
constexpr auto CF_CHN_CONTROL_SCORBITRON {"control_scorbitron"};
// Venue machine channels whose publications go to the app unparsed (SPEC-0034); with the colon so
// another channel sharing the name's start can't match
constexpr auto CF_CHN_ATTRACT_PREFIX {"attract:"};
constexpr auto CF_CHN_LOBBY_PREFIX {"lobby:"};
constexpr auto CF_CHN_CONTROL_MACHINE_PREFIX {"control_machine:"};

// ------------------------------- JSON -------------------------------

// Authentication
constexpr auto JKEY_SCORBITRON_TOKEN {"token"};
constexpr auto JKEY_CF_TOKEN {"token"};

// The api's standard error body: {"errors": [{"code": ..., "detail": ...}, ...]}
constexpr auto JKEY_API_ERRORS {"errors"};
constexpr auto JKEY_API_ERROR_CODE {"code"};
constexpr auto JKEY_API_ERROR_DETAIL {"detail"};
// The token endpoint's own 404 for a Scorbitron the api has no record of (any other 404 is not).
constexpr auto JVAL_ERR_NOT_FOUND {"not_found"};
constexpr auto JVAL_SCORBITRON_NOT_FOUND_DETAIL {"Scorbitron does not exist"};

// VPIN table mappings and switch-machine (SPEC-0031 REQ-8/REQ-10, SPEC-0009 REQ-6)
constexpr auto JKEY_TMAP_SERVER_TIME {"server_time"};
constexpr auto JKEY_TMAP_MAPPINGS {"mappings"};
constexpr auto JKEY_TMAP_KEY_TYPE {"key_type"};
constexpr auto JKEY_TMAP_TABLE_KEY {"table_key"};
constexpr auto JKEY_TMAP_VENUEMACHINE {"venuemachine"};
constexpr auto JKEY_SWITCH_VENUEMACHINE {"venuemachine"};
constexpr auto JKEY_SWITCH_TOKEN {"token"};
constexpr auto JVAL_ERR_NO_OWNER {"no_owner"};
constexpr auto JVAL_ERR_NOT_VPIN_DEVICE {"not_vpin_device"};
constexpr auto JVAL_ERR_VENUEMACHINE_NOT_FOUND {"venuemachine_not_found"};
constexpr auto JVAL_ERR_VENUEMACHINE_NOT_OWNED {"venuemachine_not_owned"};
constexpr auto JVAL_ERR_VENUEMACHINE_NOT_VPIN {"venuemachine_not_vpin"};

// VPIN table-mapping lookup: a POST to URL_SCORBITRON_TABLE_MAPPINGS
constexpr auto JKEY_API_ERROR_ATTR {"attr"};
constexpr auto JKEY_TMATCH_KEY_TYPE {"key_type"};
constexpr auto JKEY_TMATCH_TABLE_KEY {"table_key"};
constexpr auto JKEY_TMATCH_FIRMWARE_ID {"firmware_id"};
constexpr auto JKEY_TMATCH_SIGNATURES {"signatures"};
constexpr auto JKEY_TMATCH_SIGNATURE_UNAVAILABLE {"signature_unavailable"};
constexpr auto JKEY_TMATCH_MAPPING {"mapping"};
constexpr auto JKEY_TMATCH_VENUEMACHINE {"venuemachine"};
constexpr auto JKEY_TMATCH_MACHINE {"machine"};
constexpr auto JKEY_TMATCH_ID {"id"};
constexpr auto JKEY_TMATCH_NAME {"name"};
constexpr auto JKEY_TMATCH_SIGNATURE {"signature"};
constexpr auto JKEY_TMATCH_VERDICT_STATUS {"status"};
constexpr auto JKEY_TMATCH_ACCEPTED_VERSION {"accepted_version"};
constexpr auto JKEY_TMATCH_CHANGED_SECTIONS {"changed_sections"};
constexpr auto JKEY_TMATCH_CHANGED_PROCEDURES {"changed_procedures"};
constexpr auto JVAL_ERR_VENUEMACHINE_NEEDED {"venuemachine_needed"};
constexpr auto JVAL_ERR_UNKNOWN_ROM {"unknown_rom"};
constexpr auto JVAL_ERR_UNKNOWN_SIGNATURE {"unknown_signature"};
constexpr auto JKEY_USERNAME {"username"};
constexpr auto JKEY_AVATAR {"avatar"};

// Authentication
constexpr auto JKEY_AUTH_PROVIDER {"provider"};
constexpr auto JKEY_AUTH_UUID {"uuid"};
constexpr auto JKEY_AUTH_TIMESTAMP {"timestamp"};
constexpr auto JKEY_AUTH_SIGNATURE {"signature"};
constexpr auto JKEY_AUTH_SERIAL_NUMBER {"serial_number"};

// Scores
constexpr auto JKEY_SCR_POSITION {"position"};
constexpr auto JKEY_SCR_ID {"id"};
constexpr auto JKEY_SCR_IS_NFC_VERIFIED {"is_nfc_verified"};
constexpr auto JKEY_SCR_TOURNAMENT_UUID {"tournament_id"};
constexpr auto JKEY_SCR_COMPETITION_UUID {"competition_id"};
constexpr auto JKEY_SCR_PLAYER {"player"};
constexpr auto JKEY_SCR_SCORE {"score"};
constexpr auto JKEY_SCR_BALL {"ball"};
constexpr auto JKEY_SCR_BALL_IN_PROGRESS {"ball_in_progress"};
constexpr auto JKEY_SCR_MODES {"modes"};

// Channel's message
constexpr auto JKEY_CHN_TYPE {"type"};
constexpr auto JKEY_CHN_PAYLOAD {"payload"};
constexpr auto JVAL_CHN_TYPE_START_GAME {"start_game"};
constexpr auto JVAL_CHN_TYPE_ADD_CREDITS {"add_credits"};
constexpr auto JVAL_CHN_TYPE_DIAG_PROBE {"diag_probe"};
constexpr auto JVAL_CHN_TYPE_DIAG_CAPTURE_START {"diag_capture_start"};
constexpr auto JVAL_CHN_TYPE_DIAG_CAPTURE_STOP {"diag_capture_stop"};
constexpr auto JVAL_CHN_TYPE_FIRMWARE_PROBE {"firmware_probe"};
constexpr auto JVAL_CHN_TYPE_PROBE_FLASH {"probe_flash"};
constexpr auto JVAL_CHN_TYPE_COMPETITION_GOAL {"competition.goal"};
constexpr auto JVAL_CHN_TYPE_COMPETITION_ATTEMPT_CONTROL {"competition.attempt_control"};
constexpr auto JVAL_CHN_TYPE_ENTRY_ACTIVATED {"entry_activated"};
constexpr auto JVAL_CHN_TYPE_CHALLENGE_REVEAL {"solo.reveal"};
constexpr auto JKEY_CHALLENGE_REVEAL_ID {"reveal_id"};
constexpr auto JKEY_CHALLENGE_REVEAL_SESSION {"session"};

// probe_flash request (payload of the control message) and the event's request_json
constexpr auto JKEY_PF_PROBE {"probe"};
constexpr auto JKEY_PF_TARGET_BUILD {"target_build"};
constexpr auto JKEY_PF_SHA256 {"sha256"};
constexpr auto JKEY_PF_SIZE {"size"};
constexpr auto JKEY_PF_DEADLINE {"deadline"};
constexpr auto JKEY_PF_IMAGE_URL {"image_url"};
// probe_flash stage and result bodies
constexpr auto JKEY_PF_STAGE {"stage"};
constexpr auto JKEY_PF_AT {"at"};
constexpr auto JKEY_PF_STATUS {"status"};
constexpr auto JKEY_PF_FAILURE {"failure"};
constexpr auto JKEY_PF_REASON {"reason"};
constexpr auto JVAL_PF_STAGE_IDLE_CHECK {"idle_check"};
constexpr auto JVAL_PF_STAGE_STAGING {"staging"};
constexpr auto JVAL_PF_STAGE_LOCKING {"locking"};
constexpr auto JVAL_PF_STAGE_BOOTLOADER {"bootloader"};
constexpr auto JVAL_PF_STAGE_COPY {"copy"};
constexpr auto JVAL_PF_STAGE_REBOOT {"reboot"};
constexpr auto JVAL_PF_STAGE_VERIFY {"verify"};
constexpr auto JVAL_PF_STAGE_DONE {"done"};
constexpr auto JVAL_PF_STATUS_SUCCEEDED {"succeeded"};
constexpr auto JVAL_PF_STATUS_FAILED {"failed"};
constexpr auto JVAL_PF_STATUS_DEFERRED {"deferred"};
constexpr auto JVAL_PF_STATUS_REFUSED {"refused"};
constexpr auto JVAL_PF_FAILURE_DOWNLOAD {"download"};
constexpr auto JVAL_PF_FAILURE_CHECKSUM {"checksum"};
constexpr auto JVAL_PF_FAILURE_BUSY {"busy"};
constexpr auto JVAL_PF_FAILURE_BOOTLOADER_REFUSED {"bootloader_refused"};
constexpr auto JVAL_PF_FAILURE_STUCK_IN_BOOTLOADER {"stuck_in_bootloader"};
constexpr auto JVAL_PF_FAILURE_OLD_BUILD {"old_build"};
constexpr auto JVAL_PF_FAILURE_PROBE_LOST {"probe_lost"};
constexpr auto JVAL_PF_FAILURE_NOT_RESPONDING {"not_responding"};
constexpr auto JVAL_PF_FAILURE_FOREIGN_BOOTLOADER {"foreign_bootloader"};
constexpr auto JVAL_PF_FAILURE_INTERRUPTED {"interrupted"};
constexpr auto JVAL_PF_FAILURE_INVALID_POLICY {"invalid_policy"};
constexpr auto JVAL_PF_FAILURE_INTERNAL {"internal"};
constexpr auto JVAL_PF_REASON_UNSUPPORTED {"unsupported"};
// The SDK's NFC flash record (local file): run_id, target_build and sha256 as above, plus
constexpr auto JKEY_NFR_PORT {"port"};
constexpr auto JVAL_PF_REASON_ALREADY_RUNNING {"already_running"};

// Download options (SB-5526), as sb_download_with_options() takes them
constexpr auto JKEY_DL_MAX_BYTES {"max_bytes"};
constexpr auto JKEY_DL_REDIRECT {"redirect"};
constexpr auto JKEY_DL_REDIRECT_HOSTS {"redirect_hosts"};
constexpr auto JKEY_DL_SHA256 {"sha256"};
constexpr auto JVAL_DL_REDIRECT_FOLLOW {"follow"};
constexpr auto JVAL_DL_REDIRECT_NONE {"none"};
constexpr auto JVAL_DL_REDIRECT_HOSTS {"hosts"};

// Score update payload
constexpr auto JKEY_SCR_GAME_IN_PROGRESS {"game_in_progress"};
constexpr auto JKEY_SCR_SCORES {"scores"};
constexpr auto JKEY_SCR_FINAL_SCORES {"final_scores"};
constexpr auto JKEY_SCR_METADATA {"metadata"};
constexpr auto JKEY_SCR_GAME {"game"};
constexpr auto JKEY_SCR_MACHINE {"machine"};
constexpr auto JKEY_SCR_VARIANT {"variant"};
constexpr auto JKEY_SCR_VENUE {"venue"};
constexpr auto JKEY_SCR_SEQUENCE {"sequence"};
constexpr auto JKEY_SCR_CREATED_AT {"created_at"};
constexpr auto JKEY_SCR_UPDATED_AT {"updated_at"};

constexpr auto JVAL_SCR_SCORE_UPDATE {"score_update"};
constexpr auto JVAL_SCR_GAME_END {"game_end"};

// Diagnostic probe (SB-3363) — handler-side keys for the inbound probe on
// control_machine, the tagged packet republished to machine:<uuid>, and the
// device_egress ack POSTed to /internal/api/diagnostics/ack/.
constexpr auto JKEY_DIAG_TRACE_ID {"trace_id"};
constexpr auto JKEY_DIAG_RUN_ID {"run_id"};
constexpr auto JKEY_DIAG_REPLY_TO {"reply_to"};
constexpr auto JKEY_DIAG_FORCE_RE_DETECT {"force_re_detect"};
constexpr auto JKEY_DIAG_DEADLINE_SECONDS {"deadline_seconds"};
constexpr auto JKEY_DIAG_REQUESTED_DURATION {"requested_duration"};
constexpr auto JKEY_DIAG_HOP {"hop"};
constexpr auto JKEY_DIAG_TS {"ts"};
constexpr auto JKEY_DIAG_PAYLOAD {"payload"};
constexpr auto JKEY_DIAG_SEQUENCE {"sequence"};
constexpr auto JKEY_DIAG_KIND {"kind"};
constexpr auto JKEY_DIAG_REASON_CODE {"reason_code"};
constexpr auto JKEY_DIAG_RSSI_DBM {"rssi_dbm"};
constexpr auto JKEY_DIAG_NOISE_DBM {"noise_dbm"};
constexpr auto JKEY_DIAG_LINK_RATE_MBPS {"link_rate_mbps"};
constexpr auto JKEY_DIAG_TX_RETRY_PCT {"tx_retry_pct"};
constexpr auto JKEY_DIAG_BEACON_LOSS_COUNT {"beacon_loss_count"};
constexpr auto JKEY_DIAG_GATEWAY_RTT_MS {"gateway_rtt_ms"};
constexpr auto JKEY_DIAG_GATEWAY_LOSS_PCT {"gateway_loss_pct"};
constexpr auto JKEY_DIAG_SCORBIT_RTT_MS {"scorbit_rtt_ms"};
constexpr auto JKEY_DIAG_SCORBIT_LOSS_PCT {"scorbit_loss_pct"};
constexpr auto JKEY_DIAG_PUBLIC_RTT_MS {"public_rtt_ms"};
constexpr auto JKEY_DIAG_PUBLIC_LOSS_PCT {"public_loss_pct"};
constexpr auto JKEY_DIAG_FREQ_MHZ {"freq_mhz"};
constexpr auto JKEY_DIAG_CHANNEL {"channel"};
constexpr auto JKEY_DIAG_IS_FINAL {"is_final"};
// SPEC-0007 "Wi-Fi Capture Lifecycle" (api#4028): 410 on capture ingest means the server has
// CLOSED this run, and 404 that it does not know the run at all. Both are terminal for the run
// -- the device stops rather than retrying, because there is nothing to retry into. See
// wifiIngestStatusEndsRun().
constexpr int HTTP_STATUS_NOT_FOUND {404};
constexpr int HTTP_STATUS_GONE {410};
constexpr auto JKEY_DIAG_DEPENDENCY_CHECKS {"dependency_checks"};
constexpr auto JKEY_DIAG_SOURCE {"source"};
// Closed server-side enum (WifiCaptureSampleSource): anything else is a 400.
constexpr auto JVAL_DIAG_SOURCE_WIFI {"wifi"};
constexpr auto JVAL_DIAG_SOURCE_ETHERNET {"ethernet"};
constexpr auto JVAL_DIAG_HOP_DEVICE_EGRESS {"device_egress"};

// SDK section of a hardware probe result (NFC probe)
constexpr auto JKEY_HWP_SDK_VERSION {"sdk_version"};
constexpr auto JKEY_HWP_NFC_STATUS {"nfc_status"};
constexpr auto JVAL_HWP_NFC_STATUS_OK {"ok"};
constexpr auto JVAL_HWP_NFC_STATUS_NOT_PRESENT {"not_present"};
constexpr auto JVAL_HWP_NFC_STATUS_READ_FAILED {"read_failed"};
constexpr auto JKEY_HWP_NFC_ID {"nfc_id"};
constexpr auto JKEY_HWP_NFC_NAME {"nfc_name"};
constexpr auto JKEY_HWP_NFC_VERSION_MAJOR {"nfc_version_major"};
constexpr auto JKEY_HWP_NFC_VERSION_MINOR {"nfc_version_minor"};
constexpr auto JKEY_HWP_NFC_REVISION {"nfc_revision"};
constexpr auto JKEY_HWP_NFC_TIMESTAMP {"nfc_timestamp"};
constexpr auto JKEY_HWP_NFC_MODE {"nfc_mode"};
constexpr auto JVAL_HWP_NFC_MODE_TAG {"tag"};
constexpr auto JVAL_HWP_NFC_MODE_READER {"reader"};
constexpr auto JKEY_HWP_NFC_EXTENDED {"nfc_extended"};
constexpr auto JKEY_HWP_BOOT_REASON {"boot_reason"};
constexpr auto JKEY_HWP_BOOT_REASON_RAW {"boot_reason_raw"};
constexpr auto JKEY_HWP_BOOT_INFO_VALID {"boot_info_valid"};
constexpr auto JKEY_HWP_WATCHDOG_COUNT {"watchdog_count"};
constexpr auto JKEY_HWP_UPTIME_MS {"uptime_ms"};
constexpr auto JKEY_HWP_SYS_CLOCK_HZ {"sys_clock_hz"};
constexpr auto JKEY_HWP_USB_FLAGS {"usb_flags"};
constexpr auto JKEY_HWP_UID {"uid"};
constexpr auto JKEY_HWP_TIMESTAMP_UTC {"timestamp_utc"};
constexpr auto JKEY_HWP_TPM_TYPE {"tpm_type"};
constexpr auto JKEY_HWP_TPM_SERIAL {"tpm_serial"};
constexpr auto JKEY_HWP_TPM_UUID {"tpm_uuid"};
constexpr auto JKEY_HWP_TPM_SCORBIT_SERIAL {"tpm_scorbit_serial"};
constexpr auto JKEY_HWP_FLAGS {"flags"};
constexpr auto JKEY_HWP_BRIGHTNESS_PCT {"brightness_pct"};
constexpr auto JKEY_HWP_CAPACITANCE_RAW {"capacitance_raw"};
constexpr auto JKEY_HWP_CAPACITANCE_FF {"capacitance_ff"};
constexpr auto JKEY_HWP_RSSI {"rssi"};
constexpr auto JKEY_HWP_RSSI_VALID {"rssi_valid"};
constexpr auto JKEY_HWP_LAST_ID {"last_id"};
constexpr auto JKEY_HWP_LAST_SEEN_TAP_ID {"last_seen_tap_id"};
constexpr auto JKEY_HWP_LAST_SEEN_TAP_UNIX_MS {"last_seen_tap_unix_ms"};
// Boot reason names, indexed by the firmware's boot reason byte
constexpr const char *JVAL_HWP_BOOT_REASONS[] {
        "unknown",      "power_on_reset", "bootloader_restart", "soft_restart", "watchdog_timer",
        "watchdog_timer_acknowledged"};

// Scorbitron config
constexpr auto JKEY_SCFG_MACHINE_ID {"machine_id"};
constexpr auto JKEY_SCFG_VARIANT_ID {"variant_id"};
constexpr auto JKEY_SCFG_VENUE_ID {"venue_id"};
constexpr auto JKEY_SCFG_CONFIG {"config"};
constexpr auto JKEY_SCFG_OPDB_ID {"opdb_id"};
constexpr auto JKEY_SCFG_SCORBITRON_MACHINE {"machine"};
constexpr auto JKEY_SCFG_OWNER {"owner"};
constexpr auto JKEY_SCFG_PRICING {"pricing"};

// Multipart field names for the diagnostics upload.
constexpr auto MPART_DIAG_FILE {"file"};
constexpr auto MPART_DIAG_REQUEST_GENERATION {"request_generation"};

constexpr auto JKEY_SCFG_VERSION {"version"};
constexpr auto JKEY_SCFG_TYPE {"type"};
constexpr auto JKEY_SCFG_INSTALLED {"installed"};
constexpr auto JKEY_SCFG_LOG {"log"};

// Scorbitron ojbect
constexpr auto JKEY_SOBJ_SHORTCODE {"shortcode"};
constexpr auto JKEY_SOBJ_MACHINE_OBJ {"machine"};
constexpr auto JKEY_SOBJ_MACHINE_UUID {"id"};
constexpr auto JKEY_SOBJ_SDK_VERSION {"sdk_version"};
constexpr auto JKEY_SOBJ_SCORBITD_VERSION {"scorbitd_version"};
constexpr auto JKEY_SOBJ_GAME_CODE_VERSION {"game_code_version"};
// Build identity: sent together with boot_id, which the API reads as the complete set
constexpr auto JKEY_SOBJ_SDK_COMMIT {"sdk_commit"};
constexpr auto JKEY_SOBJ_SCORBITD_COMMIT {"scorbitd_commit"};
constexpr auto JKEY_SOBJ_SCORBITD_DIRTY {"scorbitd_dirty"};
constexpr auto JKEY_SOBJ_CPU_MAP_SHA256 {"cpu_map_sha256"};
constexpr auto JKEY_SOBJ_DMD_PATTERN_SHA256 {"dmd_pattern_sha256"};
constexpr auto JKEY_SOBJ_GAME_FIRMWARE_ID {"game_firmware_id"};
constexpr auto JKEY_SOBJ_GAME_FIRMWARE_VERSION {"game_firmware_version"};
constexpr auto JKEY_SOBJ_GAME_SERIAL {"game_serial"};
constexpr auto JKEY_SOBJ_PBSPKCOMM_FIRMWARE_ID {"pbspkcomm_firmware_id"};
// Installed probe firmware, keyed by probe: {timestamp_utc, uid} attached, null absent, and an
// omitted probe is not reported (SB-5757).
constexpr auto JKEY_SOBJ_PROBE_FIRMWARE {"probe_firmware"};
constexpr auto JKEY_PFW_TIMESTAMP_UTC {"timestamp_utc"};
constexpr auto JKEY_PFW_UID {"uid"};
constexpr auto JKEY_PFW_BOOT_REASON {"boot_reason"};
constexpr auto JKEY_PFW_WATCHDOG_COUNT {"watchdog_count"};
constexpr auto JVAL_PROBE_CPU {"cpu"};
constexpr auto JVAL_PROBE_DMD {"dmd"};
constexpr auto JVAL_PROBE_NFC {"nfc"};
constexpr auto JVAL_PROBE_LINK {"link"};
constexpr auto JKEY_SOBJ_START_GAME_CAPABLE {"start_game_capable"};
constexpr auto JKEY_SOBJ_NFC_CAPABLE {"nfc_capable"};
constexpr auto JKEY_SOBJ_CREDIT_DROP_CAPABLE {"credit_drop_capable"};
constexpr auto JKEY_SOBJ_DIAG_PROBE_CAPABLE {"diag_probe_capable"};
constexpr auto JKEY_SOBJ_DIAG_CAPTURE_CAPABLE {"diag_capture_capable"};
constexpr auto JKEY_SOBJ_DIAG_SDK_PROBE_CAPABLE {"diag_sdk_probe_capable"};
constexpr auto JKEY_SOBJ_PROBE_FLASH_CAPABLE {"probe_flash_capable"};
constexpr auto JKEY_SOBJ_PROBE_FLASH_PROBES {"probe_flash_probes"};
constexpr auto JKEY_SOBJ_PREPARE_STEPS {"prepare_steps"};
constexpr auto JKEY_SOBJ_LAN_IP {"lan_ip"};
constexpr auto JKEY_SOBJ_BOOT_ID {"boot_id"};

constexpr auto JKEY_SOBJ_RELEASE_TRACK {"release_track"};
constexpr auto JKEY_SOBJ_RELEASE_URL {"url"};

// Release track: the components the SDK's own updater installs, never a host's to declare
constexpr auto JKEY_TRACK_SDK {"sdk"};
constexpr auto JKEY_TRACK_SCORBITD {"scorbitd"};

// Machine object
constexpr auto JKEY_MOBJ_NAME {"name"};
constexpr auto JKEY_MOBJ_EDITION {"edition"};
constexpr auto JKEY_MOBJ_GAME {"game"};
constexpr auto JKEY_MOBJ_SLUG {"slug"};

// Session
constexpr auto JKEY_SESS_UUID {"id"};
constexpr auto JKEY_SESS_PLAYER_COUNT {"player_count"};
constexpr auto JKEY_SESS_SEQUENCE_NUMBER {"sequence_number"};
constexpr auto JKEY_SESS_SESSION_TIME {"session_time"};
constexpr auto JKEY_SESS_ACTIVE_ON {"active_on"};
constexpr auto JKEY_SESS_SETTLED_ON {"settled_on"};
constexpr auto JKEY_SESS_SUCCESSFULLY_COMPLETED {"successfully_completed"};
constexpr auto JKEY_SESS_USE_LOBBY {"use_lobby"};
constexpr auto JKEY_SESS_LOG_FILE {"file"};

// Session log (CSV)
constexpr auto JKEY_SESS_LOG_UUID {"uuid"};
constexpr auto JKEY_SESS_LOG_FILE_DEPRECATED {"log_file"};

constexpr auto SESS_LOG_EXTENSION {"csv"};

// Player's profile
constexpr auto JKEY_PLAYER_ID {"id"};
constexpr auto JKEY_PLAYER_PREFER_INITIALS {"prefer_initials"};
constexpr auto JKEY_PLAYER_USERNAME {"username"};
constexpr auto JKEY_PLAYER_DISPLAY_NAME {"display_name"};
constexpr auto JKEY_PLAYER_INITIALS {"initials"};
constexpr auto JKEY_PLAYER_URL {"url"};
constexpr auto JKEY_PLAYER_AVATAR {"avatar"};

// Types
constexpr auto JVAL_TYPE_ACTION {"action"};
constexpr auto JKEY_METHOD {"method"};
constexpr auto JVAL_METHOD_GET {"GET"};
constexpr auto JVAL_METHOD_MSG {"MSG"};
constexpr auto JVAL_METHOD_SIGNAL {"SIGNAL"};
constexpr auto JKEY_URL {"url"};

constexpr auto JKEY_ACTION_NAME {"name"};
constexpr auto JVAL_ACITON_GET_SCORBITRON_SESSION {"scorbitronSessionRetreive"};
constexpr auto JVAL_ACTION_UPLOAD_DIAGNOSTICS {"scorbitronUploadDiagnostics"};
constexpr auto JVAL_ACTION_CONFIG_REFRESH {"scorbitronConfigRefresh"};
constexpr auto JVAL_ACTION_SCORBITRON_PAIRED {"scorbitronPaired"};
constexpr auto JVAL_ACTION_SCORBITRON_UNPAIRED {"scorbitronUnpaired"};
constexpr auto JVAL_ACTION_VPIN_TABLE_MAPPINGS_CHANGED {"vpinTableMappingsChanged"};
constexpr auto JVAL_ACTION_LIVE_DMD {"scorbitronLiveDmd"};
constexpr auto JVAL_ACTION_SUPPORT_LOGGING {"scorbitronSupportLogging"};
constexpr auto JVAL_ACTION_PREPARE_RUN {"scorbitronPrepareRun"};
// A pending Prepare run: run_id (JKEY_DIAG_RUN_ID), deadline, steps
constexpr auto JKEY_PREP_DEADLINE {"deadline"};
constexpr auto JKEY_PREP_STEPS {"steps"};

// Live DMD signal metadata
constexpr auto JKEY_CHN_METADATA {"metadata"};
constexpr auto JKEY_LIVE_DMD_CHANNEL {"channel"};
constexpr auto JKEY_LIVE_DMD_UNTIL {"until"};
// Support logging: the signal's metadata, and the same state in the config reply
constexpr auto JKEY_SUPPORT_LOGGING_UNTIL {"until"};
constexpr auto JKEY_SCFG_SUPPORT_LOGGING_UNTIL {"support_logging_until"};

constexpr auto JVAL_NONCES {"nonces"};

// Credits
constexpr auto JKEY_CREDITS_COUNT {"credits"};
constexpr auto JKEY_CREDITS_DROPPED {"successful_credits"};
constexpr auto JKEY_CREDITS_TRANSACTION {"transaction"};
constexpr auto JKEY_CREDITS_SUCCESS {"success"};

constexpr auto JVAL_CURRENT_MACHINE_STATE {"current_machine_state"};
constexpr auto JKEY_CREDITS_STATE {"current_machine_state"};
constexpr auto JKEY_CREDITS_FREE_PLAY {"free_play"};
constexpr auto JKEY_CREDITS_CURRENT {"credits"};
constexpr auto JKEY_CREDITS_MAX {"max_credits"};
constexpr auto JKEY_CREDITS_PRICING {"pricing"};

} // namespace detail
} // namespace scorbit

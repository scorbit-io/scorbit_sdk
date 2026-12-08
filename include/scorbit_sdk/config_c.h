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
#include "achievements_c.h"
#include "event_types_c.h"
#include "net_types_c.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Create a new configuration object.
 *
 * Allocates and initializes a new configuration object with default values.
 * The returned object must be destroyed with @ref sb_config_destroy when no longer needed.
 *
 * @return A new configuration handle, or NULL if allocation fails.
 */
SCORBIT_SDK_EXPORT
sb_config_t sb_config_create(void);

/**
 * @brief Destroy a configuration object.
 *
 * Frees all resources associated with the configuration object.
 * After calling this function, the handle is invalid and must not be used.
 *
 * @param config The configuration handle to destroy. If NULL, the function does nothing.
 */
SCORBIT_SDK_EXPORT
void sb_config_destroy(sb_config_t config);

/**
 * @brief Set the provider name.
 *
 * @param config The configuration handle.
 * @param provider The provider name, e.g., "scorbitron", "vpin". This is mandatory.
 */
SCORBIT_SDK_EXPORT
void sb_config_set_provider(sb_config_t config, const char *provider);

/**
 * @brief Set the machine ID.
 *
 * @param config The configuration handle.
 * @param machine_id The Machine ID assigned by Scorbit, e.g., 4419. Mandatory for manufacturers.
 */
SCORBIT_SDK_EXPORT
void sb_config_set_machine_id(sb_config_t config, int32_t machine_id);

/**
 * @brief Set the game code version.
 *
 * @param config The configuration handle.
 * @param version The game code version string, e.g., "1.12.3". This is mandatory.
 */
SCORBIT_SDK_EXPORT
void sb_config_set_game_code_version(sb_config_t config, const char *version);

/**
 * @brief Set the server hostname.
 *
 * @param config The configuration handle.
 * @param hostname The hostname of the server to connect to. Optional.
 *                 If not set, the default "production" hostname will be used.
 *                 Examples: "production", "staging", "https://api.scorbit.io"
 */
SCORBIT_SDK_EXPORT
void sb_config_set_hostname(sb_config_t config, const char *hostname);

/**
 * @brief Set the Centrifugo server hostname.
 *
 * @param config The configuration handle.
 * @param hostname The hostname of the Centrifugo server. Optional.
 */
SCORBIT_SDK_EXPORT
void sb_config_set_cf_hostname(sb_config_t config, const char *cf_hostname);

/**
 * @brief Set the heartbeat server hostname.
 *
 * @param config The configuration handle.
 * @param heartbeat_host The hostname of the heartbeat server. Optional.
 *                       If not set, the default "heartbeat.scorbit.io" will be used.
 *                       Intended for testing against a staging or local heartbeat server.
 */
SCORBIT_SDK_EXPORT
void sb_config_set_heartbeat_host(sb_config_t config, const char *heartbeat_host);

/**
 * @brief Set the heartbeat server UDP port.
 *
 * @param config The configuration handle.
 * @param heartbeat_port The UDP port of the heartbeat server. Optional, set to 0 to use the
 *                       default port 8443.
 */
SCORBIT_SDK_EXPORT
void sb_config_set_heartbeat_port(sb_config_t config, uint16_t heartbeat_port);

/**
 * @brief Set the device UUID.
 *
 * @param config The configuration handle.
 * @param uuid The device's UUID. Optional.
 *             If not set, the UUID will be derived from the device's MAC address.
 */
SCORBIT_SDK_EXPORT
void sb_config_set_uuid(sb_config_t config, const char *uuid);

/**
 * @brief Set the device serial number.
 *
 * @param config The configuration handle.
 * @param serial_number The serial number of the device. Optional, set to 0 if unavailable.
 */
SCORBIT_SDK_EXPORT
void sb_config_set_serial_number(sb_config_t config, uint64_t serial_number);

/**
 * @brief Enable or disable automatic player picture downloads.
 *
 * @param config The configuration handle.
 * @param enable If true, the SDK will automatically download players' profile pictures.
 */
SCORBIT_SDK_EXPORT
void sb_config_set_auto_download_player_pics(sb_config_t config, bool enable);

/**
 * @brief Enable or disable reading the VPIN table mappings (default disabled).
 *
 * While disabled the SDK never fetches them; @ref sb_switch_machine still works. When the server
 * answers that the device is not a VPIN device or has no owner, the SDK stops reading until the
 * pairing changes or the host calls @ref sb_refresh_table_mappings.
 *
 * @param config The configuration handle.
 * @param enabled true to read the mappings; see @ref sb_get_table_mappings.
 */
SCORBIT_SDK_EXPORT
void sb_config_set_vpin_table_mappings(sb_config_t config, bool enabled);

/**
 * @brief Set scheduling priority for SDK-owned background threads (worker and C API queue).
 *
 * On Linux this is the value passed to setpriority(2) for each of those threads (higher means
 * lower CPU priority relative to the process baseline), and a non-zero value additionally puts
 * those threads on the SCHED_BATCH policy so the scheduler stops treating them as interactive.
 * The default is 0, which leaves thread scheduling unchanged (legacy behavior). Set a positive
 * value (for example 10) to deprioritize SDK work versus latency-sensitive threads such as audio
 * callbacks or a tight game loop on a single-core board.
 *
 * On macOS, any non-zero value requests QOS_CLASS_BACKGROUND for those threads; 0 leaves them
 * unchanged.
 *
 * @param config The configuration handle.
 * @param priority Nice value on Linux; 0 disables adjustment. Must be set before @ref
 * sb_create_game_state.
 */
SCORBIT_SDK_EXPORT
void sb_config_set_threads_priority(sb_config_t config, int priority);

/**
 * @brief Set a writable directory the SDK may keep persistent data in.
 *
 * The SDK stores its achievements cache there — the last achievement definitions with their
 * validator — so that a machine booting offline still evaluates achievements, and a reboot
 * revalidates the definitions instead of downloading them again.
 *
 * The directory should survive reboots. When it is not set, a directory under the system
 * temporary directory is used, which works but may be cleared on reboot.
 *
 * @param config The configuration handle.
 * @param path The directory; it is created if it does not exist. Must be set before @ref
 * sb_create_game_state.
 */
SCORBIT_SDK_EXPORT
void sb_config_set_data_dir(sb_config_t config, const char *path);

/**
 * @brief Choose the artwork handed over with @ref SB_EVT_ACHIEVEMENT_UNLOCKED.
 *
 * The SDK downloads that artwork and hands it over with the unlock; see
 * @ref sb_achievement_artwork_t for when each kind is downloaded. Nothing is downloaded with the
 * default, @ref SB_ACHIEVEMENT_ARTWORK_NONE.
 *
 * @param config The configuration handle.
 * @param artwork The kind of artwork. Must be set before @ref sb_create_game_state.
 */
SCORBIT_SDK_EXPORT
void sb_config_set_achievement_artwork(sb_config_t config, sb_achievement_artwork_t artwork);

/**
 * @brief Choose when @ref SB_EVT_ACHIEVEMENT_UNLOCKED is raised for an achievement the machine
 *        decided: once Scorbit grants it (the default), or at once.
 *
 * See @ref sb_achievement_presentation_t.
 *
 * @param config The configuration handle.
 * @param presentation The mode. Must be set before @ref sb_create_game_state.
 */
SCORBIT_SDK_EXPORT
void sb_config_set_achievement_presentation(sb_config_t config,
                                            sb_achievement_presentation_t presentation);

/**
 * @brief Set how many threads the SDK uses for blocking work.
 *
 * These threads run the work that waits: HTTP requests, cryptography, firmware downloads and
 * archive extraction. They do not run timers or the realtime connection, which have their own
 * threads and are unaffected by this setting.
 *
 * Optional, defaults to 4. Values outside 1-8 are clamped. On a single-core board 2 is a better
 * choice: it keeps one request able to make progress while another waits, without several threads
 * competing with the host application for the only CPU.
 *
 * @param config The configuration handle.
 * @param count Number of threads, clamped to 1-8. Must be set before @ref sb_create_game_state.
 */
SCORBIT_SDK_EXPORT
void sb_config_set_worker_thread_count(sb_config_t config, int count);

/**
 * @brief Set score features.
 *
 * Score features help identify what triggered a score increase (e.g., ramp, spinner, target).
 *
 * @param config The configuration handle.
 * @param features An array of feature strings. Can be NULL if no features are provided.
 * @param count The number of feature strings in the array.
 * @param version The version number for the score features. Set to 1 initially,
 *                increment when new features are added in future releases.
 */
SCORBIT_SDK_EXPORT
void sb_config_set_score_features(sb_config_t config, const char **features, size_t count,
                                  int version);

// ------------------------------------------------------------------------------------------------
// Authentication configuration - one of these must be set before creating game state
// ------------------------------------------------------------------------------------------------

/**
 * @brief Set the encrypted key for authentication.
 *
 * Use this for machines that do not have TPM. The encrypted key is generated using
 * the encrypt_tool provided with the SDK.
 *
 * @note Either this or @ref sb_config_set_signer must be called before creating the game state.
 *
 * @param config The configuration handle.
 * @param encrypted_key The encrypted private key string.
 */
SCORBIT_SDK_EXPORT
void sb_config_set_encrypted_key(sb_config_t config, const char *encrypted_key);

/**
 * @brief Set the signer callback for TPM-based authentication.
 *
 * Use this for machines that have TPM for signing.
 *
 * @note Either this or @ref sb_config_set_encrypted_key must be called before creating
 * the game state.
 *
 * @param config The configuration handle.
 * @param signer The callback function to sign digests.
 * @param user_data User data passed to the signer callback.
 */
SCORBIT_SDK_EXPORT
void sb_config_set_signer(sb_config_t config, sb_signer_callback_t signer, void *user_data);

// ------------------------------------------------------------------------------------------------
// Internal use only - for scorbitd
// ------------------------------------------------------------------------------------------------

SCORBIT_SDK_EXPORT
void sb_config_set_scorbitd_version(sb_config_t config, const char *version);

SCORBIT_SDK_EXPORT
void sb_config_set_scorbitd_platform_id(sb_config_t config, const char *platform_id);

/**
 * The game's firmware, sent with the Scorbitron object. NULL or "" leaves a field out.
 *
 * @param firmware_id The firmware ID, 8 lowercase hex digits.
 * @param version The firmware's own version string, where the game reports one.
 * @param serial The machine serial.
 */
SCORBIT_SDK_EXPORT
void sb_config_set_game_firmware(sb_config_t config, const char *firmware_id, const char *version,
                                 const char *serial);

/**
 * The game firmware ID the installed Spike communication firmware was built for, sent with the
 * Scorbitron object. NULL or "" leaves it out.
 */
SCORBIT_SDK_EXPORT
void sb_config_set_pbspkcomm_firmware_id(sb_config_t config, const char *firmware_id);

/**
 * The host's own build, sent with the Scorbitron object as scorbitd_commit and scorbitd_dirty.
 * Not calling it reports neither, which the API reads as unknown.
 *
 * @param commit The host's 40-hex-digit source commit. NULL, "" or a malformed value leaves
 * scorbitd_commit out.
 * @param dirty Whether the host was built with uncommitted changes.
 */
SCORBIT_SDK_EXPORT
void sb_config_set_scorbitd_build(sb_config_t config, const char *commit, bool dirty);

/**
 * Whether the SDK answers LAN discovery requests (UDP port 37020) while it manages a tap pad.
 * On by default. A host that doesn't need to be found on the local network can turn it off, so
 * the SDK never listens on that port. Tap pad handling is the same either way.
 *
 * @param enabled false to leave the discovery responder off.
 */
SCORBIT_SDK_EXPORT
void sb_config_set_lan_discovery(sb_config_t config, bool enabled);

/**
 * A probe's installed firmware at startup, sent with the Scorbitron object. A probe never set is
 * not reported. Use @ref sb_set_probe_firmware for a change after the game state exists.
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
void sb_config_set_probe_firmware(sb_config_t config, const char *probe, bool present,
                                  uint64_t timestamp_utc, uint32_t uid, uint8_t boot_reason,
                                  uint32_t watchdog_count);

/**
 * Internal use. A probe the host flashes itself when the backend requests a probe firmware flash:
 * call once per probe, before the game state is created. Such requests then raise
 * @ref SB_EVT_PROBE_FLASH_REQUESTED; a probe never added is refused as unsupported.
 *
 * @param probe "cpu", "dmd" or "link"; anything else is ignored.
 */
SCORBIT_SDK_EXPORT
void sb_config_add_probe_flash_probe(sb_config_t config, const char *probe);

/**
 * Internal use. Deprecated: has no effect. The SDK flashes the NFC pad itself on every host,
 * from its own idle check to the result, wherever its process can open the pad; NFC requests
 * never reach the host. Kept so existing callers still build and link.
 */
SCORBIT_SDK_EXPORT
void sb_config_set_probe_flash_nfc_trigger(sb_config_t config, bool triggers);

/**
 * Internal use. A Prepare step the host performs itself: call once per step, before the game
 * state is created. The SDK reports the steps to the backend and, when at least one is declared,
 * looks for a pending Prepare run, raising @ref SB_EVT_PREPARE_RUN_REQUESTED.
 *
 * @param name The step name, e.g. "device_assess"; an empty name is ignored, a repeat counted once.
 */
SCORBIT_SDK_EXPORT
void sb_config_add_prepare_step(sb_config_t config, const char *name);

/**
 * Internal use. A release track component the host installs itself, named by its key in the
 * release track: call once per key, before the game state is created. After every read of the
 * release track the SDK raises @ref SB_EVT_RELEASE_COMPONENT for each declared key, with that
 * key's object as the server sent it. The SDK never installs a declared component.
 *
 * @param key The release track key; an empty key is ignored, a repeat counted once. "sdk" and
 * "scorbitd" are reserved, since the SDK updates those itself: they are ignored, with a warning.
 */
SCORBIT_SDK_EXPORT
void sb_config_add_release_component(sb_config_t config, const char *key);

SCORBIT_SDK_EXPORT
void sb_config_set_machine_title(sb_config_t config, const char *title);

SCORBIT_SDK_EXPORT
void sb_config_set_extra_fingerprint(sb_config_t config, const char *extra);

// ------------------------------------------------------------------------------------------------
// Event callback configuration
// ------------------------------------------------------------------------------------------------

/**
 * @brief Set the event callback for handling incoming events.
 *
 * Events include game start requests, credit addition requests, and other
 * notifications from the Scorbit backend.
 *
 * @param config The configuration handle.
 * @param callback The callback function to handle events. If NULL, events are ignored.
 * @param user_data Optional user data passed to the callback.
 */
SCORBIT_SDK_EXPORT
void sb_config_set_event_callback(sb_config_t config, sb_event_callback_t callback,
                                  void *user_data);

// ------------------------------------------------------------------------------------------------
// Key persistence callbacks
// ------------------------------------------------------------------------------------------------

/**
 * @brief Set the callback for saving a key to persistent storage.
 *
 * The SDK will call this callback when it needs to persist a key. The implementation
 * should save the key to a secure persistent storage location.
 *
 * @param config The configuration handle.
 * @param callback The callback function to save the key. If NULL, key saving is disabled.
 * @param user_data Optional user data passed to the callback.
 */
SCORBIT_SDK_EXPORT
void sb_config_set_save_key_callback(sb_config_t config, sb_save_key_callback_t callback,
                                     void *user_data);

/**
 * @brief Set the callback for loading a key from persistent storage.
 *
 * The SDK will call this callback when it needs to load a previously saved key.
 * The implementation should read the key from persistent storage and copy it to the buffer.
 * If loaded successfully, the function should return the length of the key.
 * If no key is stored, it should return 0. If the buffer is too small, it should return -1.
 *
 * @param config The configuration handle.
 * @param callback The callback function to load the key. If NULL, key loading is disabled.
 * @param user_data Optional user data passed to the callback.
 */
SCORBIT_SDK_EXPORT
void sb_config_set_load_key_callback(sb_config_t config, sb_load_key_callback_t callback,
                                     void *user_data);

#ifdef __cplusplus
}
#endif

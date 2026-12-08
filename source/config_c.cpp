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

#include "device_info.h"
#include "identifiers.h"
#include <logger/logger.h>
#include <algorithm>
#include <new>
#include <string_view>
#include <vector>

sb_config_t sb_config_create(void)
{
    return new (std::nothrow) sb_config_s();
}

void sb_config_destroy(sb_config_t config)
{
    delete config;
}

void sb_config_set_provider(sb_config_t config, const char *provider)
{
    if (config && provider) {
        config->provider = provider;
    }
}

void sb_config_set_machine_id(sb_config_t config, int32_t machine_id)
{
    if (config) {
        config->machineId = machine_id;
    }
}

void sb_config_set_game_code_version(sb_config_t config, const char *version)
{
    if (config && version) {
        config->gameCodeVersion = version;
    }
}

void sb_config_set_hostname(sb_config_t config, const char *hostname)
{
    if (config) {
        config->hostname = hostname ? hostname : std::string {};
    }
}

void sb_config_set_cf_hostname(sb_config_t config, const char *cf_hostname)
{
    if (config) {
        config->cfHostname = cf_hostname ? cf_hostname : std::string {};
    }
}

void sb_config_set_heartbeat_host(sb_config_t config, const char *heartbeat_host)
{
    if (config) {
        config->heartbeatHost = heartbeat_host ? heartbeat_host : std::string {};
    }
}

void sb_config_set_heartbeat_port(sb_config_t config, uint16_t heartbeat_port)
{
    if (config) {
        config->heartbeatPort = heartbeat_port;
    }
}

void sb_config_set_uuid(sb_config_t config, const char *uuid)
{
    if (config) {
        config->uuid = uuid ? uuid : std::string {};
    }
}

void sb_config_set_serial_number(sb_config_t config, uint64_t serial_number)
{
    if (config) {
        config->serialNumber = serial_number;
    }
}

void sb_config_set_auto_download_player_pics(sb_config_t config, bool enable)
{
    if (config) {
        config->autoDownloadPlayerPics = enable;
    }
}

void sb_config_set_vpin_table_mappings(sb_config_t config, bool enabled)
{
    if (config) {
        config->vpinTableMappings = enabled;
    }
}

void sb_config_set_threads_priority(sb_config_t config, int priority)
{
    if (config) {
        config->threadsNice = priority;
    }
}

void sb_config_set_data_dir(sb_config_t config, const char *path)
{
    if (config) {
        config->dataDir = path ? path : "";
    }
}

void sb_config_set_achievement_artwork(sb_config_t config, sb_achievement_artwork_t artwork)
{
    if (config) {
        config->achievementArtwork = artwork;
    }
}

void sb_config_set_achievement_presentation(sb_config_t config,
                                            sb_achievement_presentation_t presentation)
{
    if (config) {
        config->achievementPresentation = presentation;
    }
}

void sb_config_set_worker_thread_count(sb_config_t config, int count)
{
    if (config) {
        config->workerThreadCount = std::clamp(count, scorbit::DeviceInfo::MIN_WORKER_THREADS,
                                               scorbit::DeviceInfo::MAX_WORKER_THREADS);
    }
}

void sb_config_set_score_features(sb_config_t config, const char **features, size_t count,
                                  int version)
{
    if (config) {
        config->scoreFeatures.clear();
        if (features && count > 0) {
            config->scoreFeatures.reserve(count);
            for (size_t i = 0; i < count; ++i) {
                config->scoreFeatures.emplace_back(features[i] ? features[i] : std::string {});
            }
        }
        config->scoreFeaturesVersion = version;
    }
}

void sb_config_set_encrypted_key(sb_config_t config, const char *encrypted_key)
{
    if (config) {
        config->encryptedKey = encrypted_key ? encrypted_key : std::string {};
        // Clear signer if encrypted key is set (mutually exclusive)
        if (!config->encryptedKey.empty()) {
            config->signerCallback = nullptr;
            config->signerUserData = nullptr;
        }
    }
}

void sb_config_set_signer(sb_config_t config, sb_signer_callback_t signer, void *user_data)
{
    if (config) {
        config->signerCallback = signer;
        config->signerUserData = user_data;
        // Clear encrypted key if signer is set (mutually exclusive)
        if (signer != nullptr) {
            config->encryptedKey.clear();
        }
    }
}

void sb_config_set_scorbitd_version(sb_config_t config, const char *version)
{
    if (config) {
        config->scorbitdVersion = version ? version : std::string {};
    }
}

void sb_config_set_scorbitd_platform_id(sb_config_t config, const char *platform_id)
{
    if (config) {
        config->scorbitdPlatformId = platform_id ? platform_id : std::string {};
    }
}

void sb_config_set_game_firmware(sb_config_t config, const char *firmware_id, const char *version,
                                 const char *serial)
{
    if (config) {
        config->gameFirmwareId = firmware_id ? firmware_id : std::string {};
        config->gameFirmwareVersion = version ? version : std::string {};
        config->gameSerial = serial ? serial : std::string {};
    }
}

void sb_config_set_pbspkcomm_firmware_id(sb_config_t config, const char *firmware_id)
{
    if (config) {
        config->pbspkcommFirmwareId = firmware_id ? firmware_id : std::string {};
    }
}

void sb_config_set_scorbitd_build(sb_config_t config, const char *commit, bool dirty)
{
    if (config) {
        config->scorbitdCommit = commit ? commit : std::string {};
        config->scorbitdDirty = dirty;
    }
}

void sb_config_set_lan_discovery(sb_config_t config, bool enabled)
{
    if (config) {
        config->lanDiscovery = enabled;
    }
}

void sb_config_set_probe_firmware(sb_config_t config, const char *probe, bool present,
                                  uint64_t timestamp_utc, uint32_t uid, uint8_t boot_reason,
                                  uint32_t watchdog_count)
{
    if (config && probe && scorbit::isHostReportedProbe(probe)) {
        config->probeFirmware[probe] = present ? std::optional {scorbit::ProbeFirmware {
                                               timestamp_utc, uid, boot_reason, watchdog_count}}
                                               : std::nullopt;
    }
}

void sb_config_add_probe_flash_probe(sb_config_t config, const char *probe)
{
    if (config && probe && scorbit::isHostFlashedProbe(probe)) {
        config->probeFlashProbes.insert(probe);
    }
}

void sb_config_set_probe_flash_nfc_trigger(sb_config_t config, bool triggers)
{
    if (config) {
        config->probeFlashNfcTrigger = triggers;
    }
}

void sb_config_add_prepare_step(sb_config_t config, const char *name)
{
    if (!config || !name || !*name) {
        return;
    }
    // Kept in declaration order: the backend reads the list as given
    if (std::ranges::find(config->prepareSteps, name) == config->prepareSteps.end()) {
        config->prepareSteps.emplace_back(name);
    }
}

void sb_config_add_release_component(sb_config_t config, const char *key)
{
    if (!config || !key || !*key) {
        return;
    }
    // The SDK's own updater installs these; a host declaring one would never own it
    if (const std::string_view k {key};
        k == scorbit::detail::JKEY_TRACK_SDK || k == scorbit::detail::JKEY_TRACK_SCORBITD) {
        WRN("sb_config_add_release_component: \"{}\" is updated by the SDK itself; ignored", k);
        return;
    }
    if (std::ranges::find(config->releaseComponents, key) == config->releaseComponents.end()) {
        config->releaseComponents.emplace_back(key);
    }
}

void sb_config_set_machine_title(sb_config_t config, const char *title)
{
    if (config) {
        config->machineTitle = title ? title : std::string {};
    }
}

void sb_config_set_extra_fingerprint(sb_config_t config, const char *extra)
{
    if (config) {
        config->extraFingerprint = extra ? extra : std::string {};
    }
}

void sb_config_set_event_callback(sb_config_t config, sb_event_callback_t callback, void *user_data)
{
    using scorbit::detail::EventBase;

    if (config) {
        config->m_eventCallback = [callback, user_data](const EventBase &event) {
            if (callback) {
                callback(static_cast<const sb_event_t *>(&event), user_data);
            }
        };
    }
}

void sb_config_set_save_key_callback(sb_config_t config, sb_save_key_callback_t callback,
                                     void *user_data)
{
    if (config) {
        config->saveKeyCallback = [callback, user_data](const std::string &key) {
            if (callback) {
                callback(key.c_str(), user_data);
            }
        };
    }
}

void sb_config_set_load_key_callback(sb_config_t config, sb_load_key_callback_t callback,
                                     void *user_data)
{
    if (config) {
        config->loadKeyCallback = [callback, user_data]() -> std::string {
            if (callback) {
                // Start with a reasonable buffer size
                std::vector<char> buffer(1024);
                int result = callback(buffer.data(), buffer.size(), user_data);

                if (result == -1) {
                    // Buffer too small, try larger buffer (up to reasonable limit)
                    buffer.resize(16 * 1024);
                    result = callback(buffer.data(), buffer.size(), user_data);
                }

                if (result > 0 && static_cast<size_t>(result) < buffer.size()) {
                    return std::string(buffer.data(), result);
                }
            }
            return std::string {};
        };
    }
}

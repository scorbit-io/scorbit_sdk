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

#include <scorbit_sdk/log_c.h>
#include <scorbit_sdk/scorbit_sdk_c.h> // every public C header must compile as C

#include <munit.h>
#include <stdio.h>

typedef struct {
    sb_log_level_t level;
    int line;
    char message[1000];
    char file[1000];
} UserData;

void logCallback(const char *message, sb_log_level_t level, const char *file, int line,
                 int64_t timestamp, void *userData)
{
    UserData *data = (UserData *)userData;
    data->level = level;
    data->line = line;
    (void)timestamp;
    snprintf(data->message, sizeof(data->message), "%s", message);
    snprintf(data->file, sizeof(data->file), "%s", file);
}

static MunitResult test_sb_add_logger_callback(const MunitParameter params[], void *user_data)
{
    (void)params;
    (void)user_data;

    UserData data;
    sb_add_logger_callback(logCallback, &data, 512);
    sb_reset_logger();

    return MUNIT_OK;
}

static MunitResult test_sb_logger_callbacks_supported(const MunitParameter params[], void *user_data)
{
    (void)params;
    (void)user_data;

#ifdef SCORBIT_LOGGER_SPDLOG
    munit_assert(!sb_logger_callbacks_supported());
#else
    munit_assert(sb_logger_callbacks_supported());
#endif
    return MUNIT_OK;
}

static MunitResult test_achievement_event_helpers_reject_null(const MunitParameter params[],
                                                              void *user_data)
{
    (void)params;
    (void)user_data;

    const char *key = NULL;
    sb_player_t player = 0;
    const uint8_t *data = NULL;
    size_t size = 0;
    munit_assert(!sb_event_achievement_unlocked(NULL, &key, &player));
    munit_assert(!sb_event_achievement_name(NULL, &key));
    munit_assert(!sb_event_achievement_description(NULL, &key));
    munit_assert(!sb_event_achievement_artwork(NULL, &data, &size));
    return MUNIT_OK;
}

static MunitResult test_live_dmd_c_surface(const MunitParameter params[], void *user_data)
{
    (void)params;
    (void)user_data;

    const char *channel = NULL;
    int64_t until = 0;
    munit_assert(!sb_event_live_dmd_requested(NULL, &channel, &until));

    // Appended after the last event, and the publish results keep their values.
    munit_assert_int(SB_EVT_LIVE_DMD_REQUESTED, ==, SB_EVT_PROBE_FLASH_REQUESTED + 1);
    munit_assert_int(SB_EVT_PREPARE_RUN_REQUESTED, ==, SB_EVT_SESSION_PLAYERS_CHANGED + 1);
    munit_assert_int(SB_RECHECK_UP_TO_DATE, ==, 0);
    munit_assert_int(SB_RECHECK_FAILED, ==, 2);
    sb_recheck_callback_t recheck = NULL;
    (void)recheck;
    (void)&sb_recheck_release_track;
    (void)&sb_submit_prepare_step;
    (void)&sb_config_add_prepare_step;
    munit_assert(!sb_event_prepare_run_requested(NULL, NULL, NULL));
    munit_assert_int(SB_EVT_RELEASE_COMPONENT, ==, SB_EVT_PREPARE_RUN_REQUESTED + 1);
    (void)&sb_config_add_release_component;
    munit_assert(!sb_event_release_component(NULL, NULL, NULL));
    // Appended to the OEM events, before the internal ones that start at 1000.
    munit_assert_int(SB_EVT_CHALLENGE_REVEAL_RECEIVED, ==, SB_EVT_COMPETITION_GOAL_RECEIVED + 1);
    munit_assert_int(SB_EVT_NONE, ==, 1000);
    munit_assert(!sb_event_challenge_reveal(NULL, NULL, NULL));
    // Internal events are appended after the last one, so existing values don't move.
    munit_assert_int(SB_EVT_SUPPORT_LOGGING_CHANGED, ==, SB_EVT_RELEASE_COMPONENT + 1);
    munit_assert(!sb_event_support_logging(NULL, NULL, NULL));
    munit_assert(!sb_request_diagnostics_upload(NULL));
    munit_assert_int(SB_PUBLISH_OK, ==, 0);
    munit_assert_int(SB_PUBLISH_REFUSED, ==, 4);
    munit_assert_int(SB_PUBLISH_MAX_BYTES, ==, 48 * 1024);
    sb_publish_callback_t callback = NULL;
    (void)callback;
    (void)&sb_publish;
    return MUNIT_OK;
}

// Test suite setup
static MunitTest tests[] = {
        {"/sb_add_logger_callback/add_callback", test_sb_add_logger_callback, NULL, NULL,
         MUNIT_TEST_OPTION_NONE, NULL},
        {"/sb_logger_callbacks_supported/matches_build", test_sb_logger_callbacks_supported, NULL,
         NULL, MUNIT_TEST_OPTION_NONE, NULL},
        {"/achievements/event_helpers_reject_null", test_achievement_event_helpers_reject_null,
         NULL, NULL, MUNIT_TEST_OPTION_NONE, NULL},
        {"/live_dmd/c_surface", test_live_dmd_c_surface, NULL, NULL, MUNIT_TEST_OPTION_NONE, NULL},
        {NULL, NULL, NULL, NULL, MUNIT_TEST_OPTION_NONE, NULL},
};

// =======================================================================================

// Test suite definition
static const MunitSuite test_suite = {"/scorbit_sdk_tests_c", tests, NULL, 1,
                                      MUNIT_SUITE_OPTION_NONE};

// Main function
int main(int argc, char *argv[])
{
    return munit_suite_main(&test_suite, "munit", argc, argv);
}

# Scorbit SDK
#
# (c) 2025 Spinner Systems, Inc. (DBA Scorbit), scorbit.io, All Rights Reserved
#
# MIT License
#
# The above copyright notice and this permission notice shall be included in
# all copies or substantial portions of the Software.

cmake_minimum_required(VERSION 3.28)

project(test_detail LANGUAGES CXX)

# ---- Options ----

option(ENABLE_TEST_COVERAGE "Enable test coverage" OFF)
option(TEST_INSTALLED_VERSION "Test the version found by find_package" OFF)

if(TEST_INSTALLED_VERSION)
    message(STATUS "Testing installed version, detail can't be tested")
    return()
endif()

# --- Import tools ----

include(../../cmake/tools.cmake)

# ---- Dependencies ----

include(${MY_CMAKE_DIR}/CPM.cmake)

# Catch2
CPMAddPackage(
    NAME Catch2
    GIT_TAG v3.8.1
    GITHUB_REPOSITORY catchorg/Catch2
    GIT_SHALLOW TRUE
    OPTIONS "CATCH_INSTALL_DOCS OFF" "CATCH_INSTALL_HELPERS OFF" "CATCH_INSTALL_TESTS OFF"
)

# Trompeloeil
CPMAddPackage(
    NAME trompeloeil
    GIT_TAG v49
    GIT_SHALLOW TRUE
    GITHUB_REPOSITORY rollbear/trompeloeil
    OPTIONS "TROMPELOEIL_INSTALL_DOCS OFF"
)


# Boost -----------

set(BOOST_COMPILED_COMPONENTS filesystem thread url)
set(BOOST_HEADER_ONLY_COMPONENTS asio uuid flyweight dll signals2)
include(${MY_CMAKE_DIR}/lib_boost.cmake)

include(${MY_CMAKE_DIR}/lib_nlohmann_json.cmake)

include(${MY_CMAKE_DIR}/lib_concurrentqueue.cmake)

# scorbit_sdk
if(TEST_INSTALLED_VERSION)
    find_package(scorbit_sdk REQUIRED)
else()
    CPMAddPackage(NAME scorbit_sdk SOURCE_DIR ${CMAKE_CURRENT_LIST_DIR}/../..)
endif()

# AFTER scorbit_sdk, deliberately. This module resolves the zlib libarchive
# needs for gzip, and the only zlib available on a host without a system one is
# the zlib-ng cpr fetches -- which does not exist until the SDK above has been
# configured. Included before it, the module has nothing to resolve and stops
# the build, which is exactly what it did on Windows once it started refusing
# to produce a libarchive with no gzip support.
include(${MY_CMAKE_DIR}/lib_libarchive.cmake)

find_package(OpenSSL REQUIRED)

include(${MY_CMAKE_DIR}/lib_centrifugo-cpp.cmake)

# ---- Create binary ----

add_executable(${PROJECT_NAME})

target_sources(
    test_detail
    PRIVATE
        ../../include/scorbit_sdk/log.h
        ../../include/scorbit_sdk/log_c.h
        ../../source/log_c.cpp
        ../../source/player_state.h
        ../../source/player_state.cpp
        ../../include/scorbit_sdk/game_state.h
        ../../include/scorbit_sdk/leaderboard.h
        ../../include/scorbit_sdk/leaderboard_c.h
        ../../source/game_state_impl.h
        ../../source/game_state_impl.cpp
        ../../source/leaderboard_internal.h
        ../../source/leaderboard_c.cpp
        ../../include/scorbit_sdk/table_mappings_c.h
        ../../source/table_mappings_internal.h
        ../../source/table_mappings.cpp
        source/test_table_mappings.cpp
        ../../source/live_dmd.h
        source/test_live_dmd.cpp
        source/test_leaderboard.cpp
        source/test_player_state.cpp
        ../../source/modes.h
        ../../source/modes.cpp
        ../../source/event_ops.h
        ../../source/event_ops.cpp
        ../../source/achievements/definition.h
        ../../source/achievements/definition.cpp
        ../../source/achievements/definition_check.h
        ../../source/achievements/definition_check.cpp
        ../../source/achievements/progress.h
        ../../source/achievements/json_codec.h
        ../../source/achievements/json_codec.cpp
        ../../source/achievements/timeline_row.h
        ../../source/achievements/time_interval.h
        ../../source/achievements/local_time.h
        ../../source/achievements/local_time.cpp
        ../../source/achievements/calendar_condition.h
        ../../source/achievements/calendar_condition.cpp
        ../../source/achievements/calendar.h
        ../../source/achievements/calendar.cpp
        ../../source/achievements/player_facts.h
        ../../source/achievements/player_facts.cpp
        ../../source/achievements/rule_evaluator.h
        ../../source/achievements/rule_evaluator.cpp
        ../../source/achievements/player_tracker.h
        ../../source/achievements/player_tracker.cpp
        ../../source/achievements/report.h
        ../../source/achievements/report_outbox.h
        ../../source/achievements/report_outbox.cpp
        ../../source/achievements/unlock_proximity.h
        ../../source/achievements/unlock_proximity.cpp
        ../../source/achievements/unlock_presenter.h
        ../../source/achievements/unlock_presenter.cpp
        ../../source/achievements/achievement_storage.h
        ../../source/achievements/achievement_storage.cpp
        ../../source/achievements/artwork_store.h
        ../../source/achievements/artwork_store.cpp
        ../../source/achievements/achievement_service.h
        ../../source/achievements/achievement_service.cpp
        ../../source/competitions/messages.h
        ../../source/competitions/messages.cpp
        ../../source/competitions/message_outbox.h
        ../../source/competitions/message_outbox.cpp
        ../../source/competitions/competition_service.h
        ../../source/competitions/competition_service.cpp
        source/test_competitions.cpp
        ../../source/competitions/turn_timer.h
        ../../source/competitions/turn_timer.cpp
        ../../source/utils/elapsed_clock.h
        ../../source/utils/elapsed_clock.cpp
        source/test_turn_timer.cpp
        source/test_achievement_proximity.cpp
        source/test_achievement_tracker.cpp
        source/test_achievement_reporting.cpp
        source/test_game_state_achievements.cpp
        source/achievement_test_support.h
        source/test_achievement_evaluator.cpp
        source/test_achievement_activation.cpp
        source/test_achievement_facts.cpp
        source/test_achievement_local_time.cpp
        source/test_achievement_calendar.cpp
        source/test_achievement_definitions.cpp
        source/test_modes.cpp
        source/test_game_state.cpp
        source/test_probes_manager.cpp
        source/test_nfc_usb_port.cpp
        source/test_nfc_usb_reset.cpp
        ../../source/game_data.h
        source/trompeloeil_printer.h
        ../../source/updater.h
        ../../source/updater.cpp
        ../../source/utils/archiver.h
        ../../source/utils/archiver.cpp
        ../../source/utils/binary_installer.h
        ../../source/utils/binary_installer.cpp
        ../../source/utils/app_bundle.h
        ../../source/utils/app_bundle.cpp
        ../../source/self_update_c.cpp
        source/test_app_bundle.cpp
        ../../source/net.h
        ../../source/net.cpp
        source/test_net.cpp
        source/test_net_auth_retry.cpp
        source/test_net_connectivity.cpp
        source/test_net_sessions.cpp
        ../../source/net_util.h
        ../../source/net_util.cpp
        source/test_net_util.cpp
        ../../source/nfc_flash.h
        ../../source/nfc_flash.cpp
        ../../source/nfc_flash_pad.h
        ../../source/nfc_flash_pad.cpp
        source/test_nfc_flash.cpp
        ../../source/config_c.cpp
        source/test_game_firmware.cpp
        source/test_boot_id.cpp
        source/test_probe_firmware.cpp
        source/test_build_identity.cpp
        source/test_probe_flash.cpp
        source/test_prepare_run.cpp
        source/test_release_component.cpp
        ../../source/http_session_pool.h
        ../../source/http_session_pool.cpp
        source/test_http_session_pool.cpp
        ../../source/identifiers.h
        source/test_identifiers.cpp
        source/test_table_signature.cpp
        source/test_vpx_reader.cpp
        source/test_vpx_reader_layout.cpp
        ../../source/worker.cpp
        ../../source/worker.h
        ../../source/serial_task_queue.h
        source/test_serial_task_queue.cpp
        ../../source/utils/thread_priority.h
        ../../source/utils/thread_priority.cpp
        source/test_worker.cpp
        ../../source/heartbeat.h
        ../../source/heartbeat.cpp
        source/test_heartbeat.cpp
        ../../source/utils/mac_address.h
        ../../source/utils/mac_address.cpp
        source/test_mac_address.cpp
        source/test_lan_ip.cpp
        source/test_wifi_diagnostics.cpp
        ../../source/utils/machine_fingerprint.h
        ../../source/utils/machine_fingerprint.cpp
        source/test_machine_fingerprint.cpp
        ../../source/utils/decrypt.h
        ../../source/utils/decrypt.cpp
        source/test_decrypt.cpp
        ../../source/utils/date_time_parser.h
        ../../source/utils/date_time_parser.cpp
        source/test_date_time_parser.cpp
        ../../source/utils/jwt_parser.h
        ../../source/utils/jwt_parser.cpp
        source/test_jwt_parser.cpp
        source/test_first_connect_recover.cpp
        source/platform_id.h
        source/test_updater.cpp
        source/test_logger.cpp
        source/test_log_redact.cpp
        ../../source/player_profiles_manager.h
        ../../source/player_profiles_manager.cpp
        source/test_player_profiles_manager.cpp
        ../../libs/utils/source/fs_mount_holders.h
        ../../libs/utils/source/fs_mount_holders.cpp
        source/test_fs_mount_holders.cpp
        ../../source/session_players.h
        ../../source/session_players.cpp
        source/test_session_players.cpp
        source/test_challenge_reveal.cpp
        source/test_support_logging.cpp
        ../../source/utils/lru_cache.hpp
        source/test_lru_cache.cpp
        ../../source/safe_multipart.h
        source/test_safe_multipart.cpp
        source/test_archiver.cpp
        source/executable_bytes.h
        source/test_binary_installer.cpp
        ../../source/event_queue.h
        ../../source/event_classes.h
        source/test_event_queue.cpp
        ../../source/event_manager.h
        ../../source/event_helpers_c.cpp
        source/test_event_manager.cpp
        ../../source/updater.h
        ../../source/updater.cpp
        # Provisioning
        ../../source/key_resolver.h
        ../../source/soft_key_resolver.h
        ../../source/soft_key_resolver.cpp
        ../../source/provisioning_client.h
        ../../source/provisioning_client.cpp
        ../../source/nfc_tpm_key_resolver.h
        ../../source/nfc_tpm_key_resolver.cpp
        source/test_soft_key_resolver.cpp
        source/test_provider_class.cpp
        source/test_nfc_tpm_key_resolver.cpp
        source/test_hardware_key_marker.cpp
        source/test_list_usb_devices.cpp
        source/test_nfc_usb_namespace.cpp
        source/test_picoboot.cpp
        ../../libs/tpm/source/atca_retry.h
        source/test_atca_retry.cpp
        source/tappad_lock_test_path.h
        source/tappad_lock_test_path.cpp
        source/test_tappad_lock.cpp
        source/test_tappad_busy.cpp
        source/test_tappad_bounded_holds.cpp
        source/tappad_hw_present.cpp
        ../../libs/tpm/source/tpm_identity.h
        source/test_tpm_identity.cpp
        source/test_softwaretpm.cpp
)

target_link_libraries(
    ${PROJECT_NAME}
    PRIVATE
        ${BOOST_LIBS}
        Catch2::Catch2WithMain
        trompeloeil::trompeloeil
        fmt::fmt
        OpenSSL::Crypto
        cpr::cpr
        LibArchive::LibArchive
        centrifugo-cpp
        logger
        nfc
        tpm
        utils
        diagnostics
        $<BUILD_INTERFACE:scorbit::rc>
        nlohmann_json::nlohmann_json
        concurrentqueue
)
if(UNIX AND NOT APPLE)
    target_link_libraries(${PROJECT_NAME} PRIVATE dl)
endif()
if(APPLE)
    target_link_libraries(${PROJECT_NAME} PRIVATE "-framework Security" "-framework CoreFoundation")
endif()

# The table_signature headers are vendored as C++17; compile them as C++17 on their own so no
# later standard's features creep in. test_detail depends on it, so it builds with the tests.
add_library(table_signature_cxx17 OBJECT source/table_signature_cxx17.cpp)
set_target_properties(table_signature_cxx17 PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
target_include_directories(table_signature_cxx17 PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../../libs/table_signature/include")
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang" OR CMAKE_CXX_COMPILER_ID MATCHES "GNU")
    target_compile_options(table_signature_cxx17 PRIVATE -Wall -Wpedantic -Wextra -Werror)
endif()
add_dependencies(${PROJECT_NAME} table_signature_cxx17)

target_compile_definitions(${PROJECT_NAME} PRIVATE TABLE_SIGNATURE_VECTORS="${CMAKE_CURRENT_SOURCE_DIR}/../../libs/table_signature/vectors.json")
target_compile_definitions(
    ${PROJECT_NAME}
    PRIVATE TABLE_SIGNATURE_VPX_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/../../libs/table_signature"
)

target_include_directories(
    ${PROJECT_NAME}
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/source"
        "${scorbit_sdk_SOURCE_DIR}/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../libs/table_signature/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../libs/table_signature/tools"
        "${scorbit_sdk_SOURCE_DIR}/source"
        "${scorbit_sdk_SOURCE_DIR}/libs/tpm/source"
        "${scorbit_sdk_SOURCE_DIR}/3rd/obfuscate"
        "${scorbit_sdk_BINARY_DIR}/PackageProjectInclude"
        "${scorbit_sdk_BINARY_DIR}"
)

set_target_properties(${PROJECT_NAME} PROPERTIES CXX_STANDARD 20)

# enable compiler warnings
if(NOT TEST_INSTALLED_VERSION)
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang" OR CMAKE_CXX_COMPILER_ID MATCHES "GNU")
        target_compile_options(scorbit_sdk PUBLIC -Wall -Wpedantic -Wextra -Werror)
    elseif(MSVC)
        # target_compile_options(scorbit_sdk PUBLIC /W4 /WX)
    endif()
endif()

include(${MY_CMAKE_DIR}/encrypt.cmake)

# Pass compile definitions
target_compile_definitions(
    ${PROJECT_NAME}
    PRIVATE
        # We are building manually source files which will be statically built-in to test main
        SCORBIT_SDK_STATIC_DEFINE=1
        SCORBIT_SDK_ENCRYPT_SECRET="${SCORBIT_SDK_ENCRYPT_SECRET}"
)

if(WIN32)
    add_custom_command(
        TARGET ${PROJECT_NAME}
        POST_BUILD
        COMMAND
            ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:scorbit_sdk>
            $<TARGET_FILE_DIR:${PROJECT_NAME}>
    )
endif()

# ---- Add Tests ----

enable_testing()

# Note: Catch2, doctest and similar testing frameworks can automatically configure CMake tests. For other
# testing frameworks add the tests target instead: add_test(NAME ${PROJECT_NAME} COMMAND
# ${PROJECT_NAME})

# include(${doctest_SOURCE_DIR}/scripts/cmake/doctest.cmake)
# doctest_discover_tests(${PROJECT_NAME})

include(CTest)
include(${Catch2_SOURCE_DIR}/extras/Catch.cmake)
catch_discover_tests(${PROJECT_NAME})

# ---- code coverage ----

if(ENABLE_TEST_COVERAGE)
    target_compile_options(scorbit_sdk PUBLIC -O0 -g -fprofile-arcs -ftest-coverage)
    target_link_options(scorbit_sdk PUBLIC -fprofile-arcs -ftest-coverage)
    target_compile_options(${PROJECT_NAME} PUBLIC -O0 -g -fprofile-arcs -ftest-coverage)
    target_link_options(${PROJECT_NAME} PUBLIC -fprofile-arcs -ftest-coverage)
endif()

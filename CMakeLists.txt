cmake_minimum_required(VERSION 3.28)

# Read version from VERSION file
if(NOT DEFINED SCORBIT_SDK_VERSION)
    set_property(
        DIRECTORY
        APPEND
        PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION"
    )
    file(READ "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" SCORBIT_SDK_VERSION)
    string(STRIP "${SCORBIT_SDK_VERSION}" SCORBIT_SDK_VERSION)
endif()

# ---- Project ----

project(scorbit_sdk VERSION ${SCORBIT_SDK_VERSION} LANGUAGES CXX)

# ---- Source commit, reported to the API as sdk_commit ----
# First found wins: the -D option (a host pinning an archive passes it), the commit `git archive`
# writes into source/build_commit.txt (export-subst), then this checkout's HEAD. Anything else is
# left empty, and the SDK omits the field rather than guess.
set(SCORBIT_SDK_COMMIT "" CACHE STRING "The 40-hex commit the SDK is built from")
set(_SCORBIT_SDK_COMMIT "${SCORBIT_SDK_COMMIT}")
if(NOT _SCORBIT_SDK_COMMIT)
    file(READ "${CMAKE_CURRENT_SOURCE_DIR}/source/build_commit.txt" _SCORBIT_SDK_COMMIT)
    string(STRIP "${_SCORBIT_SDK_COMMIT}" _SCORBIT_SDK_COMMIT)
    if(NOT _SCORBIT_SDK_COMMIT MATCHES "^[0-9a-f]+$")
        set(_SCORBIT_SDK_COMMIT "")
    endif()
endif()
if(NOT _SCORBIT_SDK_COMMIT)
    find_package(Git QUIET)
    if(GIT_FOUND)
        # Only this repository's own HEAD: a copy vendored inside another repo must not report its
        # host's commit.
        execute_process(
            COMMAND "${GIT_EXECUTABLE}" rev-parse --show-toplevel HEAD
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
            OUTPUT_VARIABLE _SCORBIT_SDK_GIT
            RESULT_VARIABLE _SCORBIT_SDK_GIT_RESULT
            OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET
        )
        if(_SCORBIT_SDK_GIT_RESULT EQUAL 0)
            string(REPLACE "\n" ";" _SCORBIT_SDK_GIT "${_SCORBIT_SDK_GIT}")
            list(GET _SCORBIT_SDK_GIT 0 _SCORBIT_SDK_TOPLEVEL)
            list(GET _SCORBIT_SDK_GIT 1 _SCORBIT_SDK_HEAD)
            file(REAL_PATH "${_SCORBIT_SDK_TOPLEVEL}" _SCORBIT_SDK_TOPLEVEL)
            file(REAL_PATH "${CMAKE_CURRENT_SOURCE_DIR}" _SCORBIT_SDK_SOURCE)
            if(_SCORBIT_SDK_TOPLEVEL STREQUAL _SCORBIT_SDK_SOURCE)
                set(_SCORBIT_SDK_COMMIT "${_SCORBIT_SDK_HEAD}")
                # Configure again when HEAD moves, so an incremental build never reports an older
                # commit: HEAD itself, the branch it names and packed-refs (worktree-aware paths)
                execute_process(
                    COMMAND "${GIT_EXECUTABLE}" symbolic-ref -q HEAD
                    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
                    OUTPUT_VARIABLE _SCORBIT_SDK_GIT_REF
                    OUTPUT_STRIP_TRAILING_WHITESPACE
                    ERROR_QUIET
                )
                foreach(_SCORBIT_SDK_GIT_NAME HEAD packed-refs ${_SCORBIT_SDK_GIT_REF})
                    execute_process(
                        COMMAND "${GIT_EXECUTABLE}" rev-parse --git-path ${_SCORBIT_SDK_GIT_NAME}
                        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
                        OUTPUT_VARIABLE _SCORBIT_SDK_GIT_PATH
                        OUTPUT_STRIP_TRAILING_WHITESPACE
                        ERROR_QUIET
                    )
                    get_filename_component(
                        _SCORBIT_SDK_GIT_PATH
                        "${_SCORBIT_SDK_GIT_PATH}"
                        ABSOLUTE
                        BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}"
                    )
                    # A branch kept only in packed-refs has no loose file until its next commit
                    # writes one: watch the nearest existing directory, which that creates in
                    while(
                        _SCORBIT_SDK_GIT_NAME STREQUAL _SCORBIT_SDK_GIT_REF
                        AND NOT EXISTS "${_SCORBIT_SDK_GIT_PATH}"
                    )
                        get_filename_component(
                            _SCORBIT_SDK_GIT_PARENT
                            "${_SCORBIT_SDK_GIT_PATH}"
                            DIRECTORY
                        )
                        if(_SCORBIT_SDK_GIT_PARENT STREQUAL _SCORBIT_SDK_GIT_PATH)
                            break()
                        endif()
                        set(_SCORBIT_SDK_GIT_PATH "${_SCORBIT_SDK_GIT_PARENT}")
                    endwhile()
                    if(EXISTS "${_SCORBIT_SDK_GIT_PATH}")
                        set_property(
                            DIRECTORY
                            APPEND
                            PROPERTY CMAKE_CONFIGURE_DEPENDS "${_SCORBIT_SDK_GIT_PATH}"
                        )
                    endif()
                endforeach()
            endif()
        endif()
    endif()
endif()
string(TOLOWER "${_SCORBIT_SDK_COMMIT}" _SCORBIT_SDK_COMMIT)
if(_SCORBIT_SDK_COMMIT AND NOT _SCORBIT_SDK_COMMIT MATCHES "^[0-9a-f]+$")
    message(WARNING "SCORBIT_SDK_COMMIT '${_SCORBIT_SDK_COMMIT}' is not hex; sdk_commit omitted")
    set(_SCORBIT_SDK_COMMIT "")
endif()
string(LENGTH "${_SCORBIT_SDK_COMMIT}" _SCORBIT_SDK_COMMIT_LENGTH)
if(_SCORBIT_SDK_COMMIT AND NOT _SCORBIT_SDK_COMMIT_LENGTH EQUAL 40)
    message(
        WARNING
        "SCORBIT_SDK_COMMIT '${_SCORBIT_SDK_COMMIT}' is not 40 hex digits; sdk_commit omitted"
    )
    set(_SCORBIT_SDK_COMMIT "")
endif()
message(STATUS "scorbit_sdk commit: ${_SCORBIT_SDK_COMMIT}")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# ---- CMake directory for libs ----
set(MY_CMAKE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/cmake)

include(${MY_CMAKE_DIR}/tools.cmake)
include(${MY_CMAKE_DIR}/ArchDetect.cmake)

# ---- Options ----

option(SCORBIT_SDK_PRODUCTION "Production build for distribution" OFF)
option(SCORBIT_SDK_SHARED "Build shared library" ON)

set(SCORBIT_LOGGER "callback" CACHE STRING "Logger backend to use (callback or spdlog)")
set_property(CACHE SCORBIT_LOGGER PROPERTY STRINGS callback spdlog)

set(SCORBIT_SDK_ABI "unknown" CACHE STRING "ABI tag for self update")

set(SCORBIT_SDK_INSTALL_PREFIX "/opt/scorbit")
set(SCORBIT_SDK_PLATFORM_ID "${TARGET_ARCH}_${SCORBIT_SDK_ABI}")

# ---- Include guards ----

if(PROJECT_SOURCE_DIR STREQUAL PROJECT_BINARY_DIR)
    message(
        FATAL_ERROR
        "In-source builds not allowed. Please make a new directory (called a build directory) and run CMake from there."
    )
endif()

if(SCORBIT_SDK_PRODUCTION AND SCORBIT_SDK_ABI STREQUAL "unknown")
    message(
        FATAL_ERROR
        "Production build requires SCORBIT_SDK_ABI to be set. Use -DSCORBIT_SDK_ABI=<abi>"
    )
endif()

# ---- Project settings ----

if(SCORBIT_SDK_SHARED)
    set(BUILD_TYPE SHARED)
    message("Building shared library")
else()
    set(BUILD_TYPE STATIC)
    message("Building static library")
endif()

include(GNUInstallDirs)
# Set the RPATH config to be relative to the install location, so extra libs will be first searched
# in the same directory
file(
    RELATIVE_PATH
    relDir
    ${CMAKE_CURRENT_BINARY_DIR}/${CMAKE_INSTALL_BINDIR}
    ${CMAKE_CURRENT_BINARY_DIR}/${CMAKE_INSTALL_LIBDIR}
)
set(CMAKE_INSTALL_RPATH $ORIGIN $ORIGIN/${relDir})

# ---- Add dependencies via CPM ----

# To silence warning in PackageProject
if(POLICY CMP0177)
    set(CMAKE_POLICY_DEFAULT_CMP0177 NEW)
endif()
# PackageProject.cmake will be used to make our target installable
CPMAddPackage(
    NAME PackageProject
    URL https://github.com/TheLartians/PackageProject.cmake/archive/refs/tags/v1.13.0.tar.gz
    URL_HASH SHA256=2d124f7d2ff4991469a5ee3771459a8795a13c3d4fde9f7cecb767f174f7a545
)
include(${MY_CMAKE_DIR}/scorbit_sdk_package_project.cmake)

include(${MY_CMAKE_DIR}/lib_fmt.cmake)

find_package(OpenSSL REQUIRED)

include(${MY_CMAKE_DIR}/lib_cpr.cmake)

include(${MY_CMAKE_DIR}/lib_concurrentqueue.cmake)

include(${MY_CMAKE_DIR}/lib_libarchive.cmake)

# Boost -----------

set(BOOST_COMPILED_COMPONENTS filesystem thread url)
set(BOOST_HEADER_ONLY_COMPONENTS asio uuid dll signals2 flyweight)
include(${MY_CMAKE_DIR}/lib_boost.cmake)

include(${MY_CMAKE_DIR}/lib_nlohmann_json.cmake)
include(${MY_CMAKE_DIR}/lib_centrifugo-cpp.cmake)

CPMAddPackage(
    NAME logger
    SOURCE_DIR ${CMAKE_CURRENT_LIST_DIR}/libs/logger
    EXCLUDE_FROM_ALL YES
    SYSTEM YES
    OPTIONS "SCORBIT_LOGGER=${SCORBIT_LOGGER}"
)

CPMAddPackage(
    NAME tpm
    SOURCE_DIR ${CMAKE_CURRENT_LIST_DIR}/libs/tpm
    EXCLUDE_FROM_ALL YES
    SYSTEM YES
)

CPMAddPackage(
    NAME nfc
    SOURCE_DIR ${CMAKE_CURRENT_LIST_DIR}/libs/nfc
    EXCLUDE_FROM_ALL YES
    SYSTEM YES
)

CPMAddPackage(
    NAME diagnostics
    SOURCE_DIR ${CMAKE_CURRENT_LIST_DIR}/libs/diagnostics
    EXCLUDE_FROM_ALL YES
    SYSTEM YES
)

# --- Add resources ---

include(${MY_CMAKE_DIR}/CMakeRC.cmake)

# Keep the embedded CA bundle as a versioned source input so release builds can be reproduced
# without depending on the current contents of https://curl.se/ca/cacert.pem.
set(CA_CERT_FILE "${CMAKE_CURRENT_SOURCE_DIR}/assets/certs/cacert.pem")

cmrc_add_resource_library(
    my-resources
    ALIAS scorbit::rc
    NAMESPACE scorbit
    WHENCE "${CMAKE_CURRENT_SOURCE_DIR}/assets/certs"
    ${CA_CERT_FILE}
)

# ---- Create library ----

add_library(scorbit_sdk ${BUILD_TYPE})

set_target_properties(
    ${PROJECT_NAME}
    PROPERTIES
        CXX_STANDARD 20
        CXX_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN 1
        VERSION ${PROJECT_VERSION}
        SOVERSION ${PROJECT_VERSION_MAJOR}
)

target_sources(
    scorbit_sdk
    PRIVATE
        VERSION
        source/net.cpp
        source/config_c.cpp
        source/game_state_c.cpp
        source/game_state_impl.h
        source/game_state_impl.cpp
        include/scorbit_sdk/config_c.h
        include/scorbit_sdk/config.h
        include/scorbit_sdk/game_state_c.h
        include/scorbit_sdk/game_state.h
        include/scorbit_sdk/scorbit_sdk.h
        include/scorbit_sdk/scorbit_sdk_c.h
        include/scorbit_sdk/leaderboard.h
        include/scorbit_sdk/leaderboard_c.h
        include/scorbit_sdk/table_mappings.h
        include/scorbit_sdk/table_mappings_c.h
        include/scorbit_sdk/achievements_c.h
        include/scorbit_sdk/achievements.h
        include/scorbit_sdk/log.h
        include/scorbit_sdk/log_types.h
        include/scorbit_sdk/common_types_c.h
        include/scorbit_sdk/log_types_c.h
        include/scorbit_sdk/log_c.h
        include/scorbit_sdk/self_update.h
        include/scorbit_sdk/self_update_c.h
        source/self_update_c.cpp
        include/scorbit_sdk/event_types_c.h
        include/scorbit_sdk/event_helpers_c.h
        include/scorbit_sdk/event_types.h
        include/scorbit_sdk/event.h
        source/net_base.h
        source/net.h
        source/live_dmd.h
        source/support_logging.h
        source/leaderboard_internal.h
        source/leaderboard_c.cpp
        source/table_mappings_internal.h
        source/table_mappings.cpp
        source/player_state.h
        source/player_state.cpp
        source/modes.h
        source/modes.cpp
        source/event_ops.h
        source/event_ops.cpp
        source/achievements/definition.h
        source/achievements/definition.cpp
        source/achievements/definition_check.h
        source/achievements/definition_check.cpp
        source/achievements/progress.h
        source/achievements/json_codec.h
        source/achievements/json_codec.cpp
        source/achievements/timeline_row.h
        source/achievements/time_interval.h
        source/achievements/local_time.h
        source/achievements/local_time.cpp
        source/achievements/calendar_condition.h
        source/achievements/calendar_condition.cpp
        source/achievements/calendar.h
        source/achievements/calendar.cpp
        source/achievements/player_facts.h
        source/achievements/player_facts.cpp
        source/achievements/rule_evaluator.h
        source/achievements/rule_evaluator.cpp
        source/achievements/player_tracker.h
        source/achievements/player_tracker.cpp
        source/achievements/report.h
        source/achievements/report_outbox.h
        source/achievements/report_outbox.cpp
        source/achievements/unlock_proximity.h
        source/achievements/unlock_proximity.cpp
        source/achievements/unlock_presenter.h
        source/achievements/unlock_presenter.cpp
        source/achievements/achievement_storage.h
        source/achievements/achievement_storage.cpp
        source/achievements/artwork_store.h
        source/achievements/artwork_store.cpp
        source/achievements/achievement_service.h
        source/achievements/achievement_service.cpp
        source/competitions/messages.h
        source/competitions/messages.cpp
        source/competitions/message_outbox.h
        source/competitions/message_outbox.cpp
        source/competitions/competition_service.h
        source/competitions/competition_service.cpp
        source/competitions/turn_timer.h
        source/competitions/turn_timer.cpp
        source/game_data.h
        include/scorbit_sdk/net_types_c.h
        include/scorbit_sdk/net_types.h
        source/net_util.h
        source/net_util.cpp
        source/build_commit.txt
        source/nfc_flash.h
        source/nfc_flash.cpp
        source/nfc_flash_pad.h
        source/nfc_flash_pad.cpp
        source/download_options.h
        source/http_session_pool.h
        source/http_session_pool.cpp
        source/heartbeat.h
        source/heartbeat.cpp
        include/scorbit_sdk/game_state_factory.h
        source/worker.h
        source/worker.cpp
        source/updater.h
        source/updater.cpp
        source/utils/mac_address.h
        source/utils/mac_address.cpp
        source/utils/machine_fingerprint.h
        source/utils/machine_fingerprint.cpp
        source/utils/decrypt.h
        source/utils/decrypt.cpp
        source/utils/thread_priority.h
        source/utils/thread_priority.cpp

        source/utils/date_time_parser.h
        source/utils/date_time_parser.cpp
        source/utils/elapsed_clock.h
        source/utils/elapsed_clock.cpp
        source/utils/jwt_parser.h
        source/utils/jwt_parser.cpp
        source/utils/archiver.h
        source/utils/archiver.cpp
        source/utils/binary_installer.h
        source/utils/binary_installer.cpp
        source/utils/app_bundle.h
        source/utils/app_bundle.cpp
        include/scorbit_sdk/player_info.h
        source/player_profiles_manager.h
        source/player_profiles_manager.cpp
        source/session_players.h
        source/session_players.cpp
        source/utils/lru_cache.hpp
        source/safe_multipart.h
        source/fmt_formatters.h
        source/identifiers.h
        source/event_helpers_c.cpp
        source/event_classes.h
        source/event_queue.h
        source/event_manager.h
        source/dflags.h
        source/session_flags.h
        source/signer_types.h
        source/key_resolver.h
        source/nfc_tpm_key_resolver.h
        source/nfc_tpm_key_resolver.cpp
        source/provisioning_client.h
        source/provisioning_client.cpp
        source/soft_key_resolver.h
        source/soft_key_resolver.cpp
)

# On one file only, so a new commit recompiles just it
set_property(
    SOURCE source/net_util.cpp
    APPEND
    PROPERTY COMPILE_DEFINITIONS "SCORBIT_SDK_COMMIT=\"${_SCORBIT_SDK_COMMIT}\""
)

# Callback logger: full C bridge; spdlog: no-op stubs so public headers always link
if(SCORBIT_LOGGER STREQUAL "callback")
    target_sources(${PROJECT_NAME} PRIVATE source/log_c.cpp)
elseif(SCORBIT_LOGGER STREQUAL "spdlog")
    target_sources(${PROJECT_NAME} PRIVATE source/log_c_stub.cpp)
    target_compile_definitions(${PROJECT_NAME} PUBLIC SCORBIT_LOGGER_SPDLOG)
endif()

# Generate the header from the template
configure_file(source/platform_id.h.in "${CMAKE_CURRENT_BINARY_DIR}/platform_id.h" @ONLY)

# being a cross-platform target, we enforce standards conformance on MSVC
target_compile_options(${PROJECT_NAME} PUBLIC "$<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/permissive->")
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(
        ${PROJECT_NAME}
        PRIVATE
            "-ffile-prefix-map=${PROJECT_SOURCE_DIR}=."
            "-ffile-prefix-map=${PROJECT_BINARY_DIR}=."
            "-fdebug-prefix-map=${PROJECT_SOURCE_DIR}=."
            "-fdebug-prefix-map=${PROJECT_BINARY_DIR}=."
    )
endif()
# target_compile_options(${PROJECT_NAME} PRIVATE -fvisibility=hidden -fvisibility-inlines-hidden)

# To exclude symbols from other static libraries
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU")
    target_link_options(${PROJECT_NAME} PRIVATE "-Wl,--exclude-libs,ALL")
elseif(CMAKE_SYSTEM_NAME MATCHES "Darwin")
    target_link_options(${PROJECT_NAME} PRIVATE "-Wl,-dead_strip")
endif()

# BeableBone Black (BBB) requires using static libstdc++ which will link to libstdc++_pic
# it should be installed via libstdc++-9-pic package
if(SCORBIT_SDK_ABI STREQUAL "u12" OR SCORBIT_SDK_ABI STREQUAL "u12dev")
    target_link_options(${PROJECT_NAME} PRIVATE -static-libstdc++)
endif()

# Link dependencies
target_link_libraries(
    ${PROJECT_NAME}
    PRIVATE
        $<BUILD_INTERFACE:scorbit::rc>
        $<BUILD_INTERFACE:${BOOST_LIBS}>
        fmt::fmt
        cpr::cpr
        OpenSSL::Crypto
        # BUILD_INTERFACE like the other in-build deps: on the source-build path
        # this aliases scorbit_libarchive, a real target install(EXPORT) refuses
        # unless exported. SB-4887.
        $<BUILD_INTERFACE:LibArchive::LibArchive>
        $<BUILD_INTERFACE:centrifugo-cpp>
        $<BUILD_INTERFACE:nfc>
        $<BUILD_INTERFACE:tpm>
        $<BUILD_INTERFACE:diagnostics>
        $<BUILD_INTERFACE:logger>
        concurrentqueue
)
if(UNIX AND NOT APPLE)
    target_link_libraries(${PROJECT_NAME} PUBLIC dl)
endif()
if(APPLE)
    # A self-updating bundle's signature check (source/utils/app_bundle.cpp)
    target_link_libraries(${PROJECT_NAME} PRIVATE "-framework Security" "-framework CoreFoundation")
endif()

target_include_directories(
    ${PROJECT_NAME}
    PUBLIC $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
    PRIVATE 3rd/obfuscate "${CMAKE_CURRENT_BINARY_DIR}"
    # $<INSTALL_INTERFACE:include>
)

include(${MY_CMAKE_DIR}/encrypt.cmake)
target_compile_definitions(
    ${PROJECT_NAME}
    PRIVATE
        SCORBIT_SDK_ENCRYPT_SECRET="${SCORBIT_SDK_ENCRYPT_SECRET}"
        SCORBIT_SDK_THIS_KEY_HASH="${SCORBIT_SDK_THIS_KEY_HASH}"
        SCORBIT_SDK_PRODUCTION_KEY_HASH="${SCORBIT_SDK_PRODUCTION_KEY_HASH}"
)

# ---- Create an installable target ----
# this allows users to install and find the library via `find_package()`.

# the location where the project's version header will be placed should match the project's regular
# header paths
string(TOLOWER ${PROJECT_NAME}/version.h VERSION_HEADER_LOCATION)
string(TOLOWER ${PROJECT_NAME}/export.h EXPORT_HEADER_LOCATION)

# Detect architecture

# Set package file name to include architecture
set(CPACK_PACKAGE_FILE_NAME "${PROJECT_NAME}-${PROJECT_VERSION}-${SCORBIT_SDK_PLATFORM_ID}")

# Force correct install paths before packageProject() - cryptoauth sets CMAKE_INSTALL_PREFIX to "/"
# which causes GNUInstallDirs to use /usr/lib instead of lib
set(CMAKE_INSTALL_PREFIX "${SCORBIT_SDK_INSTALL_PREFIX}" CACHE PATH "" FORCE)
set(CMAKE_INSTALL_LIBDIR "lib" CACHE PATH "" FORCE)

set_property(TARGET scorbit_sdk PROPERTY EXPORT_NAME scorbit_sdk)

# Installs with components scorbit_sdk_Runtime / scorbit_sdk_Development (forked from
# PackageProject.cmake so lib<name>.so namelink ships in Runtime; see scorbit_sdk_package_project.cmake).
scorbit_sdk_packageProject(
    NAME ${PROJECT_NAME}
    VERSION ${PROJECT_VERSION}
    NAMESPACE ${PROJECT_NAME}
    BINARY_DIR ${PROJECT_BINARY_DIR}
    INCLUDE_DIR ${PROJECT_SOURCE_DIR}/include
    INCLUDE_DESTINATION include
    RUNTIME_DESTINATION /
    VERSION_HEADER "${VERSION_HEADER_LOCATION}"
    EXPORT_HEADER "${EXPORT_HEADER_LOCATION}"
    DISABLE_VERSION_SUFFIX YES
)

# Dynamic linker path for official Linux layout (written by runtime DEB postinst).
set(SCORBIT_SDK_LD_SO_PATH "${SCORBIT_SDK_INSTALL_PREFIX}/${CMAKE_INSTALL_LIBDIR}")
set(SCORBIT_SDK_LIBDIR "${SCORBIT_SDK_LD_SO_PATH}")
# Probe udev rule (SB-6046). u12 hosts run the SDK as a user the package cannot know, so any user;
# elsewhere the scorbit group.
if(SCORBIT_SDK_ABI STREQUAL "u12" OR SCORBIT_SDK_ABI STREQUAL "u12dev")
    set(SCORBIT_SDK_PROBE_GROUP "")
    set(SCORBIT_SDK_PROBE_ACCESS "MODE=\"0666\"")
else()
    set(SCORBIT_SDK_PROBE_GROUP "scorbit")
    set(SCORBIT_SDK_PROBE_ACCESS "MODE=\"0660\", GROUP=\"scorbit\"")
endif()
set(_SCORBIT_RUNTIME_CTRL_DIR "${CMAKE_CURRENT_SOURCE_DIR}/assets/deb")
configure_file(
    "${_SCORBIT_RUNTIME_CTRL_DIR}/postinst.in"
    "${CMAKE_CURRENT_BINARY_DIR}/cpack-debian-runtime/postinst"
    @ONLY
)
configure_file(
    "${_SCORBIT_RUNTIME_CTRL_DIR}/prerm.in"
    "${CMAKE_CURRENT_BINARY_DIR}/cpack-debian-runtime/prerm"
    @ONLY
)
file(
    CHMOD
    "${CMAKE_CURRENT_BINARY_DIR}/cpack-debian-runtime/postinst"
    PERMISSIONS
    OWNER_READ
    OWNER_WRITE
    OWNER_EXECUTE
    GROUP_READ
    GROUP_EXECUTE
    WORLD_READ
    WORLD_EXECUTE
)
file(
    CHMOD
    "${CMAKE_CURRENT_BINARY_DIR}/cpack-debian-runtime/prerm"
    PERMISSIONS
    OWNER_READ
    OWNER_WRITE
    OWNER_EXECUTE
    GROUP_READ
    GROUP_EXECUTE
    WORLD_READ
    WORLD_EXECUTE
)
set(CPACK_DEBIAN_SCORBIT_SDK_RUNTIME_PACKAGE_CONTROL_EXTRA
    "${CMAKE_CURRENT_BINARY_DIR}/cpack-debian-runtime/postinst;${CMAKE_CURRENT_BINARY_DIR}/cpack-debian-runtime/prerm;${_SCORBIT_RUNTIME_CTRL_DIR}/postrm"
)

set(CPACK_GENERATOR DEB)
set(CPACK_THREADS 1)

set(CPACK_PACKAGE_VENDOR "scorbit.io")
set(CPACK_PACKAGE_CONTACT "Scorbit <support@scorbit.io>")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Scorbit SDK")

set(CPACK_PACKAGE_VERSION_MAJOR "${PROJECT_VERSION_MAJOR}")
set(CPACK_PACKAGE_VERSION_MINOR "${PROJECT_VERSION_MINOR}")
set(CPACK_PACKAGE_VERSION_PATCH "${PROJECT_VERSION_PATCH}")

# Generate Deb dependencies
set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS OFF)
set(CPACK_DEBIAN_COMPRESSION_TYPE "gzip")
set(CPACK_DEBIAN_PACKAGE_CONTROL_STRICT_PERMISSION TRUE)
# set(CPACK_DEBIAN_PACKAGE_DEPENDS "unzip, coreutils, wget, sed, grep, apt, bash")

set(CPACK_DEBIAN_PACKAGE_SECTION "General")

if(CMAKE_BUILD_TYPE STREQUAL "Release")
    set(CPACK_STRIP_FILES TRUE)
else()
    set(CPACK_STRIP_FILES FALSE)
endif()

# Derive Debian architecture from the toolchain target
set(CPACK_DEBIAN_PACKAGE_ARCHITECTURE "${TARGET_ARCH}")

set(CPACK_PACKAGING_INSTALL_PREFIX ${SCORBIT_SDK_INSTALL_PREFIX})

# Split DEB and TGZ into runtime vs development (one archive/package per component).
if(SCORBIT_SDK_SHARED)
    # Only package the main SDK; other targets may expose install() components we do not ship.
    set(CPACK_COMPONENTS_ALL scorbit_sdk_Runtime scorbit_sdk_Development)
    set(CPACK_COMPONENTS_GROUPING IGNORE)
    set(CPACK_DEB_COMPONENT_INSTALL ON)
    set(CPACK_TGZ_COMPONENT_INSTALL ON)
    set(CPACK_ARCHIVE_COMPONENT_INSTALL ON)
    set(CPACK_DEBIAN_ENABLE_COMPONENT_DEPENDS ON)
    set(CPACK_COMPONENT_SCORBIT_SDK_DEVELOPMENT_DEPENDS scorbit_sdk_Runtime)
    set(CPACK_DEBIAN_SCORBIT_SDK_RUNTIME_PACKAGE_NAME "scorbit_sdk")
    set(CPACK_DEBIAN_SCORBIT_SDK_DEVELOPMENT_PACKAGE_NAME "scorbit_sdk-dev")
    set(CPACK_COMPONENT_SCORBIT_SDK_RUNTIME_DISPLAY_NAME "Scorbit SDK (runtime)")
    set(CPACK_COMPONENT_SCORBIT_SDK_DEVELOPMENT_DISPLAY_NAME "Scorbit SDK (headers and CMake)")
    # Artifact basenames: scorbit_sdk-<version>-<arch>_<abi> (runtime), scorbit_sdk-dev-<version>-<arch>_<abi> (dev).
    set(_SCORBIT_PKG_ARTIFACT_BASENAME "${CPACK_PACKAGE_FILE_NAME}")
    set(_SCORBIT_PKG_DEV_ARTIFACT_BASENAME "${PROJECT_NAME}-dev-${PROJECT_VERSION}-${SCORBIT_SDK_PLATFORM_ID}")
    set(CPACK_DEBIAN_SCORBIT_SDK_RUNTIME_FILE_NAME "${_SCORBIT_PKG_ARTIFACT_BASENAME}.deb")
    set(CPACK_DEBIAN_SCORBIT_SDK_DEVELOPMENT_FILE_NAME "${_SCORBIT_PKG_DEV_ARTIFACT_BASENAME}.deb")
    # Archive generator uses CPACK_ARCHIVE_<COMPONENT>_FILE_NAME (no extension; .tar.gz is appended).
    set(CPACK_ARCHIVE_SCORBIT_SDK_RUNTIME_FILE_NAME "${_SCORBIT_PKG_ARTIFACT_BASENAME}")
    set(CPACK_ARCHIVE_SCORBIT_SDK_DEVELOPMENT_FILE_NAME "${_SCORBIT_PKG_DEV_ARTIFACT_BASENAME}")
else()
    set(CPACK_DEB_COMPONENT_INSTALL OFF)
    set(CPACK_TGZ_COMPONENT_INSTALL OFF)
    set(CPACK_ARCHIVE_COMPONENT_INSTALL OFF)
endif()

include(CPack)

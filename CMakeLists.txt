# SPDX-License-Identifier: Apache-2.0

# 3.24 is the floor for FetchContent's OVERRIDE_FIND_PACKAGE (ADR-0011);
# 3.25 adds FetchContent_Declare(SYSTEM), which keeps dependency headers out of
# clang-tidy's and the compiler's warning scope. See cmake/dependencies.cmake.
cmake_minimum_required(VERSION 3.25)

# C is required in addition to CXX: QCBOR is a C project and fails to
# configure as a subproject otherwise.
project(smply
    VERSION     0.3.0
    DESCRIPTION "Transport-agnostic C++ client library for Zephyr MCUmgr/SMP"
    HOMEPAGE_URL "https://github.com/dtrussel/smply"
    LANGUAGES   CXX C
)

# --- Options ----------------------------------------------------------------
# Default to OFF when consumed via add_subdirectory() so being a subproject is
# quiet and cheap.
option(SMPLY_BUILD_TESTS    "Build smply's tests"            ${PROJECT_IS_TOP_LEVEL})
option(SMPLY_BUILD_EXAMPLES "Build smply's examples"         ${PROJECT_IS_TOP_LEVEL})
option(SMPLY_BUILD_FUZZERS  "Build libFuzzer targets"        OFF)
option(SMPLY_BUILD_WINRT    "Build the WinRT BLE transport (Windows only)" OFF)
option(SMPLY_BUILD_HIL      "Build hardware-in-the-loop tests" OFF)
option(SMPLY_USE_SYSTEM_QCBOR "Use find_package(qcbor) instead of FetchContent" OFF)
# Forces smply's own expected<> even where std::expected exists, so CI can test
# both backings (ADR-0002).
option(SMPLY_FORCE_FALLBACK_EXPECTED
       "Use smply's expected<> even when std::expected is available" OFF)

# C++20 is the baseline (ADR-0001). 23 is buildable so the std::expected
# backing of Result<T> can be exercised in CI -- under C++20 the standard type
# does not exist, so without this the fallback would be the only thing ever
# tested (see docs/decisions/ADR-0002-result-and-error-type.md).
set(SMPLY_CXX_STANDARD 20 CACHE STRING "C++ standard: 20 (baseline) or 23")
set_property(CACHE SMPLY_CXX_STANDARD PROPERTY STRINGS 20 23)
set(CMAKE_CXX_STANDARD ${SMPLY_CXX_STANDARD})
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(PROJECT_IS_TOP_LEVEL)
    set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
endif()

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

# Before anything that names CMAKE_INSTALL_INCLUDEDIR or its siblings, which
# means before the targets: an $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
# expands the variable when the line *runs*, not when the export is written.
#
# It genuinely has to be here and not further down. GNUInstallDirs sets cache
# variables, so once anything includes it the values are visible everywhere
# afterwards -- and QCBOR's own CMakeLists does, from FetchContent below. That
# makes a late include *appear* to work while quietly depending on a dependency
# having been built from source: under SMPLY_USE_SYSTEM_QCBOR=ON that
# subdirectory is never added, the variable is empty, and the installed include
# path silently becomes the prefix root.
include(GNUInstallDirs)

include(cmake/warnings.cmake)
include(cmake/sanitizers.cmake)
include(cmake/dependencies.cmake)

# --- Generated version header -----------------------------------------------
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/include/smply/version.hpp.in"
    "${CMAKE_CURRENT_BINARY_DIR}/generated/smply/version.hpp"
    @ONLY
)

# --- The library ------------------------------------------------------------
add_library(smply)
add_library(smply::smply ALIAS smply)

target_sources(smply
    PRIVATE
        src/cbor/mgmt_error.cpp
        src/cbor/reader.cpp
        src/cbor/writer.cpp
        src/core.cpp
        src/dfu/firmware_updater.cpp
        src/dfu/update_state_machine.cpp
        src/groups/image/decode.cpp
        src/groups/image/image_management.cpp
        src/groups/image/upload_driver.cpp
        src/groups/image/upload_session.cpp
        src/groups/os/os_management.cpp
        src/groups/settings/settings_management.cpp
        src/groups/statistics/statistics_management.cpp
        src/image/image_source.cpp
        src/image/image_values.cpp
        src/image/mcuboot_header.cpp
        src/image/sha256.cpp
        src/image/tlv.cpp
        src/smp/assembler.cpp
        src/smp/client.cpp
        src/smp/codec.cpp
        src/version.cpp
)

target_include_directories(smply
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/generated>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
    PRIVATE
        # Internal headers (src/smp/assembler.hpp and the like) are included as
        # "smp/assembler.hpp" by smply's own sources. PRIVATE: consumers must
        # not see them, and the public-header gate keeps them out of include/.
        ${CMAKE_CURRENT_SOURCE_DIR}/src
)

# PRIVATE: strict warnings and instrumentation must not reach consumers.
target_link_libraries(smply PRIVATE $<BUILD_INTERFACE:smply_internal_options>)

# QCBOR is an implementation detail (ADR-0007): PRIVATE, and it must never
# appear in a public header (enforced by tools/check_public_headers.py).
if(TARGET qcbor::qcbor)
    target_link_libraries(smply PRIVATE qcbor::qcbor)
endif()

target_compile_features(smply PUBLIC cxx_std_20)

set_target_properties(smply PROPERTIES
    VERSION   ${PROJECT_VERSION}
    SOVERSION ${PROJECT_VERSION_MAJOR}
    POSITION_INDEPENDENT_CODE ON
)

if(SMPLY_FORCE_FALLBACK_EXPECTED)
    target_compile_definitions(smply PUBLIC SMPLY_FORCE_FALLBACK_EXPECTED=1)
endif()

# --- smply::util: the adapter helper, NOT part of the core ------------------
#
# Dispatcher is the one concurrent component in the tree, and ADR-0004 says the
# core does not depend on it. A separate target is how that stops being a
# convention: nothing links smply_util into smply, so a change that made the
# core use it would fail to build rather than pass review.
#
# Adapters and examples opt in by linking smply::util.
add_library(smply_util STATIC src/util/dispatcher.cpp)
add_library(smply::util ALIAS smply_util)

target_link_libraries(smply_util
    PUBLIC
        smply::smply
    PRIVATE
        # smply's own code, so the strict warning set applies -- but PRIVATE,
        # so it does not reach whoever links smply::util.
        $<BUILD_INTERFACE:smply_internal_options>
)

target_compile_features(smply_util PUBLIC cxx_std_20)

# EXPORT_NAME, not just the ALIAS. install(EXPORT) names an exported target
# <namespace><target-name>, which would give smply::smply_util -- the in-tree
# ALIAS smply::util does not travel with it. Without this the package builds and
# installs happily and a consumer's find_package() then fails on a target name
# that works everywhere inside this repository. tests/install/ is what found it.
set_target_properties(smply_util PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    EXPORT_NAME util
)

find_package(Threads REQUIRED)
target_link_libraries(smply_util PUBLIC Threads::Threads)

# --- smply::asyncutil: coroutine and future adapters (ADR-0019) --------------
#
# Header-only, and separate from the core for the same reason as smply::util:
# libsmply never links it, and check_public_headers.py rejects any core header
# or src/ file that includes one of its headers. The future adapter posts
# through a Dispatcher, hence smply::util.
add_library(smply_asyncutil INTERFACE)
add_library(smply::asyncutil ALIAS smply_asyncutil)
target_link_libraries(smply_asyncutil INTERFACE smply::smply smply::util)
target_compile_features(smply_asyncutil INTERFACE cxx_std_20)
set_target_properties(smply_asyncutil PROPERTIES EXPORT_NAME asyncutil)

# --- smply::run: the update run, NOT part of the core (ADR-0027) -------------
#
# UpdateRun drives an update to its end through three hooks and a wait seam;
# ReconnectPolicy is the backoff arithmetic it uses; DispatcherWait is the real
# wait, which reads steady_clock and blocks on a condition variable. That last
# part is why this is a separate target, as smply::util is: libsmply never
# links it, and check_public_headers.py rejects a core header or src/ file
# that includes one of its headers. The policy *numbers* are not in it: the
# installed ReconnectSettings defaults to "do not reconnect" (ADR-0027).
add_library(smply_run STATIC
    src/run/dispatcher_wait.cpp
    src/run/update_run.cpp
)
add_library(smply::run ALIAS smply_run)
target_link_libraries(smply_run
    PUBLIC
        smply::smply
        smply::util
    PRIVATE
        $<BUILD_INTERFACE:smply_internal_options>
)
target_compile_features(smply_run PUBLIC cxx_std_20)
set_target_properties(smply_run PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    EXPORT_NAME run
)

# Internal access for tests only. Not installed, not for consumers.
add_library(smply_internal INTERFACE)
add_library(smply::smply_internal ALIAS smply_internal)
target_include_directories(smply_internal INTERFACE
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(smply_internal INTERFACE smply::smply)
if(TARGET qcbor::qcbor)
    # Internal headers under src/cbor/ name QCBOR, so anything testing them
    # needs its headers. smply::smply keeps QCBOR PRIVATE, so this reaches
    # tests only -- the public API stays free of it, which is what
    # tools/check_public_headers.py enforces.
    target_link_libraries(smply_internal INTERFACE qcbor::qcbor)
endif()

# --- Subdirectories ---------------------------------------------------------
if(SMPLY_BUILD_WINRT)
    if(NOT WIN32)
        message(FATAL_ERROR "SMPLY_BUILD_WINRT requires Windows")
    endif()
    # The target itself is added by transports/CMakeLists.txt below. Only the
    # host check lives here, so that a wrong -D fails at the option rather than
    # inside a subdirectory that was never going to be entered.
    message(STATUS "smply: building the WinRT BLE transport (smply::winrt_ble)")
endif()

if(SMPLY_BUILD_FUZZERS AND NOT SMPLY_BUILD_TESTS)
    # The targets link smply::test_support for FakeTransport and ManualClock.
    message(FATAL_ERROR "SMPLY_BUILD_FUZZERS requires SMPLY_BUILD_TESTS")
endif()

if(SMPLY_BUILD_HIL)
    # The hardware cases drive the WinRT adapter against a real device
    # (tests/hil/README.md), so they need the adapter, the Catch2 the tests
    # bring, and the shared application pieces the examples build.
    if(NOT SMPLY_BUILD_WINRT OR NOT SMPLY_BUILD_TESTS OR NOT SMPLY_BUILD_EXAMPLES)
        message(FATAL_ERROR
            "SMPLY_BUILD_HIL requires SMPLY_BUILD_WINRT, SMPLY_BUILD_TESTS and SMPLY_BUILD_EXAMPLES")
    endif()
    message(STATUS "smply: building the hardware interoperability cases (smply_hil)")
endif()

# Before any add_subdirectory() that might call add_test(). CMake silently
# ignores add_test() issued before enable_testing() -- no warning, no error, the
# test simply never appears in the suite. examples/cli_dfu registers one, and it
# went missing exactly once before this line moved up here.
if(SMPLY_BUILD_TESTS)
    enable_testing()
endif()

# Portable helpers for transport adapters. Built everywhere, tested on Linux --
# the arithmetic a BLE adapter needs is not Windows-specific, and putting it
# here is what lets it be verified without a radio.
add_subdirectory(transports)

# Shared by the tests and the examples; part of neither, and never linked into
# the library. Added when either wants it, which is why it is not inside the
# SMPLY_BUILD_TESTS block below.
if(SMPLY_BUILD_TESTS OR SMPLY_BUILD_EXAMPLES)
    add_subdirectory(support)
endif()

if(SMPLY_BUILD_EXAMPLES)
    add_subdirectory(examples)
endif()

if(SMPLY_BUILD_TESTS)
    add_subdirectory(tests/support)
    add_subdirectory(tests/unit)
    add_subdirectory(tests/component)
    # The serial port adapter over a real tty: a real thread and real, bounded
    # waits, which is why it is not in the unit or component suites. On
    # Windows only its port-free cases run, as a link-and-call smoke test.
    add_subdirectory(tests/serial_port)
    add_subdirectory(tests/interface_flags)
    if(SMPLY_BUILD_FUZZERS)
        add_subdirectory(tests/fuzz)
    endif()
    if(SMPLY_BUILD_HIL)
        add_subdirectory(tests/hil)
    endif()
endif()

# --- Install and export -----------------------------------------------------
#
# What an out-of-tree adapter needs and nothing more: the library, the
# marshalling helper ADR-0004 makes its obligation, and the portable BLE
# helpers it would otherwise re-derive. The shape is decided in ADR-0016;
# transport_common's own install rules live in transports/CMakeLists.txt,
# beside the target, and land in this same export set.
#
# What is NOT installed, and deliberately (ADR-0016 has the reasoning per
# target): smply::minicbor and every test target, which are development
# scaffolding; smply::dfu_app, which is application policy rather than
# protocol; smply::dfu_package, a file format the core stays free of (ADR-0021); and smply::winrt_ble, which ships as a reference adapter to read
# and copy.
#
# Note on the interface. smply links smply_internal_options as
# $<BUILD_INTERFACE:...> so the strict warning set stays in the build tree and
# out of this export -- install(EXPORT) rejects a target that is not itself
# exported, and exporting an options target carrying -Werror to consumers would
# be worse than the error. One consequence: an installed *sanitizer* build would
# not carry the runtime's link options either. Nobody ships one, and the
# sanitizer presets do not install.
# GNUInstallDirs is included at the top of this file, deliberately early; see
# the comment there for why a late include only looks like it works.
include(CMakePackageConfigHelpers)

install(TARGETS smply smply_util smply_asyncutil smply_run
    EXPORT smplyTargets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)

# PATTERN "*.in" EXCLUDE: version.hpp.in lives beside the public headers and is
# a template, not a header. Without the filter the package shipped both it and
# the configured version.hpp, and the un-configured one does not compile.
install(DIRECTORY include/smply DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
    PATTERN "*.in" EXCLUDE)
# version.hpp is configured into the build tree, so it ships from there.
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/generated/smply/version.hpp"
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/smply)

install(EXPORT smplyTargets
    NAMESPACE smply::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/smply
)

configure_package_config_file(
    cmake/smplyConfig.cmake.in
    "${CMAKE_CURRENT_BINARY_DIR}/smplyConfig.cmake"
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/smply
)

write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/smplyConfigVersion.cmake"
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion
)

install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/smplyConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/smplyConfigVersion.cmake"
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/smply
)


#
#   Copyright (c) 2025 Project CHIP Authors
#
#   Licensed under the Apache License, Version 2.0 (the "License");
#   you may not use this file except in compliance with the License.
#   You may obtain a copy of the License at
#
#       http://www.apache.org/licenses/LICENSE-2.0
#
#   Unless required by applicable law or agreed to in writing, software
#   distributed under the License is distributed on an "AS IS" BASIS,
#   WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
#   See the License for the specific language governing permissions and
#   limitations under the License.
#

# =============================================================================
# CMake Setup
# =============================================================================

cmake_minimum_required(VERSION 3.15)

# =============================================================================
# Path Setup (must precede Python3_EXECUTABLE so it resolves to an absolute path)
# =============================================================================

get_filename_component(CHIP_ROOT        "${CHIP_ROOT}"             REALPATH)
get_filename_component(EXAMPLE_DIR      "${CHIP_ROOT}/examples/lighting-app/bouffalolab" REALPATH)
get_filename_component(EXAMPLES_PLAT_DIR "${CHIP_ROOT}/examples/platform/bouffalolab"    REALPATH)
set(GN_ROOT_TARGET      ${CMAKE_CURRENT_LIST_DIR})

set(Python3_EXECUTABLE "${CHIP_ROOT}/.environment/pigweed-venv/bin/python3"
    CACHE FILEPATH "Python3 executable" FORCE)

# =============================================================================
# SDK Setup
# =============================================================================

find_package(bouffalo_sdk REQUIRED HINTS $ENV{BL_SDK_BASE} ${BL_SDK_BASE})
include(${EXAMPLES_PLAT_DIR}/bflb/bflb_common.cmake)

# Constructor deferral, GN output isolation, the MFD board directory, and the
# C++ standard / SDK interface-option fixes (see bflb_common.cmake).
bflb_matter_sdk_prelude()

if(BFLB_LWIP_DHCP_DEBUG STREQUAL "y")
  # lwipopts_user.h gates DHCP_DEBUG on this SDK-wide compile definition.
  sdk_add_compile_definitions(-DBL616_DHCP_DEBUG=1)
endif()

# Example-specific include directories (must be after find_package)
sdk_add_include_directories(
  ${CHIP_ROOT}/src/platform/bouffalolab/BFLB
  ${CHIP_ROOT}/src/platform/bouffalolab/common
  ${EXAMPLE_DIR}/bflb
  ${EXAMPLE_DIR}/common
  ${BL_SDK_BASE}/drivers/soc/${CHIP}/std/include
  ${BL_SDK_BASE}/drivers/soc/${CHIP}/std/include/hardware
  ${BL_SDK_BASE}/drivers/sys/${CHIP}
)

# =============================================================================
# Matter CMake Setup
# =============================================================================

include(ExternalProject)
include(${CHIP_ROOT}/config/common/cmake/chip_gn.cmake)
include(${CHIP_ROOT}/config/common/cmake/chip_gn_args.cmake)
include(${CHIP_ROOT}/src/app/chip_data_model.cmake)

# Collect the SDK compile flags/definitions/includes into MATTER_CFLAGS*.
bflb_collect_sdk_flags()

# =============================================================================
# Matter Flags
# =============================================================================

# Base flags and shared include paths.
bflb_matter_base_flags(${EXAMPLE_DIR}/bflb)
matter_add_flags(-Wno-maybe-uninitialized)

# =============================================================================
# Network Interface Configuration
# =============================================================================

if(NOT (CONFIG_WIFI STREQUAL "y" OR CONFIG_THREAD STREQUAL "y" OR CONFIG_ETHERNET STREQUAL "y"))
  message(FATAL_ERROR "No network interface selected. Set CONFIG_WIFI=y, CONFIG_THREAD=y, or CONFIG_ETHERNET=y.")
endif()

# Per-interface GN args and defines
if(CONFIG_WIFI STREQUAL "y")
  matter_add_gn_arg_bool("chip_enable_wifi" TRUE)
  matter_add_flags(-DCHIP_DEVICE_CONFIG_ENABLE_WIFI=1)
  list(APPEND MATTER_CFLAGS_C  -I${EXAMPLE_DIR}/bflb/wifi)
  list(APPEND MATTER_CFLAGS_CC -I${EXAMPLE_DIR}/bflb/wifi)
else()
  matter_add_gn_arg_bool("chip_enable_wifi" FALSE)
endif()

if(CONFIG_THREAD STREQUAL "y")
  matter_add_gn_arg_bool("chip_enable_thread" TRUE)
  sdk_add_compile_definitions(-DOPENTHREAD_PROJECT_CORE_CONFIG_FILE=\"openthread-core-proj-config.h\")
  sdk_add_compile_definitions(-DOPENTHREAD_CORE_CONFIG_PLATFORM_CHECK_FILE=\"openthread-core-platform-config-check.h\")
  list(APPEND MATTER_CFLAGS_C  -I${EXAMPLE_DIR}/bflb)
  list(APPEND MATTER_CFLAGS_CC -I${EXAMPLE_DIR}/bflb)
  if(CONFIG_SHELL STREQUAL "y")
    matter_add_flags(-DCHIP_DEVICE_CONFIG_THREAD_ENABLE_CLI=1)
    list(APPEND _COMMON_DEFS CHIP_DEVICE_CONFIG_THREAD_ENABLE_CLI=1)
  endif()
else()
  matter_add_gn_arg_bool("chip_enable_thread" FALSE)
endif()

if(CONFIG_ETHERNET STREQUAL "y")
  matter_add_gn_arg_bool("chip_enable_ethernet" TRUE)
  matter_add_flags(-DCHIP_DEVICE_CONFIG_ENABLE_ETHERNET=1)
  list(APPEND MATTER_CFLAGS_C  -I${EXAMPLE_DIR}/bflb/ethernet)
  list(APPEND MATTER_CFLAGS_CC -I${EXAMPLE_DIR}/bflb/ethernet)
else()
  matter_add_gn_arg_bool("chip_enable_ethernet" FALSE)
endif()

# Resolve GN arg conflicts for multi-interface combinations
if(CONFIG_THREAD STREQUAL "y")
  matter_add_gn_arg_string("chip_mdns" "platform")
  if(CONFIG_WIFI STREQUAL "y" OR CONFIG_ETHERNET STREQUAL "y")
    # Thread + WiFi/Ethernet: use lwIP for all interfaces, no OpenThread endpoints
    matter_add_gn_arg_bool("chip_with_lwip" TRUE)
    matter_add_gn_arg_bool("chip_inet_config_enable_ipv4" TRUE)
    matter_add_gn_arg_bool("chip_system_config_use_openthread_inet_endpoints" FALSE)
  else()
    # Thread-only: use OpenThread endpoints, no lwIP
    matter_add_gn_arg_bool("chip_with_lwip" FALSE)
    matter_add_gn_arg_bool("chip_inet_config_enable_ipv4" FALSE)
    matter_add_gn_arg_bool("chip_system_config_use_openthread_inet_endpoints" TRUE)
  endif()
else()
  matter_add_gn_arg_string("chip_mdns" "minimal")
endif()

if(CONFIG_ETHERNET STREQUAL "y" AND NOT CONFIG_WIFI STREQUAL "y")
  matter_add_gn_arg_bool("chip_config_network_layer_ble" FALSE)
endif()

# =============================================================================
# GN Arguments
# =============================================================================

# Factory data, rotating device id, the cross-compilation prefix derived
# from the SDK toolchain, LTO removal, and the shared GN build arguments.
bflb_gn_args_setup(${EXAMPLE_DIR}/bflb)

# =============================================================================
# GN Build
# =============================================================================

# The Matter GN build lives in a child directory so GN owns its build graph
# without sharing the SDK's configuration and CMake output directory.
bflb_matter_gn_build()

# =============================================================================
# SDK Include Directories
# =============================================================================

sdk_add_include_directories(
  ${CHIP_ROOT}/src/platform/bouffalolab/BFLB
  ${CHIP_ROOT}/src/platform/bouffalolab/common
  ${EXAMPLE_DIR}/bflb
  ${EXAMPLE_DIR}/common
  ${EXAMPLES_PLAT_DIR}/bflb
  ${EXAMPLES_PLAT_DIR}/common/bouffalo_sdk
  ${EXAMPLES_PLAT_DIR}/common/plat
  ${BL_SDK_BASE}/components/wireless/matter/mfd/include
)

if(CONFIG_ETHERNET STREQUAL "y")
  sdk_add_include_directories(${EXAMPLE_DIR}/bflb/ethernet)
endif()
if(CONFIG_WIFI STREQUAL "y")
  sdk_add_include_directories(${EXAMPLE_DIR}/bflb/wifi)
endif()

# =============================================================================
# Compile Definitions
# =============================================================================

set(_COMMON_DEFS
  APP_TASK_STACK_SIZE=4096
  ${CHIP}_ENABLE
  START_ENTRY=main
  ${CHIP}DK
  CHIP_HAVE_CONFIG_H
  OTA_PERIODIC_TIMEOUT=14400
  BOUFFALOLAB_APP_NAME="chip-lighting-example"
)
if(CHIP STREQUAL "bl618dg" AND CONFIG_WIFI STREQUAL "y")
  list(APPEND _COMMON_DEFS BOUFFALOLAB_ENABLE_BTBLE_COMBO_INIT=1)
endif()
if(CONFIG_WIFI STREQUAL "y")
  list(APPEND _COMMON_DEFS CHIP_DEVICE_CONFIG_ENABLE_WIFI=1)
  list(APPEND _COMMON_DEFS CHIP_DEVICE_CONFIG_ENABLE_CHIPOBLE=1)
endif()
if(CONFIG_THREAD STREQUAL "y")
  list(APPEND _COMMON_DEFS CHIP_DEVICE_CONFIG_ENABLE_CHIPOBLE=1)
endif()
if(CONFIG_ETHERNET STREQUAL "y")
  list(APPEND _COMMON_DEFS CHIP_DEVICE_CONFIG_ENABLE_ETHERNET=1)
endif()
if(CONFIG_SHELL STREQUAL "y")
  list(APPEND _COMMON_DEFS CONFIG_ENABLE_CHIP_SHELL=1)
endif()
if(CONFIG_CHIP_HEAP_MONITOR STREQUAL "y")
  list(APPEND _COMMON_DEFS HEAP_MONITORING=1)
endif()
if(CONFIG_MFD STREQUAL "y")
  list(APPEND _COMMON_DEFS CONFIG_BOUFFALOLAB_FACTORY_DATA_ENABLE=1)
endif()

target_compile_definitions(app PRIVATE ${_COMMON_DEFS})
target_compile_options(app PRIVATE
  $<$<COMPILE_LANGUAGE:CXX>:-Wno-maybe-uninitialized>
  $<$<COMPILE_LANGUAGE:CXX>:-Wno-shadow>
  $<$<COMPILE_LANGUAGE:C>:-Wno-sign-compare>
  $<$<COMPILE_LANGUAGE:CXX>:-Wno-sign-compare>
)

# =============================================================================
# Zap / Data Model
# =============================================================================

file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/gen/app-zapgen/zapgen/app-templates/zap-generated")
set(_ZAP_FILE ${CHIP_ROOT}/examples/lighting-app/lighting-common/lighting-app.zap)
chip_configure_data_model(app
  INCLUDE_SERVER
  ZAP_FILE ${_ZAP_FILE}
)

# =============================================================================
# Target Include Directories
# =============================================================================

target_include_directories(app PRIVATE
  ${EXAMPLES_PLAT_DIR}/common/route_hook
  ${CHIP_ROOT}/examples/providers
  ${CHIP_ROOT}/zzz_generated/app-common
  ${MATTER_GN_BUILD_DIR}/gen/include
)

if(CONFIG_SHELL STREQUAL "y")
  target_include_directories(app PRIVATE
    ${CHIP_ROOT}/src/lib/shell
    ${CHIP_ROOT}/examples/shell/shell_common/include
  )
endif()

# =============================================================================
# Target Sources
# =============================================================================

target_sources(app PRIVATE
  ${EXAMPLE_DIR}/common/AppTask.cpp
  ${EXAMPLE_DIR}/common/ZclCallbacks.cpp
  ${EXAMPLES_PLAT_DIR}/common/bouffalo_sdk/demo_pwm.c
  ${EXAMPLES_PLAT_DIR}/common/bouffalo_sdk/platform_port.cpp
  ${EXAMPLES_PLAT_DIR}/common/plat/LEDWidget.cpp
  ${EXAMPLES_PLAT_DIR}/common/plat/OTAConfig.cpp
  ${EXAMPLES_PLAT_DIR}/common/bouffalo_sdk/platform.cpp
  ${EXAMPLES_PLAT_DIR}/common/plat/WifiSavedNetwork.cpp
  ${CHIP_ROOT}/examples/providers/DeviceInfoProviderImpl.cpp
)

if(CONFIG_WIFI STREQUAL "y" OR CONFIG_ETHERNET STREQUAL "y")
  target_sources(app PRIVATE
    ${EXAMPLES_PLAT_DIR}/common/route_hook/bflb_route_hook.c
    ${EXAMPLES_PLAT_DIR}/common/route_hook/bflb_route_table.c
  )
endif()

if(CONFIG_CHIP_HEAP_MONITOR STREQUAL "y")
  target_sources(app PRIVATE
    ${EXAMPLES_PLAT_DIR}/common/plat/MemMonitoring.cpp
  )
endif()

if(CONFIG_SHELL STREQUAL "y")
  target_sources(app PRIVATE
    ${CHIP_ROOT}/examples/shell/shell_common/cmd_misc.cpp
    ${CHIP_ROOT}/examples/shell/shell_common/cmd_otcli.cpp
    ${CHIP_ROOT}/examples/shell/shell_common/cmd_server.cpp
    ${CHIP_ROOT}/examples/shell/shell_common/globals.cpp
  )
endif()

# =============================================================================
# Link & Project
# =============================================================================

sdk_set_main_file(${EXAMPLES_PLAT_DIR}/common/plat/main.cpp)
sdk_add_link_libraries(chip)

set(CHIP_PROJECT_NAME "chip-bflb-lighting-example")
project(${CHIP_PROJECT_NAME} C CXX)

target_compile_options(${proj_name}.elf PRIVATE
  $<$<COMPILE_LANGUAGE:CXX>:-std=gnu++17>
)

target_compile_definitions(${proj_name}.elf PRIVATE ${_COMMON_DEFS})

# OTA image packaging (runs on the SDK `combine` target).
bflb_ota_combine(${EXAMPLE_DIR}/bflb)

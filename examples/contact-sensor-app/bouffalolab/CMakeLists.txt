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
get_filename_component(EXAMPLE_DIR      "${CHIP_ROOT}/examples/contact-sensor-app/bouffalolab" REALPATH)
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

# Example-specific include directories (must be after find_package)
sdk_add_include_directories(
  ${CHIP_ROOT}/src/platform/bouffalolab/BFLB
  ${CHIP_ROOT}/src/platform/bouffalolab/common
  ${EXAMPLE_DIR}/bflb
  ${EXAMPLE_DIR}/common
  ${BL_SDK_BASE}/drivers/soc/${CHIP}/std/include
  ${BL_SDK_BASE}/drivers/soc/${CHIP}/std/include/hardware
  ${BL_SDK_BASE}/drivers/sys/${CHIP}
  ${BL_SDK_BASE}/components/wireless/matter/mfd/include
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

# =============================================================================
# WiFi Configuration (only WiFi is supported for BL616 series)
# =============================================================================

if(CONFIG_THREAD STREQUAL "y")
  message(FATAL_ERROR "Thread is not supported for BL616 contact-sensor-app. Use bl702l (iot_sdk) instead.")
endif()
if(CONFIG_ETHERNET STREQUAL "y")
  message(FATAL_ERROR "Ethernet is not supported for BL616 contact-sensor-app.")
endif()

matter_add_gn_arg_bool("chip_enable_wifi"              TRUE)
matter_add_gn_arg_bool("chip_enable_thread"             FALSE)
matter_add_gn_arg_bool("chip_enable_ethernet"           FALSE)

matter_add_flags(-DCHIP_DEVICE_CONFIG_ENABLE_WIFI=1)
sdk_add_compile_definitions(CFG_BL_WIFI_PS_ENABLE=1)
sdk_add_compile_definitions(CFG_BLE_ENABLE)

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
  ${EXAMPLES_PLAT_DIR}/common/bouffalo_sdk
  ${EXAMPLES_PLAT_DIR}/common/plat
  ${EXAMPLE_DIR}/bflb/wifi
  ${EXAMPLES_PLAT_DIR}/common/route_hook
  ${BL_SDK_BASE}/components/os/power_mgmt
)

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
  CHIP_DEVICE_CONFIG_USE_TEST_SETUP_PIN_CODE=20202021
  CHIP_DEVICE_CONFIG_USE_TEST_SETUP_DISCRIMINATOR=3840
  CHIP_UART_BAUDRATE=2000000
  INCLUDE_xSemaphoreGetMutexHolder=1
  CHIP_DEVICE_CONFIG_ENABLE_WIFI=1
  CHIP_DEVICE_CONFIG_ENABLE_CHIPOBLE=1
  BOUFFALOLAB_APP_NAME="chip-contact-sensor-example"
)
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
  $<$<COMPILE_LANGUAGE:CXX>:-Wno-shadow>
  $<$<COMPILE_LANGUAGE:C>:-Wno-sign-compare>
  $<$<COMPILE_LANGUAGE:CXX>:-Wno-sign-compare>
)

# =============================================================================
# Zap / Data Model
# =============================================================================

file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/gen/app-zapgen/zapgen/app-templates/zap-generated")
set(_ZAP_FILE ${CHIP_ROOT}/examples/contact-sensor-app/bouffalolab/data_model/contact-sensor-app-wifi.zap)
chip_configure_data_model(app
  INCLUDE_SERVER
  ZAP_FILE ${_ZAP_FILE}
)

# =============================================================================
# Target Sources
# =============================================================================

target_sources(app PRIVATE
  ${EXAMPLE_DIR}/common/AppTask.cpp
  ${EXAMPLE_DIR}/common/ZclCallbacks.cpp
  ${EXAMPLES_PLAT_DIR}/common/bouffalo_sdk/platform_port.cpp
  ${EXAMPLES_PLAT_DIR}/common/plat/OTAConfig.cpp
  ${EXAMPLES_PLAT_DIR}/common/bouffalo_sdk/platform.cpp
  ${EXAMPLES_PLAT_DIR}/common/plat/WifiSavedNetwork.cpp
  ${CHIP_ROOT}/examples/providers/DeviceInfoProviderImpl.cpp
  ${EXAMPLE_DIR}/bflb/app_pds.cpp
  ${EXAMPLES_PLAT_DIR}/common/route_hook/bflb_route_hook.c
  ${EXAMPLES_PLAT_DIR}/common/route_hook/bflb_route_table.c
)

if(CONFIG_CHIP_HEAP_MONITOR STREQUAL "y")
  target_sources(app PRIVATE
    ${EXAMPLES_PLAT_DIR}/common/plat/MemMonitoring.cpp
  )
endif()

if(CONFIG_SHELL STREQUAL "y")
  target_sources(app PRIVATE
    ${CHIP_ROOT}/examples/shell/shell_common/cmd_misc.cpp
    ${CHIP_ROOT}/examples/shell/shell_common/cmd_server.cpp
    ${CHIP_ROOT}/examples/shell/shell_common/globals.cpp
  )
endif()

# =============================================================================
# Target Include Directories
# =============================================================================

target_include_directories(app PRIVATE
  ${EXAMPLES_PLAT_DIR}/common/route_hook
  ${CHIP_ROOT}/examples/providers
  ${CHIP_ROOT}/zzz_generated/app-common
  ${MATTER_GN_BUILD_DIR}/gen/include
  ${EXAMPLE_DIR}/common
)

if(CONFIG_SHELL STREQUAL "y")
  target_include_directories(app PRIVATE
    ${CHIP_ROOT}/src/lib/shell
    ${CHIP_ROOT}/examples/shell/shell_common/include
  )
endif()

# =============================================================================
# Link & Project
# =============================================================================

sdk_set_main_file(${EXAMPLES_PLAT_DIR}/common/plat/main.cpp)
sdk_add_link_libraries(chip)

set(CHIP_PROJECT_NAME "chip-bflb-contact-sensor-example")
project(${CHIP_PROJECT_NAME} C CXX)

target_compile_options(${proj_name}.elf PRIVATE
  $<$<COMPILE_LANGUAGE:CXX>:-std=gnu++17>
)

target_compile_definitions(${proj_name}.elf PRIVATE ${_COMMON_DEFS})

# OTA image packaging (runs on the SDK `combine` target).
bflb_ota_combine(${EXAMPLE_DIR}/bflb)

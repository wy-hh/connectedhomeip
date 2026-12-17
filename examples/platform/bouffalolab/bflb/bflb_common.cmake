#
#   Copyright (c) 2026 Project CHIP Authors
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

option(BFLB_LTO_OFF
       "Disable Bouffalo SDK LTO paths that fail with the current T-Head GCC toolchain on macOS Apple Silicon"
       ON)

# Matter initializes the board, allocator, and console in platform_port_init()
# before invoking __libc_init_array(). The SDK's generic main wrapper would
# invoke allocating constructors before that initialization, and then again
# from platform_port_init(). Keep the SDK startup/TLS and C++ runtime objects,
# but use Matter's existing post-board constructor initialization for these apps.
function(bflb_defer_constructors_to_platform_init)
  get_target_property(_opts sdk_intf_lib INTERFACE_LINK_OPTIONS)
  if(_opts)
    list(FILTER _opts EXCLUDE REGEX "^-Wl,-wrap,main$")
    set_target_properties(sdk_intf_lib PROPERTIES INTERFACE_LINK_OPTIONS "${_opts}")
  endif()
endfunction()

# Toolchain definitions installed with add_compile_definitions() are directory
# properties, not sdk_intf_lib usage requirements. GN must also see these (in
# particular Picolibc TLS/errno) to use the same FreeRTOS types and libc ABI.
function(bflb_get_sdk_definitions output)
  get_directory_property(_definitions COMPILE_DEFINITIONS)
  get_target_property(_interface_definitions sdk_intf_lib INTERFACE_COMPILE_DEFINITIONS)
  if(_interface_definitions)
    list(APPEND _definitions ${_interface_definitions})
  endif()
  list(REMOVE_DUPLICATES _definitions)
  set(${output} "${_definitions}" PARENT_SCOPE)
endfunction()

# Keep tool selection under CROSS_COMPILE/PATH control, but show the resolved
# tools for both build systems so installation differences are visible.
function(bflb_print_toolchain gn_prefix)
  message(STATUS "Bouffalo SDK C compiler: ${CMAKE_C_COMPILER}")
  message(STATUS "Bouffalo SDK C++ compiler: ${CMAKE_CXX_COMPILER}")
  message(STATUS "Bouffalo SDK archiver: ${CMAKE_AR}")
  message(STATUS "Bouffalo SDK ISA/ABI: ${BFLB_RISCV_ARCH_FLAGS}")
  foreach(_tool gcc g++ ar)
    unset(_bflb_tool CACHE)
    find_program(_bflb_tool NAMES "${gn_prefix}${_tool}")
    if(NOT _bflb_tool)
      message(FATAL_ERROR "Matter GN tool not found: ${gn_prefix}${_tool}")
    endif()
    execute_process(COMMAND "${_bflb_tool}" --version
      OUTPUT_VARIABLE _version OUTPUT_STRIP_TRAILING_WHITESPACE
      RESULT_VARIABLE _result)
    if(NOT _result EQUAL 0)
      message(FATAL_ERROR "Cannot query Matter GN tool: ${_bflb_tool}")
    endif()
    string(REGEX REPLACE "\n.*" "" _version "${_version}")
    message(STATUS "Matter GN ${_tool}: ${_bflb_tool} (${_version})")
  endforeach()
  unset(_bflb_tool CACHE)
endfunction()

function(bflb_remove_lto_option target property)
  get_target_property(_opts ${target} ${property})
  if(_opts)
    list(FILTER _opts EXCLUDE REGEX "^-flto(=.*)?$")
    set_target_properties(${target} PROPERTIES ${property} "${_opts}")
  endif()
endfunction()

macro(bflb_remove_lto)
  if(BFLB_LTO_OFF)
    # The current T-Head GCC 10.2 LTO flow fails on macOS Apple Silicon:
    # - Matter LTO objects fail during static library archiving.
    # - BL616 prebuilt Wi-Fi archives can fail lto-wrapper with
    #   "original not compressed with zstd" at final link.
    # Linux hosts have not reproduced these failures. When the toolchain is
    # updated, disable BFLB_LTO_OFF to restore LTO quickly.
    bflb_remove_lto_option(sdk_intf_lib INTERFACE_COMPILE_OPTIONS)
    bflb_remove_lto_option(sdk_intf_lib INTERFACE_LINK_OPTIONS)

    foreach(_flags_var MATTER_CFLAGS MATTER_CFLAGS_C MATTER_CFLAGS_CC)
      if(DEFINED ${_flags_var})
        list(FILTER ${_flags_var} EXCLUDE REGEX "^-flto(=.*)?$")
      endif()
    endforeach()

    sdk_add_link_options(-fno-use-linker-plugin)
  endif()
endmacro()

# =============================================================================
# Shared Matter-example glue (lighting / contact-sensor). The macros expand
# in the caller's scope, so the MATTER_* variables they set flow on to the
# GN integration; app CMakeLists keep only their own paths, sources, and
# network configuration.
# =============================================================================

# Constructor deferral, GN output isolation, the MFD board directory, and
# the C++ standard / SDK interface-option fixes. Call right after
# find_package(bouffalo_sdk).
macro(bflb_matter_sdk_prelude)
  bflb_defer_constructors_to_platform_init()

  # GN owns only its child directory; SDK configuration remains build-local.
  set(MATTER_GN_BUILD_DIR "${CMAKE_CURRENT_BINARY_DIR}/matter-gn")

  # Use the Matter partition table when factory data is enabled so the SDK
  # post-processing step emits a partition.bin with the MFD partition.
  if(CONFIG_MFD STREQUAL "y")
    get_filename_component(_bl_sdk_base "${BL_SDK_BASE}" REALPATH)
    set(_matter_board_dir "${CMAKE_BINARY_DIR}/matter_board")
    set(_sdk_board_config_dir "${_bl_sdk_base}/bsp/board/${BOARD}/config")
    file(MAKE_DIRECTORY "${_matter_board_dir}/config")
    file(COPY "${_sdk_board_config_dir}/" DESTINATION "${_matter_board_dir}/config")
    file(COPY "${EXAMPLES_PLAT_DIR}/bflb/flash_config/partition_cfg_4M.toml"
         DESTINATION "${_matter_board_dir}/config")
    set_property(GLOBAL PROPERTY FW_TOOL_CUSTOM_BOARD_DIR "${_matter_board_dir}")
  endif()

  # Set C++ standard (app target created by find_package)
  set_property(TARGET app PROPERTY CXX_STANDARD 17)
  set_property(TARGET app PROPERTY CXX_STANDARD_REQUIRED ON)

  # Fix SDK C++11 standard and add custom compile options
  get_target_property(_sdk_iface_opts sdk_intf_lib INTERFACE_COMPILE_OPTIONS)
  if(_sdk_iface_opts)
    list(FILTER _sdk_iface_opts EXCLUDE REGEX "-std=c\\+\\+11")
    set_target_properties(sdk_intf_lib PROPERTIES INTERFACE_COMPILE_OPTIONS "${_sdk_iface_opts}")
  endif()
  sdk_add_compile_options($<$<COMPILE_LANGUAGE:CXX>:-fno-use-cxa-atexit>)
  # The SDK owns startup, TLS initialization and C++ constructor dispatch.
  # Retain its -nostartfiles rather than linking a second toolchain crt0.
endmacro()

# Collect the SDK compile flags/definitions/includes into MATTER_CFLAGS*.
# Definitions need the directory property as well: the toolchain installs
# add_compile_definitions() entries (Picolibc TLS/errno) there, not on
# sdk_intf_lib usage requirements, and GN must see them for the same
# FreeRTOS types and libc ABI.
macro(bflb_collect_sdk_flags)
  get_target_property(_sdk_opts sdk_intf_lib INTERFACE_COMPILE_OPTIONS)
  bflb_get_sdk_definitions(_sdk_defs)
  get_target_property(_sdk_incs sdk_intf_lib INTERFACE_INCLUDE_DIRECTORIES)

  if(_sdk_opts)
    foreach(_flag ${_sdk_opts})
      if(_flag MATCHES "\\$<COMPILE_LANGUAGE:C>:(.+)>")
        list(APPEND MATTER_CFLAGS_C "${CMAKE_MATCH_1}")
      elseif(_flag MATCHES "\\$<COMPILE_LANGUAGE:CXX>:(.+)>")
        list(APPEND MATTER_CFLAGS_CC "${CMAKE_MATCH_1}")
      elseif(NOT _flag MATCHES "\\$<")
        list(APPEND MATTER_CFLAGS "${_flag}")
      endif()
    endforeach()
  endif()

  if(_sdk_defs)
    foreach(_def ${_sdk_defs})
      if(NOT _def MATCHES "\\$<")
        list(APPEND MATTER_CFLAGS "-D${_def}")
      endif()
    endforeach()
  endif()

  if(_sdk_incs)
    foreach(_inc ${_sdk_incs})
      if(NOT _inc MATCHES "\\$<")
        get_filename_component(_abs "${_inc}" ABSOLUTE)
        list(APPEND MATTER_CFLAGS "-I${_abs}")
      endif()
    endforeach()
  endif()

  list(FILTER MATTER_CFLAGS    EXCLUDE REGEX "^-W[^n]|^-Wno-format")
  list(FILTER MATTER_CFLAGS_C  EXCLUDE REGEX "^-W[^n]|^-Wno-format")
  list(FILTER MATTER_CFLAGS_CC EXCLUDE REGEX "^-W[^n]|^-Wno-format")
  list(FILTER MATTER_CFLAGS    EXCLUDE REGEX "^-std=")
  list(FILTER MATTER_CFLAGS_C  EXCLUDE REGEX "^-std=")
  list(FILTER MATTER_CFLAGS_CC EXCLUDE REGEX "^-std=")

  list(FILTER MATTER_CFLAGS    EXCLUDE REGEX "^-Wno-unknown-warning-option$")
  list(FILTER MATTER_CFLAGS_C  EXCLUDE REGEX "^-Wno-unknown-warning-option$")
  list(FILTER MATTER_CFLAGS_CC EXCLUDE REGEX "^-Wno-unknown-warning-option$")

  # GCC 14 diagnoses lwIP NULL checks after separate preprocessing with
  # -save-temps. Keep the SDK's diagnostic option out of Matter compilation.
  foreach(_flags MATTER_CFLAGS MATTER_CFLAGS_C MATTER_CFLAGS_CC)
    list(FILTER ${_flags} EXCLUDE REGEX "^-save-temps(=.*)?$")
  endforeach()
endmacro()

# Base Matter flags and the shared include paths: BFLB device layer, common
# platform glue, and the app's bflb configuration directory.
macro(bflb_matter_base_flags APP_BFLB_DIR)
  matter_add_flags(-DCONFIG_ARCH_RISCV)
  matter_add_flags(-DOTA_AUTO_REBOOT_DELAY=5)
  matter_add_flags(-Wno-conversion)
  matter_add_flags(-Wno-shadow)
  matter_add_flags(-Wno-sign-compare)

  list(APPEND MATTER_CFLAGS_C  -I${CHIP_ROOT}/src/platform/bouffalolab/BFLB)
  list(APPEND MATTER_CFLAGS_CC -I${CHIP_ROOT}/src/platform/bouffalolab/BFLB)
  list(APPEND MATTER_CFLAGS_C  -I${CHIP_ROOT}/src/platform/bouffalolab/common)
  list(APPEND MATTER_CFLAGS_CC -I${CHIP_ROOT}/src/platform/bouffalolab/common)

  list(APPEND MATTER_CFLAGS_C  -I${APP_BFLB_DIR})
  list(APPEND MATTER_CFLAGS_CC -I${APP_BFLB_DIR})
  list(APPEND MATTER_CFLAGS_C  -I${APP_BFLB_DIR}/wifi)
  list(APPEND MATTER_CFLAGS_CC -I${APP_BFLB_DIR}/wifi)

  list(APPEND MATTER_CFLAGS_C  -include ${CMAKE_CURRENT_BINARY_DIR}/generated/autoconfig.h)
  list(APPEND MATTER_CFLAGS_CC -include ${CMAKE_CURRENT_BINARY_DIR}/generated/autoconfig.h)

  list(APPEND MATTER_CFLAGS_C  -UMBEDTLS_NET_C)
  list(APPEND MATTER_CFLAGS_CC -UMBEDTLS_NET_C)

  # The SDK toolchain selects Picolibc (BFLB_USE_PICOLIBC). Expose the POSIX
  # feature macros to the GN compile; BFLB_PICOLIBC_SPECS is not defined by
  # the SDK, so no -specs= flag is added.
  if(BFLB_USE_PICOLIBC)
    matter_add_flags(-D_DEFAULT_SOURCE)
  endif()
endmacro()

# GN arguments shared by the examples: factory data, rotating device id, the
# cross-compilation prefix derived from the SDK-selected compiler, and the
# app project-config include directory.
macro(bflb_gn_args_setup APP_BFLB_DIR)
  matter_add_gn_arg_bool("chip_enable_factory_data" CONFIG_MFD STREQUAL "y")
  matter_add_gn_arg_bool("chip_enable_additional_data_advertising" CONFIG_CHIP_ROTATING_DEVICE_ID STREQUAL "y")
  matter_add_gn_arg_bool("chip_enable_rotating_device_id"          CONFIG_CHIP_ROTATING_DEVICE_ID STREQUAL "y")

  # Use the compiler prefix selected by the SDK toolchain so GN and the final
  # SDK link always use the same compiler family.
  get_filename_component(_bflb_cc_name "${CMAKE_C_COMPILER}" NAME)
  string(REGEX REPLACE "gcc(-.*)?$" "" _bflb_gn_cross_compile "${_bflb_cc_name}")
  bflb_print_toolchain("${_bflb_gn_cross_compile}")
  matter_add_gn_arg_string("cross_compile" "${_bflb_gn_cross_compile}")

  # Mirror the SDK ISA/ABI (BFLB_RISCV_ARCH_FLAGS from the SDK toolchain
  # cmake) into the GN build: libchip objects are linked against SDK objects,
  # and an ABI mismatch (e.g. ilp32f default vs the ilp32d the bl618dg AP
  # requires) crashes at boot with no console output.
  set(_bflb_gn_riscv_arch "")
  set(_bflb_gn_riscv_abi "")
  foreach(_bflb_arch_flag ${BFLB_RISCV_ARCH_FLAGS})
    if(_bflb_arch_flag MATCHES "^-march=(.+)$")
      set(_bflb_gn_riscv_arch "${CMAKE_MATCH_1}")
    elseif(_bflb_arch_flag MATCHES "^-mabi=(.+)$")
      set(_bflb_gn_riscv_abi "${CMAKE_MATCH_1}")
    endif()
  endforeach()
  if(_bflb_gn_riscv_arch)
    matter_add_gn_arg_string("riscv_arch" "${_bflb_gn_riscv_arch}")
  endif()
  if(_bflb_gn_riscv_abi)
    matter_add_gn_arg_string("riscv_abi" "${_bflb_gn_riscv_abi}")
  endif()

  matter_add_gn_arg_list("chip_project_config_include_dirs" "\"${APP_BFLB_DIR}\"")

  bflb_remove_lto()

  matter_common_gn_args(
    DEBUG     FALSE
    LIB_TESTS FALSE
    LIB_SHELL CONFIG_SHELL STREQUAL "y"
  )
endmacro()

# The Matter GN build lives in a child directory so GN owns its build graph
# without sharing the SDK's configuration and CMake output directory.
macro(bflb_matter_gn_build)
  add_subdirectory(${EXAMPLES_PLAT_DIR}/bflb/matter-library ${MATTER_GN_BUILD_DIR})
endmacro()

# OTA image packaging (runs on the SDK `combine` target).
macro(bflb_ota_combine APP_BFLB_DIR)
  add_custom_command(TARGET combine POST_BUILD
    COMMAND ${Python3_EXECUTABLE}
            ${CHIP_ROOT}/scripts/tools/bouffalolab/bouffalolab_ota_image.py
            --mode bouffalo-sdk
            --build-out-dir ${CMAKE_CURRENT_BINARY_DIR}/build_out
            --output-dir ${CMAKE_CURRENT_BINARY_DIR}/build_out
            --project-config ${APP_BFLB_DIR}/CHIPProjectConfig.h
    COMMENT "Generating Bouffalo Matter OTA image")
endmacro()

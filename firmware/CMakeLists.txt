# Pro Controller emulator firmware for the Raspberry Pi Pico / Pico W.
#   cmake -S . -B build && cmake --build build   ->  build/ns_controller_fw.uf2
cmake_minimum_required(VERSION 3.13)

set(PICO_SDK_VERSION 2.3.1)
if (NOT PICO_SDK_PATH AND NOT DEFINED ENV{PICO_SDK_PATH} AND EXISTS $ENV{HOME}/.pico-sdk/sdk/${PICO_SDK_VERSION})
    set(PICO_SDK_PATH $ENV{HOME}/.pico-sdk/sdk/${PICO_SDK_VERSION})
endif ()
if (NOT PICO_BOARD)
    set(PICO_BOARD pico_w)
endif ()

include(pico_sdk_import.cmake)
project(ns_controller_fw C CXX ASM)
set(CMAKE_C_STANDARD 11)
pico_sdk_init()

execute_process(
    COMMAND git describe --always --dirty --exclude */*
    WORKING_DIRECTORY ${CMAKE_CURRENT_LIST_DIR}
    OUTPUT_VARIABLE GIT_DESCRIBE OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
set(FW_VERSION "0.2.0+${GIT_DESCRIBE}")
execute_process(
    COMMAND git rev-parse --short=7 HEAD
    WORKING_DIRECTORY ${CMAKE_CURRENT_LIST_DIR}
    OUTPUT_VARIABLE GIT_HASH OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
if (NOT GIT_HASH)
    set(GIT_HASH 0)
endif ()

# Poll-timing experiments (see README "USB poll timing"). Defaults match a genuine Pro Controller.
set(NSC_EP_IN_INTERVAL_MS 8 CACHE STRING "bInterval of the input (IN) endpoint, in ms (1-255)")
option(NSC_POLL_PROBE "Keep an input report queued at every poll, to measure the host's real poll interval" OFF)
if (NOT NSC_EP_IN_INTERVAL_MS MATCHES "^[0-9]+$" OR NSC_EP_IN_INTERVAL_MS LESS 1 OR NSC_EP_IN_INTERVAL_MS GREATER 255)
    message(FATAL_ERROR "NSC_EP_IN_INTERVAL_MS must be 1-255, not '${NSC_EP_IN_INTERVAL_MS}'")
endif ()

# Test sequences: nxbt-format macros compiled to keyframe tables (BOOTSEL press count = file order).
file(GLOB SEQUENCE_FILES CONFIGURE_DEPENDS ${CMAKE_CURRENT_LIST_DIR}/sequences/*.txt)
list(SORT SEQUENCE_FILES)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
add_custom_command(
    OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/generated/sequences.h
    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/generated
    COMMAND Python3::Interpreter ${CMAKE_CURRENT_LIST_DIR}/tools/macro2c.py
            ${CMAKE_CURRENT_BINARY_DIR}/generated/sequences.h ${SEQUENCE_FILES}
    DEPENDS ${CMAKE_CURRENT_LIST_DIR}/tools/macro2c.py ${SEQUENCE_FILES}
    COMMENT "Compiling test sequences")

add_executable(ns_controller_fw
    src/main.c
    src/bootsel.c
    src/link.c
    src/log.c
    src/player.c
    src/procon.c
    src/procon_data.c
    src/serial.c
    src/usb_descriptors.c
    ${CMAKE_CURRENT_BINARY_DIR}/generated/sequences.h)
target_include_directories(ns_controller_fw PRIVATE src ${CMAKE_CURRENT_BINARY_DIR}/generated)
target_compile_definitions(ns_controller_fw PRIVATE FW_VERSION="${FW_VERSION}" FW_HASH=0x${GIT_HASH}
                           PICO_BOARD="${PICO_BOARD}" EP_IN_INTERVAL_MS=${NSC_EP_IN_INTERVAL_MS}
                           $<$<BOOL:${NSC_POLL_PROBE}>:POLL_PROBE=1>)
target_compile_options(ns_controller_fw PRIVATE -Wall -Wextra)
target_link_libraries(ns_controller_fw PRIVATE pico_stdlib pico_bootrom hardware_uart hardware_watchdog tinyusb_device)
if (PICO_CYW43_SUPPORTED)
    target_link_libraries(ns_controller_fw PRIVATE pico_cyw43_arch_none)
endif ()

# USB belongs to the Switch and UART0 to our own log, so no SDK stdio at all.
pico_enable_stdio_usb(ns_controller_fw 0)
pico_enable_stdio_uart(ns_controller_fw 0)
pico_add_extra_outputs(ns_controller_fw)

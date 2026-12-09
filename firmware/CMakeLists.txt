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

# Optional Bluetooth HID host on core 1 (pairs with a real Pro Controller / 8BitDo). Off by default: the production
# build is unchanged. Needs a wireless board (pico_w, pico2_w) and the SDK's lib/btstack submodule.
option(NS_BT_HOST "Bluetooth HID host on core 1 (experimental)" OFF)
option(NS_BT_PASSTHROUGH "With NS_BT_HOST: forward the Bluetooth controller to the Switch when nothing else drives it" OFF)
if (NS_BT_HOST AND NOT PICO_CYW43_SUPPORTED)
    message(FATAL_ERROR "NS_BT_HOST needs a wireless board (PICO_BOARD=pico_w or pico2_w), not ${PICO_BOARD}")
endif ()
if (NS_BT_PASSTHROUGH AND NOT NS_BT_HOST)
    message(FATAL_ERROR "NS_BT_PASSTHROUGH needs NS_BT_HOST=ON")
endif ()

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
                           PICO_BOARD="${PICO_BOARD}")
target_compile_options(ns_controller_fw PRIVATE -Wall -Wextra)
target_link_libraries(ns_controller_fw PRIVATE pico_stdlib pico_bootrom hardware_uart hardware_watchdog tinyusb_device)
if (NS_BT_HOST)
    target_sources(ns_controller_fw PRIVATE src/bt_host.c src/bt_procon.c)
    # The Wi-Fi side (and lwIP) stays unused, as with pico_cyw43_arch_none
    target_compile_definitions(ns_controller_fw PRIVATE NS_BT_HOST=1 CYW43_LWIP=0)
    if (NS_BT_PASSTHROUGH)
        target_compile_definitions(ns_controller_fw PRIVATE NS_BT_PASSTHROUGH=1)
    endif ()
    # src/ (already on the include path) holds btstack_config.h
    target_link_libraries(ns_controller_fw PRIVATE pico_btstack_classic pico_btstack_cyw43 pico_cyw43_arch_poll
                                                    pico_multicore)
elseif (PICO_CYW43_SUPPORTED)
    target_link_libraries(ns_controller_fw PRIVATE pico_cyw43_arch_none)
endif ()

# USB belongs to the Switch and UART0 to our own log, so no SDK stdio at all.
pico_enable_stdio_usb(ns_controller_fw 0)
pico_enable_stdio_uart(ns_controller_fw 0)
pico_add_extra_outputs(ns_controller_fw)

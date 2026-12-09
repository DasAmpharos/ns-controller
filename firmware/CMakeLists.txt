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

add_executable(ns_controller_fw
    src/main.c
    src/bootsel.c
    src/bt_host.c
    src/gamepad.c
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
if (PICO_CYW43_SUPPORTED)
    # Pico W / Pico 2 W: the wireless chip drives the LED, and its Bluetooth radio pairs with controllers
    # (bt_host.c, configured by src/btstack_config.h). Wi-Fi stays off.
    # Poll mode: the driver and BTstack run only inside cyw43_arch_poll() in bt_host_task(). (pico_cyw43_arch_none
    # runs them from a background interrupt, racing the main loop's state and log buffer.) The SDK only offers
    # pico_cyw43_arch_poll when lwIP is present, so this is that target's recipe without lwIP.
    target_link_libraries(ns_controller_fw PRIVATE pico_cyw43_arch pico_async_context_poll pico_btstack_classic
                          pico_btstack_cyw43)
    target_compile_definitions(ns_controller_fw PRIVATE PICO_CYW43_ARCH_POLL=1 CYW43_LWIP=0)
    target_compile_definitions(ns_controller_fw PRIVATE NSC_BLUETOOTH=1)
endif ()

# USB belongs to the Switch and UART0 to our own log, so no SDK stdio at all.
pico_enable_stdio_usb(ns_controller_fw 0)
pico_enable_stdio_uart(ns_controller_fw 0)
pico_add_extra_outputs(ns_controller_fw)

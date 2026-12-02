cmake_minimum_required(VERSION 3.13)

# == DO NOT EDIT THE FOLLOWING LINES for the Raspberry Pi Pico VS Code Extension to work ==
if(WIN32)
    set(USERHOME $ENV{USERPROFILE})
else()
    set(USERHOME $ENV{HOME})
endif()
set(sdkVersion 2.3.1)
set(toolchainVersion 15_2_Rel1)
set(picotoolVersion 2.3.1)
set(picoVscode ${USERHOME}/.pico-sdk/cmake/pico-vscode.cmake)
if (EXISTS ${picoVscode})
    include(${picoVscode})
endif()
# ====================================================================================

# Build for the Pico W (RP2040 + wireless)
set(PICO_BOARD pico_w)
set(PICO_PLATFORM rp2040)

include(pico_sdk_import.cmake)

project(morse_module C CXX ASM)
set(CMAKE_C_STANDARD 11)

pico_sdk_init()

add_executable(morse_module morse.c)

target_include_directories(morse_module PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}   # protocol.h, lwipopts.h, pt_cornell_rp2040_v1_4.h
)

# pico_cyw43_arch_lwip_threadsafe_background: Wi-Fi + network stack in the background
# pico_rand: random digit when testing without the central
# pico_multicore, hardware_sync: used by the protothreads header
target_link_libraries(morse_module
    pico_stdlib
    pico_rand
    pico_cyw43_arch_lwip_threadsafe_background
    pico_multicore
    hardware_sync
)

pico_enable_stdio_usb(morse_module 1)
pico_enable_stdio_uart(morse_module 0)

pico_add_extra_outputs(morse_module)
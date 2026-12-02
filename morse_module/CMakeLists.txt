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

# pico_rand: random digit each round
# pico_cyw43_arch_none: Wi-Fi chip on (for the onboard LED), no network stack
target_link_libraries(morse_module pico_stdlib pico_rand pico_cyw43_arch_none)

pico_enable_stdio_usb(morse_module 1)
pico_enable_stdio_uart(morse_module 0)

pico_add_extra_outputs(morse_module)
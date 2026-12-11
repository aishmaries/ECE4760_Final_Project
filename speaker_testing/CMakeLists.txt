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

project(speaker_test C CXX ASM)
set(CMAKE_C_STANDARD 11)

pico_sdk_init()

add_executable(speaker_test speaker_test.c)

# hardware_pwm: makes the tones on GP17
target_link_libraries(speaker_test
    pico_stdlib
    hardware_pwm
)

pico_enable_stdio_usb(speaker_test 1)
pico_enable_stdio_uart(speaker_test 0)

pico_add_extra_outputs(speaker_test)
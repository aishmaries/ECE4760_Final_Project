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

project(fuse_module C CXX ASM)
set(CMAKE_C_STANDARD 11)

pico_sdk_init()

add_executable(fuse_module fuse.c pico_servo.c)

target_include_directories(fuse_module PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}   # protocol.h, wifi_config.h, lwipopts.h, pico_servo.h
)

# hardware_pwm + hardware_clocks: servo (pico_servo.c)
# pico_cyw43_arch_lwip_threadsafe_background: Wi-Fi + network stack in the background
target_link_libraries(fuse_module
    pico_stdlib
    hardware_pwm
    hardware_clocks
    pico_cyw43_arch_lwip_threadsafe_background
)

pico_enable_stdio_usb(fuse_module 1)
pico_enable_stdio_uart(fuse_module 0)

pico_add_extra_outputs(fuse_module)

# ---- Servo test (no Wi-Fi): builds build/servo_demo.uf2 alongside the fuse ----
add_executable(servo_demo servo_demo.c pico_servo.c)
target_include_directories(servo_demo PRIVATE ${CMAKE_CURRENT_LIST_DIR})
target_link_libraries(servo_demo
    pico_stdlib
    hardware_pwm
    hardware_clocks
    pico_cyw43_arch_none          # onboard LED only
)
pico_enable_stdio_usb(servo_demo 1)
pico_enable_stdio_uart(servo_demo 0)
pico_add_extra_outputs(servo_demo)

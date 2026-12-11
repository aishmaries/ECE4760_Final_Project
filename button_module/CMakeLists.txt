# Generated Cmake Pico project file

cmake_minimum_required(VERSION 3.13)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Initialise pico_sdk from installed location
# (note this can come from environment, CMake cache etc)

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
set(PICO_BOARD pico_w CACHE STRING "Board type")

# Pull in Raspberry Pi Pico SDK (must be before project)
include(pico_sdk_import.cmake)

project(button_module C CXX ASM)

# Initialise the Raspberry Pi Pico SDK
pico_sdk_init()

# Add executable. Default name is the project name, version 0.1

add_executable(button_module button.c )

pico_set_program_name(button_module "button")
pico_set_program_version(button_module "0.1")

# Modify the below lines to enable/disable output over UART/USB
pico_enable_stdio_uart(button_module 0)
pico_enable_stdio_usb(button_module 1)

# Add the standard library to the build
# pico_cyw43_arch_lwip_threadsafe_background: Wi-Fi + network stack in the background
# pico_rand: random bird and random start time
target_link_libraries(button_module
        pico_stdlib
        pico_rand
        pico_cyw43_arch_lwip_threadsafe_background
        pico_bootsel_via_double_reset)

# Add the standard include files to the build
target_include_directories(button_module PRIVATE
        ${CMAKE_CURRENT_LIST_DIR}   # protocol.h, wifi_config.h, lwipopts.h
)

pico_add_extra_outputs(button_module)

# can flash without bootsel
add_custom_target(flash
    COMMAND picotool load -fx $<TARGET_FILE:button_module>
    DEPENDS button_module
)

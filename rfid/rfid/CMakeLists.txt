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

project(rfid C CXX ASM)

# Initialise the Raspberry Pi Pico SDK
pico_sdk_init()

# Add executable. Default name is the project name, version 0.1

add_executable(rfid rfid.c MFRC522.c)


pico_set_program_name(rfid "rfid")
pico_set_program_version(rfid "0.1")

# Modify the below lines to enable/disable output over UART/USB
pico_enable_stdio_uart(rfid 1)
pico_enable_stdio_usb(rfid 1)

# Add the standard library to the build
target_link_libraries(rfid
        pico_stdlib)

# Add the standard include files to the build
target_include_directories(rfid PRIVATE
        ${CMAKE_CURRENT_LIST_DIR}
)

# Add any user requested libraries
target_link_libraries(rfid 
        hardware_spi
        pico_bootsel_via_double_reset 
        )

pico_add_extra_outputs(rfid)

# ---- RFID module for the game (Wi-Fi + talks to the central) ----
# Builds build/rfid_module.uf2 next to Aish's rfid.uf2 (rfid.c is unchanged).
add_executable(rfid_module rfid_module.c MFRC522.c)
target_include_directories(rfid_module PRIVATE ${CMAKE_CURRENT_LIST_DIR})   # protocol.h, wifi_config.h, lwipopts.h
target_link_libraries(rfid_module
        pico_stdlib
        hardware_spi
        pico_cyw43_arch_lwip_threadsafe_background
)
pico_enable_stdio_uart(rfid_module 0)
pico_enable_stdio_usb(rfid_module 1)
pico_add_extra_outputs(rfid_module)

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

project(bomb_central C CXX ASM)
set(CMAKE_C_STANDARD 11)

pico_sdk_init()

add_executable(central
    central.c
    dhcpserver/dhcpserver.c
)

target_include_directories(central PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}              # protocol.h, lwipopts.h
    ${CMAKE_CURRENT_LIST_DIR}/dhcpserver
)

# threadsafe_background: the Wi-Fi chip is serviced automatically in the
# background, so it doesn't interfere with protothreads or your own loops.
target_link_libraries(central
    pico_stdlib
    pico_cyw43_arch_lwip_threadsafe_background
    pico_bootsel_via_double_reset
)

pico_enable_stdio_usb(central 1)
pico_enable_stdio_uart(central 0)

pico_add_extra_outputs(central)

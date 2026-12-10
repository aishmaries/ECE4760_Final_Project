cmake_minimum_required(VERSION 3.13)

set(PICO_BOARD pico_w CACHE STRING "Board type")   # add this

include(pico_sdk_import.cmake)

project(LCD C CXX ASM)                             # was LCD-project

pico_sdk_init()

add_executable(LCD)


pico_enable_stdio_uart(LCD 0)
pico_enable_stdio_usb(LCD 1)

pico_generate_pio_header(LCD ${CMAKE_CURRENT_LIST_DIR}/SPIPIO.pio)

target_sources(LCD PRIVATE TFT_PIO.c TFTMaster.c glcdfont.c pcb_lcd_smaller.c)
#target_sources(LCD PRIVATE joystick.c)

target_link_libraries(LCD PRIVATE pico_stdlib 
                                    hardware_gpio 
                                    pico_time 
                                    hardware_pio 
                                    hardware_pwm 
                                    hardware_irq
                                    hardware_adc
                                    )

pico_add_extra_outputs(LCD)

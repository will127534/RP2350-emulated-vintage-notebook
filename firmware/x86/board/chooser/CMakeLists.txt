# The chooser: a small program at 10fe0000 that starts the Mac or the PC. python chooser/dual.py build
cmake_minimum_required(VERSION 3.13)
set(PICO_BOARD vintage_notebook_rp2350b CACHE STRING "")
set(PICO_BOARD_HEADER_DIRS ${CMAKE_CURRENT_LIST_DIR}/..)
include(../pico_sdk_import.cmake)
project(chooser C CXX ASM)
set(CMAKE_C_STANDARD 11)
pico_sdk_init()
set(P ${CMAKE_CURRENT_LIST_DIR}/../panel)
add_executable(chooser chooser.c ../rp2_psram.c ${P}/panel.c ${P}/video_ls060.c ${P}/power_monitor.c)
pico_add_linker_script_override_path(chooser ${CMAKE_CURRENT_LIST_DIR} FILES pico_flash_region.ld)
target_include_directories(chooser PRIVATE ${CMAKE_CURRENT_LIST_DIR} ${CMAKE_CURRENT_LIST_DIR}/.. ${P})
target_compile_definitions(chooser PRIVATE DISP_WIDTH=800 DISP_HEIGHT=600 PICO_UMAC_SYS_CLOCK_KHZ=300000 PICO_UMAC_LCD_PIO_TARGET_HZ=15000000)	# as pcboot's
target_link_options(chooser PRIVATE -Wl,--undefined=chooser_entry)
pico_generate_pio_header(chooser ${P}/lcd_ls060.pio)
target_link_libraries(chooser pico_stdlib hardware_vreg hardware_clocks hardware_i2c hardware_flash hardware_xip_cache hardware_pio hardware_dma
  hardware_adc hardware_watchdog hardware_irq)
pico_enable_stdio_uart(chooser 0)
pico_enable_stdio_usb(chooser 0)

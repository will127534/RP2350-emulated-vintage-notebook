# Virtual notebook board: the pico-mac firmware built for the PC (Windows, MSYS2 UCRT64 GCC) against the
# stand-in SDK in sim/include, linked with the board simulator (sim/hal) and device models (sim/models).
# Built by sim/run_sim.py; see sim/README.md.
cmake_minimum_required(VERSION 3.13)
project(vboard C)

set(SIM_BOARD vintage_notebook_rp2350b CACHE STRING "board header in ../boards")
set(PICO_SDK_PATH "" CACHE PATH "Pico SDK (register headers, TinyUSB headers)")
set(PIOASM pioasm CACHE FILEPATH "pioasm")
set(MEMSIZE 4096 CACHE STRING "Mac RAM in KB (the Pi build uses 4096)")

set(FW ${CMAKE_CURRENT_LIST_DIR}/..)
set(UMAC ${FW}/external/umac)
set(MUSASHI ${UMAC}/external/Musashi)

# PIO programs -> headers, with the same pioasm the firmware build uses
foreach(p lcd_ls060 i2s_audio)
  add_custom_command(OUTPUT ${CMAKE_BINARY_DIR}/${p}.pio.h
    COMMAND ${PIOASM} -o c-sdk ${FW}/src/${p}.pio ${CMAKE_BINARY_DIR}/${p}.pio.h
    DEPENDS ${FW}/src/${p}.pio)
endforeach()

add_executable(vboard
  ${FW}/src/main.c ${FW}/src/video_ls060.c ${FW}/src/audio.c ${FW}/src/hid.c ${FW}/src/kbd.c
  ${FW}/src/boot_splash.c ${FW}/src/rp2_psram.c ${FW}/src/rv3028.c ${FW}/src/power_monitor.c
  ${UMAC}/src/disc.c ${UMAC}/src/main.c ${UMAC}/src/rom.c ${UMAC}/src/scc.c ${UMAC}/src/via.c
  ${MUSASHI}/m68kcpu.c ${MUSASHI}/m68kdasm.c ${MUSASHI}/m68kops.c ${MUSASHI}/softfloat/softfloat.c
  hal/sim_core.c hal/sim_gpio.c hal/sim_periph.c hal/sim_wiring.c hal/sim_tusb.c hal/sim_main.c
  hal/sim_pio.c hal/sim_dma.c
  models/panel_ls060.c models/codec_aic3100.c
  ${CMAKE_BINARY_DIR}/lcd_ls060.pio.h ${CMAKE_BINARY_DIR}/i2s_audio.pio.h)

# the firmware's main() runs on core 0 from the simulator's main()
set_source_files_properties(${FW}/src/main.c PROPERTIES COMPILE_DEFINITIONS main=firmware_main)

target_include_directories(vboard PRIVATE
  ${CMAKE_CURRENT_LIST_DIR}/include ${CMAKE_CURRENT_LIST_DIR}/hal ${CMAKE_CURRENT_LIST_DIR}/models
  ${FW}/include ${UMAC}/include ${MUSASHI} ${FW}/incbin ${FW} ${CMAKE_BINARY_DIR}
  ${PICO_SDK_PATH}/src/rp2350/hardware_regs/include
  ${PICO_SDK_PATH}/lib/tinyusb/src)

# LCD PIO clock as the firmware CMakeLists.txt sets it per board (15 MHz on
# the notebook for the LS060 tCYCW >= 250 ns; the eval board keeps 40 MHz).
if(SIM_BOARD STREQUAL "vintage_notebook_rp2350b")
  set(SIM_LCD_PIO_HZ 15000000)
else()
  set(SIM_LCD_PIO_HZ 40000000)
endif()
target_compile_definitions(vboard PRIVATE
  PICO_SIM=1 PICO=1 "MUSASHI_CNF=\"../include/m68kconf.h\"" UMAC_MEMSIZE=${MEMSIZE}
  "SIM_BOARD_HEADER=\"boards/${SIM_BOARD}.h\"" "SIM_BOARD_NAME=\"${SIM_BOARD}\""
  PICO_RP2350A=0 USE_PSRAM=1 USE_I2S_AUDIO=1 DISP_WIDTH=800 DISP_HEIGHT=600 GPIO_VID_BASE=18
  PICO_UMAC_USE_SHARP_LCD=1 PICO_UMAC_USE_USB_CDC_CONSOLE=0 PICO_UMAC_SYS_CLOCK_KHZ=300000
  PICO_UMAC_PSRAM_TARGET_SCK_HZ=100000000 PICO_UMAC_FLASH_TARGET_SCK_HZ=100000000
  PICO_UMAC_VREG_VOLTAGE=VREG_VOLTAGE_1_10 PICO_UMAC_LCD_PIO_TARGET_HZ=${SIM_LCD_PIO_HZ}
  PICO_UMAC_PSRAM_STRESS_BOOT=0 PICO_UMAC_PSRAM_STRESS_BOOT_MS=30000
  CFG_TUSB_MCU=OPT_MCU_NONE CFG_TUSB_OS=OPT_OS_NONE CFG_TUSB_DEBUG=0)

target_compile_options(vboard PRIVATE -std=gnu11 -O2 -g -fno-strict-aliasing -Wno-unused-parameter
  -Wno-unused-function -Wno-unused-variable -Wno-sign-compare -Wno-pointer-sign)
target_link_libraries(vboard PRIVATE png z winmm)

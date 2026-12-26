# CMakeLists
#
# MIT License
#
# Copyright (c) 2021, 2024 Matt Evans
#
# Permission is hereby granted, free of charge, to any person obtaining a copy
# of this software and associated documentation files (the "Software"), to deal
# in the Software without restriction, including without limitation the rights
# to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
# copies of the Software, and to permit persons to whom the Software is
# furnished to do so, subject to the following conditions:
#
# The above copyright notice and this permission notice shall be included in all
# copies or substantial portions of the Software.
#
# THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
# IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
# FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
# AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
# LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
# OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
# SOFTWARE.
#
#
cmake_minimum_required(VERSION 3.13)

# Options that should be defined when initialising the build
# directory with cmake, e.g. "cmake .. -DOPTION=true":
#

set(PICO_BOARD_HEADER_DIRS ${CMAKE_CURRENT_LIST_DIR}/boards)
if (NOT DEFINED PICO_BOARD)
   set(PICO_BOARD emulate_mac_rp2350b CACHE STRING "Pico SDK board name")
endif()

option(USE_SD "Build in SD support" OFF)
# SD SPI pins (SPI0). Notebook mainboard: microSD CLK 34 (SPI0 SCK), CMD 35 (SPI0 TX), D0 36 (SPI0 RX), D3 39 (CS),
# as in docs/pinmap.md; the old 2/3/4/5 defaults collide with I2C0 on GPIO4/5 there.
if (PICO_BOARD STREQUAL "vintage_notebook_rp2350b")
   set(SD_TX_DEFAULT 35)
   set(SD_RX_DEFAULT 36)
   set(SD_SCK_DEFAULT 34)
   set(SD_CS_DEFAULT 39)
else()
   set(SD_TX_DEFAULT 3)
   set(SD_RX_DEFAULT 4)
   set(SD_SCK_DEFAULT 2)
   set(SD_CS_DEFAULT 5)
endif()
set(SD_TX ${SD_TX_DEFAULT} CACHE STRING "SD SPI TX pin")
set(SD_RX ${SD_RX_DEFAULT} CACHE STRING "SD SPI RX pin")
set(SD_SCK ${SD_SCK_DEFAULT} CACHE STRING "SD SPI SCK pin")
set(SD_CS ${SD_CS_DEFAULT} CACHE STRING "SD SPI CS pin")
set(SD_MHZ_DEFAULT 5)
if (PICO_BOARD STREQUAL "vintage_notebook_rp2350b")
   set(SD_MHZ_DEFAULT 25)       # 2026-12-21: 5 MHz gave 0.3 MB/s; 12 MHz cost the emulator core 12 % while a film played from the card. Reads are CRC-checked.
endif()
set(SD_MHZ ${SD_MHZ_DEFAULT} CACHE STRING "SD SPI speed in MHz")
option(USE_VGA_RES "Video uses VGA (640x480) resolution" OFF)
set(VIDEO_PIN 18 CACHE STRING "Video GPIO base pin (followed by VS, CLK, HS)")
set(USE_SHARP_LCD_DEFAULT OFF)
set(USE_PSRAM_DEFAULT OFF)
set(USE_USB_MSC_STORAGE_DEFAULT OFF)
set(USE_I2S_AUDIO_DEFAULT OFF)
if (PICO_BOARD STREQUAL "emulate_mac_rp2350b" OR PICO_BOARD STREQUAL "vintage_notebook_rp2350b")
   set(USE_SHARP_LCD_DEFAULT ON)
   set(USE_PSRAM_DEFAULT ON)
   set(USE_I2S_AUDIO_DEFAULT ON)
endif()
option(USE_SHARP_LCD "Build for the Sharp LS060S2UD01 parallel LCD" ${USE_SHARP_LCD_DEFAULT})
option(USE_PSRAM "Use external PSRAM for Macintosh RAM" ${USE_PSRAM_DEFAULT})
option(USE_USB_CDC_CONSOLE "Enable USB CDC device mode alongside TinyUSB host HID" OFF)
# Notebook: a USB device on port A on request (usb_device_request in src/main.c): serial console, reset interface and
# the microSD card as a drive. Host stays the default.
if (PICO_BOARD STREQUAL "vintage_notebook_rp2350b")
   set(USE_USB_DEVICE_SD_DEFAULT ON)
else()
   set(USE_USB_DEVICE_SD_DEFAULT OFF)
endif()
option(USE_USB_DEVICE_SD "USB device mode on request with the SD card as a drive" ${USE_USB_DEVICE_SD_DEFAULT})
if (USE_USB_DEVICE_SD)
   set(USE_USB_CDC_CONSOLE ON)
endif()
option(USE_USB_MSC_STORAGE "Load umac0*.img from a FAT USB mass-storage device in host mode" ${USE_USB_MSC_STORAGE_DEFAULT})
option(USE_I2S_AUDIO "Enable Macintosh audio output via TLV320AIC3100 over I2S" ${USE_I2S_AUDIO_DEFAULT})
set(PICO_UMAC_SYS_CLOCK_KHZ 300000 CACHE STRING "clk_sys frequency for the firmware")
set(PICO_UMAC_PSRAM_TARGET_SCK_HZ 100000000 CACHE STRING "Maximum requested QMI SCK frequency for PSRAM")
set(PICO_UMAC_FLASH_TARGET_SCK_HZ 100000000 CACHE STRING "Maximum requested QMI SCK frequency for flash XIP")
# Notebook board, measured 2026-12-18 on the first board at 300 MHz: core 1 crashes within seconds at 1.10 V (4 of 4 boots),
# none in 12 boots at 1.15 / 1.20 / 1.25 V. 1.20 V = one step of margin. The eval board keeps its proven 1.10 V.
if (PICO_BOARD STREQUAL "vintage_notebook_rp2350b")
   set(PICO_UMAC_VREG_VOLTAGE_DEFAULT VREG_VOLTAGE_1_20)
else()
   set(PICO_UMAC_VREG_VOLTAGE_DEFAULT VREG_VOLTAGE_1_10)
endif()
set(PICO_UMAC_VREG_VOLTAGE ${PICO_UMAC_VREG_VOLTAGE_DEFAULT} CACHE STRING "Core VREG setting, e.g. VREG_VOLTAGE_1_20")
# 4 PIO cycles per byte. LS060S2UD01 Table 7-1: tCYCW >= 250 ns (normal mode; FLOAD rows do not list 8-bit 1 bpp).
# 15 MHz = 300 MHz / 20 (integer divider) -> 266.7 ns per byte, 16 ms per 60000-byte frame. The eval board keeps
# its 40 MHz baseline (100 ns, out of spec but proven on that board).
if (PICO_BOARD STREQUAL "vintage_notebook_rp2350b")
   set(PICO_UMAC_LCD_PIO_TARGET_HZ_DEFAULT 15000000)
else()
   set(PICO_UMAC_LCD_PIO_TARGET_HZ_DEFAULT 40000000)
endif()
set(PICO_UMAC_LCD_PIO_TARGET_HZ ${PICO_UMAC_LCD_PIO_TARGET_HZ_DEFAULT} CACHE STRING "LS060 8-bit PIO clock target Hz")
option(PICO_UMAC_PSRAM_STRESS_BOOT "Run a destructive PSRAM stress test before booting the Mac" OFF)
set(PICO_UMAC_PSRAM_STRESS_BOOT_MS 30000 CACHE STRING "PSRAM boot stress duration in milliseconds")
option(BUILD_PSRAM_PROBE "Build the standalone PSRAM/sysclk sweep firmware" ON)
set(PICO_PSRAM_PROBE_QUICK_MS 2000 CACHE STRING "Per-candidate PSRAM probe duration in milliseconds")
set(PICO_PSRAM_PROBE_CONFIRM_MS 60000 CACHE STRING "Best-candidate PSRAM probe confirmation duration in milliseconds")
set(PICO_PSRAM_PROBE_MIN_SYS_KHZ 150000 CACHE STRING "Minimum sysclk tested by psram_probe")
set(PICO_PSRAM_PROBE_MAX_SYS_KHZ 300000 CACHE STRING "Maximum sysclk tested by psram_probe")
option(PICO_PSRAM_PROBE_FLASH_PRESSURE "Add XIP flash read/execute pressure during the PSRAM probe" ON)
set(USB_TINYUSB_DEBUG_LEVEL 0 CACHE STRING "TinyUSB debug log level" FORCE)

set(UMAC_DISP_WIDTH_DEFAULT 512)
set(UMAC_DISP_HEIGHT_DEFAULT 342)
if (USE_VGA_RES)
   set(UMAC_DISP_WIDTH_DEFAULT 640)
   set(UMAC_DISP_HEIGHT_DEFAULT 480)
endif()
if (USE_SHARP_LCD)
   set(UMAC_DISP_WIDTH_DEFAULT 800)
   set(UMAC_DISP_HEIGHT_DEFAULT 600)
endif()
# UMAC_PB100: a PowerBook 100 (umac src/pb100.c) instead of the Mac Plus. 8 MB with nothing moved, the Mac's own power manager
# for battery, keyboard and trackball. Its picture is 800x600 by a table of ROM changes (pb_screen_patch in pb100.c), or the
# machine's own 640x400 centred on the panel (-DUMAC_DISP_WIDTH=640 -DUMAC_DISP_HEIGHT=400). ROM and start-up disk come from
# incbin_pb100/: tools/mk_pb100_incbin.py makes them from your ROM file and start-up disk image, and its --size must be
# the picture size built here (the ROM is in flash and cannot be changed at run time).
option(UMAC_PB100 "Emulate a PowerBook 100 instead of a Mac Plus" OFF)
if (UMAC_PB100 AND NOT USE_SHARP_LCD)
   set(UMAC_DISP_WIDTH_DEFAULT 640)
   set(UMAC_DISP_HEIGHT_DEFAULT 400)
endif()
set(UMAC_DISP_WIDTH ${UMAC_DISP_WIDTH_DEFAULT} CACHE STRING "Emulated Macintosh framebuffer width")
set(UMAC_DISP_HEIGHT ${UMAC_DISP_HEIGHT_DEFAULT} CACHE STRING "Emulated Macintosh framebuffer height")

# See below, -DMEMSIZE=<size in KB> will configure umac's memory size,
# overriding defaults.

# initialize the SDK based on PICO_SDK_PATH
# note: this must happen before project()
include(pico_sdk_import.cmake)

project(firmware)

# initialize the Raspberry Pi Pico SDK
pico_sdk_init()

# For TUSB host stuff:
set(FAMILY rp2040)
set(BOARD raspberry_pi_pico)

set(TINYUSB_PATH ${PICO_SDK_PATH}/lib/tinyusb)

# umac subproject (and Musashi sub-subproject)
set(UMAC_PATH ${CMAKE_CURRENT_SOURCE_DIR}/external/umac)
set(UMAC_MUSASHI_PATH ${UMAC_PATH}/external/Musashi)
set(UMAC_INCLUDE_PATHS ${UMAC_PATH}/include ${UMAC_MUSASHI_PATH})

# This isn't very nice, but hey it's Sunday :p
if (UMAC_PB100)
   set(UMAC_MACHINE_SOURCES ${UMAC_PATH}/src/pb100.c)
   add_compile_definitions(UMAC_PB100=1 PB_WIDTH=${UMAC_DISP_WIDTH} PB_HEIGHT=${UMAC_DISP_HEIGHT})
else()
   set(UMAC_MACHINE_SOURCES ${UMAC_PATH}/src/main.c ${UMAC_PATH}/src/rom.c)
endif()
set(UMAC_SOURCES
  ${UMAC_PATH}/src/disc.c
  ${UMAC_MACHINE_SOURCES}
  ${UMAC_PATH}/src/scc.c
  ${UMAC_PATH}/src/via.c
  ${UMAC_MUSASHI_PATH}/m68kcpu.c
  ${UMAC_MUSASHI_PATH}/m68kdasm.c
  ${UMAC_MUSASHI_PATH}/m68kops_packed.c
  ${UMAC_MUSASHI_PATH}/softfloat/softfloat.c
  )

set(MEMSIZE_DEFAULT 128)
if (USE_PSRAM)
   set(MEMSIZE_DEFAULT 1024)
endif()
if (USE_PSRAM AND PICO_BOARD STREQUAL "vintage_notebook_rp2350b")
   # 16 MB PSRAM fitted. 8192 is past a real Plus's 4 MB: the ROM moves to 0x800000 (umac include/machw.h, src/rom.c) and
   # the disk in incbin/umac-disc.h must be the one made by tools/relocate_rom_refs.py
   # (a System 7.0.1 disk moved for 8 MB), and the ROM in incbin/umac-rom.h the one patched for 8 MB
   # (made by tools/mkrom.c). With MEMSIZE=4096 embed
   # the unmoved disk and the ROM patched for 4 MB instead. None of these files is in the repository.
   set(MEMSIZE_DEFAULT 8192)
endif()
set(MEMSIZE ${MEMSIZE_DEFAULT} CACHE STRING "Memory size, in KB")
set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -O3 -DPICO -DMUSASHI_CNF=\\\"../include/m68kconf.h\\\" -DUMAC_MEMSIZE=${MEMSIZE}")
add_compile_definitions(USE_PSRAM=$<BOOL:${USE_PSRAM}>)

if (USE_SD AND USE_USB_MSC_STORAGE)
   message(FATAL_ERROR "USE_SD and USE_USB_MSC_STORAGE cannot currently be enabled together")
endif()

if (USE_PSRAM)
   set(EXTRA_PSRAM_SRC src/rp2_psram.c)
endif()

if (PICO_BOARD STREQUAL "vintage_notebook_rp2350b")
   set(EXTRA_BOARD_SRC src/rv3028.c src/power_monitor.c src/menubar_battery.c src/trackpad.c src/kbd_dfu.c src/kbd_i2c.c)
   set(EXTRA_WIFI_LIB hardware_uart)
endif()

# USE_SD_DISKS: disk image files on the microSD card as extra Mac disks (src/sd_disks.c); the Mac still starts from flash.
# USE_SD is the older choice: start the Mac from umac0*.img on the card.
set(USE_SD_DISKS_DEFAULT OFF)
if (PICO_BOARD STREQUAL "vintage_notebook_rp2350b")
   set(USE_SD_DISKS_DEFAULT ON)
endif()
option(USE_SD_DISKS "Mount disk image files on the SD card as extra Mac disks" ${USE_SD_DISKS_DEFAULT})
if (USE_SD AND USE_SD_DISKS)
   message(FATAL_ERROR "USE_SD and USE_SD_DISKS cannot be enabled together")
endif()
if (USE_SD OR USE_SD_DISKS)
   set(FF_DISABLE_RTC ${PICO_RP2350})  # RP2350 doesn't have RTC, so disable it
   add_subdirectory(external/no-OS-FatFS-SD-SPI-RPi-Pico/FatFs_SPI build)
   set(EXTRA_SD_SRC src/sd_hw_config.c)
   set(EXTRA_SD_LIB FatFs_SPI)
   add_compile_definitions(SD_TX=${SD_TX} SD_RX=${SD_RX} SD_SCK=${SD_SCK} SD_CS=${SD_CS} SD_MHZ=${SD_MHZ})
endif()
if (USE_SD)
   add_compile_definitions(USE_SD=1)
endif()
if (USE_SD_DISKS)
   add_compile_definitions(USE_SD_DISKS=1)
   list(APPEND EXTRA_SD_SRC src/sd_disks.c src/disk_image_layout.c)
endif()

if (USE_USB_MSC_STORAGE)
   set(FATFS_PATH ${CMAKE_CURRENT_SOURCE_DIR}/external/no-OS-FatFS-SD-SPI-RPi-Pico/FatFs_SPI)
   set(EXTRA_USB_MSC_SRC
     src/usb_msc_storage.c
     ${FATFS_PATH}/ff15/source/ffsystem.c
     ${FATFS_PATH}/ff15/source/ffunicode.c
     ${FATFS_PATH}/ff15/source/ff.c
     ${FATFS_PATH}/src/f_util.c
     )
   add_compile_definitions(USE_USB_MSC_STORAGE=1 FF_FS_NORTC=1)
endif()

if (USE_I2S_AUDIO)
   add_compile_definitions(USE_I2S_AUDIO=1)
   set(AUDIO_SOURCE src/audio.c)
endif()

if ((UMAC_DISP_WIDTH EQUAL 640) AND (UMAC_DISP_HEIGHT EQUAL 480))
   add_compile_definitions(USE_VGA_RES=1)
endif()
add_compile_definitions(DISP_WIDTH=${UMAC_DISP_WIDTH})
add_compile_definitions(DISP_HEIGHT=${UMAC_DISP_HEIGHT})
add_compile_definitions(GPIO_VID_BASE=${VIDEO_PIN})
add_compile_definitions(PICO_UMAC_USE_SHARP_LCD=$<BOOL:${USE_SHARP_LCD}>)
add_compile_definitions(PICO_UMAC_USE_USB_CDC_CONSOLE=$<BOOL:${USE_USB_CDC_CONSOLE}>)
add_compile_definitions(PICO_UMAC_USB_DEVICE_SD=$<BOOL:${USE_USB_DEVICE_SD}>)
add_compile_definitions(PICO_UMAC_SYS_CLOCK_KHZ=${PICO_UMAC_SYS_CLOCK_KHZ})
add_compile_definitions(PICO_UMAC_PSRAM_TARGET_SCK_HZ=${PICO_UMAC_PSRAM_TARGET_SCK_HZ})
add_compile_definitions(PICO_UMAC_FLASH_TARGET_SCK_HZ=${PICO_UMAC_FLASH_TARGET_SCK_HZ})
add_compile_definitions(PICO_UMAC_VREG_VOLTAGE=${PICO_UMAC_VREG_VOLTAGE})
add_compile_definitions(PICO_UMAC_LCD_PIO_TARGET_HZ=${PICO_UMAC_LCD_PIO_TARGET_HZ})
add_compile_definitions(PICO_UMAC_PSRAM_STRESS_BOOT=$<BOOL:${PICO_UMAC_PSRAM_STRESS_BOOT}>)
add_compile_definitions(PICO_UMAC_PSRAM_STRESS_BOOT_MS=${PICO_UMAC_PSRAM_STRESS_BOOT_MS})
add_compile_definitions(CFG_TUSB_DEBUG=${USB_TINYUSB_DEBUG_LEVEL})

set(HID_SOURCE src/hid.c)
set(EXTRA_USB_LIBS tinyusb_host tinyusb_board)
if (USE_USB_CDC_CONSOLE)
   list(APPEND EXTRA_USB_LIBS tinyusb_device)
   set(EXTRA_USB_SRC
     src/usb_cdc_stdio.c
    src/usb_descriptors.c
    src/usb_reset_interface.c
     )
   if (USE_USB_DEVICE_SD)
      list(APPEND EXTRA_USB_SRC src/usb_msc_sd.c)
   endif()
endif()

if (USE_SHARP_LCD)
   set(VIDEO_SOURCE src/video_ls060.c)
else()
   set(VIDEO_SOURCE src/video.c)
endif()

if (TARGET tinyusb_device)
  add_executable(firmware
    src/main.c
    src/boot_splash.c
    ${VIDEO_SOURCE}
    ${AUDIO_SOURCE}
    ${EXTRA_PSRAM_SRC}
    src/kbd.c
    ${HID_SOURCE}
    ${EXTRA_USB_SRC}
    ${EXTRA_USB_MSC_SRC}
    ${EXTRA_SD_SRC}
    ${EXTRA_BOARD_SRC}
    src/wifi_link.c
    src/settings_service.c
    src/disc_overlay.c

    ${UMAC_SOURCES}
    )

  # The umac sources need to prepare Musashi (some sources are generated):
  add_custom_command(OUTPUT ${UMAC_MUSASHI_PATH}/m68kops.c
    COMMAND echo "*** Preparing umac source ***"
    COMMAND make -C ${UMAC_PATH} prepare
    )
  find_package(Python3 REQUIRED COMPONENTS Interpreter)
  add_custom_command(OUTPUT ${UMAC_MUSASHI_PATH}/m68kdispatch.h
    COMMAND ${Python3_EXECUTABLE} ${UMAC_MUSASHI_PATH}/gen_dispatch.py ${UMAC_MUSASHI_PATH}/m68kops.c ${UMAC_MUSASHI_PATH}/m68kdispatch.h
    DEPENDS ${UMAC_MUSASHI_PATH}/m68kops.c ${UMAC_MUSASHI_PATH}/gen_dispatch.py
    )
  set_source_files_properties(${UMAC_MUSASHI_PATH}/m68kops_packed.c PROPERTIES
    OBJECT_DEPENDS "${UMAC_MUSASHI_PATH}/m68kdispatch.h;${UMAC_MUSASHI_PATH}/m68kops.c")
  if (PICO_BOARD STREQUAL "vintage_notebook_rp2350b")
    # UMAC_FAST: short paths for plain RAM accesses in the CPU core (umac include/machw.h). 0 = the old code,
    # 1 = in the CPU loop, the memory routines and for operand words, 2 = also inside every opcode handler
    # (34 KB more on-chip memory, about 9 % more speed).
    set(UMAC_FAST 2 CACHE STRING "umac CPU short paths: 0, 1 or 2")
    target_compile_definitions(firmware PRIVATE M68K_PACKED_DISPATCH=1 UMAC_FAST=${UMAC_FAST})
    if (USE_PSRAM)
      target_compile_definitions(firmware PRIVATE UMAC_RAM_FIXED_BASE=0x11000000)   # PSRAM_LOCATION, rp2_psram.h
    endif()
  endif()
  add_custom_target(prepare_umac
    DEPENDS ${UMAC_MUSASHI_PATH}/m68kops.c ${UMAC_MUSASHI_PATH}/m68kdispatch.h
    )
  add_dependencies(firmware prepare_umac)

  target_link_libraries(firmware
    pico_stdlib
    pico_multicore
    ${EXTRA_USB_LIBS}
    hardware_adc
    hardware_dma
    hardware_i2c
    hardware_pwm
    hardware_pio
    hardware_sync
    ${EXTRA_SD_LIB}
    ${EXTRA_WIFI_LIB}
    )

  target_include_directories(firmware PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/include
    ${TINYUSB_PATH}/hw
    ${TINYUSB_PATH}/src
    ${UMAC_INCLUDE_PATHS}
    $<$<BOOL:${UMAC_PB100}>:${CMAKE_CURRENT_LIST_DIR}/incbin_pb100>
    incbin
    )

  if (USE_USB_MSC_STORAGE)
    target_include_directories(firmware PRIVATE
      ${FATFS_PATH}/ff15/source
      ${FATFS_PATH}/include
      )
  endif()

  pico_generate_pio_header(firmware ${CMAKE_CURRENT_LIST_DIR}/src/pio_video.pio)
  if (USE_I2S_AUDIO)
    pico_generate_pio_header(firmware ${CMAKE_CURRENT_LIST_DIR}/src/i2s_audio.pio)
  endif()
  if (USE_SHARP_LCD)
    pico_generate_pio_header(firmware ${CMAKE_CURRENT_LIST_DIR}/src/lcd_ls060.pio)
  endif()

  pico_enable_stdio_uart(firmware 1)
  pico_enable_stdio_usb(firmware 0)

  # Needed for UF2:
  pico_add_extra_outputs(firmware)

elseif(PICO_ON_DEVICE)
   message(WARNING "not building firmware because TinyUSB submodule is not initialized in the SDK")
endif()

if (PICO_ON_DEVICE AND USE_PSRAM AND BUILD_PSRAM_PROBE)
  add_executable(psram_probe
    src/psram_probe.c
    src/rp2_psram.c
    )

  target_link_libraries(psram_probe
    pico_stdlib
    pico_multicore
    hardware_sync
    )

  target_include_directories(psram_probe PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/include
    )

  target_compile_definitions(psram_probe PRIVATE
    PICO_UMAC_PSRAM_TARGET_SCK_HZ=${PICO_UMAC_PSRAM_TARGET_SCK_HZ}
    PICO_UMAC_FLASH_TARGET_SCK_HZ=${PICO_UMAC_FLASH_TARGET_SCK_HZ}
    PICO_UMAC_VREG_VOLTAGE=${PICO_UMAC_VREG_VOLTAGE}
    PICO_PSRAM_PROBE_QUICK_MS=${PICO_PSRAM_PROBE_QUICK_MS}
    PICO_PSRAM_PROBE_CONFIRM_MS=${PICO_PSRAM_PROBE_CONFIRM_MS}
    PICO_PSRAM_PROBE_MIN_SYS_KHZ=${PICO_PSRAM_PROBE_MIN_SYS_KHZ}
    PICO_PSRAM_PROBE_MAX_SYS_KHZ=${PICO_PSRAM_PROBE_MAX_SYS_KHZ}
    PICO_PSRAM_PROBE_FLASH_PRESSURE=$<BOOL:${PICO_PSRAM_PROBE_FLASH_PRESSURE}>
    )

  pico_enable_stdio_uart(psram_probe 1)
  pico_enable_stdio_usb(psram_probe 0)
  pico_add_extra_outputs(psram_probe)
endif()

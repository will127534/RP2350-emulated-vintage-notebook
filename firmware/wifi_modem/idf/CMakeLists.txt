# Notebook Wi-Fi modem, ESP-IDF v5.5. Two builds: notebook (UART1 to the RP2350) and bench (-DBENCH=1: UART0, for an emulated Mac
# on another computer). build.ps1 makes both on Windows.
cmake_minimum_required(VERSION 3.16)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(wifi_modem)

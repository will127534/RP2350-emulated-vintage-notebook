# build.ps1 : both modem builds with ESP-IDF v5.5.7 (its folder in $env:IDF_PATH).
#   build_notebook\  UART1 to the RP2350 (the notebook)
#   build_bench\     UART0, -DBENCH=1, console off (for a Mac emulated on another computer)
# Each writes bootloader\bootloader.bin, partition_table\partition-table.bin and wifi_modem.bin (0x0, 0x8000, 0x10000).
# Logs: build_notebook.log, build_bench.log.
$ErrorActionPreference = "Stop"
Remove-Item Env:MSYSTEM -ErrorAction SilentlyContinue   # Git Bash leaves it set, and export.bat then refuses to run
Set-Location $PSScriptRoot
if (-not $env:IDF_PATH) { Write-Output "set IDF_PATH to the ESP-IDF 5.5.7 folder"; exit 1 }
$dir = $env:IDF_PATH
$idf = "call $dir\export.bat > build_env.log 2>&1"
cmd /c "$idf && idf.py -B build_notebook -D SDKCONFIG=build_notebook/sdkconfig build > build_notebook.log 2>&1"
if ($LASTEXITCODE) { Write-Output "notebook build failed: build_notebook.log"; exit 1 }
cmd /c "$idf && idf.py -B build_bench -D SDKCONFIG=build_bench/sdkconfig -D BENCH=1 -D SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.bench build > build_bench.log 2>&1"
if ($LASTEXITCODE) { Write-Output "bench build failed: build_bench.log"; exit 1 }
Select-String -Path build_notebook.log, build_bench.log -Pattern "wifi_modem.bin binary size" | ForEach-Object { $_.Line }

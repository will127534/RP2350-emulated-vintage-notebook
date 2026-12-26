#!/bin/sh
# build.sh : on the bring-up Pi (m68k-linux-gnu-gcc), in a folder holding these sources -> chat.bin (the CODE 1 contents)
set -e
cd "$(dirname "$0")"
CF="-m68000 -Os -ffreestanding -fno-builtin -fomit-frame-pointer -mpcrel -ffixed-a5 -fno-asynchronous-unwind-tables -fno-unwind-tables -fno-ident -Wall -Wno-pointer-sign -fno-strict-aliasing"
m68k-linux-gnu-as -m68000 -o crt.o crt.S
m68k-linux-gnu-as -m68000 -o glue.o glue.S
m68k-linux-gnu-gcc $CF -c -o chat.o chat.c
# a stored address (a table of pointers, a pointer set at its definition) would not be moved with the code: refuse it
if m68k-linux-gnu-objdump -r chat.o | grep -E "R_68K_32 "; then echo "chat.c stores an address: see the lines above"; exit 1; fi
m68k-linux-gnu-ld -T chat.ld -o chat.elf crt.o chat.o glue.o
m68k-linux-gnu-objcopy -O binary -j .text chat.elf chat.bin
m68k-linux-gnu-nm chat.elf | grep -E " (start|main|_end)$"
ls -l chat.bin

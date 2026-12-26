#!/bin/sh
# build_trace.sh : reftrace = x86/ref's refbench2 with vgatrace.c between the CPU and tiny386's VGA
cd "$(dirname "$0")"; T=../tiny386; W=; for f in init ioport_write ioport_read mem_write mem_write16 mem_write32 mem_write_string mem_read; do W="$W -Wl,--wrap=vga_$f"; done
gcc -O2 -w -I$T -DI386_ENABLE_FPU -o reftrace ../ref/refbench2.c vgatrace.c $W $T/i386.c $T/fpu.c $T/ini.c $T/i8259.c $T/i8254.c $T/ide.c $T/vga.c $T/vgafont.c \
  $T/i8042.c $T/misc.c $T/adlib.c $T/ne2000.c $T/i8257.c $T/sb16.c $T/pcspk.c $T/pc.c $T/pci.c -lm

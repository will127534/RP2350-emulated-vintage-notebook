/* One flat piece at address 0: code, constants and variables together (everything is addressed from the PC). */
ENTRY(start)
SECTIONS
{
  . = 0;
  .text : { crt.o(.text) *(.text*) *(.rodata*) *(.data*) *(.bss*) *(COMMON) }
  _end = .;
  /DISCARD/ : { *(.eh_frame*) *(.comment) *(.note*) }
}

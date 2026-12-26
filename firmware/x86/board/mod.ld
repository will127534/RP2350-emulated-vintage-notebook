/* TEXT: where the module lives (flash slot or RAM); HOT: where section .hot runs (RAM); BSS: its data */
ENTRY(hdr)
SECTIONS {
	.text TEXT : { KEEP(*(.hdr)) *(.text .text.*) *(.rodata .rodata.*) . = ALIGN(8); }
	hot_lma = LOADADDR(.hot);
	.hot HOT : AT (TEXT + SIZEOF(.text)) { hot_vma = .; *(.hot .hot.*) . = ALIGN(8); }
	hot_len = SIZEOF(.hot);
	.data BSS : AT (LOADADDR(.hot) + SIZEOF(.hot)) { *(.data .data.*) }
	.bss (NOLOAD) : { bss_a = .; *(.bss .bss.* COMMON) bss_e = .; }
	ASSERT(SIZEOF(.data) == 0, "module has initialised data")
	/DISCARD/ : { *(.ARM.exidx* .ARM.extab* .comment .ARM.attributes .init .fini .eh_frame .init_array .fini_array) }
}

	.section .modflash, "a"
	.balign 4096
	.incbin "modflash.bin"
	.balign 4096
	.global rec_std, rec_enh
rec_std: .incbin "std.pak"
	.balign 4096
rec_enh: .incbin "enh.pak"

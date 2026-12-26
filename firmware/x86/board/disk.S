	.section .disk, "a"
	.balign 4096
	.global vgabios, vgabios_end, fdd_img, fdd_end, hd_map, hd_data
vgabios: .incbin "vgabios.bin"
vgabios_end:
	.balign 4096
fdd_img: .incbin "fdd0.img"
fdd_end:
	.balign 4096
hd_map: .incbin "hd.map"
	.balign 4096
hd_data: .incbin "hd.dat"

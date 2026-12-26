#!/bin/sh
# make_image.sh : the two ready images, from x86/ref's hd_win31_mono.img ("VGA with Monochrome display", installed by SETUP)
#   hd_win31_mono800.img (.ini)        8514 fonts, 120 dots an inch: the letters used on the notebook
#   hd_win31_mono800_small.img (.ini)  normal fonts, 96 dots an inch
cd "$(dirname "$0")"; ./install.py ../ref/hd_win31_mono.img hd_win31_mono800.img large && ./install.py ../ref/hd_win31_mono.img hd_win31_mono800_small.img normal

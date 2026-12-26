#!/bin/sh
# mkwin_base.sh <folder with the MS-DOS disks> : makes hw_base.img: a 64 MB disk with MS-DOS 6.22 (../ref/make_msdos.py) and the Windows 3.1
# setup files in C:\W31. Windows is then installed by its own SETUP on this machine
set -e; F="python3 ../ref/fat16.py"
python3 ../ref/make_msdos.py "$1" hw_base.img 64
$F mkdir hw_base.img W31; $F put hw_base.img W31 ../ref/win31files/*
$F df hw_base.img

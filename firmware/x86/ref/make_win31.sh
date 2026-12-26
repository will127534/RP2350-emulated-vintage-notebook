#!/bin/sh
# make_win31.sh <display profile> <image> : Windows 3.1 on a copy of hd_dos.img (make_msdos.py), no hands needed (SETUP /H with an answers file)
#   make_win31.sh vga hd_win31.img     make_win31.sh vgamono hd_win31_mono.img     make_win31.sh svga hd_win31_svga.img
set -e; cd "$(dirname "$0")"; F="python3 fat16.py"; ./stop.sh
[ -d win31files ] || $F iso ../img/win31.iso win31files
cp hd_dos.img $2; $F mkdir $2 WINSRC; $F put $2 WINSRC win31files/*
python3 make_shh.py $1 VNB.SHH; $F put $2 WINSRC VNB.SHH; rm VNB.SHH
sed "s/hd_dos.img/$2/" hd_dos.ini > ${2%.img}.ini
[ $1 = svga ] && sed -i "s/^width.*/width = 800/;s/^height.*/height = 600/;s/^vga_mem_size.*/vga_mem_size = 512K/" ${2%.img}.ini
./run.sh ${2%.img}.ini
./rx.py "until C:" "wait 1000" "=CD \\WINSRC" "=SETUP /H:VNB.SHH" "wait 12000" "until C:\\WINDOWS>" "wait 1000" modes; ./stop.sh
$F get $2 WINDOWS/SYSTEM.INI SYSTEM.tmp
python3 - <<P
s=open("SYSTEM.tmp","rb").read(); k=b"[386Enh]\r\n"; assert k in s
# the 128 KB BIOS (SeaBIOS) has its code and its stack in E000-EFFF; Windows takes that for free address space without this line
open("SYSTEM.INI","wb").write(s.replace(k,k+b"EMMExclude=E000-EFFF\r\n",1))
P
$F put $2 WINDOWS SYSTEM.INI; rm SYSTEM.tmp SYSTEM.INI
$F df $2

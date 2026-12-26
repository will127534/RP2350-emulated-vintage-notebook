#!/bin/sh
# cfgtry.sh <image> <file with CONFIG.SYS lines> : boot a scratch copy of the image with another CONFIG.SYS and show the screen
cd "$(dirname "$0")"; ./stop.sh; cp $1 cfgtry.img; mkdir -p cfgtry; sed 's/\r*$/\r/' $2 > cfgtry/CONFIG.SYS; python3 fat16.py put cfgtry.img "" cfgtry/CONFIG.SYS
sed s/hd_dos/cfgtry/ hd_dos.ini > cfgtry.ini; ./run.sh cfgtry.ini; ./rx.py "wait 7000" text | tail -${3:-6}

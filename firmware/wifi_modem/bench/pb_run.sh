#!/bin/sh
# pb_run.sh [trace level] : start the PowerBook 100 test machine on port 7072 (log pb.log), stopping an older one
cd ~/vnb/pb
for p in $(pidof pbbench); do kill $p; done
sleep 0.5
(PBWATCH=$PBWATCH PBTRACE=${1:-1} SPEED=${2:-256} setsid nohup ./pbbench pb100.rom 7072 $PBDISK > pb.log 2>&1 </dev/null &)

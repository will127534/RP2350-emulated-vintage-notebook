#!/bin/sh
# from_pc.sh : from another computer: copies the CPU files as they are here to ~/vnb/x86/tests/cpu_copy on the Linux computer PI
# (default pi@raspberrypi.local), where this folder has been set up, runs findings.sh there and brings FINDINGS.md back.
cd "$(dirname "$0")"
O="-o BatchMode=yes"; H=${PI:-pi@raspberrypi.local}; D=vnb/x86/tests
ssh $O $H "mkdir -p $D/cpu_copy"
scp -q $O ../cpu/*.c ../cpu/*.h ../cpu/*.inc ../include/i386.h $H:$D/cpu_copy/
ssh $O $H "cd $D && CPUDIR=cpu_copy ./findings.sh"; rc=$?
scp -q $O $H:$D/FINDINGS.md .
exit $rc

#!/bin/bash
# dos.sh: the DOS sounds on the PC, into WAV files. IMG = an image that starts DOS from the hard disk
cd "$(dirname "$0")"; IMG=${IMG:-../../ref/hd_dos.img}; mkdir -p com; python3 mkcom.py com
cp --sparse=always $IMG dos.img; chmod u+w dos.img; for f in com/*.COM; do python3 ../../ref/fat16.py put dos.img "" $f; done
./run.sh dos.img 'until 60 C:\>' 'wav w_bel.wav' 'type echo ' 'down 1d' 'key 22' 'up 1d' 'type \n' 'wait 1000' \
  'wav w_tone.wav' 'type tone\n' 'wait 1500' 'wav w_bits.wav' 'type bits\n' 'wait 1200' 'wav w_sb14.wav' 'type sb14\n' 'wait 1800' 'wav -' text log
for f in bel tone bits sb14; do python3 wavcheck.py w_$f.wav; done

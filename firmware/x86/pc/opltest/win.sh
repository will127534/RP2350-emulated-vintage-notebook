#!/bin/bash
# win.sh <3|s> [image] [seconds]: Windows starts with Media Player and CANYON.MID, the space bar presses Play. w_mid<mode>.wav, a picture w_mid<mode>.pgm, the
# register writes in m<mode>.fm. WAVE=1: after 12 s a second Media Player plays CHORD.WAV on top, four times. X= something for the names
cd "$(dirname "$0")"; m=$1; IMG=${2:-../../../card_fm.img}; T=${3:-60}; n=w_mid$m$X; [ -n "$WAVE" ] && n=w_both$m$X
export PGM=$n.pgm FM_TRACE=${n#w_}.fm; [ -n "$WAVE" ] || FM_TRACE=m$m$X.fm
B=(); [ -n "$WAVE" ] && B=("wait 5000" "down 38" "key 0f" "up 38" "wait 1500" "down 38" "key 21" "up 38" "wait 600" "type r" "wait 1000" "type mplayer c:\\windows\\chord.wav\\n" "wait 4000"
  "key 39" "wait 3000" "key 39" "wait 3000" "shot w.ppm" "key 39" "wait 3000" "key 39" "wait 3000")
./run.sh $IMG "until 60 C:\\>" "type win /$m mplayer c:\\windows\\canyon.mid\\n" "wait 14000" "wav $n.wav" "key 39" "${B[@]}" "wait ${T}000" "shot w.ppm" "wav -" stat log | grep -v '> ok$'

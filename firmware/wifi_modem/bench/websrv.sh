#!/bin/bash
# websrv.sh start|stop : a plain web server on the Pi's port 80 with the modem's test pictures (~/vnb/img2/pic), for MacWeb on the notebook
cd ~/vnb/img2
case "$1" in
start)
  if ss -ltn | grep -q ":80 "; then echo "port 80 is already in use: not started"; exit 1; fi
  cd pic
  for f in p2000.jpg p3000.jpg ptall.jpg p600.jpg pgrey1600.jpg p1000_444.jpg gi800.gif gi400.gif gi1200t.gif gn800.gif b2000.jpg; do
    n=${f%.*}; printf '<HTML><HEAD><TITLE>%s</TITLE></HEAD><BODY><H2>%s</H2><IMG SRC="%s"><P>end of %s</P></BODY></HTML>\n' $n $f $f $n > $n.html
  done
  printf '<HTML><HEAD><TITLE>pictures</TITLE></HEAD><BODY><H2>Test pictures</H2>' > index.html
  for f in *.html; do [ $f != index.html ] && printf '<P><A HREF="%s">%s</A></P>' $f ${f%.html} >> index.html; done
  printf '</BODY></HTML>\n' >> index.html
  (sudo setsid nohup python3 -m http.server 80 > ../websrv.log 2>&1 &)
  sleep 1; ss -ltn | grep ":80 " | head -1;;
stop)
  for p in $(pgrep -f "http.server 80"); do sudo kill $p; done; sleep 0.5; ss -ltn | grep -q ":80 " && echo "still listening" || echo "stopped";;
esac

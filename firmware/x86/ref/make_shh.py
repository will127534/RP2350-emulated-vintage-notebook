"""make_shh.py <display profile> <out> : the answers file for SETUP /H (profiles: SETUP.INF [display], vga, vgamono, svga ...)"""
import sys
t="""[sysinfo]
showsysinfo=no
[configuration]
machine = ibm_compatible
display = %s
mouse = ps2mouse
keyboard = t4s0enha
language = enu
kblayout = nodll
[windir]
c:\\windows
[userinfo]
"Notebook"
"vnb386"
[dontinstall]
[options]
[printers]
[endinstall]
configfiles = save
endopt = exit
"""%sys.argv[1]
open(sys.argv[2],"wb").write(t.replace("\n","\r\n").encode())

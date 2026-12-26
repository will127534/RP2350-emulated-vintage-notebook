# econ.py <seconds> <command> [<command> ...] : type commands on the ESP32's console (UART0) and print what it says
# a command "~N" waits N seconds before the next one
import serial, sys, time
s = serial.Serial("/dev/ttyAMA0", 115200, timeout=.2)
s.reset_input_buffer()
end = time.time() + float(sys.argv[1])
cmds = sys.argv[2:]
nxt = time.time() + .2
buf = b""
while time.time() < end:
    if cmds and time.time() >= nxt:
        c = cmds.pop(0)
        if c.startswith("~"):
            nxt = time.time() + float(c[1:])
        else:
            s.write(c.encode() + b"\n"); nxt = time.time() + .3
    b = s.read(400)
    if b:
        buf += b
        while b"\n" in buf:
            l, buf = buf.split(b"\n", 1)
            print(round(end - time.time(), 1), l.decode("latin1").rstrip(), flush=True)

#!/usr/bin/env python3
"""sdput.py <local file> <name on card> : write a file to the notebook's SD card through the debug probe (slow: for tests).
Chunks go into the top megabyte of the PSRAM, then SD_CMD_PUT (pico-mac src/sd_disks.c) appends each to the file."""
import sys, os, subprocess, time
ST, CMD, XF, STAGE, CHUNK = 0x2007ba64, 0x2007ba5c, 0x2007bb18, 0x11F00000, 0x80000
src, name = sys.argv[1], sys.argv[2].encode()
size = os.path.getsize(src); t0 = time.time()
with open(src, 'rb') as f:
    pos = 0
    while pos < size:
        d = f.read(CHUNK); open('/tmp/sdchunk.bin', 'wb').write(d + b'\0' * (-len(d) % 4))
        nm = name + b'\0' * (96 - len(name)); words = [len(d), 1 if pos else 0] + [int.from_bytes(nm[i:i+4], 'little') for i in range(0, 96, 4)]
        t = ['load_image /tmp/sdchunk.bin 0x%x bin' % STAGE, 'c0 write_memory 0x%x 32 {0x%x %s}' % (XF, STAGE, ' '.join('0x%x' % w for w in words)),
             'c0 write_memory 0x%x 32 0' % (ST + 28), 'c0 write_memory 0x%x 32 7' % CMD,
             'set n 0; while {[expr {[c0 read_memory 0x%x 32 1]+0}] != 7 && $n < 600} { sleep 100; incr n }' % (ST + 28),
             'echo "PUT result [expr {[c0 read_memory 0x%x 32 1]+0}]"' % (ST + 32), 'shutdown']
        open('/tmp/sdput.tcl', 'w').write('\n'.join(t))
        r = subprocess.run(". ~/opt/env.sh; openocd -f ap.cfg -c 'adapter speed 8000' -c 'targets c0' -f /tmp/sdput.tcl 2>&1 | grep -E 'PUT|rror'", shell=True, capture_output=True, text=True).stdout.strip()
        if 'PUT result 0' not in r: sys.exit('failed at %d: %s' % (pos, r))
        pos += len(d); print('%d / %d KB, %.0f KB/s' % (pos // 1024, size // 1024, pos / 1024 / (time.time() - t0)), flush=True)
print('done in %.0f s' % (time.time() - t0))

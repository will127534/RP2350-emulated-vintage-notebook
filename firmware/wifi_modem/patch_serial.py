#!/usr/bin/env python3
"""Keep the RAM serial driver on a Mac without SCSI: patch_serial.py <disk image>
System 7.0.1's PTCH 117 (Mac Plus) installs its serial drivers, then tests HWCfgFlags for SCSI. umac has none, so it trims its block at
$F56 and frees the drivers it just installed ($1416..), and .AIn / .AOut cannot be opened. Trim at $1AC2 instead (end of resident code)."""
import sys
OLD, NEW = bytes.fromhex("43faf23e60000060"), bytes.fromhex("43fafdaa60000060")
d = bytearray(open(sys.argv[1], "rb").read())
if d.count(NEW) and not d.count(OLD): print("already patched"); sys.exit()
assert d.count(OLD) == 1, f"pattern found {d.count(OLD)} times"
i = d.index(OLD); d[i:i + 8] = NEW; open(sys.argv[1], "wb").write(d); print(f"patched at {i:#x}")

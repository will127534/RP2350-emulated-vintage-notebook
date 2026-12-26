#!/usr/bin/env python3
"""works.py <image> <new image> <folder>   (beside ../ref)
A copy of a disk image with the files of the Microsoft Works 3.0b disks in C:\\WKSETUP\\DISK1 ... DISK4 (<folder> has DISK1 ... DISK4, each floppy unpacked
into its own), so that Setup runs from the hard disk and never asks for a disk: in Windows, File > Run, C:\\WKSETUP\\DISK1\\SETUP.EXE. It looks for the next
disk's files in ..\\DISK2 and so on; with all files in one folder it stops at the first file of disk 2. Nothing of Microsoft's is in the repository.
Afterwards, at the DOS prompt: deltree /y c:\\wksetup (5.9 MB)."""
import os, shutil, sys
sys.path[:0] = [os.path.dirname(os.path.abspath(__file__)) + "/../ref"]
import fat16
src, dst, d = sys.argv[1:4]
shutil.copy(src, dst); os.chmod(dst, 0o644); F = fat16.Fat(dst); F.mkdir("WKSETUP"); n = b = 0
for k in sorted(os.listdir(d)):
    F.mkdir("WKSETUP/" + k.upper())
    for f in sorted(os.listdir(os.path.join(d, k))):
        data = open(os.path.join(d, k, f), "rb").read(); F.put("WKSETUP/" + k.upper(), f.upper(), data); n += 1; b += len(data)
F.flush(); F.f.close(); print("%d files, %d bytes in C:\\WKSETUP" % (n, b))

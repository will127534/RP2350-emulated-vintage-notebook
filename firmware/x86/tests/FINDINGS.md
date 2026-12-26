# FINDINGS: ../cpu/vnb386.c against the instruction vectors

Written by `findings.sh` 2026-12-26 14:26, replaced at every run. CPU under test: `vnb386.c` 106679 bytes, md5 fa98cf3c3ca8;
with `vnb386.h` and the `.inc` files together md5 bcf44a9fcfce. Vectors recorded from REF (tiny386 + `cosim/mkref.py`, md5 78adc15d1bcd).

FAILED = registers, defined flags, memory, I/O or count differ from REF where REF is a 386. Not counted as failed, but listed at the end:
vectors where REF is known not to be a 386 (there, *differing* is right if you follow the manual), results Intel leaves undefined, 486+ instructions.
Repeat one: `build/run_cpu -i <number> vec/<group>.vec`; one instruction: `-n "RETF"`. README.md explains the rest.

```
addr       203274 run    203131 passed       0 FAILED | undefined flags only       0 | undefined result 0 of 799, reference no 386 143 of 1079, 486+ 0 of 0 | 1.1 s
alu        161709 run    161709 passed       0 FAILED | undefined flags only       0 | undefined result 0 of 0, reference no 386 0 of 0, 486+ 0 of 0 | 0.7 s
bcd         37376 run     37376 passed       0 FAILED | undefined flags only       0 | undefined result 0 of 0, reference no 386 0 of 0, 486+ 0 of 0 | 0.2 s
bit          8672 run      8667 passed       0 FAILED | undefined flags only       0 | undefined result 0 of 0, reference no 386 5 of 5, 486+ 0 of 0 | 0.1 s
far         44376 run     40986 passed       0 FAILED | undefined flags only       0 | undefined result 0 of 0, reference no 386 3390 of 7591, 486+ 0 of 0 | 0.9 s
i486        31188 run     30597 passed       0 FAILED | undefined flags only       0 | undefined result 0 of 0, reference no 386 0 of 0, 486+ 591 of 31188 | 0.2 s
int         10980 run     10916 passed       0 FAILED | undefined flags only       0 | undefined result 0 of 0, reference no 386 64 of 256, 486+ 0 of 0 | 0.1 s
irq         54554 run     54050 passed       0 FAILED | undefined flags only       0 | undefined result 0 of 0, reference no 386 504 of 624, 486+ 0 of 0 | 0.4 s
map        259756 run    259455 passed       0 FAILED | undefined flags only       0 | undefined result 0 of 0, reference no 386 300 of 703, 486+ 1 of 10 | 1.3 s
misc        16536 run     16536 passed       0 FAILED | undefined flags only       0 | undefined result 0 of 0, reference no 386 0 of 0, 486+ 0 of 0 | 0.1 s
muldiv     101363 run    101363 passed       0 FAILED | undefined flags only       0 | undefined result 0 of 0, reference no 386 0 of 0, 486+ 0 of 0 | 0.5 s
page        27060 run     27052 passed       0 FAILED | undefined flags only       0 | undefined result 0 of 0, reference no 386 8 of 8, 486+ 0 of 0 | 0.2 s
pairs       96096 run     96096 passed       0 FAILED | undefined flags only       0 | undefined result 0 of 54560, reference no 386 0 of 0, 486+ 0 of 0 | 0.5 s
seg         45346 run     45346 passed       0 FAILED | undefined flags only       0 | undefined result 0 of 0, reference no 386 0 of 15384, 486+ 0 of 0 | 0.8 s
shift       77440 run     77440 passed       0 FAILED | undefined flags only       0 | undefined result 0 of 4608, reference no 386 0 of 0, 486+ 0 of 0 | 0.4 s
stack       16080 run     16080 passed       0 FAILED | undefined flags only       0 | undefined result 0 of 0, reference no 386 0 of 0, 486+ 0 of 0 | 0.5 s
string      52260 run     52260 passed       0 FAILED | undefined flags only       0 | undefined result 0 of 0, reference no 386 0 of 0, 486+ 0 of 0 | 0.3 s
sys         19624 run     19624 passed       0 FAILED | undefined flags only       0 | undefined result 0 of 0, reference no 386 0 of 48, 486+ 0 of 0 | 0.2 s
v86         11200 run     11200 passed       0 FAILED | undefined flags only       0 | undefined result 0 of 0, reference no 386 0 of 1505, 486+ 0 of 0 | 0.2 s
ALL       1274890 run   1269884 passed       0 FAILED | undefined flags only       0 | not counted: undefined result 0 of 59967, reference no 386 4414 of 27203, 486+ 592 of 31198 | 8.7 s
  reference no 386: segment load, far transfer: type or privilege not checked                  19160 vectors, this CPU does something else in 0, the manual's exception in 0 of the 18692 that record it
  reference no 386: far return: upper half of the pushed error code is not 0                    2506 vectors, this CPU does something else in 2506, the manual's exception in 2506 of the 2506 that record it
  reference no 386: gate: target's present bit checked before its privilege                     1200 vectors, this CPU does something else in 960, the manual's exception in 960 of the 1200 that record it
  reference no 386: task switch: bad TSS contents or limit not refused                           292 vectors, this CPU does something else in 107, the manual's exception in 0 of the 0 that record it
  reference no 386: BTS/BTR/BTC: operand read twice                                              197 vectors, this CPU does something else in 197, the manual's exception in 0 of the 0 that record it
  reference no 386: #UD missing (0F 00 group in real, V86 mode) or after touching the operand   2891 vectors, this CPU does something else in 0, the manual's exception in 0 of the 2891 that record it
  reference no 386: POPA: ESP's slot skipped in the page check (CR2)                               8 vectors, this CPU does something else in 8, the manual's exception in 0 of the 0 that record it
  reference no 386: TF set: no single-step trap                                                  949 vectors, this CPU does something else in 636, the manual's exception in 120 of the 120 that record it
```

## Failures, by group and instruction (two examples each)

```
none
```

## The same files built with VNB386_STRICT=1

REF checks no limits or rights, so it cannot judge this build in full. An extra #TS #NP #SS #GP is counted under "reference no 386" here (`-S`).
The numbers that count are those "that record it": exceptions worked out from the manual's rules by the generator. FAILED needs reading by hand (README.md).

```
ALL       1274890 run   1224602 passed    4318 FAILED | undefined flags only       0 | not counted: undefined result 21 of 59967, reference no 386 45141 of 45618, 486+ 808 of 31198 | 10.9 s
  reference no 386: segment load, far transfer: type or privilege not checked                  19160 vectors, this CPU does something else in 19160, the manual's exception in 18692 of the 18692 that record it
  reference no 386: far return: upper half of the pushed error code is not 0                    2506 vectors, this CPU does something else in 2506, the manual's exception in 2506 of the 2506 that record it
  reference no 386: gate: target's present bit checked before its privilege                     1200 vectors, this CPU does something else in 1200, the manual's exception in 1200 of the 1200 that record it
  reference no 386: task switch: bad TSS contents or limit not refused                           292 vectors, this CPU does something else in 126, the manual's exception in 0 of the 0 that record it
  reference no 386: BTS/BTR/BTC: operand read twice                                              197 vectors, this CPU does something else in 197, the manual's exception in 0 of the 0 that record it
  reference no 386: #UD missing (0F 00 group in real, V86 mode) or after touching the operand   2891 vectors, this CPU does something else in 2891, the manual's exception in 2891 of the 2891 that record it
  reference no 386: POPA: ESP's slot skipped in the page check (CR2)                               8 vectors, this CPU does something else in 8, the manual's exception in 0 of the 0 that record it
  reference no 386: TF set: no single-step trap                                                  949 vectors, this CPU does something else in 638, the manual's exception in 120 of the 120 that record it
```

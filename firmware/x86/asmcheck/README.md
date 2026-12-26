# asmcheck: is a Cortex-M33 build of the core still the same CPU?

For a changed core (hand assembly, other switches): builds it as Cortex-M33 code, runs that code on a 64-bit Arm Linux computer (a Pi 5, in 32-bit mode) and compares it with the
**trusted core**: the plain C loop of the folder in `TRUSTED_SRC` (default `../cpu`, built the same way, `-O2`, without `VNB386_ASM`), and with the recorded and the live results of
the corrected reference.

The figures and the proof below were made on the author's computers on 2026-12-24, against his earlier core, which is not in this repository. From this repository the
programs were only built (`build.sh`), not run: the run needs the recordings, the vectors and a set-up folder on the Pi (last paragraph).

```sh
sh asmcheck.sh ../cpu                                  # quick, about a minute
sh asmcheck.sh ../cpu full -DVNB386_ASM=1              # everything, 7 1/2 minutes (lockstep 3, vectors 1/4, random 1 3/4, cost 2 1/2); more words are compiler flags for the candidate
PARTS="lock cost" TOP=80 sh asmcheck.sh ../cpu full    # only these parts (lock vectors fuzz cost); lines of the cost table
sh prove.sh <empty folder> quick [names]               # the proof below again: planted errors must be found
```

Run on the computer with arm-none-eabi-gcc (its folder in `ARM_GCC_BIN`); the tests run over ssh on the computer in `PI`. Exit code 0 all passed, 1 a difference, 2 trouble (does not compile, no Pi). The last line is `=== ALL PASS` or `=== FAIL`. The run is detached on the Pi: if the PC side is
stopped, it goes on there and its log stays in `~/vnb/x86/asmcheck/run/<name>/log`. Two runs at the same time wait for each other. The first run ever (or after a change of `fuzztest.c`,
`runtests.c` or the trusted core) makes the expected results on the Pi: 3 minutes more. `TRUSTED_SRC=<folder>` compares with the plain C core of another folder; each state of its files has its own expected results.

**Candidate:** a folder like `../cpu`. If it has `cc_core.sh`, `sh cc_core.sh <out.o> [flags]` makes the whole core as one relocatable object (called twice, the second time with
`-DVNB386_TRAP=0` added); if not, `vnb386.c` is compiled as in `../cpu/m33.sh`. `acc.c` reads `struct CPUI386` by field names, compiled with the candidate's `vnb386.h` and the same extra flags; added
fields do no harm. If `cc_core.sh` itself adds a `-D` that changes the structure, put it into `<folder>/acc_flags` too (a mismatch is noticed and reported at the start).

## 1. Lockstep over recordings (`lock.c`)

Both builds in one program, names told apart by `objcopy`, each with its own 8 MB and its own place in the recording. Three ways to run the recorded slices:

| mode | what | full | quick |
|---|---|---|---|
| whole slices | every recorded `cpui386_step(n)` as it was, one continuous run from reset to the end | all | all |
| one by one | the same slice as n times `cpui386_step(1)`: **every instruction's complete result**, dead flags too | all (dosbox: 1 in 3) | 1 segment of 1024 slices in 48 |
| random pieces | the same slice cut at random places (pieces of 1 to 4, 32 or 300): the slice counter, leaving and entering anywhere | as above | as above |

- **Compared after every piece:** EAX..EDI, EIP, EFLAGS (as bits), all eight segment registers with base, limit (see below) and attributes, CR0 CR2 CR3, DR0-7, GDT, IDT, CPL, halt, waiting interrupt, last exception and its
  error code, the instruction count, how many device answers were taken, a running sum over every port and device memory access (kind, address, value, order), and whether r4-r11 and sp came back
  from `cpui386_step` as they went in. **RAM** (all 8 MB): every 512, 64 and 256 slices.
- **Segment limits:** LDTR's and TR's exactly. For ES..GS only "is it 0 with a null selector", all that a build without STRICT ever asks: newer cores leave the field stale on purpose. The true field is printed.
- **Slice lengths:** in `whole` they are exactly the recorded ones, on both cores (the slice table and `recording used up exactly` prove it: a single instruction too many or too few shifts every
  device answer after it). The device answers do *not* have to be at a slice edge: the recording gives them in the order in which the CPU asks, and interrupts come at slice starts only. So a slice may be cut
  anywhere, as long as it ends where the whole one ended; that place comes from the trusted core. Exception: a slice that begins with an interrupt waiting while IF is 0 is run whole (else a cut
  would take the interrupt earlier): 1 to 3 % of the slices, printed. Slices cannot be made *longer* than recorded.
- **On a difference** (or crash, or endless loop) it goes back to a copy of the process made before the block and looks for the slice, the piece and the first instruction, stopping the slice after 0, 1, 2 ... instructions.
  Printed: instruction number since reset, mode, CS:EIP, bytes, state before, both states after with `*` at what differs, device accesses, RAM differences by physical address, for a crash the host pc
  (with source line) and host registers, and whether the same place also fails when run one instruction at a time. Each mode reports its own first difference. `cut` = the mode was not wrong, but `whole` failed and
  there was nothing to run after that.
- A wrong value in RAM that is overwritten before the next RAM comparison and never read is not seen here (parts 2 and 3 compare RAM all the time).

Recordings (on the Pi only; `std`, `enh` from `../cpu/rec`, the others made with `../cpu/record.sh` in `~/vnb/x86/asmcheck/mk`), million instructions by mode as run one by one:

| | all | real | V86 | 16-bit protected | 32-bit protected (ring 0) | |
|---|---|---|---|---|---|---|
| `std` | 289.9 | 79.2 | - | 204.4 | 0.8 | Windows 3.1 standard: start, Solitaire, Write. Far calls, segment loads, INT 21h |
| `enh` | 289.9 | 47.9 | 38.6 | 47.7 | 148.5 | Windows 3.1 enhanced, the same; paging |
| `dos` | 379.9 | 368.0 | - | 0.001 | 0.8 | DOS from floppy, `dir`, `mem` |
| `dosbox` | 754.9 | 47.9 | 82.9 | 76.0 | 536.6 | enhanced: About box, a DOS box with `dir`, `mem`, in a window, Solitaire (`../cpu/ev_enh_dosbox.txt`) |

No recording has 32-bit code in ring 3, 16-bit TSS, single step, or a program with its own DOS extender: only parts 2 and 3 have (some of) that.

## 2. The 1,274,890 vectors of `../tests`

`runtests.c` (a copy with one more option) as M33 code; quick takes every 8th block of 16 vectors. Besides "0 failed", **every count must be the trusted core's**: also the cases that `../tests` does not count (undefined flags,
undefined results, reference no 386). One example of each failing kind is printed.

## 3. Random instructions

`fuzztest.c`: a copy of `../cpu/fuzztest.c` with a faster memory sum, 16-bit counts with junk in the upper half of ECX, and a hang of the candidate counted as a failure (the original counts it as "cut short").
All six modes mixed, 12 steps a test, now and then a slice of 2 to 4 and an interrupt. Quick 2 x 2 seeds of 2,500 tests, full 2 x 8 of 10,000 (2 million steps).

- **against the corrected reference** (`../cpu/fuzzref.py`), built with `VNB386_TRAP=0`. With the reference and the test program of that time the trusted core itself differed in about 2 tests of 1,000 (see below); the candidate must do so in the same tests and in no other. `../cpu/fuzz.sh` has since been corrected and shows no difference; this folder's own `fuzztest.c` is the older copy.
- **against the trusted core**, built as it ships, with single step. This one also covers what follows where the reference gives up.

The expected states are kept on the Pi, so only the candidate has to run. Memory is summed every 4th step; the first difference is run again with every step.

## 4. Cost

Whole recordings alone, trusted and candidate: M33 instructions (counted by the Pi's CPU, user mode, exact and repeatable to 0.1 %) for each guest instruction, and the end state's hash (as `../cpu/replay.c`).
Cycles there are the Pi's, not the M33's.

Full (`std`, `enh`, `dosbox`): **a table by guest opcode** (first byte or 0F xx, /n for groups, register or memory operand, operand size, REP, other prefixes). How: two instances of the same build stand in the same state; one runs
`cpui386_step(2)`, the other `cpui386_step(1)`; the difference in host instructions is the second instruction's cost *inside a running slice*. Every 32nd slice is measured so, half of its instructions: 4 million samples.
The counting itself is exact; the share of an opcode is a sample's (one long idle loop more or less moves it by some percent of itself), and the sampled mean agrees with the exact total within 0.5 %. What an instruction leaves for the
next one to do is on the next one's account: `arrive` marks an instruction whose predecessor was in another page or segment, `page end` one that starts in a page's last 15 bytes; one after a prefixed instruction
also pays for the defaults' return, without a mark.

## Proof (made on the author's earlier core, 2026-12-24)

12 copies of the trusted core with one small planted error each (`plant.py`), and three that are only built differently. Quick runs, with full runs of the ones that a part had missed.
Lockstep: the instruction number since reset, "std / enh / dos". Vectors: how many failed of 159,498 (quick) or 1,274,890 (full). Random: tests with a new difference, against the reference + against the trusted core,
of 5,000 + 5,000 (quick) or 80,000 + 80,000 (full). Two of the twelve (the page-end count and the TLB flush) can no longer be planted: their
places in the source have changed, and `plant.py` says so.

| planted | lockstep | vectors | random |
|---|---|---|---|
| *`-O1`, shared dispatch* (full too), *`-Os`*, *128 TLB entries* | pass | pass | pass |
| ADC r16,r/m16 loses the carry for operand FFFF with CF set | - / 226,430,365 / - | quick 0 (but one count differs), full 17 | quick **0**, full 2 + 0 |
| an instruction entered in the last 15 bytes of a page is not counted | 95,435 in all | 295 | 1,235 + 1,424 |
| a dword write over a page end leaves out its last byte | 252,474,890 / 53,444,178 / - (RAM alone differs) | 45 | 33 + 44 |
| a segment prefix stays for the next instruction's SS: operands | 891,661 in all | **0** | 3 + 6 |
| PUSH changes SP before a write that faults | **not found**, full neither (1.7 G instructions) | 107 | 54 + 45 |
| AND AL,imm leaves AF set | 13,943,215 / same / 13,758,203 | 0 (but the count of undefined flags differs) | 168 + 157 |
| `cpui386_step` does not give r9 back | 0 (first call) | **0** | nearly all (the program breaks) |
| MOV EAX,moffs with LDRD at an odd address | 891,660 in all, "unaligned LDRD", host pc and registers | 34 | 5 + 18 |
| a TLB flush forgets one of the 256 user entries | **not found**, full neither (1.7 G instructions) | quick **0**, full 3 | quick 1 + 0, full 17 + 18 |
| STI at the end of a slice does not take the next instruction with it | 5,631,395 / same / 5,601,524 | 427 | 103 + 92 |
| 16-bit LOOP clears the upper half of ECX when it ends | 246,454,156 / 52,998,442 / - | quick **0**, full 16 | quick **0**, full 19 + 23 |
| REPE CMPSW never ends for a count of 3 | 246,029,596 / 225,800,886 / - ("endless loop") | 72 | **0** |

In every lockstep hit the instruction named was the one with the planted error, or (prefix) the first one that suffered from it. So: **no part finds everything**, the vectors know single instructions but
nothing about what one leaves behind in the interpreter, the recordings hardly ever fault (two errors passed all 1.7 G instructions of them), and `quick` is for work in progress: rare operand values need `full`.


## What it cannot tell

- Speed on the RP2350 (flash, PSRAM, bus), and anything that only the board has: `VNB386_HOT` placement, literal pools in other sections, stack size, interrupts of the firmware arriving inside the assembly.
- Unaligned LDRD, STRD, LDM, STM **are** caught (SIGBUS on the Pi, a fault on the M33); instructions the M33 lacks are refused by the assembler (`-mcpu=cortex-m33`).
- The trusted core's own errors: a candidate that repairs one is reported as different.
- `VNB386_STRICT=1`: nothing here knows the expected results; use `../tests` for that.

## Files

`asmcheck.sh`, `build.sh` (all programs into a folder), `pi_run.sh` (the parts, on the Pi), `pi_base.sh` (expected results, once), `lock.c`, `acc.c` `acc.h` (reads a core's state), `cost.py` (table), `lnx.c` `lnx.h` `compat/`
(system calls and the bits of POSIX the test programs need, without a C library for 32-bit Linux), `runtests.c` `vec.h` `fuzztest.c` (copies), `prove.sh` `plant.py` (planted errors). `build/` is made (the trusted core), not kept in git.
On the Pi: `~/vnb/x86/asmcheck/{base,rec,mk,run}` (`base/<sum>_<sum>` 290 MB each: delete old ones); it reads `~/vnb/x86/cpu/rec` (recordings made by `../cpu/record.sh`),
`~/vnb/x86/cpu/co/build/{i386_fz.o,fpu.o}` (made by `../cpu/co.sh` and `../cpu/fuzz.sh`) and `~/vnb/x86/tests/vec` (made by `../tests/gen.sh`) and changes nothing there.

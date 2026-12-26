# FINDINGS: what the comparisons found

Results of 2026-12-24, on the author's Pi 5, with the core as it was that night. How to read a difference: README.md. Values are always "reference / our
CPU". The DOS runs used an earlier DOS floppy, not MS-DOS 6.22, and one of them a disk with Norton SI; they were not made again.

## Results

| Workload | Events | Length | Result |
|---|---|---|---|
| DOS boot, `dir`, `mem` | `ev_dos.txt` | 400 million vt (389,897,456 instructions) | no difference by checkpoint; none in the first 60 million with the state after every instruction hashed (`-H`) |
| DOS with Norton SI | `ev_apps.txt` | 400 million vt | no difference with `-H` |
| Windows 3.1 standard mode: boot from the hard disk, `win /s`, Program Manager, Notepad through File / Run, a line typed, mouse moved | `ev_win_std.txt` | 561 million vt (550,912,415 instructions) | no difference, also with `-H` |
| The same in 386 enhanced mode | `ev_win_enh.txt` | 561 million vt | no difference, also with `-H` |
| Enhanced mode: dialogs, a DOS box full screen and in a window, Solitaire | `ev_win_dosbox.txt` | 789,911,967 instructions | no difference with `-H` |
| Random instructions, `fuzz.sh 1 8`, all eight modes, about 1.1 million instructions a run | | 64 runs | 64 equal; 7 of them end early where the reference gives up |

TF: the reference never single-steps, so `build.sh` compiles our CPU with `-DVNB386_TRAP=0`. The trap itself is **not** checked here (`../cpu/traptest.c` does).

## What random code found

- **Errors of the reference**, now patches P9 to P19 in `mkref.py` and CONTRACT.md section 1.
- **Two errors of our CPU**, both corrected in `../cpu/ops.inc`:
  - SGDT / SIDT with a page fault: CR2 must be the first missing address (limit word, then base). Example `0f 01 4a ff` in pg32: CR2 3ad6653a / 3ad6653c.
  - LAR / LSL in real and V86 mode must give #UD before the operand is read; a #PF could come first (`66 67 0f 03 42 ff` in v86: ESP 6fdc / 6fd8).
- **Left as they are:**
  - IRET with NT set and no TSS loaded (TR = 0): the reference gives #GP with error code 0, ours pushes 0080 (pg16, seed 7).
  - A guest that overwrote its own page table entry without flushing: the reference still used its old TLB entry (pg16, seed 9). Allowed (CONTRACT.md 7).
  - A 16/32-bit access that starts just below A0000 and runs into VGA memory: the reference takes the whole of it from RAM (first byte decides), ours
    splits it. Ours is nearer to a PC; nothing real does this.
  - A REP STOS with ECX in the billions that overwrites everything: the reference aborts, ours resets on the triple fault (pm32, seeds 19 and 21).

## tiny386's own fast path

`USE_FAST=y` against tiny386's interpreter: the machine state is the same, but the **instruction count is wrong**. STI and MOV SS / POP SS at the end of
a slice, STI with an interrupt waiting, and IRET / POPF / far transfers that leave for a waiting interrupt are not counted, or too much is (`fast_ops.h`
134, 291, 370, 388, 579; `fast.h` 507). With the counts put right (F1, F2, P6 in `mkref.py`): no difference in DOS with Norton SI (`-H`) and in both
Windows runs (by checkpoint).

## What the guests use (`census_*.txt`), in short

- **Enhanced mode lives on exceptions**: in 551 million instructions 788 thousand #UD, nearly all from `63` (ARPL) in V86 mode, which Windows plants as a
  breakpoint, 407 thousand #GP and 228 #PF; and 1.57 million LIDT in 32-bit code. Fault delivery from V86, IRETD back, and LIDT must be fast; LIDT must not flush anything.
- Mode shares: standard: 89 % 16-bit protected, 10 % real, 1 % 32-bit. Enhanced: 70 % 32-bit, 13 % 16-bit protected, 9 % real (boot and DOS), 8 % V86.
- **Nothing beyond a 386 is ever run** in these workloads: no CPUID, BSWAP, CMPXCHG, XADD, CMOV, RDTSC, MSR. `0F FF` and `0F A6` (an old 386 stepping test) occur and must be #UD.
- FPU opcodes: only DB and DD in the enhanced run (detection), none in the others.
- REPNE SCASB is started with CX = FFFF nearly always (strlen); the listed CX is not the length run.

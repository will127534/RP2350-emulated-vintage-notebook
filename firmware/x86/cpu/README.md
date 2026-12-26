# vnb386: our 80386 interpreter

`vnb386.c` (with `vnb386.h`, `loop.inc`, `ops.inc`, `optab.inc`) implements `../include/i386.h`; `vnb386_ext.h` adds
`vnb386_current_ip()`, the CS:EIP of the running instruction for use inside a device callback. C99 with GCC's computed goto.
Behaviour follows `../cosim/CONTRACT.md`. Original code; tiny386's `i386.c` was read for behaviour only.

The speeds and "all pass" results on this page were measured on the author's Raspberry Pi 5 and notebook, 24 and 25 December 2026.
The raw logs and the recordings they used are not in this repository. Sizes were measured again on 2026-12-26.

## Design

- **Decode.** `run()` (loop.inc) runs on a host pointer inside the current code page. There is one jump table per operand size; prefix 66
  jumps through the other table, so no handler tests the size (`ops.inc` is included twice). The other prefixes change the segment
  pointers, address size or REP state and set the page limit to NULL: the end of that instruction then passes `boundary`, where the
  defaults return. Unprefixed instructions pay nothing. The address size is part of the case number of the one address switch (`ea()`).
- **Page ends.** Only an instruction starting in the last 15 bytes of a page has its length worked out (`insn_len`); if it crosses, it is
  assembled in a small buffer, faulting on the second page only if it needs it.
- **Flags.** Two words: the sign-extended result and a word with CF, CF^OF and AF in fixed places. Readers need not know the operation.
- **TLB.** 256 entries for supervisor and 256 for user, 16 bytes each. An access is one limit comparison, one tag comparison, one add. The
  tag is compared with the page of the *last* byte, so page crossing needs no test. The write tag is given by a write, or by a read when
  the page's dirty bit is already set. Device pages and pages beyond RAM have tags that never match and take the slow path without
  another table walk.
- **Second-level TLB** (`VNB386_L2_BITS`, 7: 128 entries for both levels, 2 KB): entries thrown out of the first, found by an index that
  mixes in high address bits. A flush counts a generation on, and `tlb_flush()` empties only what was filled (`tlbmap`, one bit an
  entry; `dcmap` for the remembered descriptor places).
- **Faults.** One `setjmp` per `cpui386_step`; `raise_()` longjmps. Handlers change registers after their last access that can fault.
  Writes and read-modify-writes get a host pointer (or a bounce word, delivered by `COMMIT`).
- **Strings.** REP forms run page by page with a host loop; registers are written back after each run.
- **Short ways** for what enhanced-mode Windows does all the time: IRETD to V86 mode, IRET and INT of real mode, IRET of V86 mode, the
  #GP of an INT whose gate is for an inner level (`frame()`, `dc_fill()`, `deliver_quick()`). They bring in a missing page themselves
  (`tlb_try()`: never a fault).
- **Cortex-M33 choices.** Operand functions return value and pc in two registers; unaligned accesses are packed (no LDRD on odd addresses);
  no 64-bit division unless a 32-bit DIV really has a high half.

Writable state on the target: **11,340 bytes** (8,192 first-level TLB, 2,048 second level), 124 more with the FPU. No malloc after
`cpui386_new`. Code and constants (arm-none-eabi-gcc 10.3, `-mcpu=cortex-m33 -O2`): 110 KB for the C loop, 88 KB with
`VNB386_THREADED=0`, 154 KB with `fast.S`; the FPU adds 25 KB.

| Switch | Default | |
|---|---|---|
| `VNB386_STRICT` | 0 | 1: segment limits, types, DPL/RPL, accessed and busy bits as on a 386. 0: only what tiny386 checks; needed for the comparison. Not with `VNB386_ASM` |
| `VNB386_THREADED` | 1 | 0: one shared dispatch. 2 % more instructions, 20 % less code. No meaning with `VNB386_ASM` |
| `VNB386_TRAP` | 1 | single step (TF). tiny386 has none |
| `VNB386_TLB_BITS` | 8 | entries per privilege level = 2^n, 16 bytes each |
| `VNB386_L2_BITS` | 7 | entries of the second-level TLB = 2^n |
| `VNB386_DC_BITS` | 5 | remembered descriptor places = 2^n, 8 bytes each |
| `VNB386_FPU` | 0 | 1: the 80387 is built in (below); the guest has it after `cpui386_enable_fpu()` |
| `VNB386_ASM` | 0 | 1: the loop is `fast.S` (below). The firmware uses it |
| `VNB386_ASM_ALIGN` | not set | handlers of `fast.S` on word boundaries: 1 % on the chip. The firmware uses it |
| `VNB386_ASM_STATS` | not set | counts the instructions that `fast.S` hands to C, by opcode |
| `VNB386_BIG_COPY` | not set | name of the platform's function for long copies (arguments of `memmove`); the firmware gives one that goes past the cache into the PSRAM |
| `VNB386_HOT` | empty | section attribute for the loop and the operand functions (to place them in RAM) |

`-DVNB386_TLB_BITS=7 -DVNB386_L2_BITS=6` gives 5 KB of RAM back and measured the same within 0.2 % on a recorded Windows session; that
setting has not been through `asmcheck`.

## The loop in assembly (`fast.S`, `-DVNB386_ASM=1`)

For the Cortex-M33 the loop also exists in Thumb-2 assembly. `cc_core.sh <out.o> -DVNB386_ASM=1` builds C and assembly into one
object (`asm_offsets.c` gives the assembly the structure offsets); without the switch nothing changes.

- **Registers:** host pointer to the next instruction byte, start of the running instruction, end of the safe part of the page,
  instructions left in the slice, the two flag words (`res`, `aux`), `cpu`, the jump table of the operand size. Flags, TLB entries and
  segment fields are the very words the C code uses, so either side can continue where the other stopped.
- **A handler does the common case only.** If the instruction has no handler, or something unusual comes up (device memory other than
  video memory, a page crossing, a null segment), the instruction is run by the C loop from its first byte (`redo` -> `vnb386_one`). So
  a handler changes no guest state before its last possible `redo`.
- **Only C raises faults.** Devices are called from assembly in two cases: byte IN and OUT that need no look into the TSS, and
  MOV 88-8B (at most one segment prefix) on a page of A0000-BFFFF. Bytes inside `cpu->win` (`memwin.h`, `vnb386_win()`) are written on
  the spot. The C loop knows nothing of `win` and calls the device: same result.
- **Operands.** The address routines return the operand's host address (`EARD`, `EAWP`; `EA` still gives offset and segment). Three sets,
  chosen by `ea_mode()` in C when CR0 changes: `ea_p16`, `ea_p32` (TLB; the 16-bit ones and `[ebp+..]` look into the page of the last
  push first) and `ea_r16` (real mode, 16-bit addresses: `Seg.hb`, the host address of the segment's offset 0, if its 64 KB lie in low
  RAM; else the TLB way). The page of the last push (`wo wn wh`) lies in `Seg`, used by SS alone.
- **A TLB miss** does not go to C: `TLBMISS` looks in the second level, then walks the page tables when nothing has to be written there,
  else asks `vnb386_h_miss()`; then the instruction starts again. A second miss of the same instruction goes to C: its two pages may
  want the same entry.
- **C helpers** (`vnb386_h_*` in `vnb386.c`): the assembly decodes, C carries out. Before each call the registers above are written to
  `cpu` (`CSYNC`), so a fault raised inside finds everything in place.
- **In assembly:** the plain forms of MOV, arithmetic, shifts, jumps, stack and flag instructions; BSF BSR, BT BTS BTR BTC m,r; MOV r,CR0/2/3,
  MOV CR3,r, LGDT LIDT; PUSHF POPF, PUSHAD POPAD, POP m, STI; XLAT, LOOPE LOOPNE; LODS STOS MOVS without REP, short REP MOVS;
  MUL, IMUL (all forms), DIV; segment loads in real and V86 mode, ARPL in V86 mode; INT n, IRET, far CALL, JMP and RET with 16 bits in
  real mode.
- **Always by C:** IDIV, protected-mode far transfers and segment loads that are not the plain case, REP strings other than short MOVS,
  word and dword I/O, most system instructions.
- **Prefixes:** 66 switches the table; segment prefixes, 67, F2/F3 set the fields the C code uses, and the next dispatch passes
  `boundary`, which puts the defaults back.
- **Jumps:** inside the page a jump is a new pointer (as in C). To another page: `jabs_out` does what `vnb386_enter` + `code_at` do
  when the target page is in the TLB; else C. After a far transfer the same path is used with the new CS.
- `VNB386_STRICT` and `VNB386_ASM` together are refused: the assembly has no limit checks.

## Speed

M33 instructions per guest instruction, measured by running the core alone as Cortex-M33 code on recordings of Windows 3.1 (`m33.sh`,
`m33asm.sh`; from instruction 60 million on):

| | Enhanced mode | Standard mode |
|---|---|---|
| C loop | 56.5 | 50.0 |
| `fast.S` | **41.9** | **37.4** |

With the FPU built in and not used the figures are the same (41.95 / 37.37).

On the RP2350B at 300 MHz, with the first version of `fast.S` (2026-12-24, instructions 60 to 100 million of the same recordings, module in RAM):

| | C loop | `fast.S` |
|---|---|---|
| cycles per guest instruction, enhanced / standard | 86.7 / 85.0 | 65.9 / 75.6 |
| million guest instructions a second, enhanced / standard | 3.46 / 3.53 | 4.55 / 3.97 |

At that time `fast.S` needed 52.2 / 51.5 M33 instructions; the later work was not timed on the chip in this way. The notebook reports
about 4.2 million instructions a second inside the core while Windows starts.

On the Pi 5 as 64-bit code (gcc 14 -O2 for all, inside `cpui386_step`, device callbacks included; the Pi was busy, so the instruction
counts are the firm figures):

| Work | tiny386 | tiny386 "fast" | vnb386, C loop |
|---|---|---|---|
| DOS + Norton SI | 53 M/s, 136 host instructions each | 131 M/s, 55 | 120 M/s, 58 |
| Windows standard | 48 M/s, 154 | 80 M/s, 89 | **114 M/s, 60** |
| Windows enhanced | 36 M/s, 202 | 73 M/s, 83 | **78 M/s, 65** |

## Implemented

All 386 integer instructions; real, protected and virtual-8086 mode; gates, privilege changes, 16- and 32-bit TSS and task switches; paging
with accessed/dirty bits; I/O permission map; #DF and triple fault (= reset); single step. Later than the 386: BSWAP, XADD, CMPXCHG, INVLPG,
WBINVD, CPUID, CMOV and the long NOPs (0F 0D, 0F 19-1F).

**Not:** without `VNB386_FPU` an FPU (D8-DF: #NM with EM or TS set, else ignored); debug register breakpoints, RDTSC, MSRs, SYSENTER,
CMPXCHG8B (#UD), alignment check, NMI, the CS limit while running straight on (STRICT checks it at far transfers), a trap after each round
of a REP (one after the whole).

## Differences from the patched reference

- Single step, 16-bit TSS, #DF and triple fault: the reference has none.
- An access running from 9FFFF into A0000, or past the end of memory, is split there byte by byte, as the bus does it; the reference puts
  all of it where its first byte is. `fuzzref.py` makes the reference split too.
- An instruction that starts in the last 15 bytes of a page has all the bytes it can have fetched before it runs, so the next page's
  accessed bit may be set where the reference stops at the byte that brings a #UD, #NM or #GP. A 386 reads ahead in any case, so
  neither is wrong. `fuzztest.c` lets exactly this pass and counts it. With the next page not present, we would raise the page fault
  first there; that case is not tested.

Where tiny386 itself differs from a 386 and the comparison's reference was patched (ENTER levels, signed BT offsets, #UD for segment
registers 6 and 7, 16-bit wrap in REP, OF after MUL): CONTRACT.md section 1.

## The 80387 (`fpu387.inc`, `fpu387_math.inc`, `fpu387_tab.inc`; `-DVNB386_FPU=1`)

A 387 in integer arithmetic, no host floating point. Built in and not enabled, the core is the same as without it.

- **Instructions:** all of D8-DF and FWAIT, with the 387's spare encodings (FSTP, FXCH, FCOM(P) twins, FFREEP); FENI, FDISI, FSETPM do
  nothing. Encodings a 387 has no meaning for (FCMOV, FCOMI, FISTTP) do nothing: a 386 raises no #UD for them.
- **State:** 120 bytes at the end of `struct CPUI386` (registers, words, pointers, a counter, the error line). As the 387's manual has it,
  loaded tags count only as empty or not; stored ones are worked out from the registers. FNSTENV/FNSAVE in the four layouts, FIP with
  the prefixes, FOP, FDP.
- **Arithmetic:** 128-bit significands with sticky bit, one rounding at the end (`round80`): four modes, three precisions, tininess after
  rounding, masked and unmasked responses (exponent moved by 24576). Transcendentals: series on 128 bits after a table step (tables:
  `gen_fputab.py`), pi with 66 bits in the range reduction, C2 from 2^63 on.
- **Errors, as on an AT:** an unmasked exception calls the machine (`vnb386_fpu_irq`: IRQ 13) and holds BUSY; WAIT and every waiting FPU
  instruction then stand still (they are run again, each time ending the slice) until port F0h (`vnb386_fpu_ready`) or until the error
  is cleared (kinder than an AT, which would hang there). With no machine function: interrupt 16.
- **A page fault** leaves the FPU as it was: memory first, registers last. CR0.ET is set when the FPU is enabled and at reset; the guest
  can clear it, as on a 386DX.
- **Place:** sections `.text.fpu387` (22.7 KB) and `.rodata.fpu387` (2.4 KB), so that the firmware leaves them in flash.

**Checked** (`../tests/fpu`): against the x87 of a Core i7-13700K, 16 groups, 12.5 million vectors, no difference outside the accepted
classes, which are all in the transcendental instructions; the same vectors as Cortex-M33 code, C loop and `fast.S`. Accuracy against
mpmath: see that README.

M33 instructions of one FPU instruction (C loop; `fast.S` adds about 60 for the way to C; `../tests/fpu/fpucost.c`):

| | | | | | |
|---|---|---|---|---|---|
| FNSTSW AX | 59 | FADD ST,STi / m64 | 522 / 622 | FSQRT | 3153 |
| FXCH | 139 | FMUL ST,STi / m64 | 435 / 571 | FSIN, FCOS | 3870, 4225 |
| FCOM ST1 | 230 | FDIV ST,STi | 652 | FPTAN + FSTP | 8648 |
| FLD m64 + FSTP ST0 | 393 | FRNDINT, FPREM (short) | 313, 334 | FLD + FPATAN | 4286 |
| FST m64 | 435 | FIST m32 | 320 | FLD + FYL2X, F2XM1 | 5534, 3859 |

## Tests

On a Linux computer, in this folder, with tiny386 and the BIOS files in place ([../../DEVELOPMENT.md](../../DEVELOPMENT.md)). `co.sh` comes
first: it makes `co/`, a private copy of `../cosim`, which the others use.

| | |
|---|---|
| `./co.sh 4e7` | whole machine against the reference, here the DOS floppy; Windows: `./co.sh 7.7e8 -i win31.ini -e ../ev_enh_dosbox.txt` with `co/img/hd_win31.img` |
| `./fuzz.sh 3000 1` | random instructions on random states against the reference of `fuzzref.py`, all six modes (`-m 3`: one of them; `-f <test> -v`: one test in full). Exit code 0: no difference. `fuzzref.py` takes the patched reference of `../cosim/mkref.py` and puts four more places right that only random code reaches: the far return's error code, accesses that run from RAM into device memory, the instructions of later processors, POPA's page check |
| `gcc -O1 -I. -I../include -o traptest traptest.c vnb386.c && ./traptest` | single step, `vnb386_current_ip` |
| `./speed.sh 300000000 win31.ini -e ../ev_bench.txt` | speed of tiny386, its "fast" variant and ours, same work, all -O2. Needs `(cd co && TINY386=../../tiny386 ./build.sh)` once |
| `./record.sh <out> <end> <ini> -e <events>`; `gcc -O2 -I. -I../include -o replay replay.c vnb386.c`; `./replay <file>` | record what the devices give the CPU; replay it into the CPU alone |
| `sh m33.sh`, `sh m33asm.sh -DVNB386_ASM=1` | build that replay **as Cortex-M33 code** and run it on a 64-bit Arm Linux computer as a 32-bit program: M33 instructions per guest instruction. They copy it over ssh to `PI` and expect recordings in `~/vnb/x86/cpu/rec` there. `sampler.c` + `m33prof.py`: profile of it |
| `dctest.c` | random programs that rewrite descriptors and page tables: does a segment load or jump ever use something out of date? (built like `fuzztest.c`) |

Also `../tests` (1.27 million recorded instructions), `../asmcheck` (the assembly against the C loop) and `../pc/regress.sh`.

## Results (December 2026)

- Whole machine against the reference, **no difference** in registers, flags, port traffic, all RAM and VGA memory: DOS with `dir`, `mem`
  (390 M instructions), Norton SI (410 M), Windows 3.1 standard mode (590 M), 386 enhanced mode with About box, DOS box full screen and
  in a window, Solitaire (760 M). The DOS was an earlier one, not MS-DOS 6.22. With MS-DOS 6.22 from the floppy: no difference in the
  first 30 million (2026-12-26).
- `../tests`: 0 of 1,274,890 vectors fail (run again on this repository's core, 2026-12-26). LLDT, LTR and LMSW at CPL > 0 never read
  their operand; as in the reference a page fault on its address still comes before the #GP(0) (43 vectors record that). STRICT raises
  the #GP(0) at once, as the manual has it.
- `fuzz.sh` (2026-12-26): seeds 1 to 16 with 3,000 tests each and seeds 101 to 104 with 30,000 each, 168,000 tests and 2.04 million
  compared steps: no difference. In 91 of the tests only the next page's accessed bit was ahead (see "Differences" above). Three errors
  planted in a copy of the core were each reported: a wrong bit in a 16-bit read across a page end, a missing accessed bit, an accessed
  bit too many.
  The random test found one error in the core, repaired the same day: MOV to or from CRn, DRn or TRn written with mod other than 3,
  lying at the end of a page, was taken to be as long as its mod says, so the next page was read without need (`insn_len`).
- `fast.S` against the C loop (`../asmcheck`, full, also with the FPU built in): all parts pass. Lockstep over four recordings whole (290 M,
  290 M, 380 M, 755 M instructions), one instruction at a time over the first three whole and a third of the fourth, all 1,274,890
  vectors, 80,000 + 80,000 random tests. This was run on the author's tree; from this repository `asmcheck` was only built, not run.
- The 64-bit build and the M33 build end in the same state after 290 M instructions of Windows, twice.
- STRICT: the enhanced-mode session runs to the same screens. Its extra faults were looked at in samples only.
- Two older errors found by the TLB work and repaired: from V86 mode a gate to a level 3 segment is #GP; the code descriptor is read
  before the frame is written (the frame may fall on the GDT).

## Tried and not taken: decoding guest code once

A cache of pre-decoded blocks (found by host address, EIP base and code size; pages with decoded code lose their TLB write tag) was
built as a prototype and passed `asmcheck full`. It is not in this repository. Measured with a 32 KB cache, M33 instructions per guest
instruction over whole recordings: Windows standard 39.6 -> 34.8 (-12 %), enhanced 43.1 -> 40.0 (-7 %), DOS -11 %, enhanced with DOS
boxes +2 % (slower). It needs about 66 KB of on-chip RAM (26.5 KB code, 7 KB tables, the cache); under 24 KB of cache enhanced mode gets
slower than without. Block entries, look-ups, first decoding and writes near code eat most of the 11 instructions a cached instruction
saves. Not taken: too little gain in enhanced mode for that much RAM. Also measured there: a TLB of 512 or 1024 entries a level changes
nothing; the end-of-instruction checks are about 9 % of all M33 instructions.

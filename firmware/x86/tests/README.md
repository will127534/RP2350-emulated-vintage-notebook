# tests: single instructions, checked against the reference CPU

1.27 million prepared states, each with one instruction (or a sequence of 2 to 5), run once on the reference and recorded. `runtests` replays them on
any CPU with the interface `../include/i386.h` and lists every difference. State of our CPU: [FINDINGS.md](FINDINGS.md).

**The reference (REF)** is tiny386's `i386.c` with the patches of `../cosim/mkref.py`, the same as in `../cosim/CONTRACT.md`. `build.sh` makes it from that
file and rebuilds it when the file changes; **then the vectors must be generated again** (`gen.sh`).

## Use

On a Linux computer, in this folder, with tiny386 in `../tiny386` ([../../DEVELOPMENT.md](../../DEVELOPMENT.md)):

```sh
./build.sh gen ref cpu        # also: orig fast ofast strict (see the top of build.sh; REF compiles in 1-2 min, fast in 5: run it detached)
./gen.sh                      # vec/<group>.vec, all 19 groups, 150 MB, about half a minute;  ./gen.sh far int  only these;  SEED=7 ./gen.sh  other random parts
build/run_ref -s vec/*.vec    # must be 100 %
./findings.sh                 # builds ../cpu/vnb386.c, runs everything, writes FINDINGS.md
build/run_cpu -q -k 5 vec/far.vec            # only what fails, five examples each
build/run_cpu -n "RETF" vec/far.vec          # instructions whose name contains this
build/run_cpu -i 34169 vec/far.vec           # one vector, with complete states
```

From another computer: `./from_pc.sh` copies the CPU files as they are there over ssh, runs `findings.sh` and brings FINDINGS.md back, 15 to 45 s.
On a Windows computer with an x86 processor: `build_realcpu.bat`, then `build\realcpu.exe <files>` (see "How far the results can be trusted").

Speed: all 1.27 million in 4 s on an otherwise idle Pi 5, 15 to 20 s when other jobs load it. A crash, abort or endless loop (0.5 s) in the CPU costs one vector.

## Reading the result

`FAILED` = registers, *defined* flags, selectors, tables, CR0/2/3, any byte of the 128 KB memory, port and device accesses (order, size, value), hidden segment
bases, or the step count differ. Apart from that, and never counted as failures:

- **undefined flags only**: flag bits that Intel leaves undefined (CONTRACT.md section 8 still wants REF's values).
- **undefined result**: SHLD/SHRD with a count above the width; sequences into which undefined flags flow.
- **reference no 386**: REF is known to differ from the manual. *Differing here is right* for a CPU that follows the manual. The kinds are listed with counts at the end,
  with the number of cases in which the CPU raised exactly the exception (vector and error code) that the manual asks for, where the generator worked it out.
- **486+**: 0F B0, C0, C8, 40-4F, A2 ... which no 386 has.

`HIDDEN-SEGMENT`: a dword read through each segment afterwards gives something else: base wrong, or the null check. `COUNT`: `cpui386_get_cycle`.
Group `map` marks all six arithmetic flags as undefined (it is noise over the opcode map; the exact masks are in the other groups).

## What is covered (vectors)

| Group | | |
|---|---|---|
| alu | 161 709 | ADD..CMP, INC DEC NEG NOT TEST XCHG: all pairs of 18-22 edge values and noise, with CF 0/1, 8/16/32 bits, register, memory and immediate forms |
| shift | 77 440 | ROL..SAR (also /6) by 1, CL, Ib with 41 counts from 0 to 255; SHLD SHRD |
| muldiv | 101 363 | MUL IMUL DIV IDIV, all IMUL forms, #DE by zero and overflow, exact -128, -32768, -2^31 |
| bcd | 37 376 | DAA DAS over AL x CF x AF; AAA AAS with 4 values of AH; AAM AAD with 11 bases (0 too) |
| misc | 16 536 | flag instructions, conversions, MOVZX/SX, Jcc and SETcc with all 32 flag combinations, LOOPx/JCXZ, XLAT, moffs, MOV imm |
| bit | 8 672 | BT BTS BTR BTC with registers, immediates, memory with negative and far bit numbers; BSF BSR |
| addr | 203 274 | five plain instructions with **every** ModRM and SIB byte and every segment prefix; all 191 ModRM instructions with every kind of form in real, V86, 16/32-bit, ring 0/3; device memory; LOCK |
| stack | 16 080 | PUSH POP PUSHA PUSHF ENTER (0 to 31) LEAVE CALL RET for the 8 combinations of code, operand and stack size, SP at and over 0 and FFFF, odd |
| string | 52 260 | all seven, 8/16/32 bits, 16/32-bit addresses, REP REPNE, both directions, counts 0 to 17, over a page and over 64K, overlapping, device memory |
| pairs | 96 096 | flag producer; (something that keeps some flags;) flag consumer: 56 x 13 x 33 x 4 (real and 32-bit protected mode, 16- and 32-bit operands), for CPUs with lazy flags |
| seg | 45 346 | MOV POP LxS to a segment register x every descriptor type, DPL, RPL, present, GDT/LDT, from ring 0 and 3; null; table limits; LAR LSL VERR VERW ARPL |
| far | 44 376 | JMP CALL RETF IRET to every descriptor type; call gates (16/32 bits, parameters, ring change, bad inner stack); 32-bit task switches |
| int | 10 980 | INT n (all 256); every gate type by INT, INT3, INTO, #GP, #UD, interrupt, from ring 0, 3, 16-bit, V86; IDT limit; BOUND; IRET/POPF/PUSHF flags by IOPL; IRET to V86 |
| sys | 19 624 | LGDT.. SMSW LMSW CRn DRn CLTS HLT LLDT LTR; into and out of protected mode and paging; I/O bitmap; ESC and WAIT with all EM/MP/TS |
| v86 | 11 200 | 27 sensitive instructions at IOPL 0 to 3, both sizes, with and without paging |
| irq | 54 554 | interrupts, three-instruction slices with STI, MOV SS, HLT, POPF ... as one `cpui386_step(n)`; TF |
| page | 27 060 | 54 memory instructions x 32 page rights x second page x WP x ring; page directory rights; fetch over a page; descriptors on such pages; CR3 and WP changes |
| map | 259 756 | all one-byte and 0F opcodes with 12 prefix combinations and noise operands in all ten environments |
| i486 | 31 188 | what a 386 has not |

**Not covered:** 16-bit TSS (REF has none); segment limits, read-only and execute-only checks (REF has none); anything in which REF gives up: a fault during the delivery of a
fault, V86 interrupts through 16-bit gates or to a ring other than 0 (7 244 candidates dropped); alignment, debug-register breakpoints, NMI (nobody has them);
RDTSC; FPU present; `gen` other than 3; how instruction bytes are fetched from device memory; TLB entries left stale without a flush; the state after a *failed* task switch.
A CPU error that needs a long history (block caches, self-modifying code) is a matter for `../cosim`.

## How far the results can be trusted

- REF replays its own vectors without a difference (run_ref: 1 274 890 of 1 274 890).
- **A real x86** (`realcpu.c`, on the processor of the author's desktop computer, a Core i7-13700K): all 148 705 vectors that use registers only, in 32-bit code (arithmetic, shifts, MUL/IMUL, valid divisions, BCD, bits, conversions, LEA
  address forms, flag pairs): **no difference** in any register or defined flag. About 18 000 differ in undefined flags only.
- Unpatched tiny386 fails 16 836, and 123 132 more in undefined flags, at the instructions of the patches P1 to P19. So the set does find such errors.
- Independent rules: for 25 289 vectors where REF is wrong (segment loads, gates, far transfers, 0F 00 group) the generator works out the manual's exception itself. Our CPU with
  `VNB386_STRICT=1`, written separately, raises exactly that one, vector and error code, in all of them (numbers in FINDINGS.md).

## Where REF is not a 386

Found here; all marked in the vectors (`Rec.why`), so nobody needs to patch REF for them:

1. No type and privilege checks on segment loads and far transfers (known, CONTRACT.md 6); also JMP through a call gate to an inner ring is accepted, and LAR/LSL ignore the DPL of
   system descriptors (TSS, LDT, gates).
2. RETF/IRET, 32-bit: the error code pushed for a bad CS has the frame's upper 16 bits in it. A 386 gives the selector.
3. Gates, call and interrupt: #NP for a target that is not present, before looking at its privilege (#GP).
4. Task switch: TSS limit and the selectors in the new TSS are not checked (#TS).
5. BTS/BTR/BTC read their memory operand twice (seen on device memory).
6. SLDT STR LLDT LTR in real and V86 mode are executed (or give #GP): #UD on a 386.
7. POPA: the slot of ESP is not looked at; CR2 after a page fault there can be the next slot's.
8. TF does nothing. Where our CPU traps, it raises #DB in all 120 single-step vectors for which that is recorded; what it pushes then is not checked.

## tiny386's fast path against its interpreter (both with cosim's patches)

`run_fast` on the same vectors, 1 969 of 1 274 890 differ (and 38 in undefined flags). Kinds; the interpreter is right in each, except perhaps the third:

- BT/BTS/BTR/BTC with a register bit number on memory: negative numbers taken as unsigned (P16 is not in `fast/`).
- ARPL on memory: no dirty bit, no write protection (P11 is not in `fast/`).
- ENTER with 32-bit operand on a 16-bit stack: upper half of EBP 0 (fast; tiny386's interpreter too before P8), or that of ESP (REF).
- MOVS whose source page faults: the destination's dirty bit is set already.
- INT n in V86 mode ends the slice, so `cpui386_step(n)` does fewer instructions (state equal, count behind).
- Unpatched, also: STI, MOV SS, POP SS, IRET miscounted (cosim's F1, F2, P6).

## Strict build: what `FAILED` is there

Looked at by examples of each kind, not one by one: "accessed" bits written to descriptors (MEMORY), the read afterwards refused by a limit or an execute-only CS (HIDDEN-SEGMENT), stack
reads of RETF/IRET with user rights (page), and a bad inner stack or SP over the limit, where the fault in the fault ends in a reset. These are what a 386 does in kind; REF cannot
confirm the details, so limits and these write-backs in the strict build are **not verified** by this set.

## How it works

- **Start states** go in through the interface only: `cpui386_reset`, `cpui386_set_state` (which leaves flat 32-bit segments), then `cpui386_load_seg` for TR, LDTR, `cpu_setflags(VM)`, CS, SS, DS, ES, FS, GS.
  So hidden bases, limits and D/B bits are what the descriptors in guest memory (or selector x 16) say; states with *other* hidden parts ("unreal" mode) are reached by sequences in `sys`.
  Not settable or readable from outside: `halt`, `intr`, DRx, hidden parts, CPL. They show through the next instruction, the count, and the read through each segment.
- **Memory**: 128 KB, the same image for all vectors (layout: top of `gencore.h`), with patches per vector. Base addresses of all segments differ, so a wrong segment shows.
  Every handler begins with PUSH eAX; MOV EAX,CR0: code size, stack size and privilege show in the next steps. Paging maps neighbours apart.
- **One vector** (`vec.h`): `Rec`, then the start fields that differ from the environment's, the result fields that differ from the start, memory patches (instruction last), changed bytes, I/O events, and with
  `O_PROBE` the six reads. `steps` times `cpui386_step(cpu, 1)`, or with `O_SLICE` one `cpui386_step(cpu, steps)`.
- **File**: `FileHdr`, image, environments (`EnvRec`), vectors, names. `MAGIC` changes with the format.
- **Files here**: `gencore.h` (image, environments, encoder, recording), `gen.c` (the groups), `runtests.c`, `realcpu.c`, `vec.h`, `sample/` (two groups, 2.8 MB; `gen.sh` makes the full set).

# tests/fpu: the 80387 of `../../cpu/fpu387.inc` against a real x87

A real x86 processor (a Core i7-13700K under Windows, called "the PC" below) runs each vector as FRSTOR of a complete state, the instruction, FNSAVE; our core does the same on a Linux computer. Compared: control, status and tag word, all
eight registers, 128 bytes of memory, AX, whether the instruction faults, the instruction pointer. Not compared: selectors and opcode (a modern CPU no longer keeps them); the data pointer only where the PC stored one.

```sh
cmd //c '.\build_realfpu.bat'                     # Visual Studio 2019, 32 bits
./build/realfpu.exe <file> <vectors per group> [seed]     # inputs and the real answers
sh run.sh <file> [-g group] [-k examples] [-op hex]       # our core, over ssh on the computer in PI: every difference, by instruction (python show.py <output> <regex> [n]: only what differs)
sh big.sh <folder> 60000 3 4 5                     # whole runs with these seeds, 960,000 vectors each, 15 s
sh m33.sh <file | -> [-DVNB386_ASM=1]              # the same as Cortex-M33 code, and what an instruction costs
sh modes.sh                                        # real-mode layouts; #NM and WAIT with all eight MP EM TS, against tiny386
python truth.py <dump of fputest -dump> [n]        # accuracy of the transcendentals, ours and the PC's, against mpmath
```

`sample/` : 100 vectors of each group with the real answers (`sh run.sh sample/fpu100.ans`).

| Group | |
|---|---|
| arith, arithmem | FADD FSUB(R) FMUL FDIV(R), ST / STi / P and m32 m64 m16i m32i |
| compare | FCOM(P)(P) FUCOM(P)(P) FTST FXAM, all operand sizes |
| load, store | FLD FILD FBLD and constants; FST(P) FIST(P) FBSTP near the ends of each format |
| misc, sqrt, prem | FCHS FABS FXTRACT FRNDINT FSCALE FXCH FFREE FINCSTP; FSQRT; FPREM FPREM1 |
| trig, atan, log, 2xm1, tiny | the transcendentals; `tiny`: down to the denormals |
| control, pending | FLDCW FNSTCW FNSTSW FNSTENV FLDENV FNSAVE FRSTOR in both 32- and 16-bit protected layouts, FNCLEX FNINIT; an error waiting |
| sequence | 2 to 7 instructions in a row |

Operands: a quarter special (zeros, infinities, NaNs of both kinds, denormals, pseudo-denormals, unnormals, pseudo-NaNs, both ends of the range), significands at rounding boundaries for 24, 53 and 64 bits, pairs
that cancel, tie, overflow or underflow; all control words, 40 % with unmasked exceptions; empty and full stacks.

## Results, 2026-12-24 (the author's computers; the answer files are not in this repository, but for `sample/`)

13 runs of 960,000 (seeds 3 to 14, 20), all on the final arithmetic: **0 differences** outside these classes (`accept.h`), all in the transcendental instructions:

| Accepted | Why |
|---|---|
| last bit (2 to 7 % of the transcendental results, never more than one unit) | the PC rounds wrongly there, ours is nearer: next table |
| only C1, or P of an exact FYL2X (x a power of two) | the PC's C1 does not always say which way it rounded, and it calls exact logarithms inexact |
| outside the domain: F2XM1 beyond +-1, FYL2XP1 outside -(1 - sqrt 1/2) .. sqrt 2 - 1 | undefined for a 387 too |

Error in units of the last place, round to nearest, and the results (all rounding modes) that are not the correctly rounded one (`truth.py`, seed 12, 30,000 a group):

| | results | the PC's x87 | ours |
|---|---|---|---|
| F2XM1 | 20,000 | 0.77, 1703 | 0.50, 0 |
| FYL2X | 12,353 | 0.95, 1019 | 0.50, 0 |
| FYL2XP1 | 13,092 | 0.90, 1234 | 0.50, 0 |
| FPATAN | 20,000 | 0.61, 579 | 0.50, 0 |
| FPTAN | 7,701 | 0.70, 285 | 0.50, 3 |
| FSIN, FCOS, FSINCOS | 31,745 | 0.66, 323 | 0.50, 18 |

The 21 of ours for sin, cos, tan: arguments below 2^-68 with a directed rounding mode, where x (or 1) is returned as Intel's do. sin, cos, tan are those of a processor whose pi has 66 bits, as the 387's: true values near multiples
of pi differ, on every Intel x87 alike.

**Where a 387 may differ from both** (no 387 here to ask): the last bit of its transcendentals; how far one FPREM step with C2 = 1 goes; condition codes that the manual leaves undefined; C1. They follow the PC.
**Not covered:** the real-mode environment layouts against a real processor (checked by hand against the manual; tiny386 stores no pointers or tags); operands that run over a segment limit.

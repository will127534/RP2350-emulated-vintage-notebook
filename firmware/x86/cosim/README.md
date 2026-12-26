# cosim: our CPU against tiny386's, instruction by instruction

The whole PC of `../tiny386` (devices, SeaBIOS, disks) runs twice with the same input, once on the reference CPU and once on
ours. `cosim.py` finds the first instruction after which registers, flags, selectors, tables, control registers, instruction
count, memory or port accesses differ. What our CPU has to reproduce: [CONTRACT.md](CONTRACT.md). Results: [FINDINGS.md](FINDINGS.md).

## Use

On a Linux computer, in this folder, with tiny386 and the BIOS files in place ([../../DEVELOPMENT.md](../../DEVELOPMENT.md)):

```sh
./build.sh                         # ref, census and fast (fast takes about 4 minutes; run it detached)
./build.sh ../cpu/vnb386.c         # build/new: the CPU under test (CPUFLAGS="-D..." for its switches)
./run.sh 4e8 -e ev_dos.txt         # compare up to 400 million instructions, or to the first difference
./run.sh 4e8 -a build/ref -b build/fast -e ev_dos.txt      # any two builds
./run.sh 561e6 -i win31.ini -e ev_win_std.txt -f results.md     # another machine; append the result to a file
```

From another computer, with the CPU's files as they are there: `./from_pc.sh 4e8 -e ev_dos.txt` (it copies them over ssh to the computer in `PI`).
`cosim.py` without arguments lists the options. Exit code 0 = no difference, 1 = a difference, 2 = trouble.

One program alone: `./build/ref floppy.ini -n 40000000 -S screen.ppm` (options at the top of `cosim.c`; the BIOS log goes to stdout).
Census: `./build/census floppy.ini -n 26000000 -C census_dos.txt`.

`floppy.ini` starts from `../ref/fdd_work.img`: make it with `python3 ../ref/make_msdos.py <your disks> floppy ../ref/fdd_work.img`. The times in
`ev_dos.txt`, the DOS results in FINDINGS.md and `census_dos.txt` belong to an earlier DOS floppy, not MS-DOS 6.22. They were not made again.
`ev_apps.txt` needs a disk with Norton SI, which is not included.

Windows 3.1: `./run.sh 561e6 -i win31.ini -e ev_win_enh.txt` (or `ev_win_std.txt`). `win31.ini` wants `img/hd_win31.img`, a copy of `../ref/hd_win31.img`.

**`-H`** hashes the state after every single instruction. Without it a wrong flag that nobody uses goes unnoticed: the state is seen only every 1024
instructions (a planted error, OF after SHR by more than 1, passed 400 million instructions of DOS unseen, and was found at instruction 117 994 with `-H`).
Use `-H` for proof, the plain form for speed (about 15 s against 60 s for 400 million on an idle Pi 5).

**Random instructions**: software uses few instruction forms, so also run

```sh
./fuzz.sh 1 10                     # seeds 1 to 10 in all eight modes: real pm16 pm32 pg16 pg32 v86 us16 us32
./fuzz.sh 7 7 pg32                 # one; details of a difference in fuzz_out/pg32_7.txt
REF=build/ref NEW=build/fast ./fuzz.sh 1 3
```

`gen_fuzz.py` writes a "BIOS" of random instruction blocks (what each mode means stands at its top), and the same `cosim.py` compares it.
"until the reference gave up or the guest was stuck": random code ran into something tiny386 answers with `abort()`; everything before it was equal.

## How it is repeatable

- Counts are **vt**: instructions run (`cpui386_get_cycle`) plus those skipped while halted. HLT skips to the next quantum.
- A **quantum** is 1024 vt. Only at its start are devices polled, events given, interrupts raised, and the time moved on:
  4 instructions = 1 microsecond. `time`, `clock_gettime`, `usleep`, `malloc` (zeroed), `cpui386_raise_irq`, `i8259_read_irq` and
  `cpui386_new` are caught by the linker (`--wrap`), so tiny386's device files are compiled **unchanged**. The clock chip starts at 2026-12-24 12:00:00.
- Disk images are copied to `/dev/shm` and the copy is deleted at once; the originals are opened read-only.
- Of tiny386 only the CPU is changed (`i386.c`, `i386ins.def` and the two files of its fast path): `mkref.py` patches a copy (`build/refsrc`) and is the complete list of changes; CONTRACT.md section 1 explains them.

## Events (`-e`)

One a line, `<vt> <what> <argument>`; `#` starts a comment. A key movement every 100000 vt (25 ms).

```
200000000 type dir\n          US keyboard
200000000 key e048            press and release, scan code set 1, hex (also: down, up)
200000000 mouse 10 -5 1       dx dy buttons
200000000 shot name.ppm       the screen at that time (written by both programs, so by the last)
```

## Reading the output

Pass 1 compares a checkpoint every million vt (state, running hash of the state at every quantum, hash of all RAM and VGA memory,
hash of every port access and VGA write). Pass 2 repeats the run with a record every quantum around the difference, pass 3
steps that quantum one instruction at a time, pass 4 dumps both memories. Then:

- *last equal states*: the last line `next: cs:eip  bytes` is **the instruction that goes wrong** (it runs on both from the same state);
- the state after it on either CPU, and `DIFFERENT:` with every differing item, reference first; memory differences with physical address and bytes.
- STI and MOV SS / POP SS take the following instruction with them in one record (CONTRACT.md 2): then the wrong one may be the second.
- `[interrupt 08 taken]`: this record's step began with that interrupt.
- "the difference needs a long slice": stepping hides it. One CPU treats `cpui386_step(n)` differently from n times `cpui386_step(1)`.
- "ended early": the program crashed or aborted; its last log lines are shown.

## What is masked

Nothing. All of EFLAGS is compared, "undefined" flags included, with the values of CONTRACT.md section 8. Not visible, so not compared directly:
hidden segment bases and limits, DR0-7, `halt` and `intr` (these two show in the instruction count).

## Files

`cosim.c` front-end, `cosim.py` comparison, `run.sh` its short form, `from_pc.sh` the same from another computer, `mkref.py` patches, `gen_fuzz.py` and `fuzz.sh` random code, `census.h` instruction counting, `ev_*.txt` inputs, `floppy.ini` the DOS floppy machine
(8 MB, gen 3, no FPU), `win31.ini` the Windows one, `census_*.txt` results (`census_dos.txt`: power-on to `A:\>`; the Windows ones: the event files above, boot included). In a census line `/n` is the modrm reg field of a group opcode (nothing shown = /0 or no group), `mem` a memory operand,
`o32 a16` operand and address size after prefixes.

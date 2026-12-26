# CONTRACT: what a drop-in for tiny386's CPU must reproduce

Written for `../cpu/vnb386.c`. Line numbers are those of `../tiny386/i386.c` at commit 10003c36 unless another file is named.
"REF" is the reference CPU **as the comparison builds it**: tiny386's `i386.c` with the short patch list of section 1.
Where the original and REF differ, the new CPU **follows REF**.

## 1. Patches in REF (made by `mkref.py`; tiny386 itself is untouched)

They remove behaviour that depends on tiny386's internal caches, or on *when* its lazy flags were last folded in.

| # | Original | REF, and what the new CPU implements |
|---|---|---|
| P1 | CMP/TEST directly followed by a *taken* JZ/JNZ ran as **one** step, when the code page happened to be cached (`try_jcc8`, 1761-1782) | no fusion: every instruction is one step. A CPU may fuse inside, but it must count 2 and must not cross the end of the slice |
| P2 | after AND/OR/XOR/TEST, SHL/SHR/SAR, SHLD/SHRD (count != 0), AF was a stale value (mask without AF: 1736, 1831, 1925, 1950, 1974, 1989) | **AF = 0** |
| P3 | BSF/BSR left stale CF PF AF SF OF (2178, 2196) | only ZF changes, the other flags **keep their values** |
| P4 | DAA/DAS left a stale OF (3516, 3537) | **OF = 0** |
| P5 | AAA/AAS took ZF SF PF from an old result, OF stale (3549, 3563) | only AF and CF change; ZF SF PF OF **keep their values** |
| P6 | MOV SS / POP SS made the slice one instruction **longer** (`stepcount++`, 2216, 2564) | as STI: if the slice would end right after it, run one more instruction; else no effect on the length |
| P7 | `cpui386_get_state().ip` was the last *started* instruction (5370) | **EIP of the next instruction to run**, so CS:EIP belong together. (tiny386's PC never calls get_state) |
| P8 | ENTER with level >= 1 used the same stack slot for every push and pushed BP instead of what it points at (3175-3218) | as the 386 manual: push BP; level-1 times: BP -= size, push SS:[BP]; push frame; SP -= bytes. A fault leaves SP and BP as they were. With 32-bit operands on a 16-bit stack EBP gets bits 16-31 of ESP (level 0 too) |
| P9 | OF after MUL/IMUL was worked out from CF at the time of *asking* (489): STC, CLC, CMC, BT*, SAHF after a MUL changed OF | OF is fixed by the MUL; the later instruction changes CF only |
| P10 | ROL with (count & 1F) != 0 but a multiple of the width (8, 16, 24): OF from a zero-extended operand (1843) | OF = sign ^ CF there too. (ROR was right) |
| P11 | ARPL on memory was translated as neither read nor write (i386ins.def, opcode 63) | a read-modify-write: one write translation, dirty bit set and write protection checked even if the RPL needs no change |
| P12 | REP MOVS/STOS/INS/OUTS with 16-bit addresses ran on linearly when SI/DI passed FFFF (or 0 downwards) inside a page (2662, 2764, 2881, 2944) | SI/DI wrap at 64K for every element |
| P13 | MOV to / from segment register numbers 6 and 7 used LDT and TR (2214, 1640) | #UD, before any memory access |
| P14 | ROL/ROR by a multiple of the width and RCL/RCR by width + 1 did not store the (unchanged) operand | stored whenever count & 1F != 0: VGA memory sees a write |
| P15 | VERW of a code segment said "writable" (3661) | ZF = 0 |
| P16 | BT/BTS/BTR/BTC on memory: a negative register offset was unsigned, an immediate >= the operand size moved the address (1218, 1294) | register offset signed (floor), address then masked with 16-bit addressing; immediate modulo the operand size, never moves the address |
| P17 | BOUND translated its operand as a write (3726) | a read |
| P18 | LAR, LSL, VERR, VERW in real and V86 mode read their operand first, so a #PF could come before the #UD (3572, 3628) | #UD at once |
| P19 | LAR, LSL, VERR, VERW swallowed a page fault on the descriptor table and answered ZF = 0 (3581, 3637) | the #PF is raised |

`mkref.py` also has F1 and F2: they put the instruction count of tiny386's own fast path right (`fast/fast_ops.h`, `fast/fast.h`), for `build/fast` only.

## 2. `cpui386_step(cpu, n)` (5153-5185)

In this order:

1. If `intr` and IF: `intr = false`, `halt = false`, *then* `no = cb.pic_read_irq(cb.pic)`, deliver interrupt `no` (section 5).
   Clearing `intr` first matters: `pic_read_irq` may call `cpui386_raise_irq` again for the next request (i8259.c, end of `i8259_read_irq`).
   Delivery is not counted as a step.
2. If `halt`: return at once. No step, no change of cycle. (An interrupt with IF = 0 does not wake it.)
3. Run up to n instructions (`cpu_exec1`, 3962). The slice ends early:
   - **HLT**: counted, `halt = true`, EIP after the HLT, return.
   - **an exception**: the instruction counts one, the exception is delivered inside the same call (5170-5184), return; the rest of the slice is dropped.
     A fault while fetching the *first byte* of an instruction is **not counted** (`cycle++` stands after that fetch, 3991-3992); a fault on any later byte is.
   - **IRET (all forms) and POPF**: return if afterwards `intr && IF` (2342, 2530). The next call takes the interrupt.
   - **STI** (2407-2410): if `intr` is set, exactly one more instruction runs, then return. If the slice would end at the STI, one more instruction runs too.
     Also when IF was 1 already. That following instruction may itself be STI / MOV SS (chain) or HLT.
   - **MOV SS, POP SS** (not LSS): P6.
   - CLI, OUT, a task switch, MOV CR0 and so on do **not** end the slice.
4. `intr` raised by a device *during* the slice, with IF = 1, waits for the next `cpui386_step` (only STI/IRET/POPF look at it).

**One step = one instruction** with all its prefixes. A REP string instruction is **one step** whatever CX is (0 included), and is not interruptible.
A faulting instruction is one step, and one more when it is run again.

`cpui386_get_cycle` (5301): number of steps since `cpui386_new`. **Not** reset by `cpui386_reset`. It must be exact whenever `cpui386_step` has returned.
Inside I/O and memory callbacks it need not be exact: the comparison machine takes its time from the start of the quantum (section 10).

`cpui386_raise_irq` (5291): `intr = true`, nothing else. Level is not tracked; only taking an interrupt clears it, **not** `cpui386_reset`.
If the PIC has nothing left when it is taken, it answers with spurious vector base+7: deliver it.

(vnb386 has single-stepping as an option, `VNB386_TRAP`; `build.sh` compiles it with 0.) There is no trap-flag single-stepping, no debug-register breakpoint, no alignment check, no NMI. TF is stored and pushed, nothing more.
No double fault: an exception during the delivery of an exception aborts the emulator (5183 `TRY1`). A new CPU is free there.

## 3. Reset (5223-5268) and new (5306)

- all 8 registers 0 (EDX too), EFLAGS 0x2, CPL 0, 16-bit code and stack, `halt` false; `intr` and `cycle` keep their values (both 0/false after `new`).
- all selectors, bases, limits 0, except CS = F000, **base 000F0000** (not FFFF0000); EIP = FFF0.
- IDT base 0 limit 3FF; GDT base 0 limit 0; CR0 = 0 (0x10 with an FPU), CR2 = CR3 = 0, DR0-7 = 0; TLB cleared.
- The limit 0 of never-loaded segments matters: see the null check in section 6.
- `cpui386_reset_pm` (5270) is only for direct Linux boot; not used here.

## 4. Which bits exist

- **EFLAGS** (2504-2507): kept bits are 0x37FD7 for gen 3, 0x77FD7 (AC) for gen 4, 0x277FD7 (AC, ID) for gen 5+; bit 1 is always 1, bits 3, 5, 15 always 0.
  Our machine is **gen = 3, fpu = 0**.
- **CR0**: MOV CR0 stores **all 32 bits as written** and reads them back (2281-2286); with an FPU bit 4 is forced to 1. Changing PG, WP or PE clears the TLB.
  LMSW: bits 0-3, cannot clear PE (3326). SMSW: `cr0 & 0xffff`. WP is honoured even for gen 3. CLTS needs no CPL 0 (3422).
- **CR2, CR3** hold all 32 bits; writing CR3 clears the TLB; table addresses use `cr3 & ~0xfff`.
- **CR4** reads 0, writes are ignored, no #UD, for every gen (2272, 2292). CR1, CR5-7: #UD. MOV CRx with CPL != 0: #GP(0). `mod` is ignored.
- **DR0-7**: plain storage, no CPL check, no effect (3304-3314). TR (0F 24 / 0F 26): modrm is read, nothing happens.
- **There is no gating by gen.** CPUID, RDTSC, BSWAP, CMPXCHG, XADD, INVLPG, WBINVD, CMOV, MSRs, SYSENTER, CMPXCHG8B and the long NOPs (0F 0D, 0F 19-1F) run on a gen 3 too.
  What the guest really runs of these is in the census files. A new CPU implements what is there and gives #UD for the rest; REF then has to get the same #UD.
  CPUID leaf 0: EAX 1, "TINY" "386 " "CPU "; leaf 1: EAX = gen << 8, EDX = 0x110 (3797). Guests find a 386 through the EFLAGS bits, so they do not reach it.
- LOCK is accepted in front of anything. Repeated prefixes: the last of each kind wins. 0x82 = 0x80. F1, 0F FF, 0F 0B: #UD. D6 = SALC. Shift group /6 = /4. F6/F7 /1 = TEST.
- **No FPU**: D8-DF: if CR0 & 0xC (EM or TS): #NM; else modrm and displacement are read and nothing happens (3425). WAIT: #NM if (CR0 & 0xA) == 0xA.

## 5. Interrupts and exceptions (`call_isr`, 4629-4922)

- **Real mode** (CR0.PE = 0): vector from IDT base + 4n, limit not checked; pushes FLAGS (16), CS, IP; clears IF, TF. No error codes.
- **Pushed EIP**: the next instruction for INT n, INT3, INTO and external interrupts; the instruction itself for everything else.
- Error code pushed for #DF #TS #NP #SS #GP #PF.
- Protected mode: `off + 7 > idt.limit` -> #GP(off+2+ext). Gate types 5, 6, 7, E, F only. DPL check only for `INT n` (4682); **INT3 and INTO are not checked** (they arrive as exceptions, ext = 1).
  ext = 1 for exceptions *and* external interrupts. Error codes from the gate and its CS carry `| ext`, except #NP for CS (4602).
- Same level, inner level (SS:ESP from the 32-bit or 16-bit TSS), from V86 (pushes GS FS DS ES first, then loads all four with 0), task gate: as written there.
  Cleared after delivery: TF RF NT, and IF for gates 6 and E. Stack pushes are done as CPL 0. If INT n itself faults, EIP goes back to the INT.
- INT n in V86 with IOPL < 3: #GP(0). In V86 the FLAGS image pushed has VM set.
- #PF: CR2 = linear address (for the second page of a crossing access: start of that page); error code bit 0 protection, bit 1 write, bit 2 CPL = 3.
- #DE: on divide by 0 and overflow, registers untouched. IDIV results of exactly -128 / -32768 / -2^31 are allowed. AAM 0: #DE.
- Partly done instructions: REP string instructions keep CX/SI/DI at the faulting element. MOVS: source is translated before destination; CMPS: DS:SI before ES:DI.
  SGDT/SIDT/LGDT/LIDT and far pointers: the lower address first (it decides CR2).
  PUSHA, CALL far, ENTER 0 check all slots first. POP m: SP moves *before* the address is computed, and is restored if the store faults.

## 6. Segments and memory

- **Limits, read-only, execute-only are never checked** (676-687). The only check: with PE = 1 (V86 too), an access through a segment with **limit 0 and selector 0-3** gives #GP(0) (672).
- Loading a selector in protected mode (`set_seg`, 1109): index past the table: #GP(sel & ~3). DS ES FS GS with a system descriptor: #GP(sel & ~3).
  Not present: #NP, for SS #SS. No DPL/RPL/type checks. A **null selector loads GDT entry 0** as it stands (normally zeros, so limit 0).
  The descriptor's "accessed" bit is **not** written to memory. LTR does not set the busy bit; a task switch does.
  CS: CPL = RPL of the new selector, 16/32-bit from D. SS: B gives the SP mask.
- Loading in real mode / V86: base = sel << 4, limit FFFF, flags 0; CS makes the code 16-bit, SS the stack 16-bit. Other segments keep their hidden part when PE changes.
- Selector registers hold 16 bits. MOV r32, Sreg writes 32 bits zero-extended (also SLDT, STR, SMSW); to memory always 16. PUSH Sreg with 32-bit operand: ESP - 4, but only the low **16 bits are written**.
- Addresses: 16-bit addressing masks the offset to 16 bits; base + offset wraps at 32 bits. A 16/32-bit access at offset FFFF goes on linearly (no wrap, no fault).
- EIP: a **taken** relative jump/call/loop masks EIP to 16 bits when the *code segment* is 16-bit (whatever the operand size); running on past FFFF does not wrap.
  In 32-bit code with a 66 prefix, relative jumps do **not** truncate. Near RET/JMP/CALL absolute take 16 bits by operand size.
- **Physical memory**: `phys_mem`, `phys_mem_size` from `new`. RAM is plain from 0 up, **including ROM**: C0000-FFFFF is ordinary writable RAM into which pc.c loads the BIOSes (935-940). There is no ROM protection.
  Above the end: reads 0, writes dropped (766, 816), decided by the first byte's address.
- **iomem callbacks** (756): physical A0000-BFFFF and E0000000 up. One callback of the access's own size (8/16/32), not split into bytes. The region is decided by the first byte's address.
  The callbacks are filled in *after* `cpui386_new` returns: read them through the CB structure, do not copy it in `new`.
  `iomem_write_string` is only offered to REP MOVS upwards from RAM; it may return false ("not taken": then do single writes). Optional; the result is the same.
  `cpu_register_mem` is a no-op for this CPU (pc.c 116).
- **I/O**: IN/OUT/INS/OUTS use the callback of the operand's size, never split. `io_read_string` / `io_write_string` return the count done, or <= 0 for "not taken": then single accesses. For REP INSW from the disk they must give the same bytes.
  Order: permission check, then translate the memory operand, then the port. INS/OUTS with F2: #UD.
  Permission (3367): only if PE and (CPL > IOPL or V86): the TSS bitmap (TSS limit >= 103), else #GP(0). In V86 the bitmap decides even with IOPL = 3.
- **A20 does not exist.** Ports 92h and the keyboard controller only store the bit; FFFF:0010 is physical 100000 always.
- Self-modifying code: a write is seen by the very next instruction fetched. Decoded-block caches must notice guest writes **and** device writes (disk and DMA go straight into `phys_mem` between and during steps).

## 7. Paging

- Two-level 4 KB pages, no 4 MB pages. Rights = PDE & PTE for R/W and U/S; supervisor writes to read-only pages allowed unless CR0.WP. Table 560.
- The accessed bit is set in PDE and PTE when the translation is loaded, the dirty bit in the PTE on each write translation (640), before the data is written. A read-modify-write is one write translation, so it faults as a write.
- System accesses (descriptors, TSS, interrupt stack frames, far CALL/RET/IRET stack in protected mode) are done as supervisor.
- The TLB is cleared by CR3 writes, INVLPG (all of it), PG/WP/PE changes, task switches, reset. A guest that changes a PTE without flushing sees the old one or the new one, by TLB size and layout: a difference of that kind is not an error (one was seen, in random code: FINDINGS.md).

## 8. Flags: every value is compared, none is masked

After patches P2-P5, P9 and P10 all six arithmetic flags have a defined value after every instruction. "Undefined" ones, REF's choice:

| Instruction | |
|---|---|
| AND OR XOR TEST | CF = OF = AF = 0 |
| SHL SHR SAR, count & 1F != 0 | AF = 0. CF = last bit out (0 when count > width; SAR: sign). OF for **every** count: SHL: sign of result ^ CF; SHR: sign of the *operand*; SAR: 0. Count 0: nothing changes |
| SHLD SHRD, count & 1F != 0 | AF = 0; OF = sign(old dest ^ result); CF = last bit out. 16-bit with count > 16: operands swapped, count - 16 (1939, 1962); for SHRD the "old dest" is then the swapped one |
| ROL ROR | if count & 1F != 0: CF = bit 0 / top bit of the result; OF: ROL sign ^ CF, ROR top two bits xor, for every count. Others kept |
| RCL RCR | count = (count & 1F) % (width + 1); if 0 nothing changes; CF, OF as 1860-1890 for every count |
| MUL, IMUL (all forms) | AF = 0. CF = OF = high half significant. ZF, SF, PF from the result as follows: 8-bit forms and 16-bit forms use the **whole** double-width product (MUL 8: the 16-bit product, sign bit 15; 16-bit: the 32-bit product, sign bit 31, also for the two/three-operand IMUL); 32-bit forms use the **low 32 bits** |
| DIV IDIV | no flag changes, except the two oddities 2127 and 2138: DIV 8-bit with AX = 5 and divisor 2 sets ZF; DIV 16-bit with DX:AX = 5555 and divisor 2 clears ZF. **They are copied** |
| BSF BSR | only ZF. Source 0: destination unchanged |
| BT BTS BTR BTC | only CF |
| DAA DAS | OF = 0, rest as 3499-3537 |
| AAA AAS | AF CF only |
| AAM AAD | CF = OF = AF = 0; ZF SF PF from AL |
| CMPXCHG | as CMP accumulator, destination |
| INC DEC | CF kept |
| shifts and rotates of memory with count & 1F = 0 | the operand is still translated as a write (may fault, sets the dirty bit) but not stored |

POPF, IRET: real mode loads all bits of the EFLAGS mask of section 4 (POPF never changes VM). Protected: IOPL kept if CPL > 0, IF kept if IOPL < CPL. V86: IOPL kept; #GP(0) if IOPL < 3.
A 16-bit form keeps bits 16-31. PUSHFD pushes RF and VM as 0.

## 9. Known errors of the reference

Here a new CPU does what a 386 does. If a comparison stops at one of these, it is REF's fault, and REF is patched.

- IRET through NT and all task switches: 32-bit TSS only.

## 10. What the comparison machine does with this interface

- Time: `get_uticks()` = virtual instruction count at the start of the current **quantum** (1024 instructions) / 4, in microseconds. HLT skips to the next quantum. Nothing reads the host's clock.
- Devices are polled and `cpui386_raise_irq` is called only at the start of a quantum, never inside a step.
- A quantum is run either as `cpui386_step(rest of the quantum)` or as many `cpui386_step(1)`. **Both must give the same run**; that is checked too.
- Compared at every quantum (coarse) or every step (fine) through `cpui386_get_state`: 8 registers, next EIP, EFLAGS, 8 selectors (ES CS SS DS FS GS LDT TR), GDT/IDT base and limit, CR0, CR2, CR3, `get_cycle`; and by hash all of RAM and VGA memory at checkpoints.
  Hidden segment bases/limits are not visible in the interface; an error there shows as a wrong address soon after.
- Functions a CPU must have for it to link: `cpui386_new, _reset, _reset_pm, _step, _raise_irq, _set_gpr, _get_cycle, _enable_fpu, _get_state`, `cpu_load8`; and if `fpu.c` is linked, the `cpu_load/store*`, `cpu_setax/getax/setexc/setflags/getflags/abort` helpers.
  `cpu_load8` translates with the current CPL and returns false on a fault.

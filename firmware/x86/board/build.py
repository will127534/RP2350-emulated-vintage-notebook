"""build.py: python build.py all | python build.py pc | python build.py mod <name> <O2|O3|Os> <flash slot | ram> [compiler flags]
  all   the core modules, then the firmware: <B>/fw/x86bench.elf. <B>/std.pak and enh.pak are two recorded Windows sessions packed by pack.c; they are not included.
  pc    the whole machine: <B>/fw/pcboot_flash.elf (devices and VGA run from flash) and pcboot_ram.elf (from RAM),
        pcboot_hot.elf (smallest RAM: shared dispatch, 128 TLB entries, rare functions and all devices in flash); needs vgabios.bin,
        fdd0.img, hd.map, hd.dat in <B>. <name>.bin + .nm: the same without the disks, for a quick change of the program.
  mem   <B>/fw/membench.elf: speed of copies and fills in the PSRAM
  mod   one module: <B>/<name>.bin and .elf (a RAM module can be loaded through the probe: run.py load)
Environment: PANEL=0: pcboot without the notebook's panel; AUTOWIN=0: bench mode for the probe: types win /s, runs 15 s, then waits for pc.py go (both on by default);
             INPUT=0: no keyboard and trackpad (they need PANEL); NET=0: no COM1 and Bluetooth mouse through the ESP32 (they need PANEL);
             SOUND=0: no speaker and Sound Blaster (they need INPUT); ADLIB=0: no AdLib card (it needs SOUND);
             USBHOST=0: no USB keyboards, mice and sticks (they need INPUT);
             SDDISK=0: C: from flash, not from the SD card (sd/); SDCREATE=0: uses the file on the card but does not make it;
             DISK_AT=0x10067000: the disks close behind the program, for chooser/ (default 0x10100000);
             FPU=1: the guest has an 80387 (../cpu/fpu387.inc, 25 KB of flash; not in pcboot_hot); default 1 since the final install of 2026-12-24;
             APM=0: no APM BIOS: the PC knows no battery, core 1 never sleeps (it needs PANEL; apm/);
             SETUPAPP=0: no ports E0h, E1h for the set-up program NOTEBOOK.EXE (it needs NET; net/setup.h);
             GREY=0: colour pictures as black and white dots, 1 bit a dot, as before (it needs PANEL; panel/grey_panel.inc);
             CORE = the core to build (default ../cpu/vnb386.c), B = build folder (default board/build)."""
import os, re, shutil, struct, subprocess, sys
HERE = os.path.dirname(os.path.abspath(__file__)).replace('\\', '/')
B = os.environ.get('B', HERE + '/build')
CORE = os.environ.get('CORE', HERE + '/../cpu/vnb386.c')
# Tools: taken from PATH unless ARM_GCC_BIN (folder of arm-none-eabi-gcc), CMAKE_BIN, NINJA_BIN say otherwise
def _folder(var, exe):
    d = os.environ.get(var) or os.path.dirname(shutil.which(exe) or '')
    if not d: sys.exit('%s not found: put it on PATH or set %s to its folder' % (exe, var))
    return d.replace('\\', '/')
G = _folder('ARM_GCC_BIN', 'arm-none-eabi-gcc') + '/'
CMAKE = _folder('CMAKE_BIN', 'cmake')
NINJA = _folder('NINJA_BIN', 'ninja')
SDK = os.environ.get('PICO_SDK_PATH') or sys.exit('set PICO_SDK_PATH to the Pico SDK (2.3.0)')
PIOASM = ['-Dpioasm_DIR=' + os.environ['PIOASM_DIR']] if os.environ.get('PIOASM_DIR') else []		# a prebuilt pioasm; else the SDK builds one
CF = ('-mcpu=cortex-m33 -mthumb -march=armv8-m.main+fp+dsp -mcmse -mfloat-abi=softfp -DNDEBUG -g -w '
      '-ffunction-sections -fdata-sections').split()		# as the Pico SDK
HOT = '-DVNB386_HOT=__attribute__((section(".hot")))'
T0 = '-DVNB386_THREADED=0'

def run(cmd, **k):
    r = subprocess.run(cmd, capture_output=True, text=True, **k)
    if r.returncode:
        sys.exit('FAILED: ' + ' '.join(cmd)[:300] + '\n' + (r.stdout + r.stderr)[-3000:])
    return r.stdout

def mod(name, opt, where, *flags, asm=None):
    """asm: a function that changes the compiler's assembler text (coretry.py)"""
    ram = where == 'ram'
    text = 0x20012000 if ram else 0x10100000 + int(where) * 0x20000
    hot = 0x20038000 if ram else 0x20012000
    desc = ('%s: -%s %s %s' % (name, opt, where, re.sub(r'[^\w=. -]', '', ' '.join(flags))))[:62]
    out = '%s/%s' % (B, name)
    cc = [G + 'arm-none-eabi-gcc', *CF, '-' + opt, '-DCORE_C="%s"' % CORE, '-DMOD_NAME="%s"' % desc, '-I../include', '-I' + os.path.dirname(CORE), '-I.', *flags]
    src = 'mod.c'
    more = []
    if any('VNB386_ASM=1' in f for f in flags):		# the loop in assembly: ../cpu/fast.S with the structure offsets it needs
        cd = os.path.dirname(CORE)
        od = '%s/asmoff_%s' % (B, name)
        os.makedirs(od, exist_ok=True)
        t = run([*cc, '-S', '-o', '-', cd + '/asm_offsets.c'], cwd=HERE)
        open(od + '/asm_offsets.h', 'w', newline='\n').write(''.join('#define %s %s\n' % tuple(l.split()[1:3]) for l in t.splitlines() if l.startswith('@@ ')))
        more = ['-I' + od, cd + '/fast.S']
    if asm:
        run([*cc, '-S', src, '-o', out + '.s'], cwd=HERE)
        t = asm(open(out + '.s').read())
        src = out + '_x.s'
        open(src, 'w', newline='\n').write(t)
    run([*cc, src, *more, '-nostartfiles', '-static', '-specs=nano.specs',
         '-Wl,--gc-sections,--undefined=hdr,-T,mod.ld,--defsym=TEXT=%d,--defsym=HOT=%d,--defsym=BSS=0x20010000,-Map,%s.map' % (text, hot, out),
         '-o', out + '.elf'], cwd=HERE)
    run([G + 'arm-none-eabi-objcopy', '-O', 'binary', out + '.elf', out + '.bin'])
    d = open(out + '.bin', 'rb').read()
    assert not ram or len(d) <= 0x2a000, 'RAM module too long'
    print(name, len(d), 'bytes')
    return d

COLD = ('task_switch ins outs cmps1 cmps2 cmps4 scas1 scas2 scas4 muldiv8 muldiv32 bcd cpuid len1 sel_probe desc_or single_step cr_write '
        'cpui386_new cpui386_reset cpui386_reset_pm cpui386_delete cpui386_get_state cpui386_set_state cpui386_load_seg cpui386_exec cpu_abort '
        'cpu_load8 cpu_load16 cpu_load32 cpu_store8 cpu_store16 cpu_store32 seg_flat').split()	# under 0.01 % of the time in both recordings

# the coprocessor (../cpu/fpu387.inc) always stays in flash
FPU_FLASH = ['--rename-section=.time_critical.%s.fpu387=.%s.fpu387' % (s, s) for s in ('text', 'rodata')]

def obj(src, name, opt, ram, *flags):
    """one source file to an object; ram: all its code and tables go to on-chip RAM (.time_critical* in the SDK's linker script)"""
    out = '%s/%s.o' % (B, name)
    run([G + 'arm-none-eabi-gcc', *CF, '-' + opt, *flags, '-I../include', '-I../cpu', '-I../pc', '-I../vga', '-c', src, '-o', out], cwd=HERE)
    if src == CORE and any('VNB386_ASM=1' in f for f in flags):	# the loop in assembly: join ../cpu/fast.S to the core's object
        cd = os.path.dirname(CORE)
        od = '%s/asmoff_%s' % (B, name)
        os.makedirs(od, exist_ok=True)
        cc = [G + 'arm-none-eabi-gcc', *CF, '-O1', *flags, '-I../include', '-I' + cd]
        t = run([*cc, '-S', '-o', '-', cd + '/asm_offsets.c'], cwd=HERE)
        open(od + '/asm_offsets.h', 'w', newline='\n').write(''.join('#define %s %s\n' % tuple(l.split()[1:3]) for l in t.splitlines() if l.startswith('@@ ')))
        run([*cc, '-I' + od, '-c', cd + '/fast.S', '-o', out + '.s.o'], cwd=HERE)
        run([G + 'arm-none-eabi-ld', '-r', '-o', out + '.j.o', out, out + '.s.o'])
        os.replace(out + '.j.o', out)
    if ram: run([G + 'arm-none-eabi-objcopy', '--prefix-alloc-sections=.time_critical', *(['--rename-section=.time_critical.text.%s=.text.%s' % (f, f) for f in COLD] if ram == 'hot' else []), out])
    if ram and src == CORE: run([G + 'arm-none-eabi-objcopy', *FPU_FLASH, out])	# a pass of its own: objcopy adds the prefix after renaming

# options of pcboot (CMakeLists.txt) that the environment may set, with their defaults
OPTIONS = {'PANEL': '1', 'INPUT': '1', 'AUTOWIN': '1', 'DISK_AT': '0x10100000', 'NET': '1', 'SOUND': '1', 'ADLIB': '1', 'USBHOST': '1', 'SDDISK': '1', 'SDCREATE': '1', 'FPU': '1', 'APM': '1', 'SETUPAPP': '1', 'GREY': '1'}

def cmake(target):
    env = dict(os.environ, PATH=os.pathsep.join([G, CMAKE, NINJA, os.environ['PATH']]))
    run([CMAKE + '/cmake', '-G', 'Ninja', '-S', HERE, '-B', B + '/fw', '-DCMAKE_BUILD_TYPE=Release', '-DPICO_SDK_PATH=' + SDK, *PIOASM, '-DPICO_NO_PICOTOOL=1', '-DBLOBS=' + B,
         *['-D%s=%s' % (k, os.environ.get(k, v)) for k, v in OPTIONS.items()]], env=env)
    print(run([CMAKE + '/cmake', '--build', B + '/fw', '--target', target], env=env)[-600:])

def pc():
    on = lambda *k: all(os.environ.get(x, '1') != '0' for x in k)
    net, sound = on('NET', 'PANEL'), on('SOUND', 'INPUT', 'PANEL')
    adlib = sound and on('ADLIB')
    more = [*(['-DPC_COM1'] if net else []), *(['-DPC_SOUND=1'] if sound else []), *(['-DPC_ADLIB=1'] if adlib else []), *(['-DPC_APM=1'] if on('APM', 'PANEL') else []), *(['-DPC_SETUP=1'] if net and on('SETUPAPP') else []), *(['-DVNB_GREY'] if on('GREY', 'PANEL') else [])]
    obj(CORE, 'core', os.environ.get('OPT', 'O2'), True, *(os.environ.get('COREFLAGS', '').split()), *(['-DVNB386_FPU=1'] if os.environ.get('FPU', OPTIONS['FPU']) != '0' else []))
    obj(CORE, 'core_hot', 'O2', 'hot', T0, '-DVNB386_TLB_BITS=7')
    for w in ('flash', 'ram', 'hot'):
        for f in ('pc/machine', 'pc/kbc', 'pc/bios', 'vga/vnbvga', 'vga/vnbrender', 'vga/video_vnb', *(['pc/uart'] if net else [])):
            obj('../%s.c' % f, '%s_%s' % (os.path.basename(f), w), 'O2', w == 'ram', '-DPC_LOG_ENTRIES=32', *more)
        if sound:	# only what runs for every sample goes to RAM
            obj('../pc/snd.c', 'snd_' + w, 'O2', False, *more, *(['-DSND_HOT=__attribute__((section(".time_critical.snd")))'] if w == 'ram' else []))
        for f in ('adlib', 'opl2') if adlib else ():
            obj('../pc/%s.c' % f, '%s_%s' % (f, w), 'O2', False, *more, *(['-DOPL_HOT=__attribute__((section(".time_critical.opl")))'] if w == 'ram' else []))
        cmake('pcboot_' + w)
        elf = '%s/fw/pcboot_%s' % (B, w)
        run([G + 'arm-none-eabi-objcopy', '-O', 'binary', '-R', '.disk', elf + '.elf', elf + '.bin'])
        open(elf + '.nm', 'w', newline='\n').write(run([G + 'arm-none-eabi-nm', elf + '.elf']))
        s = dict(l.split()[:2] for l in run([G + 'arm-none-eabi-size', '-A', elf + '.elf']).splitlines() if l.startswith('.'))
        print(w, 'flash', os.path.getsize(elf + '.bin'), 'RAM: code, tables, data', s['.data'], 'zeroed', s['.bss'])

def all_():
    slots = [('f_o2_t1', 'O2', 'f'), ('f_o2_t0', 'O2', 'f', T0), ('f_os_t0', 'Os', 'f', T0), ('f_o3_t1', 'O3', 'f'),
             ('h_o2_t1', 'O2', 'f', HOT), ('h_o2_t0', 'O2', 'f', HOT, T0),
             ('r_o2_t1', 'O2', 'ram'), ('r_o2_t0', 'O2', 'ram', T0), ('r_os_t0', 'Os', 'ram', T0), ('r_o3_t1', 'O3', 'ram')]
    img = b''
    for i, (n, o, w, *fl) in enumerate(slots):
        d = mod(n, o, 'ram' if w == 'ram' else str(i), *fl)
        if w == 'ram':			# main.c load_mod: {magic + 1, length} then the image
            d += bytes(-len(d) % 4)
            d = struct.pack('<II', 0x36384d57, len(d)) + d
        assert len(d) <= 0x20000, 'module too long for its slot'
        img += d + b'\xff' * (0x20000 - len(d))
    open(B + '/modflash.bin', 'wb').write(img)
    cmake('x86bench')
    elf = B + '/fw/x86bench.elf'
    print(run([G + 'arm-none-eabi-objdump', '-h', elf]))
    end = [int(l.split()[0], 16) for l in run([G + 'arm-none-eabi-nm', elf]).splitlines() if l.endswith(' __bss_end__')][0]
    print('RAM used up to %08x (limit 20010000)' % end)
    assert end < 0x20010000

if __name__ == '__main__':
    if len(sys.argv) < 2: sys.exit(__doc__)
    if sys.argv[1] == 'mod': mod(*sys.argv[2:])
    elif sys.argv[1] == 'pc': pc()
    elif sys.argv[1] == 'mem': cmake('membench')
    else: all_()

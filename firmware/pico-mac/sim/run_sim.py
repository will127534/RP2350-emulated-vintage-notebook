"""Build and run the virtual notebook board end to end.

    python sim/run_sim.py [--scenario sim/scenarios/boot.txt] [--seconds 90] [--out sim/out/<name>]
                          [--board vintage_notebook_rp2350b] [--no-build] [--cable reverse|straight]

Steps: (1) tools/gen_wiring.py exports the mainboard and lid-adapter netlists with kicad-cli and resolves every
device pin to its RP2350 GPIO; (2) CMake + Ninja build the real firmware sources with the stand-in SDK and the
simulator (MSYS2 UCRT64 GCC); (3) vboard.exe runs the firmware on the virtual board with the scenario; (4) the
report is summarised and the run's expectations are checked. Exit code 0 = everything passed.

Outputs in the run folder: uart.log (firmware console), sim.log, report.json, wiring.txt, wiring_report.md,
frames/*.png (panel images), audio.wav / audio_raw.wav, codec_regs.log, summary.md.
"""
import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
FW = os.path.dirname(HERE)
UCRT = os.environ.get('UCRT64_BIN', r'C:\msys64\ucrt64\bin')
NINJA = os.environ.get('NINJA') or shutil.which('ninja') or sys.exit('ninja not found: put it on PATH or set NINJA')
CMAKE = os.environ.get('CMAKE') or shutil.which('cmake') or sys.exit('cmake not found: put it on PATH or set CMAKE')
if not os.environ.get('PICO_SDK_PATH'):
    sys.exit('set PICO_SDK_PATH to the Pico SDK (its register and TinyUSB headers are used)')
SDK = [('-D%s=%s' % (k, os.environ[k].replace(os.sep, '/'))) for k in ('PICO_SDK_PATH', 'PIOASM') if os.environ.get(k)]


def env():
    e = dict(os.environ)
    e['PATH'] = UCRT + os.pathsep + e.get('PATH', '')     # never C:\msys64\usr\bin (cygwin DLL clash)
    return e


def run(cmd, **kw):
    print('+', ' '.join('"%s"' % c if ' ' in c else c for c in cmd), flush=True)
    return subprocess.run(cmd, env=env(), **kw)


def build(board):
    bdir = os.path.join(HERE, 'build', board)
    if not os.path.exists(os.path.join(bdir, 'build.ninja')):
        os.makedirs(bdir, exist_ok=True)
        r = run([CMAKE, '-S', HERE, '-B', bdir, '-G', 'Ninja', '-DCMAKE_MAKE_PROGRAM=' + NINJA.replace(os.sep, '/'),
                 '-DCMAKE_C_COMPILER=' + os.path.join(UCRT, 'gcc.exe').replace(os.sep, '/'), '-DSIM_BOARD=' + board,
                 '-DCMAKE_BUILD_TYPE=RelWithDebInfo'] + SDK)
        if r.returncode:
            sys.exit('cmake configure failed')
    r = run([CMAKE, '--build', bdir, '-j', '12'])
    if r.returncode:
        sys.exit('build failed')
    return os.path.join(bdir, 'vboard.exe')


def expectations(out, uart):
    """Checks on the whole run, in addition to the model failures in report.json."""
    rep = json.load(open(os.path.join(out, 'report.json'), encoding='utf-8'))
    notes = {(n['component'], n['key']): n['value'] for n in rep['notes']}
    res = []

    def exp(ok, text):
        res.append((bool(ok), text))
    m = re.search(r'PSRAM detected: (\d+) bytes', uart)
    exp(m and int(m.group(1)) == 16 * 1024 * 1024, 'firmware detects the 16 MB PSRAM (%s)' % (m.group(0) if m else 'no line'))
    exp('USB HID mount' in uart and 'proto=Keyboard' in uart, 'the keyboard on hub port 4 enumerates through the USB switches')
    exp('Launching core 1' in uart, 'core 1 (emulator) launched')
    frames = [f for f in os.listdir(os.path.join(out, 'frames'))] if os.path.isdir(os.path.join(out, 'frames')) else []
    exp(len(frames) >= 2, 'the panel received and displayed frames (%d PNG files)' % len(frames))
    disp = [v for (c, k), v in notes.items() if c == 'panel' and 'frame' in k.lower()]
    exp(disp, 'panel frame count noted: %s' % ', '.join(disp))
    wav = os.path.join(out, 'audio_raw.wav')
    exp(os.path.exists(wav) and os.path.getsize(wav) > 44, 'the codec received I2S audio frames (audio_raw.wav %s bytes)'
        % (os.path.getsize(wav) if os.path.exists(wav) else 'missing'))
    exp(not any(f['component'] in ('panic',) for f in rep['failures']), 'no simulator panic')
    return rep, res


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--scenario', default=os.path.join(HERE, 'scenarios', 'boot.txt'))
    ap.add_argument('--seconds', type=float, default=90.0)
    ap.add_argument('--out', default=None)
    ap.add_argument('--board', default='vintage_notebook_rp2350b')
    ap.add_argument('--cable', default='reverse')
    ap.add_argument('--no-build', action='store_true')
    ap.add_argument('--no-video-pause', action='store_true', help='skip the firmware 35 s boot LCD freeze')
    a = ap.parse_args()
    out = os.path.abspath(a.out or os.path.join(HERE, 'out', time.strftime('run_%Y%m%d_%H%M%S')))
    if os.path.exists(out):
        shutil.rmtree(out)
    os.makedirs(out)

    r = run([sys.executable, os.path.join(HERE, 'tools', 'gen_wiring.py'), out, '--cable', a.cable])
    if r.returncode:
        sys.exit('wiring generation failed')
    exe = os.path.join(HERE, 'build', a.board, 'vboard.exe') if a.no_build else build(a.board)

    with open(os.path.join(out, 'uart.log'), 'w', encoding='utf-8', errors='replace') as ulog:
        p = subprocess.Popen([exe, '--out', out, '--scenario', os.path.abspath(a.scenario), '--seconds', str(a.seconds)] + (['--no-video-pause'] if a.no_video_pause else []),
                             stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env(), cwd=out)
        for raw in p.stdout:
            line = raw.decode('utf-8', 'replace')
            ulog.write(line)
            ulog.flush()
            sys.stdout.write(line)
        rc = p.wait()
    uart = open(os.path.join(out, 'uart.log'), encoding='utf-8', errors='replace').read()
    if not os.path.exists(os.path.join(out, 'report.json')):
        sys.exit('vboard exited with %d and wrote no report' % rc)
    rep, res = expectations(out, uart)
    lines = ['# Virtual board run', '', '- folder: `%s`' % out, '- status: %s, %.1f s, exit %d' % (rep['status'], rep['sim_seconds'], rc),
             '', '## Expectations', ''] + ['- %s %s' % ('PASS' if ok else 'FAIL', t) for ok, t in res]
    lines += ['', '## Model / wiring failures (%d kinds)' % len(rep['failures']), '']
    lines += ['- `%s` x%d: %s' % (f['component'], f['count'], f['text']) for f in rep['failures']] or ['- none']
    lines += ['', '## Notes', ''] + ['- %s.%s = %s' % (n['component'], n['key'], n['value']) for n in rep['notes']]
    open(os.path.join(out, 'summary.md'), 'w', encoding='utf-8').write('\n'.join(lines) + '\n')
    print('\n'.join(lines))
    ok = all(x for x, _ in res) and not rep['failures']
    sys.exit(0 if ok else 1)


if __name__ == '__main__':
    main()

#!/usr/bin/env python3
"""check_repo.py: consistency checks of this repository. Needs Python 3.8+ and git; `sh` and `bash` for the shell check.

    python tools/check_repo.py            all checks; exit code 1 if one fails

Checks: scripts are executable in git and start with #!; Python and shell syntax; a Python file that imports a module of
another folder sets sys.path; relative links, anchors and images of every Markdown page; paths named in the main pages
exist; no ROM, disk image, key, Windows or DOS file and nothing over 20 MB; no private paths or addresses; every .3mf and
.zip opens."""
import ast, os, re, shutil, subprocess, sys, zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
os.chdir(ROOT)
bad = []


def fail(check, text):
    bad.append((check, text))


def git(*a):
    return subprocess.run(['git', *a], capture_output=True, text=True, check=True).stdout


FILES = {}                       # path -> mode
for line in git('ls-files', '-s').splitlines():
    meta, path = line.split('\t', 1)
    if os.path.exists(path.strip('"')):          # a file deleted but not yet staged is left out
        FILES[path.strip('"')] = meta.split()[0]


def text(path):
    with open(path, 'rb') as f:
        return f.read()


# 1. scripts
for p, mode in FILES.items():
    head = text(p)[:2]
    if head == b'#!' and mode != '100755':
        fail('mode', '%s starts with #! but is not executable: git update-index --chmod=+x' % p)
    if p.endswith('.sh') and head != b'#!':
        fail('mode', '%s has no #! line' % p)

# 2. Python syntax, and imports from other folders
PY = [p for p in FILES if p.endswith('.py')]
STD = set(sys.stdlib_module_names) if hasattr(sys, 'stdlib_module_names') else set()
HOME = {}
for p in PY:
    HOME.setdefault(os.path.basename(p)[:-3], set()).add(os.path.dirname(p))
for p in PY:
    src = text(p).decode('utf-8', 'replace')
    try:
        tree = ast.parse(src, p)
    except SyntaxError as e:
        fail('python', '%s:%s %s' % (p, e.lineno, e.msg))
        continue
    for n in ast.walk(tree):
        names = [a.name for a in n.names] if isinstance(n, ast.Import) else \
                [n.module] if isinstance(n, ast.ImportFrom) and n.module and not n.level else []
        for m in names:
            m = m.split('.')[0]
            if m in STD or m not in HOME or os.path.dirname(p) in HOME[m]:
                continue
            if 'sys.path' not in src:
                fail('import', '%s imports %s, which is in %s, and sets no sys.path' % (p, m, ', '.join(sorted(HOME[m]))))

# 3. shell syntax
for p in FILES:
    if not p.endswith('.sh'):
        continue
    first = text(p).split(b'\n', 1)[0].decode()
    sh = 'bash' if 'bash' in first else 'sh'
    if not shutil.which(sh):
        continue
    r = subprocess.run([sh, '-n', p], capture_output=True, text=True)
    if r.returncode:
        fail('shell', '%s: %s' % (p, r.stderr.strip().splitlines()[-1] if r.stderr.strip() else 'syntax error'))

# 4. Markdown: links, anchors, images
MD = [p for p in FILES if p.endswith('.md')]
OURS = lambda p: '/external/' not in p and not p.endswith('README_UPSTREAM.md') and 'qmk_vnb_keymap' not in p


def slug(h):
    h = re.sub(r'`|\*|!\[[^\]]*\]\([^)]*\)', '', h.strip().lower())
    h = re.sub(r'\[([^\]]*)\]\([^)]*\)', r'\1', h)
    return re.sub(r'[^\w\- ]', '', h).replace(' ', '-')


ANCHORS = {}
for p in MD:
    seen, out, fence = {}, set(), False
    for l in text(p).decode('utf-8', 'replace').splitlines():
        if l.startswith('```'):
            fence = not fence
        m = None if fence else re.match(r'#{1,6}\s+(.*?)\s*#*$', l)
        if m:
            s = slug(m.group(1))
            k = seen.get(s, 0)
            seen[s] = k + 1
            out.add(s if not k else '%s-%d' % (s, k))
    ANCHORS[p] = out
for p in filter(OURS, MD):
    body = re.sub(r'```.*?```', '', text(p).decode('utf-8', 'replace'), flags=re.S)
    for t in re.findall(r'\]\(([^)\s]+)(?:\s+"[^"]*")?\)', body):
        if re.match(r'[a-z]+:', t):
            continue
        path, _, frag = t.partition('#')
        dest = os.path.normpath(os.path.join(os.path.dirname(p), path)).replace('\\', '/') if path else p
        if not os.path.exists(dest):
            fail('link', '%s -> %s: no such file' % (p, t))
        elif frag and dest.endswith('.md') and frag not in ANCHORS.get(dest, ()):
            fail('link', '%s -> %s: no such heading' % (p, t))

# 5. the main pages name only files that are here
MAIN = ['README.md', 'LICENSE.md', 'hardware/README.md', 'case/README.md', 'firmware/README.md', 'firmware/DEVELOPMENT.md',
        'firmware/pico-mac/README.md', 'firmware/x86/README.md'] + [p for p in MD if p.startswith('docs/') and p.count('/') == 1]
NOT_HERE = re.compile(r'^(build|msdos_disks|x86/(tiny386|img|bios\.bin|vgabios\.bin)|x86/ref/(shots|win31files))(/|$)|'
                      r'(^|/)(incbin|incbin_pb100|out|shots|win31files)(/|$)|\.(rom|img|iso|elf|bin|ppm|net)$|[<*$~]|^(target|interface)/|^/')
ELSEWHERE = {'PC/WIN31.HDD',                                          # a file on the SD card
             'keyboards/solderparty/keebdeck_basic/keymaps/vnb',      # a folder in QMK
             'pc/opltest/oplt'}                                       # a program that a build script makes
BASES = ['firmware', 'firmware/x86', 'firmware/pico-mac', 'hardware/mainboard']
for p in MAIN:
    if p not in FILES:
        fail('pages', 'main page %s is missing' % p)
        continue
    body = re.sub(r'```.*?```', '', text(p).decode('utf-8', 'replace'), flags=re.S)
    for t in re.findall(r'`([^`\s]+/[^`\s]*|[\w\-]+\.(?:py|sh|md|c|h|S|pio|cfg|ps1|csv|txt|json|kicad_\w+|step|stl|3mf|pdf))`', body):
        t = t.rstrip('.,:;')
        if NOT_HERE.search(t) or re.match(r'[a-z]+:', t):
            continue
        d = os.path.dirname(p)
        if t in ELSEWHERE:
            continue
        tries = [os.path.join(d, t), t] + [os.path.join(b, t) for b in BASES]
        if '/' not in t:
            if any(os.path.basename(f) == t for f in FILES):
                continue
        if not any(os.path.exists(x) for x in tries):
            fail('pages', '%s names `%s`, which is not in the repository' % (p, t))

# 6. what must not be here
NEVER = re.compile(r'\.(rom|img|iso|dsk|hda|hdd|key|pem|drv|fon|[23]gr|386|exe|com|dll|sys|uf2|elf)$|(^|/)(bios|vgabios)\.bin$|(^|/)\.env$', re.I)
for p in FILES:
    if NEVER.search(p):
        fail('content', '%s: this kind of file does not belong here' % p)
    if os.path.getsize(p) > 20 << 20:
        fail('content', '%s is over 20 MB' % p)

# 7. private paths and addresses (text files only)
PRIVATE = [(re.compile(rb'[A-Za-z]:[\\/]+Users[\\/]', re.I), 'a Windows user folder'),
           (re.compile(rb'\b192\.168\.\d+\.\d+'), 'a home network address'),
           (re.compile(rb'--ser(?:ial)?[ =][0-9A-F]{12,}|usb-[A-Za-z_]+_[0-9A-F]{12,}'), 'a device serial number'),
           (re.compile(rb'\bsk-(?!test_)[A-Za-z0-9_\-]{20,}'), 'something like an API key')]
MADE_UP = {'firmware/x86/board/net/test/setup/session.py'}           # the address a simulated modem reports
SKIP = re.compile(r'\.(png|jpe?g|pdf|step|stl|3mf|zip|kicad_pcb|wrl|bin|gbr|drl)$|/external/|^tools/check_repo\.py$', re.I)
for p in FILES:
    if SKIP.search(p):
        continue
    d = text(p)
    for rx, what in PRIVATE:
        m = rx.search(d)
        if m and p not in MADE_UP:
            fail('private', '%s:%d has %s' % (p, d[:m.start()].count(b'\n') + 1, what))

# 8. archives
for p in FILES:
    if p.lower().endswith(('.3mf', '.zip')):
        try:
            with zipfile.ZipFile(p) as z:
                broken = z.testzip()
            if broken:
                fail('archive', '%s: %s is damaged' % (p, broken))
        except zipfile.BadZipFile as e:
            fail('archive', '%s: %s' % (p, e))

for check in sorted({c for c, _ in bad}):
    print('%s:' % check)
    for c, t in bad:
        if c == check:
            print('  ' + t)
print('%d files, %d Python, %d shell, %d Markdown: %s' % (
    len(FILES), len(PY), sum(p.endswith('.sh') for p in FILES), len(MD), 'FAILED, %d problems' % len(bad) if bad else 'all checks passed'))
sys.exit(1 if bad else 0)

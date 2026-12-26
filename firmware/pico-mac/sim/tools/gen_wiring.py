"""Board wiring for the virtual notebook board, from the KiCad netlists.

    python gen_wiring.py <out_dir> [--cable reverse|straight] [--no-export]

Exports fresh netlists from the mainboard and lid-adapter schematics (kicad-cli), joins them through the hinge
cable, and resolves every device pin the simulator's models use to the RP2350 GPIO whose net reaches it.
Device pins are looked up by the pin *number* of the part on the board and named from the part's datasheet
pin table (tools/pins_*.json), not from the KiCad symbol, so a symbol or wiring error shows up as a model that
does not see its signal.

Joins:
  - series parts: resistors / ferrites / inductors of 100 ohm or less (0R links, series terminations), not DNP;
  - resistor arrays (4x0402 convex: pin i <-> 9-i), same rule;
  - the hinge FFC: mainboard J2 pin k <-> adapter J2 pin map(k). Default 'reverse' (map(k) = N+1-k): the
    motherboard connector is bottom-mounted and wired in reverse for the flat, untwisted cable
    (the two connectors are numbered in opposite directions);
  - the panel FPC: adapter J1 contact k = panel pin 33-k.
Pulls: a resistor > 100 ohm from a net to a supply or GND.

Writes <out_dir>/wiring.txt (read by sim/hal/sim_wiring.c) and <out_dir>/wiring_report.md.
"""
import json
import os
import re
import shutil
import subprocess
import sys
from collections import defaultdict, deque

from kinet import Netlist

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, '..', '..', '..', '..'))          # repository root
MB_SCH = os.path.join(ROOT, 'hardware', 'mainboard', 'mainboard.kicad_sch')
AD_SCH = os.path.join(ROOT, 'hardware', 'display_adapter', 'display_adapter.kicad_sch')
MB_NET_FALLBACK = os.path.join(ROOT, 'hardware', 'mainboard', 'out', 'mainboard.net')
AD_NET_FALLBACK = os.path.join(ROOT, 'hardware', 'display_adapter', 'out', 'display_adapter.net')
KICAD_CLI = os.environ.get('KICAD_CLI') or shutil.which('kicad-cli') or 'kicad-cli'

GND_RE = re.compile(r'^(/[^/]+/)?(GND|GNDA|GNDD|AGND|DGND|PGND|VSS)$', re.I)
SUP_RE = re.compile(r'^(/[^/]+/)?(\+.*|VBUS.*|VSYS.*|VBAT.*|BAT\+|VDD.*|VCC.*|.*3V3.*|.*1V8.*|.*1V1.*|.*5V.*)$', re.I)


def ohms(value):
    v = value.strip().upper().replace('Ω', '').replace('OHM', '')
    if 'DNP' in v or 'DNF' in v:
        return None
    if v.startswith('0R') or v in ('0', '0R'):
        return 0.0
    m = re.match(r'^(?:\d+X)?(\d+(?:\.\d+)?)([RKM]?)(\d*)', v)
    if not m:
        return None
    num, unit, frac = m.groups()
    x = float(num + ('.' + frac if frac else ''))
    return x * {'': 1, 'R': 1, 'K': 1e3, 'M': 1e6}[unit]


def is_dnp(comp):
    f = comp['fields']
    return 'DNP' in comp['value'].upper() or any(k.upper() in ('DNP', 'DNF', 'DO NOT POPULATE') for k in f) \
        or f.get('Exclude from BOM', '') not in ('', 'no', 'No')


def export(sch, net_out, fallback):
    try:
        r = subprocess.run([KICAD_CLI, 'sch', 'export', 'netlist', '-o', net_out, sch], capture_output=True,
                           text=True, timeout=180)
        if r.returncode == 0 and os.path.exists(net_out):
            return net_out, 'exported from %s' % sch
        return fallback, 'kicad-cli failed (%s); used %s' % (r.stderr.strip()[:200], fallback)
    except Exception as e:  # noqa: BLE001
        return fallback, 'kicad-cli not run (%s); used %s' % (e, fallback)


def pin_table(name):
    path = os.path.join(HERE, name)
    if not os.path.exists(path):
        print('warning: %s missing, that device is left out' % name)
        return {'pins': {}}
    return json.load(open(path, encoding='utf-8'))


class Board:
    def __init__(self, mb, ad, cable):
        self.nl = {'mb': mb, 'ad': ad}
        self.adj = defaultdict(set)       # node -> nodes joined in series
        self.pulls = defaultdict(list)    # node -> [(up/down, ohms, 'side:REF')]
        self.joins = []
        for side, nl in self.nl.items():
            for ref, c in nl.comps.items():
                if not re.match(r'^(R|RN|FB|L)\d', ref):
                    continue
                pins = nl.pins_of(ref)
                r = ohms(c['value'])
                if r is None or is_dnp(c):
                    continue
                pairs = []
                if ref.startswith('RN'):
                    n = len([p for p in pins if p.isdigit()])
                    pairs = [(str(i), str(n + 1 - i)) for i in range(1, n // 2 + 1)]
                elif '1' in pins and '2' in pins:
                    pairs = [('1', '2')]
                for a, b in pairs:
                    na, nb = (side, pins.get(a)), (side, pins.get(b))
                    if na[1] is None or nb[1] is None:
                        continue
                    if r <= 100.0:
                        self.adj[na].add(nb)
                        self.adj[nb].add(na)
                        self.joins.append('%s:%s %s' % (side, ref, c['value']))
                    else:
                        for x, y in ((na, nb), (nb, na)):
                            if self.kind(y) == 'gnd' and self.kind(x) is None:
                                self.pulls[x].append(('down', r, '%s:%s' % (side, ref)))
                            elif self.kind(y) == 'sup' and self.kind(x) is None:
                                self.pulls[x].append(('up', r, '%s:%s' % (side, ref)))
        # hinge cable
        mbj = mb.pins_of('J2')
        adj_ = ad.pins_of('J2')
        n = len([p for p in mbj if p.isdigit()])
        n2 = len([p for p in adj_ if p.isdigit()])
        self.cable_ways = (n, n2)
        for k in range(1, n + 1):
            j = (n + 1 - k) if cable == 'reverse' else k
            a, b = mbj.get(str(k)), adj_.get(str(j))
            if a and b:
                self.adj[('mb', a)].add(('ad', b))
                self.adj[('ad', b)].add(('mb', a))
        # RP2350 GPIOs and other MCU pins
        self.gpio_of = {}
        self.mcu_pin = defaultdict(list)
        for (ref, pin), net in mb.pin_net.items():
            if ref != 'U1':
                continue
        for net, nodes in mb.nets.items():
            for ref, pin, fn in nodes:
                if ref != 'U1':
                    continue
                f = re.sub(r'_\d+$', '', fn)
                m = re.match(r'GPIO(\d+)', f)
                if m:
                    self.gpio_of[('mb', net)] = int(m.group(1))
                else:
                    self.mcu_pin[('mb', net)].append(f)

    def kind(self, node):
        net = node[1]
        if GND_RE.match(net):
            return 'gnd'
        if SUP_RE.match(net):
            return 'sup'
        return None

    def group(self, node):
        seen, q = {node}, deque([node])
        while q:
            x = q.popleft()
            for y in self.adj[x]:
                if y not in seen:
                    seen.add(y)
                    q.append(y)
        return seen

    def resolve(self, node):
        """-> (value, detail): value is a GPIO number, 'LOW', 'HIGH', 'PULL_LOW', 'PULL_HIGH', 'OTHER', 'NC'."""
        if node[1] is None:
            return 'NC', 'pin not in netlist'
        g = self.group(node)
        gpios = sorted({self.gpio_of[x] for x in g if x in self.gpio_of})
        if len(gpios) > 1:
            return gpios[0], 'CONFLICT: also GPIO%s' % ','.join(map(str, gpios[1:]))
        if gpios:
            return gpios[0], ''
        kinds = {self.kind(x) for x in g}
        if 'gnd' in kinds:
            return 'LOW', 'tied to GND'
        if 'sup' in kinds:
            return 'HIGH', 'tied to %s' % [x[1] for x in g if self.kind(x) == 'sup'][0]
        pulls = [p for x in g for p in self.pulls.get(x, [])]
        if pulls:
            d = pulls[0]
            return ('PULL_HIGH' if d[0] == 'up' else 'PULL_LOW'), 'pulled %s %g ohm (%s)' % (d[0], d[1], d[2])
        mcu = [f for x in g for f in self.mcu_pin.get(x, [])]
        if mcu:
            return 'OTHER', 'MCU:' + '/'.join(mcu)
        if node[1].startswith('unconnected-'):
            return 'NC', node[1]
        # anything else on the net?
        others = []
        for x in g:
            for ref, pin, fn in self.nl[x[0]].nets.get(x[1], []):
                others.append('%s:%s.%s' % (x[0], ref, pin))
        return ('OTHER' if len(others) > 1 else 'NC'), ' '.join(others[:6])


def main():
    out = sys.argv[1]
    cable = 'reverse'
    if '--cable' in sys.argv:
        cable = sys.argv[sys.argv.index('--cable') + 1]
    os.makedirs(out, exist_ok=True)
    if '--no-export' in sys.argv:
        mbp, mbs = MB_NET_FALLBACK, 'used existing %s' % MB_NET_FALLBACK
        adp, ads = AD_NET_FALLBACK, 'used existing %s' % AD_NET_FALLBACK
    else:
        mbp, mbs = export(MB_SCH, os.path.join(out, 'mainboard.net'), MB_NET_FALLBACK)
        adp, ads = export(AD_SCH, os.path.join(out, 'display_adapter.net'), AD_NET_FALLBACK)
    mb, ad = Netlist(mbp), Netlist(adp)
    b = Board(mb, ad, cable)

    lines = ['# generated by sim/tools/gen_wiring.py; do not edit',
             '# mainboard netlist: %s' % mbs, '# adapter netlist: %s' % ads,
             '# hinge cable: %s, mainboard J2 %d ways, adapter J2 %d ways' % (cable, b.cable_ways[0], b.cable_ways[1])]
    report = ['# Virtual board wiring', '', '- mainboard netlist: %s' % mbs, '- adapter netlist: %s' % ads,
              '- hinge cable: %s (mainboard J2 %d ways, adapter J2 %d ways)' % ((cable,) + b.cable_ways), '']
    checks = []

    def check(ok, cid, text):
        checks.append((ok, cid, text))

    if b.cable_ways[0] != b.cable_ways[1]:
        check(False, 'cable.ways', 'mainboard J2 has %d ways, adapter J2 %d' % b.cable_ways)

    # ---- device pins
    devices = []   # (device, side, ref, table, contact_map)
    devices.append(('panel', 'ad', 'J1', pin_table('pins_ls060.json'), lambda p: str(33 - int(p))))
    devices.append(('codec', 'mb', 'U5', pin_table('pins_aic3100.json'), None))
    devices.append(('psram', 'mb', 'U3', pin_table('pins_is66wvs16m8.json'), None))
    devices.append(('flash', 'mb', 'U2', pin_table('pins_w25q128jv.json'), None))
    devices.append(('usbmux_mcu', 'mb', 'U65', pin_table('pins_ts3usb221a.json'), None))
    devices.append(('usbmux_porta', 'mb', 'U66', pin_table('pins_ts3usb221a.json'), None))
    report += ['## Device pins', '', '| device | pin | function | resolves to | net | detail |', '|---|---|---|---|---|---|']
    resolved = {}
    for dev, side, ref, table, cmap in devices:
        nl = b.nl[side]
        if ref not in nl.comps:
            check(False, '%s.missing' % dev, '%s:%s not in the netlist' % (side, ref))
            continue
        pins = nl.pins_of(ref)
        for contact, net in sorted(pins.items(), key=lambda kv: int(kv[0]) if kv[0].isdigit() else 999):
            if not contact.isdigit():
                continue
            devpin = cmap(contact) if cmap else contact
            fn = table['pins'].get(devpin)
            if fn is None:
                continue
            val, detail = b.resolve((side, net))
            resolved[(dev, fn)] = (val, net, detail)
            lines.append('wire %s %s %s %s' % (dev, fn.replace(' ', '_'), val, net))
            report.append('| %s | %s%s | %s | %s | %s | %s |' % (dev, devpin, (' (%s:%s.%s)' % (side, ref, contact)) if cmap else '',
                                                                  fn, val, net, detail))
            if 'CONFLICT' in detail:
                check(False, '%s.%s.conflict' % (dev, fn), detail)

    # ---- GPIO pulls and what each GPIO reaches
    report += ['', '## RP2350 GPIOs', '', '| GPIO | net | external pulls | reaches |', '|---|---|---|---|']
    by_gpio = defaultdict(list)
    for (dev, fn), (val, net, detail) in resolved.items():
        if isinstance(val, int):
            by_gpio[val].append('%s.%s' % (dev, fn))
    for node, g in sorted(b.gpio_of.items(), key=lambda kv: kv[1]):
        grp = b.group(node)
        pulls = [p for x in grp for p in b.pulls.get(x, [])]
        for d, r, via in pulls:
            lines.append('pull %d %s %d %s' % (g, d, int(r), via))
        report.append('| %d | %s | %s | %s |' % (g, node[1], ', '.join('%s %g (%s)' % p for p in pulls),
                                                  ', '.join(sorted(by_gpio.get(g, [])))))
        lines.append('gpionet %d %s' % (g, node[1].split('/')[-1]))

    # ---- static checks on the memory bus (QSPI pads are not GPIOs)
    def same_mcu(dev, fn, want):
        v = resolved.get((dev, fn))
        ok = v is not None and v[0] == 'OTHER' and ('MCU:' + want) in v[2].split(' ')[0].split('/') or \
            (v is not None and v[0] == 'OTHER' and want in v[2])
        check(bool(ok), '%s.%s' % (dev, fn), '%s %s -> %s (want RP2350 %s)' % (dev, fn, v, want))
    for dev, names in (('flash', {'CLK': 'QSPI_SCLK', 'DI(IO0)': 'QSPI_SD0', 'DO(IO1)': 'QSPI_SD1', '/WP(IO2)': 'QSPI_SD2',
                                   '/HOLD(IO3)': 'QSPI_SD3', '/CS': '~{QSPI_SS}'}),
                       ('psram', {'CLK': 'QSPI_SCLK', 'SI/SIO0': 'QSPI_SD0', 'SO/SIO1': 'QSPI_SD1', 'SIO2': 'QSPI_SD2',
                                  'SIO3': 'QSPI_SD3'})):
        for fn, want in names.items():
            same_mcu(dev, fn, want)
    v = resolved.get(('psram', 'CE#'))
    check(v is not None and v[0] == 0, 'psram.CE#', 'psram CE# -> %s (want GPIO0, XIP_CS1)' % (v,))

    # ---- USB path: which mux setting connects the MCU to the hub upstream / port A
    mux_s = {r: resolved.get((d, 'S')) for d, r in (('usbmux_mcu', 'U65'), ('usbmux_porta', 'U66'))}
    mux_oe = {r: resolved.get((d, 'OE')) for d, r in (('usbmux_mcu', 'U65'), ('usbmux_porta', 'U66'))}
    s_gpios = {v[0] for v in mux_s.values() if v and isinstance(v[0], int)}
    for ref in ('U65', 'U66'):
        lines.append('usbmux %s S %s OE %s' % (ref, mux_s[ref][0] if mux_s[ref] else 'NC', mux_oe[ref][0] if mux_oe[ref] else 'NC'))

    def usb_reach(level):
        """From the MCU USB D+ net, follow series parts and the muxes set to S=level (OE low). Returns the set of
        part pins reached on the far side (ref.pinfunction)."""
        start = [x for x, fns in b.mcu_pin.items() if 'USB_DP' in fns]
        if not start:
            return set()
        extra = defaultdict(set)
        for ref in ('U65', 'U66'):
            oe = mux_oe[ref][0] if mux_oe[ref] else 'NC'
            if oe not in ('LOW',):
                continue
            p = mb.pins_of(ref)
            side = '2' if level else '1'
            for a, bb in ((p['8'], p['3' if side == '2' else '1']), (p['7'], p['4' if side == '2' else '2'])):
                extra[('mb', a)].add(('mb', bb))
                extra[('mb', bb)].add(('mb', a))
        seen, q = {start[0]}, deque([start[0]])
        while q:
            x = q.popleft()
            for y in b.adj[x] | extra[x]:
                if y not in seen:
                    seen.add(y)
                    q.append(y)
        hits = set()
        for x in seen:
            for ref, pin, fn in mb.nets.get(x[1], []):
                if ref in ('U67', 'U10') or ref.startswith('J2'):
                    hits.add('%s.%s' % (ref, re.sub(r'_\d+$', '', fn)))
        return hits

    for g in sorted(s_gpios):
        for level in (0, 1):
            hits = usb_reach(level)
            to_hub = any(h.startswith('U67.DPU') for h in hits)
            lines.append('usbpath %d %d hub_upstream %s %s' % (g, level, 'yes' if to_hub else 'no', ','.join(sorted(hits)) or '-'))
            report.append('')
            report.append('USB path with GPIO%d = %d: MCU D+ reaches %s' % (g, level, ', '.join(sorted(hits)) or 'nothing'))
    kb = [x for x in mb.pins_of('U10').items() if x[0] in ('19', '20')]
    hub = mb.pins_of('U67')
    kb_ok = dict(kb).get('20') == hub.get('6') and dict(kb).get('19') == hub.get('5')
    check(kb_ok, 'usb.keyboard_on_hub_port4', 'STM32F042 PA12/PA11 (pins 20/19) on CH334F DP4/DM4 (pins 6/5): %s / %s vs %s / %s'
          % (dict(kb).get('20'), dict(kb).get('19'), hub.get('6'), hub.get('5')))

    for ok, cid, text in checks:
        lines.append('check %s %s %s' % ('ok' if ok else 'fail', cid, text.replace('\n', ' ')))
    report += ['', '## Static checks', ''] + ['- **%s** `%s`: %s' % ('ok' if ok else 'FAIL', cid, text) for ok, cid, text in checks]
    open(os.path.join(out, 'wiring.txt'), 'w', encoding='utf-8').write('\n'.join(lines) + '\n')
    open(os.path.join(out, 'wiring_report.md'), 'w', encoding='utf-8').write('\n'.join(report) + '\n')
    nfail = sum(1 for c in checks if not c[0])
    print('wiring: %d device pins, %d GPIOs, %d checks, %d failed -> %s' % (len(resolved), len(b.gpio_of), len(checks), nfail,
                                                                           os.path.join(out, 'wiring.txt')))


if __name__ == '__main__':
    main()

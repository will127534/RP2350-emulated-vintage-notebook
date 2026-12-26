"""apmstat.py (beside pc.py): what `pc.py ram apm' prints: battery, idle calls, rest"""
import sys, time
def show(SYM, rd, wr, a, D):
    """apm [seconds] | apm bat <percent> [ac|chg] | apm bat off | apm spin <0|1> | apm nap <seconds|off>"""
    if 'pc_apm_stat' not in SYM: sys.exit('this firmware has no APM (APM=0)')
    if a and a[0] == 'spin': wr(SYM['apm_board_spin'], [int(a[1])]); return
    if a and a[0] == 'nap': wr(SYM['pc_apm_nap_after_ms'], [0xffffffff if a[1] == 'off' else int(float(a[1]) * 1000)]); return
    if a and a[0] == 'bat':
        wr(SYM['apm_board_test'], [0 if a[1] == 'off' else 0x100 | int(a[1]) | (0x200 if a[2:] else 0) | (0x400 if a[2:] == ['chg'] else 0)]); return
    def get():
        p = rd(SYM['pc_apm_stat'], 31); k = dict(zip('pm errors last connect version rests skips halts naps ms us since power events'.split(), p[16:])); k['calls'] = p[:16]
        b = rd(SYM['apm_board_stat'], 9); k['b'] = dict(zip('sleeps timer wakes ms us longest left right percent'.split(), b)); d = D(); k['now'], k['insn'] = d['us'], d['insn']; return k
    x = get(); sec = float(a[0]) if a else 2; time.sleep(sec); y = get(); b = y['b']; dt = (y['now'] - x['now']) & 0xffffffff or 1
    pw = y['power']; vs = lambda v: '%.2f V' % (v / 100) if v else 'none'
    print('battery: left %s, right %s, told to the PC: %s, mains %s%s%s' % (vs(b['left']), vs(b['right']), '%d %%' % (pw & 255) if pw & 255 != 255 else 'not known', ('no', 'yes', '?', 'not known')[pw >> 8 & 3],
        ', charging' if pw >> 10 & 1 else '', ' (as the PC last heard it)' if y['calls'][10] or y['calls'][11] else ' (the PC has not asked yet)'))
    print('APM BIOS: %s, version %d.%d; calls %s; %d through the protected-mode entry; %d refused (last %04x), %d events given' % (('nobody connected', 'connected in real mode', 'connected, 16-bit', 'connected, 32-bit')[y['connect']],
        y['version'] >> 8, y['version'] & 255, ' '.join('53%02x:%d' % (i, n) for i, n in enumerate(y['calls']) if n) or 'none', y['pm'], y['errors'], y['last'], y['events']))
    up = (y['now'] / 1e3 - y['since']) or 1
    print('idle: %d calls, %d rested, %d returned at once; %d pauses while a DOS program waited for a key; the PC at rest (HLT and idle calls) %.1f of %.1f s = %.1f %%' % (y['calls'][5], y['rests'], y['skips'], y['naps'], y['ms'] / 1e3, up / 1e3, 100 * y['ms'] / up))
    r = (y['ms'] - x['ms']) * 1000 + y['us'] - x['us']; s = (b['ms'] - x['b']['ms']) * 1000 + b['us'] - x['b']['us']
    print('last %.1f s: at rest %.1f %%, core 1 asleep %.1f %%, %.3f M instructions/s, %.0f idle calls/s, %.0f sleeps/s (longest ever %.1f ms), woken by core 0 %.0f/s' % (dt / 1e6, 100 * r / dt, 100 * s / dt,
        ((y['insn'] - x['insn']) & 0xffffffff) / dt, (y['calls'][5] - x['calls'][5]) * 1e6 / dt, (b['sleeps'] - x['b']['sleeps']) * 1e6 / dt, b['longest'] / 1e3, (b['wakes'] - x['b']['wakes']) * 1e6 / dt))

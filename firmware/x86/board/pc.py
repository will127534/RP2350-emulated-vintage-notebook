#!/usr/bin/env python3
"""pc.py <flash|ram|hot> <command> ...: the whole machine (pcboot.c) through the debug probe. The first word names the ELF whose addresses are used.
  go [hd=0|1] [vram=0|1] [render=0|1|2] [slice=n] [fast=0|1] [run=ms] [flat=0|1] [keep=0|1: the disk's changes] ['until|type' ...]   start the machine again, e.g. go hd=1 'C:\\>|win /3\\n'
     run=0: for ever. A build with the panel draws on core 0 (render=2) unless told otherwise; only its `hot' one has room for vram=1
  panel [file.pbm]	a build with the panel: is it scanning, how many pictures went out; the file: what the driver sends, turned back
  flat		(screen quiet) lines where the guest's screen, the frame and the driver's picture are not the same
  hold <0|1>		1: send the panel nothing more (it keeps its picture), 0: go on
  input [clear]		keyboard and trackpad, stage by stage: does the chip answer, what came from it, what the PC got
  press <key> [ctrl|shift|alt|gui ...] | move <dx> <dy> | clicks <n>	as if they came from the two drivers (a letter, digit, enter, esc, tab, space, f1..f12, del, up, ...)
  grey [levels | 16 | own | text | move | part | onebit | match a b | off | scan | clear | set k=v ... | shot file]	colour pictures in the panel's grey levels: state, test patterns, settings (panel/greystat.py beside pc.py)
  sd [list]		drive C: on the SD card: where it runs from, the file, what was read and written, errors; list: the names in the card's top folder and in PC
  sdcheck [/DIR/FILE.EXT ...]	reads FATs and folders straight from the card and checks them like chkdsk (sd/test/fatcheck.py beside pc.py); shows the files named
  (go ... sd=0: from the disk in flash instead; ahead=n: lines of 8 KB read at once; remake=1: ALL OF C: ANEW from the flash, what was saved there is lost)
  sdget <file>		the whole drive C: from the card into a file here, the PC standing still meanwhile. Do this before sdput or remake=1 (sd/sdxfer.py beside pc.py)
  sdput <file> [yes]	a disk image as drive C: on the card: says how much differs; with yes writes it (WHAT WAS SAVED ON C: IS LOST), checks it and resets the chip
  apm [seconds] | apm bat <percent> [ac|chg] | apm bat off | apm spin <0|1> | apm nap <seconds|off>	battery, idle calls, rest, core 1 asleep; a test battery; no sleep; when DOS programs that wait for a key are paused (apm/apmstat.py beside pc.py)
  sound [clear | tone <0|1> | reg <page> <register>]	codec, plug, speaker stage, samples, under-runs, last DSP commands (audio/sndstat.py beside pc.py)
  usb [clear]		the USB host port: power, hub, who is plugged in, reports, the watches, the stick (drive D:)
  usb off | on | again | drop <ms> [n [step]] | cut <n> (each in the middle of a request) | own <byte> | idle <n> | key <mod> <hid> | mouse <dx> <dy> <buttons> | gone	(usb/usb_host.c, usb_test)
  net [clear]		the ESP32's link: Wi-Fi, bytes through COM1, UART, Bluetooth mouse
  setup			the set-up program's requests to the ESP32 and how they ended (never anything about a password)
  stat | log | text | shot <file.pbm> | wait [s] | prof <seconds> <file> [core]"""
import os, struct, sys, time
os.chdir(os.path.dirname(os.path.abspath(__file__)))
sys.path += [os.path.dirname(os.path.abspath(__file__)) + '/' + d for d in ('apm', 'audio', 'panel', 'sd', 'sd/test')]
from probe import ocd, rd, wr
SYM = {}
for l in open('pcboot_%s.nm' % sys.argv[1]):	# two things may have one name (pcboot.c's P and a file's own static P): the one all files see wins, whatever nm's order
    l = l.split()
    if len(l) == 3 and (l[2] not in SYM or l[1].isupper()): SYM[l[2]] = int(l[0], 16)
a = sys.argv[2:]
PANEL = 'lcd_stage_a' in SYM
def unturn(b):
    """the driver's 800 gate lines of 75 bytes, 1 = white (line 0 = left edge, its first dot at the bottom) as a PBM: 100 bytes a line, 1 = black"""
    o = bytearray(60000)
    for x in range(800):
        for g in range(75):
            c = b[x * 75 + g] ^ 255
            for k in range(8):
                if c >> (7 - k) & 1: o[(599 - g * 8 - k) * 100 + (x >> 3)] |= 128 >> (x & 7)
    return b'P4\n800 600\n' + bytes(o)
def panel():
    now = lambda: [rd(SYM[n], k) for n, k in (('n_sync', 1), ('debug_lcd_frames_sent', 1), ('debug_lcd_frames_skipped_busy', 1), ('debug_lcd_movie', 1), ('debug_lcd_sync_lost', 1), ('debug_lcd_us', 4), ('debug_video_init_stage', 1), ('panel_hold', 1), ('timer', 1))]
    SYM['timer'] = 0x400b0028		# TIMER0 TIMERAWL
    p = now(); time.sleep(3); q = now(); dt = ((q[8][0] - p[8][0]) & 0xffffffff) / 1e6
    print('OVSYNC pulses %d, %.2f a second; pictures sent %d, %.2f a second; skipped %d; mode %d (1 = the panel is the clock); OVSYNC lost %d times; init stage %d (12 = done); hold %d' % (
        q[0][0], (q[0][0] - p[0][0]) / dt, q[1][0], (q[1][0] - p[1][0]) / dt, q[2][0], q[3][0], q[4][0], q[6][0], q[7][0]))
    print('last picture: turned in %d us, begun %d us after OVSYNC, %d us after the one before (longest %d)' % tuple(q[5]))
CLK = 300e6
def D():
    v = rd(SYM['D'], 12 + 14 + 3 + 22 + 8 + 1)
    d = dict(zip('magic runs state us insn step n_ev missing ovl_used sys_hz m1 pad'.split(), v))
    q = struct.unpack('<7Q', struct.pack('<14I', *v[12:26]))
    d.update(zip('c_step c_draw c_disk c_all stall hit acc'.split(), q))
    d.update(zip('draws drawn maxdraw'.split(), v[26:29]))
    c = v[29:]
    d.update(bios=c[0], retries=c[1], port_in=c[14], port_out=c[15], irqs=c[16], disk_r=c[17], disk_w=c[18], sec_r=c[19], sec_w=c[20])
    if d['magic'] != 0x33434250: sys.exit('machine firmware not running? magic %08x' % d['magic'])
    return d
def stat():
    d = D(); n = d['insn'] or 1
    print('run %(runs)d state %(state)d (1 running, 2 finished), step %(step)d' % d, '| %.2f s, %.2fM instructions, %.2f M/s over all, %.2f M/s inside the CPU core' % (d['us'] / 1e6, n / 1e6, n / d['us'] if d['us'] else 0, n / (d['c_step'] / CLK) / 1e6 if d['c_step'] else 0))
    t = d['c_all'] or 1
    print('time: core and device calls %.1f %%, of it cache-miss stall %.1f %% (%.1f cyc/ins of %.1f, miss %.3f/ins); drawing %.1f %% (%d calls, %d drew, longest %.2f ms); disk %.1f %%; the rest %.1f %%' % (
        100 * d['c_step'] / t, 100 * d['stall'] / (d['c_step'] or 1), d['stall'] / n, d['c_step'] / n, (d['acc'] - d['hit']) / n, 100 * d['c_draw'] / t, d['draws'], d['drawn'], d['maxdraw'] / 3e5,
        100 * d['c_disk'] / t, 100 * (t - d['c_step'] - d['c_draw']) / t))
    if 'boot_info' in SYM:
        c, k = rd(SYM['boot_info'], 2); N = {16: 'power on', 17: 'brown-out', 18: 'reset button (RUN)', 19: 'debugger', 21: 'rescue', 22: 'watchdog', 23: 'watchdog', 24: 'watchdog', 25: 'core power down', 26: 'glitch', 27: 'system reset', 28: 'watchdog'}
        print('chip started %d times since power-on or the last debugger reset; last cause %08x: %s' % (k, c, ', '.join(sorted({N[i] for i in N if c >> i & 1}))))
    if 'pc_fpu_stat' in SYM:
        f = rd(SYM['pc_fpu_stat'], 3); print('coprocessor: ' + ('%d instructions, %d errors (IRQ 13)' % (rd(f[2], 1)[0], f[1]) if f[0] else 'none'))
    if 'flat_stat' in SYM:
        f = rd(SYM['flat_stat'], 6); print('flat path: entered %d times (last %.2f ms, longest %.2f), left %d times (last %.2f ms, longest %.2f): %s' % (f[0], f[2] / 3e5, f[3] / 3e5, f[1], f[4] / 3e5, f[5] / 3e5, 'on' if f[0] > f[1] else 'off'))
    print('bios calls %(bios)d, port in %(port_in)d out %(port_out)d, irqs %(irqs)d, disk calls r %(disk_r)d w %(disk_w)d, sectors r %(sec_r)d w %(sec_w)d' % d)
    return d
def log():
    d = D(); v = rd(SYM['ev'], 8 * d['n_ev']) if d['n_ev'] else []
    nm = {1: 'text seen', 2: 'typed', 3: 'picture changes', 4: '... last change', 5: 'video mode'}
    for i in range(0, len(v), 8):
        k, us, ins, cs, cd, sec, st, arg = v[i:i + 8]
        print('%9.3f s %9.3fM ins  core %8.3f s  draw %6.3f s  sectors %5d  stall %6.3f s  %s %x' % (us / 1e6, ins / 1e6, cs / 3e5, cd / 3e5, sec, st / 3e5, nm[k], arg))
if a[0] == 'go':
    p = dict(hd=1, vram=1, render=2 if PANEL else 1, slice=512, fast=1, run=15000, flat=1, sd=1, ahead=0, remake=0, keep=0); st = []
    for x in a[1:]:
        if '|' in x: st.append(x.split('|'))
        else: k, v = x.split('='); p[k] = int(v)
    w = [p['hd'], p['vram'], p['render'], p['slice'], p['fast'], p['run'] * 1000]
    b = b''.join(u.encode().ljust(24, b'\0') + t.replace('\\n', '\n').encode().ljust(40, b'\0') for u, t in st).ljust(512, b'\0')
    if 'flat_off' in SYM: wr(SYM['flat_off'], [1 - p['flat']])
    if 'pcdisk_off' in SYM: wr(SYM['pcdisk_off'], [1 - p['sd']]); p['ahead'] and wr(SYM['pcdisk_ahead'], [p['ahead']]); p['remake'] and wr(SYM['pcdisk_create'], [2])
    if 'ovl_keep' in SYM: wr(SYM['ovl_keep'], [p['keep']])
    wr(SYM['P'] + 4, w + list(struct.unpack('<128I', b))); wr(SYM['P'], [1])
elif a[0] == 'apm': import apmstat; apmstat.show(SYM, rd, wr, a[1:], D)
elif a[0] == 'grey': import greystat; greystat.show(SYM, rd, wr, a[1:])
elif a[0] == 'sound': import sndstat; sndstat.show(SYM, rd, wr, a[1:])
elif a[0] == 'stat': stat()
elif a[0] == 'log': log()
elif a[0] == 'text':
    b = struct.pack('<500I', *rd(SYM['text'], 500)).decode('latin1')
    print('\n'.join(b[i:i + 80].rstrip() for i in range(0, 2000, 80)).rstrip())
elif a[0] == 'shot':
    b = struct.pack('<15000I', *rd(SYM['frame'], 15000))
    open(a[1], 'wb').write(b'P4\n800 600\n' + (b if PANEL else bytes(x ^ 255 for x in b))); n = sum(bin(x).count('1') for x in b); print('white dots', 480000 - n if PANEL else n)
elif a[0] == 'flat':	# when the screen is quiet: guest's memory = frame = what the driver sends?
    g, b, s = (struct.pack('<15000I', *rd(SYM[n], 15000)) for n in ('flat_buf', 'frame', 'lcd_stage_a'))
    s = unturn(s)[11:]; on = rd(SYM['flat_stat'], 2); D_ = lambda p, q: sorted({i // 100 for i in range(60000) if p[i] != q[i]})
    x = D_(bytes(c ^ 255 for c in g), b) if on[0] > on[1] else 'path off'; y = D_(b, s)
    print('lines of the frame that differ from the guest\'s memory: %s; of the driver\'s picture from the frame: %s' % (x or 'none', y or 'none'))
elif a[0] == 'panel':
    panel()
    if 'grey_stat' in SYM:
        import greystat; greystat.line(SYM, rd)
        if len(a) > 1 and rd(SYM['grey_stat'], 1)[0]: sys.exit('the picture is in grey now: pc.py ... grey shot <x.pgm>')
    if len(a) > 1: open(a[1], 'wb').write(unturn(struct.pack('<15000I', *rd(SYM['lcd_stage_a'], 15000))))
elif a[0] == 'sd':
    F = ('magic state fresult stage card_sectors fs_type cluster free_mb sectors extents first made make_total verified reads sec_read writes sec_written card_cmds_r card_sec_r card_cmds_w card_sec_w '
         'us_r us_w max_us_r max_us_w retries errors lost back last_write_us parked start_us n_top n_pc list bad_lba bad_result').split()
    s = dict(zip(F, rd(SYM['pcdisk_stat'], len(F))))
    print('C: %s; stage %d, FatFs answer %d%s' % ({0: 'not asked for, or being made just now', 1: 'on the SD card', 2: 'on the SD card, made at this start', 10: 'in flash (sd=0)', 11: 'in flash: NO CARD', 12: 'in flash: the card CANNOT BE READ', 13: 'in flash: the card is TOO FULL',
        14: 'in flash: PC/WIN31.HDD is NOT A DISK of ours', 15: 'in flash: the file is not there and this build does not make it', 16: 'in flash: card ERROR', 17: 'POWER SWITCH OFF', 19: 'in flash: a transfer to the card was CUT OFF, run sdput again', 18: 'NOT MADE: the disk in flash is not the one of this program (flash the whole ELF)'}.get(s['state'], '?'), s['stage'], s['fresult'], '' if s['magic'] == 0x4b534450 else ' (start not finished)'))
    print('card: %.2f GB, %s, clusters of %d KB, %d MB free; %d entries in the top folder, %d in PC; start took %.2f s' % (s['card_sectors'] / 2e6 * 1.024, {1: 'FAT12', 2: 'FAT16', 3: 'FAT32', 4: 'exFAT'}.get(s['fs_type'], '-'), s['cluster'] // 2, s['free_mb'], s['n_top'], s['n_pc'], s['start_us'] / 1e6))
    print('file PC/WIN31.HDD: %d sectors (%.1f MB) in %d pieces, the first at card sector %d; made %d of %d, compared %d' % (s['sectors'], s['sectors'] / 2048, s['extents'], s['first'], s['made'], s['make_total'], s['verified']))
    print('PC: %(reads)d reads, %(sec_read)d sectors; %(writes)d writes, %(sec_written)d sectors' % s)
    for n, c, x in (('read', 'r', 'r'), ('written', 'w', 'w')):
        k, m, u = s['card_cmds_' + c], s['card_sec_' + c], s['us_' + c]; print('card %s: %d commands, %d sectors, %.2f s, longest %.1f ms%s' % (n, k, m, u / 1e6, s['max_us_' + c] / 1e3, '; %.2f ms a command, %.2f MB/s' % (u / k / 1e3, m * 512 / u) if k and u else ''))
    print('repeated %d, failed disk calls %d (last sector %d, result %x); card pulled %d, back %d' % tuple(s[k] for k in 'retries errors bad_lba bad_result lost back'.split()))
    if s['writes']: print('last write %.1f s ago, on the card' % (((rd(0x400b0028, 1)[0] - s['last_write_us']) & 0xffffffff) / 1e6))
    if a[1:] and s['list']:
        for t, at, n in (('top folder', s['list'], min(s['n_top'], 64)), ('PC, as found at the start', s['list'] + 4096, min(s['n_pc'], 16))):
            print(t + ':')
            v = struct.pack('<%dI' % (16 * n), *rd(at, 16 * n)) if n else b''
            for i in range(n):
                z, w, f = struct.unpack_from('<QII', v, 64 * i); d, h = w >> 16, w & 0xffff
                print('  %13s  %04d-%02d-%02d %02d:%02d  %02x  %s' % ('<folder>' if f & 16 else z, (d >> 9) + 1980, d >> 5 & 15, d & 31, h >> 11, h >> 5 & 63, f, v[64 * i + 16:64 * i + 64].split(b'\0')[0].decode('utf8', 'replace')))
elif a[0] in ('sdget', 'sdput'): import sdxfer; sdxfer.main(SYM, rd, a)
elif a[0] == 'sdcheck':
    from fatcheck import check
    at = rd(SYM['pcdisk_stat'], 36)[35] + 0x4000; seen = {}
    def read(l, n):
        for x in range(l, l + n):
            if x in seen: continue
            wr(SYM['pcdisk_req'], [0, l, n]); wr(SYM['pcdisk_req'], [1])
            while rd(SYM['pcdisk_req'], 1)[0]: time.sleep(.05)
            if rd(SYM['pcdisk_req'], 4)[3]: sys.exit('sector %d cannot be read' % l)
            v = struct.pack('<%dI' % (n * 128), *rd(at, n * 128)); seen.update({l + i: v[i * 512:i * 512 + 512] for i in range(n)}); break
        return b''.join(seen[x] for x in range(l, l + n))
    check(read, a[1:])
elif a[0] == 'hold': wr(SYM['panel_hold'], [int(a[1])])
elif a[0] == 'input':
    F = 'makes breaks unmapped last_hid sc_makes sc_breaks moves sum_x sum_y downs ups pk pk_x pk_y pk_downs mouse_on unheard full tests n_log'.split()
    v = rd(SYM['input_stat'], 20 + 48); sg = lambda x: x - (x >> 31 << 32)
    s = dict(zip(F, map(sg, v))); k = rd(SYM['kbd_i2c_status'], 8); t = rd(SYM['trackpad_status'], 21)
    print('keyboard chip: %s; %d polls, %d reports, %d bad; last report %s' % ('answers' if k[0] else 'NO ANSWER', k[1], k[2], k[3], struct.pack('<3I', *k[5:])[:10].hex(' ')))
    print('  keys down %(makes)d, up %(breaks)d, without a PC code %(unmapped)d, last HID %(last_hid)02xh -> scan codes to the PC: make %(sc_makes)d, break %(sc_breaks)d' % s)
    print('trackpad: %s; product %d, firmware %d.%d, %d x %d; %d reports, %d errors (last %xh), set up %d times, state %d; fingers %d at %d,%d' % (
        'answers' if t[0] else 'NO ANSWER', t[1], t[3] >> 8, t[3] & 255, t[17], t[18], t[4], t[5], t[19], t[6], t[15], t[7], sg(t[8]), sg(t[9])))
    print('  switch now %d, taps %d; movements %d, together %d,%d dots; button down %d, up %d' % (t[12], t[14], s['moves'], s['sum_x'], s['sum_y'], s['downs'], s['ups']))
    print('  -> PC mouse %s; packets %d, together %d,%d counts; button down %d; ignored while off %d; queue full %d; tests from the probe %d' % (
        'on' if s['mouse_on'] else 'off (as of the last event)', s['pk'], s['pk_x'], s['pk_y'], s['pk_downs'], s['unheard'], s['full'], s['tests']))
    n = s['n_log']; W = {1: 'key down, HID %02xh', 2: 'key up, HID %02xh', 3: 'scan code to the PC %04xh', 4: 'button %d'}
    for i in range(max(0, n - 16), n):
        us, w, x = v[20 + 3 * (i & 15):23 + 3 * (i & 15)]
        print('  %9.3f s  %s' % (us / 1e6, W.get(w, '? %d') % (x & 0x7fff) + (', make' if w == 3 and x >> 15 else '')))
    if a[1:] == ['clear']: wr(SYM['input_stat'], [0] * 68)
elif a[0] == 'net':
    if 'net_stat' not in SYM: sys.exit('this firmware has no net part (NET=0)')
    sg = lambda x: x - (x >> 31 << 32); one = lambda n: rd(SYM[n], 1)[0]
    F = 'answers answer_us wifi rssi ip bt_answers bt_state bt_why ble_moves ble_x ble_y ble_buttons to_pc from_pc in_max out_max dropped poll_max'.split()
    s = dict(zip(F, rd(SYM['net_stat'], len(F)))); now = rd(0x400b0028, 1)[0]; u = rd(SYM['pc_com1_stat'], 10)
    age = ((now - s['answer_us']) & 0xffffffff) / 1e6
    W = {0: 'idle', 1: 'network not found', 3: 'JOINED', 4: 'could not join (password?)', 5: 'connection lost', 6: 'not connected'}
    print('ESP32: %s; %d status answers; Wi-Fi %s%s' % ('NO ANSWER yet' if not s['answers'] else 'answers' if age < 12 else 'SILENT for %.0f s' % age, s['answers'], W.get(s['wifi'], s['wifi']) if s['answers'] else '?',
        ', %d dBm, address %d.%d.%d.%d' % (sg(s['rssi']), *struct.pack('<I', s['ip'])) if s['wifi'] == 3 else ''))
    print('link: modem bytes from the ESP32 %d, to it %d; control frames %d; UART errors %d; its ring at most %d of 8192; thrown away unread %d' % (one('wifi_link_rx_bytes'), one('wifi_link_tx_bytes'), one('wifi_link_frames'), one('wifi_link_uart_err'), one('wifi_link_rx_max'), s['dropped']))
    print('between the cores: to the PC %(to_pc)d, from it %(from_pc)d (deepest %(in_max)d of 1024, %(out_max)d of 512); longest poll %(poll_max)d us' % s)
    print('COM1: the PC read %d, sent %d bytes; IRQ 4 %d times; %d baud, LCR %02x MCR %02x IER %02x FCR %02x; breaks %d; %d emptied unread' % (u[0], u[1], u[2], u[5], *u[6:10], u[3], u[4]))
    print('Bluetooth mouse: %s; frames %d, of them to the pointer %d, together %d,%d dots, buttons now %d' % ({0: 'none paired', 1: 'paired, not here', 2: 'connecting', 3: 'CONNECTED', 4: 'pairing failed (%d)' % s['bt_why']}.get(s['bt_state']) if s['bt_answers'] else 'no answer yet',
        one('wifi_link_mouse_frames'), s['ble_moves'], sg(s['ble_x']), sg(s['ble_y']), s['ble_buttons']))
    if a[1:] == ['clear']: [wr(SYM['net_stat'] + 4 * F.index(k), [0]) for k in ('ble_moves', 'ble_x', 'ble_y', 'in_max', 'out_max', 'dropped', 'poll_max')]
elif a[0] == 'setup':
    if 'setup_stat' not in SYM: sys.exit('this firmware has no set-up part (SETUPAPP=0)')
    F = 'requests bad refused searches joins forgets finds pairs mouse_forgets end_search end_join end_find doing doing_bt networks mice late_max'.split(); s = dict(zip(F, rd(SYM['setup_stat'], len(F))))
    E = ['-', 'done', 'password?', 'network not found', 'no connection', 'NO ANSWER']; D = ['nothing', 'search', 'join', 'forget', 'pair']
    print('set-up program: %(requests)d requests, %(bad)d not understood, %(refused)d the link did not take; longest %(late_max)d us' % s)
    print('Wi-Fi: searched %d (%s, %d networks), joined %d (%s), forgotten %d; now %s' % (s['searches'], E[s['end_search']], s['networks'], s['joins'], E[s['end_join']], s['forgets'], D[s['doing']]))
    print('mouse: searched %d (%s, %d in pairing mode), paired %d, forgotten %d; now %s' % (s['finds'], E[s['end_find']], s['mice'], s['pairs'], s['mouse_forgets'], D[s['doing_bt']]))
elif a[0] in ('press', 'move', 'clicks'):
    if a[0] == 'press':
        N = dict(enter=0x28, esc=0x29, bksp=0x2a, tab=0x2b, space=0x2c, ins=0x49, home=0x4a, pgup=0x4b, end=0x4d, pgdn=0x4e, right=0x4f, left=0x50, down=0x51, up=0x52)
        N['del'] = 0x4c; N.update({'f%d' % i: 0x39 + i for i in range(1, 13)}); N.update({c: 0x1e + i for i, c in enumerate('1234567890')})
        N.update({chr(97 + i): 4 + i for i in range(26)}); N.update(zip('-=[]\\', range(0x2d, 0x32))); N.update(zip(";'`,./", range(0x33, 0x39)))
        w = [1, sum(dict(ctrl=1, shift=2, alt=4, gui=8)[m] for m in a[2:]), N[a[1].lower()]]
    elif a[0] == 'move': w = [2, int(a[1]) & 0xffffffff, int(a[2]) & 0xffffffff]
    else: w = [3, int(a[1]), 0]
    wr(SYM['input_test'] + 4, w); wr(SYM['input_test'], [1])
elif a[0] == 'usb' and a[1:] in (['off'], ['on']): wr(SYM['usb_want'], [int(a[1] == 'on')])
elif a[0] == 'usb' and a[1:] and a[1] != 'clear':
    n = [int(x, 0) for x in a[2:]]; m = a[1]
    w = dict(again=lambda: [2, 0, 0], drop=lambda: [8, n[1], n[2] if n[2:] else 37] if n[1:] else [1, n[0], 0], cut=lambda: [9, n[0], 0], own=lambda: [3, n[0], 0], idle=lambda: [7, n[0], 0],
        key=lambda: [4, n[0], n[1]], mouse=lambda: [5, n[0] & 255 | (n[1] & 255) << 8, n[2]], gone=lambda: [6, 0, 0])[m]()
    wr(SYM['usb_test'] + 4, w); wr(SYM['usb_test'], [1])
elif a[0] == 'usb':
    F = 'role power id starts again attaches removes mounts umounts reports kbd mouse own other w_ctrl w_enum w_hub asserts assert_pc max_us stack_free lamps'.split()
    v = rd(SYM['usb_stat'], 22 + 15 + 1 + 48); s = dict(zip(F, v)); f = rd(SYM['usb_faults'], 6)
    k = dict(zip('state blocks block_size id pc_blocks pc_id mode reads writes sec_r sec_w retries errors timeouts refused busy_ms max_ms waited_ms'.split(), rd(SYM['usb_disk_stat'], 18)))
    print('USB %s, port power %s, USB_ID %d; started %d times (%d because stuck or asked for); plugged in %d, pulled out %d, understood %d, left %d' % (
        'host' if s['role'] else 'OFF', 'on' if s['power'] else 'off', s['id'], s['starts'], s['again'], s['attaches'], s['removes'], s['mounts'], s['umounts']))
    for i in range(5):
        d, w, c = v[22 + 3 * i:25 + 3 * i]
        if d: print('  device %d: %04x:%04x on %s, %s speed: %s%s' % (i + 1, d >> 16, d & 0xffff, 'port %d' % (w >> 8 & 255) if w >> 16 else 'the notebook itself', ['full', 'low'][w & 1],
            ', '.join(n for b, n in ((1, 'keyboard'), (2, 'mouse'), (4, 'other HID'), (8, 'stick')) if c & b) or ('hub' if i == 4 else 'nothing for us'), ' (the built-in keyboard; its keys come over I2C)' if w >> 8 & 255 == 4 else ''))
    print('  reports %(reports)d: keyboards %(kbd)d, mice %(mouse)d, built-in keyboard %(own)d, not understood %(other)d; lamps sent %(lamps)d' % s)
    print('  watches: request without answer %d, stopped enumeration %d, hub not listened to %d; driver faults (speed, sequence, interrupt, buffer, inactive, available) %s; TinyUSB asserts %d (last at %08x)' % (
        s['w_ctrl'], s['w_enum'], s['w_hub'], f, s['asserts'], s['assert_pc']))
    print('  longest round %d us; stack never used %d bytes' % (s['max_us'], s['stack_free']))
    print('  stick: %s, %d blocks of %d, id %08x; the PC started with %d blocks (id %08x, waited %d ms), now: %s' % (['none', 'there', 'read', 'NOT USABLE'][k['state']], k['blocks'], k['block_size'], k['id'],
        k['pc_blocks'], k['pc_id'], k['waited_ms'], ['no drive', 'read and write', 'read only (was pulled out)', 'another stick'][k['mode']]))
    print('    requests r %(reads)d w %(writes)d, sectors r %(sec_r)d w %(sec_w)d, retries %(retries)d, errors %(errors)d, timeouts %(timeouts)d, refused %(refused)d; busy %(busy_ms)d ms, longest %(max_ms)d ms' % k)
    N = {1: 'host started (%d)', 2: 'host stopped%.0s', 3: 'something plugged in%.0s', 4: 'something pulled out%.0s', 5: 'device %d ready', 6: 'device %d left', 7: 'request without answer (%x)', 8: 'enumeration given up, port %d',
        9: 'listening to the hub again%.0s', 10: 'stick, %d blocks', 11: 'stick gone%.0s', 12: 'stick error at sector %d'}
    n = v[37]
    for i in range(max(0, n - 16), n):
        us, w, x = v[38 + 3 * (i & 15):41 + 3 * (i & 15)]
        print('  %9.3f s  %s' % (us / 1e6, N.get(w, '? %d') % x))
    if a[1:] == ['clear']: wr(SYM['usb_stat'] + 9 * 4, [0] * 11); wr(SYM['usb_faults'], [0] * 6)
elif a[0] == 'wait':
    t = time.time(); lim = float(a[1]) if len(a) > 1 else 80
    while D()['state'] != 2 and time.time() - t < lim: time.sleep(2)
    stat()
elif a[0] == 'prof':
    c = 'c%s' % (a[3] if len(a) > 3 else '1')
    t = ocd(['set f [open %s w]; set e [expr {[clock seconds] + %s}]; while {[clock seconds] < $e} { for {set i 0} {$i < 200} {incr i} { puts $f [%s read_memory 0xe000101c 32 1] } }; close $f; echo PROFILED' % (a[2], a[1], c)])
    print('PROFILED' in t)

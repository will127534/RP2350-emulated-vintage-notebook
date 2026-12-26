"""sndstat.py (beside pc.py): what `pc.py ram sound' prints: the way of the sound, station by station"""
import struct, sys, time
def show(SYM, rd, wr, a):
    if 'audio_pc_stat' not in SYM: sys.exit('this firmware has no sound')
    if a and a[0] == 'tone': wr(SYM['audio_dbg_tone'], [int(a[1])]); return
    if a and a[0] == 'reg':
        wr(SYM['audio_codec_port'], [0x80000000 | int(a[1], 0) << 16 | int(a[2], 0) << 8]); time.sleep(0.3)
        v = rd(SYM['audio_codec_port_result'], 1)[0]; print('page %s register %s: %s' % (a[1], a[2], '%02x' % (v & 255) if v & 256 else 'no answer')); return
    if a and a[0] == 'clear': wr(SYM['snd_stat'], [0] * 17); wr(SYM['audio_pc_stat'] + 12, [0] * 5); 'adlib_stat' in SYM and wr(SYM['adlib_stat'], [0] * 11); return
    A = rd(SYM['audio_pc_stat'], 11); s = rd(SYM['snd_stat'], 17); r = rd(SYM['snd_ring'], 6); plug = rd(SYM['audio_hp_plug'], 1)[0]
    d = rd(SYM['audio_spk_dbg'], 4); t = rd(SYM['audio_spk_trip'], 6); st = A[1] & 255
    print('codec: %s (stage %d of 19%s); I2S %.1f Hz, %d buffers sent' % ('answers, set up' if A[0] else 'NOT RUNNING', st, '' if A[0] else ', last fault page %d register %d' % (A[1] >> 8 & 255, A[1] >> 16), A[8] / 1000, A[2]))
    print('jack: %s; speakers %s, stage %s (reg 32 = %02x, DAC flags %02x), level %02x; overcurrent or shutdown seen %d times%s, resets in a row %d, held %d%s' % (
        ['empty', 'plug without microphone', '?', 'headset'][plug >> 13 & 3], 'off for the plug' if plug & 1 else 'on', 'powered' if d[0] >> 15 & 1 else 'NOT powered' if d[3] else 'not read yet', d[0] >> 8 & 255,
        d[0] & 255, d[0] >> 24, t[0], ' (first %.1f s, last %.1f s after the start, reg 32 then %02x)' % (t[1] / 1e3, t[2] / 1e3, t[3]) if t[0] else '', A[10], t[5], '; GIVEN UP until the next start' if A[9] else ''))
    print('PC: %d samples made, %d lost (ring full), sound begun %d times, %s now; speaker switched on %d times; peak %d' % (s[0], s[1], s[2], 'on' if r[5] else 'silent', s[3], s[16]))
    print('played: %d samples, sound begun %d times, under-runs %d, least in the ring %d of 2048; peak %d; now %d waiting' % (A[3], A[5], A[4], A[6], A[7], (r[3] - r[4]) & 0xffffffff))
    if 'adlib_stat' in SYM:
        f = rd(SYM['adlib_stat'], 11)
        print('AdLib: %d register writes (queue full %d times, at most %d of 512 waiting), status read %d times, timer 1 through %d; %d notes, %d samples, %d channels now, at most %d; peak %d; longest buffer %d us of 11531' % (
            f[0], f[1], f[9], f[2], f[3], f[4], f[5], f[6], f[7], f[8], f[10]))
    c = struct.pack('<4I', *s[12:16]); n = s[5]
    print('Sound Blaster: %d resets, %d blocks, %d bytes, %d interrupts, %d stalls, %d us a byte, unknown commands %d%s; last commands of %d: %s' % (
        s[4], s[6], s[7], s[8], s[9], s[11], s[10] & 0xffffff, ' (last %02xh)' % (s[10] >> 24) if s[10] else '', n, ' '.join('%02x' % c[i & 15] for i in range(max(0, n - 16), n))))

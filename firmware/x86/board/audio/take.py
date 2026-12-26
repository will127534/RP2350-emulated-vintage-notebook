"""take.py <firmware/pico-mac> [check] : codec_mac.inc = the codec, I2S, DMA and speaker-safety parts of the Mac firmware's src/audio.c, line for line, and
its i2s_audio.pio. Nothing is changed on the way: fix the Mac's and run this again. check: only say whether they are still the same."""
import os, sys
here = os.path.dirname(os.path.abspath(__file__)); mac = sys.argv[1]
src = open(mac + '/src/audio.c', encoding='utf-8', newline='').read().replace('\r\n', '\n')
PARTS = [	# from this text up to (not with) that one
    ('#define AUDIO_I2C_PORT ', '\nstatic const uint32_t mac_volume_mult[]', '/* Diagnostic: when true, audio_task() bypasses'),
    ('static PIO audio_pio = pio1;', 'static int16_t audio_ring['),
    ('static bool codec_write_reg(uint8_t page, uint8_t reg, uint8_t value);', '\n#if PICO_DEFAULT_UART'),
    ('static bool codec_fail(', 'static void codec_boot_beep('),
    ('static void audio_codec_release(', 'static inline uint32_t audio_ring_level('),
    ('static inline uint32_t audio_sample_to_slot(', 'static void audio_fill_dma_buffer('),
    ('static void __isr audio_dma_irq_handler(', 'static int16_t mac_u8_to_pcm('),
]
o = '/* Made by take.py out of the Mac firmware\'s src/audio.c, line for line. Do not edit here. */\n'
for a, *b in PARTS:
    i = src.index(a); assert src.count(a) == 1 or a.startswith('static bool codec_write'), a
    j = min(src.index(x, i) for x in b)
    o += '\n' + src[i:j].rstrip() + '\n'
pio = open(mac + '/src/i2s_audio.pio', encoding='utf-8', newline='').read().replace('\r\n', '\n')
for name, t in ('codec_mac.inc', o), ('i2s_audio.pio', pio):
    p = os.path.join(here, name)
    if 'check' in sys.argv: print(name, 'the same' if open(p, encoding='utf-8', newline='').read().replace('\r\n', '\n') == t else 'DIFFERS')
    else: open(p, 'w', encoding='utf-8', newline='\n').write(t); print(name, t.count('\n'), 'lines')

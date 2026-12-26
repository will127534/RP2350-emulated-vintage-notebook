"""gen_fputab.py: the constants of fpu387_math.inc, worked out with 400 bits (needs mpmath). python gen_fputab.py > fpu387_tab.inc
Each is a 128-bit significand (two words, top bit set) and the biased exponent of its first bit; values are cut, not rounded."""
from mpmath import mp, mpf, factorial, atan, log, pi, floor
mp.prec = 400
def hp(v):
    v = mpf(v)
    assert v >= 0
    if not v: return '{ 0, 0, 0 }'
    e = int(floor(log(v, 2)))
    if mpf(2) ** e > v: e -= 1
    if mpf(2) ** (e + 1) <= v: e += 1
    m = int(floor(v / mpf(2) ** e * 2 ** 127))
    return '{ 0x%016xull, 0x%016xull, %d }' % (m >> 64, m & (2 ** 64 - 1), e + 16383)
def tab(name, vals, note):
    print('/* %s */\nstatic const Hp %s[] FP_TAB = {' % (note, name))
    for v in vals: print('\t%s,' % hp(v))
    print('};')
print('/* fpu387_tab.inc: made by gen_fputab.py */')
tab('t_fact', [1 / factorial(k) for k in range(1, 29)], '1 / k!, k = 1 to 28')
tab('t_odd', [mpf(1) / (2 * k + 1) for k in range(0, 14)], '1 / (2k + 1)')
tab('t_atan', [atan(mpf(k) / 16) for k in range(17)], 'atan(k / 16)')
tab('t_log', [abs(log(mpf(k) / 16, 2) - (k >= 23)) if k not in (16, 32) else 0 for k in range(16, 33)], '|log2(k / 16)| for k = 16 to 22, |log2(k / 32)| (negative ones) for 23 to 32')
tab('t_exp', [mpf(2) ** (mpf(k) / 16) for k in range(16)], '2 ^ (k / 16)')
tab('t_con', [pi / 2, pi, log(2), 2 / log(2)], 'pi / 2, pi, ln 2, 2 / ln 2')

"""gen_opltab.py : writes opl2_tab.h, the chip's two tables from their formulas: -log2 of a quarter sine in 1/256 octaves, and the powers of two that undo it."""
import math
def t(name, v): return "static const uint16_t %s[256] = {\n%s};\n" % (name, "".join("\t" + ", ".join("%d" % x for x in v[i:i + 16]) + ",\n" for i in range(0, 256, 16)))
ls = [round(-math.log2(math.sin((i + .5) * math.pi / 512)) * 256) for i in range(256)]
ex = [(round((2 ** ((255 - i) / 256) - 1) * 1024) + 1024) * 2 for i in range(256)]
open("opl2_tab.h", "w", newline="\n").write("/* opl2_tab.h : made by gen_opltab.py */\n" + t("logsin", ls) + t("expo", ex))

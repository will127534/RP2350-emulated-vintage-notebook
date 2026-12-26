"""checkrom.py : disassembles the hand-made ROM tables of bios.c (needs python capstone) to check them against
their comments: writes the offset, the bytes and the instruction, with jump targets as offsets in the table."""
import re, sys, os, capstone
src = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "bios.c")).read()
src = re.sub(r"/\*.*?\*/", "", src, flags=re.S).replace("\\\n", "\n")
slots, n = {}, 0
for t in re.search(r"enum \{\s*SL_10.*?\}", src, re.S).group(0).split("{")[1].rstrip("}").split(","):
    t = t.strip()
    if not t: continue
    if "=" in t: t, v = [x.strip() for x in t.split("=")]; n = int(v, 0)
    slots[t] = n; n += 1
OFF = lambda s: 0xE000 + s * 16
sv = {n.strip(): i for i, n in enumerate(re.search(r"enum \{ (SV_10.*?), SV_COUNT", src).group(1).split(","))}
env = dict(slots, **sv, OFF=OFF, P=lambda s: 0xB4 + s, LH=lambda x: (x & 255, x >> 8 & 255), EBDA_MOUSE=0x22,
           CALL_COMMON=lambda at: (0xE8, (OFF(12) - at - 3) & 255, (OFF(12) - at - 3) >> 8 & 255))
flat = lambda x: [z for y in x for z in (flat(y) if isinstance(y, tuple) else [ord(y) if isinstance(y, str) else y])]
md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_16)
want = {"r_common": "SL_COMMON", "r08": "SL_08", "r09": "SL_09", "r74": "SL_74", "r70": "SL_70", "r_irq7": "SL_IRQ7", "r_eoi1": "SL_EOI1", "r_eoi2": "SL_EOI2",
        "r19": "SL_19", "r18": "SL_18", "r_post": "SL_POST", "r11": "SL_11", "r12": "SL_12", "r_bel": "SL_BEL", "r_apm": "SL_APM"}
tabs = {k: v for k, v in re.findall(r"static const u8 (r\w+)\[\] = \{(.*?)\};", src, re.S)}
svc = re.search(r"#define SVC\(slot, sv\)(.*?)\n\n", src, re.S).group(1)
tabs = {"svc (slot SL_13)": svc.replace("slot", "SL_13").replace("sv", "SV_13"), **{k: tabs[k] for k in want}}
for name, body in tabs.items():
    b = bytes(flat(eval("(" + body + ",)" if not body.strip().endswith(",") else "(" + body + ")", env)))
    base = OFF(slots[want.get(name, "SL_13")])
    print(f"\n{name}  {len(b)} bytes at {base:04X}")
    end = 0
    for i in md.disasm(b, base): print(f"  {i.address-base:3d}  {i.bytes.hex():18s} {i.mnemonic} {i.op_str}" + (f"   -> {int(i.op_str,16)-base}" if i.mnemonic[0] == "j" and i.op_str.startswith("0x") else "")); end = i.address - base + i.size
    if end != len(b): print("  *** not all bytes are instructions")

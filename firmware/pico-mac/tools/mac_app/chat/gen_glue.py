#!/usr/bin/env python3
"""Write glue.S: C-callable entry points for the Toolbox traps chat.c uses.

The Toolbox takes its arguments Pascal style (pushed left to right, room for the result first, callee pops); gcc for m68k
pushes right to left in 4-byte slots and wants the result in D0 (pointers also in A0), with D2 kept. Each entry copies its
arguments over in the other order and size, calls the trap and fetches the result.
Types: l = 4 bytes, w = 2 bytes, b = Boolean (one byte, in the high half of a word)."""
TRAPS = """
InitGraf A86E - l
InitFonts A8FE -
InitWindows A912 -
InitMenus A930 -
TEInit A9CC -
InitDialogs A97B - l
InitCursor A850 -
NewWindow A913 l lllbwlbl
SetPort A873 - l
NewControl A954 l lllbwwwwl
TENew A9D2 l ll
TESetText A9CF - lll
TEInsert A9DE - lll
TEKey A9DC - wl
TEClick A9D4 - lbl
TEIdle A9DA - l
TEActivate A9D8 - l
TEDeactivate A9D9 - l
TEUpdate A9D3 - ll
TEScroll A9DD - wwl
TESetSelect A9D1 - lll
TEDelete A9D7 - l
TECut A9D6 - l
TECopy A9D5 - l
TEPaste A9DB - l
WaitNextEvent A860 b wlll
SystemTask A9B4 -
FindWindow A92C w ll
SelectWindow A91F - l
DragWindow A925 - lll
TrackGoAway A91E b ll
BeginUpdate A922 - l
EndUpdate A923 - l
SystemClick A9B3 - ll
GlobalToLocal A871 - l
FindControl A96C w lll
TrackControl A968 w lll
SetCtlValue A963 - lw
GetCtlValue A960 w l
SetCtlMax A965 - lw
GetCtlMax A962 w l
HiliteControl A95D - lw
DrawControls A969 - l
NewMenu A931 l wl
AppendMenu A933 - ll
AddResMenu A94D - ll
InsertMenu A935 - lw
DrawMenuBar A937 -
MenuSelect A93D l l
MenuKey A93E l w
HiliteMenu A938 - w
GetItem A946 - lwl
SetItem A947 - lwl
CheckItem A945 - lwb
CountMItems A950 w l
DelMenuItem A952 - lw
OpenDeskAcc A9B6 w l
SystemEdit A9C2 b w
GetNewDialog A97C l wll
ModalDialog A991 - ll
GetDItem A98D - lwlll
GetIText A990 - ll
SetIText A98F - ll
SelIText A97E - lwww
DisposDialog A983 - l
ParamText A98B - llll
Alert A985 w wl
EraseRect A8A3 - l
FrameRect A8A1 - l
MoveTo A893 - ww
DrawString A884 - l
TextFont A887 - w
TextSize A88A - w
SetCursor A851 - l
GetCursor A9B9 l w
InvalRect A928 - l
GetResource A9A0 l lw
ChangedResource A9AA - l
WriteResource A9B0 - l
UpdateResFile A999 - w
CurResFile A994 w
TickCount A975 l
ExitToShell A9F4 -
SysBeep A9C8 - w
ZeroScrap A9FC l
PutScrap A9FE l lll
"""
out = ["| made by gen_glue.py: do not edit", "\t.text"]
for line in TRAPS.strip().splitlines():
    p = line.split()
    name, trap, ret, args = p[0], p[1], p[2], (p[3] if len(p) > 3 else "")
    out += [f"\t.globl {name}", f"{name}:", "\tmove.l %d2,-(%sp)"]
    pushed = 0
    if ret in "wb" and ret != "-":
        out.append("\tsubq.l #2,%sp"); pushed = 2
    elif ret == "l":
        out.append("\tsubq.l #4,%sp"); pushed = 4
    for i, t in enumerate(args):
        off = 8 + 4 * i + pushed
        if t == "l":
            out.append(f"\tmove.l {off}(%sp),-(%sp)"); pushed += 4
        elif t == "w":
            out.append(f"\tmove.w {off + 2}(%sp),-(%sp)"); pushed += 2
        else:
            out.append(f"\tmove.b {off + 3}(%sp),-(%sp)"); pushed += 2
    out.append(f"\t.short 0x{trap}")
    if ret == "l":
        out += ["\tmove.l (%sp)+,%d0", "\tmovea.l %d0,%a0"]
    elif ret == "w":
        out += ["\tmove.w (%sp)+,%d0", "\text.l %d0"]
    elif ret == "b":
        out += ["\tmoveq #0,%d0", "\tmove.b (%sp)+,%d0"]
    out += ["\tmove.l (%sp)+,%d2", "\trts"]
open("glue.S", "w", newline="\n").write("\n".join(out) + "\n")
print("glue.S:", len(TRAPS.strip().splitlines()), "traps")

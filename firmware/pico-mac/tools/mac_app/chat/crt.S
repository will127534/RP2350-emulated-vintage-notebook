| Start of the Chat application's only code segment, and the Operating System traps (arguments in registers).
        .text
        .globl  start
start:
        bsr.w   main
        .short  0xA9F4                  | _ExitToShell

        .globl  QDPort                  | where InitGraf puts "thePort": the last long below A5
QDPort: lea     -4(%a5),%a0
        move.l  %a0,%d0
        rts
        .globl  NewPtrClear
NewPtrClear:
        move.l  4(%sp),%d0
        .short  0xA31E
        move.l  %a0,%d0
        rts
        .globl  SetHandleSize
SetHandleSize:
        movea.l 4(%sp),%a0
        move.l  8(%sp),%d0
        .short  0xA024
        ext.l   %d0
        rts
        .globl  GetHandleSize           | the size, or an error below zero
GetHandleSize:
        movea.l 4(%sp),%a0
        .short  0xA025
        rts
        .globl  BlockMove
BlockMove:
        movea.l 4(%sp),%a0
        movea.l 8(%sp),%a1
        move.l  12(%sp),%d0
        .short  0xA02E
        rts
        .globl  MaxApplZone
MaxApplZone:
        .short  0xA063
        rts
        .globl  MoreMasters
MoreMasters:
        .short  0xA036
        rts
        .globl  FlushEvents             | (event mask in the low word, stop mask in the high word)
FlushEvents:
        move.l  4(%sp),%d0
        .short  0xA032
        rts
        .globl  NotebookService         | (selector, D1, A0): the notebook firmware's settings service, trap $AFF1; result in D0.
NotebookService:                        | An emulator without the service answers -1.
        move.l  4(%sp),%d0
        move.l  8(%sp),%d1
        movea.l 12(%sp),%a0
        .short  0xAFF1
        rts
        .globl  PBOpenSync
PBOpenSync:
        movea.l 4(%sp),%a0
        .short  0xA000
        ext.l   %d0
        rts
        .globl  PBFlushVolSync
PBFlushVolSync:
        movea.l 4(%sp),%a0
        .short  0xA013
        ext.l   %d0
        rts
        .globl  PBControlSync
PBControlSync:
        movea.l 4(%sp),%a0
        .short  0xA004
        ext.l   %d0
        rts

/* Minimal System 7 windowed app for sanity-checking the donor shell and
 * Toolbox path independently of Bad Apple.
 */

        .equ    TRAP_DELAY,              0xA03B
        .equ    TRAP_INITGRAF,           0xA86E
        .equ    TRAP_INITFONTS,          0xA8FE
        .equ    TRAP_INITWINDOWS,        0xA912
        .equ    TRAP_NEWWINDOW,          0xA913
        .equ    TRAP_TRACKGOAWAY,        0xA91E
        .equ    TRAP_DRAGWINDOW,         0xA925
        .equ    TRAP_SELECTWINDOW,       0xA91F
        .equ    TRAP_BEGINUPDATE,        0xA922
        .equ    TRAP_ENDUPDATE,          0xA923
        .equ    TRAP_FINDWINDOW,         0xA92C
        .equ    TRAP_INITMENUS,          0xA930
        .equ    TRAP_NEWMENU,            0xA931
        .equ    TRAP_APPENDMENU,         0xA933
        .equ    TRAP_CLEARMENUBAR,       0xA934
        .equ    TRAP_INSERTMENU,         0xA935
        .equ    TRAP_DRAWMENUBAR,        0xA937
        .equ    TRAP_HILITEMENU,         0xA938
        .equ    TRAP_MENUSELECT,         0xA93D
        .equ    TRAP_GETMENU,            0xA9BF
        .equ    TRAP_TEINIT,             0xA9CC
        .equ    TRAP_INITDIALOGS,        0xA97B
        .equ    TRAP_INITCURSOR,         0xA850
        .equ    TRAP_GETNEXTEVENT,       0xA970
        .equ    TRAP_EXITTOSHELL,        0xA9F4
        .equ    TRAP_SETPORT,            0xA873
        .equ    TRAP_DRAWSTRING,         0xA884
        .equ    TRAP_TEXTFONT,           0xA887
        .equ    TRAP_TEXTSIZE,           0xA88A
        .equ    TRAP_MOVETO,             0xA893
        .equ    TRAP_PENNORMAL,          0xA89E
        .equ    TRAP_GDB,                0x4E71

        .equ    EVT_MOUSEDOWN,           1
        .equ    EVT_UPDATE,              6

        .equ    IN_MENUBAR,              1
        .equ    IN_CONTENT,              3
        .equ    IN_DRAG,                 4
        .equ    IN_GOAWAY,               6

        .equ    DOCUMENT_PROC,           0
        .equ    MENU_FILE_ID,            256

        .equ    V_WP,                    -4
        .equ    V_WHICHWIN,              -8
        .equ    V_BOUNDS,                -16
        .equ    V_DRAGBOUNDS,            -24
        .equ    V_QDPORT,                -36

        .text
        .globl  start
start:
        moveq   #1, %d0
        .short  TRAP_GDB
        pea     V_QDPORT(%a5)
        .short  TRAP_INITGRAF
        .short  TRAP_INITFONTS
        .short  TRAP_INITWINDOWS
        .short  TRAP_INITMENUS
        .short  TRAP_TEINIT
        clr.l   -(%sp)
        .short  TRAP_INITDIALOGS
        .short  TRAP_INITCURSOR
        moveq   #2, %d0
        .short  TRAP_GDB
        bsr     setup_menus
        moveq   #3, %d0
        .short  TRAP_GDB
        bsr     create_window
        tst.l   V_WP(%a5)
        bne.s   window_ok
        .short  TRAP_EXITTOSHELL
window_ok:
        moveq   #4, %d0
        .short  TRAP_GDB
        bsr     redraw_window
        moveq   #5, %d0
        .short  TRAP_GDB

event_loop:
        movem.l %d0-%d3/%a0-%a1, -(%sp)
        suba.l  #16, %sp
        clr.w   -(%sp)
        move.w  #-1, -(%sp)
        pea     4(%sp)
        .short  TRAP_GETNEXTEVENT
        move.w  (%sp)+, %d0
        tst.w   %d0
        beq     no_event

        move.w  (%sp), %d1
        move.l  2(%sp), %d3
        move.l  10(%sp), %d2
        adda.l  #16, %sp

        cmpi.w  #EVT_MOUSEDOWN, %d1
        beq     mouse_down
        cmpi.w  #EVT_UPDATE, %d1
        bne     ev_done
        cmp.l   V_WP(%a5), %d3
        bne     ev_done
        move.l  V_WP(%a5), -(%sp)
        .short  TRAP_BEGINUPDATE
        bsr     redraw_window
        move.l  V_WP(%a5), -(%sp)
        .short  TRAP_ENDUPDATE
        bra     ev_done

mouse_down:
        clr.l   V_WHICHWIN(%a5)
        clr.w   -(%sp)
        move.l  %d2, -(%sp)
        pea     V_WHICHWIN(%a5)
        .short  TRAP_FINDWINDOW
        move.w  (%sp)+, %d0
        cmpi.w  #IN_MENUBAR, %d0
        beq     hit_menu

        movea.l V_WHICHWIN(%a5), %a0
        cmpa.l  V_WP(%a5), %a0
        bne     ev_done

        cmpi.w  #IN_CONTENT, %d0
        beq.s   hit_content
        cmpi.w  #IN_DRAG, %d0
        beq.s   hit_drag
        cmpi.w  #IN_GOAWAY, %d0
        beq.s   hit_close
        bra     ev_done

hit_menu:
        clr.l   -(%sp)
        move.l  %d2, -(%sp)
        .short  TRAP_MENUSELECT
        move.l  (%sp)+, %d1
        move.w  #0, -(%sp)
        .short  TRAP_HILITEMENU
        move.l  %d1, %d0
        swap    %d0
        cmpi.w  #MENU_FILE_ID, %d0
        bne     ev_done
        move.w  %d1, %d0
        cmpi.w  #1, %d0
        bne     ev_done
        .short  TRAP_EXITTOSHELL

hit_content:
        move.l  V_WP(%a5), -(%sp)
        .short  TRAP_SELECTWINDOW
        bra     ev_done

hit_drag:
        move.l  V_WP(%a5), -(%sp)
        move.l  %d2, -(%sp)
        pea     V_DRAGBOUNDS(%a5)
        .short  TRAP_DRAGWINDOW
        bra     ev_done

hit_close:
        .short  TRAP_EXITTOSHELL

no_event:
        adda.l  #16, %sp
        movea.l #1, %a0
        .short  TRAP_DELAY

ev_done:
        movem.l (%sp)+, %d0-%d3/%a0-%a1
        bra     event_loop

setup_menus:
        movem.l %d0, -(%sp)

        moveq   #0x10, %d0
        .short  TRAP_GDB
        .short  TRAP_CLEARMENUBAR
        moveq   #0x11, %d0
        .short  TRAP_GDB
        clr.l   -(%sp)
        move.w  #MENU_FILE_ID, -(%sp)
        .short  TRAP_GETMENU
        moveq   #0x12, %d0
        .short  TRAP_GDB
        move.l  (%sp)+, %a0
        move.l  %a0, -(%sp)
        move.w  #0, -(%sp)
        .short  TRAP_INSERTMENU
        moveq   #0x13, %d0
        .short  TRAP_GDB
        moveq   #0x14, %d0
        .short  TRAP_GDB
        .short  TRAP_DRAWMENUBAR
        moveq   #0x15, %d0
        .short  TRAP_GDB

        movem.l (%sp)+, %d0
        rts

create_window:
        movem.l %d0-%d2, -(%sp)

        move.w  #60, V_BOUNDS(%a5)
        move.w  #120, V_BOUNDS+2(%a5)
        move.w  #220, V_BOUNDS+4(%a5)
        move.w  #440, V_BOUNDS+6(%a5)

        move.w  #20, V_DRAGBOUNDS(%a5)
        move.w  #4, V_DRAGBOUNDS+2(%a5)
        move.w  #596, V_DRAGBOUNDS+4(%a5)
        move.w  #796, V_DRAGBOUNDS+6(%a5)

        clr.l   -(%sp)
        clr.l   -(%sp)
        pea     V_BOUNDS(%a5)
        pea     window_title(%pc)
        move.w  #0x0100, -(%sp)
        move.w  #DOCUMENT_PROC, -(%sp)
        move.l  #-1, -(%sp)
        move.w  #0x0100, -(%sp)
        clr.l   -(%sp)
        .short  TRAP_NEWWINDOW
        move.l  (%sp)+, V_WP(%a5)

        movem.l (%sp)+, %d0-%d2
        rts

redraw_window:
        movem.l %d0/%a0, -(%sp)
        move.l  V_WP(%a5), -(%sp)
        .short  TRAP_SETPORT
        .short  TRAP_PENNORMAL

        move.w  #0, -(%sp)
        .short  TRAP_TEXTFONT
        move.w  #12, -(%sp)
        .short  TRAP_TEXTSIZE

        move.w  #18, -(%sp)
        move.w  #24, -(%sp)
        .short  TRAP_MOVETO
        pea     hello_line1(%pc)
        .short  TRAP_DRAWSTRING

        move.w  #18, -(%sp)
        move.w  #42, -(%sp)
        .short  TRAP_MOVETO
        pea     hello_line2(%pc)
        .short  TRAP_DRAWSTRING

        move.w  #18, -(%sp)
        move.w  #60, -(%sp)
        .short  TRAP_MOVETO
        pea     hello_line3(%pc)
        .short  TRAP_DRAWSTRING

        movem.l (%sp)+, %d0/%a0
        rts

window_title:
        .byte   12
        .ascii  "Hello Window"
        .align  2

hello_line1:
        .byte   13
        .ascii  "Hello, world!"
        .align  2

hello_line2:
        .byte   30
        .ascii  "This is a real Toolbox window."
        .align  2

hello_line3:
        .byte   29
        .ascii  "Drag it, or choose File/Quit."
        .align  2

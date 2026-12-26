/* Notebook: the vintage notebook's settings app (keyboard light, Wi-Fi, Bluetooth mouse).
 *
 * One movable modal dialog (DLOG/DITL 128, built by build_notebook_app.py). The firmware does the work behind trap $AFF1
 * (pico-mac src/settings_service.c): D0.w selector, D1 argument, A0 buffer, result in D0.l.
 *
 * The password field shows bullets: the filter keeps the real characters in the app's own buffer, sends them with Join and
 * clears them right after.
 */

        .equ    TRAP_SVC,               0xAFF1
        .equ    SVC_VERSION,            0
        .equ    SVC_BL_GET,             1
        .equ    SVC_BL_SET,             2
        .equ    SVC_WIFI_STATUS,        3
        .equ    SVC_SCAN_START,         4
        .equ    SVC_SCAN_RESULT,        5
        .equ    SVC_JOIN,               6
        .equ    SVC_FORGET,             7
        .equ    SVC_BT_STATUS,          8
        .equ    SVC_BT_FIND,            9
        .equ    SVC_BT_FOUND,           10
        .equ    SVC_BT_PAIR,            11
        .equ    SVC_BT_FORGET,          12

        .equ    TRAP_INITGRAF,          0xA86E
        .equ    TRAP_INITFONTS,         0xA8FE
        .equ    TRAP_INITWINDOWS,       0xA912
        .equ    TRAP_INITMENUS,         0xA930
        .equ    TRAP_TEINIT,            0xA9CC
        .equ    TRAP_INITDIALOGS,       0xA97B
        .equ    TRAP_INITCURSOR,        0xA850
        .equ    TRAP_FLUSHEVENTS,       0xA032
        .equ    TRAP_EXITTOSHELL,       0xA9F4
        .equ    TRAP_NEWPTRCLEAR,       0xA31E
        .equ    TRAP_GETNEWDIALOG,      0xA97C
        .equ    TRAP_MODALDIALOG,       0xA991
        .equ    TRAP_DISPOSDIALOG,      0xA983
        .equ    TRAP_GETDITEM,          0xA98D
        .equ    TRAP_SETITEXT,          0xA98F
        .equ    TRAP_SELITEXT,          0xA97E
        .equ    TRAP_HIDEDITEM,         0xA827
        .equ    TRAP_SHOWDITEM,         0xA828
        .equ    TRAP_SETCTITLE,         0xA95F
        .equ    TRAP_SETCTLVALUE,       0xA963
        .equ    TRAP_TICKCOUNT,         0xA975
        .equ    TRAP_PACK7,             0xA9EE

        /* dialog items */
        .equ    I_DONE,                 1
        .equ    I_DIMMER,               3
        .equ    I_BRIGHTER,             4
        .equ    I_LEVEL,                5
        .equ    I_STATUS,               7
        .equ    I_SCAN,                 8
        .equ    I_SCANMSG,              9
        .equ    I_NET0,                 10
        .equ    NNETS,                  8
        .equ    I_PASSWORD,             19
        .equ    I_JOIN,                 20
        .equ    I_FORGET,               21
        .equ    I_BTSTATUS,             23
        .equ    I_BTFIND,               24
        .equ    I_BTMSG,                25
        .equ    I_DEV0,                 26
        .equ    NDEVS,                  4
        .equ    I_PAIR,                 30
        .equ    I_BTFORGET,             31

        .equ    EVT_NULL,               0
        .equ    EVT_KEYDOWN,            3
        .equ    EVT_AUTOKEY,            5
        .equ    DLG_EDITFIELD,          164     /* DialogRecord.editField: item number - 1, or -1 */
        .equ    BULLET,                 0xA5

        /* globals below A5 (the donor shell reserves 1058 bytes; QuickDraw's sit from -36 down to -238) */
        .equ    V_QDPORT,               -36
        .equ    G_DLG,                  -300
        .equ    G_ITEMHIT,              -302
        .equ    G_TYPE,                 -304
        .equ    G_HANDLE,               -308
        .equ    G_RECT,                 -316
        .equ    G_LAST,                 -320
        .equ    G_SEL,                  -322    /* chosen network, -1 none */
        .equ    G_PWLEN,                -324
        .equ    G_SCANNING,             -326
        .equ    G_NNET,                 -328
        .equ    G_BUF,                  -332    /* -> the block below */
        .equ    G_SEQ,                  -336    /* last status frame count shown */
        .equ    G_LEVEL,                -338
        .equ    G_RSSI,                 -340    /* signal shown; follows the modem only for moves of 3 dB or more */
        .equ    G_BTSEL,                -342    /* chosen mouse, -1 none */
        .equ    G_BTSCAN,               -344
        .equ    G_NDEV,                 -346
        .equ    G_BTSEQ,                -350    /* last Bluetooth status frame count shown */

        /* the block (NewPtrClear) */
        .equ    B_STR,                  0       /* work string, 256 */
        .equ    B_PW,                   256     /* password: length byte + 64 */
        .equ    B_STAT,                 336     /* status record, 40 */
        .equ    B_SCAN,                 384     /* 8 entries of 36 */
        .equ    B_JOIN,                 672     /* ssid + password for the trap, 100 */
        .equ    B_NUM,                  780     /* NumToString, 16 */
        .equ    B_PREV,                 800     /* the status text on screen now, 256 */
        .equ    B_BTSTAT,               1060    /* Bluetooth status record, 36 */
        .equ    B_BTFOUND,              1096    /* 4 entries of 36 */
        .equ    B_BTPREV,               1240    /* the Bluetooth status text on screen now, 256 */
        .equ    B_SIZE,                 1500

        .text
        .globl  start
start:
        pea     V_QDPORT(%a5)
        .short  TRAP_INITGRAF
        .short  TRAP_INITFONTS
        .short  TRAP_INITWINDOWS
        .short  TRAP_INITMENUS
        .short  TRAP_TEINIT
        clr.l   -(%sp)
        .short  TRAP_INITDIALOGS
        .short  TRAP_INITCURSOR
        move.l  #0x0000ffff, %d0
        .short  TRAP_FLUSHEVENTS

        move.l  #B_SIZE, %d0
        .short  TRAP_NEWPTRCLEAR
        move.l  %a0, G_BUF(%a5)
        bne.s   1f
        .short  TRAP_EXITTOSHELL
1:
        move.w  #-1, G_SEL(%a5)
        clr.w   G_PWLEN(%a5)
        clr.w   G_SCANNING(%a5)
        clr.w   G_NNET(%a5)
        move.l  #-1, G_SEQ(%a5)
        clr.w   G_RSSI(%a5)
        clr.l   G_LAST(%a5)

        clr.l   -(%sp)
        move.w  #128, -(%sp)
        clr.l   -(%sp)
        move.l  #-1, -(%sp)
        .short  TRAP_GETNEWDIALOG
        move.l  (%sp)+, G_DLG(%a5)
        bne.s   2f
        .short  TRAP_EXITTOSHELL
2:
        moveq   #I_NET0, %d3
3:      move.w  %d3, %d0
        bsr     hide_item
        addq.w  #1, %d3
        cmpi.w  #I_NET0+NNETS, %d3
        blt.s   3b

        moveq   #SVC_BL_GET, %d0
        .short  TRAP_SVC
        move.w  %d0, G_LEVEL(%a5)
        bsr     show_level
        lea     s_waiting(%pc), %a0
        moveq   #I_STATUS, %d0
        bsr     set_text_ptr
        bsr     start_scan

        move.w  #-1, G_BTSEL(%a5)
        clr.w   G_BTSCAN(%a5)
        clr.w   G_NDEV(%a5)
        move.l  #-1, G_BTSEQ(%a5)
        bsr     hide_devs
        lea     s_waiting(%pc), %a0
        moveq   #I_BTSTATUS, %d0
        bsr     set_text_ptr
        lea     s_bt_hint(%pc), %a0
        moveq   #I_BTMSG, %d0
        bsr     set_text_ptr

main_loop:
        pea     filter(%pc)
        pea     G_ITEMHIT(%a5)
        .short  TRAP_MODALDIALOG
        move.w  G_ITEMHIT(%a5), %d0
        cmpi.w  #I_DONE, %d0
        beq     quit
        cmpi.w  #I_DIMMER, %d0
        beq     do_dimmer
        cmpi.w  #I_BRIGHTER, %d0
        beq     do_brighter
        cmpi.w  #I_SCAN, %d0
        beq     do_scan
        cmpi.w  #I_JOIN, %d0
        beq     do_join
        cmpi.w  #I_FORGET, %d0
        beq     do_forget
        cmpi.w  #I_BTFIND, %d0
        beq     do_btfind
        cmpi.w  #I_PAIR, %d0
        beq     do_btpair
        cmpi.w  #I_BTFORGET, %d0
        beq     do_btforget
        cmpi.w  #I_DEV0, %d0
        blt.s   1f
        cmpi.w  #I_DEV0+NDEVS, %d0
        bge     main_loop
        subi.w  #I_DEV0, %d0
        move.w  %d0, G_BTSEL(%a5)
        bsr     show_btchoice
        lea     s_bt_pick(%pc), %a0
        moveq   #I_BTMSG, %d0
        bsr     set_text_ptr
        bra     main_loop
1:      cmpi.w  #I_NET0, %d0
        blt     main_loop
        cmpi.w  #I_NET0+NNETS, %d0
        bge     main_loop
        subi.w  #I_NET0, %d0
        move.w  %d0, G_SEL(%a5)
        bsr     show_choice
        bra     main_loop

quit:
        bsr     wipe_password
        move.l  G_DLG(%a5), -(%sp)
        .short  TRAP_DISPOSDIALOG
        .short  TRAP_EXITTOSHELL

/* ------------------------------------------------------------------ keyboard light */
do_dimmer:
        moveq   #-1, %d1
        bra.s   bl_step
do_brighter:
        moveq   #1, %d1
bl_step:
        move.w  G_LEVEL(%a5), %d0
        bpl.s   1f
        moveq   #3, %d0                 /* not set since power-on: the keyboard's own default */
1:      add.w   %d1, %d0
        bpl.s   2f
        moveq   #0, %d0
2:      cmpi.w  #8, %d0
        ble.s   3f
        moveq   #8, %d0
3:      move.w  %d0, G_LEVEL(%a5)
        ext.l   %d0
        move.l  %d0, %d1
        moveq   #SVC_BL_SET, %d0
        .short  TRAP_SVC
        bsr     show_level
        bra     main_loop

show_level:                             /* item 5: "Level n of 8", "Off" or "Not set yet" */
        movea.l G_BUF(%a5), %a1
        clr.b   (%a1)
        move.w  G_LEVEL(%a5), %d0
        bpl.s   1f
        lea     s_notset(%pc), %a0
        bsr     pcat
        bra.s   2f
1:      tst.w   %d0
        bne.s   3f
        lea     s_off(%pc), %a0
        bsr     pcat
        bra.s   2f
3:      lea     s_level(%pc), %a0
        bsr     pcat
        move.w  G_LEVEL(%a5), %d0
        ext.l   %d0
        bsr     pnum
        lea     s_of8(%pc), %a0
        bsr     pcat
2:      moveq   #I_LEVEL, %d0
        bra     set_text_buf

/* ------------------------------------------------------------------ Wi-Fi */
do_scan:
        bsr     start_scan
        bra     main_loop

start_scan:
        moveq   #SVC_SCAN_START, %d0
        .short  TRAP_SVC
        tst.l   %d0
        bmi.s   1f
        move.w  #1, G_SCANNING(%a5)
        move.w  #-1, G_SEL(%a5)
        lea     s_scanning(%pc), %a0
        moveq   #I_SCANMSG, %d0
        bsr     set_text_ptr
        moveq   #I_NET0, %d3
2:      move.w  %d3, %d0
        bsr     hide_item
        addq.w  #1, %d3
        cmpi.w  #I_NET0+NNETS, %d3
        blt.s   2b
1:      rts

do_forget:
        moveq   #SVC_FORGET, %d0
        .short  TRAP_SVC
        lea     s_forgetting(%pc), %a0
        moveq   #I_STATUS, %d0
        bsr     set_text_ptr
        bsr     status_forget
        bra     main_loop

do_join:
        bsr.s   join
        bra     main_loop

join:
        move.w  G_SEL(%a5), %d0
        bpl.s   1f
        bsr     status_forget
        lea     s_choose(%pc), %a0
        moveq   #I_STATUS, %d0
        bra     set_text_ptr
1:      movea.l G_BUF(%a5), %a2
        mulu.w  #36, %d0
        lea     B_SCAN+2(%a2), %a0              /* Pascal ssid of the chosen entry */
        adda.w  %d0, %a0
        lea     B_JOIN(%a2), %a1
        moveq   #0, %d1
        move.b  (%a0), %d1
2:      move.b  (%a0)+, (%a1)+          /* length byte and characters */
        dbra    %d1, 2b
        lea     B_PW(%a2), %a0
        move.w  G_PWLEN(%a5), %d1
        move.b  %d1, (%a1)+
        subq.w  #1, %d1
        bmi.s   4f
3:      move.b  1(%a0), (%a1)+
        addq.l  #1, %a0
        dbra    %d1, 3b
4:      lea     B_JOIN(%a2), %a0
        moveq   #SVC_JOIN, %d0
        .short  TRAP_SVC
        lea     B_JOIN(%a2), %a0        /* clear the copy */
        moveq   #99, %d1
5:      clr.b   (%a0)+
        dbra    %d1, 5b
        bsr     wipe_password
        lea     s_empty(%pc), %a0
        moveq   #I_PASSWORD, %d0
        bsr     set_text_ptr
        /* "Joining <ssid>..." until the modem sends its next status */
        movea.l G_BUF(%a5), %a1
        clr.b   (%a1)
        lea     s_joining(%pc), %a0
        bsr     pcat
        move.w  G_SEL(%a5), %d0
        mulu.w  #36, %d0
        lea     B_SCAN+2(%a2), %a0
        adda.w  %d0, %a0
        bsr     pcat
        lea     s_dots(%pc), %a0
        bsr     pcat
        moveq   #I_STATUS, %d0
        bsr     set_text_buf
        bsr     status_forget
        bsr     status_seq_now
        rts

status_seq_now:                         /* remember the current frame count: show the next one, not this */
        movea.l G_BUF(%a5), %a0
        lea     B_STAT(%a0), %a0
        moveq   #SVC_WIFI_STATUS, %d0
        .short  TRAP_SVC
        move.l  %d0, G_SEQ(%a5)
        rts

wipe_password:
        movea.l G_BUF(%a5), %a0
        lea     B_PW(%a0), %a0
        moveq   #64, %d1
1:      clr.b   (%a0)+
        dbra    %d1, 1b
        clr.w   G_PWLEN(%a5)
        rts

show_choice:                            /* radio buttons: only the chosen one on */
        moveq   #0, %d3
1:      move.w  %d3, %d0
        addi.w  #I_NET0, %d0
        bsr     item_handle
        move.l  %a0, -(%sp)
        moveq   #0, %d0
        cmp.w   G_SEL(%a5), %d3
        bne.s   2f
        moveq   #1, %d0
2:      move.w  %d0, -(%sp)
        .short  TRAP_SETCTLVALUE
        addq.w  #1, %d3
        cmpi.w  #NNETS, %d3
        blt.s   1b
        move.l  G_DLG(%a5), -(%sp)      /* the password field next */
        move.w  #I_PASSWORD, -(%sp)
        clr.w   -(%sp)
        move.w  #255, -(%sp)
        .short  TRAP_SELITEXT
        rts

/* every half second: scan results, and the status when the modem sent a new one */
periodic:
        clr.l   -(%sp)
        .short  TRAP_TICKCOUNT
        move.l  (%sp)+, %d0
        move.l  %d0, %d1
        sub.l   G_LAST(%a5), %d1
        cmpi.l  #30, %d1
        bcs     periodic_done
        move.l  %d0, G_LAST(%a5)

        tst.w   G_SCANNING(%a5)
        beq.s   1f
        movea.l G_BUF(%a5), %a0
        lea     B_SCAN(%a0), %a0
        moveq   #NNETS, %d1
        moveq   #SVC_SCAN_RESULT, %d0
        .short  TRAP_SVC
        tst.l   %d0
        bmi.s   1f
        clr.w   G_SCANNING(%a5)
        move.w  %d0, G_NNET(%a5)
        bsr     show_networks

1:      movea.l G_BUF(%a5), %a0
        lea     B_STAT(%a0), %a0
        moveq   #SVC_WIFI_STATUS, %d0
        .short  TRAP_SVC
        tst.l   %d0
        beq.s   9f                      /* the modem has not answered yet */
        cmp.l   G_SEQ(%a5), %d0
        beq.s   9f
        move.l  %d0, G_SEQ(%a5)
        bsr     show_status
9:      bsr     bt_periodic
periodic_done:
        rts

show_networks:
        moveq   #0, %d3
1:      cmp.w   G_NNET(%a5), %d3
        bge.s   3f
        movea.l G_BUF(%a5), %a2
        move.w  %d3, %d0
        mulu.w  #36, %d0
        lea     B_SCAN(%a2), %a3
        adda.w  %d0, %a3
        movea.l %a2, %a1                /* title: ssid, " (open)" when it has no password */
        clr.b   (%a1)
        lea     2(%a3), %a0
        bsr     pcat
        tst.b   1(%a3)
        beq.s   2f
        lea     s_open(%pc), %a0
        bsr     pcat
2:      move.w  %d3, %d0
        addi.w  #I_NET0, %d0
        bsr     item_handle
        move.l  %a0, -(%sp)
        move.l  G_BUF(%a5), -(%sp)
        .short  TRAP_SETCTITLE
        move.w  %d3, %d0
        addi.w  #I_NET0, %d0
        bsr     show_item
        addq.w  #1, %d3
        bra.s   1b
3:      movea.l G_BUF(%a5), %a1
        clr.b   (%a1)
        move.w  G_NNET(%a5), %d0
        bne.s   4f
        lea     s_nonet(%pc), %a0
        bsr     pcat
        bra.s   5f
4:      lea     s_pick(%pc), %a0
        bsr     pcat
5:      moveq   #I_SCANMSG, %d0
        bsr     set_text_buf
        bra     show_choice

show_status:
        movea.l G_BUF(%a5), %a2
        lea     B_STAT(%a2), %a3
        movea.l %a2, %a1
        clr.b   (%a1)
        moveq   #0, %d0
        move.b  (%a3), %d0
        cmpi.b  #3, %d0
        bne.s   2f
        lea     s_connected(%pc), %a0   /* Connected to <ssid>, signal -49 dBm / Address a.b.c.d */
        bsr     pcat
        lea     6(%a3), %a0
        bsr     pcat
        lea     s_signal(%pc), %a0
        bsr     pcat
        move.b  1(%a3), %d0             /* the reading wanders by a dB or two: keep the shown one unless it moved 3 */
        ext.w   %d0
        move.w  %d0, %d1
        sub.w   G_RSSI(%a5), %d1
        bpl.s   10f
        neg.w   %d1
10:     cmpi.w  #3, %d1
        blt.s   11f
        move.w  %d0, G_RSSI(%a5)
11:     move.w  G_RSSI(%a5), %d0
        ext.l   %d0
        bsr     pnum
        lea     s_dbm(%pc), %a0
        bsr     pcat
        moveq   #0, %d4
1:      moveq   #0, %d0
        move.b  2(%a3,%d4.w), %d0
        bsr     pnum
        addq.w  #1, %d4
        cmpi.w  #4, %d4
        beq.s   9f
        moveq   #'.', %d0
        bsr     pcatc
        bra.s   1b
2:      lea     s_st_other(%pc), %a0
        cmpi.b  #1, %d0
        bne.s   3f
        lea     s_st_notfound(%pc), %a0
3:      cmpi.b  #4, %d0
        bne.s   4f
        lea     s_st_password(%pc), %a0
4:      cmpi.b  #5, %d0
        bne.s   5f
        lea     s_st_lost(%pc), %a0
5:      bsr     pcat
9:      movea.l G_BUF(%a5), %a0         /* same words as on screen: leave it alone (redrawing blinks) */
        lea     B_PREV(%a0), %a1
        moveq   #0, %d1
        move.b  (%a0), %d1
12:     cmpm.b  (%a0)+, (%a1)+
        bne.s   13f
        dbra    %d1, 12b
        rts
13:     movea.l G_BUF(%a5), %a0
        lea     B_PREV(%a0), %a1
        moveq   #0, %d1
        move.b  (%a0), %d1
14:     move.b  (%a0)+, (%a1)+
        dbra    %d1, 14b
        moveq   #I_STATUS, %d0
        bra     set_text_buf

status_forget:                          /* the status line now shows something else: the next status is drawn whatever it says */
        movea.l G_BUF(%a5), %a0
        st.b    B_PREV(%a0)
        rts

/* ------------------------------------------------------------------ Bluetooth mouse
 * The ESP32 is the mouse's host. Find lists the mice that are in pairing mode; Pair takes the chosen one (no code to type). */
do_btfind:
        moveq   #SVC_BT_FIND, %d0
        .short  TRAP_SVC
        tst.l   %d0
        bmi     main_loop
        move.w  #1, G_BTSCAN(%a5)
        move.w  #-1, G_BTSEL(%a5)
        lea     s_bt_finding(%pc), %a0
        moveq   #I_BTMSG, %d0
        bsr     set_text_ptr
        bsr     hide_devs
        bra     main_loop

do_btpair:
        move.w  G_BTSEL(%a5), %d1
        bpl.s   1f
        lea     s_bt_choose(%pc), %a0
        moveq   #I_BTMSG, %d0
        bsr     set_text_ptr
        bra     main_loop
1:      ext.l   %d1
        moveq   #SVC_BT_PAIR, %d0
        .short  TRAP_SVC
        bsr     btstatus_forget
        lea     s_empty(%pc), %a0       /* the status line tells the rest */
        moveq   #I_BTMSG, %d0
        bsr     set_text_ptr
        bra     main_loop

do_btforget:
        moveq   #SVC_BT_FORGET, %d0
        .short  TRAP_SVC
        bsr     btstatus_forget
        bra     main_loop

btstatus_forget:                        /* draw the next Bluetooth status whatever it says */
        movea.l G_BUF(%a5), %a0
        lea     B_BTPREV(%a0), %a0
        st.b    (%a0)
        rts

hide_devs:
        moveq   #I_DEV0, %d3
1:      move.w  %d3, %d0
        bsr     hide_item
        addq.w  #1, %d3
        cmpi.w  #I_DEV0+NDEVS, %d3
        blt.s   1b
        rts

bt_periodic:                            /* every half second, from the filter: the list when the search ends, and the status */
        tst.w   G_BTSCAN(%a5)
        beq.s   1f
        movea.l G_BUF(%a5), %a0
        lea     B_BTFOUND(%a0), %a0
        moveq   #NDEVS, %d1
        moveq   #SVC_BT_FOUND, %d0
        .short  TRAP_SVC
        tst.l   %d0
        bmi.s   1f
        clr.w   G_BTSCAN(%a5)
        move.w  %d0, G_NDEV(%a5)
        bsr     show_devs
1:      movea.l G_BUF(%a5), %a0
        lea     B_BTSTAT(%a0), %a0
        moveq   #SVC_BT_STATUS, %d0
        .short  TRAP_SVC
        tst.l   %d0
        beq.s   9f                      /* the modem has not answered yet */
        cmp.l   G_BTSEQ(%a5), %d0
        beq.s   9f
        move.l  %d0, G_BTSEQ(%a5)
        bsr     show_btstatus
9:      rts

show_devs:
        moveq   #0, %d3
1:      cmp.w   G_NDEV(%a5), %d3
        bge.s   2f
        movea.l G_BUF(%a5), %a2
        move.w  %d3, %d0
        mulu.w  #36, %d0
        lea     B_BTFOUND+2(%a2), %a3   /* Pascal name of the entry */
        adda.w  %d0, %a3
        move.w  %d3, %d0
        addi.w  #I_DEV0, %d0
        bsr     item_handle
        move.l  %a0, -(%sp)
        move.l  %a3, -(%sp)
        .short  TRAP_SETCTITLE
        move.w  %d3, %d0
        addi.w  #I_DEV0, %d0
        bsr     show_item
        addq.w  #1, %d3
        bra.s   1b
2:      lea     s_bt_nodev(%pc), %a0
        tst.w   G_NDEV(%a5)
        beq.s   3f
        lea     s_bt_pick(%pc), %a0
        cmpi.w  #1, G_NDEV(%a5)
        bne.s   3f
        clr.w   G_BTSEL(%a5)            /* only one: it is chosen already */
3:      moveq   #I_BTMSG, %d0
        bsr     set_text_ptr
        /* falls into show_btchoice */

show_btchoice:                          /* radio buttons: only the chosen one on */
        moveq   #0, %d3
1:      move.w  %d3, %d0
        addi.w  #I_DEV0, %d0
        bsr     item_handle
        move.l  %a0, -(%sp)
        moveq   #0, %d0
        cmp.w   G_BTSEL(%a5), %d3
        bne.s   2f
        moveq   #1, %d0
2:      move.w  %d0, -(%sp)
        .short  TRAP_SETCTLVALUE
        addq.w  #1, %d3
        cmpi.w  #NDEVS, %d3
        blt.s   1b
        rts

show_btstatus:                          /* record: state, why, signal, Pascal name */
        movea.l G_BUF(%a5), %a2
        lea     B_BTSTAT(%a2), %a3
        movea.l %a2, %a1
        clr.b   (%a1)
        moveq   #0, %d0
        move.b  (%a3), %d0
        bne.s   1f
        lea     s_bt_none(%pc), %a0
        bra.s   7f
1:      cmpi.b  #1, %d0
        bne.s   2f
        lea     s_bt_paired(%pc), %a0   /* Paired with <name>, not connected now */
        bsr     pcat
        lea     3(%a3), %a0
        bsr     pcat
        lea     s_bt_away(%pc), %a0
        bra.s   7f
2:      cmpi.b  #2, %d0
        bne.s   3f
        lea     s_bt_busy(%pc), %a0     /* Connecting to <name>... */
        bsr     pcat
        lea     3(%a3), %a0
        bsr     pcat
        lea     s_dots(%pc), %a0
        bra.s   7f
3:      cmpi.b  #3, %d0
        bne.s   4f
        lea     s_connected(%pc), %a0   /* Connected to <name> */
        bsr     pcat
        lea     3(%a3), %a0
        bra.s   7f
4:      lea     s_bt_fail1(%pc), %a0    /* pairing failed, by reason */
        cmpi.b  #2, 1(%a3)
        bne.s   5f
        lea     s_bt_fail2(%pc), %a0
5:      cmpi.b  #3, 1(%a3)
        bne.s   6f
        lea     s_bt_fail3(%pc), %a0
6:      cmpi.b  #4, 1(%a3)
        bne.s   7f
        lea     s_bt_fail4(%pc), %a0    /* the paired mouse has dropped our keys */
7:      bsr     pcat
        lea     B_BTPREV(%a2), %a4
        moveq   #I_BTSTATUS, %d5
        /* falls into put_changed */

put_changed:                            /* item d5.w <- the work string, unless a4 says those words are on screen already */
        movea.l G_BUF(%a5), %a0
        movea.l %a4, %a1
        moveq   #0, %d1
        move.b  (%a0), %d1
1:      cmpm.b  (%a0)+, (%a1)+
        bne.s   2f
        dbra    %d1, 1b
        rts
2:      movea.l G_BUF(%a5), %a0
        movea.l %a4, %a1
        moveq   #0, %d1
        move.b  (%a0), %d1
3:      move.b  (%a0)+, (%a1)+
        dbra    %d1, 3b
        move.w  %d5, %d0
        bra     set_text_buf

/* ------------------------------------------------------------------ dialog filter
 * pascal Boolean filter(DialogPtr d, EventRecord *e, short *itemHit): null events drive the updates; keys typed into the
 * password field are kept here and shown as bullets; Return / Enter = Join. */
filter:
        link    %a6, #0
        movem.l %d1-%d7/%a0-%a4, -(%sp)
        clr.w   20(%a6)
        movea.l 12(%a6), %a2            /* event */
        move.w  (%a2), %d0
        cmpi.w  #EVT_NULL, %d0
        bne.s   1f
        bsr     periodic
        bra     8f
1:      cmpi.w  #EVT_KEYDOWN, %d0
        beq.s   2f
        cmpi.w  #EVT_AUTOKEY, %d0
        bne     8f
2:      moveq   #0, %d1
        move.b  5(%a2), %d1             /* character */
        cmpi.b  #13, %d1
        beq.s   3f
        cmpi.b  #3, %d1
        bne.s   4f
3:      movea.l 8(%a6), %a0             /* Return: Join */
        move.w  #I_JOIN, (%a0)
        move.b  #1, 20(%a6)
        bra.s   8f
4:      movea.l 16(%a6), %a0
        cmpi.w  #I_PASSWORD-1, DLG_EDITFIELD(%a0)
        bne.s   8f
        btst    #0, 14(%a2)             /* modifiers: cmdKey (bit 8 of the word) */
        bne.s   7f                      /* no pasting into the password */
        cmpi.b  #8, %d1
        bne.s   5f
        move.w  G_PWLEN(%a5), %d0       /* Backspace */
        beq.s   8f
        subq.w  #1, G_PWLEN(%a5)
        bra.s   8f
5:      cmpi.b  #32, %d1
        bcs.s   7f                      /* arrows and other controls: ignored */
        cmpi.b  #126, %d1
        bhi.s   7f
        move.w  G_PWLEN(%a5), %d0
        cmpi.w  #64, %d0
        bge.s   7f
        movea.l G_BUF(%a5), %a0
        lea     B_PW+1(%a0), %a0
        move.b  %d1, (%a0,%d0.w)
        addq.w  #1, G_PWLEN(%a5)
        move.b  #BULLET, 5(%a2)         /* the dialog draws a bullet */
        bra.s   8f
7:      movea.l 8(%a6), %a0             /* swallow the key */
        clr.w   (%a0)
        move.b  #1, 20(%a6)
8:      movem.l (%sp)+, %d1-%d7/%a0-%a4
        unlk    %a6
        movea.l (%sp)+, %a0
        lea     12(%sp), %sp
        jmp     (%a0)

/* ------------------------------------------------------------------ helpers */
item_handle:                            /* d0.w item -> a0 handle */
        move.l  G_DLG(%a5), -(%sp)
        move.w  %d0, -(%sp)
        pea     G_TYPE(%a5)
        pea     G_HANDLE(%a5)
        pea     G_RECT(%a5)
        .short  TRAP_GETDITEM
        movea.l G_HANDLE(%a5), %a0
        rts

set_text_buf:                           /* item d0.w <- the work string */
        movea.l G_BUF(%a5), %a0
set_text_ptr:                           /* item d0.w <- Pascal string at a0 */
        move.l  %a0, -(%sp)
        bsr.s   item_handle
        move.l  %a0, -(%sp)
        move.l  4(%sp), -(%sp)
        .short  TRAP_SETITEXT
        addq.l  #4, %sp
        rts

hide_item:
        move.l  G_DLG(%a5), -(%sp)
        move.w  %d0, -(%sp)
        .short  TRAP_HIDEDITEM
        rts

show_item:
        move.l  G_DLG(%a5), -(%sp)
        move.w  %d0, -(%sp)
        .short  TRAP_SHOWDITEM
        rts

pcat:                                   /* append Pascal string a0 to Pascal string a1 (up to 255) */
        movem.l %d0-%d2/%a0/%a2, -(%sp)
        moveq   #0, %d0
        move.b  (%a1), %d0
        moveq   #0, %d1
        move.b  (%a0)+, %d1
        bra.s   2f
1:      cmpi.w  #255, %d0
        bge.s   3f
        addq.w  #1, %d0
        move.b  (%a0)+, (%a1,%d0.w)
2:      dbra    %d1, 1b
3:      move.b  %d0, (%a1)
        movem.l (%sp)+, %d0-%d2/%a0/%a2
        rts

pcatc:                                  /* append character d0 to a1 */
        movem.l %d1, -(%sp)
        moveq   #0, %d1
        move.b  (%a1), %d1
        cmpi.w  #255, %d1
        bge.s   1f
        addq.w  #1, %d1
        move.b  %d0, (%a1,%d1.w)
        move.b  %d1, (%a1)
1:      movem.l (%sp)+, %d1
        rts

pnum:                                   /* append signed decimal d0.l to a1 */
        movem.l %d0-%d2/%a0-%a1, -(%sp)
        movea.l G_BUF(%a5), %a0
        lea     B_NUM(%a0), %a0
        move.w  #0, -(%sp)              /* NumToString */
        .short  TRAP_PACK7
        movem.l (%sp)+, %d0-%d2/%a0-%a1
        move.l  %a0, -(%sp)
        movea.l G_BUF(%a5), %a0
        lea     B_NUM(%a0), %a0
        bsr     pcat
        movea.l (%sp)+, %a0
        rts

/* ------------------------------------------------------------------ text */
        .macro  pstr label, text
\label: .byte   9f - 8f
8:      .ascii  "\text"
9:
        .endm

        pstr    s_waiting,      "Asking the Wi-Fi modem..."
        pstr    s_notset,       "Not set yet"
        pstr    s_off,          "Off"
        pstr    s_level,        "Level "
        pstr    s_of8,          " of 8"
        pstr    s_scanning,     "Looking for networks..."
        pstr    s_nonet,        "No networks found"
        pstr    s_pick,         "Choose one, type its password, Join"
        pstr    s_open,         "  (no password)"
        pstr    s_choose,       "Choose a network first"
        pstr    s_forgetting,   "Forgetting the network..."
        pstr    s_joining,      "Joining "
        pstr    s_dots,         "..."
        pstr    s_empty,        ""
        pstr    s_connected,    "Connected to "
        pstr    s_signal,       ", signal "
        pstr    s_dbm,          " dBm\rAddress "
        pstr    s_st_other,     "Not connected"
        pstr    s_st_notfound,  "That network was not found"
        pstr    s_st_password,  "Could not join: check the password"
        pstr    s_st_lost,      "Connection lost"
        pstr    s_bt_hint,      "Put the mouse in pairing mode, then Find"
        pstr    s_bt_finding,   "Looking for mice..."
        pstr    s_bt_nodev,     "None found. Is it in pairing mode?"
        pstr    s_bt_pick,      "Choose one, then Pair"
        pstr    s_bt_choose,    "Find and choose a mouse first"
        pstr    s_bt_none,      "No mouse paired"
        pstr    s_bt_paired,    "Paired with "
        pstr    s_bt_away,      ", not connected now"
        pstr    s_bt_busy,      "Connecting to "
        pstr    s_bt_fail1,     "Could not pair: no answer from the mouse"
        pstr    s_bt_fail2,     "Could not pair: the mouse refused"
        pstr    s_bt_fail3,     "Could not pair: that is not a mouse"
        pstr    s_bt_fail4,     "This mouse needs pairing again: Find, then Pair"
        .balign 2

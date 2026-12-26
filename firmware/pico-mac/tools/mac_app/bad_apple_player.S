/* Bad Apple player for the 800x600 RP2350 System 7 baseline.
 *
 * Displays Bad Apple video inside a real, user-draggable Mac window.
 * The media stream is expected to be the compact BAPL v2 format produced
 * by tools/build_bad_apple_media.py. The player:
 *   - creates a documentProc window sized for the media's video frame;
 *   - decodes each video frame (PackBits-XOR deltas) into a scratch
 *     buffer below A5, so the XOR chain survives window moves;
 *   - blits the scratch buffer into the window's current content area on
 *     the main screen buffer every video tick, using direct writes into
 *     the 1-bpp Mac framebuffer (no QuickDraw — QuickDraw would force
 *     full-page CopyBits per frame on the emulated 68000 and is too slow
 *     for 30 FPS);
 *   - writes decoded PCM audio into the Mac's sound buffer every tick;
 *   - drains the event queue between ticks so a mouseDown in the title
 *     bar can hand off to DragWindow. After a drag returns we re-read
 *     the content region and snap the blit origin to a byte boundary so
 *     the horizontal copy can stay aligned. Drag-induced unmap of the
 *     old location is handled by the Window Manager (update events /
 *     desktop redraw); the next video tick refreshes the new location.
 */

        .equ    TRAP_OPEN,               0xA000
        .equ    TRAP_CLOSE,              0xA001
        .equ    TRAP_READ,               0xA002
        .equ    TRAP_DELAY,              0xA03B
        .equ    TRAP_INITGRAF,           0xA86E
        .equ    TRAP_INITFONTS,          0xA8FE
        .equ    TRAP_INITWINDOWS,        0xA912
        .equ    TRAP_NEWWINDOW,          0xA913
        .equ    TRAP_TRACKGOAWAY,        0xA91E
        .equ    TRAP_DRAGWINDOW,         0xA925
        .equ    TRAP_FINDWINDOW,         0xA92C
        .equ    TRAP_MOVEWINDOW,         0xA91B
        .equ    TRAP_SELECTWINDOW,       0xA91F
        .equ    TRAP_BEGINUPDATE,        0xA922
        .equ    TRAP_ENDUPDATE,          0xA923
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
        .equ    TRAP_TICKCOUNT,          0xA975
        .equ    TRAP_EXITTOSHELL,        0xA9F4
        .equ    TRAP_FRONTWINDOW,        0xA924
        .equ    TRAP_NEWPTRSYSCLEAR,     0xA71E
        .equ    TRAP_GETOSTRAPADDR,      0xA346
        .equ    TRAP_VINSTALL,           0xA033
        .equ    TRAP_GDB,                0x4E71

        /* The 800x600 framebuffer the board's ROM patches install. Its
         * address comes from the system (ScrnBase): it sits under the top
         * of RAM, 0x003F1220 with 4 MB and 0x007F1220 with 8 MB. Until
         * 2026-12-21 it was that 4 MB constant, and with more RAM the
         * player drew into ordinary memory. */
        .equ    LM_SCRNBASE,             0x00000824
        .equ    SOUND_FROM_SCREEN,       60128   /* SoundBase - ScrnBase: 60000 screen bytes + 0x80 */
        .equ    SCREEN_ROWBYTES,         100
        .equ    SCREEN_HEIGHT,           600
        .equ    SCREEN_WIDTH,            800
        .equ    MENU_BAR_HEIGHT,         20
        .equ    WINDOW_TITLE_HEIGHT,     18
        .equ    WINDOW_SIDE_BYTES,       1
        .equ    WINDOW_BOTTOM_BORDER,    1
        .equ    CONTENT_PAD_X_PIXELS,    16
        .equ    CONTENT_PAD_X_BYTES,     2
        .equ    CONTENT_PAD_TOP,         12
        .equ    CONTENT_PAD_BOTTOM,      12

        .equ    MAC_SOUND_FRAME_SAMPLES, 370
        /* Mac Plus sound buffer is 740 *bytes*: 370 samples at 2-byte
         * stride, where the odd bytes are disk-PWM and ignored by the
         * DAC. To prevent a 16.6 ms repetition from stale bytes, the
         * decoder must fill the full 740-byte window, not just 370
         * bytes (which leaves half the sample offsets reading the
         * previous tick's data). */
        .equ    MAC_SOUND_FRAME_BYTES,   740
        .equ    VIA_RB,                  0x00E80000
        .equ    VIA_RA,                  0x00E80200
        .equ    VIA_DDRB,                0x00E80400
        .equ    LM_SOUNDBASE,            0x00000266
        .equ    LM_RAWMOUSE,             0x0000082C

        /* Header fields, relative to A5. Matches the 24-byte BAPL v2
         * header emitted by tools/build_bad_apple_media.py. */
        .equ    H_MAGIC,                 -32
        .equ    H_VERSION,               -28
        .equ    H_WIDTH,                 -26
        .equ    H_HEIGHT,                -24
        .equ    H_ROWBYTES,              -22
        .equ    H_FRAME_TICKS,           -20
        .equ    H_TOTAL_TICKS,           -18
        .equ    H_AUDIO_BYTES,           -16
        .equ    H_AUDIO_CODEC,           -14
        .equ    H_FRAME_COUNT,           -12
        .equ    H_RESERVED,              -10

        /* Player state, relative to A5. */
        .equ    V_REFNUM,                -40
        .equ    V_FILEERR,               -42
        .equ    V_COUNT,                 -46    /* long */
        .equ    V_TICK,                  -48
        .equ    V_FRAME_MOD,             -50
        .equ    V_LEFT_MARGIN,           -52    /* global content left, in screen bytes */
        .equ    V_TOP_MARGIN,            -54    /* global content top */
        .equ    V_FRAME_SIZE,            -56
        .equ    V_OUT_ROWBYTES,          -58
        .equ    V_CACHE_POS,             -64    /* long */
        .equ    V_CACHE_END,             -68    /* long */
        .equ    V_WP,                    -72    /* long: WindowPtr */
        .equ    V_WHICHWIN,              -80    /* long: FindWindow VAR out */
        .equ    V_DRAGBOUNDS,            -88    /* Rect (8 bytes) */
        .equ    V_WORK_PTR,              -92    /* long: scratch/cache base */
        .equ    V_EVT_WHERE,             -96    /* long: saved event.where
                                                 * so pe_drag can recover
                                                 * it after FindWindow */
        .equ    V_OLD_TOP_MARGIN,        -98    /* saved V_TOP_MARGIN  */
        .equ    V_OLD_LEFT_MARGIN,       -100   /* saved V_LEFT_MARGIN */
        .equ    V_IS_FRONTMOST,          -102   /* cached 1=fg 0=bg */

        .equ    PB_IORESULT,             16
        .equ    PB_IONAMEPTR,            18
        .equ    PB_IOVREFNUM,            22
        .equ    PB_IOREFNUM,             24
        .equ    PB_IOVERSNUM,            26
        .equ    PB_IOPERMSSN,            27
        .equ    PB_IOMISC,               28
        .equ    PB_IOBUFFER,             32
        .equ    PB_IOREQCOUNT,           36
        .equ    PB_IOACTCOUNT,           40
        .equ    PB_IOPOSMODE,            44
        .equ    PB_IOPOSOFFSET,          46
        .equ    PB_SIZE,                 50

        /* IOPB moved down by 16 bytes from the old layout to make room
         * for the window/drag state above it without colliding with the
         * scratch/audio buffers lower down. */
        /* The I/O parameter block sat at -144 until 2026-12-21, where its last fields lay on top of
         * V_IS_FRONTMOST, V_OLD_*_MARGIN and V_EVT_WHERE: every disk read wrote its byte count over "am I in
         * front". It has the old sound buffer's place now (free since the sound queue). */
        .equ    IOPB,                    -512

        .equ    VIDEO_LEN_BUF,           -516
        /* InitGraf stores thePort at this address and fills QDGlobals
         * for 202 bytes below it (privates/randSeed/screenBits/arrow/
         * dkGray/ltGray/gray/black/white). Everything above must stay
         * clear of that range, so put thePort below all other V_*/
         * header/buffer slots so the Window Manager's patterns and
         * WMgrPort aren't corrupted by our own writes. */
        .equ    V_QDPORT,                -520
        /* One decoded frame: 512x384 = 24576 bytes (2026-12-21, was 16384 for 400x300). The small state blocks that
         * follow it in the work area are reached with 16-bit offsets, so a frame cannot pass about 32 KB without
         * reordering that area: 640x480 does not fit as it is. */
        .equ    VIDEO_FRAME_SIZE_MAX,    24576
        .equ    VIDEO_COMP_SIZE,         16384    /* was 61440; observed max ~7 KB */
        .equ    DECODE_STATE_SIZE,       32       /* 3 longs of packbits decode
                                                   * state + Device Manager
                                                   * direct-read state (driver
                                                   * refNum, drive number, and
                                                   * absolute disk byte offset
                                                   * of the media file's first
                                                   * byte, computed once from
                                                   * FCB+VCB so subsequent
                                                   * refills go straight to the
                                                   * .Sony driver, skipping
                                                   * File Manager catalog /
                                                   * extent walks). */
        .equ    FILE_CACHE_SIZE,         4096    /* 4 KB: small enough that
                                                   * each PBRead refill fits
                                                   * inside one tick's budget
                                                   * instead of concentrating
                                                   * File Manager overhead into
                                                   * a single 30ms stall every
                                                   * ~2.7 s. Trades bursty
                                                   * overruns for frequent-but-
                                                   * cheap refills (~3/s at
                                                   * 10 fps × 1.2 KB/frame). */
        .equ    WORK_VIDEO_FRAME_OFF,    0
        .equ    DIAG_STATE_SIZE,         64       /* diagnostic counters:
                                                   * prev_tc, overrun, blit,
                                                   * per-frame_mod overrun
                                                   * histogram, slack */
        /* Sound queue (2026-12-21): the main loop puts each tick's 370 sound bytes here, the VBL task plays one
         * slot every 1/60 s. With six slots the main loop can be up to five ticks late without a gap in the
         * sound; before, the sound buffer was written by the main loop itself and every late tick was a
         * dropout (114 in 100 s of the 512x384 film, recorded). The picture runs up to six ticks (100 ms)
         * ahead of the sound. (Four slots still ran dry 5 times in the film's busiest minutes.) */
        .equ    AQ_SLOTS,                6
        .equ    AQ_SLOT_BYTES,           370
        .equ    AQ_SIZE,                 AQ_SLOTS * AQ_SLOT_BYTES
        .equ    VBL_AREA_SIZE,           48       /* VBL task: 14-byte
                                                   * VBLTask struct + 4-byte
                                                   * last-seen WORK_DIAG_TICKS
                                                   * heartbeat + 4-byte cached
                                                   * WORK_DIAG_TICKS absolute
                                                   * pointer + padding. */
        /* A raw (version 3) record is read from the disk straight to the start of the work area: the frame, then
         * the frame's ticks of sound and the padding to whole disk blocks, which land in these 1024 bytes. */
        .equ    RAW_TAIL,                1024
        .equ    WORK_FRAME_AREA,         VIDEO_FRAME_SIZE_MAX + RAW_TAIL
        .equ    WORK_DECODE_STATE_OFF,   WORK_FRAME_AREA
        .equ    WORK_DIAG_STATE_OFF,     WORK_FRAME_AREA + DECODE_STATE_SIZE
        .equ    WORK_VIDEO_COMP_OFF,     WORK_FRAME_AREA + DECODE_STATE_SIZE + DIAG_STATE_SIZE
        .equ    WORK_FILE_CACHE_OFF,     WORK_FRAME_AREA + DECODE_STATE_SIZE + DIAG_STATE_SIZE + VIDEO_COMP_SIZE
        .equ    WORK_VBL_AREA_OFF,       WORK_FRAME_AREA + DECODE_STATE_SIZE + DIAG_STATE_SIZE + VIDEO_COMP_SIZE + FILE_CACHE_SIZE
        .equ    WORK_AQ_OFF,             WORK_FRAME_AREA + DECODE_STATE_SIZE + DIAG_STATE_SIZE + VIDEO_COMP_SIZE + FILE_CACHE_SIZE + VBL_AREA_SIZE
        .equ    WORK_TOTAL_SIZE,         WORK_FRAME_AREA + DECODE_STATE_SIZE + DIAG_STATE_SIZE + VIDEO_COMP_SIZE + FILE_CACHE_SIZE + VBL_AREA_SIZE + AQ_SIZE

        /* VBL task struct sub-offsets (within WORK_VBL_AREA_OFF). Mac
         * OS IM:Processes II-45 layout. */
        .equ    VBL_QLINK,               0
        .equ    VBL_QTYPE,               4       /* word = 1 (vType) */
        .equ    VBL_VBLADDR,             6       /* long: interrupt routine */
        .equ    VBL_VBLCOUNT,            10      /* word: ticks until next fire */
        .equ    VBL_VBLPHASE,            12      /* word: 0 */
        /* Our private fields after the struct: */
        .equ    VBL_LAST_TICKS,          14      /* long: last-seen WORK_DIAG_TICKS */
        .equ    VBL_DIAG_TICKS_ABS,      18      /* long: absolute addr of WORK_DIAG_TICKS */
        .equ    VBL_SOUNDBASE_ABS,       22      /* long: absolute addr of SoundBase */
        .equ    VBL_STALL_COUNT,         26      /* long: frames not copied to the screen because the sound queue was low */
        .equ    VBL_AQ_BASE,             30      /* long: absolute address of the sound queue */
        .equ    VBL_AQ_RD,               34      /* word: byte offset of the slot the VBL task plays next */
        .equ    VBL_AQ_COUNT,            36      /* word: slots filled; main loop +1, VBL task -1, one instruction each */
        .equ    VBL_AQ_UNDER,            38      /* long: VBLs with nothing to play once the sound had started */
        .equ    VBL_AQ_STARTED,          42      /* word */
        .equ    VBL_AQ_WR,               46      /* word: byte offset of the slot the main loop fills next */

        /* Sub-offsets WITHIN the decoder state region (added to
         * WORK_DECODE_STATE_OFF at access time). The A5-relative
         * globals used in an earlier attempt collided with IOPB —
         * putting state in the private workspace we already heap-
         * allocate eliminates that class of bug. */
        .equ    WORK_STATE_IN_PTR,       WORK_DECODE_STATE_OFF + 0  /* packbits cursor */
        .equ    WORK_STATE_OUT_PTR,      WORK_DECODE_STATE_OFF + 4  /* scratch cursor */
        .equ    WORK_STATE_REMAINING,    WORK_DECODE_STATE_OFF + 8  /* budget residual */
        /* DM direct-read state (populated by init_device_manager) */
        .equ    WORK_DM_REFNUM,          WORK_DECODE_STATE_OFF + 16 /* word: .Sony refNum */
        .equ    WORK_DM_DRIVENUM,        WORK_DECODE_STATE_OFF + 18 /* word: drive number */
        .equ    WORK_DM_DISK_START,      WORK_DECODE_STATE_OFF + 20 /* long: disk-absolute byte offset of file[0] */
        .equ    WORK_DM_VALID,           WORK_DECODE_STATE_OFF + 24 /* word: non-zero once initialized */
        .equ    WORK_RAW_REC,            WORK_DECODE_STATE_OFF + 28 /* long: bytes in one record of a raw (version 3) film */

        /* HFS FCB (94 bytes per record) and VCB field offsets used for
         * the Device Manager direct-read bootstrap. FCBSPtr is the
         * low-mem pointer to the FCB table; refNum is a byte offset
         * into that table past the leading length word. */
        .equ    LM_FCBSPTR,              0x0000034E
        .equ    FCB_VPTR,                20      /* long: VCB pointer */
        .equ    FCB_PLEN,                12      /* long: physical length */
        .equ    FCB_EXT0_START,          38      /* word: first extent start ablk */
        .equ    FCB_EXT0_COUNT,          40      /* word: first extent block count */
        .equ    VCB_ALBLKSIZ,            0x1C    /* long: allocation block size (bytes) */
        .equ    VCB_ALBLST,              0x24    /* word: first ablk's sector (512 B) */
        .equ    VCB_DRVNUM,              0x48    /* word: drive number */
        .equ    VCB_DREFNUM,             0x4A    /* word: driver refNum (negative) */

        /* Diagnostic counters for V_TICK wobble / frame-pacing analysis.
         * Host-side `pico_bridge.py tickrate` reads these to report not
         * just average tempo but tick-overrun and blit rates. */
        .equ    WORK_DIAG_PREV_TC,       WORK_DIAG_STATE_OFF + 0   /* long: TickCount at top of last tick */
        .equ    WORK_DIAG_OVERRUNS,      WORK_DIAG_STATE_OFF + 4   /* long: count of ticks whose delta > 1 */
        .equ    WORK_DIAG_MAX_DELTA,     WORK_DIAG_STATE_OFF + 8   /* word: worst-case tick stretch seen */
        .equ    WORK_DIAG_TICKS,         WORK_DIAG_STATE_OFF + 10  /* long: total tick_loop iterations */
        .equ    WORK_DIAG_BLITS,         WORK_DIAG_STATE_OFF + 14  /* long: blit_scratch_to_window calls */
        /* Per-frame_mod overrun histogram — 8 longs of slots (supports
         * up to frame_ticks=8 without collision). Host reads these to
         * pinpoint which tick position is spilling. */
        .equ    WORK_DIAG_OVERRUN_HIST,  WORK_DIAG_STATE_OFF + 20  /* 8 × long */

        /* WindowRecord embeds a 108-byte GrafPort first. Inside that
         * GrafPort, portBits is a BitMap starting at offset 2. BitMap
         * layout: baseAddr(4), rowBytes(2), bounds(Rect 8 bytes). The
         * window's portBits.bounds is set by the Window Manager so
         * that the local origin (0,0) of the port maps to the global
         * top-left of the window's content. That means
         * portBits.bounds.topLeft equals the *negative* of the global
         * content top-left. Reading it is cheap: no handle deref. */
        .equ    WR_PORTBITS_BOUNDS_TOP,  8      /* port+2+(4+2)=offset 8 */
        .equ    WR_PORTBITS_BOUNDS_LEFT, 10
        /* Fallback: WindowRecord contRgn is still useful as a sanity
         * check and for update events. GrafPort(108) + windowKind(2) +
         * 4 BOOLEANs + strucRgn(4) → contRgn at 118. */
        .equ    WR_CONTRGN,              118
        .equ    RGN_BBOX_TOP,            2
        .equ    RGN_BBOX_LEFT,           4

        /* EventRecord offsets (what, message, when, where.v, where.h,
         * modifiers). */
        .equ    ER_WHAT,                 0
        .equ    ER_MESSAGE,              2
        .equ    ER_WHERE,                10

        /* Event kinds we care about. */
        .equ    EVT_MOUSEDOWN,           1
        .equ    EVT_UPDATE,              6
        .equ    EVT_ACTIVATE,            8       /* modifier bit 0 = active */
        .equ    EVT_OSEVT,               15      /* osEvt (0x0F) — MultiFinder
                                                  * suspend/resume via msg high byte
                                                  * 0x01; resume if msg bit 0 = 1 */
        .equ    OSEVT_SUSPENDRESUME_HIGH, 0x01000000  /* message high byte mask */
        .equ    OSEVT_RESUME_BIT,        0x00000001   /* low bit of message */

        /* FindWindow part codes. */
        .equ    IN_MENUBAR,              1
        .equ    IN_CONTENT,              3
        .equ    IN_DRAG,                 4
        .equ    IN_GOAWAY,               6

        /* NewWindow defProc: documentProc plus close box (=0, see
         * Window Manager chapter). */
        .equ    DOCUMENT_PROC,           0
        .equ    MENU_FILE_ID,            256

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
        bsr     setup_menus
        bsr     setup_audio_gate
        clr.l   V_WORK_PTR(%a5)
        clr.l   V_WP(%a5)
        clr.l   V_WHICHWIN(%a5)
        move.l  #WORK_TOTAL_SIZE, %d0
        .short  TRAP_NEWPTRSYSCLEAR
        move.l  %a0, V_WORK_PTR(%a5)
        move.l  %a0, %d1
        tst.l   %d1
        bne.s   work_alloc_ok
        moveq   #0x12, %d0
        bra     fatal_spin
work_alloc_ok:
        bsr     install_audio_silence_vbl

reopen_media:
        bsr     open_media
        tst.w   %d0
        beq.s   media_opened
        /* PBOpen failed. Draw error code as white pixels at
         * row 0 of screen: |error| bytes of 0xFF.
         * e.g. fnfErr (-43) → 43 white bytes at top. */
        neg.w   %d0
        movea.l LM_SCRNBASE, %a0
        subq.w  #1, %d0
err_bar:
        move.b  #0xff, (%a0)+
        dbf     %d0, err_bar
        bra     fatal_spin

media_opened:
        lea     H_MAGIC(%a5), %a0
        moveq   #24, %d0
        bsr     read_exact
        tst.w   %d0
        beq.s   header_ok
        /* Header read failed. Draw 50 white bytes at row 2
         * as distinct indicator from PBOpen error (row 0). */
        movea.l LM_SCRNBASE, %a0
        lea     200(%a0), %a0
        move.w  #49, %d1
hdr_err_bar:
        move.b  #0xff, (%a0)+
        dbf     %d1, hdr_err_bar
        moveq   #0x20, %d0
        bra     fatal_spin

header_ok:
        cmpi.l  #0x4241504c, H_MAGIC(%a5)
        beq.s   header_magic_ok
        moveq   #0x22, %d0
        bra     fatal_spin
header_magic_ok:
        cmpi.w  #2, H_VERSION(%a5)
        beq.s   header_version_ok
        cmpi.w  #3, H_VERSION(%a5)              /* raw frames, see raw_loop */
        beq.s   header_version_ok
        moveq   #0x23, %d0
        bra     fatal_spin
header_version_ok:
        tst.w   H_AUDIO_CODEC(%a5)
        beq.s   header_codec_ok
        moveq   #0x24, %d0
        bra     fatal_spin
header_codec_ok:
        cmpi.w  #AQ_SLOT_BYTES, H_AUDIO_BYTES(%a5)      /* the sound queue's slots are one Mac sound frame */
        beq.s   header_audio_ok
        moveq   #0x27, %d0
        bra     fatal_spin
header_audio_ok:
        /* Cache per-frame dimensions derived from the header. The
         * rest of the loop uses H_* fields for the truly immutable
         * values and V_FRAME_SIZE / V_OUT_ROWBYTES for the per-tick
         * inner-loop bookkeeping. */
        move.w  H_ROWBYTES(%a5), %d0
        move.w  %d0, V_OUT_ROWBYTES(%a5)
        mulu.w  H_HEIGHT(%a5), %d0
        cmpi.w  #VIDEO_FRAME_SIZE_MAX, %d0
        bls.s   header_size_ok
        /* Media expects a framebuffer larger than our scratch. This
         * player is scoped to media encoded at <= 512x384 (24576 B),
         * so refuse anything bigger rather than produce garbage. */
        moveq   #0x25, %d0
        bra     fatal_spin
header_size_ok:
        move.w  %d0, V_FRAME_SIZE(%a5)
        cmpi.w  #3, H_VERSION(%a5)
        bne.s   header_rec_ok
        /* One raw record: frame + the frame's ticks of sound, rounded up to whole 512-byte blocks. */
        moveq   #0, %d1
        move.w  %d0, %d1
        move.w  H_FRAME_TICKS(%a5), %d2
        mulu.w  #AQ_SLOT_BYTES, %d2
        add.l   %d2, %d1
        addi.l  #511, %d1
        andi.l  #0xfffffe00, %d1
        cmpi.l  #WORK_FRAME_AREA, %d1
        bls.s   header_rec_fits
        moveq   #0x28, %d0
        bra     fatal_spin
header_rec_fits:
        movea.l V_WORK_PTR(%a5), %a0
        move.l  %d1, WORK_RAW_REC(%a0)
header_rec_ok:
        bsr     create_window
        tst.l   V_WP(%a5)
        bne.s   window_created
        moveq   #0x26, %d0
        bra     fatal_spin
window_created:
        move.l  V_WP(%a5), -(%sp)
        .short  TRAP_SELECTWINDOW
        move.w  #1, V_IS_FRONTMOST(%a5)          /* just launched */
        bsr     update_content_origin
        bsr     clear_scratch_frame
        bsr     paint_window_pad                /* white pad once */
        bsr     blit_scratch_to_window
        bra.s   media_header_done

media_reopen_resync:
        bsr     clear_scratch_frame
        bsr     paint_window_pad
        bsr     blit_scratch_to_window

media_header_done:
        clr.w   V_TICK(%a5)
        clr.w   V_FRAME_MOD(%a5)
        cmpi.w  #3, H_VERSION(%a5)
        beq     raw_loop

tick_loop:
        bsr     diag_sample_tick                /* instrumentation:
                                                 * tick duration + overruns */

        /* Pin process_events to frame_mod == 1 (a bare-decode tick
         * with the most headroom). Tried calling on every tick (60 Hz)
         * as an experiment — hoping the 5-s expensive event would be
         * "accumulated work" that splits 6-fold — but overruns
         * WORSENED (34/60s vs 12/60s), proving the expensive work is
         * atomic per-call. 10 Hz (one per frame) is the best rate. */
        move.w  V_FRAME_MOD(%a5), %d0
        cmpi.w  #1, %d0
        bne.s   tick_skip_events
        /* Two ticks a frame: every fourth frame is enough (7.5 times a second; it was 10 at six ticks a frame). */
        cmpi.w  #2, H_FRAME_TICKS(%a5)
        bne.s   tick_do_events
        move.w  V_TICK(%a5), %d0
        andi.w  #7, %d0
        cmpi.w  #1, %d0
        bne.s   tick_skip_events
tick_do_events:
        bsr     process_events
tick_skip_events:
        move.w  V_TICK(%a5), %d0
        cmp.w   H_TOTAL_TICKS(%a5), %d0
        bcs.s   tick_continue
loop_restart:
        /* End of media reached (either V_TICK exceeded H_TOTAL_TICKS
         * or a read hit EOF). Close, re-open, skip the 24-byte
         * header, reset XOR scratch and tick counters, continue. */
        bsr     close_media
        bsr     open_media
        tst.w   %d0
        bne     fatal_spin
        lea     H_MAGIC(%a5), %a0
        moveq   #24, %d0
        bsr     read_exact
        bsr     clear_scratch_frame
        clr.w   V_TICK(%a5)
        clr.w   V_FRAME_MOD(%a5)
        bra     tick_loop

tick_continue:
        /* This tick's sound goes into the queue's next slot; the VBL task plays it (see AQ_SLOTS). */
        movea.l V_WORK_PTR(%a5), %a1
        adda.l  #WORK_VBL_AREA_OFF, %a1
        movea.l VBL_AQ_BASE(%a1), %a0
        adda.w  VBL_AQ_WR(%a1), %a0
        /* read_exact takes a long. The upper half of d0 used to be whatever _Delay left there, which is Ticks >> 16:
         * zero for the Mac's first 18 minutes, after that the read ran 64 KB past the sound buffer and over this
         * program's own variables (found 2026-12-21). */
        moveq   #0, %d0
        move.w  H_AUDIO_BYTES(%a5), %d0
        bsr     read_exact
        tst.w   %d0
        beq.s   audio_tick_ok
        /* EOF or read error � fall through to loop restart rather than
         * spinning. d0=1 is soft EOF, anything else is a disk error but
         * we still try to recover by re-opening the media. */
        bra     loop_restart
audio_tick_ok:
        /* Frontmost state is cached in V_IS_FRONTMOST and only
         * refreshed on activate/deactivate and osEvt suspend/resume
         * events in process_events, so the hot tick path avoids the
         * FrontWindow A-trap. */
        move.w  V_IS_FRONTMOST(%a5), %d5
        movea.l V_WORK_PTR(%a5), %a1
        adda.l  #WORK_VBL_AREA_OFF, %a1
        tst.w   %d5
        bne.s   audio_foreground
        movea.l VBL_AQ_BASE(%a1), %a0                   /* in the background: this slot is silence */
        adda.w  VBL_AQ_WR(%a1), %a0
        move.w  #AQ_SLOT_BYTES-1, %d0
audio_bg_fill:
        move.b  #0x80, (%a0)+
        dbf     %d0, audio_bg_fill
audio_foreground:
        move.w  VBL_AQ_WR(%a1), %d0
        addi.w  #AQ_SLOT_BYTES, %d0
        cmpi.w  #AQ_SIZE, %d0
        bcs.s   audio_wr_ok
        clr.w   %d0
audio_wr_ok:
        move.w  %d0, VBL_AQ_WR(%a1)
        addq.w  #1, VBL_AQ_COUNT(%a1)                   /* one instruction: the VBL task cannot come in between */

        /* Spread the per-video-frame decode across ALL ticks of the
         * frame (frame_ticks = 60/fps) so each tick only carries
         * rb*h/frame_ticks bytes of decode work. At 15 fps that's
         * ~1,350 bytes per tick = ~3 ms of 68k work — trivially fits
         * inside a 16.6 ms Mac VBL.
         *
         *   frame_mod == 0          → read compressed chunk + decode chunk 0
         *   frame_mod == 1..N-2     → decode chunk
         *   frame_mod == N-1        → decode last chunk + blit
         *
         * Decoder state (input cursor, output cursor, budget residual)
         * lives inside V_WORK_PTR at WORK_STATE_* offsets to avoid the
         * IOPB-overlap bug that A5-relative globals risked. */
        move.w  V_FRAME_MOD(%a5), %d0
        tst.w   %d0
        bne.s   video_continue_decode

        /* frame_mod == 0: first chunk of a new frame — read from disk
         * first to populate the compressed buffer, then decode the
         * first chunk. */
        bsr     read_video_frame
        tst.w   %d0
        bne     loop_restart                   /* EOF/error */

video_continue_decode:
        /* Two ticks a frame (30 pictures a second, 2026-12-21): the whole frame is decoded in the first tick and the
         * second one only copies it to the screen. Half the decode plus the copy in one tick took longer than a tick
         * at 512x384, and every such tick cost a whole extra one. */
        cmpi.w  #2, H_FRAME_TICKS(%a5)
        bne.s   vcd_split
        tst.w   V_FRAME_MOD(%a5)
        bne.s   vcd_done
        bsr     decode_frame_chunk
vcd_split:
        bsr     decode_frame_chunk
vcd_done:

        /* Last chunk of the frame? If so, blit the fully-decoded
         * scratch to the window. */
        move.w  V_FRAME_MOD(%a5), %d0
        move.w  H_FRAME_TICKS(%a5), %d1
        subq.w  #1, %d1
        cmp.w   %d1, %d0
        bne.s   skip_video
        tst.w   %d5
        beq.s   skip_video                     /* backgrounded: don't paint */
        /* Sound first (2026-12-21): when the sound queue is down to three ticks the main loop is behind, and this
         * frame is not copied to the screen (the decode above still happened: frames are differences). The next
         * frame shows everything. In the busiest scenes of the 512x384 film that is a few frames in a hundred;
         * without it the queue ran dry there about once every 3 s. */
        movea.l V_WORK_PTR(%a5), %a0
        adda.l  #WORK_VBL_AREA_OFF, %a0
        cmpi.w  #3, VBL_AQ_COUNT(%a0)
        bhi.s   video_show
        addq.l  #1, VBL_STALL_COUNT(%a0)       /* frames not shown */
        bra.s   skip_video
video_show:
        bsr     blit_scratch_to_window

skip_video:
        move.w  V_FRAME_MOD(%a5), %d0
        addq.w  #1, %d0
        cmp.w   H_FRAME_TICKS(%a5), %d0
        bcs.s   frame_mod_ok
        clr.w   %d0
frame_mod_ok:
        move.w  %d0, V_FRAME_MOD(%a5)
        addq.w  #1, V_TICK(%a5)
        /* Pace on the sound queue (2026-12-21): go on to the next tick while it has room, wait a tick when it is
         * full. The VBL task takes one slot every 1/60 s, so the film keeps exact time by the sound, and a tick
         * that runs long is made up by the next ones. (Before: _Delay 1 after every tick, which turned each long
         * tick into a whole lost one: 43-50 ticks a second at 512x384.) */
pace_wait:
        movea.l V_WORK_PTR(%a5), %a0
        adda.l  #WORK_VBL_AREA_OFF, %a0
        cmpi.w  #AQ_SLOTS, VBL_AQ_COUNT(%a0)
        bcs     tick_loop
        movea.l #1, %a0
        .short  TRAP_DELAY
        bra.s   pace_wait

/****** Raw films (version 3, 2026-12-21) ******************************
 * No compression: the file is a 512-byte header block
 * and then one record a frame, every one WORK_RAW_REC bytes: the frame, the frame's ticks of sound, padding. One
 * read of the disk driver brings a record to the start of the work area, where the frame is at once the "scratch"
 * frame the screen copy takes; the sound goes into the queue. Every frame costs the same, whatever is in it. */
raw_loop:
        bsr     diag_sample_tick
        movea.l V_WORK_PTR(%a5), %a0
        moveq   #0, %d0
        move.w  H_FRAME_TICKS(%a5), %d0
        subq.l  #1, %d0
        add.l   %d0, WORK_DIAG_TICKS(%a0)       /* that counter is in ticks */

        move.w  V_TICK(%a5), %d0                /* events every fourth frame */
        andi.w  #7, %d0
        bne.s   raw_no_events
        bsr     process_events
raw_no_events:
        move.w  V_TICK(%a5), %d0
        cmp.w   H_TOTAL_TICKS(%a5), %d0
        bcs.s   raw_wait
        clr.w   V_TICK(%a5)                     /* end of the film: from the top */
raw_wait:
        /* room in the sound queue for this frame's ticks? */
        movea.l V_WORK_PTR(%a5), %a1
        adda.l  #WORK_VBL_AREA_OFF, %a1
        move.w  VBL_AQ_COUNT(%a1), %d0
        add.w   H_FRAME_TICKS(%a5), %d0
        cmpi.w  #AQ_SLOTS, %d0
        bls.s   raw_read
        movea.l #1, %a0
        .short  TRAP_DELAY
        bra.s   raw_wait
raw_read:
        bsr     raw_read_record
        tst.w   %d0
        beq.s   raw_have
        movea.l #2, %a0                         /* a read failed: let go for a moment, try the same frame again */
        .short  TRAP_DELAY
        bra     raw_loop
raw_have:
        /* the frame's ticks of sound into the queue */
        move.w  H_FRAME_TICKS(%a5), %d4
        subq.w  #1, %d4
        movea.l V_WORK_PTR(%a5), %a2
        moveq   #0, %d0
        move.w  V_FRAME_SIZE(%a5), %d0
        adda.l  %d0, %a2                        /* the sound in the record */
raw_sound:
        movea.l V_WORK_PTR(%a5), %a1
        adda.l  #WORK_VBL_AREA_OFF, %a1
        movea.l VBL_AQ_BASE(%a1), %a0
        adda.w  VBL_AQ_WR(%a1), %a0
        move.w  #AQ_SLOT_BYTES-1, %d0
        tst.w   V_IS_FRONTMOST(%a5)
        beq.s   raw_sound_quiet
raw_sound_copy:
        move.b  (%a2)+, (%a0)+
        dbf     %d0, raw_sound_copy
        bra.s   raw_sound_put
raw_sound_quiet:
        move.b  #0x80, (%a0)+                   /* in the background: silence */
        addq.l  #1, %a2
        dbf     %d0, raw_sound_quiet
raw_sound_put:
        move.w  VBL_AQ_WR(%a1), %d0
        addi.w  #AQ_SLOT_BYTES, %d0
        cmpi.w  #AQ_SIZE, %d0
        bcs.s   raw_wr_ok
        clr.w   %d0
raw_wr_ok:
        move.w  %d0, VBL_AQ_WR(%a1)
        addq.w  #1, VBL_AQ_COUNT(%a1)
        dbf     %d4, raw_sound

        /* the picture, unless in the background or the sound queue is low (sound first) */
        tst.w   V_IS_FRONTMOST(%a5)
        beq.s   raw_next
        cmpi.w  #3, VBL_AQ_COUNT(%a1)
        bhi.s   raw_show
        addq.l  #1, VBL_STALL_COUNT(%a1)
        bra.s   raw_next
raw_show:
        bsr     blit_scratch_to_window
raw_next:
        move.w  H_FRAME_TICKS(%a5), %d0
        add.w   %d0, V_TICK(%a5)
        bra     raw_loop

/* Read the record of the frame V_TICK is in to the start of the work area. d0 = 0 if all of it came. */
raw_read_record:
        movem.l %d1-%d3/%a0-%a2, -(%sp)
        bsr     clear_iopb
        lea     IOPB(%a5), %a0
        movea.l V_WORK_PTR(%a5), %a2
        moveq   #0, %d1
        move.w  V_TICK(%a5), %d1
        divu.w  H_FRAME_TICKS(%a5), %d1
        andi.l  #0x0000ffff, %d1                /* frame number */
        move.l  WORK_RAW_REC(%a2), %d2
        mulu.w  %d2, %d1                        /* its record's place among the records */
        addi.l  #512, %d1                       /* after the header's block */
        move.l  %a2, PB_IOBUFFER(%a0)
        move.l  %d2, PB_IOREQCOUNT(%a0)
        move.w  #1, PB_IOPOSMODE(%a0)           /* fsFromStart */
        tst.w   WORK_DM_VALID(%a2)
        beq.s   rrr_file
        move.w  WORK_DM_REFNUM(%a2), PB_IOREFNUM(%a0)   /* straight from the disk driver */
        move.w  WORK_DM_DRIVENUM(%a2), PB_IOVREFNUM(%a0)
        add.l   WORK_DM_DISK_START(%a2), %d1
        bra.s   rrr_go
rrr_file:
        move.w  V_REFNUM(%a5), PB_IOREFNUM(%a0)
rrr_go:
        move.l  %d1, PB_IOPOSOFFSET(%a0)
        .short  TRAP_READ
        cmp.l   PB_IOACTCOUNT(%a0), %d2
        beq.s   rrr_ok
        moveq   #1, %d0
        bra.s   rrr_done
rrr_ok:
        clr.w   %d0
rrr_done:
        movem.l (%sp)+, %d1-%d3/%a0-%a2
        rts

fatal_spin:
        .short  TRAP_GDB
spin:
        bra.s   spin

setup_menus:
        movem.l %d0/%a0, -(%sp)

        .short  TRAP_CLEARMENUBAR

        clr.l   -(%sp)
        move.w  #MENU_FILE_ID, -(%sp)
        .short  TRAP_GETMENU
        move.l  (%sp)+, %a0
        move.l  %a0, -(%sp)
        move.w  #0, -(%sp)
        .short  TRAP_INSERTMENU

        .short  TRAP_DRAWMENUBAR

        movem.l (%sp)+, %d0/%a0
        rts

layout_static_window:
        movem.l %d0-%d2, -(%sp)

        move.w  #SCREEN_ROWBYTES, %d2
        move.w  H_ROWBYTES(%a5), %d0
        addi.w  #WINDOW_SIDE_BYTES * 2, %d0
        sub.w   %d0, %d2
        asr.w   #1, %d2
        addi.w  #WINDOW_SIDE_BYTES, %d2
        move.w  %d2, V_LEFT_MARGIN(%a5)

        move.w  H_HEIGHT(%a5), %d0
        addi.w  #WINDOW_TITLE_HEIGHT + WINDOW_BOTTOM_BORDER, %d0
        move.w  #SCREEN_HEIGHT - MENU_BAR_HEIGHT, %d2
        sub.w   %d0, %d2
        asr.w   #1, %d2
        addi.w  #MENU_BAR_HEIGHT + WINDOW_TITLE_HEIGHT, %d2
        move.w  %d2, V_TOP_MARGIN(%a5)

        movem.l (%sp)+, %d0-%d2
        rts

draw_window_chrome:
        movem.l %d0-%d7/%a0-%a2, -(%sp)

        move.w  V_TOP_MARGIN(%a5), %d7
        subi.w  #WINDOW_TITLE_HEIGHT, %d7
        mulu.w  #SCREEN_ROWBYTES, %d7
        add.l   LM_SCRNBASE, %d7
        movea.l %d7, %a0
        move.w  V_LEFT_MARGIN(%a5), %d0
        subq.w  #WINDOW_SIDE_BYTES, %d0
        adda.w  %d0, %a0

        move.w  H_ROWBYTES(%a5), %d4
        addi.w  #WINDOW_SIDE_BYTES * 2, %d4
        move.w  #SCREEN_ROWBYTES, %d5
        sub.w   %d4, %d5

        moveq   #-1, %d0
        move.w  %d4, %d6
        subq.w  #1, %d6
dw_top_border:
        move.b  %d0, (%a0)+
        dbf     %d6, dw_top_border

        move.w  #WINDOW_TITLE_HEIGHT-2, %d7
dw_title_rows:
        adda.w  %d5, %a0
        move.b  #0xff, (%a0)+
        move.w  %d4, %d6
        subq.w  #3, %d6
dw_title_inner:
        move.b  #0xff, (%a0)+
        dbf     %d6, dw_title_inner
        move.b  #0xff, (%a0)+
        dbf     %d7, dw_title_rows

        adda.w  %d5, %a0
        moveq   #-1, %d0
        move.w  %d4, %d6
        subq.w  #1, %d6
dw_title_sep:
        move.b  %d0, (%a0)+
        dbf     %d6, dw_title_sep

        move.w  H_HEIGHT(%a5), %d7
        subq.w  #1, %d7
dw_content_rows:
        adda.w  %d5, %a0
        move.b  #0xff, (%a0)+
        move.w  H_ROWBYTES(%a5), %d6
        subq.w  #1, %d6
dw_content_inner:
        clr.b   (%a0)+
        dbf     %d6, dw_content_inner
        move.b  #0xff, (%a0)+
        dbf     %d7, dw_content_rows

        adda.w  %d5, %a0
        moveq   #-1, %d0
        move.w  %d4, %d6
        subq.w  #1, %d6
dw_bottom_border:
        move.b  %d0, (%a0)+
        dbf     %d6, dw_bottom_border

        movem.l (%sp)+, %d0-%d7/%a0-%a2
        rts

/****** Window creation ***********************************************/

/* NewWindow(nil, &bounds, "\pBad Apple", true, documentProc, -1L, true, 0)
 *
 * The content rectangle is sized to match what the media declares
 * (H_WIDTH x H_HEIGHT) and centered near the top of the desktop
 * leaving the menu bar alone. If the media is too big for the screen
 * we clamp the content to fit — the player supports at most the
 * scratch frame size (16 KB, ~400x300 monochrome). */
create_window:
        movem.l %d0-%d7/%a0-%a2, -(%sp)

        /* Compute content-rect fields: top(d4), left(d2), bottom(d5),
         * right(d3). Centered horizontally; top fixed below the menu
         * bar so the window's title bar stays on-screen. */
        move.w  H_WIDTH(%a5), %d0
        addi.w  #CONTENT_PAD_X_PIXELS * 2, %d0
        move.w  H_HEIGHT(%a5), %d1
        addi.w  #CONTENT_PAD_TOP + CONTENT_PAD_BOTTOM, %d1

        move.w  #SCREEN_WIDTH - 120, %d2
        sub.w   %d0, %d2                        /* left */
        cmpi.w  #40, %d2
        bge.s   cw_left_ok
        move.w  #40, %d2
cw_left_ok:
        move.w  %d2, %d3
        add.w   %d0, %d3                        /* right */

        move.w  #120, %d4                       /* top */
        move.w  %d4, %d5
        add.w   %d1, %d5                        /* bottom */

        move.w  %d4, V_DRAGBOUNDS(%a5)          /* top */
        move.w  %d2, V_DRAGBOUNDS+2(%a5)        /* left */
        move.w  %d5, V_DRAGBOUNDS+4(%a5)        /* bottom */
        move.w  %d3, V_DRAGBOUNDS+6(%a5)        /* right */
        addi.w  #CONTENT_PAD_TOP, %d4
        move.w  %d4, V_TOP_MARGIN(%a5)
        addi.w  #CONTENT_PAD_X_PIXELS, %d2
        lsr.w   #3, %d2
        move.w  %d2, V_LEFT_MARGIN(%a5)

        clr.l   -(%sp)                          /* result slot */
        clr.l   -(%sp)                          /* wStorage = nil */
        pea     V_DRAGBOUNDS(%a5)               /* boundsRect */
        pea     window_title(%pc)               /* title */
        move.w  #0x0100, -(%sp)                 /* visible = true */
        move.w  #DOCUMENT_PROC, -(%sp)          /* procID */
        move.l  #-1, -(%sp)                     /* behind = front */
        move.w  #0x0100, -(%sp)                 /* goAwayFlag = true */
        clr.l   -(%sp)                          /* refCon */
        .short  TRAP_NEWWINDOW
        move.l  (%sp)+, V_WP(%a5)

        movem.l (%sp)+, %d0-%d7/%a0-%a2
        rts

window_title:
        .byte   9
        .ascii  "Bad Apple"
        .align  2

/****** Content origin tracking ***************************************/

/* After NewWindow or DragWindow, read the window's current content
 * region top-left. The patched runtime reports the horizontal origin
 * in the same byte-oriented coordinate space the direct blitter uses,
 * so we only snap via MoveWindow when needed and then cache the raw
 * left value unchanged.
 */
update_content_origin:
        movem.l %d0-%d3/%a0-%a1, -(%sp)

        movea.l V_WP(%a5), %a0
        movea.l WR_CONTRGN(%a0), %a1
        movea.l (%a1), %a1
        move.w  RGN_BBOX_TOP(%a1), %d1
        move.w  RGN_BBOX_LEFT(%a1), %d0


        /* Round content_left DOWN to the nearest 8-pixel boundary so
         * our byte-aligned blit writes whole bytes. Up to 7 px of
         * horizontal slop is absorbed by CONTENT_PAD_X_PIXELS. */
        andi.w  #0xfff8, %d0

        addi.w  #CONTENT_PAD_TOP, %d1
        move.w  %d1, V_TOP_MARGIN(%a5)
        addi.w  #CONTENT_PAD_X_PIXELS, %d0
        lsr.w   #3, %d0
        move.w  %d0, V_LEFT_MARGIN(%a5)

        movem.l (%sp)+, %d0-%d3/%a0-%a1
        rts

/****** Event processing **********************************************/

/* Drain all pending events before the next decode tick. We only own a
 * single document window, so the dispatch stays small: menu picks, drag
 * or close, select-on-content, and update events that repaint the
 * current frame into the content region.
 */

/* diag_sample_tick: called at the top of every tick_loop iteration.
 * Reads low-mem TickCount ($16A), computes delta since previous sample,
 * and updates the diagnostic counters inside V_WORK_PTR. A delta of 1
 * means the previous tick finished exactly in one Mac VBL (ideal).
 * Delta > 1 means the tick stretched — either decode overran the VBL
 * or a non-decode overhead (file I/O, process_events, host-side
 * stall) blew the budget.
 */
diag_sample_tick:
        movem.l %d0-%d2/%a0-%a1, -(%sp)
        movea.l V_WORK_PTR(%a5), %a0
        move.l  #0x16a, %a1                     /* LM_TickCount */
        move.l  (%a1), %d0                      /* d0 = current TickCount */
        addq.l  #1, WORK_DIAG_TICKS(%a0)
        move.l  WORK_DIAG_PREV_TC(%a0), %d1     /* d1 = TickCount at prev sample */
        move.l  %d0, WORK_DIAG_PREV_TC(%a0)     /* save for next time */
        tst.l   %d1
        beq.s   dst_first_call                  /* skip delta check on 1st call */
        sub.l   %d1, %d0                        /* d0 = delta ticks since prev */
        cmpi.l  #1, %d0
        bls.s   dst_record_max                  /* delta <= 1 is on time */
        addq.l  #1, WORK_DIAG_OVERRUNS(%a0)
        /* Bump the histogram bucket for CURRENT frame_mod. This tells
         * us whether overruns cluster at tick 0 (file I/O) vs decode
         * ticks vs the blit tick. */
        moveq   #0, %d2
        move.w  V_FRAME_MOD(%a5), %d2
        andi.l  #7, %d2                         /* clamp to 0..7 (8 slots) */
        lsl.l   #2, %d2                         /* × 4 bytes per long */
        lea     WORK_DIAG_OVERRUN_HIST(%a0), %a1
        adda.l  %d2, %a1
        addq.l  #1, (%a1)
dst_record_max:
        cmp.w   WORK_DIAG_MAX_DELTA(%a0), %d0
        bls.s   dst_done
        move.w  %d0, WORK_DIAG_MAX_DELTA(%a0)
dst_done:
dst_first_call:
        movem.l (%sp)+, %d0-%d2/%a0-%a1
        rts

process_events:
        movem.l %d0-%d3/%a0-%a1, -(%sp)
        suba.l  #16, %sp
        clr.w   -(%sp)
        move.w  #-1, -(%sp)
        pea     4(%sp)
        .short  TRAP_GETNEXTEVENT
        move.w  (%sp)+, %d0
        tst.w   %d0
        beq     pe_done
        move.w  (%sp), %d1
        move.l  2(%sp), %d3                       /* message */
        move.l  10(%sp), %d2                      /* where (Point v:h) */
        move.l  %d2, V_EVT_WHERE(%a5)             /* save — A-traps clobber d2 */
        adda.l  #16, %sp

        cmpi.w  #EVT_MOUSEDOWN, %d1
        beq     pe_mouse_down
        cmpi.w  #EVT_ACTIVATE, %d1
        beq     pe_activate
        cmpi.w  #EVT_OSEVT, %d1
        beq     pe_osevt
        cmpi.w  #EVT_UPDATE, %d1
        bne     pe_exit
        cmp.l   V_WP(%a5), %d3
        bne     pe_exit
        move.l  V_WP(%a5), -(%sp)
        .short  TRAP_BEGINUPDATE
        bsr     paint_window_pad                /* repaint pad on update */
        bsr     blit_scratch_to_window
        move.l  V_WP(%a5), -(%sp)
        .short  TRAP_ENDUPDATE
        bra     pe_exit

/* Activate/deactivate event for our window: refresh V_IS_FRONTMOST
 * so the tick_loop hot path doesn't have to call FrontWindow every
 * tick (the Toolbox trap eats our 68 k budget on slower hosts). */
pe_activate:
        cmp.l   V_WP(%a5), %d3
        bne     pe_exit
        bsr     is_frontmost
        move.w  %d0, V_IS_FRONTMOST(%a5)
        bra     pe_exit

/* MultiFinder osEvt — sent when another app is activated (suspend)
 * or we're brought back (resume). Message high byte 0x01 marks it
 * as a suspendResumeMessage; low bit of message is 1 for resume,
 * 0 for suspend. ActivateEvt alone doesn't cover this case: clicking
 * in a different app's window or on Finder's desktop sends ONLY the
 * osEvt, no deactivateEvt, so V_IS_FRONTMOST would otherwise stay
 * stale and the tick_loop would keep writing real audio into
 * SoundBase while we're actually backgrounded. */
pe_osevt:
        move.l  %d3, %d0
        andi.l  #0xff000000, %d0
        cmpi.l  #OSEVT_SUSPENDRESUME_HIGH, %d0
        bne     pe_exit
        /* Check resume bit. 0 = suspend, 1 = resume. */
        btst    #0, %d3
        beq.s   pe_suspend
        /* Resume: back to foreground. */
        move.w  #1, V_IS_FRONTMOST(%a5)
        bra     pe_exit
pe_suspend:
        clr.w   V_IS_FRONTMOST(%a5)
        bra     pe_exit

pe_mouse_down:
        clr.l   V_WHICHWIN(%a5)
        clr.w   -(%sp)
        move.l  %d2, -(%sp)
        pea     V_WHICHWIN(%a5)
        .short  TRAP_FINDWINDOW
        move.w  (%sp)+, %d0
        ext.l   %d0
        movea.l V_WHICHWIN(%a5), %a0
        .short  TRAP_GDB
        cmpi.w  #IN_MENUBAR, %d0
        beq     pe_menubar
        movea.l V_WHICHWIN(%a5), %a0
        cmpa.l  V_WP(%a5), %a0
        bne     pe_exit

        cmpi.w  #IN_CONTENT, %d0
        beq.s   pe_content
        cmpi.w  #IN_DRAG, %d0
        beq.s   pe_drag
        cmpi.w  #IN_GOAWAY, %d0
        beq     pe_close
        bra     pe_exit

pe_menubar:
        clr.l   -(%sp)
        move.l  V_EVT_WHERE(%a5), -(%sp)
        .short  TRAP_MENUSELECT
        move.l  (%sp)+, %d3              /* d3 preserved by traps */
        move.w  #0, -(%sp)
        .short  TRAP_HILITEMENU
        move.l  %d3, %d0
        swap    %d0
        cmpi.w  #MENU_FILE_ID, %d0
        bne     pe_exit
        move.w  %d3, %d0
        cmpi.w  #1, %d0
        bne     pe_exit
        bsr     remove_audio_vbl
        .short  TRAP_EXITTOSHELL
        bra     pe_restore

pe_content:
        move.l  V_WP(%a5), -(%sp)
        .short  TRAP_SELECTWINDOW
        bra.s   pe_exit

pe_drag:
        move.w  #20, V_DRAGBOUNDS(%a5)
        move.w  #4, V_DRAGBOUNDS+2(%a5)
        move.w  #596, V_DRAGBOUNDS+4(%a5)
        move.w  #796, V_DRAGBOUNDS+6(%a5)
        /* Remember current blit origin so we can erase the stale
         * video at the old position once the drag finishes. */
        move.w  V_TOP_MARGIN(%a5), V_OLD_TOP_MARGIN(%a5)
        move.w  V_LEFT_MARGIN(%a5), V_OLD_LEFT_MARGIN(%a5)
        /* DragWindow is modal — our tick_loop stops running for the
         * duration of the drag, so whatever was last in the sound
         * buffer would loop forever. Fill SoundBase with silence so
         * the Mac Plus DMA plays nothing during the drag. */
        bsr     fill_sound_silence
        move.l  V_WP(%a5), -(%sp)
        move.l  V_EVT_WHERE(%a5), -(%sp)        /* startPt (d2 was clobbered) */
        pea     V_DRAGBOUNDS(%a5)
        .short  TRAP_DRAGWINDOW
        bsr     update_content_origin
        /* If the window moved, paint over the old blit rectangle so
         * our stale video pixels don't get left behind on whatever
         * was uncovered (usually Finder). */
        move.w  V_OLD_TOP_MARGIN(%a5), %d0
        cmp.w   V_TOP_MARGIN(%a5), %d0
        bne.s   pe_drag_erase_old
        move.w  V_OLD_LEFT_MARGIN(%a5), %d0
        cmp.w   V_LEFT_MARGIN(%a5), %d0
        beq.s   pe_drag_noerase
pe_drag_erase_old:
        bsr     erase_old_blit_rect
pe_drag_noerase:
        bsr     paint_window_pad                /* refresh pad at new pos */
        bsr     blit_scratch_to_window
        bra     pe_exit

pe_close:
        bsr     remove_audio_vbl
        .short  TRAP_EXITTOSHELL
        bra.s   pe_restore

pe_done:
        adda.l  #16, %sp
pe_exit:
pe_restore:
        movem.l (%sp)+, %d0-%d3/%a0-%a1
        rts

/****** File I/O ******************************************************/

open_media:
        bsr     clear_iopb
        lea     IOPB(%a5), %a0
        lea     media_name(%pc), %a1
        move.l  %a1, PB_IONAMEPTR(%a0)
        clr.w   PB_IOVREFNUM(%a0)
        clr.b   PB_IOVERSNUM(%a0)
        move.b  #1, PB_IOPERMSSN(%a0)
        .short  TRAP_OPEN
        move.w  %d0, V_FILEERR(%a5)
        tst.w   %d0
        bne.s   open_done
        move.w  PB_IOREFNUM(%a0), %d0
        move.w  %d0, V_REFNUM(%a5)
        clr.l   V_COUNT(%a5)
        bsr     reset_read_cache
        bsr     init_device_manager
        clr.w   %d0
open_done:
        rts

/* Capture the .Sony driver refNum + drive number + absolute-disk-byte
 * offset of the open media file's first byte. Once populated,
 * refill_read_cache issues _PBRead directly on the .Sony driver,
 * bypassing File Manager's catalog and extent code paths. Requires
 * V_REFNUM to be a valid File Manager refNum (set by open_media).
 * Assumes the file's entire length fits within its first extent —
 * only that extent's start is needed for a linear scan; if the file
 * were fragmented we'd need to walk fcbExtRec, which build_system7_
 * image.py doesn't produce. Leaves WORK_DM_VALID nonzero on success;
 * if init fails we leave WORK_DM_VALID=0 and refill falls back to the
 * File Manager path. */
init_device_manager:
        movem.l %d0-%d3/%a0-%a2, -(%sp)
        movea.l V_WORK_PTR(%a5), %a2
        clr.w   WORK_DM_VALID(%a2)
        /* a0 = FCB for V_REFNUM */
        movea.l LM_FCBSPTR, %a0
        move.l  %a0, %d0
        tst.l   %d0
        beq     init_dm_fail
        move.w  V_REFNUM(%a5), %d0
        ext.l   %d0
        adda.l  %d0, %a0
        /* a1 = VCB */
        movea.l FCB_VPTR(%a0), %a1
        move.l  %a1, %d0
        tst.l   %d0
        beq     init_dm_fail
        /* sectors-per-ablk = alBlkSiz / 512 (alBlkSiz is always a 512
         * multiple on HFS, so truncating div is exact). */
        move.l  VCB_ALBLKSIZ(%a1), %d1
        lsr.l   #8, %d1
        lsr.l   #1, %d1
        /* d0 = ext0_startBlk * sectors-per-ablk */
        clr.l   %d0
        move.w  FCB_EXT0_START(%a0), %d0
        mulu.w  %d1, %d0
        /* + drAlBlSt */
        clr.l   %d2
        move.w  VCB_ALBLST(%a1), %d2
        add.l   %d2, %d0
        /* * 512 → bytes */
        lsl.l   #8, %d0
        lsl.l   #1, %d0
        move.l  %d0, WORK_DM_DISK_START(%a2)
        move.w  VCB_DREFNUM(%a1), WORK_DM_REFNUM(%a2)
        move.w  VCB_DRVNUM(%a1), WORK_DM_DRIVENUM(%a2)
        move.w  #1, WORK_DM_VALID(%a2)
init_dm_fail:
        movem.l (%sp)+, %d0-%d3/%a0-%a2
        rts

close_media:
        bsr     clear_iopb
        lea     IOPB(%a5), %a0
        move.w  V_REFNUM(%a5), PB_IOREFNUM(%a0)
        .short  TRAP_CLOSE
        rts

read_exact:
        move.l  %d0, %d3
        movea.l %a0, %a1
read_exact_loop:
        tst.l   %d3
        beq.s   read_exact_ok
        move.l  V_CACHE_END(%a5), %d1
        sub.l   V_CACHE_POS(%a5), %d1
        bgt.s   read_exact_have
        bsr     refill_read_cache
        tst.w   %d0
        bne.s   read_done
        bra.s   read_exact_loop
read_exact_have:
        cmp.l   %d3, %d1
        bls.s   read_exact_copy
        move.l  %d3, %d1
read_exact_copy:
        movea.l V_WORK_PTR(%a5), %a0
        adda.l  #WORK_FILE_CACHE_OFF, %a0
        adda.l  V_CACHE_POS(%a5), %a0
        move.l  %d1, %d2
        lsr.l   #2, %d2
        beq.s   read_exact_tail
read_exact_long_loop:
        move.l  (%a0)+, (%a1)+
        subq.l  #1, %d2
        bne.s   read_exact_long_loop
read_exact_tail:
        move.l  %d1, %d2
        andi.l  #3, %d2
        beq.s   read_exact_advance
read_exact_byte_loop:
        move.b  (%a0)+, (%a1)+
        subq.l  #1, %d2
        bne.s   read_exact_byte_loop
read_exact_advance:
        add.l   %d1, V_CACHE_POS(%a5)
        sub.l   %d1, %d3
        bra.s   read_exact_loop
read_exact_ok:
        clr.w   %d0
read_done:
        rts

reset_read_cache:
        clr.l   V_CACHE_POS(%a5)
        clr.l   V_CACHE_END(%a5)
        rts

refill_read_cache:
        movem.l %d1-%d2/%a0-%a2, -(%sp)
        movea.l V_WORK_PTR(%a5), %a1
        adda.l  #WORK_FILE_CACHE_OFF, %a1
        bsr     clear_iopb
        lea     IOPB(%a5), %a0
        movea.l V_WORK_PTR(%a5), %a2
        tst.w   WORK_DM_VALID(%a2)
        beq.s   refill_fm_path
        /* Device Manager direct-read path: refill the cache by calling
         * .Sony's Prime routine directly, bypassing the File Manager
         * catalog/extent lookups that normally fire inside _Read. */
        move.w  WORK_DM_REFNUM(%a2), PB_IOREFNUM(%a0)
        move.w  WORK_DM_DRIVENUM(%a2), PB_IOVREFNUM(%a0)
        move.l  %a1, PB_IOBUFFER(%a0)
        move.l  #FILE_CACHE_SIZE, PB_IOREQCOUNT(%a0)
        move.w  #1, PB_IOPOSMODE(%a0)
        move.l  WORK_DM_DISK_START(%a2), %d2
        add.l   V_COUNT(%a5), %d2
        move.l  %d2, PB_IOPOSOFFSET(%a0)
        .short  TRAP_READ
        bra.s   refill_after_trap
refill_fm_path:
        move.w  V_REFNUM(%a5), PB_IOREFNUM(%a0)
        move.l  %a1, PB_IOBUFFER(%a0)
        move.l  #FILE_CACHE_SIZE, PB_IOREQCOUNT(%a0)
        move.w  #1, PB_IOPOSMODE(%a0)
        move.l  V_COUNT(%a5), PB_IOPOSOFFSET(%a0)
        .short  TRAP_READ
refill_after_trap:
        /* PBRead returns eofErr (-39) with *partial* data in
         * ioActCount when the request crosses end-of-file. Treat any
         * nonzero ioActCount as a successful (short) read so we can
         * drain the last bytes of media before auto-looping; only flag
         * a hard failure if we got zero bytes AND a non-eofErr code. */
        move.l  PB_IOACTCOUNT(%a0), %d1
        tst.l   %d1
        beq.s   refill_read_cache_noact
        add.l   %d1, V_COUNT(%a5)
        clr.l   V_CACHE_POS(%a5)
        move.l  %d1, V_CACHE_END(%a5)
        clr.w   %d0
        bra.s   refill_read_cache_done
refill_read_cache_noact:
        /* No bytes available. Distinguish clean EOF from fatal. */
        clr.l   V_CACHE_POS(%a5)
        clr.l   V_CACHE_END(%a5)
        cmpi.w  #-39, %d0                       /* eofErr */
        beq.s   refill_read_cache_eof
        tst.w   %d0
        bne.s   refill_read_cache_done          /* keep original errno */
refill_read_cache_eof:
        moveq   #1, %d0
refill_read_cache_done:
        movem.l (%sp)+, %d1-%d2/%a0-%a2
        rts

clear_iopb:
        movem.l %d0-%d1/%a0, -(%sp)
        lea     IOPB(%a5), %a0
        moveq   #0, %d0
        moveq   #11, %d1
clear_iopb_loop:
        move.l  %d0, (%a0)+
        dbf     %d1, clear_iopb_loop
        clr.w   (%a0)
        movem.l (%sp)+, %d0-%d1/%a0
        rts

/****** Audio *********************************************************/

setup_audio_gate:
        /* Compact Mac sampled sound is only considered live when VIA PB7
         * is configured as an output and driven low. Preserve the other
         * RB bits (RTC controls / inputs) and just force the sound gate. */
        move.b  VIA_DDRB, %d0
        ori.b   #0x80, %d0
        move.b  %d0, VIA_DDRB
        move.b  VIA_RB, %d0
        andi.b  #0x7f, %d0
        move.b  %d0, VIA_RB
        rts

/* Until 2026-12-21 this program replaced _CompactMem, _PurgeMem and _ResrvMem with stubs that said "plenty of
 * memory" and never put the real ones back, to hide a 50 ms pause every few seconds. With the stubs in, anything
 * else that needed memory looked for it for ever: a click on the desktop while the film played froze the Mac in the
 * Memory Manager, and after the program had quit the three traps pointed into memory that was no longer
 * its own. Gone: the sound queue (AQ_SLOTS) rides out the pause instead. */

/* Install a VBL task that silences the Mac sound buffer whenever our
 * tick_loop has stalled. Needed because trap calls like _DragWindow
 * and _MenuSelect spin inside the 68k for 100s of ms without ever
 * yielding back to our tick_loop. During that stall our app is still
 * frontmost (V_IS_FRONTMOST stays 1) so the foreground audio path
 * does nothing defensive, and the Mac sound DMA keeps looping the
 * last 370-sample frame we wrote to SoundBase — user hears a tight
 * buzz-loop of whatever was playing when they clicked.
 *
 * The VBL task runs at the VBL interrupt level (priority 1) and is
 * NOT blocked by Toolbox traps that are busy on the application side.
 * It watches WORK_DIAG_TICKS (incremented once per tick_loop) and,
 * if no tick has run in the last 2 VBLs, overwrites SoundBase with
 * PCM midpoint so DMA plays silence. */
install_audio_silence_vbl:
        movem.l %d0-%d1/%a0-%a2, -(%sp)

        /* Compute absolute address of our VBL area. WORK_VBL_AREA_OFF
         * is > 32 KiB so use long-displacement adda.l (lea with a
         * 16-bit displacement would truncate on 68000). */
        movea.l V_WORK_PTR(%a5), %a0
        move.l  #WORK_VBL_AREA_OFF, %d0
        movea.l %a0, %a1
        adda.l  %d0, %a1                        /* a1 = &VBLTask */

        /* Initialise the VBLTask fields. qLink must be 0 so the OS
         * takes ownership of linkage. qType=1 (vType). vblCount=1 so
         * it fires on the next VBL. vblPhase=0. */
        clr.l   VBL_QLINK(%a1)
        move.w  #1, VBL_QTYPE(%a1)
        lea     audio_silence_vbl(%pc), %a2
        move.l  %a2, VBL_VBLADDR(%a1)
        move.w  #1, VBL_VBLCOUNT(%a1)
        clr.w   VBL_VBLPHASE(%a1)

        /* Seed heartbeat state. VBL_LAST_TICKS starts = 0; the first
         * VBL firing will see the first tick bump and keep quiet. */
        clr.l   VBL_LAST_TICKS(%a1)
        clr.l   VBL_STALL_COUNT(%a1)
        movea.l %a0, %a2
        adda.l  #WORK_AQ_OFF, %a2
        move.l  %a2, VBL_AQ_BASE(%a1)
        clr.w   VBL_AQ_RD(%a1)
        clr.w   VBL_AQ_WR(%a1)
        clr.w   VBL_AQ_COUNT(%a1)
        clr.l   VBL_AQ_UNDER(%a1)
        clr.w   VBL_AQ_STARTED(%a1)

        /* Cache absolute address of WORK_DIAG_TICKS so the VBL
         * handler doesn't need V_WORK_PTR (A5 isn't valid at
         * interrupt level). WORK_DIAG_TICKS may also exceed 16-bit
         * displacement on large images; use adda.l. */
        movea.l %a0, %a2
        move.l  #WORK_DIAG_TICKS, %d0
        adda.l  %d0, %a2
        move.l  %a2, VBL_DIAG_TICKS_ABS(%a1)

        /* Cache the SoundBase pointer. Read LM_SOUNDBASE ($266) and
         * fall back to SOUND_BASE if low-mem is zero at install time
         * (same pattern as fill_sound_silence). */
        move.l  LM_SOUNDBASE, %d0
        andi.l  #0x00ffffff, %d0
        bne.s   avbl_sb_ok
        move.l  LM_SCRNBASE, %d0
        add.l   #SOUND_FROM_SCREEN, %d0
avbl_sb_ok:
        move.l  %d0, VBL_SOUNDBASE_ABS(%a1)

        /* Install: _VInstall(VBLTaskPtr) — pointer in A0, returns
         * OSErr in D0. */
        movea.l %a1, %a0
        .short  TRAP_VINSTALL

        movem.l (%sp)+, %d0-%d1/%a0-%a2
        rts

/* VBL interrupt handler. Mac OS enters with A0 = pointer to our
 * VBLTask struct (= &VBL_QLINK). Interrupt rules: we can clobber
 * D0-D2/A0-A1 but must preserve everything else. A5 is NOT the
 * application's A5, so use absolute addresses cached in the VBL
 * task area. Must reload vblCount to keep firing. */
audio_silence_vbl:
        /* A0 -> VBL task struct. Every 1/60 s: the next slot of the sound queue goes into the Mac's sound buffer
         * (each byte twice: the buffer is 370 words, sound in the high byte); silence when the queue is empty. */
        movem.l %d0-%d2/%a1-%a2, -(%sp)
        move.w  #1, VBL_VBLCOUNT(%a0)           /* fire again next VBL */
        movea.l VBL_SOUNDBASE_ABS(%a0), %a2
        tst.w   VBL_AQ_COUNT(%a0)
        beq.s   asv_empty
        movea.l VBL_AQ_BASE(%a0), %a1
        adda.w  VBL_AQ_RD(%a0), %a1
        move.w  #AQ_SLOT_BYTES-1, %d2
asv_copy:
        move.b  (%a1)+, %d0
        move.b  %d0, (%a2)+
        move.b  %d0, (%a2)+
        dbf     %d2, asv_copy
        move.w  VBL_AQ_RD(%a0), %d0
        addi.w  #AQ_SLOT_BYTES, %d0
        cmpi.w  #AQ_SIZE, %d0
        bcs.s   asv_rd_ok
        clr.w   %d0
asv_rd_ok:
        move.w  %d0, VBL_AQ_RD(%a0)
        subq.w  #1, VBL_AQ_COUNT(%a0)
        move.w  #1, VBL_AQ_STARTED(%a0)
        bra.s   asv_done
asv_empty:
        tst.w   VBL_AQ_STARTED(%a0)
        beq.s   asv_silence
        addq.l  #1, VBL_AQ_UNDER(%a0)           /* the main loop fell more than the queue behind (a menu, a drag) */
asv_silence:
        move.w  #MAC_SOUND_FRAME_BYTES-1, %d2
        moveq   #-128, %d0                      /* 0x80 = PCM midpoint */
asv_sil_loop:
        move.b  %d0, (%a2)+
        dbf     %d2, asv_sil_loop
asv_done:
        movem.l (%sp)+, %d0-%d2/%a1-%a2
        rts

/* Take the VBL task out again before the program ends: it was left in the queue until 2026-12-21, running code in
 * memory the Mac had already given to something else. */
remove_audio_vbl:
        movea.l V_WORK_PTR(%a5), %a0
        adda.l  #WORK_VBL_AREA_OFF, %a0
        .short  0xA034                          /* _VRemove */
        bsr     fill_sound_silence
        movea.l V_WORK_PTR(%a5), %a0            /* the work area is in the system heap: give it back, or every run */
        .short  0xA01F                          /* _DisposPtr              leaves 48 KB behind */
        clr.l   V_WORK_PTR(%a5)
        rts

/* Fill SoundBase directly with PCM silence (0x80 at sample slots,
 * stride-2). Used before DragWindow so the sound DMA doesn't loop
 * the last decoded sample while our tick_loop is suspended. */
fill_sound_silence:
        movem.l %d0-%d1/%a0, -(%sp)
        move.l  LM_SOUNDBASE, %d0
        andi.l  #0x00ffffff, %d0
        bne.s   fss_base_ok
        move.l  LM_SCRNBASE, %d0
        add.l   #SOUND_FROM_SCREEN, %d0
fss_base_ok:
        movea.l %d0, %a0
        move.w  #MAC_SOUND_FRAME_BYTES-1, %d1    /* 740 bytes */
        moveq   #-128, %d0                      /* 0x80 midpoint */
fss_loop:
        move.b  %d0, (%a0)+
        dbf     %d1, fss_loop
        movem.l (%sp)+, %d0-%d1/%a0
        rts

/* Paint the Mac desktop 50% gray pattern (0xAA on even rows, 0x55
 * on odd rows) over the rectangle the previous blit wrote to. This
 * runs after DragWindow moves the window so our stale video pixels
 * at the old position don't hang over anything exposed underneath.
 * Gray matches the desktop bg outside any window; when the old area
 * overlaps Finder, Finder's update event paints its own content on
 * top on the next cooperative yield. */
erase_old_blit_rect:
        movem.l %d0-%d7/%a0, -(%sp)
        move.w  V_OLD_TOP_MARGIN(%a5), %d0
        subi.w  #CONTENT_PAD_TOP, %d0
        mulu.w  #SCREEN_ROWBYTES, %d0
        add.l   LM_SCRNBASE, %d0
        movea.l %d0, %a0
        move.w  V_OLD_LEFT_MARGIN(%a5), %d0
        subi.w  #CONTENT_PAD_X_BYTES, %d0
        adda.w  %d0, %a0

        move.w  H_HEIGHT(%a5), %d7
        addi.w  #CONTENT_PAD_TOP + CONTENT_PAD_BOTTOM, %d7
        subq.w  #1, %d7

        move.w  H_ROWBYTES(%a5), %d5
        addi.w  #CONTENT_PAD_X_BYTES * 2, %d5
        move.w  #SCREEN_ROWBYTES, %d6
        sub.w   %d5, %d6

        /* d3 alternates 0xAA / 0x55 each row; parity picks up from the
         * OLD top margin so our pattern aligns with the desktop's
         * dithered checkerboard. */
        move.w  V_OLD_TOP_MARGIN(%a5), %d0
        subi.w  #CONTENT_PAD_TOP, %d0
        andi.w  #1, %d0
        beq.s   eob_even
        moveq   #0x55, %d3
        bra.s   eob_prep
eob_even:
        moveq   #-86, %d3                 /* 0xAA sign-extended */
eob_prep:
eob_row:
        move.w  %d5, %d4
        subq.w  #1, %d4
eob_byte:
        move.b  %d3, (%a0)+
        dbf     %d4, eob_byte
        eori.b  #0xff, %d3                /* flip pattern for next row */
        adda.w  %d6, %a0
        dbf     %d7, eob_row
        movem.l (%sp)+, %d0-%d7/%a0
        rts

/* Returns d0.w = 1 when Bad Apple's window is the front window (so we
 * own audio/video output), 0 otherwise. Use TRAP_FRONTWINDOW (_A924)
 * to read the System 7 front window and compare to our own WindowPtr
 * saved in V_WP. */
is_frontmost:
        move.l  %a0, -(%sp)
        clr.l   -(%sp)
        .short  TRAP_FRONTWINDOW
        move.l  (%sp)+, %a0
        moveq   #0, %d0
        cmpa.l  V_WP(%a5), %a0
        bne.s   ifm_done
        moveq   #1, %d0
ifm_done:
        move.l  (%sp)+, %a0
        rts

/****** Video: decode to scratch ************************************/

clear_scratch_frame:
        movem.l %d0-%d1/%a0, -(%sp)
        movea.l V_WORK_PTR(%a5), %a0
        moveq   #0, %d0
        move.w  #VIDEO_FRAME_SIZE_MAX/4-1, %d1
csf_loop:
        move.l  %d0, (%a0)+
        dbf     %d1, csf_loop
        movem.l (%sp)+, %d0-%d1/%a0
        rts

read_video_frame:
        lea     VIDEO_LEN_BUF(%a5), %a0
        moveq   #2, %d0
        bsr     read_exact
        tst.w   %d0
        bne.s   rvf_done

        moveq   #0, %d0
        move.b  VIDEO_LEN_BUF(%a5), %d0
        lsl.w   #8, %d0
        move.b  VIDEO_LEN_BUF+1(%a5), %d0
        cmpi.w  #VIDEO_COMP_SIZE, %d0
        bls.s   rvf_len_ok
        moveq   #0, %d1
        move.w  V_TICK(%a5), %d1
        movea.l %d1, %a0
        .short  TRAP_GDB
        bra     fatal_spin
rvf_len_ok:
        bsr     get_video_comp_ptr
        move.w  %d0, %d4
        bsr     read_exact
        tst.w   %d0
        bne.s   rvf_done

        /* Initialize decoder state for the two-half split. The actual
         * decoding happens in decode_frame_half, called twice across
         * V_FRAME_MOD 0 and 1 so each half fits in one Mac VBL. */
        movea.l V_WORK_PTR(%a5), %a0            /* workspace base */
        movea.l %a0, %a1
        adda.l  #WORK_VIDEO_COMP_OFF, %a1       /* input cursor = comp */
        move.l  %a1, WORK_STATE_IN_PTR(%a0)
        move.l  %a0, WORK_STATE_OUT_PTR(%a0)    /* output = scratch base */
        clr.l   WORK_STATE_REMAINING(%a0)

        clr.w   %d0
rvf_done:
        rts

get_video_comp_ptr:
        movea.l V_WORK_PTR(%a5), %a0
        adda.l  #WORK_VIDEO_COMP_OFF, %a0
        rts

/* decode_frame_chunk: decode one N-th of the current frame's worth
 * of packbits-XOR bytes into scratch, where N = H_FRAME_TICKS. Called
 * once per tick during the decode phase of a video frame. The chunk
 * budget (rb*h / N) plus any residual from the previous chunk gives
 * the byte count for this call. After N calls, the full frame has
 * been decoded into scratch.
 *
 * Decoder state lives inside V_WORK_PTR at WORK_STATE_* offsets so
 * it's safely separated from the IOPB / A5 globals and survives
 * A-trap calls between ticks. */
/* Per-mod decode budget (bytes). mod=1 is pinned to process_events
 * and carries the 5-second SystemTask spike; the remaining mods do
 * standard decode. We tried (a) shrinking mod=1 decode to 500 bytes
 * and (b) zeroing it entirely, and neither reduced the overrun
 * count — confirming the expensive SystemTask event is >16.6 ms on
 * its own and cannot be absorbed into one VBL regardless of what
 * else the tick is doing. Going back to uniform 1600 bytes/mod
 * gives the cleanest decode pacing for the 49/50 ticks where
 * process_events is cheap. Σ = 1600×6 = 9600 = rb*h. */
        .equ    MOD_BUDGET_0,            1600
        .equ    MOD_BUDGET_1,            1600
        .equ    MOD_BUDGET_2,            1600
        .equ    MOD_BUDGET_3,            1600
        .equ    MOD_BUDGET_4,            1600
        .equ    MOD_BUDGET_5,            1600

mod_budget_table:
        .word   MOD_BUDGET_0
        .word   MOD_BUDGET_1
        .word   MOD_BUDGET_2
        .word   MOD_BUDGET_3
        .word   MOD_BUDGET_4
        .word   MOD_BUDGET_5

decode_frame_chunk:
        movem.l %d1-%d3/%a0-%a3, -(%sp)

        /* Select the per-tick chunk size. When H_FRAME_TICKS==6 (our
         * 320×240@10fps media), use the table; other fps values fall
         * through to the uniform split so media at 15/30 fps still
         * works without a re-profile. */
        cmpi.w  #6, H_FRAME_TICKS(%a5)
        bne.s   dfc_uniform_split
        moveq   #0, %d1
        move.w  V_FRAME_MOD(%a5), %d2
        andi.w  #7, %d2
        lsl.w   #1, %d2
        lea     mod_budget_table(%pc), %a0
        adda.w  %d2, %a0
        move.w  (%a0), %d1
        bra.s   dfc_budget_ready

dfc_uniform_split:
        /* d1.L = rb * h  */
        move.w  H_ROWBYTES(%a5), %d1
        mulu.w  H_HEIGHT(%a5), %d1

        /* Divide by H_FRAME_TICKS to get per-tick chunk size. */
        move.w  H_FRAME_TICKS(%a5), %d2
        divu.w  %d2, %d1
        andi.l  #0x0000ffff, %d1                /* keep only quotient; divu
                                                 * leaves remainder in high */

dfc_budget_ready:
        /* Add the residual (0 or slightly-negative overshoot) from the
         * previous chunk call so total bytes across all N chunks
         * equals rb*h exactly. First chunk of a frame has residual = 0
         * (cleared by read_video_frame). */
        movea.l V_WORK_PTR(%a5), %a3
        add.l   WORK_STATE_REMAINING(%a3), %d1

        movea.l WORK_STATE_IN_PTR(%a3), %a0
        movea.l WORK_STATE_OUT_PTR(%a3), %a1
        move.l  %d1, %d0                        /* budget for this chunk */
        bsr     unpackbits_xor_skip
        /* On return: a0 = updated input, a1 = updated output,
         * d0 = remaining budget (0 or slightly negative). */

        movea.l V_WORK_PTR(%a5), %a3
        move.l  %a0, WORK_STATE_IN_PTR(%a3)
        move.l  %a1, WORK_STATE_OUT_PTR(%a3)
        move.l  %d0, WORK_STATE_REMAINING(%a3)

        movem.l (%sp)+, %d1-%d3/%a0-%a3
        rts

/* unpackbits_xor_skip: decode PackBits stream XOR-merged directly into
 * the scratch frame, with an implicit SKIP fast-path for "repeat of
 * 0x00" runs (which show up everywhere a delta is unchanged from the
 * previous frame — a very large fraction of Bad Apple frames).
 *
 * Budgeted: the caller passes D0.L = output bytes to process this call.
 * The decoder exits when D0 reaches 0 or below (it may overshoot by up
 * to one packbits opcode's worth, which is OK — the caller tracks the
 * residual in D0 and adds it to the next call's budget so the total
 * output count across calls equals rb*h exactly). This lets us split a
 * single frame's decode across two V_TICKs and align with the 30 Hz
 * LCD refresh — see the V_FRAME_MOD dispatcher in tick_loop.
 *
 * On entry:
 *   A0 = packbits input cursor
 *   A1 = scratch output cursor (XOR-merged in place)
 *   D0.L = output bytes to process this call (budget)
 *
 * On exit:
 *   A0 = updated input cursor
 *   A1 = updated output cursor
 *   D0.L = remaining budget (0 or slightly negative)
 */
unpackbits_xor_skip:
        movem.l %d2-%d6/%a2, -(%sp)
        movea.l %a0, %a2                        /* input cursor */
        move.l  %d0, %d4                        /* d4.L = remaining budget */
        tst.l   %d4
        beq     upxs_done
upxs_top:
        move.b  (%a2)+, %d2                     /* opcode byte */
        ext.w   %d2                             /* sign-extend */
        cmpi.w  #-128, %d2
        beq.s   upxs_top                        /* NOP byte, skip opcode */
        tst.w   %d2
        bmi     upxs_rep

        /* Literal run: D2+1 bytes. Unroll the XOR 4× — per-iteration
         * branch overhead amortizes across 4 bytes. */
        addq.w  #1, %d2
        sub.l   %d2, %d4
        move.w  %d2, %d3
        lsr.w   #2, %d3                         /* d3 = quad count */
        beq.s   upxs_lit_tail
        subq.w  #1, %d3
upxs_lit4:
        move.b  (%a2)+, %d5
        eor.b   %d5, (%a1)+
        move.b  (%a2)+, %d5
        eor.b   %d5, (%a1)+
        move.b  (%a2)+, %d5
        eor.b   %d5, (%a1)+
        move.b  (%a2)+, %d5
        eor.b   %d5, (%a1)+
        dbf     %d3, upxs_lit4
upxs_lit_tail:
        andi.w  #3, %d2
        beq.s   upxs_next
        subq.w  #1, %d2
upxs_lit1:
        move.b  (%a2)+, %d5
        eor.b   %d5, (%a1)+
        dbf     %d2, upxs_lit1
upxs_next:
        tst.l   %d4
        bgt     upxs_top
        bra     upxs_done

upxs_rep:
        /* Repeat run: (1 - D2) copies of next byte. Byte==0 → skip.
         * Byte != 0 and run >= 8 → replicate byte into a long reg and
         * use move.l XOR (eor.l Dn, (a1)+ = 20 cyc per 4 bytes vs
         * ~22 cyc per byte with the naive eor.b loop). */
        moveq   #1, %d3
        sub.w   %d2, %d3                        /* d3 = run length */
        sub.l   %d3, %d4
        move.b  (%a2)+, %d5                     /* d5.b = byte to replay */
        tst.b   %d5
        beq     upxs_skip                       /* zero byte → scratch unchanged */

        cmpi.w  #8, %d3
        bge.s   upxs_rep_long

        /* Short non-zero repeat: per-byte eor loop. */
        subq.w  #1, %d3
upxs_rep_byte:
        eor.b   %d5, (%a1)+
        dbf     %d3, upxs_rep_byte
        tst.l   %d4
        bgt     upxs_top
        bra     upxs_done

upxs_rep_long:
        /* Build D5 = 0xXXXXXXXX (replicated byte) for long-word EOR. */
        andi.w  #0xff, %d5                      /* d5 = 0x000000XX */
        move.w  %d5, %d6                        /* d6.w = 0x00XX */
        lsl.w   #8, %d6                         /* d6.w = 0xXX00 */
        or.w    %d6, %d5                        /* d5.w = 0xXXXX */
        move.l  %d5, %d6                        /* d6 = 0x0000XXXX */
        swap    %d5                             /* d5 upper = 0xXXXX */
        move.w  %d6, %d5                        /* d5 = 0xXXXXXXXX */

        move.w  %d3, %d6
        lsr.w   #2, %d6                         /* d6 = long count */
        andi.w  #3, %d3                         /* d3 = tail 0..3 */
        subq.w  #1, %d6
upxs_rep_lloop:
        eor.l   %d5, (%a1)+
        dbf     %d6, upxs_rep_lloop

        tst.w   %d3
        beq.s   upxs_rep_check
        subq.w  #1, %d3
upxs_rep_ltail:
        eor.b   %d5, (%a1)+
        dbf     %d3, upxs_rep_ltail
upxs_rep_check:
        tst.l   %d4
        bgt     upxs_top
        bra.s   upxs_done

upxs_skip:
        /* Zero-byte repeat — advance pointer without touching scratch. */
        adda.l  %d3, %a1
        tst.l   %d4
        bgt     upxs_top
upxs_done:
        move.l  %a2, %a0                        /* return updated input cursor */
        move.l  %d4, %d0                        /* return remaining budget */
        movem.l (%sp)+, %d2-%d6/%a2
        rts

/****** Video: paint the white pad area around the video **************/

/* Fill the CONTENT_PAD_X_PIXELS+CONTENT_PAD_TOP/BOTTOM frame around
 * the video region with white. Only called at init, on update
 * events, and after DragWindow — not per-frame — so the LCD never
 * catches a mid-blit all-white flash of the whole content area. */
paint_window_pad:
        movem.l %d0-%d7/%a0, -(%sp)
        move.w  V_TOP_MARGIN(%a5), %d0
        subi.w  #CONTENT_PAD_TOP, %d0
        mulu.w  #SCREEN_ROWBYTES, %d0
        add.l   LM_SCRNBASE, %d0
        movea.l %d0, %a0
        move.w  V_LEFT_MARGIN(%a5), %d0
        subi.w  #CONTENT_PAD_X_BYTES, %d0
        adda.w  %d0, %a0

        move.w  H_HEIGHT(%a5), %d7
        addi.w  #CONTENT_PAD_TOP + CONTENT_PAD_BOTTOM, %d7
        subq.w  #1, %d7

        move.w  H_ROWBYTES(%a5), %d5
        addi.w  #CONTENT_PAD_X_BYTES * 2, %d5
        move.w  #SCREEN_ROWBYTES, %d6
        sub.w   %d5, %d6

pwp_row:
        move.w  %d5, %d4
        subq.w  #1, %d4
pwp_byte:
        clr.b   (%a0)+
        dbf     %d4, pwp_byte
        adda.w  %d6, %a0
        dbf     %d7, pwp_row
        movem.l (%sp)+, %d0-%d7/%a0
        rts

/****** Video: blit scratch to current window content *****************/

/* Copy the decoded frame from VIDEO_FRAME scratch into the main
 * screen buffer at (V_TOP_MARGIN, V_LEFT_MARGIN). In the static-window
 * path V_LEFT_MARGIN is already a byte offset into the screen row, so
 * we can stream longs/words directly without any pixel-to-byte
 * conversion. The horizontal run is H_ROWBYTES bytes per row; the
 * screen stride per row is SCREEN_ROWBYTES (100). */
blit_scratch_to_window:
        movem.l %d0-%d7/%a0-%a3, -(%sp)

        /* Instrumentation: count completed blits so host-side can
         * compute frame pacing = blits/wall-sec. Cheap: ~6 68k cyc. */
        movea.l V_WORK_PTR(%a5), %a0
        addq.l  #1, WORK_DIAG_BLITS(%a0)

        /* Per-tick blit writes ONLY the video pixel region. The
         * surrounding white "pad well" (CONTENT_PAD_X_PIXELS on each
         * side, CONTENT_PAD_TOP / BOTTOM top+bottom) was painted once
         * by paint_window_pad at init/update time and remains white
         * between frames, so we don't have to clear it every blit.
         * Skipping the clear eliminates a visible white flash that
         * used to appear on the LCD each blit on slow hardware where
         * the LCD refresh caught the intermediate all-white state. */

        movea.l V_WORK_PTR(%a5), %a0

        move.w  V_TOP_MARGIN(%a5), %d0
        mulu.w  #SCREEN_ROWBYTES, %d0
        add.l   LM_SCRNBASE, %d0
        movea.l %d0, %a1
        adda.w  V_LEFT_MARGIN(%a5), %a1

        /* Fast path: when H_ROWBYTES is exactly 40 bytes (= 10 longs,
         * matching a 320-pixel-wide video), copy one row with a single
         * movem.l load + movem.l store pair instead of a 10-iter long
         * loop. Ten-register movem runs in ~180 68k cycles per row vs
         * ~300 for the move.l/dbf loop — roughly a 40% blit speedup
         * that buys back enough emulator headroom to keep audio clean
         * at 10 fps 320×240. For other rowbyte widths, fall through
         * to the general byte/long copy. */
        move.w  H_ROWBYTES(%a5), %d5
        cmpi.w  #40, %d5
        beq.s   bsw_fast40
        cmpi.w  #30, %d5
        beq.s   bsw_fast30
        cmpi.w  #64, %d5
        beq.s   bsw_fast64
        bra     bsw_general

bsw_fast64:
        /* --- fast path: 64-byte rows (512-wide video), two 32-byte movem.l --- */
        move.w  H_HEIGHT(%a5), %d0
        subq.w  #1, %d0
        move.w  %d0, -(%sp)
bsw64_row:
        movem.l (%a0)+, %d0-%d7
        movem.l %d0-%d7, (%a1)
        movem.l (%a0)+, %d0-%d7
        movem.l %d0-%d7, 32(%a1)
        lea     SCREEN_ROWBYTES(%a1), %a1
        subq.w  #1, (%sp)
        bpl.s   bsw64_row
        addq.l  #2, %sp
        bra     bsw_done

bsw_fast40:
        /* --- fast path: 40-byte rows via movem.l d0-d7/a2-a3 --- */
        move.w  H_HEIGHT(%a5), %d0
        subq.w  #1, %d0
        move.w  %d0, -(%sp)                     /* row counter on stack;
                                                 * movem.l clobbers d0-d7 */
bsw40_row:
        movem.l (%a0)+, %d0-%d7/%a2-%a3        /* 40-byte read, a0 += 40 */
        movem.l %d0-%d7/%a2-%a3, (%a1)         /* 40-byte write (a1 fixed) */
        lea     SCREEN_ROWBYTES(%a1), %a1      /* next row, same x */
        subq.w  #1, (%sp)
        bpl.s   bsw40_row
        addq.l  #2, %sp                         /* pop counter */
        bra.s   bsw_done

bsw_fast30:
        /* --- fast path: 30-byte rows (240-wide video) via movem.l
         *     d0-d6 (7 longs = 28 bytes) + move.w tail for the last 2
         *     bytes. Saves ~70 cycles per row vs the general byte/long
         *     loop. --- */
        move.w  H_HEIGHT(%a5), %d0
        subq.w  #1, %d0
        move.w  %d0, -(%sp)
bsw30_row:
        movem.l (%a0)+, %d0-%d6                /* 28-byte read */
        movem.l %d0-%d6, (%a1)                 /* 28-byte write */
        move.w  (%a0)+, 28(%a1)                /* 2-byte tail */
        lea     SCREEN_ROWBYTES(%a1), %a1
        subq.w  #1, (%sp)
        bpl.s   bsw30_row
        addq.l  #2, %sp
        bra.s   bsw_done

        /* --- general path: any rowbytes, original long/byte loop --- */
bsw_general:
        move.w  H_HEIGHT(%a5), %d7
        subq.w  #1, %d7                         /* row counter */

        move.w  #SCREEN_ROWBYTES, %d6
        sub.w   V_OUT_ROWBYTES(%a5), %d6        /* per-row screen skip */

bsw_row:
        move.w  V_OUT_ROWBYTES(%a5), %d5
        move.w  %d5, %d4
        lsr.w   #2, %d4                         /* long count */
        beq.s   bsw_tail_only
        subq.w  #1, %d4
bsw_long:
        move.l  (%a0)+, (%a1)+
        dbf     %d4, bsw_long
bsw_tail_only:
        andi.w  #3, %d5
        beq.s   bsw_row_end
        subq.w  #1, %d5
bsw_tail:
        move.b  (%a0)+, (%a1)+
        dbf     %d5, bsw_tail
bsw_row_end:
        adda.w  %d6, %a1
        dbf     %d7, bsw_row

bsw_done:
        /* Copying only the bytes a frame changed (a second walk of its PackBits stream) was tried 2026-12-21 and
         * is slower than this whole copy exactly where time is short: busy frames are thousands of short runs. */
        movem.l (%sp)+, %d0-%d7/%a0-%a3
        rts

media_name:
        .byte   14
        .ascii  "Bad Apple Data"

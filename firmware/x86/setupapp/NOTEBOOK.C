/* NOTEBOOK.C : the notebook's set-up in the PC: Wi-Fi network and Bluetooth mouse. Text mode, keys only, black and white.
 * What the Mac's Notebook app does (firmware/pico-mac/tools/mac_app/notebook_app.S), with its words. It talks to the firmware through
 * ports E0h and E1h (board/net/setup.h). A 16-bit DOS program, small model: build it with a 16-bit Microsoft C compiler (cl /AS /Osge /Gs NOTEBOOK.C).
 *
 * The password is kept in pw[] only while it is typed; it is wiped when it has been handed over, when Esc is pressed and on leaving, and so is the BIOS's
 * key buffer. On the screen there are dots. */
#include <dos.h>
#include <conio.h>
#pragma intrinsic(inp, outp)

typedef unsigned char u8;
typedef unsigned int u16;

#define NORM 0x07
#define INV 0x70
#define TOP 10			/* first line of the lower part */
#define ROWS 11			/* lines of a list */
#define TICK 0			/* get_key(): no key, but the state was asked for again */
#define UP 0x148
#define DOWN 0x150
#define PGUP 0x149
#define PGDN 0x151
#define HOME 0x147
#define END 0x14f
#define ENTER 13
#define ESC 27

enum { SU_IDLE, SU_SEARCH, SU_JOIN, SU_FORGET, SU_PAIR };
enum { E_NONE, E_OK, E_PASSWORD, E_NOT_FOUND, E_FAILED, E_SILENT };

static u8 far *scr;
static u16 saved[2000], old_cur;
static u8 msg[104];			/* a request, an answer */
static u8 pw[65];
static int pw_n;
static struct { u8 heard, status; signed char rssi; u8 ip[4], doing, end_search, end_join, len; char name[32]; u8 bheard, bstate, bwhy; signed char brssi; u8 bdoing, end_find, blen; char bname[32]; } st;
static int have;			/* st is filled */
static struct entry { signed char rssi; u8 flag, len; char name[33]; } list[40];
static int count;

/* ---- the machine */
static u16 ticks(void) { return *(u16 far *)0x0040006cL; }
static void rest(void)			/* until something happens: Windows gets the time, DOS alone halts the processor */
{
	union REGS r;
	r.x.ax = 0x1680;
	int86(0x2f, &r, &r);
	if (r.h.al) { _asm sti
		_asm hlt
	}
}
static void put(int y, int x, char *s, int a) { u8 far *p = scr + (y * 80 + x) * 2; while (*s && x++ < 80) { *p++ = *s++; *p++ = (u8)a; } }
static void fill(int y, int n, int a) { u8 far *p = scr + y * 160; n *= 80; while (n--) { *p++ = ' '; *p++ = (u8)a; } }
static void line(int y, char *s) { fill(y, 1, NORM); put(y, 4, s, NORM); }
static void bar(char *s) { fill(24, 1, INV); put(24, 2, s, INV); }
static void cursor(int y, int x)	/* y 25: none */
{
	union REGS r;
	r.h.ah = 2; r.h.bh = 0; r.h.dh = (u8)y; r.h.dl = (u8)x;
	int86(0x10, &r, &r);
}

/* ---- texts are put together here */
static char w[128]; static int wn;
static void begin(char *s) { wn = 0; w[0] = 0; while (*s && wn < 126) w[wn++] = *s++; w[wn] = 0; }
static void add(char *s) { while (*s && wn < 126) w[wn++] = *s++; w[wn] = 0; }
static void num(int v)
{
	char b[8]; int i = 7; u16 n = v < 0 ? -v : v;
	b[7] = 0;
	do b[--i] = (char)('0' + n % 10); while ((n /= 10) != 0);
	if (v < 0) b[--i] = '-';
	add(b + i);
}
/* a network's name is any 32 bytes, today UTF-8: letters this screen has not got become one ? each */
static void name(char *s, int n)
{
	int i; u8 c;
	for (i = 0; i < n && wn < 126; i++) {
		c = s[i];
		if (c >= 0x80 && c < 0xc0) continue;
		w[wn++] = c < 32 || c > 126 ? '?' : c;
	}
	w[wn] = 0;
}

/* ---- the firmware: a request in msg[], n bytes; the answer comes back there. 0 done, 1 not taken, 2 busy, 3 not understood, -1 no answer */
static int ask(int n)
{
	int i, s, k; u16 t;
	for (k = 0; k < 3; k++) {
		for (t = ticks(); inp(0xe0) == 1; ) if (ticks() - t > 18) return -1;
		outp(0xe0, 0);
		for (s = i = 0; i < n; i++) { outp(0xe1, msg[i]); s += msg[i]; }
		outp(0xe1, -s & 255);
		outp(0xe0, 1);
		for (t = ticks(); (i = inp(0xe0)) == 1; ) if (ticks() - t > 18) return -1;
		if (i != 2) continue;		/* another program came in between */
		s = msg[0];
		if (inp(0xe1) != s) continue;
		return inp(0xe1);		/* the rest is read by the caller */
	}
	return -1;
}
static int simple(int op) { msg[0] = (u8)op; return ask(1); }
static void get(void *to, int n) { u8 *p = to; while (n--) *p++ = (u8)inp(0xe1); }
static void hush(int on) { msg[0] = 10; msg[1] = (u8)on; ask(2); }
static int state(void)
{
	u8 b[82]; int i; u16 s = 1;		/* the operation is 1, the result 0 */
	if (simple(1)) return have = 0;
	for (i = 0; i < 82; i++) { b[i] = (u8)inp(0xe1); s += b[i]; }
	if ((s + inp(0xe1)) & 255) return have;
	for (i = 0; i < 82; i++) ((u8 *)&st)[i] = b[i];
	if (st.len > 32) st.len = 32;
	if (st.blen > 32) st.blen = 32;
	return have = 1;
}
static void fetch(int op, int max)		/* 3 the networks, 7 the mice */
{
	int i;
	for (count = i = 0; i < max; i++) {
		msg[0] = (u8)op; msg[1] = (u8)i;
		if (ask(2)) return;
		if (inp(0xe1) <= i) return;
		get(&list[i], 35);
		if (list[i].len > 32) list[i].len = 32;
		count = i + 1;
	}
}

/* ---- the upper part: how things are */
static void show(void)
{
	line(4, "");
	if (!have) { line(3, "The notebook's firmware does not answer"); line(7, ""); return; }
	if (st.doing == SU_SEARCH) line(3, "Looking for networks...");
	else if (st.doing == SU_JOIN) line(3, "Joining a network...");
	else if (st.doing == SU_FORGET) line(3, "Forgetting the network...");
	else if (st.heard == 2) line(3, "Asking the Wi-Fi modem...");
	else if (!st.heard) line(3, "The Wi-Fi modem does not answer");
	else if (st.status == 3) {
		begin("Connected to "); name(st.name, st.len); add(", signal "); num(st.rssi); add(" dBm"); line(3, w);
		begin("Address "); num(st.ip[0]); add("."); num(st.ip[1]); add("."); num(st.ip[2]); add("."); num(st.ip[3]); line(4, w);
	} else line(3, st.status == 1 ? "That network was not found" : st.status == 4 ? "Could not join: check the password" : st.status == 5 ? "Connection lost" : "Not connected");
	begin("");
	if (st.bdoing == SU_SEARCH) add("Looking for mice...");
	else if (st.bdoing == SU_FORGET) add("Forgetting the mouse...");
	else if (st.bdoing == SU_PAIR) { add("Pairing with "); if (st.bstate == 2) name(st.bname, st.blen); else add("the mouse"); add("..."); }
	else if (st.heard == 0 && st.bheard != 1) add("The modem does not answer");
	else if (st.bheard == 2) add("Asking...");
	else if (!st.bheard) add("The modem does not answer");
	else switch (st.bstate) {
	case 0: add("No mouse paired"); break;
	case 1: add("Paired with "); name(st.bname, st.blen); add(", not connected now"); break;
	case 2: add("Connecting to "); name(st.bname, st.blen); add("..."); break;
	case 3: add("Connected to "); name(st.bname, st.blen); if (st.brssi) { add(", signal "); num(st.brssi); add(" dBm"); } break;
	default: add(st.bwhy == 1 ? "Could not pair: no answer from the mouse" : st.bwhy == 2 ? "Could not pair: the mouse refused" :
		st.bwhy == 3 ? "Could not pair: that is not a mouse" : "This mouse needs pairing again: Find, then Pair");
	}
	line(7, w);
}
static void frame(void)
{
	int i;
	fill(0, 25, NORM); fill(0, 1, INV);
	put(0, 2, "Notebook set-up", INV);
	put(2, 2, "Wi-Fi", NORM); put(6, 2, "Bluetooth mouse", NORM);
	for (i = 0; i < 80; i++) put(8, i, "\xc4", NORM);
	show();
}
static void lower(char *title) { fill(TOP - 1, 24 - TOP + 1, NORM); put(TOP - 1, 2, title, NORM); }

/* the next key (letters as capitals unless raw), or TICK twice a second with a fresh state on the screen */
static int raw;
static int get_key(void)
{
	static u16 t; static int first = 1;
	u16 v; int c;
	if (first) { first = 0; t = ticks(); }
	for (;;) {
		_asm {
			mov ah, 1
			int 16h
			mov ax, 0
			jz none
			int 16h
		none:	mov v, ax
		}
		if (v) {
			c = v & 255;
			if (!c || c == 0xe0) c = 0x100 | v >> 8;	/* a key without a letter: its scan code */
			if (!raw && c >= 'a' && c <= 'z') c -= 32;
			return c;
		}
		if (ticks() - t >= 9) { t = ticks(); state(); show(); return TICK; }
		rest();
	}
}
static void wait_key(char *s)		/* a message, until a key */
{
	line(22, s);
	bar("Any key = go on");
	while (get_key() == TICK) ;
}
static int yes(char *q)
{
	int k;
	lower(q);
	bar("Y = yes    N, Esc = no");
	for (;;) { k = get_key(); if (k == 'Y') return 1; if (k == 'N' || k == ESC) return 0; }
}
static char *trouble(int r) { return r == 2 ? "The modem is still busy with the last request: try again in a moment" : r == 1 ? "The modem takes no requests now" : "The notebook's firmware does not answer"; }

/* ---- a list, the arrows choose; >= 0 the choice, -1 Esc, -2 R = search again */
static void row(int i, int y, int on, int nets)
{
	int a = on ? INV : NORM, x;
	struct entry *e = &list[i];
	fill(y, 1, NORM);
	for (x = 3; x < 76; x++) put(y, x, " ", a);
	begin(""); name(e->name, e->len); put(y, 5, w, a);
	begin(""); num(e->rssi); add(" dBm"); put(y, 42, w, a);
	if (nets) {
		put(y, 53, e->flag ? "no password" : "password", a);
		if (have && st.status == 3 && st.len == e->len) {
			for (x = 0; x < (int)e->len && st.name[x] == e->name[x]; x++) ;
			if (x == (int)e->len) put(y, 66, "connected", a);
		}
	} else put(y, 53, e->flag == 1 ? "mouse" : "says no kind", a);
	if (on) put(y, 3, "\x10", a);
}
static int choose(int nets, char *title)
{
	int cur = 0, top = 0, i, k;
	for (;;) {
		if (cur < top) top = cur;
		if (cur >= top + ROWS) top = cur - ROWS + 1;
		lower(title);
		for (i = 0; i < ROWS && top + i < count; i++) row(top + i, TOP + 1 + i, top + i == cur, nets);
		if (top) put(TOP + 1, 78, "\x18", NORM);
		if (top + ROWS < count) put(TOP + ROWS, 78, "\x19", NORM);
		bar(nets ? "\x18 \x19 = choose    Enter = join    R = search again    Esc = back" : "\x18 \x19 = choose    Enter = pair    R = find again    Esc = back");
		do k = get_key(); while (k == TICK);
		if (k == UP && cur) cur--;
		else if (k == DOWN && cur < count - 1) cur++;
		else if (k == PGUP) cur = cur > ROWS ? cur - ROWS : 0;
		else if (k == PGDN) cur = cur + ROWS < count ? cur + ROWS : count - 1;
		else if (k == HOME) cur = 0;
		else if (k == END) cur = count - 1;
		else if (k == ENTER) return cur;
		else if (k == ESC) return -1;
		else if (k == 'R') return -2;
	}
}

/* ---- the password */
static void wipe(void)
{
	int i; u8 far *b = (u8 far *)0x0040001eL;
	for (i = 0; i < 65; i++) ((volatile u8 *)pw)[i] = 0;
	for (i = 0; i < (int)sizeof msg; i++) ((volatile u8 *)msg)[i] = 0;
	pw_n = 0;
	_asm cli
	if (*(u16 far *)0x0040001aL == *(u16 far *)0x0040001cL) for (i = 0; i < 32; i++) b[i] = 0;
	_asm sti
}
static int password(struct entry *e)	/* 1 = typed */
{
	int k, i;
	begin("Password for "); name(e->name, e->len); lower(w);
	line(TOP + 4, "The keys show as dots. Capital and small letters count.");
	line(TOP + 6, "The modem then keeps this network in place of the one it knows now, also");
	line(TOP + 7, "when the password is wrong.");
	bar("Enter = join    Backspace = take back    Esc = back");
	hush(1);
	wipe();
	raw = 1;
	for (;;) {
		fill(TOP + 1, 1, NORM);
		put(TOP + 1, 3, "[", NORM); put(TOP + 1, 68, "]", NORM);
		for (i = 0; i < pw_n; i++) put(TOP + 1, 4 + i, "\xfe", NORM);
		cursor(TOP + 1, 4 + pw_n);
		do k = get_key(); while (k == TICK);
		if (k == ESC || (k == ENTER && pw_n)) break;
		if (k == 8 && pw_n) pw[--pw_n] = 0;
		else if (k >= 32 && k < 256 && k != 127 && pw_n < 64) pw[pw_n++] = (u8)k;
		k = 0;
	}
	raw = 0;
	cursor(25, 0);
	hush(0);
	if (k == ENTER) return 1;
	wipe();
	return 0;
}
static int open_network(struct entry *e)	/* no password to type, so it is asked before: 1 = join */
{
	int k;
	begin("Join "); name(e->name, e->len); add("?"); lower(w);
	line(TOP + 1, "This network has no password: anybody near can join it.");
	line(TOP + 3, "The modem then keeps this network in place of the one it knows now, at once.");
	bar("Enter = join    Esc = back");
	do k = get_key(); while (k != ENTER && k != ESC);
	return k == ENTER;
}
static int send_join(struct entry *e)
{
	int i, n = 0, r;
	msg[n++] = 4; msg[n++] = e->len;
	for (i = 0; i < (int)e->len; i++) msg[n++] = e->name[i];
	msg[n++] = (u8)pw_n;
	for (i = 0; i < pw_n; i++) msg[n++] = pw[i];
	r = ask(n);
	wipe();
	return r;
}

/* ---- the four things */
static void wifi(void)
{
	int r, k, c;
	struct entry *e;
again:
	lower("Networks here");
	line(TOP + 1, "Looking for networks...");
	bar("Esc = back");
	r = simple(2);
	if (r && !(r == 2 && have && st.doing == SU_SEARCH)) { line(TOP + 1, ""); wait_key(trouble(r)); return; }
	state(); show();
	while (have && st.doing == SU_SEARCH) if (get_key() == ESC) return;
	if (!have) return;
	line(TOP + 1, "");
	if (st.end_search == E_SILENT) { wait_key("The Wi-Fi modem does not answer"); return; }
	fetch(3, 40);
	if (!count) {
		line(TOP + 1, "No networks found");
		bar("R = search again    Esc = back");
		for (;;) { k = get_key(); if (k == 'R') goto again; if (k == ESC || k == ENTER) return; }
	}
	c = choose(1, "Networks here: choose one");
	if (c == -2) goto again;
	if (c < 0) return;
	e = &list[c];
	for (;;) {
		if (!(e->flag ? open_network(e) : password(e))) return;
		begin("Joining "); name(e->name, e->len); add("..."); lower(w);
		bar("Esc = back (the modem goes on trying)");
		r = send_join(e);
		if (r) { wait_key(trouble(r)); return; }
		state(); show();
		while (have && st.doing == SU_JOIN) if (get_key() == ESC) return;
		if (!have) return;
		if (st.end_join == E_OK) { begin("Connected to "); name(e->name, e->len); lower(w); wait_key("The notebook joins this network by itself from now on"); return; }
		if (st.end_join == E_PASSWORD && !e->flag) {
			lower("Could not join: check the password");
			bar("Enter = type it again    Esc = back");
			do k = get_key(); while (k != ENTER && k != ESC);
			if (k == ENTER) continue;
			return;
		}
		lower("");
		wait_key(st.end_join == E_NOT_FOUND ? "That network was not found" : st.end_join == E_SILENT ? "The Wi-Fi modem does not answer" :
			st.end_join == E_PASSWORD ? "The network refused the connection" : "Could not join: no connection in 15 seconds. The modem goes on trying");
		return;
	}
}
static void forget_wifi(void)
{
	int r;
	if (have && st.status == 3) { begin("Forget "); name(st.name, st.len); add(" and its password?"); }
	else begin("Forget the network the modem knows, and its password?");
	if (!yes(w)) return;
	r = simple(5);
	if (r) { lower(""); wait_key(trouble(r)); }
}
static void mouse(void)
{
	int r, k, c;
again:
	lower("Mice in pairing mode");
	line(TOP + 1, "Put the mouse in pairing mode. Looking for mice, about 6 seconds...");
	bar("Esc = back");
	r = simple(6);
	if (r && !(r == 2 && have && st.bdoing == SU_SEARCH)) { line(TOP + 1, ""); wait_key(trouble(r)); return; }
	state(); show();
	while (have && st.bdoing == SU_SEARCH) if (get_key() == ESC) return;
	if (!have) return;
	line(TOP + 1, "");
	if (st.end_find == E_SILENT) { wait_key("The modem does not answer"); return; }
	fetch(7, 8);
	if (!count) {
		line(TOP + 1, "None found. Is it in pairing mode?");
		bar("R = find again    Esc = back");
		for (;;) { k = get_key(); if (k == 'R') goto again; if (k == ESC || k == ENTER) return; }
	}
	c = choose(0, "Mice in pairing mode: choose one. It takes the place of the one paired before");
	if (c == -2) goto again;
	if (c < 0) return;
	begin("Pairing with "); name(list[c].name, list[c].len); add("..."); lower(w);
	bar("Esc = back (the pairing goes on)");
	msg[0] = 8; msg[1] = (u8)c;
	r = ask(2);
	if (r) { wait_key(trouble(r)); return; }
	state(); show();
	while (have && st.bdoing == SU_PAIR) if (get_key() == ESC) return;
	if (!have) return;
	lower("");
	wait_key(st.bstate == 3 ? "Paired. Move the mouse. From now on it comes back by itself" : st.bstate == 4 ? "It did not work: see above" : "The mouse did not connect");
}
static void forget_mouse(void)
{
	int r;
	begin("Forget ");
	if (have && st.bheard == 1 && st.blen && st.bstate) name(st.bname, st.blen); else add("the paired mouse");
	add("?");
	if (!yes(w)) return;
	r = simple(9);
	if (r) { lower(""); wait_key(trouble(r)); }
}

int main(void)
{
	static char *item[5] = { "W   Choose a Wi-Fi network", "F   Forget the Wi-Fi network", "P   Find and pair a Bluetooth mouse", "M   Forget the mouse", "Q   Quit" };
	static char key[] = "WFPMQ";
	union REGS r;
	int i, k, cur = 0; char h[6];
	char *no = "This PC has no way to the notebook's modem: its firmware is without the set-up part.\r\n$";
	if (inp(0xe0) == 0xff || simple(0)) { bdos(9, (unsigned)no, 0); return 1; }
	for (i = 0; i < 6; i++) h[i] = (char)inp(0xe1);
	if (h[0] != 'V' || h[1] != 'N' || h[2] != 'B') { bdos(9, (unsigned)no, 0); return 1; }
	r.h.ah = 15; int86(0x10, &r, &r);
	if ((r.h.al != 3 && r.h.al != 2 && r.h.al != 7) || *(u8 far *)0x00400084L != 24) { r.x.ax = 3; int86(0x10, &r, &r); }
	r.h.ah = 15; int86(0x10, &r, &r);
	scr = r.h.al == 7 ? (u8 far *)0xb0000000L : (u8 far *)0xb8000000L;
	r.h.ah = 3; r.h.bh = 0; int86(0x10, &r, &r);
	old_cur = r.x.dx;
	for (i = 0; i < 2000; i++) saved[i] = ((u16 far *)scr)[i];
	cursor(25, 0);
	state(); frame();
	for (;;) {
		lower("What do you want to do?");
		for (i = 0; i < 5; i++) {
			int a = i == cur ? INV : NORM, x;
			for (x = 3; x < 50; x++) put(TOP + 1 + i, x, " ", a);
			put(TOP + 1 + i, 5, item[i], a);
			if (i == cur) put(TOP + 1 + i, 3, "\x10", a);
		}
		bar("\x18 \x19 and Enter, or the letter    Esc = quit");
		do k = get_key(); while (k == TICK);
		if (k == ESC) break;
		if (k == UP) { cur = cur ? cur - 1 : 4; continue; }
		if (k == DOWN) { cur = cur < 4 ? cur + 1 : 0; continue; }
		if (k != ENTER) {
			for (i = 0; key[i] && key[i] != k; i++) ;
			if (!key[i]) continue;
			cur = i;
		}
		if (cur == 4) break;
		if (cur == 0) wifi(); else if (cur == 1) forget_wifi(); else if (cur == 2) mouse(); else forget_mouse();
	}
	wipe();
	for (i = 0; i < 2000; i++) ((u16 far *)scr)[i] = saved[i];
	cursor(old_cur >> 8, old_cur & 255);
	return 0;
}

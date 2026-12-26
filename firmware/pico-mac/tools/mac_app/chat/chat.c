/*
 * Chat: talk to a language model from the Mac.
 *
 * Everything about the chat is here on the Mac: the window, the conversation, the request and the reading of the answer,
 * and the settings (host, path, model, API key: 'STR ' 128-131 in this program's own file). The model is picked from the
 * Model menu: its names come from the host's own list ("Get List from Host" asks for it with GET .../models) and are kept
 * in 'MLst' 128; a name typed in Settings joins them once it has answered. The key can also come from a
 * text file, "Chat Key.txt" in the top folder of the notebook's SD card: the firmware's settings service hands its text
 * over (selector 13, pico-mac src/settings_service.c) and that key is used instead of the stored one; it is read again
 * for every question and never written anywhere by this program. The request is ordinary
 * HTTP through MacTCP to port 443 of the API's host; the notebook's Wi-Fi modem carries that connection inside TLS
 * (wifi_modem/idf/main/tls.cpp) and knows nothing of what is said in it.
 *
 * Two request forms, chosen by the path: one ending in "/responses" gets the OpenAI Responses form (instructions + input),
 * any other the chat-completions form (messages). The answer's text is taken from "output_text" ... "text", or from
 * "message" ... "content"; an error's from "error" ... "message".
 *
 * Built with m68k-linux-gnu-gcc as position-independent code in one CODE segment (build.sh, build_chat_app.py): no C library,
 * no A5 globals of its own (statics live in the segment), Toolbox calls through glue.S.
 */
#include "mac.h"

#define NULL ((void *)0)
#define W(p, o) (*(short *)((char *)(p) + (o)))
#define L(p, o) (*(long *)((char *)(p) + (o)))
#define B(p, o) (*(unsigned char *)((char *)(p) + (o)))

#define RESP_MAX 48000L
#define BODY_MAX 14000L
#define HIST_MAX 6000L                  /* bytes of earlier questions and answers sent along */
#define IN_MAX 1500L
#define LOG_MAX 28000                   /* TextEdit holds 32 K */
#define MODELS_ROOM 6000                /* 100 names of 58 letters and their zeros */
#define DNS_SERVER 0x0A000501L          /* 10.0.5.1: the modem, as in MacTCP's own setting */

enum { mApple = 128, mFile, mEdit, mModel };
enum { sHost = 128, sPath, sModel, sKey };

static const char SYSTEM_TEXT[] =
    "You are answering on a 1991 Macintosh notebook with a small black-and-white screen. Plain text only: no Markdown, "
    "no tables, no emoji. Keep answers short, at most about 150 words unless asked for more.";

static WindowPtr win;
static TEHandle teLog, teIn;
static ControlHandle sbar, sendBtn;
static MenuHandle appleMenu, modelMenu;
static Rect rLog, rIn, rStatus;
static int focusLog, quit;
static char status[200];
static char host[64], path[64], model[64], key[256];
static char cardKey[256];               /* from the SD card's "Chat Key.txt"; empty = none, then key is used */
static char *models, *fresh;            /* the Model menu's names, each ended by a zero, in alphabetical order; a list coming in */
static long modelsUsed, modelsCount;
static char *resp, *body, *hist, *inbuf;
static long respLen, histLen;
static short ipp;

/* ---------------------------------------------------------------- the C library this needs */
void *memcpy(void *d, const void *s, unsigned long n) { char *a = d; const char *b = s; while (n--) *a++ = *b++; return d; }
void *memset(void *d, int c, unsigned long n) { char *a = d; while (n--) *a++ = (char)c; return d; }
unsigned long __udivmodsi4(unsigned long a, unsigned long b, unsigned long *rem)
{
    unsigned long q = 0, r = 0;
    int i;
    for (i = 0; i < 32; i++) {
        r = (r << 1) | (a >> 31);
        a <<= 1;
        q <<= 1;
        if (r >= b) { r -= b; q |= 1; }
    }
    if (rem) *rem = r;
    return q;
}
unsigned long __udivsi3(unsigned long a, unsigned long b) { return __udivmodsi4(a, b, NULL); }
unsigned long __umodsi3(unsigned long a, unsigned long b) { unsigned long r; __udivmodsi4(a, b, &r); return r; }
long __divsi3(long a, long b)
{
    int neg = (a < 0) != (b < 0);
    unsigned long q = __udivmodsi4(a < 0 ? -(unsigned long)a : a, b < 0 ? -(unsigned long)b : b, NULL);
    return neg ? -(long)q : (long)q;
}
long __modsi3(long a, long b)
{
    unsigned long r;
    __udivmodsi4(a < 0 ? -(unsigned long)a : a, b < 0 ? -(unsigned long)b : b, &r);
    return a < 0 ? -(long)r : (long)r;
}
unsigned long __mulsi3(unsigned long a, unsigned long b)
{
    unsigned long r = 0;
    while (b) { if (b & 1) r += a; a <<= 1; b >>= 1; }
    return r;
}

#include "chatjson.h"

static void c2p(const char *s, unsigned char *p) { long n = slen(s); if (n > 255) n = 255; p[0] = (unsigned char)n; memcpy(p + 1, s, n); }
static void p2c(const unsigned char *p, char *s, long room) { long n = p[0]; if (n > room - 1) n = room - 1; memcpy(s, p + 1, n); s[n] = 0; }
/* ---------------------------------------------------------------- the window */
static void setStatus(const char *s)
{
    unsigned char p[256];
    sput(status, s);
    SetPort(win);
    EraseRect(&rStatus);
    c2p(status, p);
    MoveTo(rStatus.left + 2, rStatus.bottom - 5);
    DrawString(p);
}

static void fixScroll(int toBottom)
{
    long lh = TE_W(teLog, TE_LINEHEIGHT), lines = TE_W(teLog, TE_NLINES), len = TE_W(teLog, TE_LENGTH);
    long visible = (rLog.bottom - rLog.top - 8) / lh, max, old = GetCtlValue(sbar), now;
    if (len > 0 && (*TE_TEXT(teLog))[len - 1] == '\r') lines++;
    max = lines - visible;
    if (max < 0) max = 0;
    now = toBottom || old > max ? max : old;
    SetCtlMax(sbar, max);
    if (now != old) { TEScroll(0, (old - now) * lh, teLog); SetCtlValue(sbar, now); }
}

static void logAdd(const char *t, long n)
{
    if (TE_W(teLog, TE_LENGTH) + n > LOG_MAX) {         /* TextEdit's limit: drop the oldest quarter */
        long top = GetCtlValue(sbar);
        if (top) { TEScroll(0, top * TE_W(teLog, TE_LINEHEIGHT), teLog); SetCtlValue(sbar, 0); }
        TESetSelect(0, LOG_MAX / 4, teLog);
        TEDelete(teLog);
    }
    TESetSelect(32767, 32767, teLog);
    TEInsert(t, n, teLog);
    fixScroll(1);
}
static void logStr(const char *s) { logAdd(s, slen(s)); }

static void scrollTo(long now)
{
    long old = GetCtlValue(sbar), max = GetCtlMax(sbar);
    if (now < 0) now = 0;
    if (now > max) now = max;
    if (now == old) return;
    SetCtlValue(sbar, now);
    TEScroll(0, (old - now) * TE_W(teLog, TE_LINEHEIGHT), teLog);
}

static void drawAll(void)
{
    Rect r;
    unsigned char p[256];
    SetPort(win);
    r = rLog; FrameRect(&r);
    r = rIn; FrameRect(&r);
    r = rLog; r.top++; r.left++; r.bottom--; r.right--;
    TEUpdate(&r, teLog);
    r = rIn; r.top++; r.left++; r.bottom--; r.right--;
    TEUpdate(&r, teIn);
    DrawControls(win);
    c2p(status, p);
    EraseRect(&rStatus);
    MoveTo(rStatus.left + 2, rStatus.bottom - 5);
    DrawString(p);
}

static void message(const char *s)
{
    unsigned char p[256];
    c2p(s, p);
    ParamText(p, (const unsigned char *)"", (const unsigned char *)"", (const unsigned char *)"");
    InitCursor();
    Alert(129, NULL);
}

/* ---------------------------------------------------------------- settings: 'STR ' resources in this program's file */
static void loadStr(int id, char *s, long room)
{
    Handle h = GetResource(0x53545220L, id);
    s[0] = 0;
    if (h && *h) p2c((unsigned char *)*h, s, room);
}
static void saveStr(int id, const char *s)
{
    Handle h = GetResource(0x53545220L, id);
    long n = slen(s);
    if (!h || n > 255) return;
    if (SetHandleSize(h, n + 1)) return;
    c2p(s, (unsigned char *)*h);
    ChangedResource(h);
    WriteResource(h);
}
/* What was saved goes all the way to the disk now: the resource file's map, then the volume's own records of the file.
 * Without this the file's new length stayed in the Mac's memory until the disk was put away, and a reset in between left
 * a file that would not open any more (error -39 after a firmware flash, 2026-12-22). */
static void settle(void)
{
    char pb[64];
    UpdateResFile(CurResFile());
    memset(pb, 0, sizeof pb);                           /* no name, volume 0: the one this program was started from */
    PBFlushVolSync(pb);
}
static void loadSettings(void)
{
    loadStr(sHost, host, sizeof host);
    loadStr(sPath, path, sizeof path);
    loadStr(sModel, model, sizeof model);
    loadStr(sKey, key, sizeof key);
}
static void trim(char *s)
{
    long n = slen(s), a = 0;
    while (n && (unsigned char)s[n - 1] <= ' ') s[--n] = 0;
    while ((unsigned char)s[a] <= ' ' && s[a]) a++;
    if (a) memcpy(s, s + a, n - a + 1);
}
static void settings(void)
{
    static const short item[4] = { 4, 6, 8, 10 };
    char *val[4];
    long room[4];
    unsigned char p[256];
    short hit = 0, type;
    Handle h;
    Rect box;
    int i;
    DialogPtr d = GetNewDialog(128, NULL, (void *)-1L);
    if (!d) { SysBeep(5); return; }
    val[0] = host; val[1] = path; val[2] = model; val[3] = key;
    room[0] = sizeof host; room[1] = sizeof path; room[2] = sizeof model; room[3] = sizeof key;
    for (i = 0; i < 4; i++) {
        GetDItem(d, item[i], &type, &h, &box);
        c2p(val[i], p);
        SetIText(h, p);
    }
    SelIText(d, model[0] ? 10 : 8, 0, 32767);
    InitCursor();
    while (hit != 1 && hit != 2) ModalDialog(NULL, &hit);
    if (hit == 1)
        for (i = 0; i < 4; i++) {
            GetDItem(d, item[i], &type, &h, &box);
            GetIText(h, p);
            p2c(p, val[i], room[i]);
            trim(val[i]);
            saveStr(sHost + i, val[i]);
        }
    if (hit == 1) settle();
    DisposDialog(d);
    SetPort(win);
}

/* ---------------------------------------------------------------- the key file on the notebook's SD card */
long NotebookService(long selector, long d1, void *a0);

static void readCardKey(void)
{
    static char raw[256];
    long n;
    cardKey[0] = 0;
    if (NotebookService(0, 0, NULL) != 0x564E4231L) return;             /* 'VNB1': not on the notebook */
    n = NotebookService(13, sizeof raw, raw);
    if (n > 0) keyFromText(raw, n, cardKey, sizeof cardKey);
    memset(raw, 0, sizeof raw);
}
static void idleText(char *t)            /* the line under the question when nothing is going on: at most 150 letters */
{
    char *e = t;
    *e = 0;
    if (model[0]) { e = sput(e, "Model: "); e = sput(e, model); e = sput(e, cardKey[0] ? ".   " : "."); }
    if (cardKey[0]) {
        e = sput(e, "API key: from Chat Key.txt on the SD card (");
        e = nput(e, slen(cardKey));
        sput(e, " characters).");
    }
}
static void idleStatus(void)
{
    char t[200];
    idleText(t);
    setStatus(t);
}

/* ---------------------------------------------------------------- the Model menu; its names are 'MLst' 128 in this program's file */
static void loadModels(void)
{
    Handle h = GetResource(0x4D4C7374L, 128);           /* a word: how many bytes; then the names, each ended by a zero */
    long n, i;
    modelsUsed = modelsCount = 0;
    if (!h || !*h || GetHandleSize(h) < 2) return;
    n = (unsigned short)W(*h, 0);
    if (n > MODELS_ROOM || GetHandleSize(h) < n + 2 || (n && (*h)[n + 1])) return;
    memcpy(models, *h + 2, n);
    for (i = 0; i < n; i++) if (!models[i]) modelsCount++;
    modelsUsed = n;
}
static void saveModels(void)
{
    Handle h = GetResource(0x4D4C7374L, 128);
    if (!h || SetHandleSize(h, modelsUsed + 2)) return;
    W(*h, 0) = (short)modelsUsed;
    memcpy(*h + 2, models, modelsUsed);
    ChangedResource(h);
    WriteResource(h);
    settle();
}
/* the menu again from the list: "Get List from Host", a line, then the names with a mark at the one in use. A name in use
 * that is not on the list (typed in Settings) is shown after them. */
static void fillModelMenu(void)
{
    unsigned char p[256];
    long n = CountMItems(modelMenu), at = 0, i, item = 2;
    int found = 0;
    while (n > 2) DelMenuItem(modelMenu, n--);
    for (i = 0; i <= modelsCount; i++) {
        const char *name = i < modelsCount ? models + at : model;
        int cur = !scmp(name, model);
        if (i == modelsCount && (found || !model[0])) break;
        AppendMenu(modelMenu, (const unsigned char *)"\001 ");
        c2p(name, p);
        SetItem(modelMenu, ++item, p);                  /* SetItem: a name's own letters, whatever they are */
        CheckItem(modelMenu, item, cur);
        found |= cur;
        at += slen(name) + 1;
    }
    if (item == 2) { c2p("(No names yet", p); AppendMenu(modelMenu, p); }
}
static void pickModel(int item)
{
    unsigned char p[256];
    GetItem(modelMenu, item, p);
    p2c(p, model, sizeof model);
    saveStr(sModel, model);
    settle();
    fillModelMenu();
    idleStatus();
}

/* ---------------------------------------------------------------- the conversation so far: role, length, text ... */
static void histDropFirst(void)
{
    long n = 3 + ((unsigned char)hist[1] << 8 | (unsigned char)hist[2]);
    memcpy(hist, hist + n, histLen - n);
    histLen -= n;
}
static void histAdd(char role, const char *t, long n)
{
    if (n > HIST_MAX / 2) n = HIST_MAX / 2;
    while (histLen + n + 3 > HIST_MAX && histLen) { histDropFirst(); if (histLen && hist[0] == 'a') histDropFirst(); }
    hist[histLen] = role; hist[histLen + 1] = (char)(n >> 8); hist[histLen + 2] = (char)n;
    memcpy(hist + histLen + 3, t, n);
    histLen += n + 3;
}

/* ---------------------------------------------------------------- MacTCP */
static long netErr;                     /* the last MacTCP error, for the message */

static long control(char *pb, int cs) { W(pb, 24) = ipp; W(pb, 26) = (short)cs; L(pb, 12) = 0; netErr = PBControlSync(pb); return netErr; }

static int openTcp(void)
{
    static const unsigned char name[] = "\004.IPP";
    char pb[80];
    if (ipp) return 1;
    memset(pb, 0, sizeof pb);
    L(pb, 18) = (long)name;
    netErr = PBOpenSync(pb);
    if (netErr) return 0;
    ipp = W(pb, 24);
    return 1;
}

static int userStop(void)               /* Command-period */
{
    EventRecord e;
    while (WaitNextEvent(0x0028, &e, 0, NULL))          /* key down, auto key */
        if ((e.modifiers & 0x0100) && (e.message & 0xFF) == '.') return 1;
    return 0;
}

/* the address of a host, asked of the modem's name service over UDP; 0 = not found */
static long lookup(const char *name)
{
    char pb[80], q[300], *rb, *d;
    long ip = 0, stream;
    short wds[8];
    int try, i, n, labels;
    const char *s;
    for (i = 0, n = 0, ip = 0, labels = 0; name[i]; i++) {        /* an address typed as numbers */
        if (name[i] == '.') { ip = (ip << 8) | n; n = 0; labels++; }
        else if (name[i] >= '0' && name[i] <= '9') n = n * 10 + name[i] - '0';
        else { labels = -99; break; }
    }
    if (labels == 3) return (ip << 8) | n;
    rb = NewPtrClear(4096);
    if (!rb) return 0;
    memset(pb, 0, sizeof pb);
    L(pb, 32) = (long)rb; L(pb, 36) = 4096;
    if (control(pb, 20)) return 0;                      /* UDPCreate */
    stream = L(pb, 28);
    d = q;
    *d++ = 0x56; *d++ = 0x4E; *d++ = 1; *d++ = 0; *d++ = 0; *d++ = 1; *d++ = 0; *d++ = 0; *d++ = 0; *d++ = 0; *d++ = 0; *d++ = 0;
    for (s = name; *s;) {
        char *len = d++;
        while (*s && *s != '.' && d < q + 280) *d++ = *s++;
        *len = (char)(d - len - 1);
        if (*s == '.') s++;
    }
    *d++ = 0; *d++ = 0; *d++ = 1; *d++ = 0; *d++ = 1;
    for (try = 0, ip = 0; try < 3 && !ip; try++) {
        wds[0] = (short)(d - q); L(wds, 2) = (long)q; wds[3] = 0;
        memset(pb, 0, sizeof pb);
        L(pb, 28) = stream; L(pb, 34) = DNS_SERVER; W(pb, 38) = 53; L(pb, 40) = (long)wds; B(pb, 44) = 1;
        if (control(pb, 23)) break;                     /* UDPWrite */
        memset(pb, 0, sizeof pb);
        L(pb, 28) = stream; W(pb, 32) = 6;
        if (control(pb, 21)) continue;                  /* UDPRead: no answer in 6 s */
        {
            unsigned char *a = (unsigned char *)L(pb, 40);
            long an = (unsigned short)W(pb, 44), at = 12;
            int count;
            if (an > 12 && a[0] == 0x56 && a[1] == 0x4E) {
                count = a[6] << 8 | a[7];
                while (at < an && a[at]) at += (a[at] & 0xC0) == 0xC0 ? 1 : a[at] + 1;            /* over the question */
                at += (at < an && (a[at] & 0xC0) == 0xC0) ? 6 : 5;
                while (count-- > 0 && at + 12 <= an && !ip) {
                    long rl;
                    while (at < an && a[at] && (a[at] & 0xC0) != 0xC0) at += a[at] + 1;
                    at += (at < an && a[at]) ? 2 : 1;
                    rl = a[at + 8] << 8 | a[at + 9];
                    if (a[at] == 0 && a[at + 1] == 1 && rl == 4 && at + 14 <= an)
                        ip = (long)a[at + 10] << 24 | (long)a[at + 11] << 16 | (long)a[at + 12] << 8 | a[at + 13];
                    at += 10 + rl;
                }
            }
            control(pb, 22);                            /* UDPBfrReturn */
        }
    }
    memset(pb, 0, sizeof pb);
    L(pb, 28) = stream;
    control(pb, 24);                                    /* UDPRelease */
    return ip;
}

/* One request: the header and the body go out, the answer is read into resp until the other side closes.
 * 0 = done; otherwise a text for the user. */
static const char *exchange(long ip, const char *head, long headLen, long bodyLen)
{
    static char rcv[8192];
    char pb[128], line[80], *e;
    short wds[8];
    long stream, t0 = TickCount();
    const char *bad = NULL;
    memset(pb, 0, sizeof pb);
    L(pb, 32) = (long)rcv; L(pb, 36) = sizeof rcv;
    if (control(pb, 30)) return "MacTCP gave no connection";            /* TCPCreate */
    stream = L(pb, 28);
    memset(pb, 0, sizeof pb);
    L(pb, 28) = stream; B(pb, 32) = 30; B(pb, 33) = 1; B(pb, 34) = 0xC0; B(pb, 35) = 30; L(pb, 36) = ip; W(pb, 40) = 443;
    if (control(pb, 32)) bad = "could not connect to the host";         /* TCPActiveOpen */
    if (!bad) {
        wds[0] = (short)headLen; L(wds, 2) = (long)head; wds[3] = (short)bodyLen; L(wds, 8) = (long)body; wds[6] = 0;
        memset(pb, 0, sizeof pb);
        L(pb, 28) = stream; B(pb, 32) = 40; B(pb, 33) = 1; B(pb, 34) = 0xC0; B(pb, 35) = 1; L(pb, 38) = (long)wds;
        if (control(pb, 34)) bad = "could not send the question";       /* TCPSend */
    }
    respLen = 0;
    while (!bad) {
        memset(pb, 0, sizeof pb);
        L(pb, 28) = stream; B(pb, 32) = 2; L(pb, 36) = (long)(resp + respLen); W(pb, 40) = (short)(RESP_MAX - respLen > 4096 ? 4096 : RESP_MAX - respLen);
        control(pb, 37);                                                /* TCPRcv, waits 2 s at most */
        if (netErr == 0) { respLen += (unsigned short)W(pb, 40); if (respLen >= RESP_MAX) break; }
        else if (netErr != -23016) break;                               /* not "nothing yet": closed (-23005) or lost */
        e = sput(line, respLen ? "The answer is coming in: " : "Sent. Waiting for the answer: ");
        e = nput(e, (TickCount() - t0) / 60);
        sput(e, " s. Command-period stops it.");
        setStatus(line);
        if (userStop()) bad = "stopped";
        else if (TickCount() - t0 > 180L * 60) bad = "no answer in three minutes";
    }
    memset(pb, 0, sizeof pb);
    L(pb, 28) = stream; B(pb, 32) = 5; B(pb, 33) = 1; B(pb, 34) = 0xC0;
    control(pb, 38);                                                    /* TCPClose */
    memset(pb, 0, sizeof pb);
    L(pb, 28) = stream;
    control(pb, 42);                                                    /* TCPRelease */
    return bad;
}

/* the request for the conversation so far plus this question, into body; returns its length */
static long makeBody(const char *q, long qn)
{
    char *d = body, *lim = body + BODY_MAX - 64;
    long pl = slen(path), at = 0;
    int responses = pl >= 10 && find(path, pl, pl - 10, "/responses") >= 0;
    d = sput(d, "{\"model\":\"");
    d = jsonText(d, lim, model, slen(model));
    d = sput(d, responses ? "\",\"store\":false,\"instructions\":\"" : "\",\"messages\":[{\"role\":\"system\",\"content\":\"");
    d = jsonText(d, lim, SYSTEM_TEXT, slen(SYSTEM_TEXT));
    d = sput(d, responses ? "\",\"input\":[" : "\"},");
    while (at < histLen) {
        long n = (unsigned char)hist[at + 1] << 8 | (unsigned char)hist[at + 2];
        d = sput(d, hist[at] == 'u' ? "{\"role\":\"user\",\"content\":\"" : "{\"role\":\"assistant\",\"content\":\"");
        d = jsonText(d, lim, hist + at + 3, n);
        d = sput(d, "\"},");
        at += n + 3;
    }
    d = sput(d, "{\"role\":\"user\",\"content\":\"");
    d = jsonText(d, lim, q, qn);
    d = sput(d, "\"}]}");
    return d - body;
}

/* One request to the host in Settings: verb and path, with the first bn bytes of body as what is sent (0 = nothing).
 * The answer is in resp. 0 = done; otherwise a text for the user. */
static const char *talk(const char *verb, const char *p, const char *useKey, long bn)
{
    static char head[700];
    char *e;
    const char *bad;
    long ip;
    setStatus("Connecting through MacTCP...");
    if (!openTcp()) return "MacTCP did not open";
    if (!(ip = lookup(host))) return "the host's name was not found (is Wi-Fi connected?)";
    e = sput(head, verb); e = sput(e, " "); e = sput(e, p);
    e = sput(e, " HTTP/1.0\r\nHost: "); e = sput(e, host);
    if (bn) e = sput(e, "\r\nContent-Type: application/json");
    e = sput(e, "\r\nAuthorization: Bearer "); e = sput(e, useKey);
    if (bn) { e = sput(e, "\r\nContent-Length: "); e = nput(e, bn); }
    e = sput(e, "\r\nConnection: close\r\n\r\n");
    bad = exchange(ip, head, e - head, bn);
    memset(head, 0, sizeof head);                       /* the key was in it */
    return bad;
}
static void logBad(const char *bad)
{
    char t[24], *e;
    logStr("["); logStr(bad);
    if (netErr && netErr != -23016) { e = sput(t, ", MacTCP error "); nput(e, netErr); logStr(t); }
    logStr("]\r\r");
}
static const char NO_KEY[] = "No API key yet. Enter it in Settings (File menu), or put it in a text file named Chat Key.txt in the top folder of the SD card.";

/* "Get List from Host": the host's own list of models (GET .../models beside the path in Settings) becomes the Model menu */
static void getModels(void)
{
    char p[80], *e = p;
    const char *bad, *useKey;
    long at, n, used = 0;
    Handle watch;
    readCardKey();
    useKey = cardKey[0] ? cardKey : key;
    if (!host[0]) { message("Choose Settings from the File menu first: the host's name is needed."); return; }
    if (!useKey[0]) { message(NO_KEY); return; }
    at = find(path, slen(path), 0, "/v1/");
    if (at > 0) { memcpy(p, path, at); e = p + at; }
    sput(e, "/v1/models");
    HiliteControl(sendBtn, 255);
    watch = GetCursor(4);
    if (watch) SetCursor(*watch);
    bad = talk("GET", p, useKey, 0);
    if (bad) logBad(bad);
    else if ((n = modelNames(resp, respLen, fresh, &used, MODELS_ROOM, body, BODY_MAX)) < 0) {
        logStr("[The list of models did not come: "); logStr(body);
        logStr(". Type the model's name in Settings instead; a name that answers is kept in the Model menu.]\r\r");
    } else {
        char t[100];
        memcpy(models, fresh, used);
        modelsUsed = used; modelsCount = n;
        saveModels();
        fillModelMenu();
        e = sput(t, "[The host's list: "); e = nput(e, n);
        sput(e, model[0] ? " models. They are in the Model menu.]\r\r" : " models. Choose one in the Model menu.]\r\r");
        logStr(t);
    }
    idleStatus();
    HiliteControl(sendBtn, 0);
    InitCursor();
    FlushEvents(0x0000FFFFL);
}

static void ask(void)
{
    const char *bad = NULL;
    long qn = TE_W(teIn, TE_LENGTH), bn, an;
    int ok = 0;
    Handle watch;
    const char *useKey;
    if (qn > IN_MAX) qn = IN_MAX;
    memcpy(inbuf, *TE_TEXT(teIn), qn);
    while (qn && (unsigned char)inbuf[qn - 1] <= ' ') qn--;
    if (!qn) return;
    readCardKey();
    useKey = cardKey[0] ? cardKey : key;
    if (!host[0] || !path[0]) { message("Choose Settings from the File menu first: the host's name and the path are needed."); return; }
    if (!useKey[0]) { message(NO_KEY); return; }
    if (!model[0]) { message("Choose a model in the Model menu first (Get List from Host fills it), or type its name in Settings."); return; }
    if (focusLog) { TEDeactivate(teLog); TEActivate(teIn); focusLog = 0; }
    TESetText("", 0, teIn);
    { Rect r = rIn; r.top++; r.left++; r.bottom--; r.right--; EraseRect(&r); TEUpdate(&r, teIn); }
    logStr("You: "); logAdd(inbuf, qn); logStr("\r\r");
    HiliteControl(sendBtn, 255);
    watch = GetCursor(4);
    if (watch) SetCursor(*watch);
    bn = makeBody(inbuf, qn);
    bad = talk("POST", path, useKey, bn);
    if (!bad) {
        an = extractAnswer(resp, respLen, body, BODY_MAX, &ok);
        if (ok) {
            long had = modelsCount;
            logStr(model); logStr(": "); logAdd(body, an); logStr("\r\r");
            histAdd('u', inbuf, qn);
            histAdd('a', body, an);
            listAdd(models, &modelsUsed, &modelsCount, MODELS_ROOM, model);     /* a name that answers belongs in the menu */
            if (modelsCount != had) { saveModels(); fillModelMenu(); }
        } else { logStr("["); logAdd(body, an); logStr("]\r\r"); }
    } else logBad(bad);
    if (!ok) {                                          /* give the question back, to send again */
        TESetText(inbuf, qn, teIn);
        { Rect r = rIn; r.top++; r.left++; r.bottom--; r.right--; EraseRect(&r); TEUpdate(&r, teIn); }
    }
    idleStatus();
    HiliteControl(sendBtn, 0);
    InitCursor();
    FlushEvents(0x0000FFFFL);
}

/* ---------------------------------------------------------------- menus and events */
static void doMenu(long pick)
{
    int menu = (int)(pick >> 16), item = (int)(pick & 0xFFFF);
    unsigned char name[256];
    TEHandle te = focusLog ? teLog : teIn;
    if (menu == mApple) {
        if (item == 1) message("Chat 1.0 for the vintage notebook. Questions go to the host in Settings through MacTCP; the Wi-Fi modem only carries the connection in TLS.");
        else { GetItem(appleMenu, item, name); OpenDeskAcc(name); SetPort(win); }
    } else if (menu == mFile) {
        if (item == 1) {
            histLen = 0;
            scrollTo(0);
            TESetText("", 0, teLog);
            SetCtlMax(sbar, 0);
            InvalRect(&rLog);
        } else if (item == 2) { settings(); readCardKey(); fillModelMenu(); idleStatus(); }
        else if (item == 4) quit = 1;
    } else if (menu == mModel) {
        if (item == 1) getModels();
        else if (item > 2) pickModel(item);
    } else if (menu == mEdit && !SystemEdit(item - 1)) {
        if (item == 3 && !focusLog) TECut(te);
        else if (item == 4 || (item == 3 && focusLog)) {
            long a = TE_W(te, TE_SELSTART), b = TE_W(te, TE_SELEND);
            TECopy(te);
            if (b > a) { ZeroScrap(); PutScrap(b - a, 0x54455854L, *TE_TEXT(te) + a); }      /* 'TEXT', for other programs */
        } else if (item == 5 && !focusLog) TEPaste(te);
        else if (item == 6 && !focusLog) TEDelete(te);
        else if (item == 8) TESetSelect(0, 32767, te);
    }
    HiliteMenu(0);
}

static void click(EventRecord *e)
{
    WindowPtr w;
    ControlHandle c;
    Point p;
    long part = FindWindow(PT(e->where), &w), cp;
    static const Rect drag = { 4, 4, 2000, 2000 };
    if (part == 1) doMenu(MenuSelect(PT(e->where)));
    else if (part == 2) SystemClick(e, w);
    else if (w != win) return;
    else if (part == 4) DragWindow(w, PT(e->where), &drag);
    else if (part == 6) { if (TrackGoAway(w, PT(e->where))) quit = 1; }
    else if (part == 3) {
        p = e->where;
        SetPort(win);
        GlobalToLocal(&p);
        cp = FindControl(PT(p), win, &c);
        if (cp && c == sendBtn) { if (TrackControl(c, PT(p), NULL)) ask(); }
        else if (cp && c == sbar) {
            long old = GetCtlValue(sbar), page = (rLog.bottom - rLog.top - 8) / TE_W(teLog, TE_LINEHEIGHT) - 1;
            if (cp == 129) {                            /* the thumb */
                TrackControl(c, PT(p), NULL);
                TEScroll(0, (old - GetCtlValue(sbar)) * TE_W(teLog, TE_LINEHEIGHT), teLog);
            } else if (TrackControl(c, PT(p), NULL))
                scrollTo(old + (cp == 20 ? -1 : cp == 21 ? 1 : cp == 22 ? -page : cp == 23 ? page : 0));
        } else if (p.v >= rIn.top && p.v < rIn.bottom && p.h < rIn.right) {
            if (focusLog) { TEDeactivate(teLog); TEActivate(teIn); focusLog = 0; }
            TEClick(PT(p), (e->modifiers & 0x0200) != 0, teIn);
        } else if (p.v >= rLog.top && p.v < rLog.bottom && p.h < rLog.right) {
            if (!focusLog) { TEDeactivate(teIn); TEActivate(teLog); focusLog = 1; }
            TEClick(PT(p), (e->modifiers & 0x0200) != 0, teLog);
        }
    }
}

static MenuHandle menu(int id, const char *title, const char *items)
{
    unsigned char p[256];
    MenuHandle m;
    c2p(title, p);
    m = NewMenu(id, p);
    c2p(items, p);
    if (items[0]) AppendMenu(m, p);
    InsertMenu(m, 0);
    return m;
}

int main(void)
{
    static const Rect bounds = { 50, 100, 488, 700 };   /* 600 x 438 inside */
    Rect r, d;
    unsigned char p[64];
    EventRecord e;
    MaxApplZone();
    MoreMasters(); MoreMasters();
    InitGraf(QDPort());
    InitFonts();
    InitWindows();
    InitMenus();
    TEInit();
    InitDialogs(NULL);
    InitCursor();
    FlushEvents(0x0000FFFFL);
    resp = NewPtrClear(RESP_MAX + 16);
    body = NewPtrClear(BODY_MAX + 16);
    hist = NewPtrClear(HIST_MAX + 16);
    inbuf = NewPtrClear(IN_MAX + 16);
    models = NewPtrClear(MODELS_ROOM + 16);
    fresh = NewPtrClear(MODELS_ROOM + 16);
    if (!resp || !body || !hist || !inbuf || !models || !fresh) { SysBeep(5); return 1; }
    appleMenu = menu(mApple, "\024", "About Chat...;(-");
    AddResMenu(appleMenu, 0x44525652L);                 /* 'DRVR' */
    menu(mFile, "File", "New Chat/N;Settings...;(-;Quit/Q");
    menu(mEdit, "Edit", "Undo/Z;(-;Cut/X;Copy/C;Paste/V;Clear;(-;Select All/A");
    modelMenu = menu(mModel, "Model", "Get List from Host;(-");
    DrawMenuBar();
    c2p("Chat", p);
    win = NewWindow(NULL, &bounds, p, 1, 4, (void *)-1L, 1, 0);
    SetPort(win);
    TextFont(3);                                        /* Geneva */
    TextSize(12);
    rLog.top = 6; rLog.left = 6; rLog.bottom = 334; rLog.right = 579;
    rIn.top = 344; rIn.left = 6; rIn.bottom = 414; rIn.right = 500;
    r.top = 5; r.left = 578; r.bottom = 335; r.right = 594;
    sbar = NewControl(win, &r, (const unsigned char *)"", 1, 0, 0, 0, 16, 0);
    r.top = 346; r.left = 512; r.bottom = 368; r.right = 590;
    c2p("Send", p);
    sendBtn = NewControl(win, &r, p, 1, 0, 0, 1, 0, 0);
    d = rLog; d.top += 4; d.left += 4; d.bottom -= 4; d.right -= 4;
    teLog = TENew(&d, &d);
    d = rIn; d.top += 4; d.left += 4; d.bottom -= 4; d.right -= 4;
    teIn = TENew(&d, &d);
    TEActivate(teIn);
    rStatus.top = 417; rStatus.left = 6; rStatus.bottom = 436; rStatus.right = 594;     /* one line across the bottom */
    loadSettings();
    loadModels();
    fillModelMenu();
    readCardKey();
    idleText(status);
    if (!(key[0] || cardKey[0])) logStr("Welcome. Put your API key in a text file named Chat Key.txt on the SD card, or enter it in Settings (File menu). Then choose a model in the Model menu.\r\r");
    else if (!model[0] && !modelsCount) logStr("Welcome. Choose Get List from Host in the Model menu, then a model there. Then type a question below and press Return.\r\r");
    else if (!model[0]) logStr("Welcome. Choose a model in the Model menu. Then type a question below and press Return.\r\r");
    else logStr("Type a question below and press Return.\r\r");
    while (!quit) {
        if (!WaitNextEvent(-1, &e, 20, NULL)) { if (!focusLog) TEIdle(teIn); continue; }
        switch (e.what) {
        case 1: click(&e); break;
        case 3: case 5: {
            char c = (char)(e.message & 0xFF);
            if (e.modifiers & 0x0100) { if (e.what == 3) doMenu(MenuKey(c)); }
            else if (c == '\r' || c == 3) ask();
            else {
                if (focusLog) { TEDeactivate(teLog); TEActivate(teIn); focusLog = 0; }
                if (TE_W(teIn, TE_LENGTH) < IN_MAX || c == 8) TEKey(c, teIn);
            }
            break; }
        case 6:
            if ((WindowPtr)e.message == win) { BeginUpdate(win); EraseRect(&((Rect){ 0, 0, 438, 600 })); drawAll(); EndUpdate(win); }
            break;
        case 8:
            if ((WindowPtr)e.message == win) {
                SetPort(win);
                if (e.modifiers & 1) { TEActivate(focusLog ? teLog : teIn); HiliteControl(sbar, 0); }
                else { TEDeactivate(focusLog ? teLog : teIn); HiliteControl(sbar, 255); }
            }
            break;
        }
    }
    return 0;
}

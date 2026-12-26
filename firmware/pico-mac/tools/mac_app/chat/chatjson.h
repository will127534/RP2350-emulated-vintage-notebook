/* The parts of Chat that only handle text: strings, the Mac's character set, JSON in and out, the reading of an HTTP answer.
 * Kept apart from chat.c so that test_json.c can run them on any computer. Needs memcpy. */
static long slen(const char *s) { long n = 0; while (s[n]) n++; return n; }
static char *sput(char *d, const char *s) { while (*s) *d++ = *s++; *d = 0; return d; }
static char *nput(char *d, long v)
{
    char t[12];
    int n = 0;
    unsigned long u = v < 0 ? -(unsigned long)v : (unsigned long)v;
    if (v < 0) *d++ = '-';
    do { t[n++] = (char)('0' + u % 10); u /= 10; } while (u);
    while (n) *d++ = t[--n];
    *d = 0;
    return d;
}
static long find(const char *b, long n, long from, const char *what)
{
    long m = slen(what), i, j;
    for (i = from; i + m <= n; i++) {
        for (j = 0; j < m && b[i + j] == what[j]; j++) {}
        if (j == m) return i;
    }
    return -1;
}

/* The API key out of the text of a key file: the first line that is not empty and does not start with '#'. A name and '='
 * in front (OPENAI_API_KEY=...) and quotes around it are dropped ('=' signs at the very end belong to the key); a byte-order mark and the zero bytes of a 16-bit text
 * file are passed over. Only printable ASCII counts. Returns the key's length, 0 = none. */
static long keyFromText(const char *t, long n, char *out, long room)
{
    long i = 0, k = 0, eq = -1, j;
    int named = 1;
    out[0] = 0;
    while (i < n) {
        unsigned char c = (unsigned char)t[i];
        if (c == 0 || c == 0xEF || c == 0xBB || c == 0xBF || c == 0xFF || c == 0xFE || c == ' ' || c == '\t' || c == '\r' || c == '\n') { i++; continue; }
        if (c != '#') break;
        while (i < n && t[i] != '\n' && t[i] != '\r') i++;
    }
    for (; i < n && t[i] != '\n' && t[i] != '\r' && k < room - 1; i++) {
        unsigned char c = (unsigned char)t[i];
        if (c == 0) continue;
        if (c == '=' && eq < 0 && named && k) { eq = k; }
        else if (eq < 0 && !((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == ' ')) named = 0;
        out[k++] = (char)c;
    }
    out[k] = 0;
    for (j = eq + 1; eq >= 0 && j < k && (out[j] == '=' || out[j] == ' ' || out[j] == '"' || out[j] == '\''); j++) {}
    if (eq >= 0 && j < k) { for (j = eq + 1; j <= k; j++) out[j - eq - 1] = out[j]; k -= eq + 1; }    /* a name in front */
    while (k && ((unsigned char)out[k - 1] <= ' ' || out[k - 1] == '"' || out[k - 1] == '\'')) out[--k] = 0;
    for (j = 0; j < k && ((unsigned char)out[j] <= ' ' || out[j] == '"' || out[j] == '\''); j++) {}
    if (j) { for (i = j; i <= k; i++) out[i - j] = out[i]; k -= j; }
    for (j = 0; j < k; j++) if ((unsigned char)out[j] < 0x21 || (unsigned char)out[j] > 0x7E) { out[j] = 0; k = j; break; }
    return k;
}

/* ---------------------------------------------------------------- characters: the Mac's set <-> Unicode */
static const unsigned char MR80[32] = { 0xC4, 0xC5, 0xC7, 0xC9, 0xD1, 0xD6, 0xDC, 0xE1, 0xE0, 0xE2, 0xE4, 0xE3, 0xE5, 0xE7, 0xE9, 0xE8,
                                        0xEA, 0xEB, 0xED, 0xEC, 0xEE, 0xEF, 0xF1, 0xF3, 0xF2, 0xF4, 0xF6, 0xF5, 0xFA, 0xF9, 0xFB, 0xFC };

static char *macChar(char *d, unsigned long u)          /* one Unicode character as the Mac shows it */
{
    int i;
    if (u < 0x80) { *d++ = (char)u; return d; }
    for (i = 0; i < 32; i++) if (MR80[i] == u) { *d++ = (char)(0x80 + i); return d; }
    switch (u) {
    case 0x2018: *d++ = (char)0xD4; break;
    case 0x2019: case 0x2032: *d++ = (char)0xD5; break;
    case 0x201C: *d++ = (char)0xD2; break;
    case 0x201D: case 0x2033: *d++ = (char)0xD3; break;
    case 0x2010: case 0x2011: case 0x2212: *d++ = '-'; break;
    case 0x2012: case 0x2013: *d++ = (char)0xD0; break;
    case 0x2014: case 0x2015: *d++ = (char)0xD1; break;
    case 0x2026: *d++ = (char)0xC9; break;
    case 0x2022: case 0xB7: *d++ = (char)0xA5; break;
    case 0xA0: case 0x2009: case 0x202F: *d++ = ' '; break;
    case 0xD7: *d++ = 'x'; break;
    case 0xB0: *d++ = (char)0xA1; break;
    case 0x2192: *d++ = '-'; *d++ = '>'; break;
    case 0xFEFF: case 0x200B: break;
    default: *d++ = '?';
    }
    return d;
}

/* text typed on the Mac -> the inside of a JSON string; returns the end, never writes past lim */
static char *jsonText(char *d, char *lim, const char *s, long n)
{
    static const char hex[] = "0123456789abcdef";
    long i;
    for (i = 0; i < n && d + 8 < lim; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '"' || c == '\\') { *d++ = '\\'; *d++ = (char)c; }
        else if (c == '\r' || c == '\n') { *d++ = '\\'; *d++ = 'n'; }
        else if (c < 0x20) *d++ = ' ';
        else if (c < 0x80) *d++ = (char)c;
        else {
            unsigned u = c < 0xA0 ? MR80[c - 0x80] : c == 0xD2 || c == 0xD3 ? '"' : c == 0xD4 || c == 0xD5 ? '\'' : c == 0xD0 || c == 0xD1 ? '-' : '?';
            if (u < 0x80) *d++ = (char)u;
            else { *d++ = '\\'; *d++ = 'u'; *d++ = '0'; *d++ = '0'; *d++ = hex[u >> 4]; *d++ = hex[u & 15]; }
        }
    }
    return d;
}

static int hexv(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }

/* The JSON string whose opening quote is at b[at], as Mac text, written over the start of out (room bytes). Returns its length. */
static long jsonString(const char *b, long n, long at, char *out, long room)
{
    char *d = out, *lim = out + room - 4;
    long i = at + 1;
    while (i < n && b[i] != '"' && d < lim) {
        unsigned long u;
        unsigned char c = (unsigned char)b[i++];
        if (c == '\\' && i < n) {
            char e = b[i++];
            if (e == 'n') { *d++ = '\r'; continue; }
            if (e == 't') { *d++ = ' '; continue; }
            if (e == 'r' || e == 'b' || e == 'f') continue;
            if (e != 'u' || i + 4 > n) { *d++ = e; continue; }
            u = (unsigned long)((hexv(b[i]) << 12) | (hexv(b[i + 1]) << 8) | (hexv(b[i + 2]) << 4) | hexv(b[i + 3]));
            i += 4;
            if (u >= 0xD800 && u < 0xDC00) { if (i + 6 <= n && b[i] == '\\') i += 6; u = 0xFFFD; }       /* a pair: not in the Mac's set */
        } else if (c < 0x80) { *d++ = (char)c; continue; }
        else {
            int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
            u = c & (0x3F >> more);
            while (more-- > 0 && i < n && ((unsigned char)b[i] & 0xC0) == 0x80) u = (u << 6) | ((unsigned char)b[i++] & 0x3F);
        }
        d = macChar(d, u);
    }
    return d - out;
}

/* from 'from' on: the first "key" whose value is a string; returns where that string's quote is, or -1 */
static long stringValue(const char *b, long n, long from, const char *keyq)
{
    long m = slen(keyq), i = from;
    while ((i = find(b, n, i, keyq)) >= 0) {
        long j = i + m;
        while (j < n && (b[j] == ' ' || b[j] == ':' || b[j] == '\n' || b[j] == '\r' || b[j] == '\t')) j++;
        if (j < n && b[j] == '"') return j;
        i += m;
    }
    return -1;
}

/* An HTTP body sent in chunks, made whole in place; returns the new length. */
static long dechunk(char *b, long n)
{
    long at = 0, out = 0;
    while (at < n) {
        long size = 0;
        int v;
        while (at < n && (v = hexv(b[at])) >= 0) { size = size * 16 + v; at++; }
        while (at < n && b[at] != '\n') at++;
        at++;
        if (size <= 0 || at + size > n) break;
        memcpy(b + out, b + at, size);
        out += size;
        at += size + 2;
    }
    return out;
}

/* r holds a whole HTTP answer (n bytes): the model's text, or the error's, goes to out. Returns its length; *ok = it is an answer. */
static long extractAnswer(char *r, long n, char *out, long room, int *ok)
{
    long hdr = find(r, n, 0, "\r\n\r\n"), at, st = 0, i, len;
    char *e;
    *ok = 0;
    if (n < 12 || hdr < 0)
        return sput(out, n ? "the answer was cut short" : "the connection was closed without an answer (the modem's log at http://10.0.5.1/log says why)") - out;
    for (i = 9; i < 12; i++) st = st * 10 + (r[i] - '0');
    at = hdr + 4;
    if (find(r, hdr, 0, "chunked") >= 0) n = at + dechunk(r + at, n - at);
    if (st == 200) {
        long j = find(r, n, at, "\"output_text\"");
        j = j >= 0 ? stringValue(r, n, j, "\"text\"") : -1;
        if (j < 0) { j = find(r, n, at, "\"message\""); j = j >= 0 ? stringValue(r, n, j, "\"content\"") : -1; }
        if (j < 0) { j = find(r, n, at, "\"output\""); j = j >= 0 ? stringValue(r, n, j, "\"text\"") : -1; }      /* "text" ahead of its "type" */
        if (j >= 0) {
            len = jsonString(r, n, j, out, room);
            while (len && (unsigned char)out[len - 1] <= ' ') len--;
            *ok = len > 0;
            if (len) return len;
        }
        return sput(out, "the answer had no text in it") - out;
    }
    e = sput(out, "the host said ");
    e = nput(e, st);
    i = find(r, n, at, "\"error\"");
    i = stringValue(r, n, i < 0 ? at : i, "\"message\"");
    if (i >= 0) { e = sput(e, ": "); e += jsonString(r, n, i, e, 600); }
    return e - out;
}

/* ---------------------------------------------------------------- the list of model names */
#define MODELS_MAX 100                  /* names kept */
#define MODEL_NAME_MAX 58               /* a longer name is left out */

static int scmp(const char *a, const char *b)
{
    while (*a && *a == *b) { a++; b++; }
    return (unsigned char)*a - (unsigned char)*b;
}

/* list: names one after the other, each ended by a zero, in alphabetical order; *used bytes, *count names.
 * Puts name in. 1 = it is in the list now (or was already), 0 = no room or no name. */
static int listAdd(char *list, long *used, long *count, long room, const char *name)
{
    long len = slen(name), p = 0, i, j;
    if (!len || len > MODEL_NAME_MAX) return 0;
    for (i = 0; i < *count; i++) {
        int c = scmp(list + p, name);
        if (!c) return 1;
        if (c > 0) break;
        p += slen(list + p) + 1;
    }
    if (*count >= MODELS_MAX || *used + len + 1 > room) return 0;
    for (j = *used - 1; j >= p; j--) list[j + len + 1] = list[j];
    memcpy(list + p, name, len + 1);
    *used += len + 1;
    (*count)++;
    return 1;
}

/* names of things on a host's list that do not chat: speech, pictures, search vectors, moderation.
 * One text with zeros in it, not a table of pointers: on the Mac this code runs wherever it was loaded, and a pointer
 * stored in a table would still hold the address from the build. */
static int notForChat(const char *name)
{
    static const char kinds[] = "embedding\0whisper\0tts\0dall-e\0image\0audio\0realtime\0transcribe\0moderation\0sora\0";
    long n = slen(name);
    const char *k;
    for (k = kinds; *k; k += slen(k) + 1) if (find(name, n, 0, k) >= 0) return 1;
    return 0;
}

/* r holds a whole HTTP answer to "GET .../models" (n bytes): every "id" in it that can chat goes into list (see listAdd).
 * Returns how many names the list has; -1 = no list came, and err says why (a text ended by a zero). */
static long modelNames(char *r, long n, char *list, long *used, long room, char *err, long errRoom)
{
    long hdr = find(r, n, 0, "\r\n\r\n"), at, st = 0, i, count = 0;
    int ok;
    *used = 0;
    if (n >= 12 && hdr >= 0) for (i = 9; i < 12; i++) st = st * 10 + (r[i] - '0');
    if (st != 200) {
        i = extractAnswer(r, n, err, errRoom - 1, &ok);
        err[i] = 0;
        return -1;
    }
    at = hdr + 4;
    if (find(r, hdr, 0, "chunked") >= 0) n = at + dechunk(r + at, n - at);
    while ((at = stringValue(r, n, at, "\"id\"")) >= 0) {
        char name[MODEL_NAME_MAX + 8];
        long len = jsonString(r, n, at, name, sizeof name);
        name[len] = 0;
        at++;
        if (len && len <= MODEL_NAME_MAX && !notForChat(name)) listAdd(list, used, &count, room, name);
    }
    if (!count) { sput(err, "the host's list had no model names in it"); return -1; }
    return count;
}

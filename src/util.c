#include "minic.h"

/* ---------- memory primitives ---------- */
void *memcpy(void *d, const void *s, usize n) {
    u8 *dp = (u8*)d; const u8 *sp = (const u8*)s;
    while (n >= 32) {
        ((u64*)dp)[0] = ((const u64*)sp)[0]; ((u64*)dp)[1] = ((const u64*)sp)[1];
        ((u64*)dp)[2] = ((const u64*)sp)[2]; ((u64*)dp)[3] = ((const u64*)sp)[3];
        dp += 32; sp += 32; n -= 32;
    }
    while (n >= 8) { *(u64*)dp = *(const u64*)sp; dp += 8; sp += 8; n -= 8; }
    while (n--) *dp++ = *sp++;
    return d;
}
void *memmove(void *d, const void *s, usize n) {
    u8 *dp = (u8*)d; const u8 *sp = (const u8*)s;
    if (dp < sp) { while (n--) *dp++ = *sp++; }
    else { dp += n; sp += n; while (n--) *--dp = *--sp; }
    return d;
}
void *memset(void *d, int c, usize n) {
    u8 *dp = (u8*)d;
    u8 b = (u8)c;
    if (!n) return d;
    while (n && ((usize)dp & 7)) { *dp++ = b; n--; }
    u64 w = (u64)b * 0x0101010101010101ULL;
    while (n >= 32) { ((u64*)dp)[0] = w; ((u64*)dp)[1] = w; ((u64*)dp)[2] = w; ((u64*)dp)[3] = w; dp += 32; n -= 32; }
    while (n >= 8) { *(u64*)dp = w; dp += 8; n -= 8; }
    while (n--) *dp++ = b;
    return d;
}
int memcmp(const void *a, const void *b, usize n) {
    const u8 *x = (const u8*)a, *y = (const u8*)b;
    while (n--) { if (*x != *y) return (int)*x - (int)*y; x++; y++; }
    return 0;
}
usize strlen(const char *s) { usize n = 0; while (s[n]) n++; return n; }
int strcmp(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return (int)(u8)*a - (int)(u8)*b;
}
int strncmp(const char *a, const char *b, usize n) {
    while (n && *a && *a == *b) { a++; b++; n--; }
    if (!n) return 0;
    return (int)(u8)*a - (int)(u8)*b;
}
const char *strchr(const char *s, int c) {
    while (*s) { if (*s == (char)c) return s; s++; }
    return c == 0 ? s : NULL;
}
const char *strstr(const char *h, const char *n) {
    usize nl = strlen(n);
    if (!nl) return h;
    for (; *h; h++) if (*h == *n && !memcmp(h, n, nl)) return h;
    return NULL;
}
int cstr_has_suffix(const char *s, const char *suf) {
    usize sl = strlen(s), fl = strlen(suf);
    if (fl > sl) return 0;
    return memcmp(s + sl - fl, suf, fl) == 0;
}
int cstr_has_prefix(const char *s, const char *pre) {
    usize pl = strlen(pre);
    return strncmp(s, pre, pl) == 0;
}

/* ---------- allocator (bump arena, mmap fallback) ---------- */
static u8 g_arena[384 * 1024] __attribute__((aligned(16)));
static usize g_arena_pos = 0;
usize arena_used(void) { return g_arena_pos; }
void *arena_alloc_raw(usize n) {
    n = (n + 15) & ~(usize)15;
    if (n == 0) n = 16;
    if (g_arena_pos + n <= sizeof(g_arena)) {
        void *p = &g_arena[g_arena_pos];
        g_arena_pos += n;
        return p;
    }
    i64 r = sys_mmap_anon((n + 4095) & ~(usize)4095);
    if (r < 0 && r > -4096) return NULL;
    return (void*)r;
}
void *arena_alloc(usize n) {
    void *p = arena_alloc_raw(n);
    if (p) {
        usize z = (n + 15) & ~(usize)15;
        if (z) zero_mem(p, z);
    }
    return p;
}
void *xmalloc(usize n) { return arena_alloc(n); }
char *xstrndup(const char *s, usize n) {
    char *p = (char*)arena_alloc(n + 1);
    if (!p) return NULL;
    memcpy(p, s, n); p[n] = 0;
    return p;
}
char *xstrdup(const char *s) { return xstrndup(s, strlen(s)); }

/* ---------- string builder ---------- */
void sb_init(SB *sb, char *stackbuf, usize cap) {
    sb->buf = stackbuf; sb->len = 0; sb->cap = cap; sb->fixed = 1; sb->err = 0;
    if (cap) stackbuf[0] = 0;
}
void sb_clear(SB *sb) { sb->len = 0; if (sb->cap) sb->buf[0] = 0; }
void sb_reserve(SB *sb, usize extra) {
    if (sb->err) return;
    if (sb->len + extra + 1 <= sb->cap) return;
    usize ncap = sb->cap ? sb->cap * 2 : 256;
    while (ncap < sb->len + extra + 1) ncap *= 2;
    if (!sb->fixed && sb->buf) {
        /* grow by mmap copy: old is arena so cannot free safely; allocate new */
    }
    char *nb = (char*)arena_alloc(ncap);
    if (!nb) { sb->err = 1; return; }
    if (sb->len) memcpy(nb, sb->buf, sb->len);
    sb->buf = nb; sb->cap = ncap; sb->fixed = 0;
}
void sb_putc(SB *sb, char c) {
    sb_reserve(sb, 1);
    if (sb->err) return;
    sb->buf[sb->len++] = c; sb->buf[sb->len] = 0;
}
void sb_putmem(SB *sb, const void *p, usize n) {
    if (!n) return;
    sb_reserve(sb, n);
    if (sb->err) return;
    memcpy(sb->buf + sb->len, p, n);
    sb->len += n; sb->buf[sb->len] = 0;
}
void sb_puts(SB *sb, const char *s) { if (s) sb_putmem(sb, s, strlen(s)); }
void sb_putn(SB *sb, const char *s, usize n) { if (s && n) sb_putmem(sb, s, n); }
void sb_int(SB *sb, i64 v) {
    char b[32]; int i = 0;
    if (v < 0) { sb_putc(sb, '-'); v = -v; }
    if (!v) { sb_putc(sb, '0'); return; }
    while (v) { b[i++] = (char)('0' + v % 10); v /= 10; }
    while (i) sb_putc(sb, b[--i]);
}
void sb_uint_hex(SB *sb, u64 v, int minwidth) {
    const char *h = "0123456789abcdef";
    char b[20]; int i = 0;
    if (!v) b[i++] = '0';
    while (v) { b[i++] = h[v & 15]; v >>= 4; }
    while (i < minwidth) b[i++] = '0';
    while (i) sb_putc(sb, b[--i]);
}
void sb_flush_fd(SB *sb, int fd) {
    usize off = 0;
    while (off < sb->len) {
        i64 r = sys_write(fd, sb->buf + off, sb->len - off);
        if (r <= 0) { if (r == -EINTR) continue; break; }
        off += (usize)r;
    }
    sb->len = 0;
}

/* ---------- env ---------- */
#define ENV_HT_SIZE 256
static const char *g_env_ht[ENV_HT_SIZE];
static char *const *g_env_ht_for = NULL;
static u64 env_key_hash(const char *s, usize len) {
    u64 h = 1469598103934665603ULL;
    for (usize i = 0; i < len; i++) { h ^= (u8)s[i]; h *= 1099511628211ULL; }
    return h;
}
static void env_ht_build(char *const *envp) {
    g_env_ht_for = envp;
    for (int i = 0; i < ENV_HT_SIZE; i++) g_env_ht[i] = NULL;
    int total = 0;
    for (int i = 0; envp && envp[i]; i++) total++;
    if (total > ENV_HT_SIZE - 16) { g_env_ht_for = NULL; return; }
    for (int i = 0; envp && envp[i]; i++) {
        const char *e = envp[i];
        const char *eq = strchr(e, '=');
        if (!eq) continue;
        usize kl = (usize)(eq - e);
        u64 h = env_key_hash(e, kl) & (ENV_HT_SIZE - 1);
        while (g_env_ht[h]) h = (h + 1) & (ENV_HT_SIZE - 1);
        g_env_ht[h] = e;
    }
}
const char *env_lookup(char *const *envp, const char *name) {
    if (g_env_ht_for != envp) env_ht_build(envp);
    if (!g_env_ht_for) {
        usize nl0 = strlen(name);
        for (int i = 0; envp && envp[i]; i++)
            if (!strncmp(envp[i], name, nl0) && envp[i][nl0] == '=') return envp[i] + nl0 + 1;
        return NULL;
    }
    usize nl = strlen(name);
    u64 h = env_key_hash(name, nl) & (ENV_HT_SIZE - 1);
    while (g_env_ht[h]) {
        const char *e = g_env_ht[h];
        if (!strncmp(e, name, nl) && e[nl] == '=') return e + nl + 1;
        h = (h + 1) & (ENV_HT_SIZE - 1);
    }
    /* fallback linear for tables with collisions beyond full? build covers all; but if env >200 entries table could fill */
    for (int i = 0; envp && envp[i]; i++) {
        if (!strncmp(envp[i], name, nl) && envp[i][nl] == '=') return envp[i] + nl + 1;
    }
    return NULL;
}
char *get_env(const char *name) { return (char*)env_lookup(g_envp, name); }
int env_is_set(const char *name) { const char *v = get_env(name); return v && *v; }
void set_var(char *const *envp, char *name, char *val) {
    (void)envp; (void)name; (void)val;
}
const char *star_shell(void) {
    const char *s = get_env("STARSHIP_SHELL");
    return s ? s : "";
}

/* ---------- paths / files ---------- */
int path_join(char *out, usize cap, const char *a, const char *b) {
    usize al = strlen(a), bl = strlen(b);
    while (bl && *b == '/') { b++; bl--; }
    if (al + 1 + bl + 1 > cap) return -1;
    memcpy(out, a, al);
    usize n = al;
    if (n == 0 || out[n-1] != '/') out[n++] = '/';
    memcpy(out + n, b, bl); n += bl;
    out[n] = 0;
    return 0;
}
const char *path_basename(const char *p) {
    const char *s = p + strlen(p);
    while (s > p && s[-1] == '/') s--;
    const char *e = s;
    while (s > p && s[-1] != '/') s--;
    if (s == e) return p;
    static char b[512];
    usize n = (usize)(e - s); if (n >= sizeof(b)) n = sizeof(b) - 1;
    memcpy(b, s, n); b[n] = 0;
    return b;
}
void basename_into(const char *p, char *out, usize cap) {
    const char *s = p + strlen(p);
    while (s > p && s[-1] == '/') s--;
    const char *e = s;
    while (s > p && s[-1] != '/') s--;
    usize n = (usize)(e - s); if (n >= cap) n = cap - 1;
    memcpy(out, s, n); out[n] = 0;
}
int path_dirname(const char *p, char *out, usize cap) {
    usize n = strlen(p);
    while (n > 1 && p[n-1] == '/') n--;
    while (n > 0 && p[n-1] != '/') n--;
    if (n == 0) { if (cap < 2) return -1; out[0] = '.'; out[1] = 0; return 0; }
    while (n > 1 && p[n-1] == '/') n--;
    if (n >= cap) return -1;
    memcpy(out, p, n); out[n] = 0;
    return 0;
}
int file_exists(const char *path) {
    struct kstat st;
    return sys_kstat(path, &st) == 0;
}
int dir_exists(const char *path) {
    struct kstat st;
    if (sys_kstat(path, &st) != 0) return 0;
    return (st.st_mode & S_IFMT) == S_IFDIR;
}
i64 file_size(const char *path) {
    struct kstat st;
    if (sys_kstat(path, &st) != 0) return -1;
    return (i64)st.st_size;
}
char *read_file_cstr(const char *path, usize maxlen, usize *outlen) {
    i64 fd = sys_openat(AT_FDCWD, path, O_RDONLY | O_CLOEXEC, 0);
    if (fd < 0) return NULL;
    usize cap = 256;
    if (maxlen + 1 < cap) cap = maxlen + 1;
    char *buf = (char*)arena_alloc_raw(cap + 1);
    if (!buf) { sys_close((int)fd); return NULL; }
    usize len = 0;
    for (;;) {
        if (len >= maxlen) break;
        if (len == cap) {
            /* grow */
            i64 fsz = -1;
            struct kstat st;
            if (sys_fstat((int)fd, &st) == 0) fsz = st.st_size;
            usize ncap = cap;
            if (fsz > (i64)len && (usize)fsz + 1 > ncap) ncap = (usize)fsz + 1;
            else ncap = cap * 2;
            if (ncap > maxlen + 1) ncap = maxlen + 1;
            if (ncap <= cap) break;
            char *nb = (char*)arena_alloc_raw(ncap + 1);
            if (!nb) break;
            memcpy(nb, buf, len);
            buf = nb; cap = ncap;
        }
        usize want = cap - len;
        if (want > maxlen - len) want = maxlen - len;
        i64 r = sys_read((int)fd, buf + len, want);
        if (r < 0) { if (r == -EINTR) continue; break; }
        if (r == 0) break;
        len += (usize)r;
    }
    sys_close((int)fd);
    if (len > maxlen) len = maxlen;
    buf[len] = 0;
    if (outlen) *outlen = len;
    return buf;
}
int read_file_alloc(const char *path, char **out, usize *outlen, usize maxlen) {
    char *s = read_file_cstr(path, maxlen, outlen);
    if (!s) return -1;
    *out = s;
    return 0;
}
char *home_dir(void) {
    const char *h = get_env("HOME");
    if (h && *h) return (char*)h;
    return (char*)"/";
}
int canonicalize_rel(char *out, usize cap, const char *in) {
    usize n = strlen(in);
    if (n >= cap) return -1;
    memcpy(out, in, n + 1);
    return 0;
}

/* ---------- numbers ---------- */
int parse_int(const char *s, i64 *out) {
    if (!s) return 0;
    while (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r') s++;
    int neg = 0;
    if (*s == '+' || *s == '-') { neg = (*s == '-'); s++; }
    int base = 10;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) { base = 16; s += 2; }
    else if (s[0] == '0' && (s[1] == 'o' || s[1] == 'O')) { base = 8; s += 2; }
    else if (s[0] == '0' && (s[1] == 'b' || s[1] == 'B')) { base = 2; s += 2; }
    int any = 0;
    u64 v = 0;
    u64 limit = neg ? 9223372036854775808ULL : 9223372036854775807ULL;
    while (*s && *s != ' ' && *s != '\t' && *s != '\n' && *s != '\r') {
        char c = *s;
        int d;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (base == 16 && c >= 'a' && c <= 'f') d = c - 'a' + 10;
        else if (base == 16 && c >= 'A' && c <= 'F') d = c - 'A' + 10;
        else if (c == '_') { s++; continue; }
        else return 0;
        if (d >= base) return 0;
        if (v > (limit - (u64)d) / (u64)base) return 0;
        v = v * (u64)base + (u64)d;
        any = 1;
        s++;
    }
    if (!any) return 0;
    while (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r') s++;
    if (*s) return 0;
    if (neg) *out = (v == 9223372036854775808ULL) ? (-9223372036854775807LL - 1) : -(i64)v;
    else *out = (i64)v;
    return 1;
}
int parse_bool(const char *s, int *out) {
    if (!s) return 0;
    if (!strcmp(s, "true")) { *out = 1; return 1; }
    if (!strcmp(s, "false")) { *out = 0; return 1; }
    return 0;
}
int cstr_to_int(const char *s, i64 *out) { return parse_int(s, out); }

u64 hash64(const char *s) {
    u64 h = 1469598103934665603ULL;
    while (*s) { h ^= (u8)*s++; h *= 1099511628211ULL; }
    return h;
}
i64 now_ms(void) {
    struct timespec ts;
    sys_clock_gettime(0, &ts);
    return ts.sec * 1000 + ts.nsec / 1000000;
}

/* ---------- utf8 width ---------- */
int utf8_width(const char *s, usize *bytes) {
    const u8 *p = (const u8*)s;
    u32 cp; usize n = 1;
    if (p[0] < 0x80) { cp = p[0]; n = 1; }
    else if ((p[0] & 0xE0) == 0xC0 && p[1]) { cp = ((u32)(p[0]&0x1F)<<6) | (p[1]&0x3F); n = 2; }
    else if ((p[0] & 0xF0) == 0xE0 && p[1] && p[2]) { cp = ((u32)(p[0]&0x0F)<<12) | ((u32)(p[1]&0x3F)<<6) | (p[2]&0x3F); n = 3; }
    else if ((p[0] & 0xF8) == 0xF0 && p[1] && p[2] && p[3]) { cp = ((u32)(p[0]&0x07)<<18) | ((u32)(p[1]&0x3F)<<12) | ((u32)(p[2]&0x3F)<<6) | (p[3]&0x3F); n = 4; }
    else { cp = p[0]; n = 1; }
    if (bytes) *bytes = n;
    if (cp == 0) return 0;
    if (cp < 32 || (cp >= 0x7f && cp < 0xa0)) return 0;
    if ((cp >= 0x300 && cp <= 0x36f) || (cp >= 0x1ab0 && cp <= 0x1aff) || (cp >= 0x1dc0 && cp <= 0x1dff) ||
        (cp >= 0x20d0 && cp <= 0x20ff) || (cp >= 0xfe20 && cp <= 0xfe2f)) return 0;
    if (cp == 0x200d || (cp >= 0xfe00 && cp <= 0xfe0f) || (cp >= 0x1f3fb && cp <= 0x1f3ff) ||
        (cp >= 0xe0100 && cp <= 0xe01ef)) return 0;
    if ((cp >= 0x1100 && cp <= 0x115f) || (cp >= 0x2e80 && cp <= 0xa4cf) || (cp >= 0xac00 && cp <= 0xd7a3) ||
        (cp >= 0xf900 && cp <= 0xfaff) || (cp >= 0xfe10 && cp <= 0xfe19) || (cp >= 0xfe30 && cp <= 0xfe6f) ||
        (cp >= 0xff00 && cp <= 0xff60) || (cp >= 0xffe0 && cp <= 0xffe6) || (cp >= 0x1f300 && cp <= 0x1faff) ||
        (cp >= 0x20000 && cp <= 0x3fffd)) return 2;
    return 1;
}
usize visible_width(const char *s) {
    usize w = 0;
    while (s && *s) {
        usize n; int cw;
        if ((u8)*s == 0x1b) {
            /* skip ANSI CSI */
            s++;
            if (*s == '[') { s++; while (*s && !((*s >= '@' && *s <= '~'))) s++; if (*s) s++; }
            continue;
        }
        if (s[0] == '\\' && (s[1] == '[' || s[1] == ']')) { s += 2; continue; }
        if (s[0] == '%' && s[1] == '{') { s += 2; while (*s && !(s[0]=='%' && s[1]=='}')) s++; if (*s) s += 2; continue; }
        cw = utf8_width(s, &n);
        if (cw == 1 && (u8)s[n] == 0xEF && (u8)s[n+1] == 0xB8 && (u8)s[n+2] == 0x8F) cw = 2;
        w += (usize)cw;
        s += n;
        /* ZWJ emoji sequences render as a single grapheme */
        while ((u8)s[0] == 0xE2 && (u8)s[1] == 0x80 && (u8)s[2] == 0x8D) {
            s += 3;
            if (!*s) break;
            usize n2;
            utf8_width(s, &n2);
            s += n2;
        }
    }
    return w;
}
void truncate_visible(SB *sb, const char *s, usize maxw) {
    usize w = 0;
    while (*s) {
        usize n; int cw = utf8_width(s, &n);
        if (w + (usize)cw > maxw) break;
        sb_putmem(sb, s, n);
        w += (usize)cw;
        s += n;
    }
}

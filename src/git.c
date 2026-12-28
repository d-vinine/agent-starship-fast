#include "minic.h"

static void *memchr_simple(const void *p, int c, usize n) {
    const u8 *b = (const u8*)p;
    for (usize i = 0; i < n; i++) if (b[i] == (u8)c) return (void*)(b + i);
    return NULL;
}
static int snprintf_simple(char *out, usize cap, const char *fmt, ...) {
    __builtin_va_list ap; __builtin_va_start(ap, fmt);
    usize o = 0;
    const char *f = fmt;
    while (*f && o + 1 < cap) {
        if (*f != '%') { out[o++] = *f++; continue; }
        f++;
        if (*f == 's') {
            const char *s = __builtin_va_arg(ap, const char*);
            f++;
            if (!s) s = "";
            while (*s && o + 1 < cap) out[o++] = *s++;
        } else if (*f == '.' && f[1] == '*' && f[2] == 's') {
            int n = __builtin_va_arg(ap, int);
            const char *s = __builtin_va_arg(ap, const char*);
            f += 3;
            if (!s) s = "";
            while (n-- > 0 && *s && o + 1 < cap) out[o++] = *s++;
        } else if (*f == 'd') {
            long v = __builtin_va_arg(ap, int);
            f++;
            char b[32]; int n = 0;
            if (v < 0) { if (o + 1 < cap) out[o++] = '-'; v = -v; }
            if (!v) b[n++] = '0';
            while (v) { b[n++] = (char)('0' + v % 10); v /= 10; }
            while (n && o + 1 < cap) out[o++] = b[--n];
        } else { out[o++] = *f ? *f++ : '%'; }
    }
    if (cap) out[o] = 0;
    __builtin_va_end(ap);
    return (int)o;
}

/* ---------- SHA1 ---------- */
typedef struct { u32 h[5]; u64 len; u8 buf[64]; usize blen; } Sha1;
static u32 rol32(u32 v, int b) { return (v << b) | (v >> (32 - b)); }
static void sha1_block(Sha1 *s, const u8 *p) {
    u32 w[80];
    for (int i = 0; i < 16; i++) w[i] = ((u32)p[i*4]<<24)|((u32)p[i*4+1]<<16)|((u32)p[i*4+2]<<8)|p[i*4+3];
    for (int i = 16; i < 80; i++) w[i] = rol32(w[i-3]^w[i-8]^w[i-14]^w[i-16], 1);
    u32 a=s->h[0], b=s->h[1], c=s->h[2], d=s->h[3], e=s->h[4];
    for (int i = 0; i < 80; i++) {
        u32 f, k;
        if (i < 20) { f = (b & c) | ((~b) & d); k = 0x5A827999; }
        else if (i < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1; }
        else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDC; }
        else { f = b ^ c ^ d; k = 0xCA62C1D6; }
        u32 t = rol32(a,5) + f + e + k + w[i];
        e = d; d = c; c = rol32(b,30); b = a; a = t;
    }
    s->h[0]+=a; s->h[1]+=b; s->h[2]+=c; s->h[3]+=d; s->h[4]+=e;
}
static void sha1_init(Sha1 *s) {
    s->h[0]=0x67452301; s->h[1]=0xEFCDAB89; s->h[2]=0x98BADCFE; s->h[3]=0x10325476; s->h[4]=0xC3D2E1F0;
    s->len = 0; s->blen = 0;
}
static void sha1_update(Sha1 *s, const void *data, usize n) {
    const u8 *p = (const u8*)data;
    s->len += n;
    while (n) {
        usize take = 64 - s->blen;
        if (take > n) take = n;
        memcpy(s->buf + s->blen, p, take);
        s->blen += take; p += take; n -= take;
        if (s->blen == 64) { sha1_block(s, s->buf); s->blen = 0; }
    }
}
static void sha1_final(Sha1 *s, u8 out[20]) {
    u64 bits = s->len * 8;
    u8 pad = 0x80;
    sha1_update(s, &pad, 1);
    u8 zero = 0;
    while (s->blen != 56) sha1_update(s, &zero, 1);
    u8 lb[8];
    for (int i = 0; i < 8; i++) lb[i] = (u8)(bits >> (56 - i*8));
    sha1_update(s, lb, 8);
    for (int i = 0; i < 5; i++) {
        out[i*4] = (u8)(s->h[i] >> 24);
        out[i*4+1] = (u8)(s->h[i] >> 16);
        out[i*4+2] = (u8)(s->h[i] >> 8);
        out[i*4+3] = (u8)(s->h[i]);
    }
}
static void blob_sha1_fd(int fd, i64 sz, u8 out[20]) {
    Sha1 s; sha1_init(&s);
    char hdr[64]; int hl = 0;
    const char *pre = "blob ";
    for (const char *p = pre; *p; p++) hdr[hl++] = *p;
    char nb[24]; int ni = 0; i64 v = sz;
    if (!v) nb[ni++] = '0';
    while (v > 0) { nb[ni++] = (char)('0' + v % 10); v /= 10; }
    while (ni) hdr[hl++] = nb[--ni];
    hdr[hl++] = 0;
    sha1_update(&s, hdr, (usize)hl);
    char buf[8192];
    for (;;) {
        i64 r = sys_read(fd, buf, sizeof(buf));
        if (r < 0) { if (r == -EINTR) continue; break; }
        if (r == 0) break;
        sha1_update(&s, buf, (usize)r);
    }
    sha1_final(&s, out);
}
static void blob_sha1_file_at_sz(int dirfd, const char *name, i64 sz, u8 out[20]) {
    i64 fd = sys_openat(dirfd, name, O_RDONLY, 0);
    if (fd >= 0) { blob_sha1_fd((int)fd, sz, out); sys_close((int)fd); }
    else { char z[20]; zero_mem(z,20); memcpy(out,z,20); }
}
static void symlink_sha1_at(int dirfd, const char *name, const char *fullpath_unused, u8 out[20]) {
    (void)fullpath_unused;
    char lbuf[1024];
    i64 ll = sys_readlinkat(dirfd, name, lbuf, sizeof(lbuf));
    if (ll < 0) { zero_mem(out, 20); return; }
    Sha1 s; sha1_init(&s);
    char hdr[64]; int hl = 0;
    const char *pre = "blob ";
    for (const char *p = pre; *p; p++) hdr[hl++] = *p;
    char nb[24]; int ni = 0; i64 v = ll;
    if (!v) nb[ni++] = '0';
    while (v > 0) { nb[ni++] = (char)('0' + v % 10); v /= 10; }
    while (ni) hdr[hl++] = nb[--ni];
    hdr[hl++] = 0;
    sha1_update(&s, hdr, (usize)hl);
    sha1_update(&s, lbuf, (usize)ll);
    sha1_final(&s, out);
}
static void hex_to_bytes(const char *hex, u8 *out, int nbytes) {
    for (int i = 0; i < nbytes; i++) {
        int hi = 0, lo = 0;
        char a = hex[i*2], b = hex[i*2+1];
        if (a >= '0' && a <= '9') hi = a - '0'; else if (a >= 'a' && a <= 'f') hi = a - 'a' + 10; else if (a >= 'A' && a <= 'F') hi = a - 'A' + 10;
        if (b >= '0' && b <= '9') lo = b - '0'; else if (b >= 'a' && b <= 'f') lo = b - 'a' + 10; else if (b >= 'A' && b <= 'F') lo = b - 'A' + 10;
        out[i] = (u8)((hi << 4) | lo);
    }
}
static void bytes_to_hex(const u8 *b, int n, char *out) {
    const char *hd = "0123456789abcdef";
    for (int i = 0; i < n; i++) { out[i*2] = hd[b[i] >> 4]; out[i*2+1] = hd[b[i] & 15]; }
    out[n*2] = 0;
}

void sha1_hex_buf(const void *data, usize len, char out[41]) {
    Sha1 s; sha1_init(&s);
    sha1_update(&s, data, len);
    u8 d[20]; sha1_final(&s, d);
    bytes_to_hex(d, 20, out);
}

/* ---------- zlib/DEFLATE inflate ---------- */
typedef struct {
    const u8 *in; usize inlen, inpos;
    u32 bitbuf; int bitcnt;
    u8 *out; usize outlen, outcap;
    int err;
} Infl;
static int inf_bits(Infl *inf, int n) {
    while (inf->bitcnt < n) {
        if (inf->inpos >= inf->inlen) { inf->err = 1; return 0; }
        inf->bitbuf |= (u32)inf->in[inf->inpos++] << inf->bitcnt;
        inf->bitcnt += 8;
    }
    int v = (int)(inf->bitbuf & ((1u << n) - 1));
    inf->bitbuf >>= n; inf->bitcnt -= n;
    return v;
}
typedef struct { int count[16]; int first[16]; int off[16]; int symbols[288]; int nsym; unsigned int fast[256]; } Huf;
static void huf_build(Huf *h, const u8 *lens, int n) {
    zero_mem(h->count, sizeof(h->count));
    for (int i = 0; i < n; i++) if (lens[i] < 16) h->count[lens[i]]++;
    h->count[0] = 0;
    int code = 0, idx = 0;
    for (int l = 1; l <= 15; l++) {
        h->first[l] = code;
        h->off[l] = idx;
        code += h->count[l];
        idx += h->count[l];
        code <<= 1;
    }
    /* fill symbols sorted by length then value */
    int pos[16]; for (int l = 1; l <= 15; l++) pos[l] = h->off[l];
    for (int i = 0; i < n; i++) {
        int l = lens[i];
        if (l >= 1 && l <= 15) h->symbols[pos[l]++] = i;
    }
    h->nsym = n;
    for (int i = 0; i < 256; i++) h->fast[i] = 0;
    /* build 9-bit fast lookup table */
    int codes[288];
    for (int l = 1; l <= 15; l++) {
        for (int k = 0; k < h->count[l]; k++) {
            int sym = h->symbols[h->off[l] + k];
            int c = h->first[l] + k;
            codes[sym] = c;
            if (l <= 8) {
                /* reverse l bits of c */
                unsigned r = 0; int cc = c;
                for (int b = 0; b < l; b++) { r = (r << 1) | (unsigned)(cc & 1); cc >>= 1; }
                for (unsigned p = r; p < 256; p += (1u << l)) h->fast[p] = (unsigned)sym | ((unsigned)l << 16);
            }
        }
    }
}
static int huf_decode_slow(Infl *inf, Huf *h) {
    int code = 0;
    for (int l = 1; l <= 15; l++) {
        code = (code << 1) | inf_bits(inf, 1);
        if (inf->err) return -1;
        int cnt = h->count[l];
        if (cnt && code - h->first[l] < cnt && code >= h->first[l])
            return h->symbols[h->off[l] + (code - h->first[l])];
    }
    inf->err = 1; return -1;
}
static int huf_decode(Infl *inf, Huf *h) {
    while (inf->bitcnt < 8 && inf->inpos < inf->inlen) {
        inf->bitbuf |= (u32)inf->in[inf->inpos++] << inf->bitcnt;
        inf->bitcnt += 8;
    }
    if (inf->bitcnt >= 8) {
        unsigned e = h->fast[inf->bitbuf & 255];
        if (e) {
            int l = (int)(e >> 16);
            if (l <= inf->bitcnt) {
                inf->bitbuf >>= l; inf->bitcnt -= l;
                return (int)(e & 0xffff);
            }
        }
    }
    return huf_decode_slow(inf, h);
}
static void inf_put(Infl *inf, u8 b) {
    if (inf->outlen >= inf->outcap) { inf->err = 1; return; }
    inf->out[inf->outlen++] = b;
}
static int inflate_raw(Infl *inf) {
    static const int len_base[29] = {3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258};
    static const int len_extra[29] = {0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0};
    static const int dist_base[30] = {1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};
    static const int dist_extra[30] = {0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13};
    int bfinal;
    do {
        bfinal = inf_bits(inf, 1);
        int btype = inf_bits(inf, 2);
        if (inf->err) return -1;
        if (btype == 0) {
            /* align */
            inf->bitbuf = 0; inf->bitcnt = 0;
            if (inf->inpos + 4 > inf->inlen) { inf->err = 1; return -1; }
            int len = inf->in[inf->inpos] | (inf->in[inf->inpos+1] << 8);
            inf->inpos += 4;
            if (inf->inpos + (usize)len > inf->inlen) { inf->err = 1; return -1; }
            for (int i = 0; i < len; i++) inf_put(inf, inf->in[inf->inpos++]);
        } else if (btype == 1 || btype == 2) {
            static Huf lit, dist;
            u8 llens[288], dlens[32];
            if (btype == 1) {
                for (int i = 0; i < 144; i++) llens[i] = 8;
                for (int i = 144; i < 256; i++) llens[i] = 9;
                for (int i = 256; i < 280; i++) llens[i] = 7;
                for (int i = 280; i < 288; i++) llens[i] = 8;
                for (int i = 0; i < 32; i++) dlens[i] = 5;
                huf_build(&lit, llens, 288);
                huf_build(&dist, dlens, 32);
            } else {
                int hlit = inf_bits(inf, 5) + 257;
                int hdist = inf_bits(inf, 5) + 1;
                int hclen = inf_bits(inf, 4) + 4;
                static const int order[19] = {16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};
                u8 clens[19]; zero_mem(clens, sizeof(clens));
                for (int i = 0; i < hclen; i++) clens[order[i]] = (u8)inf_bits(inf, 3);
                Huf *clh = &dist; huf_build(clh, clens, 19);
                u8 lens[320]; zero_mem(lens, sizeof(lens));
                int n = hlit + hdist, i = 0;
                while (i < n) {
                    int sym = huf_decode(inf, clh);
                    if (sym < 0) return -1;
                    if (sym < 16) lens[i++] = (u8)sym;
                    else if (sym == 16) {
                        if (i == 0) { inf->err = 1; return -1; }
                        int rep = inf_bits(inf, 2) + 3; u8 prev = lens[i-1];
                        while (rep-- > 0 && i < n) lens[i++] = prev;
                    } else if (sym == 17) {
                        int rep = inf_bits(inf, 3) + 3;
                        while (rep-- > 0 && i < n) lens[i++] = 0;
                    } else if (sym == 18) {
                        int rep = inf_bits(inf, 7) + 11;
                        while (rep-- > 0 && i < n) lens[i++] = 0;
                    }
                }
                if (inf->err) return -1;
                huf_build(&lit, lens, hlit);
                huf_build(&dist, lens + hlit, hdist);
            }
            for (;;) {
                int sym = huf_decode(inf, &lit);
                if (sym < 0) return -1;
                if (sym < 256) inf_put(inf, (u8)sym);
                else if (sym == 256) break;
                else {
                    int li = sym - 257;
                    if (li < 0 || li >= 29) { inf->err = 1; return -1; }
                    int len = len_base[li] + inf_bits(inf, len_extra[li]);
                    int dsym = huf_decode(inf, &dist);
                    if (dsym < 0 || dsym >= 30) { inf->err = 1; return -1; }
                    int d = dist_base[dsym] + inf_bits(inf, dist_extra[dsym]);
                    if ((usize)d > inf->outlen) { inf->err = 1; return -1; }
                    for (int i = 0; i < len; i++) inf_put(inf, inf->out[inf->outlen - (usize)d]);
                }
                if (inf->err) return -1;
            }
        } else { inf->err = 1; return -1; }
        if (inf->err) return -1;
    } while (!bfinal);
    return 0;
}
int zlib_inflate(const u8 *in, usize inlen, u8 *out, usize outcap, usize *outlen) {
    if (inlen < 2) return -1;
    Infl inf; zero_mem(&inf, sizeof(inf));
    inf.in = in + 2; inf.inlen = inlen - 2; inf.out = out; inf.outcap = outcap;
    if (inflate_raw(&inf) != 0) return -1;
    *outlen = inf.outlen;
    return 0;
}

/* ---------- git repo state ---------- */
static GitInfo g_git;
static int g_git_valid = 0;
static char g_git_root[1024];
static char g_git_dir[1024];

typedef struct __attribute__((packed)) {
    char *path;
    u8 sha[20];
    u32 idx_size;
    u32 idx_mtime_s;
    u32 idx_mtime_ns;
    u32 idx_mode;
    u8 idx_stage;
    u16 flags;
} GitRec;
#define RF_HAS_IDX 1
#define RF_HAS_HEAD 2
#define RF_VISITED 4
#define RF_WK_MOD 8
#define RF_WK_DEL 16
#define RF_WK_TYPE 32
#define RF_STAGED_MOD 64
#define RF_IDX_TYPE 128
#define RF_PAIRED 256
#define RF_ITA 512

static u32 g_index_mtime_sec = 0;
static int g_is_gitlink(const GitRec *r) { return (r->idx_mode & 0170000) == 0160000; }

static GitRec *g_recs = NULL;
static int g_nrecs = 0, g_reccap = 0;
static int *g_ht = NULL;
static int g_htcap = 0;

static void recs_presize(int want) {
    if (want <= g_reccap) return;
    int nc = want;
    GitRec *nr = (GitRec*)arena_alloc_raw(sizeof(GitRec) * (usize)nc);
    if (!nr) return;
    if (g_recs && g_nrecs) memcpy(nr, g_recs, sizeof(GitRec) * (usize)g_nrecs);
    g_recs = nr; g_reccap = nc;
}
static char *g_pb = NULL; static usize g_pb_used = 0, g_pb_cap = 0;
static char *path_store(const char *src, usize n) {
    if (g_pb_used + n + 1 > g_pb_cap) {
        g_pb_cap = n + 1 > 8192 ? n + 1 : 8192;
        g_pb = (char*)arena_alloc_raw(g_pb_cap);
        if (!g_pb) return NULL;
        g_pb_used = 0;
    }
    char *r = g_pb + g_pb_used;
    memcpy(r, src, n); r[n] = 0; g_pb_used += n + 1;
    return r;
}
static void git_add_rec(const char *path) {
    if (g_nrecs >= g_reccap) {
        recs_presize(g_reccap ? g_reccap * 2 : 128);
    }
    GitRec *r = &g_recs[g_nrecs++];
    unsigned char *p = (unsigned char*)r;
    for (usize z = 0; z < sizeof(GitRec); z++) p[z] = 0;
    r->path = path_store(path, strlen(path));
}
static int rec_find(const char *path, int create) {
    if (!g_ht) {
        g_htcap = 128;
        g_ht = (int*)arena_alloc(sizeof(int) * (usize)g_htcap);
        if (!g_ht) return -1;
        for (int i = 0; i < g_htcap; i++) g_ht[i] = -1;
    }
    /* grow if needed */
    if ((g_nrecs + 1) * 2 > g_htcap) {
        int nc = g_htcap * 2;
        int *nh = (int*)arena_alloc(sizeof(int) * (usize)nc);
        if (!nh) return -1;
        for (int i = 0; i < nc; i++) nh[i] = -1;
        for (int i = 0; i < g_nrecs; i++) {
            u64 h = hash64(g_recs[i].path) & (u64)(nc - 1);
            while (nh[h] != -1) h = (h + 1) & (u64)(nc - 1);
            nh[h] = i;
        }
        g_ht = nh; g_htcap = nc;
    }
    u64 h = hash64(path) & (u64)(g_htcap - 1);
    while (g_ht[h] != -1) {
        if (!strcmp(g_recs[g_ht[h]].path, path)) return g_ht[h];
        h = (h + 1) & (u64)(g_htcap - 1);
    }
    if (!create) return -1;
    int idx = g_nrecs;
    git_add_rec(path);
    g_ht[h] = idx;
    return idx;
}

static int g_tree_depth = 0;
static u8 g_cbuf_static[4096];
static u8 g_obuf_static[4][16384];
static int read_obj(const char *sha_hex, u8 **out, usize *outlen) {
    char p[1200];
    int n = 0;
    for (const char *x = g_git_dir; *x && n < 1100; x++) p[n++] = *x;
    const char *obj = "/objects/";
    for (const char *x = obj; *x; x++) p[n++] = *x;
    p[n++] = sha_hex[0]; p[n++] = sha_hex[1]; p[n++] = '/';
    for (int i = 2; i < 40; i++) p[n++] = sha_hex[i];
    p[n] = 0;
    i64 fd = sys_openat(AT_FDCWD, p, O_RDONLY, 0);
    if (fd < 0) return -1;
    struct kstat st;
    if (sys_fstat((int)fd, &st) != 0) { sys_close((int)fd); return -1; }
    usize csize = (usize)st.st_size;
    if (csize == 0 || csize > 8 * 1024 * 1024) { sys_close((int)fd); return -1; }
    u8 *cbuf = csize <= sizeof(g_cbuf_static) ? g_cbuf_static : (u8*)arena_alloc_raw(csize);
    if (!cbuf) { sys_close((int)fd); return -1; }
    usize got = 0;
    while (got < csize) {
        i64 r = sys_read((int)fd, cbuf + got, csize - got);
        if (r < 0) { if (r == -EINTR) continue; break; }
        if (r == 0) break;
        got += (usize)r;
    }
    sys_close((int)fd);
    /* decompress; reuse per-depth static buffer, retry bigger on demand */
    usize oc = 16384;
    u8 *ob = (g_tree_depth < 4) ? g_obuf_static[g_tree_depth] : (u8*)arena_alloc_raw(oc);
    if (!ob) return -1;
    usize olen = 0;
    int depth_mode = g_tree_depth < 4;
    while (zlib_inflate(cbuf, got, ob, oc, &olen) != 0) {
        if (oc >= 8 * 1024 * 1024) return -1;
        depth_mode = 0;
        oc *= 4;
        ob = (u8*)arena_alloc_raw(oc);
        if (!ob) return -1;
    }
    *out = ob; *outlen = olen;
    return 0;
}
static int read_obj_header(const char *sha_hex, const char *want_type, const u8 **body, usize *bodylen, u8 **full, usize *fulllen) {
    u8 *ob; usize olen;
    if (read_obj(sha_hex, &ob, &olen) != 0) return -1;
    /* header "type size\0" */
    u8 *nul = (u8*)memchr_simple(ob, 0, olen);
    if (!nul) return -1;
    usize hl = (usize)(nul - ob);
    if (want_type && !(hl > strlen(want_type) && !memcmp(ob, want_type, strlen(want_type)) && ob[strlen(want_type)] == ' ')) return -1;
    if (body) { *body = nul + 1; *bodylen = olen - hl - 1; }
    if (full) *full = ob;
    if (fulllen) *fulllen = olen;
    return 0;
}
static int resolve_ref_in(const char *gitdir, const char *ref, char out[41]) {
    char p[1200];
    int n = 0;
    for (const char *x = gitdir; *x && n < 1100; x++) p[n++] = *x;
    p[n++] = '/';
    for (const char *x = ref; *x && n < 1190; x++) p[n++] = *x;
    p[n] = 0;
    usize len = 0;
    char *txt = read_file_cstr(p, 1024, &len);
    if (txt && len >= 40) {
        memcpy(out, txt, 40); out[40] = 0; return 0;
    }
    /* packed-refs */
    char pp[1200]; int pn = 0;
    for (const char *x = gitdir; *x && pn < 1100; x++) pp[pn++] = *x;
    for (const char *x = "/packed-refs"; *x; x++) pp[pn++] = *x;
    pp[pn] = 0;
    txt = read_file_cstr(pp, 1024 * 1024, &len);
    if (!txt) return -1;
    usize rlen = strlen(ref);
    const char *line = txt;
    while (line && *line) {
        const char *nl = strchr(line, '\n');
        usize ll = nl ? (usize)(nl - line) : strlen(line);
        if (ll == 41 + rlen && line[40] == ' ' && !memcmp(line + 41, ref, rlen)) {
            memcpy(out, line, 40); out[40] = 0; return 0;
        }
        if (!nl) break;
        line = nl + 1;
    }
    return -1;
}
static int resolve_ref(const char *ref, char out[41]) {
    return resolve_ref_in(g_git_dir, ref, out);
}

static int head_tree_sha(char tree_hex[41]) {
    char head[1200]; int n = 0;
    for (const char *x = g_git_dir; *x && n < 1100; x++) head[n++] = *x;
    for (const char *x = "/HEAD"; *x; x++) head[n++] = *x;
    head[n] = 0;
    usize len = 0;
    char *txt = read_file_cstr(head, 512, &len);
    if (!txt || len < 5) return -1;
    char *nl = (char*)strchr(txt, '\n'); if (nl) *nl = 0;
    char sha[41];
    if (cstr_has_prefix(txt, "ref: ")) {
        const char *rf = txt + 5;
        if (resolve_ref(rf, sha) != 0) return -1;
    } else {
        if (strlen(txt) < 40) return -1;
        memcpy(sha, txt, 40); sha[40] = 0;
    }
    const u8 *body; usize blen;
    if (read_obj_header(sha, "commit", &body, &blen, NULL, NULL) != 0) return -1;
    /* find "\ntree " or starts "tree " */
    const char *b = (const char*)body;
    for (usize i = 0; i + 46 <= blen; i++) {
        if ((i == 0 ? !memcmp(b, "tree ", 5) : (b[i-1] == '\n' && !memcmp(b + i, "tree ", 5)))) {
            memcpy(tree_hex, b + i + 5, 40); tree_hex[40] = 0;
            return 0;
        }
    }
    return -1;
}
static int g_tree_fallback = 0;
typedef struct { int fd; u8 buf[2048]; usize pos, len; int err; } IdxReader;
static void ir_read(IdxReader *r, void *dst, usize n) {
    u8 *d = (u8*)dst;
    while (n > 0 && !r->err) {
        if (r->pos >= r->len) {
            i64 got = sys_read(r->fd, r->buf, sizeof(r->buf));
            if (got <= 0) { r->err = 1; break; }
            r->pos = 0; r->len = (usize)got;
        }
        usize take = r->len - r->pos;
        if (take > n) take = n;
        if (d) { memcpy(d, r->buf + r->pos, take); d += take; }
        r->pos += take; n -= take;
    }
    if (n > 0) r->err = 1;
}
static int g_tree_cache_wr = -1;
static u32 g_tree_cache_count = 0;
static void apply_head_entry(const char *path, u32 mode, const u8 *sha);
static int hexval_local(char c);
static int ir_getline(IdxReader *r, char *out, int cap) {
    int o = 0;
    for (;;) {
        if (r->pos >= r->len) {
            i64 got = sys_read(r->fd, r->buf, sizeof(r->buf));
            if (got <= 0) { out[o] = 0; return -1; }
            r->pos = 0; r->len = (usize)got;
        }
        char c = (char)r->buf[r->pos++];
        if (c == '\n') break;
        if (o < cap - 1) out[o++] = c;
    }
    out[o] = 0;
    return o;
}
static int tree_cache_load(const char *gitdir, const char *commit) {
    if (!commit || !commit[0]) return 0;
    char key[1200]; int kn = 0;
    const char *pre = "gtree2|";
    for (const char *p = pre; *p; p++) key[kn++] = *p;
    for (const char *p = gitdir; *p && kn < 500; p++) key[kn++] = *p;
    key[kn++] = '|';
    for (const char *p = commit; *p && kn < 1190; p++) key[kn++] = *p;
    key[kn] = 0;
    char path[1200];
    if (cache_build_path(key, path, sizeof(path), 0) != 0) return 0;
    i64 fd = sys_openat(AT_FDCWD, path, O_RDONLY, 0);
    if (fd < 0) return 0;
    IdxReader r; r.fd = (int)fd; r.pos = 0; r.len = 0; r.err = 0;
    u8 hdr[12];
    ir_read(&r, hdr, 12);
    if (r.err || memcmp(hdr, "GTB1", 4) != 0) { sys_close((int)fd); return 0; }
    u32 count = (u32)hdr[4] | ((u32)hdr[5] << 8) | ((u32)hdr[6] << 16) | ((u32)hdr[7] << 24);
    u32 endm = (u32)hdr[8] | ((u32)hdr[9] << 8) | ((u32)hdr[10] << 16) | ((u32)hdr[11] << 24);
    if (endm != 0x31424447u || count > 2000000) { sys_close((int)fd); return 0; }
    for (u32 i = 0; i < count; i++) {
        u8 rec[26];
        ir_read(&r, rec, 26);
        if (r.err) break;
        u32 pl = (u32)rec[0] | ((u32)rec[1] << 8);
        if (pl >= 1000) break;
        u32 mode = (u32)rec[2] | ((u32)rec[3] << 8) | ((u32)rec[4] << 16) | ((u32)rec[5] << 24);
        char pth[1024];
        ir_read(&r, pth, pl);
        pth[pl] = 0;
        if (r.err) break;
        apply_head_entry(pth, mode, rec + 6);
    }
    sys_close((int)fd);
    return !r.err && count > 0;
}
static void tree_cache_write_begin(const char *gitdir, const char *commit) {
    if (!commit || !commit[0]) return;
    char key[1200]; int kn = 0;
    const char *pre = "gtree2|";
    for (const char *p = pre; *p; p++) key[kn++] = *p;
    for (const char *p = gitdir; *p && kn < 500; p++) key[kn++] = *p;
    key[kn++] = '|';
    for (const char *p = commit; *p && kn < 1190; p++) key[kn++] = *p;
    key[kn] = 0;
    char path[1200];
    if (cache_build_path(key, path, sizeof(path), 1) != 0) return;
    g_tree_cache_wr = (int)sys_openat(AT_FDCWD, path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    g_tree_cache_count = 0;
    if (g_tree_cache_wr >= 0) {
        u8 hdr[12] = {'G','T','B','1', 0,0,0,0, 'G','D','B','1'};
        sys_write(g_tree_cache_wr, hdr, 12);
    }
}
static void tree_cache_write_end(int ok) {
    if (g_tree_cache_wr < 0) return;
    if (ok) {
        u8 cnt[4] = { (u8)g_tree_cache_count, (u8)(g_tree_cache_count >> 8), (u8)(g_tree_cache_count >> 16), (u8)(g_tree_cache_count >> 24) };
        sc3(SYS_lseek, g_tree_cache_wr, 4, 0);
        sys_write(g_tree_cache_wr, cnt, 4);
    }
    sys_close(g_tree_cache_wr);
    g_tree_cache_wr = -1;
}
static void apply_head_entry(const char *path, u32 mode, const u8 *sha) {
    int ri = rec_find(path, 1);
    if (ri < 0) return;
    GitRec *r = &g_recs[ri];
    u32 nm = mode | 0100000;
    if (r->flags & RF_HAS_IDX) {
        if (r->idx_mode != nm) r->flags |= RF_IDX_TYPE;
        else if (memcmp(r->sha, sha, 20) != 0) r->flags |= RF_STAGED_MOD;
    } else {
        memcpy(r->sha, sha, 20); r->idx_mode = nm;
    }
    r->flags |= RF_HAS_HEAD;
}
static void cache_write_tree_line(u32 mode, const u8 *sha, const char *path) {
    if (g_tree_cache_wr < 0) return;
    u8 rec[26 + 1024];
    u32 pl = (u32)strlen(path);
    if (pl > 1000) return;
    rec[0] = (u8)(pl & 0xff); rec[1] = (u8)(pl >> 8);
    rec[2] = (u8)mode; rec[3] = (u8)(mode >> 8); rec[4] = (u8)(mode >> 16); rec[5] = (u8)(mode >> 24);
    memcpy(rec + 6, sha, 20);
    memcpy(rec + 26, path, pl);
    usize o = 26 + pl, off = 0;
    while (off < o) { i64 r = sys_write(g_tree_cache_wr, rec + off, o - off); if (r <= 0) break; off += (usize)r; }
    g_tree_cache_count++;
}
static int hexval_local(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
static void parse_tree(const char *tree_hex, const char *prefix);
static void parse_tree_rec(const u8 *body, usize blen, const char *prefix) {
    usize i = 0;
    while (i < blen) {
        usize mstart = i;
        while (i < blen && body[i] != ' ') i++;
        if (i >= blen) break;
        u32 mode = 0;
        for (usize k = mstart; k < i; k++) mode = (mode << 3) | (u32)(body[k] - '0');
        i++;
        usize nstart = i;
        while (i < blen && body[i] != 0) i++;
        if (i >= blen) break;
        usize nlen = i - nstart;
        i++;
        if (i + 20 > blen) break;
        const u8 *sha = body + i; i += 20;
        char path[1024];
        int pl = 0;
        if (prefix && *prefix) {
            usize pfl = strlen(prefix);
            if (pfl + 1 + nlen >= sizeof(path)) continue;
            memcpy(path, prefix, pfl); pl = (int)pfl; path[pl++] = '/';
        }
        if ((usize)pl + nlen >= sizeof(path)) continue;
        memcpy(path + pl, body + nstart, nlen);
        path[pl + nlen] = 0;
        if ((mode & 0170000) == 0040000) {
            char th[41]; bytes_to_hex(sha, 20, th);
            g_tree_depth++;
            parse_tree(th, path);
            g_tree_depth--;
            if (g_tree_fallback) return;
        } else {
            u32 nm = mode | 0100000;
            apply_head_entry(path, mode, sha);
            cache_write_tree_line(nm, sha, path);
        }
    }
}
static void parse_tree(const char *tree_hex, const char *prefix) {
    const u8 *body; usize blen;
    if (read_obj_header(tree_hex, "tree", &body, &blen, NULL, NULL) != 0) {
        g_tree_fallback = 1; return;
    }
    parse_tree_rec(body, blen, prefix);
}

static int parse_index_file(const char *gitdir) {
    char p[1200]; int n = 0;
    for (const char *x = gitdir; *x && n < 1100; x++) p[n++] = *x;
    for (const char *x = "/index"; *x; x++) p[n++] = *x;
    p[n] = 0;
    i64 fd = sys_openat(AT_FDCWD, p, O_RDONLY, 0);
    if (fd < 0) return -1;
    struct kstat ist;
    if (sys_fstat((int)fd, &ist) == 0) g_index_mtime_sec = (u32)ist.st_mtim.sec;
    IdxReader r; r.fd = (int)fd; r.pos = 0; r.len = 0; r.err = 0;
    u8 hdr[12];
    ir_read(&r, hdr, 12);
    if (r.err || memcmp(hdr, "DIRC", 4) != 0) { sys_close((int)fd); return -1; }
    u32 ver = ((u32)hdr[4]<<24)|((u32)hdr[5]<<16)|((u32)hdr[6]<<8)|hdr[7];
    u32 count = ((u32)hdr[8]<<24)|((u32)hdr[9]<<16)|((u32)hdr[10]<<8)|hdr[11];
    if (ver != 2 && ver != 3) { sys_close((int)fd); return -1; }
    recs_presize((int)count + 8);
    int need_ht = (int)count + (int)count / 2 + 8;
    if (need_ht > g_htcap) {
        int nc = 128; while (nc < need_ht) nc *= 2;
        int *nh = (int*)arena_alloc(sizeof(int) * (usize)nc);
        if (!nh) { sys_close((int)fd); return -1; }
        for (int i = 0; i < nc; i++) nh[i] = -1;
        g_ht = nh; g_htcap = nc;
    }
    for (u32 i = 0; i < count; i++) {
        u8 ent[64];
        ir_read(&r, ent, 62);
        if (r.err) break;
        u16 flags = (u16)((ent[60] << 8) | ent[61]);
        usize fixed = 62;
        u16 extflags = 0;
        if (ver == 3 && (flags & 0x4000)) {
            ir_read(&r, ent + 62, 2);
            fixed = 64;
            extflags = (u16)((ent[62] << 8) | ent[63]);
        }
        u32 mode = ((u32)ent[24]<<24)|((u32)ent[25]<<16)|((u32)ent[26]<<8)|ent[27];
        u32 size = ((u32)ent[36]<<24)|((u32)ent[37]<<16)|((u32)ent[38]<<8)|ent[39];
        i64 mt = (i64)(((u32)ent[8]<<24)|((u32)ent[9]<<16)|((u32)ent[10]<<8)|ent[11]);
        u32 mtn = ((u32)ent[12]<<24)|((u32)ent[13]<<16)|((u32)ent[14]<<8)|ent[15];
        u16 nl = flags & 0x0fff;
        char path[1024];
        usize nlen = 0;
        if (nl < 0x0fff) {
            nlen = nl;
            if (nlen >= sizeof(path)) nlen = sizeof(path) - 1;
            ir_read(&r, path, nl);
            if (nl >= sizeof(path)) { char skip[64]; usize rem = nl - (sizeof(path)-1); while (rem) { usize t = rem > sizeof(skip) ? sizeof(skip) : rem; ir_read(&r, skip, t); rem -= t; } }
        } else {
            for (;;) {
                u8 ch; ir_read(&r, &ch, 1);
                if (r.err || ch == 0) break;
                if (nlen + 1 < sizeof(path)) path[nlen++] = (char)ch;
            }
        }
        path[nlen] = 0;
        usize entlen = fixed + (nl < 0x0fff ? nl : nlen) + 1;
        usize pad = (8 - (entlen & 7)) & 7;
        if (nl < 0x0fff) ir_read(&r, NULL, 1); /* NUL terminator */
        if (pad) ir_read(&r, NULL, pad);
        if (r.err) break;
        int ri = rec_find(path, 1);
        if (ri >= 0) {
            GitRec *rec = &g_recs[ri];
            rec->flags |= RF_HAS_IDX;
            rec->idx_mode = mode;
            rec->idx_size = size;
            rec->idx_mtime_s = (u32)mt;
            rec->idx_mtime_ns = mtn;
            rec->idx_stage = (u8)((flags >> 12) & 3);
            if (extflags & 0x2000) rec->flags |= RF_ITA;
            memcpy(rec->sha, ent + 40, 20);
        }
    }
    sys_close((int)fd);
    return 0;
}

/* ---------- gitignore ---------- */
typedef struct {
    char *pat;
    char *base;
    u8 negate, dir_only, has_slash;
} IgnoreRule;
static IgnoreRule *g_rules = NULL;
static int g_nrules = 0, g_rulecap = 0;

static void rules_push(IgnoreRule r) {
    if (g_nrules >= g_rulecap) {
        int nc = g_rulecap ? g_rulecap * 2 : 64;
        IgnoreRule *nr = (IgnoreRule*)arena_alloc_raw(sizeof(IgnoreRule) * (usize)nc);
        if (!nr) return;
        if (g_nrules) memcpy(nr, g_rules, sizeof(IgnoreRule) * (usize)g_nrules);
        g_rules = nr; g_rulecap = nc;
    }
    g_rules[g_nrules++] = r;
}

static int wm(const char *pat, const char *str) {
    while (*pat) {
        if (*pat == '\\' && pat[1]) {
            pat++;
            if (*pat != *str) return 0;
            pat++; str++;
            continue;
        }
        if (*pat == '*') {
            int stars = 0;
            while (*pat == '*') { stars++; pat++; }
            if (stars >= 2) {
                if (*pat == '/') {
                    pat++;
                    if (!*pat) return 1;
                    if (wm(pat, str)) return 1;
                    const char *s2 = str;
                    while (*s2) {
                        if (*s2 == '/') { if (wm(pat, s2 + 1)) return 1; }
                        s2++;
                    }
                    return 0;
                }
                if (!*pat) return 1;
                for (const char *s2 = str; ; s2++) {
                    if (wm(pat, s2)) return 1;
                    if (!*s2) return 0;
                }
            }
            if (!*pat) {
                for (const char *s2 = str; *s2; s2++) if (*s2 == '/') return 0;
                return 1;
            }
            for (const char *s2 = str; ; s2++) {
                if (wm(pat, s2)) return 1;
                if (!*s2 || *s2 == '/') return 0;
            }
        }
        if (*pat == '?') {
            if (!*str || *str == '/') return 0;
            pat++; str++; continue;
        }
        if (*pat == '[') {
            const char *p2 = pat + 1;
            int neg = 0;
            if (*p2 == '!' || *p2 == '^') { neg = 1; p2++; }
            char c = *str;
            if (!c || c == '/') return 0;
            int matched = 0, first = 1;
            while (*p2 && (*p2 != ']' || first)) {
                first = 0;
                if (p2[0] && p2[1] == '-' && p2[2] && p2[2] != ']') {
                    if (c >= p2[0] && c <= p2[2]) matched = 1;
                    p2 += 3;
                } else {
                    if (c == *p2) matched = 1;
                    p2++;
                }
            }
            if (*p2 == ']') p2++;
            if (matched == neg) return 0;
            pat = p2; str++; continue;
        }
        if (*pat != *str) return 0;
        pat++; str++;
    }
    return *str == 0;
}

static void ignore_add_line(const char *line, usize ll, const char *base) {
    while (ll > 0 && line[ll-1] == '\r') ll--;
    while (ll > 0 && line[ll-1] == ' ' && !(ll >= 2 && line[ll-2] == '\\')) ll--;
    if (ll == 0) return;
    if (line[0] == '#') return;
    IgnoreRule r; zero_mem(&r, sizeof(r));
    int i = 0;
    if (line[0] == '!' && ll > 1) { r.negate = 1; i = 1; }
    else if (line[0] == '\\' && ll > 1 && (line[1] == '#' || line[1] == '!' || line[1] == ' ')) i = 1;
    if (ll > (usize)i && line[ll-1] == '/') { r.dir_only = 1; ll--; }
    if (ll <= (usize)i) return;
    if (line[i] == '/') { r.has_slash = 1; i++; }
    for (usize k = (usize)i; k < ll; k++) if (line[k] == '/') { r.has_slash = 1; break; }
    usize pl = ll - (usize)i;
    if (pl == 0) return;
    r.pat = xstrndup(line + i, pl);
    if (!r.pat) return;
    const char *bs = base ? base : "";
    r.base = xstrndup(bs, strlen(bs));
    rules_push(r);
}

static void load_ignore_file(const char *path, const char *base) {
    usize len = 0;
    char *txt = read_file_cstr(path, 256 * 1024, &len);
    if (!txt) return;
    const char *line = txt;
    while (line && *line) {
        const char *nl = strchr(line, '\n');
        usize ll = nl ? (usize)(nl - line) : strlen(line);
        ignore_add_line(line, ll, base);
        if (!nl) break;
        line = nl + 1;
    }
}

static void load_gitignore_dir(const char *rel) {
    char dirp[1400];
    if (rel && *rel) {
        int n = 0;
        for (const char *x = g_git_root; *x && n < 1000; x++) dirp[n++] = *x;
        dirp[n++] = '/';
        for (const char *x = rel; *x && n < 1300; x++) dirp[n++] = *x;
        dirp[n] = 0;
    } else {
        usize n = strlen(g_git_root);
        if (n >= sizeof(dirp)) n = sizeof(dirp) - 1;
        memcpy(dirp, g_git_root, n); dirp[n] = 0;
    }
    char p[1500];
    path_join(p, sizeof(p), dirp, ".gitignore");
    load_ignore_file(p, rel ? rel : "");
}

static int is_ignored(const char *rel, int is_dir) {
    int ignored = 0;
    for (int i = 0; i < g_nrules; i++) {
        IgnoreRule *r = &g_rules[i];
        const char *p = rel;
        if (r->base && r->base[0]) {
            usize bl = strlen(r->base);
            if (strncmp(rel, r->base, bl) != 0) continue;
            if (rel[bl] != '/') continue;
            p = rel + bl + 1;
        }
        if (r->dir_only && !is_dir) continue;
        int m;
        if (!r->has_slash) {
            const char *bn = p;
            for (const char *q = p; *q; q++) if (*q == '/') bn = q + 1;
            m = wm(r->pat, bn);
        } else {
            m = wm(r->pat, p);
        }
        if (m) ignored = !r->negate;
    }
    return ignored;
}

static void stat_compare_rec(GitRec *r, int dirfd, const char *name, const char *relpath, struct kstat *stp) {
    struct kstat st;
    if (stp) st = *stp;
    else if (sys_fstatat(dirfd, name, &st, AT_SYMLINK_NOFOLLOW) != 0) { r->flags |= RF_WK_DEL; return; }
    u32 t = st.st_mode & S_IFMT;
    u32 it = r->idx_mode & S_IFMT;
    if ((t == S_IFLNK) != (it == S_IFLNK)) { r->flags |= RF_WK_TYPE; return; }
    int size_diff = ((u64)st.st_size != (u64)r->idx_size);
    int time_diff = ((u32)st.st_mtim.sec != r->idx_mtime_s || (u32)st.st_mtim.nsec != r->idx_mtime_ns);
    int racily_clean = (g_index_mtime_sec != 0 && r->idx_mtime_s >= g_index_mtime_sec);
    if (size_diff) {
        r->flags |= RF_WK_MOD;
    } else if (time_diff || racily_clean) {
        u8 sha[20];
        if (t == S_IFLNK) symlink_sha1_at(dirfd, name, relpath, sha);
        else blob_sha1_file_at_sz(dirfd, name, (i64)st.st_size, sha);
        if (memcmp(sha, r->sha, 20) != 0) r->flags |= RF_WK_MOD;
    }
    if (!(it == S_IFLNK) && ((r->idx_mode & 0111) != (st.st_mode & 0111))) r->flags |= RF_WK_MOD;
}

static int gitdir_for_worktree(const char *full, char *out, usize cap) {
    char gp[1400];
    path_join(gp, sizeof(gp), full, ".git");
    struct kstat st;
    if (sys_lkstat(gp, &st) != 0) return 0;
    if ((st.st_mode & S_IFMT) == S_IFDIR) {
        usize l = strlen(gp); if (l >= cap) l = cap - 1;
        memcpy(out, gp, l); out[l] = 0; return 1;
    }
    if ((st.st_mode & S_IFMT) == S_IFREG) {
        char *txt = read_file_cstr(gp, 1024, NULL);
        if (txt && cstr_has_prefix(txt, "gitdir: ")) {
            char *gd = txt + 8;
            char *nl = (char*)strchr(gd, '\n'); if (nl) *nl = 0;
            char resolved[1400];
            if (gd[0] == '/') snprintf_simple(resolved, sizeof(resolved), "%s", gd);
            else path_join(resolved, sizeof(resolved), full, gd);
            usize l = strlen(resolved); if (l >= cap) l = cap - 1;
            memcpy(out, resolved, l); out[l] = 0; return 1;
        }
    }
    return 0;
}
static int read_head_sha_in(const char *gitdir, char out[41]) {
    char hp[1400]; path_join(hp, sizeof(hp), gitdir, "HEAD");
    usize len = 0;
    char *txt = read_file_cstr(hp, 512, &len);
    if (!txt) return -1;
    char *nl = (char*)strchr(txt, '\n'); if (nl) *nl = 0;
    if (cstr_has_prefix(txt, "ref: ")) return resolve_ref_in(gitdir, txt + 5, out);
    if (strlen(txt) >= 40) { memcpy(out, txt, 40); out[40] = 0; return 0; }
    return -1;
}
static void path_under_root(char *out, usize cap, const char *rel) {
    int n = 0;
    for (const char *x = g_git_root; *x && n + (int)strlen(rel) + 2 < (int)cap && n < 1000; x++) out[n++] = *x;
    if (n > 0 && out[n-1] != '/') out[n++] = '/';
    for (const char *x = rel; *x && n < (int)cap - 1; x++) out[n++] = *x;
    out[n] = 0;
}
static void handle_submodule(const char *relp, GitRec *r) {
    r->flags |= RF_VISITED;
    if (cfg_bool("git_status", "ignore_submodules", 0)) return;
    char full[1400], subgit[1400];
    path_under_root(full, sizeof(full), relp);
    if (!gitdir_for_worktree(full, subgit, sizeof(subgit))) return;
    char hsha[41];
    if (read_head_sha_in(subgit, hsha) != 0) return;
    char hex[41]; bytes_to_hex(r->sha, 20, hex);
    if (strcmp(hex, hsha) != 0) r->flags |= RF_WK_MOD;
}

static char g_walk_static[4][4096];
static void walk_worktree_fd(int dirfd, const char *rel, int depth) {
    load_gitignore_dir(rel);
    char smallbuf[1024];
    char *buf = (depth < 4) ? g_walk_static[depth] : smallbuf;
    usize bufsz = (depth < 4) ? sizeof(g_walk_static[0]) : sizeof(smallbuf);
    usize rl = rel[0] ? strlen(rel) : 0;
    for (;;) {
        i64 r = sys_getdents64(dirfd, buf, bufsz);
        if (r <= 0) break;
        usize pos = 0;
        while (pos < (usize)r) {
            struct linux_dirent64 *d = (struct linux_dirent64*)(buf + pos);
            pos += d->reclen;
            if (!d->reclen) break;
            if (!strcmp(d->name, ".") || !strcmp(d->name, "..") || !strcmp(d->name, ".git")) continue;
            char relp[1024];
            usize nl = strlen(d->name);
            if (rl + (rl ? 1 : 0) + nl >= sizeof(relp)) continue;
            if (rl) { memcpy(relp, rel, rl); relp[rl] = '/'; memcpy(relp + rl + 1, d->name, nl + 1); }
            else memcpy(relp, d->name, nl + 1);
            u8 dtype = d->type;
            if (dtype == 0) {
                struct kstat st;
                if (sys_fstatat(dirfd, d->name, &st, AT_SYMLINK_NOFOLLOW) == 0) {
                    u32 m = st.st_mode & S_IFMT;
                    dtype = (m == S_IFDIR) ? 4 : (m == S_IFLNK) ? 10 : 8;
                }
            }
            if (dtype == 4 /*DT_DIR*/) {
                int gr = rec_find(relp, 0);
                if (gr >= 0 && (g_recs[gr].flags & RF_HAS_IDX) && g_is_gitlink(&g_recs[gr])) {
                    handle_submodule(relp, &g_recs[gr]);
                    continue;
                }
                if (is_ignored(relp, 1)) continue;
                i64 cfd = sys_openat(dirfd, d->name, O_RDONLY | O_DIRECTORY | O_CLOEXEC, 0);
                if (cfd >= 0) { walk_worktree_fd((int)cfd, relp, depth + 1); sys_close((int)cfd); }
            } else if (dtype == 2 || dtype == 6 || dtype == 1 || dtype == 12) {
                continue;
            } else {
                int ri = rec_find(relp, 0);
                if (ri >= 0 && (g_recs[ri].flags & RF_HAS_IDX)) {
                    g_recs[ri].flags |= RF_VISITED;
                    struct kstat st;
                    if (sys_fstatat(dirfd, d->name, &st, AT_SYMLINK_NOFOLLOW) != 0) {
                        g_recs[ri].flags |= RF_WK_DEL;
                        continue;
                    }
                    stat_compare_rec(&g_recs[ri], dirfd, d->name, relp, &st);
                } else {
                    if (!is_ignored(relp, 0)) g_git.untracked++;
                }
            }
        }
    }
}
static void walk_worktree(const char *rel, const char *full) {
    (void)rel;
    i64 fd = sys_openat(AT_FDCWD, full, O_RDONLY | O_DIRECTORY | O_CLOEXEC, 0);
    if (fd < 0) return;
    walk_worktree_fd((int)fd, "", 0);
    sys_close((int)fd);
}

void git_reset(void) { g_git_valid = 0; zero_mem(&g_git, sizeof(g_git)); }

static void git_read_branch(void) {
    /* branch/ref resolution */
    char headp[1200]; int n = 0;
    for (const char *x = g_git_dir; *x && n < 1100; x++) headp[n++] = *x;
    for (const char *x = "/HEAD"; *x; x++) headp[n++] = *x;
    headp[n] = 0;
    usize len = 0;
    char *txt = read_file_cstr(headp, 512, &len);
    if (!txt) return;
    char *nl = (char*)strchr(txt, '\n'); if (nl) *nl = 0;
    char ref[300]; ref[0] = 0;
    if (cstr_has_prefix(txt, "ref: ")) {
        const char *rf = txt + 5;
        usize rl = strlen(rf); if (rl >= sizeof(ref)) rl = sizeof(ref) - 1;
        memcpy(ref, rf, rl); ref[rl] = 0;
        const char *bn = ref;
        if (cstr_has_prefix(ref, "refs/heads/")) bn = ref + 11;
        else if (cstr_has_prefix(ref, "refs/tags/")) bn = ref + 10;
        else { bn = path_basename(ref); }
        snprintf_simple(g_git.branch, sizeof(g_git.branch), "%s", bn);
        char sha[41];
        if (resolve_ref(ref, sha) == 0) {
            snprintf_simple(g_git.commit, sizeof(g_git.commit), "%.*s", 40, sha);
        }
    } else {
        /* detached */
        g_git.is_detached = 1;
        snprintf_simple(g_git.branch, sizeof(g_git.branch), "HEAD");
        if (strlen(txt) >= 40) snprintf_simple(g_git.commit, sizeof(g_git.commit), "%.*s", 40, txt);
    }
    (void)path_basename;
}

static void git_read_state(void) {
    char p[1200];
    #define CHECK_FILE(name, code) do { \
        int nn = 0; for (const char *x = g_git_dir; *x && nn < 1100; x++) p[nn++] = *x; \
        for (const char *x = "/" name; *x; x++) p[nn++] = *x; p[nn] = 0; \
        if (file_exists(p)) { snprintf_simple(g_git.state, sizeof(g_git.state), "%s", code); } \
    } while (0)
    #define CHECK_DIR(name, code) do { \
        int nn = 0; for (const char *x = g_git_dir; *x && nn < 1100; x++) p[nn++] = *x; \
        for (const char *x = "/" name; *x; x++) p[nn++] = *x; p[nn] = 0; \
        if (dir_exists(p)) { snprintf_simple(g_git.state, sizeof(g_git.state), "%s", code); } \
    } while (0)
    if (dir_exists(g_git_dir)) {
        int nn = 0; for (const char *x = g_git_dir; *x && nn < 1100; x++) p[nn++] = *x;
        for (const char *x = "/rebase-merge"; *x; x++) p[nn++] = *x; p[nn] = 0;
        if (dir_exists(p)) {
            g_git.state[0] = 0;
            const char *st = "REBASING";
            usize sl = strlen(st); memcpy(g_git.state, st, sl + 1);
            char fp[1300]; path_join(fp, sizeof(fp), p, "msgnum");
            char *t = read_file_cstr(fp, 64, NULL);
            i64 v; if (t && parse_int(t, &v)) g_git.prog_cur = (int)v;
            path_join(fp, sizeof(fp), p, "end");
            t = read_file_cstr(fp, 64, NULL);
            if (t && parse_int(t, &v)) g_git.prog_tot = (int)v;
            return;
        }
        nn = 0; for (const char *x = g_git_dir; *x && nn < 1100; x++) p[nn++] = *x;
        for (const char *x = "/rebase-apply"; *x; x++) p[nn++] = *x; p[nn] = 0;
        if (dir_exists(p)) {
            g_git.state[0] = 0;
            char fp[1300];
            path_join(fp, sizeof(fp), p, "rebasing");
            if (file_exists(fp)) { const char *s = "REBASING"; memcpy(g_git.state, s, strlen(s) + 1); }
            else { path_join(fp, sizeof(fp), p, "applying"); if (file_exists(fp)) { const char *s = "AM"; memcpy(g_git.state, s, strlen(s) + 1); } else { const char *s = "AM/REBASE"; memcpy(g_git.state, s, strlen(s) + 1); } }
            path_join(fp, sizeof(fp), p, "next");
            char *t = read_file_cstr(fp, 64, NULL); i64 v;
            if (t && parse_int(t, &v)) g_git.prog_cur = (int)v;
            path_join(fp, sizeof(fp), p, "last");
            t = read_file_cstr(fp, 64, NULL);
            if (t && parse_int(t, &v)) g_git.prog_tot = (int)v;
            return;
        }
    }
    CHECK_FILE("MERGE_HEAD", "MERGING");
    CHECK_FILE("CHERRY_PICK_HEAD", "CHERRY-PICKING");
    CHECK_FILE("REVERT_HEAD", "REVERTING");
    CHECK_FILE("BISECT_LOG", "BISECTING");
    #undef CHECK_FILE
    #undef CHECK_DIR
}

static void status_add_xy(char x, char y) {
    if (x == 'A') g_git.index_added++;
    else if (x == 'D') g_git.index_deleted++;
    else if (x == 'M') g_git.index_modified++;
    else if (x == 'T') g_git.index_typechanged++;
    if (y == 'A') g_git.worktree_added++;
    else if (y == 'D') g_git.worktree_deleted++;
    else if (y == 'M') g_git.worktree_modified++;
    else if (y == 'T') g_git.worktree_typechanged++;
}
static void status_finalize(void) {
    g_git.deleted = g_git.index_deleted + g_git.worktree_deleted;
    g_git.modified = g_git.worktree_modified + g_git.worktree_added;
    g_git.staged = g_git.index_modified + g_git.index_added + g_git.index_typechanged;
    g_git.typechanged = g_git.worktree_typechanged;
}

static int run_git_argv(char **argv, int timeout_ms, CmdResult *res) {
    char gitpath[1024];
    const char *gp = find_in_path("git", gitpath, sizeof(gitpath));
    if (!gp) return -1;
    argv[0] = (char*)gp;
    return spawn_capture_ex(argv, timeout_ms, res, 0);
}

static void git_fallback_status(void) {
    /* use git executable when objects are packed / index v4 / requested */
    char *argv[8];
    int ai = 0;
    argv[ai++] = "git";
    argv[ai++] = "-C";
    argv[ai++] = (char*)g_git_root;
    argv[ai++] = "status";
    argv[ai++] = "--porcelain=2";
    if (cfg_bool("git_status", "ignore_submodules", 0)) argv[ai++] = "--ignore-submodules=dirty";
    argv[ai] = NULL;
    CmdResult res;
    if (run_git_argv(argv, 500, &res) != 0) return;
    if (res.exit_code != 0 && !res.outlen) return;
    const char *p = res.out;
    const char *end = res.out + res.outlen;
    while (p < end && *p) {
        const char *nl = strchr(p, '\n');
        usize ll = nl ? (usize)(nl - p) : strlen(p);
        if (ll >= 4 && p[0] == '1' && p[1] == ' ') status_add_xy(p[2], p[3]);
        else if (ll >= 4 && p[0] == '2' && p[1] == ' ') { g_git.renamed++; status_add_xy(p[2], p[3]); }
        else if (ll >= 2 && p[0] == '?' && p[1] == ' ') g_git.untracked++;
        else if (ll >= 2 && p[0] == 'u' && p[1] == ' ') g_git.conflicted++;
        if (!nl) break;
        p = nl + 1;
    }
    status_finalize();
}

typedef struct {
    char name[200];
    u8 peeled[20];
    u8 annotated;
} TagRef;
static TagRef *g_tags = NULL;
static int g_ntags = 0, g_tagcap = 0;

static void tag_push(const char *name, const u8 peeled[20], int annotated) {
    for (int i = 0; i < g_ntags; i++) {
        if (!strcmp(g_tags[i].name, name)) {
            memcpy(g_tags[i].peeled, peeled, 20);
            g_tags[i].annotated = (u8)annotated;
            return;
        }
    }
    if (g_ntags >= g_tagcap) {
        int nc = g_tagcap ? g_tagcap * 2 : 16;
        TagRef *nt = (TagRef*)arena_alloc_raw(sizeof(TagRef) * (usize)nc);
        if (!nt) return;
        if (g_ntags) memcpy(nt, g_tags, sizeof(TagRef) * (usize)g_ntags);
        g_tags = nt; g_tagcap = nc;
    }
    usize nl = strlen(name);
    if (nl >= sizeof(g_tags[g_ntags].name)) nl = sizeof(g_tags[g_ntags].name) - 1;
    memcpy(g_tags[g_ntags].name, name, nl);
    g_tags[g_ntags].name[nl] = 0;
    memcpy(g_tags[g_ntags].peeled, peeled, 20);
    g_tags[g_ntags].annotated = (u8)annotated;
    g_ntags++;
}

static int peel_tag_to_commit(const char *sha_hex, u8 out[20]) {
    const u8 *body; usize blen; u8 *full; usize flen;
    if (read_obj_header(sha_hex, NULL, &body, &blen, &full, &flen) != 0) return -1;
    if (flen >= 4 && !memcmp(full, "tag ", 4)) {
        const char *b = (const char*)body;
        for (usize i = 0; i + 47 <= blen; i++) {
            if ((i == 0 || b[i-1] == '\n') && !memcmp(b + i, "object ", 7)) {
                hex_to_bytes(b + i + 7, out, 20);
                return 1;
            }
        }
        return -1;
    }
    hex_to_bytes(sha_hex, out, 20);
    return 0;
}

static void tag_add_name(const char *name, const char *sha_hex, const char *peeled_hex) {
    u8 peeled[20];
    int annotated = 0;
    if (peeled_hex) {
        hex_to_bytes(peeled_hex, peeled, 20);
        annotated = 1;
    } else {
        int r = peel_tag_to_commit(sha_hex, peeled);
        if (r < 0) return;
        annotated = r;
    }
    tag_push(name, peeled, annotated);
}

static void scan_tags_dir(int dirfd, const char *prefix) {
    char buf[4096];
    for (;;) {
        i64 r = sys_getdents64(dirfd, buf, sizeof(buf));
        if (r <= 0) break;
        usize pos = 0;
        while (pos < (usize)r) {
            struct linux_dirent64 *d = (struct linux_dirent64*)(buf + pos);
            pos += d->reclen;
            if (!d->reclen) break;
            if (!strcmp(d->name, ".") || !strcmp(d->name, "..")) continue;
            char sub[600]; int sn = 0;
            if (prefix && *prefix) {
                for (const char *x = prefix; *x && sn < 560; x++) sub[sn++] = *x;
                sub[sn++] = '/';
            }
            for (const char *x = d->name; *x && sn < 590; x++) sub[sn++] = *x;
            sub[sn] = 0;
            if (d->type == 4) {
                i64 cfd = sys_openat(dirfd, d->name, O_RDONLY | O_DIRECTORY | O_CLOEXEC, 0);
                if (cfd >= 0) { scan_tags_dir((int)cfd, sub); sys_close((int)cfd); }
                continue;
            }
            char rel[700]; int rn = 0;
            const char *rp = "refs/tags/";
            for (const char *x = rp; *x; x++) rel[rn++] = *x;
            for (const char *x = sub; *x && rn < 690; x++) rel[rn++] = *x;
            rel[rn] = 0;
            char fp[1400];
            path_join(fp, sizeof(fp), g_git_dir, rel);
            usize len = 0;
            char *txt = read_file_cstr(fp, 128, &len);
            if (txt && len >= 40) {
                char sh[41]; memcpy(sh, txt, 40); sh[40] = 0;
                tag_add_name(sub, sh, NULL);
            }
        }
    }
}

static void git_read_tag(void) {
    if (cfg_bool("git_commit", "tag_disabled", 1)) return;
    if (!g_git.commit[0]) return;
    g_tags = NULL; g_ntags = g_tagcap = 0;
    char pp[1400]; path_join(pp, sizeof(pp), g_git_dir, "packed-refs");
    usize len = 0;
    char *txt = read_file_cstr(pp, 1024 * 1024, &len);
    if (txt) {
        const char *line = txt;
        char last_tag[256] = "";
        char last_sha[41] = "";
        while (line && *line) {
            const char *nl = strchr(line, '\n');
            usize ll = nl ? (usize)(nl - line) : strlen(line);
            if (ll >= 48 && line[0] == '^') {
                if (last_tag[0]) {
                    char peeled[41]; memcpy(peeled, line + 1, 40); peeled[40] = 0;
                    tag_add_name(last_tag, last_sha, peeled);
                    last_tag[0] = 0;
                }
            } else if (ll > 51 && line[40] == ' ' && !strncmp(line + 41, "refs/tags/", 10)) {
                char sh[41]; memcpy(sh, line, 40); sh[40] = 0;
                usize nlen = ll - 51;
                if (nlen >= sizeof(last_tag)) nlen = sizeof(last_tag) - 1;
                memcpy(last_tag, line + 51, nlen); last_tag[nlen] = 0;
                memcpy(last_sha, sh, 41);
                tag_add_name(last_tag, sh, NULL);
            }
            if (!nl) break;
            line = nl + 1;
        }
    }
    char tdir[1400]; path_join(tdir, sizeof(tdir), g_git_dir, "refs/tags");
    i64 fd = sys_openat(AT_FDCWD, tdir, O_RDONLY | O_DIRECTORY | O_CLOEXEC, 0);
    if (fd >= 0) { scan_tags_dir((int)fd, ""); sys_close((int)fd); }
    if (!g_ntags) return;
    char cur_hex[41];
    memcpy(cur_hex, g_git.commit, 41);
    u8 cur[20]; hex_to_bytes(cur_hex, cur, 20);
    i64 maxcand = cfg_int("git_commit", "tag_max_candidates", 0);
    for (int step = 0; step < 5000; step++) {
        int best = -1;
        for (int i = 0; i < g_ntags; i++) {
            if (memcmp(g_tags[i].peeled, cur, 20) != 0) continue;
            if (best < 0 || (g_tags[i].annotated && !g_tags[best].annotated) ||
                (g_tags[i].annotated == g_tags[best].annotated && strcmp(g_tags[i].name, g_tags[best].name) < 0))
                best = i;
        }
        if (best >= 0) {
            snprintf_simple(g_git.tag, sizeof(g_git.tag), "%s", g_tags[best].name);
            return;
        }
        if (step == 0 && maxcand <= 0) return;
        const u8 *body; usize blen;
        if (read_obj_header(cur_hex, "commit", &body, &blen, NULL, NULL) != 0) return;
        const char *b = (const char*)body;
        int found = 0;
        usize i = 0;
        while (i < blen) {
            usize ls = i;
            while (i < blen && b[i] != '\n') i++;
            usize le = i;
            if (i < blen) i++;
            if (le == ls) break;
            if (le - ls >= 47 && !memcmp(b + ls, "parent ", 7)) {
                memcpy(cur_hex, b + ls + 7, 40); cur_hex[40] = 0;
                hex_to_bytes(cur_hex, cur, 20);
                found = 1;
                break;
            }
        }
        if (!found) return;
    }
}

static void git_count_stash(void) {
    char p[1400]; path_join(p, sizeof(p), g_git_dir, "logs/refs/stash");
    usize len = 0;
    char *txt = read_file_cstr(p, 1024 * 1024, &len);
    if (!txt) { g_git.stashed = 0; return; }
    int count = 0;
    const char *q = txt;
    while (q && *q) {
        const char *nl = strchr(q, '\n');
        usize ll = nl ? (usize)(nl - q) : strlen(q);
        if (ll > 0) count++;
        if (!nl) break;
        q = nl + 1;
    }
    g_git.stashed = count;
}

static void git_ahead_behind(void) {
    /* parse .git/config for branch remote/merge, then use git rev-list if upstream exists */
    char cp[1200]; path_join(cp, sizeof(cp), g_git_dir, "config");
    usize len = 0;
    char *txt = read_file_cstr(cp, 256 * 1024, &len);
    if (!txt) return;
    char want[300]; int wn = 0;
    for (const char *p = "branch \""; *p; p++) want[wn++] = *p;
    for (const char *p = g_git.branch; *p && wn < 240; p++) want[wn++] = *p;
    want[wn++] = '"'; want[wn] = 0;
    const char *sec = NULL;
    const char *line = txt;
    char remote[128] = "", merge[256] = "";
    while (line && *line) {
        const char *nl = strchr(line, '\n');
        usize ll = nl ? (usize)(nl - line) : strlen(line);
        while (ll > 0 && (line[ll-1] == '\r' || line[ll-1] == ' ')) ll--;
        if (ll > 2 && line[0] == '[') {
            char hdr[300]; usize hl = ll < sizeof(hdr)-1 ? ll : sizeof(hdr)-1;
            memcpy(hdr, line, hl); hdr[hl] = 0;
            sec = (strstr(hdr, want) != NULL) ? (const char*)1 : NULL;
        } else if (sec) {
            const char *eq = strchr(line, '=');
            if (eq) {
                const char *ks = line;
                while (*ks == ' ' || *ks == '\t') ks++;
                usize kl = (usize)(eq - ks);
                while (kl && (ks[kl-1] == ' ' || ks[kl-1] == '\t')) kl--;
                const char *v = eq + 1; while (*v == ' ' || *v == '\t') v++;
                usize vl = ll - (usize)(v - line);
                if (kl == 6 && !memcmp(ks, "remote", 6) && vl < sizeof(remote)) {
                    memcpy(remote, v, vl); remote[vl] = 0;
                } else if (kl == 5 && !memcmp(ks, "merge", 5) && vl < sizeof(merge)) {
                    memcpy(merge, v, vl); merge[vl] = 0;
                }
            }
        }
        if (!nl) break;
        line = nl + 1;
    }
    if (!remote[0] || !merge[0]) return;
    const char *mn = merge;
    if (cstr_has_prefix(merge, "refs/heads/")) mn = merge + 11;
    snprintf_simple(g_git.remote_branch, sizeof(g_git.remote_branch), "%s", mn);
    if (strcmp(remote, ".") != 0)
        snprintf_simple(g_git.remote_name, sizeof(g_git.remote_name), "%s", remote);
    /* find upstream ref */
    char ref[400]; int rn = 0;
    if (strcmp(remote, ".") == 0) {
        for (const char *p = merge; *p && rn < 390; p++) ref[rn++] = *p;
    } else {
        const char *rp = "refs/remotes/"; for (const char *p = rp; *p; p++) ref[rn++] = *p;
        for (const char *p = remote; *p && rn < 300; p++) ref[rn++] = *p;
        ref[rn++] = '/';
        for (const char *p = mn; *p && rn < 390; p++) ref[rn++] = *p;
    }
    ref[rn] = 0;
    char rsha[41];
    if (resolve_ref(ref, rsha) != 0) return;
    if (g_git.is_detached) return;
    /* rev-list via git */
    char spec[80];
    int sn = 0;
    for (const char *p = "HEAD..."; *p; p++) spec[sn++] = *p;
    for (const char *p = rsha; *p && sn < 70; p++) spec[sn++] = *p;
    spec[sn] = 0;
    char *argv[10];
    int ai = 0;
    argv[ai++] = "git";
    argv[ai++] = "-C";
    argv[ai++] = (char*)g_git_root;
    argv[ai++] = "rev-list";
    argv[ai++] = "--left-right";
    argv[ai++] = "--count";
    argv[ai++] = spec;
    argv[ai] = NULL;
    CmdResult res;
    if (run_git_argv(argv, 300, &res) == 0 && res.exit_code == 0 && res.outlen) {
        char *p = res.out;
        i64 a = 0, b = 0;
        while (*p == ' ') p++;
        i64 v = 0; int any = 0;
        while (*p >= '0' && *p <= '9') { v = v * 10 + (*p - '0'); p++; any = 1; }
        if (any) a = v;
        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
        v = 0; any = 0;
        while (*p >= '0' && *p <= '9') { v = v * 10 + (*p - '0'); p++; any = 1; }
        if (any) b = v;
        g_git.ahead = (int)a; g_git.behind = (int)b;
        g_git.has_upstream = 1;
    }
}

static int line_hashes(const u8 *data, usize len, u64 *out, int maxlines) {
    int n = 0;
    usize i = 0;
    while (i < len && n < maxlines) {
        usize s = i;
        while (i < len && data[i] != '\n') i++;
        if (i < len) i++;
        usize ll = i - s;
        u64 h = 1469598103934665603ULL;
        for (usize k = 0; k < ll; k++) { h ^= (u64)data[s + k]; h *= 1099511628211ULL; }
        out[n++] = h;
    }
    return n;
}
static void sort_u64(u64 *a, int n) {
    for (int gap = n / 2; gap > 0; gap /= 2) {
        for (int i = gap; i < n; i++) {
            u64 t = a[i];
            int j = i;
            while (j >= gap && a[j - gap] > t) { a[j] = a[j - gap]; j -= gap; }
            a[j] = t;
        }
    }
}
static int blob_similarity(const u8 *sha_a, const u8 *sha_b) {
    if (!memcmp(sha_a, sha_b, 20)) return 100;
    char ha[41], hb[41];
    bytes_to_hex(sha_a, 20, ha);
    bytes_to_hex(sha_b, 20, hb);
    const u8 *body; usize blen; u8 *full; usize flen;
    if (read_obj_header(ha, "blob", &body, &blen, &full, &flen) != 0) return -1;
    if (blen > 2 * 1024 * 1024) return -1;
    u8 *oldcopy = (u8*)arena_alloc_raw(blen ? blen : 1);
    if (!oldcopy) return -1;
    if (blen) memcpy(oldcopy, body, blen);
    usize oldlen = blen;
    if (read_obj_header(hb, "blob", &body, &blen, &full, &flen) != 0) return -1;
    if (blen > 2 * 1024 * 1024) return -1;
    const u8 *newp = body; usize newlen = blen;
    if (oldlen == 0 && newlen == 0) return 100;
    if (oldlen == 0 || newlen == 0) return 0;
    static u64 la[4000], lb[4000];
    int na = line_hashes(oldcopy, oldlen, la, 4000);
    int nb = line_hashes(newp, newlen, lb, 4000);
    if (na == 0 || nb == 0) return 0;
    sort_u64(la, na); sort_u64(lb, nb);
    int i = 0, j = 0, common = 0;
    while (i < na && j < nb) {
        if (la[i] == lb[j]) { common++; i++; j++; }
        else if (la[i] < lb[j]) i++;
        else j++;
    }
    return (int)((200LL * common) / (na + nb));
}

static int is_bare_gitdir(const char *dir) {
    char p[1400];
    path_join(p, sizeof(p), dir, "HEAD");
    if (!file_exists(p)) return 0;
    path_join(p, sizeof(p), dir, "objects");
    if (!dir_exists(p)) return 0;
    path_join(p, sizeof(p), dir, "refs");
    if (!dir_exists(p)) return 0;
    path_join(p, sizeof(p), dir, "config");
    usize len = 0;
    char *txt = read_file_cstr(p, 65536, &len);
    if (!txt) return 0;
    const char *q = txt;
    while (q && *q) {
        const char *nl = strchr(q, '\n');
        usize ll = nl ? (usize)(nl - q) : strlen(q);
        const char *s = q;
        while (s < q + ll && (*s == ' ' || *s == '\t')) s++;
        if (q + ll - s >= 4 && !memcmp(s, "bare", 4)) {
            const char *e = strchr(s, '=');
            if (e && e < q + ll) {
                e++;
                while (e < q + ll && (*e == ' ' || *e == '\t')) e++;
                if (q + ll - e >= 4 && !memcmp(e, "true", 4)) return 1;
            }
        }
        if (!nl) break;
        q = nl + 1;
    }
    return 0;
}

GitInfo *git_info(const char *path) {
    if (g_git_valid) return &g_git;
    g_git_valid = 1;
    zero_mem(&g_git, sizeof(g_git));
    g_recs = NULL; g_nrecs = g_reccap = 0; g_ht = NULL; g_htcap = 0;
    g_tree_fallback = 0; g_rules = NULL; g_nrules = g_rulecap = 0; g_index_mtime_sec = 0;
    /* resolve absolute path */
    char abs[1024];
    if (path && *path && path[0] == '/') {
        usize n = strlen(path); if (n >= sizeof(abs)) n = sizeof(abs) - 1;
        memcpy(abs, path, n); abs[n] = 0;
    } else {
        char cwd[1024];
        if (sys_getcwd(cwd, sizeof(cwd)) < 0) { memcpy(cwd, "/", 2); }
        if (path && *path) {
            path_join(abs, sizeof(abs), cwd, path);
        } else memcpy(abs, cwd, strlen(cwd) + 1);
    }
    /* strip trailing slash */
    usize al = strlen(abs);
    while (al > 1 && abs[al-1] == '/') abs[--al] = 0;
    /* walk up to find .git */
    char dir[1024];
    memcpy(dir, abs, strlen(abs) + 1);
    int found = 0;
    while (1) {
        char gp[1300]; path_join(gp, sizeof(gp), dir, ".git");
        struct kstat st;
        if (sys_kstat(gp, &st) == 0) {
            if ((st.st_mode & S_IFMT) == S_IFDIR) {
                snprintf_simple(g_git_dir, sizeof(g_git_dir), "%s", gp);
                snprintf_simple(g_git_root, sizeof(g_git_root), "%s", dir);
                found = 1; break;
            } else if ((st.st_mode & S_IFMT) == S_IFREG) {
                char *txt = read_file_cstr(gp, 1024, NULL);
                if (txt && cstr_has_prefix(txt, "gitdir: ")) {
                    char *gd = txt + 8;
                    char *nl = (char*)strchr(gd, '\n'); if (nl) *nl = 0;
                    char resolved[1200];
                    if (gd[0] == '/') snprintf_simple(resolved, sizeof(resolved), "%s", gd);
                    else path_join(resolved, sizeof(resolved), dir, gd);
                    snprintf_simple(g_git_dir, sizeof(g_git_dir), "%s", resolved);
                    snprintf_simple(g_git_root, sizeof(g_git_root), "%s", dir);
                    found = 1; break;
                }
            }
        }
        if (is_bare_gitdir(dir)) {
            snprintf_simple(g_git_dir, sizeof(g_git_dir), "%s", dir);
            snprintf_simple(g_git_root, sizeof(g_git_root), "%s", dir);
            found = 2; break;
        }
        if (strcmp(dir, "/") == 0) break;
        char parent[1024];
        if (path_dirname(dir, parent, sizeof(parent)) != 0) break;
        if (!strcmp(parent, dir)) break;
        memcpy(dir, parent, strlen(parent) + 1);
    }
    if (!found) { g_git.is_repo = 0; return &g_git; }
    g_git.is_repo = 1;
    if (found == 2) g_git.is_bare = 1;
    memcpy(g_git.root, g_git_root, strlen(g_git_root) + 1);
    git_read_branch();
    git_read_state();
    git_count_stash();
    git_ahead_behind();
    git_read_tag();
    if (g_git.is_bare) return &g_git;
    if (cfg_bool("git_status", "use_git_executable", 0)) { git_fallback_status(); return &g_git; }
    int idx_ok = parse_index_file(g_git_dir) == 0;
    if (idx_ok) {
        int head_loaded = 0;
        if (g_git.commit[0] && tree_cache_load(g_git_dir, g_git.commit)) head_loaded = 1;
        if (!head_loaded) {
            char tree[41];
            g_tree_depth = 1;
            if (g_git.commit[0] && head_tree_sha(tree) == 0) {
                tree_cache_write_begin(g_git_dir, g_git.commit);
                parse_tree(tree, "");
                tree_cache_write_end(!g_tree_fallback);
            } else if (g_git.commit[0]) {
                char op[1200]; int n = 0;
                for (const char *x = g_git_dir; *x && n < 1100; x++) op[n++] = *x;
                const char *o = "/objects/"; for (const char *x = o; *x; x++) op[n++] = *x;
                op[n++] = g_git.commit[0]; op[n++] = g_git.commit[1]; op[n++] = '/';
                for (int i = 2; i < 40; i++) op[n++] = g_git.commit[i];
                op[n] = 0;
                if (!file_exists(op)) g_tree_fallback = 1;
            }
        }
        if (g_tree_fallback) {
            git_fallback_status();
            return &g_git;
        }
        {
            char expath[1400]; int en = 0;
            for (const char *x = g_git_dir; *x && en < 1200; x++) expath[en++] = *x;
            const char *suf = "/info/exclude";
            for (const char *x = suf; *x && en < 1390; x++) expath[en++] = *x;
            expath[en] = 0;
            load_ignore_file(expath, "");
        }
        walk_worktree("", g_git_root);
        for (int i = 0; i < g_nrecs; i++) {
            GitRec *r = &g_recs[i];
            if ((r->flags & RF_HAS_IDX) && !(r->flags & RF_VISITED)) r->flags |= RF_WK_DEL;
        }
        /* rename pairing: staged added + staged deleted with matching/similar content */
        int paired = 0;
        {
            int n_add = 0, n_del = 0;
            for (int i = 0; i < g_nrecs; i++) {
                GitRec *r = &g_recs[i];
                if (!(r->flags & RF_HAS_IDX) && (r->flags & RF_HAS_HEAD) && !r->idx_stage) n_del++;
                if ((r->flags & RF_HAS_IDX) && !(r->flags & RF_HAS_HEAD) && !r->idx_stage && !(r->flags & RF_ITA)) n_add++;
            }
            int try_sim = (n_add > 0 && n_del > 0 && n_add * n_del <= 400);
            for (int i = 0; i < g_nrecs; i++) {
                GitRec *a = &g_recs[i];
                if (!(a->flags & RF_HAS_IDX) || (a->flags & RF_HAS_HEAD) || a->idx_stage || (a->flags & RF_ITA)) continue;
                if (a->flags & RF_PAIRED) continue;
                int best = -1, bestscore = 0;
                for (int j = 0; j < g_nrecs; j++) {
                    GitRec *b = &g_recs[j];
                    if ((b->flags & RF_HAS_IDX) || !(b->flags & RF_HAS_HEAD) || (b->flags & RF_PAIRED)) continue;
                    int score = -1;
                    if (!memcmp(a->sha, b->sha, 20)) score = 100;
                    else if (try_sim) score = blob_similarity(b->sha, a->sha);
                    if (score > bestscore) { bestscore = score; best = j; }
                }
                if (best >= 0 && bestscore >= 50) {
                    a->flags |= RF_PAIRED;
                    g_recs[best].flags |= RF_PAIRED;
                    paired++;
                }
            }
        }
        /* classify index/head diff and worktree diff */
        for (int i = 0; i < g_nrecs; i++) {
            GitRec *r = &g_recs[i];
            if (r->flags & RF_ITA) { g_git.worktree_added++; continue; }
            if (r->idx_stage > 0) { g_git.conflicted++; continue; }
            if ((r->flags & RF_HAS_IDX) && !(r->flags & RF_HAS_HEAD)) {
                if (!(r->flags & RF_PAIRED)) g_git.index_added++;
            } else if (!(r->flags & RF_HAS_IDX) && (r->flags & RF_HAS_HEAD)) {
                if (!(r->flags & RF_PAIRED)) g_git.index_deleted++;
            } else if (r->flags & RF_IDX_TYPE) {
                g_git.index_typechanged++;
            } else if (r->flags & RF_STAGED_MOD) {
                g_git.index_modified++;
            }
            if (r->flags & RF_WK_MOD) g_git.worktree_modified++;
            if ((r->flags & RF_WK_DEL) && (r->flags & RF_HAS_IDX)) g_git.worktree_deleted++;
            if (r->flags & RF_WK_TYPE) g_git.worktree_typechanged++;
        }
        g_git.renamed = paired;
        status_finalize();
    } else {
        git_fallback_status();
    }
    return &g_git;
}

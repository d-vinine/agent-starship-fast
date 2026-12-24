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
static char g_git_path_input[1024];

typedef struct __attribute__((packed)) {
    char *path;
    u8 sha[20];
    u32 idx_size;
    u32 idx_mtime_s;
    u32 idx_mode;
    u8 idx_stage;
    u8 flags; /* 1 has_idx, 2 has_head, 8 wk_mod, 16 wk_del, 32 wk_type, 64 staged_mod */
} GitRec;
#define RF_VISITED 4
#define RF_HAS_IDX 1
#define RF_HAS_HEAD 2
#define RF_WK_MOD 8
#define RF_WK_DEL 16
#define RF_WK_TYPE 32
#define RF_STAGED_MOD 64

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
static int resolve_ref(const char *ref, char out[41]) {
    char p[1200];
    int n = 0;
    for (const char *x = g_git_dir; *x && n < 1100; x++) p[n++] = *x;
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
    for (const char *x = g_git_dir; *x && pn < 1100; x++) pp[pn++] = *x;
    for (const char *x = "/packed-refs"; *x; x++) pp[pn++] = *x;
    pp[pn] = 0;
    txt = read_file_cstr(pp, 1024 * 1024, &len);
    if (!txt) return -1;
    usize rlen = strlen(ref);
    const char *line = txt;
    while (line && *line) {
        const char *nl = strchr(line, '\n');
        usize ll = nl ? (usize)(nl - line) : strlen(line);
        if (ll > 41 && line[40] == ' ' && ll - 41 >= rlen && !memcmp(line + 41, ref, rlen)) {
            memcpy(out, line, 40); out[40] = 0; return 0;
        }
        if (!nl) break;
        line = nl + 1;
    }
    return -1;
}

static int head_tree_sha(char tree_hex[41]) {
    char ref[256]; ref[0] = 0;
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
        if (r->idx_mode != nm || memcmp(r->sha, sha, 20) != 0) r->flags |= RF_STAGED_MOD;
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
        } else if ((mode & 0170000) == 0160000) {
            /* submodule skip */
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
        if (ver == 3 && (flags & 0x4000)) { ir_read(&r, ent + 62, 2); fixed = 64; }
        u32 mode = ((u32)ent[24]<<24)|((u32)ent[25]<<16)|((u32)ent[26]<<8)|ent[27];
        u32 size = ((u32)ent[36]<<24)|((u32)ent[37]<<16)|((u32)ent[38]<<8)|ent[39];
        i64 mt = (i64)(((u32)ent[8]<<24)|((u32)ent[9]<<16)|((u32)ent[10]<<8)|ent[11]);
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
            rec->idx_stage = (u8)((flags >> 12) & 3);
            memcpy(rec->sha, ent + 40, 20);
        }
    }
    sys_close((int)fd);
    return 0;
}

/* simple .gitignore support (remember lines in arena) */
static char **g_ignore = NULL; static int g_ignore_n = 0;
static void load_gitignore(const char *root) {
    char p[1200]; path_join(p, sizeof(p), root, ".gitignore");
    usize len;
    char *txt = read_file_cstr(p, 64 * 1024, &len);
    if (!txt) return;
    const char *line = txt;
    while (line && *line) {
        const char *nl = strchr(line, '\n');
        usize ll = nl ? (usize)(nl - line) : strlen(line);
        while (ll > 0 && (line[ll-1] == '\r' || line[ll-1] == ' ')) ll--;
        if (ll > 0 && line[0] != '#') {
            char **ni = (char**)arena_alloc(sizeof(char*) * (usize)(g_ignore_n + 1));
            if (!ni) break;
            if (g_ignore_n) memcpy(ni, g_ignore, sizeof(char*) * (usize)g_ignore_n);
            ni[g_ignore_n++] = xstrndup(line, ll);
            g_ignore = ni;
        }
        if (!nl) break;
        line = nl + 1;
    }
}
static int glob_match(const char *pat, const char *s) {
    while (*pat) {
        if (*pat == '*') {
            while (*pat == '*') pat++;
            if (!*pat) return 1;
            while (*s) { if (glob_match(pat, s)) return 1; s++; }
            return 0;
        }
        if (*pat == '?') { if (!*s) return 0; pat++; s++; continue; }
        if (*pat != *s) return 0;
        pat++; s++;
    }
    return *s == 0;
}
static int is_ignored(const char *rel) {
    for (int i = 0; i < g_ignore_n; i++) {
        char *pat = g_ignore[i];
        usize pl = strlen(pat);
        if (pl == 0) continue;
        const char *base = rel; const char *slash = strchr(rel, '/');
        /* last component */
        const char *last = rel; for (const char *p = rel; *p; p++) if (*p == '/') last = p + 1;
        if (pat[pl-1] == '/') {
            /* directory pattern: match any path component */
            if (glob_match(pat, rel) && strlen(rel) >= pl) return 1;
            if (glob_match(pat, last)) return 1;
            continue;
        }
        if (glob_match(pat, rel)) return 1;
        if (!strchr(pat, '/') && glob_match(pat, last)) return 1;
        (void)base; (void)slash;
    }
    return 0;
}

static void stat_compare_rec(GitRec *r, int dirfd, const char *name, const char *relpath, struct kstat *stp) {
    struct kstat st;
    if (stp) st = *stp;
    else if (sys_fstatat(dirfd, name, &st, AT_SYMLINK_NOFOLLOW) != 0) { r->flags |= RF_WK_DEL; return; }
    u32 t = st.st_mode & S_IFMT;
    u32 it = r->idx_mode & S_IFMT;
    if ((t == S_IFLNK) != (it == S_IFLNK)) { r->flags |= RF_WK_TYPE; return; }
    int size_diff = ((u64)st.st_size != (u64)r->idx_size);
    int time_diff = ((u32)st.st_mtim.sec != r->idx_mtime_s);
    if (size_diff) {
        r->flags |= RF_WK_MOD;
    } else if (time_diff) {
        u8 sha[20];
        if (t == S_IFLNK) symlink_sha1_at(dirfd, name, relpath, sha);
        else blob_sha1_file_at_sz(dirfd, name, (i64)st.st_size, sha);
        if (memcmp(sha, r->sha, 20) != 0) r->flags |= RF_WK_MOD;
    }
    if ((r->idx_mode & 0111) != (st.st_mode & 0111)) {
        if (!(r->idx_mode & S_IFLNK)) {
            u8 sha[20]; blob_sha1_file_at_sz(dirfd, name, (i64)st.st_size, sha);
            if (memcmp(sha, r->sha, 20) != 0) r->flags |= RF_WK_MOD;
        }
    }
}

static char g_walk_static[4][4096];
static void walk_worktree_fd(int dirfd, const char *rel, int depth) {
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
            if (dtype == 4 /*DT_DIR*/) {
                if (g_ignore_n && is_ignored(relp)) continue;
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
                    if (dtype == 0) {
                        struct kstat st;
                        if (sys_fstatat(dirfd, d->name, &st, AT_SYMLINK_NOFOLLOW) == 0 && (st.st_mode & S_IFMT) == S_IFDIR) {
                            if (g_ignore_n && is_ignored(relp)) continue;
                            i64 cfd = sys_openat(dirfd, d->name, O_RDONLY | O_DIRECTORY | O_CLOEXEC, 0);
                            if (cfd >= 0) { walk_worktree_fd((int)cfd, relp, depth + 1); sys_close((int)cfd); }
                            continue;
                        }
                    }
                    if (!g_ignore_n || !is_ignored(relp)) g_git.untracked = 1;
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
    struct statx st;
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

static void git_fallback_status(void) {
    /* use git executable when objects are packed / index v4 */
    char cmd[1600];
    int n = 0;
    const char *pre = "git -C '";
    for (const char *x = pre; *x; x++) cmd[n++] = *x;
    for (const char *x = g_git_root; *x && n < 1400; x++) cmd[n++] = *x;
    const char *suf = "' status --porcelain";
    for (const char *x = suf; *x; x++) cmd[n++] = *x;
    cmd[n] = 0;
    CmdResult res;
    if (run_command(cmd, NULL, 500, &res, 1) != 0) return;
    const char *p = res.out;
    usize end = res.outlen;
    int idx_added = 0, idx_mod = 0, idx_del = 0, wt_mod = 0, wt_del = 0, untr = 0, conf = 0, ren = 0;
    while (p < res.out + end && *p) {
        const char *nl = strchr(p, '\n');
        usize ll = nl ? (usize)(nl - p) : strlen(p);
        if (ll >= 2) {
            char x = p[0], y = p[1];
            if (x == '?' && y == '?') untr = 1;
            else if (x == '!' && y == '!') {}
            else if (x == 'U' || y == 'U' || (x == 'A' && y == 'A') || (x == 'D' && y == 'D')) conf = 1;
            else {
                if (x == 'R' || x == 'C') ren = 1;
                else if (x == 'A' || x == 'M' || x == 'T' || x == 'D') {
                    if (x == 'A') idx_added = 1;
                    else if (x == 'D') idx_del = 1;
                    else idx_mod = 1;
                }
                if (y == 'M' || y == 'T') wt_mod = 1;
                else if (y == 'D') wt_del = 1;
                else if (y == 'R' || y == 'C') ren = 1;
            }
        }
        if (!nl) break;
        p = nl + 1;
    }
    g_git.conflicted = conf;
    if (ren) g_git.renamed = 1;
    else { g_git.staged = (idx_added || idx_mod); if (idx_del) g_git.deleted = 1; }
    if (wt_mod) g_git.modified = 1;
    if (wt_del) g_git.deleted = 1;
    if (untr) g_git.untracked = 1;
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
                usize kl = (usize)(eq - line);
                while (kl && line[kl-1] == ' ') kl--;
                const char *v = eq + 1; while (*v == ' ' || *v == '\t') v++;
                usize vl = ll - (usize)(v - line);
                if (kl == 6 && !memcmp(line, "remote", 6) && vl < sizeof(remote)) {
                    memcpy(remote, v, vl); remote[vl] = 0;
                } else if (kl == 5 && !memcmp(line, "merge", 5) && vl < sizeof(merge)) {
                    memcpy(merge, v, vl); merge[vl] = 0;
                }
            }
        }
        if (!nl) break;
        line = nl + 1;
    }
    if (!remote[0]) return;
    /* find remote branch ref */
    char ref[400]; int rn = 0;
    const char *rp = "refs/remotes/"; for (const char *p = rp; *p; p++) ref[rn++] = *p;
    for (const char *p = remote; *p && rn < 300; p++) ref[rn++] = *p;
    ref[rn++] = '/';
    const char *mn = merge;
    if (cstr_has_prefix(merge, "refs/heads/")) mn = merge + 11;
    for (const char *p = mn; *p && rn < 390; p++) ref[rn++] = *p;
    ref[rn] = 0;
    char rsha[41];
    if (resolve_ref(ref, rsha) != 0) return;
    /* get remote branch display name */
    snprintf_simple(g_git.remote_branch, sizeof(g_git.remote_branch), "%s/%s", remote, mn);
    if (g_git.is_detached) return;
    /* rev-list via git */
    char cmd[1800]; int cn = 0;
    const char *pre = "git -C '";
    for (const char *x = pre; *x; x++) cmd[cn++] = *x;
    for (const char *x = g_git_root; *x && cn < 1500; x++) cmd[cn++] = *x;
    for (const char *x = "' rev-list --left-right --count HEAD...", *q = x; *q; q++) cmd[cn++] = *q;
    for (const char *x = rsha; *x; x++) cmd[cn++] = *x;
    cmd[cn] = 0;
    CmdResult res;
    if (run_command(cmd, NULL, 300, &res, 1) == 0 && res.outlen) {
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
    }
}

GitInfo *git_info(const char *path) {
    if (g_git_valid) return &g_git;
    g_git_valid = 1;
    zero_mem(&g_git, sizeof(g_git));
    g_recs = NULL; g_nrecs = g_reccap = 0; g_ht = NULL; g_htcap = 0;
    g_tree_fallback = 0; g_ignore = NULL; g_ignore_n = 0;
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
        if (strcmp(dir, "/") == 0) break;
        char parent[1024];
        if (path_dirname(dir, parent, sizeof(parent)) != 0) break;
        if (!strcmp(parent, dir)) break;
        memcpy(dir, parent, strlen(parent) + 1);
    }
    if (!found) { g_git.is_repo = 0; return &g_git; }
    g_git.is_repo = 1;
    memcpy(g_git.root, g_git_root, strlen(g_git_root) + 1);
    git_read_branch();
    git_read_state();
    git_ahead_behind();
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
        load_gitignore(g_git_root);
        walk_worktree("", g_git_root);
        for (int i = 0; i < g_nrecs; i++) {
            GitRec *r = &g_recs[i];
            if ((r->flags & RF_HAS_IDX) && !(r->flags & RF_VISITED)) r->flags |= RF_WK_DEL;
        }
        /* classify index/head diff */
        int staged_added = 0, staged_mod = 0, staged_del = 0, conflicted = 0;
        for (int i = 0; i < g_nrecs; i++) {
            GitRec *r = &g_recs[i];
            if (r->idx_stage > 0) { conflicted = 1; continue; }
            if ((r->flags & RF_HAS_IDX) && !(r->flags & RF_HAS_HEAD)) staged_added = 1;
            else if (!(r->flags & RF_HAS_IDX) && (r->flags & RF_HAS_HEAD)) staged_del = 1;
            else if (r->flags & RF_STAGED_MOD) staged_mod = 1;
            if (r->flags & RF_WK_MOD) g_git.modified = 1;
            if ((r->flags & RF_WK_DEL) && (r->flags & RF_HAS_IDX)) g_git.deleted = 1;
            if (r->flags & RF_WK_TYPE) g_git.typechanged = 1;
        }
        if (conflicted) g_git.conflicted = 1;
        /* rename pairing: staged added + staged deleted with same sha */
        int renamed = 0;
        if (staged_added && staged_del) {
            for (int i = 0; i < g_nrecs && !renamed; i++) {
                GitRec *a = &g_recs[i];
                if (!(a->flags & RF_HAS_IDX) || (a->flags & RF_HAS_HEAD) || a->idx_stage) continue;
                for (int j = 0; j < g_nrecs; j++) {
                    GitRec *b = &g_recs[j];
                    if ((b->flags & RF_HAS_IDX) || !(b->flags & RF_HAS_HEAD)) continue;
                    if (!memcmp(a->sha, b->sha, 20)) { renamed = 1; break; }
                }
            }
        }
        if (renamed) { g_git.renamed = 1; }
        else {
            if (staged_added || staged_mod) g_git.staged = 1;
            if (staged_del) g_git.deleted = 1;
        }
    } else {
        git_fallback_status();
    }
    return &g_git;
}

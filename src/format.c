#include "minic.h"

/* ---------- styles ---------- */
int g_wrap_ansi = 1;
void style_none(Style *s) { zero_mem(s, sizeof(*s)); }
int style_eq(const Style *a, const Style *b) {
    return a->attrs == b->attrs && a->fg_kind == b->fg_kind && a->bg_kind == b->bg_kind &&
           a->fg == b->fg && a->bg == b->bg;
}
static int streq_ci(const char *a, const char *b) {
    while (*a && *b) {
        char x = *a, y = *b;
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y) return 0;
        a++; b++;
    }
    return *a == 0 && *b == 0;
}
static int named_color(const char *s) {
    static const struct { const char *n; int v; } names[] = {
        {"black",0},{"red",1},{"green",2},{"yellow",3},{"blue",4},{"purple",5},{"magenta",5},
        {"cyan",6},{"white",7},{NULL,0}
    };
    for (int i = 0; names[i].n; i++) if (streq_ci(s, names[i].n)) return names[i].v;
    return -1;
}
static int parse_color_once(const char *tok, u8 *kind, u32 *val);
static int parse_color(const char *tok, u8 *kind, u32 *val) {
    if (parse_color_once(tok, kind, val)) return 1;
    /* palette lookup */
    const char *pal = cfg_get_any("", "palette", NULL);
    char sec[128];
    if (pal && *pal) {
        int i = 0; for (const char *p = "palettes."; *p; p++) sec[i++] = *p;
        for (const char *p = pal; *p && i < 120; p++) sec[i++] = *p;
        sec[i] = 0;
        const char *v = cfg_get_any(sec, tok, NULL);
        if (v && *v) return parse_color_once(v, kind, val);
    }
    const char *v = cfg_get_any("palettes", tok, NULL);
    if (v && *v) return parse_color_once(v, kind, val);
    return 0;
}
static int parse_color_once(const char *tok, u8 *kind, u32 *val) {
    if (!tok || !*tok) return 0;
    if (tok[0] == '#') {
        u32 rgb = 0; int n = 0;
        for (const char *p = tok + 1; *p; p++, n++) {
            char c = *p; int h;
            if (c >= '0' && c <= '9') h = c - '0';
            else if (c >= 'a' && c <= 'f') h = c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') h = c - 'A' + 10;
            else return 0;
            rgb = (rgb << 4) | (u32)h;
        }
        if (n != 6) return 0;
        *kind = 3; *val = rgb; return 1;
    }
    int nc = named_color(tok);
    if (nc >= 0) { *kind = 1; *val = (u32)nc; return 1; }
    if (cstr_has_prefix(tok, "bright-") || cstr_has_prefix(tok, "bright_")) {
        int n2 = named_color(tok + 7);
        if (n2 >= 0) { *kind = 1; *val = (u32)(8 + n2); return 1; }
    }
    /* numeric 0..255 */
    const char *p = tok; u32 v = 0; int any = 0;
    while (*p >= '0' && *p <= '9') { v = v * 10 + (u32)(*p - '0'); p++; any = 1; }
    if (any && !*p && v <= 255) {
        *kind = 2; *val = v;
        return 1;
    }
    return 0;
}
int style_parse_str(const char *spec, Style *out) {
    style_none(out);
    if (!spec) return 1;
    const char *p = spec;
    int ok = 1;
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
        if (!*p) break;
        const char *start = p;
        while (*p && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r') p++;
        usize len = (usize)(p - start);
        char tok[64];
        if (len >= sizeof(tok)) { ok = 0; continue; }
        memcpy(tok, start, len); tok[len] = 0;
        if (streq_ci(tok, "none") || streq_ci(tok, "default")) { style_none(out); continue; }
        if (streq_ci(tok, "bold")) { out->attrs |= 1u << 0; continue; }
        if (streq_ci(tok, "dimmed") || streq_ci(tok, "dim")) { out->attrs |= 1u << 1; continue; }
        if (streq_ci(tok, "italic")) { out->attrs |= 1u << 2; continue; }
        if (streq_ci(tok, "underline")) { out->attrs |= 1u << 3; continue; }
        if (streq_ci(tok, "blink")) { out->attrs |= 1u << 4; continue; }
        if (streq_ci(tok, "reverse") || streq_ci(tok, "inverted")) { out->attrs |= 1u << 5; continue; }
        if (streq_ci(tok, "hidden")) { out->attrs |= 1u << 6; continue; }
        if (streq_ci(tok, "strikethrough")) { out->attrs |= 1u << 7; continue; }
        int isbg = 0;
        char *col = tok;
        if (cstr_has_prefix(tok, "bg:")) { isbg = 1; col = tok + 3; }
        else if (cstr_has_prefix(tok, "fg:")) { col = tok + 3; }
        u8 kind = 0; u32 val = 0;
        if (parse_color(col, &kind, &val)) {
            if (isbg) { out->bg_kind = kind; out->bg = val; }
            else { out->fg_kind = kind; out->fg = val; }
        } else {
            ok = 0;
        }
    }
    if (!ok) style_none(out);
    return ok;
}

static void sb_param_sep(SB *sb, int *first) {
    if (!*first) sb_putc(sb, ';');
    *first = 0;
}
static void sb_emit_attrs(SB *sb, u32 attrs, int *first) {
    static const int codes[8] = {1, 2, 3, 4, 5, 7, 8, 9};
    for (int i = 0; i < 8; i++) if (attrs & (1u << i)) {
        sb_param_sep(sb, first); sb_int(sb, codes[i]);
    }
}
static void sb_emit_color(SB *sb, u8 kind, u32 val, int bg, int *first) {
    if (kind == 1) {
        sb_param_sep(sb, first);
        if (!bg) sb_int(sb, val < 8 ? 30 + (int)val : 90 + (int)val - 8);
        else sb_int(sb, val < 8 ? 40 + (int)val : 100 + (int)val - 8);
    } else if (kind == 2) {
        sb_param_sep(sb, first); sb_int(sb, bg ? 48 : 38);
        sb_param_sep(sb, first); sb_putc(sb, '5');
        sb_param_sep(sb, first); sb_int(sb, val);
    } else if (kind == 3) {
        sb_param_sep(sb, first); sb_int(sb, bg ? 48 : 38);
        sb_param_sep(sb, first); sb_putc(sb, '2');
        sb_param_sep(sb, first); sb_int(sb, (val >> 16) & 255);
        sb_param_sep(sb, first); sb_int(sb, (val >> 8) & 255);
        sb_param_sep(sb, first); sb_int(sb, val & 255);
    }
}
/* emit full style prefix params into buf (without ESC[ m) */
static void style_params_full(SB *sb, const Style *st) {
    int first = 1;
    sb_emit_attrs(sb, st->attrs, &first);
    sb_emit_color(sb, st->bg_kind, st->bg, 1, &first);
    sb_emit_color(sb, st->fg_kind, st->fg, 0, &first);
}
static void style_params_diff(SB *sb, const Style *from, const Style *to) {
    int first = 1;
    sb_emit_attrs(sb, to->attrs & ~from->attrs, &first);
    if (to->bg_kind != from->bg_kind || to->bg != from->bg) sb_emit_color(sb, to->bg_kind, to->bg, 1, &first);
    if (to->fg_kind != from->fg_kind || to->fg != from->fg) sb_emit_color(sb, to->fg_kind, to->fg, 0, &first);
}
static void append_ansi_wrapped(SB *out, const char *seq, usize len) {
    if (!g_wrap_ansi) { sb_putmem(out, seq, len); return; }
    const char *shell = star_shell();
    if (!strcmp(shell, "bash")) { sb_puts(out, "\\["); }
    else if (!strcmp(shell, "zsh")) { sb_puts(out, "%{"); }
    sb_putmem(out, seq, len);
    if (!strcmp(shell, "bash")) { sb_puts(out, "\\]"); }
    else if (!strcmp(shell, "zsh")) { sb_puts(out, "%}"); }
}
void style_emit_prefix(SB *sb, const Style *st, const Style *from, int *wrote) {
    (void)st; (void)from; (void)wrote; (void)sb;
}
void style_transition(SB *out, const Style *from, const Style *to) {
    if (style_eq(from, to)) return;
    SB seq; char buf[128]; sb_init(&seq, buf, sizeof(buf));
    sb_puts(&seq, "\x1b[");
    if (to->attrs == 0 && to->fg_kind == 0 && to->bg_kind == 0) {
        sb_puts(&seq, "0m");
        append_ansi_wrapped(out, seq.buf, seq.len);
        return;
    }
    int need_reset = 0;
    if (from->attrs & ~to->attrs) need_reset = 1;
    if (from->fg_kind && !to->fg_kind) need_reset = 1;
    if (from->bg_kind && !to->bg_kind) need_reset = 1;
    if (need_reset) {
        sb_puts(&seq, "0m\x1b[");
        style_params_full(&seq, to);
        sb_putc(&seq, 'm');
    } else {
        style_params_diff(&seq, from, to);
        sb_putc(&seq, 'm');
    }
    append_ansi_wrapped(out, seq.buf, seq.len);
}

/* ---------- fragments ---------- */
void frag_init(Frag *f) { zero_mem(f, sizeof(*f)); }
static void frag_reserve_data(Frag *f, usize extra) {
    if (f->dlen + extra <= f->dcap) return;
    usize ncap = f->dcap ? f->dcap * 2 : 256;
    while (ncap < f->dlen + extra) ncap *= 2;
    char *nb = (char*)arena_alloc_raw(ncap);
    if (!nb) return;
    if (f->dlen) memcpy(nb, f->data, f->dlen);
    f->data = nb; f->dcap = ncap;
}
static void frag_reserve_runs(Frag *f, int extra) {
    if (f->nruns + extra <= f->rcap) return;
    int ncap = f->rcap ? f->rcap * 2 : 8;
    while (ncap < f->nruns + extra) ncap *= 2;
    Run *nr = (Run*)arena_alloc_raw(sizeof(Run) * (usize)ncap);
    if (!nr) return;
    if (f->nruns) memcpy(nr, f->runs, sizeof(Run) * (usize)f->nruns);
    f->runs = nr; f->rcap = ncap;
}
void frag_append(Frag *f, const Style *st, const char *s, usize n) {
    if (!n || !s) return;
    frag_reserve_data(f, n);
    if (f->dlen + n > f->dcap) return;
    usize off = f->dlen;
    memcpy(f->data + off, s, n);
    f->dlen += n;
    if (f->nruns > 0) {
        Run *last = &f->runs[f->nruns - 1];
        if (style_eq(&last->style, st) && last->off + last->len == off) {
            last->len += n;
            return;
        }
    }
    frag_reserve_runs(f, 1);
    if (f->nruns >= f->rcap) return;
    Run *r = &f->runs[f->nruns++];
    r->off = off; r->len = n; r->style = *st;
}
void frag_append_str(Frag *f, const Style *st, const char *s) { if (s) frag_append(f, st, s, strlen(s)); }
void frag_append_frag(Frag *dst, const Frag *src) {
    if (!src) return;
    for (int i = 0; i < src->nruns; i++) {
        const Run *r = &src->runs[i];
        frag_append(dst, &r->style, src->data + r->off, r->len);
    }
}
int frag_empty(const Frag *f) {
    if (!f) return 1;
    for (int i = 0; i < f->nruns; i++) if (f->runs[i].len) return 0;
    return 1;
}
void frag_flatten(const Frag *f, SB *out) {
    Style cur; style_none(&cur);
    for (int i = 0; i < f->nruns; i++) {
        const Run *r = &f->runs[i];
        if (!r->len) continue;
        style_transition(out, &cur, &r->style);
        sb_putmem(out, f->data + r->off, r->len);
        cur = r->style;
    }
    Style none; style_none(&none);
    style_transition(out, &cur, &none);
}

/* ---------- format engine ---------- */
static void fmt_env_lookup(FmtEnv *env, const char *name, usize nlen,
                       const char **plain, usize *plen, const Frag **frag) {
    *plain = NULL; *plen = 0; *frag = NULL;
    if (!env) return;
    for (int i = 0; i < env->nvars; i++) {
        const char *vn = env->vars[i].name;
        if (strlen(vn) == nlen && !strncmp(vn, name, nlen)) {
            if (env->vars[i].frag) { *frag = env->vars[i].frag; return; }
            if (env->vars[i].plain) { *plain = env->vars[i].plain; *plen = strlen(*plain); return; }
            return;
        }
    }
    if (env->resolve) {
        char nb[96];
        if (nlen >= sizeof(nb)) return;
        memcpy(nb, name, nlen); nb[nlen] = 0;
        Frag *f = env->resolve(env->ud, nb);
        if (f) *frag = f;
    }
}
const char *format_style_spec(const char *spec, usize len, FmtEnv *env, char *buf, usize cap) {
    int o = 0;
    usize i = 0;
    while (i < len && o + 2 < (int)cap) {
        char c = spec[i];
        if (c == '\\' && i + 1 < len) { buf[o++] = spec[i + 1]; i += 2; continue; }
        if (c == '$') {
            usize j = i + 1;
            char nb[64]; int nl = 0;
            if (j < len && spec[j] == '{') {
                j++;
                while (j < len && spec[j] != '}' && nl < 63) nb[nl++] = spec[j++];
                if (j < len && spec[j] == '}') j++;
            } else {
                while (j < len && nl < 63 && ((spec[j] >= 'a' && spec[j] <= 'z') || (spec[j] >= 'A' && spec[j] <= 'Z') ||
                       (spec[j] >= '0' && spec[j] <= '9') || spec[j] == '_')) nb[nl++] = spec[j++];
            }
            nb[nl] = 0;
            const char *pl; usize pln; const Frag *fr;
            fmt_env_lookup(env, nb, (usize)nl, &pl, &pln, &fr);
            if (pl) {
                for (usize k = 0; k < pln && o + 1 < (int)cap; k++) buf[o++] = pl[k];
            } else if (fr) {
                /* only plain text of fragment if any */
                for (int k = 0; k < fr->nruns && o + 1 < (int)cap; k++) {
                    const Run *r = &fr->runs[k];
                    for (usize q = 0; q < r->len && o + 1 < (int)cap; q++) buf[o++] = fr->data[r->off + q];
                }
            }
            i = j;
            continue;
        }
        buf[o++] = c; i++;
    }
    while (o > 0 && (buf[o-1] == ' ' || buf[o-1] == '\t')) o--;
    buf[o] = 0;
    return buf;
}

typedef struct {
    FmtEnv *env;
    const char *s;
    usize len, pos;
} FP;

static int render_seq(Frag *out, FP *fp, const Style *cur, char term, int *saw_nonempty);

static int style_is_none_local(const Style *s) {
    return s->attrs == 0 && s->fg_kind == 0 && s->bg_kind == 0;
}

static void append_var(Frag *out, const Style *cur, FmtEnv *env, const char *name, usize nlen, int *saw) {
    const char *pl; usize pln; const Frag *fr;
    fmt_env_lookup(env, name, nlen, &pl, &pln, &fr);
    if (fr) {
        if (!frag_empty(fr)) {
            if (saw) *saw = 1;
            for (int i = 0; i < fr->nruns; i++) {
                const Run *r = &fr->runs[i];
                if (style_is_none_local(&r->style)) frag_append(out, cur, fr->data + r->off, r->len);
                else frag_append(out, &r->style, fr->data + r->off, r->len);
            }
        }
    } else if (pl && pln) {
        if (saw) *saw = 1;
        frag_append(out, cur, pl, pln);
    }
}

static int render_seq(Frag *out, FP *fp, const Style *cur, char term, int *saw_nonempty) {
    while (fp->pos < fp->len) {
        char c = fp->s[fp->pos];
        if (term && c == term) { fp->pos++; return 1; }
        if (c == '\\') {
            if (fp->pos + 1 < fp->len) {
                frag_append(out, cur, &fp->s[fp->pos + 1], 1);
                fp->pos += 2;
            } else { fp->pos++; }
            continue;
        }
        if (c == '$') {
            usize save = fp->pos;
            usize j = fp->pos + 1;
            char nb[96]; usize nl = 0;
            if (j < fp->len && fp->s[j] == '{') {
                j++;
                while (j < fp->len && fp->s[j] != '}' && nl < sizeof(nb) - 1) nb[nl++] = fp->s[j++];
                if (j < fp->len && fp->s[j] == '}') j++;
            } else {
                while (j < fp->len && nl < sizeof(nb) - 1 &&
                       ((fp->s[j] >= 'a' && fp->s[j] <= 'z') || (fp->s[j] >= 'A' && fp->s[j] <= 'Z') ||
                        (fp->s[j] >= '0' && fp->s[j] <= '9') || fp->s[j] == '_')) nb[nl++] = fp->s[j++];
            }
            if (nl == 0) {
                frag_append(out, cur, "$", 1); fp->pos = save + 1; continue;
            }
            nb[nl] = 0;
            append_var(out, cur, fp->env, nb, nl, saw_nonempty);
            fp->pos = j;
            continue;
        }
        if (c == '(') {
            /* find matching ')' */
            usize start = fp->pos + 1;
            usize j = start; int depth = 1;
            while (j < fp->len) {
                char d = fp->s[j];
                if (d == '\\') { j += 2; continue; }
                if (d == '(') depth++;
                else if (d == ')') { depth--; if (depth == 0) break; }
                j++;
            }
            if (j >= fp->len) { fp->pos++; continue; }
            FP sub = { fp->env, fp->s, j, start };
            Frag tmp; frag_init(&tmp);
            int gsaw = 0;
            render_seq(&tmp, &sub, cur, 0, &gsaw);
            if (gsaw) {
                if (saw_nonempty) *saw_nonempty = 1;
                frag_append_frag(out, &tmp);
            }
            fp->pos = j + 1;
            continue;
        }
        if (c == '[') {
            /* find matching ']' */
            usize start = fp->pos + 1;
            usize j = start; int depth = 1;
            while (j < fp->len) {
                char d = fp->s[j];
                if (d == '\\') { j += 2; continue; }
                if (d == '[') depth++;
                else if (d == ']') { depth--; if (depth == 0) break; }
                j++;
            }
            if (j >= fp->len) { fp->pos++; continue; }
            usize end = j;
            usize after = j + 1;
            Style st; style_none(&st);
            if (after < fp->len && fp->s[after] == '(') {
                usize s0 = after + 1, k = s0; int d2 = 1;
                while (k < fp->len) {
                    char d = fp->s[k];
                    if (d == '\\') { k += 2; continue; }
                    if (d == '(') d2++;
                    else if (d == ')') { d2--; if (d2 == 0) break; }
                    k++;
                }
                if (k < fp->len) {
                    char spec[512];
                    const char *sp = format_style_spec(fp->s + s0, k - s0, fp->env, spec, sizeof(spec));
                    style_parse_str(sp, &st);
                    after = k + 1;
                }
            }
            FP sub = { fp->env, fp->s, end, start };
            render_seq(out, &sub, &st, 0, saw_nonempty);
            fp->pos = after;
            continue;
        }
        /* plain text run up to next special char or terminator */
        usize start = fp->pos;
        while (fp->pos < fp->len) {
            char d = fp->s[fp->pos];
            if (d == '\\' || d == '$' || d == '(' || d == '[' || (term && d == term)) break;
            fp->pos++;
        }
        if (fp->pos > start) frag_append(out, cur, fp->s + start, fp->pos - start);
        else if (fp->pos < fp->len) {
            /* stray ')' or ']' etc: emit literal */
            frag_append(out, cur, &fp->s[fp->pos], 1);
            fp->pos++;
        }
    }
    return 0;
}

void format_to_frag(Frag *out, const char *fmt, FmtEnv *env, const Style *cur) {
    if (!fmt) return;
    Style none; if (!cur) { style_none(&none); cur = &none; }
    FP fp = { env, fmt, strlen(fmt), 0 };
    render_seq(out, &fp, cur, 0, NULL);
}
Frag *frag_new(void) {
    u8 *p = (u8*)arena_alloc_raw(sizeof(Frag) + 256 + 8 * sizeof(Run));
    if (!p) return NULL;
    Frag *f = (Frag*)p;
    f->data = (char*)(p + sizeof(Frag));
    f->dcap = 256; f->dlen = 0;
    f->runs = (Run*)(p + sizeof(Frag) + 256);
    f->rcap = 8; f->nruns = 0;
    return f;
}
Frag *format_string_frag(const char *fmt, FmtEnv *env) {
    Frag *f = frag_new();
    if (!f) return NULL;
    format_to_frag(f, fmt, env, NULL);
    return f;
}
void module_format_to_frag(Frag *out, const char *fmt, VarVal *vars, int nvars, FmtEnv *outer_env) {
    FmtEnv env = { vars, nvars, outer_env ? outer_env->resolve : NULL, outer_env ? outer_env->ud : NULL };
    format_to_frag(out, fmt, &env, NULL);
}

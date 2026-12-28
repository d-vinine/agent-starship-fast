#include "minic.h"
#include "defaults.inc"

static CfgEntry **g_user_entries = NULL;
static int g_user_count = 0, g_user_cap = 0;
static int g_loaded = 0;
static char *g_sections[256];
static int g_section_count = 0;
static void record_section(const char *sec) {
    if (!sec || !*sec) return;
    for (int i = 0; i < g_section_count; i++) if (!strcmp(g_sections[i], sec)) return;
    if (g_section_count < 256) g_sections[g_section_count++] = xstrdup(sec);
}
static int g_had_user_file = 0;
static int g_parse_err = 0;
char *g_starship_config_path = NULL;
static char g_cfg_path_storage[1024];

static const DefMod *g_last_def = NULL;
static char g_last_def_name[40];
static const DefMod *find_def_mod(const char *name) {
    if (g_last_def && !strcmp(g_last_def_name, name)) return g_last_def;
    const DefMod *res = NULL;
    int lo = 0, hi = DEF_MOD_COUNT - 1;
    while (lo <= hi) {
        int mid = (lo + hi) >> 1;
        int c = strcmp(DEF_MODS[mid].name, name);
        if (c == 0) { res = &DEF_MODS[mid]; break; }
        if (c < 0) lo = mid + 1; else hi = mid - 1;
    }
    if (res) {
        usize n = strlen(name); if (n >= sizeof(g_last_def_name)) n = sizeof(g_last_def_name) - 1;
        memcpy(g_last_def_name, name, n); g_last_def_name[n] = 0;
        g_last_def = res;
    }
    return res;
}
static const char *find_def_kv(const char *key) {
    int lo = 0, hi = DEF_KV_COUNT - 1;
    while (lo <= hi) {
        int mid = (lo + hi) >> 1;
        int c = strcmp(DEF_KV[mid].key, key);
        if (c == 0) return DEF_KV[mid].val;
        if (c < 0) lo = mid + 1; else hi = mid - 1;
    }
    return NULL;
}
int module_in_list(const char *name) { return find_def_mod(name) != NULL; }
int module_kind(const char *name) { const DefMod *d = find_def_mod(name); return d ? d->kind : 0; }
int module_index(const char *name) { const DefMod *d = find_def_mod(name); return d ? (int)(d - DEF_MODS) : -1; }
const char *module_name_id(int id) { return (id >= 0 && id < DEF_MOD_COUNT) ? DEF_MODS[id].name : ""; }
int module_kind_id(int id) { return (id >= 0 && id < DEF_MOD_COUNT) ? DEF_MODS[id].kind : 0; }
int module_disabled_default_id(int id) { return (id >= 0 && id < DEF_MOD_COUNT) ? DEF_MODS[id].disabled : 0; }
int module_detect_mask_id(int id) { return (id >= 0 && id < DEF_MOD_COUNT) ? DEF_MODS[id].dmask : 0; }
const char *module_hot_id(int id, int field) {
    if (id < 0 || id >= DEF_MOD_COUNT) return NULL;
    const DefMod *d = &DEF_MODS[id];
    switch (field) {
        case 0: return d->format; case 1: return d->style; case 2: return d->symbol;
        case 3: return d->version_format; case 4: return d->detect_files;
        case 5: return d->detect_extensions; case 6: return d->detect_folders;
        case 7: return d->detect_env_vars; case 8: return d->command;
        case 9: return d->when_;
    }
    return NULL;
}
const char *module_hot(const char *name, const char *key) {
    const DefMod *d = find_def_mod(name);
    if (!d) return NULL;
    if (!strcmp(key, "format")) return d->format;
    if (!strcmp(key, "style")) return d->style;
    if (!strcmp(key, "symbol")) return d->symbol;
    if (!strcmp(key, "version_format")) return d->version_format;
    if (!strcmp(key, "detect_files")) return d->detect_files;
    if (!strcmp(key, "detect_extensions")) return d->detect_extensions;
    if (!strcmp(key, "detect_folders")) return d->detect_folders;
    if (!strcmp(key, "detect_env_vars")) return d->detect_env_vars;
    if (!strcmp(key, "disabled")) return d->disabled ? "true" : "false";
    return NULL;
}
int def_mod_exists(const char *mod) { return find_def_mod(mod) != NULL; }

static const char *hot_lookup(const DefMod *d, const char *key) {
    if (!d) return NULL;
    if (!strcmp(key, "format")) return d->format;
    if (!strcmp(key, "style")) return d->style;
    if (!strcmp(key, "symbol")) return d->symbol;
    if (!strcmp(key, "version_format")) return d->version_format;
    if (!strcmp(key, "command")) return d->command;
    if (!strcmp(key, "when")) return d->when_;
    if (!strcmp(key, "detect_files")) return d->detect_files;
    if (!strcmp(key, "detect_extensions")) return d->detect_extensions;
    if (!strcmp(key, "detect_folders")) return d->detect_folders;
    if (!strcmp(key, "detect_env_vars")) return d->detect_env_vars;
    if (!strcmp(key, "disabled")) return d->disabled ? "true" : "false";
    return NULL;
}
const char *def_mod_str(const char *mod, const char *key) {
    const DefMod *d = find_def_mod(mod);
    const char *h = hot_lookup(d, key);
    if (h) return h;
    char kb[160];
    int i = 0;
    for (const char *p = mod; *p && i < 120; p++) kb[i++] = *p;
    kb[i++] = '.';
    for (const char *p = key; *p && i < 158; p++) kb[i++] = *p;
    kb[i] = 0;
    return find_def_kv(kb);
}
const char *def_global_str(const char *key) { return find_def_kv(key); }
i64 def_mod_int(const char *mod, const char *key, i64 d) {
    const char *s = def_mod_str(mod, key);
    if (!s) return d;
    i64 v;
    return parse_int(s, &v) ? v : d;
}
int def_mod_bool(const char *mod, const char *key, int d) {
    const char *s = def_mod_str(mod, key);
    if (!s) return d;
    int v;
    return parse_bool(s, &v) ? v : d;
}
i64 def_global_int(const char *key, i64 d) {
    const char *s = def_global_str(key);
    if (!s) return d;
    i64 v;
    return parse_int(s, &v) ? v : d;
}
int def_global_bool(const char *key, int d) {
    const char *s = def_global_str(key);
    if (!s) return d;
    int v;
    return parse_bool(s, &v) ? v : d;
}
const char *def_mod_list(const char *mod, const char *key) {
    const char *s = def_mod_str(mod, key);
    return (s && *s) ? s : NULL;
}

/* ---------- user config storage ---------- */
static void add_entry(const char *section, const char *key, const char *val, int type) {
    if (!section) section = "";
    if (!key) key = "";
    if (!val) val = "";
    if (g_user_count >= g_user_cap) {
        int ncap = g_user_cap ? g_user_cap * 2 : 64;
        CfgEntry **arr = (CfgEntry**)arena_alloc(sizeof(CfgEntry*) * ncap);
        if (!arr) return;
        if (g_user_entries) memcpy(arr, g_user_entries, sizeof(CfgEntry*) * g_user_count);
        g_user_entries = arr;
        g_user_cap = ncap;
    }
    CfgEntry *e = (CfgEntry*)arena_alloc(sizeof(CfgEntry));
    if (!e) return;
    e->section = xstrdup(section);
    e->key = xstrdup(key);
    e->val = xstrdup(val);
    e->type = type;
    g_user_entries[g_user_count++] = e;
}
/* replace existing entry with same section/key or append */
static void set_entry(const char *section, const char *key, const char *val, int type) {
    for (int i = g_user_count - 1; i >= 0; i--) {
        CfgEntry *e = g_user_entries[i];
        if (!strcmp(e->section, section) && !strcmp(e->key, key)) {
            g_parse_err = 1;
            return;
        }
    }
    add_entry(section, key, val, type);
}

/* ---------- TOML parser (subset) ---------- */
typedef struct {
    const char *s;
    usize len, pos;
    int err;
} Lex;
static void skip_ws(Lex *l) {
    while (l->pos < l->len) {
        char c = l->s[l->pos];
        if (c == ' ' || c == '\t' || c == '\r') l->pos++;
        else if (c == '#') { while (l->pos < l->len && l->s[l->pos] != '\n') l->pos++; }
        else break;
    }
}
static void skip_ws_nl(Lex *l) {
    while (l->pos < l->len) {
        char c = l->s[l->pos];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') l->pos++;
        else if (c == '#') { while (l->pos < l->len && l->s[l->pos] != '\n') l->pos++; }
        else break;
    }
}
static void skip_line(Lex *l) {
    while (l->pos < l->len && l->s[l->pos] != '\n') l->pos++;
    if (l->pos < l->len) l->pos++;
}
static void utf8_append(SB *sb, u32 cp) {
    if (cp < 0x80) sb_putc(sb, (char)cp);
    else if (cp < 0x800) {
        sb_putc(sb, (char)(0xC0 | (cp >> 6)));
        sb_putc(sb, (char)(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        sb_putc(sb, (char)(0xE0 | (cp >> 12)));
        sb_putc(sb, (char)(0x80 | ((cp >> 6) & 0x3F)));
        sb_putc(sb, (char)(0x80 | (cp & 0x3F)));
    } else {
        sb_putc(sb, (char)(0xF0 | (cp >> 18)));
        sb_putc(sb, (char)(0x80 | ((cp >> 12) & 0x3F)));
        sb_putc(sb, (char)(0x80 | ((cp >> 6) & 0x3F)));
        sb_putc(sb, (char)(0x80 | (cp & 0x3F)));
    }
}
static int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
static char *parse_basic_string(Lex *l, SB *sb, int *ok) {
    /* l->pos points after opening quote (single or triple) */
    if (l->pos + 1 < l->len && l->s[l->pos] == '"' && l->s[l->pos+1] == '"') {
        l->pos += 2;
        if (l->pos < l->len && l->s[l->pos] == '\n') l->pos++;
        while (l->pos < l->len) {
            if (l->s[l->pos] == '"' && l->pos + 2 < l->len && l->s[l->pos+1] == '"' && l->s[l->pos+2] == '"') {
                l->pos += 3; *ok = 1; return sb->buf;
            }
            char c = l->s[l->pos++];
            if (c == '\\' && l->pos < l->len) {
                char e = l->s[l->pos++];
                if (e == 'n') sb_putc(sb, '\n');
                else if (e == 't') sb_putc(sb, '\t');
                else if (e == 'r') sb_putc(sb, '\r');
                else if (e == '\\') sb_putc(sb, '\\');
                else if (e == '"') sb_putc(sb, '"');
                else if (e == 'b') sb_putc(sb, '\b');
                else if (e == 'f') sb_putc(sb, '\f');
                else if (e == '\n') { while (l->pos < l->len && (l->s[l->pos]==' '||l->s[l->pos]=='\t'||l->s[l->pos]=='\n'||l->s[l->pos]=='\r')) l->pos++; }
                else if (e == 'u' || e == 'U') {
                    int nd = e == 'u' ? 4 : 8; u32 cp = 0;
                    for (int i = 0; i < nd && l->pos < l->len; i++) { int h = hexval(l->s[l->pos]); if (h < 0) break; cp = cp * 16 + (u32)h; l->pos++; }
                    utf8_append(sb, cp);
                } else { sb_putc(sb, e); }
            } else sb_putc(sb, c);
        }
        *ok = 0; return sb->buf;
    }
    while (l->pos < l->len) {
        char c = l->s[l->pos++];
        if (c == '"') { *ok = 1; return sb->buf; }
        if (c == '\n') { *ok = 0; return sb->buf; }
        if (c == '\\' && l->pos < l->len) {
            char e = l->s[l->pos++];
            if (e == 'n') sb_putc(sb, '\n');
            else if (e == 't') sb_putc(sb, '\t');
            else if (e == 'r') sb_putc(sb, '\r');
            else if (e == '\\') sb_putc(sb, '\\');
            else if (e == '"') sb_putc(sb, '"');
            else if (e == 'b') sb_putc(sb, '\b');
            else if (e == 'f') sb_putc(sb, '\f');
            else if (e == 'u' || e == 'U') {
                int nd = e == 'u' ? 4 : 8; u32 cp = 0;
                for (int i = 0; i < nd && l->pos < l->len; i++) { int h = hexval(l->s[l->pos]); if (h < 0) break; cp = cp * 16 + (u32)h; l->pos++; }
                utf8_append(sb, cp);
            } else sb_putc(sb, e);
        } else sb_putc(sb, c);
    }
    *ok = 0; return sb->buf;
}
static char *parse_literal_string(Lex *l, SB *sb) {
    if (l->pos + 1 < l->len && l->s[l->pos] == '\'' && l->s[l->pos+1] == '\'') {
        l->pos += 2;
        if (l->pos < l->len && l->s[l->pos] == '\n') l->pos++;
        while (l->pos < l->len) {
            if (l->s[l->pos] == '\'' && l->pos + 2 < l->len && l->s[l->pos+1] == '\'' && l->s[l->pos+2] == '\'') { l->pos += 3; break; }
            sb_putc(sb, l->s[l->pos++]);
        }
        return sb->buf;
    }
    while (l->pos < l->len) {
        char c = l->s[l->pos++];
        if (c == '\'') break;
        if (c == '\n') break;
        sb_putc(sb, c);
    }
    return sb->buf;
}
static char *parse_value_str(Lex *l, int *type, char *stack, usize stackcap) {
    skip_ws(l);
    if (l->pos >= l->len) { *type = 0; return xstrdup(""); }
    char c = l->s[l->pos];
    if (c == '"') {
        l->pos++;
        SB sb; sb_init(&sb, stack, stackcap);
        int ok = 0;
        char *r = parse_basic_string(l, &sb, &ok);
        if (!ok) g_parse_err = 1;
        *type = 0;
        return xstrndup(r, sb.len);
    }
    if (c == '\'') {
        l->pos++;
        SB sb; sb_init(&sb, stack, stackcap);
        char *r = parse_literal_string(l, &sb);
        *type = 0;
        return xstrndup(r, sb.len);
    }
    if (c == '[') {
        l->pos++;
        SB sb; sb_init(&sb, stack, stackcap);
        char itemstack[1024];
        int first = 1;
        int closed = 0;
        while (l->pos < l->len) {
            skip_ws_nl(l);
            if (l->pos >= l->len) break;
            if (l->s[l->pos] == ']') { l->pos++; closed = 1; break; }
            if (l->s[l->pos] == ',') { l->pos++; continue; }
            int itype = 0;
            char *item = parse_value_str(l, &itype, itemstack, sizeof(itemstack));
            if (!first) sb_putc(&sb, '\n');
            first = 0;
            sb_puts(&sb, item);
            skip_ws_nl(l);
            if (l->pos < l->len && l->s[l->pos] == ',') l->pos++;
        }
        if (!closed) g_parse_err = 1;
        *type = 3;
        return xstrndup(sb.buf, sb.len);
    }
    if (c == '{') {
        /* inline table: capture raw (not deeply parsed) */
        usize start = l->pos;
        int depth = 0;
        while (l->pos < l->len) {
            char ch = l->s[l->pos];
            if (ch == '"') { l->pos++; while (l->pos < l->len && l->s[l->pos] != '"') { if (l->s[l->pos]=='\\') l->pos++; l->pos++; } if (l->pos<l->len) l->pos++; continue; }
            if (ch == '\'') { l->pos++; while (l->pos < l->len && l->s[l->pos] != '\'') l->pos++; if (l->pos<l->len) l->pos++; continue; }
            if (ch == '{') depth++;
            else if (ch == '}') { depth--; if (depth == 0) { l->pos++; break; } }
            l->pos++;
        }
        *type = 4;
        return xstrndup(l->s + start, l->pos - start);
    }
    /* bare value until comment/newline/space/comma/] */
    usize start = l->pos;
    while (l->pos < l->len) {
        char ch = l->s[l->pos];
        if (ch == ',' || ch == ']' || ch == '}' || ch == '#' || ch == '\n' || ch == '\r') break;
        l->pos++;
    }
    usize end = l->pos;
    while (end > start && (l->s[end-1] == ' ' || l->s[end-1] == '\t')) end--;
    char *raw = xstrndup(l->s + start, end - start);
    if (!strcmp(raw, "true") || !strcmp(raw, "false")) *type = 1;
    else {
        i64 dummy;
        *type = parse_int(raw, &dummy) ? 2 : 0;
    }
    return raw;
}
static void parse_key_path(Lex *l, SB *out) {
    skip_ws(l);
    while (l->pos < l->len) {
        char c = l->s[l->pos];
        if (c == '"' || c == '\'') {
            char q = c; l->pos++;
            sb_putc(out, '\x01');
            while (l->pos < l->len && l->s[l->pos] != q) {
                char ch = l->s[l->pos++];
                if (ch == '\\' && l->pos < l->len) {
                    char e = l->s[l->pos++];
                    if (e == 'n') ch = '\n';
                    else if (e == 't') ch = '\t';
                    else if (e == 'r') ch = '\r';
                    else if (e == '\\') ch = '\\';
                    else if (e == '"') ch = '"';
                    else ch = e;
                }
                sb_putc(out, ch);
            }
            if (l->pos < l->len) l->pos++;
            sb_putc(out, '\x02');
        } else if (c == ' ' || c == '\t' || c == '=' || c == ']' || c == '\n' || c == '\r') {
            break;
        } else {
            sb_putc(out, c); l->pos++;
        }
    }
}
static void toml_parse(const char *text, usize len) {
    Lex l = { text, len, 0, 0 };
    char section[512] = "";
    char stack[4096];
    int array_counts[128]; zero_mem(array_counts, sizeof(array_counts));
    char array_bases[128][256]; int array_n = 0;
    while (l.pos < l.len) {
        skip_ws_nl(&l);
        if (l.pos >= l.len) break;
        char c = l.s[l.pos];
        if (c == '\n') { l.pos++; continue; }
        if (c == '[') {
            int is_array = (l.pos + 1 < l.len && l.s[l.pos+1] == '[');
            l.pos += is_array ? 2 : 1;
            char kstack[1024];
            SB kb; sb_init(&kb, kstack, sizeof(kstack));
            parse_key_path(&l, &kb);
            skip_ws(&l);
            if (l.pos < l.len && l.s[l.pos] == ']') l.pos++;
            if (is_array && l.pos < l.len && l.s[l.pos] == ']') l.pos++;
            /* normalize spaces around dots, preserving quoted keys */
            char base[512]; int bi = 0; int inquote = 0;
            for (usize i = 0; i < kb.len && bi < 500; i++) {
                char ch = kb.buf[i];
                if (ch == '\x01') { inquote = 1; continue; }
                if (ch == '\x02') { inquote = 0; continue; }
                if (!inquote && (ch == ' ' || ch == '\t')) continue;
                base[bi++] = ch;
            }
            base[bi] = 0;
            if (is_array) {
                int idx = -1;
                for (int i = 0; i < array_n; i++) if (!strcmp(array_bases[i], base)) { idx = i; break; }
                if (idx < 0 && array_n < 128) {
                    idx = array_n++;
                    int n = (int)strlen(base); if (n > 255) n = 255;
                    memcpy(array_bases[idx], base, n); array_bases[idx][n] = 0;
                    array_counts[idx] = 0;
                }
                int n = 0;
                if (idx >= 0) n = array_counts[idx]++;
                /* section = base.n */
                int sl = 0;
                for (const char *p = base; *p && sl < 480; p++) section[sl++] = *p;
                section[sl++] = '.';
                char nb[24]; int ni = 0; int tv = n;
                if (!tv) nb[ni++] = '0';
                while (tv) { nb[ni++] = (char)('0' + tv % 10); tv /= 10; }
                while (ni) section[sl++] = nb[--ni];
                section[sl] = 0;
            } else {
                int n = (int)strlen(base); if (n > 511) n = 511;
                memcpy(section, base, n); section[n] = 0;
            }
            record_section(section);
            skip_line(&l);
            continue;
        }
        /* key = value */
        char kstack[1024];
        SB kb; sb_init(&kb, kstack, sizeof(kstack));
        parse_key_path(&l, &kb);
        skip_ws(&l);
        if (l.pos >= l.len || l.s[l.pos] != '=') { g_parse_err = 1; skip_line(&l); continue; }
        l.pos++;
        int vtype = 0;
        SB vb; sb_init(&vb, stack, sizeof(stack));
        char *val = parse_value_str(&l, &vtype, vb.buf, vb.cap);
        /* key path may be dotted: split into section extension + final key */
        char kbuf[512]; int ki = 0; int kq = 0;
        char *last_dot = NULL;
        for (usize i = 0; i < kb.len && ki < 500; i++) {
            char ch = kb.buf[i];
            if (ch == '\x01') { kq = 1; continue; }
            if (ch == '\x02') { kq = 0; continue; }
            if (!kq && (ch == ' ' || ch == '\t')) continue;
            kbuf[ki] = ch;
            if (!kq && ch == '.') last_dot = kbuf + ki;
            ki++;
        }
        kbuf[ki] = 0;
        char fullsec[512]; int si = 0;
        if (section[0]) {
            for (const char *p = section; *p && si < 480; p++) fullsec[si++] = *p;
        }
        char *keyonly = kbuf;
        if (last_dot) {
            *last_dot = 0;
            fullsec[si++] = '.';
            for (char *p = kbuf; *p && si < 510; p++) fullsec[si++] = *p;
            keyonly = last_dot + 1;
        }
        fullsec[si] = 0;
        set_entry(fullsec, keyonly, val, vtype);
        skip_line(&l);
    }
}

const char *cfg_user_path(void) {
    if (g_cfg_path_storage[0]) return g_cfg_path_storage;
    const char *env = get_env("STARSHIP_CONFIG");
    if (env && *env) {
        usize n = strlen(env); if (n >= sizeof(g_cfg_path_storage)) n = sizeof(g_cfg_path_storage) - 1;
        memcpy(g_cfg_path_storage, env, n); g_cfg_path_storage[n] = 0;
    } else {
        const char *xdg = get_env("XDG_CONFIG_HOME");
        char tmp[1024];
        tmp[0] = 0;
        int pr;
        if (xdg && *xdg) pr = path_join(tmp, sizeof(tmp), xdg, "starship.toml");
        else pr = path_join(tmp, sizeof(tmp), home_dir(), ".config/starship.toml");
        if (pr != 0) tmp[0] = 0;
        usize n = strlen(tmp); if (n >= sizeof(g_cfg_path_storage)) n = sizeof(g_cfg_path_storage) - 1;
        memcpy(g_cfg_path_storage, tmp, n); g_cfg_path_storage[n] = 0;
    }
    g_starship_config_path = g_cfg_path_storage;
    return g_cfg_path_storage;
}
void config_load(const char *path) {
    if (g_loaded) return;
    g_loaded = 1;
    if (!path) path = cfg_user_path();
    usize len = 0;
    char *text = read_file_cstr(path, 512 * 1024, &len);
    if (!text) return;
    g_had_user_file = 1;
    g_parse_err = 0;
    toml_parse(text, len);
    if (g_parse_err) {
        g_user_count = 0;
        g_section_count = 0;
    }
}
int config_loaded_user(void) { return g_had_user_file; }
int cfg_user_count(void) { return g_user_count; }
int cfg_section_count(void) { return g_section_count; }
const char *cfg_section_name(int i) { return (i >= 0 && i < g_section_count) ? g_sections[i] : NULL; }
CfgEntry *cfg_user_entry(int i) { return (i >= 0 && i < g_user_count) ? g_user_entries[i] : NULL; }

const char *cfg_get_any(const char *section, const char *key, int *type) {
    if (!g_loaded) config_load(NULL);
    for (int i = g_user_count - 1; i >= 0; i--) {
        CfgEntry *e = g_user_entries[i];
        if (!strcmp(e->section, section ? section : "") && !strcmp(e->key, key)) {
            if (type) *type = e->type;
            return e->val;
        }
    }
    const char *v;
    if (!section || !*section) v = def_global_str(key);
    else {
        if (!strchr(section, '.')) {
            const DefMod *d = find_def_mod(section);
            const char *h = hot_lookup(d, key);
            if (h) { if (type) *type = 0; return h; }
        }
        char kb[256]; int i = 0;
        for (const char *p = section; *p && i < 200; p++) kb[i++] = *p;
        kb[i++] = '.';
        for (const char *p = key; *p && i < 250; p++) kb[i++] = *p;
        kb[i] = 0;
        v = find_def_kv(kb);
    }
    if (v && type) *type = 0;
    return v;
}
int cfg_has(const char *section, const char *key) { return cfg_get_any(section, key, NULL) != NULL; }
const char *cfg_str(const char *section, const char *key) {
    const char *v = cfg_get_any(section, key, NULL);
    return v ? v : "";
}
i64 cfg_int(const char *section, const char *key, i64 def) {
    const char *s = cfg_get_any(section, key, NULL);
    if (!s) return def;
    i64 v;
    return parse_int(s, &v) ? v : def;
}
int cfg_bool(const char *section, const char *key, int def) {
    const char *s = cfg_get_any(section, key, NULL);
    if (!s) return def;
    int v;
    return parse_bool(s, &v) ? v : def;
}
const char *cfg_list(const char *section, const char *key) {
    const char *s = cfg_get_any(section, key, NULL);
    if (!s || !*s) return NULL;
    return s;
}

#include "minic.h"
#include "mod_index.inc"


ModuleTiming g_timings[128];
int g_timing_count = 0;
int g_timing_enabled = 0;

/* ---------- prompt context globals are defined in main.c ---------- */

typedef struct { char name[128]; u8 type; } Entry;
static Entry g_entries[512];
static int g_entry_count = 0;
static int g_entries_loaded = 0;
static int g_entries_truncated = 0;

static void load_entries(void) {
    if (g_entries_loaded) return;
    g_entries_loaded = 1;
    char dir[1024];
    if (!g_cwd || !*g_cwd) { if (sys_getcwd(dir, sizeof(dir)) < 0) memcpy(dir, "/", 2); }
    else {
        usize n = strlen(g_cwd);
        if (n >= sizeof(dir)) n = sizeof(dir) - 1;
        memcpy(dir, g_cwd, n); dir[n] = 0;
    }
    i64 fd = sys_openat(AT_FDCWD, dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC, 0);
    if (fd < 0) return;
    char buf[8192];
    for (;;) {
        i64 r = sys_getdents64((int)fd, buf, sizeof(buf));
        if (r <= 0) break;
        usize pos = 0;
        while (pos < (usize)r) {
            struct linux_dirent64 *d = (struct linux_dirent64*)(buf + pos);
            pos += d->reclen;
            if (!d->reclen) break;
            if (!strcmp(d->name, ".") || !strcmp(d->name, "..")) continue;
            if (g_entry_count >= 512) { g_entries_truncated = 1; continue; }
            Entry *e = &g_entries[g_entry_count++];
            usize nl = strlen(d->name);
            if (nl >= sizeof(e->name)) nl = sizeof(e->name) - 1;
            memcpy(e->name, d->name, nl); e->name[nl] = 0;
            e->type = d->type;
        }
    }
    sys_close((int)fd);
}
static int has_entry(const char *name, int want_dir) {
    load_entries();
    if (g_entries_truncated) {
        char p[1400];
        if (path_join(p, sizeof(p), g_cwd && *g_cwd ? g_cwd : ".", name) != 0) return 0;
        struct statx st;
        if (sys_statx(p, &st) != 0) return 0;
        if (want_dir) return (st.mode & S_IFMT) == S_IFDIR;
        return 1;
    }
    for (int i = 0; i < g_entry_count; i++) {
        if (!strcmp(g_entries[i].name, name)) {
            if (want_dir) {
                if (g_entries[i].type == 4 /*DT_DIR*/) return 1;
                char p[1400];
                if (path_join(p, sizeof(p), g_cwd && *g_cwd ? g_cwd : ".", name) != 0) return 0;
                return dir_exists(p);
            }
            return 1;
        }
    }
    return 0;
}
static int entries_has_ext(const char *ext) {
    load_entries();
    usize el = strlen(ext);
    for (int i = 0; i < g_entry_count; i++) {
        const char *nm = g_entries[i].name;
        usize nl = strlen(nm);
        if (nl > el && nm[nl - el - 1] == '.' && !memcmp(nm + nl - el, ext, el)) return 1;
    }
    return 0;
}

/* Check newline-separated pattern list; patterns starting with ! act as exclusions. */
static int match_pattern_list(const char *list, int kind /*0=files,1=exts,2=folders,3=envvars*/) {
    if (!list || !*list) return 0;
    const char *p = list;
    /* first pass: negative patterns */
    while (*p) {
        const char *nl = strchr(p, '\n');
        usize ll = nl ? (usize)(nl - p) : strlen(p);
        if (ll > 1 && p[0] == '!') {
            char pat[256];
            usize pl = ll - 1; if (pl >= sizeof(pat)) pl = sizeof(pat) - 1;
            memcpy(pat, p + 1, pl); pat[pl] = 0;
            int m = 0;
            if (kind == 0) m = has_entry(pat, 0);
            else if (kind == 1) m = entries_has_ext(pat);
            else if (kind == 2) m = has_entry(pat, 1);
            else if (kind == 3) { const char *v = get_env(pat); m = v && *v; }
            if (m) return 0;
        }
        if (!nl) break;
        p = nl + 1;
    }
    p = list;
    while (*p) {
        const char *nl = strchr(p, '\n');
        usize ll = nl ? (usize)(nl - p) : strlen(p);
        if (ll > 0 && p[0] != '!') {
            char pat[256];
            usize pl = ll; if (pl >= sizeof(pat)) pl = sizeof(pat) - 1;
            memcpy(pat, p, pl); pat[pl] = 0;
            int m = 0;
            if (kind == 0) m = has_entry(pat, 0);
            else if (kind == 1) m = entries_has_ext(pat);
            else if (kind == 2) m = has_entry(pat, 1);
            else if (kind == 3) { const char *v = get_env(pat); m = v && *v; }
            if (m) return 1;
        }
        if (!nl) break;
        p = nl + 1;
    }
    return 0;
}
static int detect_by_config_id(int id, const char *mod) {
    const char *files, *exts, *folders, *envs;
    int mask = 15;
    if (cfg_user_count() == 0 && id >= 0) {
        mask = module_detect_mask_id(id);
        if (mask == 0) return 0;
        files = (mask & 1) ? module_hot_id(id, 4) : NULL;
        exts = (mask & 2) ? module_hot_id(id, 5) : NULL;
        folders = (mask & 4) ? module_hot_id(id, 6) : NULL;
        envs = (mask & 8) ? module_hot_id(id, 7) : NULL;
    } else {
        files = cfg_list(mod, "detect_files");
        exts = cfg_list(mod, "detect_extensions");
        folders = cfg_list(mod, "detect_folders");
        envs = cfg_list(mod, "detect_env_vars");
    }
    if ((!files || !*files) && (!exts || !*exts) && (!folders || !*folders) && (!envs || !*envs)) return 0;
    if (files && *files && match_pattern_list(files, 0)) return 1;
    if (exts && *exts && match_pattern_list(exts, 1)) return 1;
    if (folders && *folders && match_pattern_list(folders, 2)) return 1;
    if (envs && *envs && match_pattern_list(envs, 3)) return 1;
    return 0;
}
static int detect_by_config(const char *mod) { return detect_by_config_id(module_index(mod), mod); }

static int dir_writable(const char *p) {
    const char *q = (p && *p) ? p : ".";
    struct kstat st;
    if (sys_kstat(q, &st) != 0) return 1; /* nonexistent path: don't show read-only lock */
    return sys_faccessat(q, W_OK) == 0;
}
static int check_file_exists_fast(const char *name);

/* ---------- variable helpers ---------- */
static void vadd(VarVal *v, int *n, const char *name, const char *val) {
    if (*n >= 48) return;
    v[*n].name = name; v[*n].plain = val ? val : ""; v[*n].frag = NULL; (*n)++;
}
static void vaddf(VarVal *v, int *n, const char *name, Frag *f) {
    if (*n >= 48) return;
    v[*n].name = name; v[*n].plain = NULL; v[*n].frag = f; (*n)++;
}
static void render_mod_fmt(Frag *out, const char *mod, VarVal *vars, int n) {
    const char *fmt = cfg_get_any(mod, "format", NULL);
    if (!fmt) fmt = "";
    module_format_to_frag(out, fmt, vars, n, NULL);
}

/* ---------- package / version helpers ---------- */
static void expand_version(char *out, usize cap, const char *vf, const char *raw) {
    /* simple ${raw}/${major}/${minor}/${patch} substitution */
    char major[32], minor[32], patch[32];
    int i = 0, part = 0;
    const char *p = raw;
    char *dst = major; usize dc = sizeof(major);
    while (*p && part < 3) {
        if (*p == '.') { dst[i] = 0; part++; i = 0; dst = part == 1 ? minor : patch; dc = 32; p++; continue; }
        if ((usize)i < dc - 1) dst[i++] = *p;
        p++;
    }
    dst[i] = 0;
    if (part == 0) { minor[0] = 0; patch[0] = 0; }
    else if (part == 1) { patch[0] = 0; }
    if (!vf) vf = "${raw}";
    usize o = 0;
    for (const char *q = vf; *q && o + 1 < cap; ) {
        if (*q == '$' && q[1] == '{') {
            const char *e = strchr(q + 2, '}');
            if (!e) break;
            usize kl = (usize)(e - q - 2);
            const char *val = "";
            if (kl == 3 && !memcmp(q + 2, "raw", 3)) val = raw;
            else if (kl == 5 && !memcmp(q + 2, "major", 5)) val = major;
            else if (kl == 5 && !memcmp(q + 2, "minor", 5)) val = minor;
            else if (kl == 5 && !memcmp(q + 2, "patch", 5)) val = patch;
            while (*val && o + 1 < cap) out[o++] = *val++;
            q = e + 1;
        } else if (*q == '$') {
            /* $raw style */
            const char *names[4] = {"raw", "major", "minor", "patch"};
            const char *vals[4] = {raw, major, minor, patch};
            int matched = 0;
            for (int k = 0; k < 4; k++) {
                usize nl = strlen(names[k]);
                if (!strncmp(q + 1, names[k], nl)) {
                    const char *v = vals[k];
                    while (*v && o + 1 < cap) out[o++] = *v++;
                    q += 1 + nl; matched = 1; break;
                }
            }
            if (!matched) out[o++] = *q++;
        } else out[o++] = *q++;
    }
    out[o] = 0;
}

/* find version for a tool candidate list; cmd strings separated by '\n' */
static int find_tool_version(const char *cmds, const char *vf, char *out, usize cap, char *found_cmd, usize fcap) {
    const char *p = cmds;
    char raw[128]; raw[0] = 0;
    while (*p && *p != '\n') {
        const char *nl = strchr(p, '\n');
        usize ll = nl ? (usize)(nl - p) : strlen(p);
        char cmd[256];
        if (ll >= sizeof(cmd)) ll = sizeof(cmd) - 1;
        memcpy(cmd, p, ll); cmd[ll] = 0;
        if (command_version(0, cmd, raw, sizeof(raw))) {
            if (found_cmd && fcap) {
                usize n = ll < fcap - 1 ? ll : fcap - 1;
                memcpy(found_cmd, cmd, n); found_cmd[n] = 0;
            }
            expand_version(out, cap, vf, raw);
            return 1;
        }
        if (!nl) break;
        p = nl + 1;
    }
    out[0] = 0;
    return 0;
}

/* ---------- language table ---------- */
typedef struct {
    const char *mod;
    const char *tools; /* newline separated commands, first candidate path */
    const char *extra; /* flag: 'n' needs name, ... */
} LangDef;

static const LangDef LANGS[] = {
    {"buf", "buf --version", 0},
    {"bun", "bun --version", 0},
    {"c", "cc --version\ngcc --version\nclang --version", "c"},
    {"cmake", "cmake --version", 0},
    {"cobol", "cobc -V", 0},
    {"cpp", "c++ --version\ng++ --version\nclang++ --version", "c"},
    {"crystal", "crystal --version", 0},
    {"daml", "daml version", 0},
    {"dart", "dart --version", 0},
    {"deno", "deno --version", 0},
    {"dotnet", "dotnet --version", 0},
    {"elixir", "elixir --version", "elixir"},
    {"elm", "elm --version", 0},
    {"erlang", "erl -noshell -eval halt().", "erlang"},
    {"fennel", "fennel --version", 0},
    {"fortran", "gfortran --version\nflang --version\nflang-new --version", "c"},
    {"gleam", "gleam --version", 0},
    {"golang", "go version", 0},
    {"gradle", "gradle --version", 0},
    {"haskell", "ghc --version", 0},
    {"haxe", "haxe --version", 0},
    {"helm", "helm version", 0},
    {"java", "java -version", 0},
    {"julia", "julia --version", 0},
    {"kotlin", "kotlin -version", 0},
    {"lua", "lua -v", 0},
    {"maven", "mvn -version", 0},
    {"meson", "meson --version", 0},
    {"mojo", "mojo --version", 0},
    {"nim", "nim --version", 0},
    {"nodejs", "node --version", 0},
    {"ocaml", "ocaml -version", 0},
    {"odin", "odin version", 0},
    {"opa", "opa version", 0},
    {"perl", "perl -v", 0},
    {"php", "php --version", 0},
    {"pixi", "pixi --version", 0},
    {"pulumi", "pulumi version", 0},
    {"purescript", "purs --version", 0},
    {"python", "python --version\npython3 --version\npython2 --version", "python"},
    {"quarto", "quarto --version", 0},
    {"raku", "raku --version", 0},
    {"red", "red --version", 0},
    {"rlang", "R --version", 0},
    {"ruby", "ruby --version", 0},
    {"rust", "rustc --version", 0},
    {"scala", "scala -version", 0},
    {"solidity", "solc --version", 0},
    {"swift", "swift --version", 0},
    {"terraform", "terraform version\ntofu version", 0},
    {"typst", "typst --version", 0},
    {"vagrant", "vagrant --version", 0},
    {"vlang", "v --version", 0},
    {"xmake", "xmake --version", 0},
    {"zig", "zig version", 0},
};

/* packages */
static int read_version_from_toml(const char *path, const char *section, char *out, usize cap) {
    usize len = 0;
    char *txt = read_file_cstr(path, 256 * 1024, &len);
    if (!txt) return 0;
    const char *cur = NULL;
    const char *p = txt;
    int in_section = (!section || !*section);
    while (*p) {
        const char *nl = strchr(p, '\n');
        usize ll = nl ? (usize)(nl - p) : strlen(p);
        while (ll > 0 && (p[ll-1] == '\r' || p[ll-1] == ' ' || p[ll-1] == '\t')) ll--;
        usize lead = 0; while (lead < ll && (p[lead]==' '||p[lead]=='\t')) lead++;
        if (lead < ll && p[lead] == '[') {
            const char *hs = p + lead + 1;
            usize hl = ll - lead - 2;
            while (hl && hs[hl-1] == ']') hl--;
            in_section = (section && hl == strlen(section) && !memcmp(hs, section, hl));
            cur = NULL;
        } else if (in_section) {
            const char *q = p + lead;
            if (!strncmp(q, "version", 7)) {
                const char *r = q + 7;
                while (r < p + ll && (*r == ' ' || *r == '\t')) r++;
                if (r < p + ll && *r == '=') {
                    r++;
                    while (r < p + ll && (*r == ' ' || *r == '\t')) r++;
                    if (r < p + ll && (*r == '"' || *r == '\'')) {
                        char quote = *r++;
                        const char *e = r;
                        while (e < p + ll && *e != quote) e++;
                        usize vl = (usize)(e - r);
                        if (vl >= cap) vl = cap - 1;
                        memcpy(out, r, vl); out[vl] = 0;
                        return vl > 0;
                    }
                }
            }
        }
        (void)cur;
        if (!nl) break;
        p = nl + 1;
    }
    return 0;
}
static int read_version_from_json(const char *path, char *out, usize cap) {
    usize len = 0;
    char *txt = read_file_cstr(path, 256 * 1024, &len);
    if (!txt) return 0;
    const char *priv = strstr(txt, "\"private\"");
    if (priv && !cfg_bool("package", "display_private", 0)) {
        const char *q = priv + 9;
        while (*q == ' ' || *q == '\t' || *q == '\n' || *q == '\r' || *q == ':') q++;
        if (!strncmp(q, "true", 4)) return 0;
    }
    const char *p = strstr(txt, "\"version\"");
    if (!p) return 0;
    p += 9;
    while (*p && (*p == ' ' || *p == ':' || *p == '\t' || *p == '\n' || *p == '\r')) p++;
    if (*p != '"') return 0;
    p++;
    const char *e = p; while (*e && *e != '"') e++;
    usize vl = (usize)(e - p); if (vl >= cap) vl = cap - 1;
    memcpy(out, p, vl); out[vl] = 0;
    return vl > 0;
}
static int package_version(char *out, usize cap) {
    char p[1400];
    /* Cargo.toml */
    path_join(p, sizeof(p), g_cwd, "Cargo.toml");
    if (check_file_exists_fast("Cargo.toml")) {
        if (read_version_from_toml(p, "package", out, cap)) return 1;
    }
    if (check_file_exists_fast("package.json")) {
        path_join(p, sizeof(p), g_cwd, "package.json");
        if (read_version_from_json(p, out, cap)) return 1;
    }
    if (check_file_exists_fast("pyproject.toml")) {
        path_join(p, sizeof(p), g_cwd, "pyproject.toml");
        if (read_version_from_toml(p, "project", out, cap)) return 1;
        if (read_version_from_toml(p, "tool.poetry", out, cap)) return 1;
    }
    if (check_file_exists_fast("composer.json")) {
        path_join(p, sizeof(p), g_cwd, "composer.json");
        if (read_version_from_json(p, out, cap)) return 1;
    }
    if (check_file_exists_fast("Chart.yaml")) {
        path_join(p, sizeof(p), g_cwd, "Chart.yaml");
        usize len = 0;
        char *txt = read_file_cstr(p, 128 * 1024, &len);
        if (txt) {
            const char *q = txt;
            while (q && *q) {
                const char *nl = strchr(q, '\n');
                usize ll = nl ? (usize)(nl - q) : strlen(q);
                const char *r = q;
                while (r < q + ll && (*r == ' ' || *r == '\t')) r++;
                if ((usize)(q + ll - r) > 8 && !strncmp(r, "version:", 8)) {
                    const char *v = r + 8;
                    while (v < q + ll && (*v == ' ' || *v == '\t')) v++;
                    usize vl = (usize)(q + ll - v);
                    while (vl > 0 && (v[vl-1] == '\r' || v[vl-1] == ' ')) vl--;
                    if (vl > 0) {
                        if (vl >= cap) vl = cap - 1;
                        memcpy(out, v, vl); out[vl] = 0;
                        return 1;
                    }
                }
                if (!nl) break;
                q = nl + 1;
            }
        }
    }
    if (check_file_exists_fast("mix.exs")) {
        path_join(p, sizeof(p), g_cwd, "mix.exs");
        usize len = 0; char *txt = read_file_cstr(p, 65536, &len);
        if (txt) {
            const char *v = strstr(txt, "version:");
            if (v) {
                v += 8; while (*v == ' ' || *v == '"') v++;
                const char *e = v; while (*e && *e != '"' && *e != '\'' && *e != '\n') e++;
                usize vl = (usize)(e - v); if (vl >= cap) vl = cap - 1;
                memcpy(out, v, vl); out[vl] = 0;
                if (vl) return 1;
            }
        }
    }
    return 0;
}
static int check_file_exists_fast(const char *name) {
    load_entries();
    if (!g_entries_truncated) {
        for (int i = 0; i < g_entry_count; i++) if (!strcmp(g_entries[i].name, name)) return 1;
        return 0;
    }
    char p[1400];
    if (path_join(p, sizeof(p), g_cwd, name) != 0) return 0;
    struct statx st;
    return sys_statx(p, &st) == 0;
}

static int run_out(const char *cmdline, char *out, usize cap, int timeout) {
    if (cap) out[0] = 0;
    if (command_output(cmdline, out, cap, timeout) != 0) return 0;
    return 1;
}
static void trim_both(char *s) {
    char *p = s;
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    if (p != s) memmove(s, p, strlen(p) + 1);
    usize l = strlen(s);
    while (l > 0 && (s[l-1] == ' ' || s[l-1] == '\t' || s[l-1] == '\n' || s[l-1] == '\r')) s[--l] = 0;
}

static Frag *render_terraform(void) {
    char version[128] = "";
    const char *cmds = cfg_list("terraform", "commands");
    if (cmds && *cmds) {
        const char *p = cmds;
        while (*p) {
            const char *nl = strchr(p, '\n');
            usize ll = nl ? (usize)(nl - p) : strlen(p);
            char cmd[512];
            if (ll >= sizeof(cmd)) ll = sizeof(cmd) - 1;
            memcpy(cmd, p, ll); cmd[ll] = 0;
            char outbuf[512];
            if (run_out(cmd, outbuf, sizeof(outbuf), 500) && outbuf[0]) {
                char *l1 = outbuf;
                char *nlc = (char*)strchr(l1, '\n'); if (nlc) *nlc = 0;
                trim_both(l1);
                if (!strncmp(l1, "Terraform ", 10)) l1 += 10;
                else if (!strncmp(l1, "OpenTofu ", 9)) l1 += 9;
                trim_both(l1);
                if (*l1 == 'v') l1++;
                trim_both(l1);
                usize vl = strlen(l1); if (vl >= sizeof(version)) vl = sizeof(version) - 1;
                memcpy(version, l1, vl); version[vl] = 0;
                break;
            }
            if (!nl) break;
            p = nl + 1;
        }
    }
    char raw[160]; raw[0] = 0;
    if (version[0]) expand_version(raw, sizeof(raw), cfg_str("terraform", "version_format"), version);
    char ws[256] = "";
    const char *twe = get_env("TF_WORKSPACE");
    if (twe) {
        usize l = strlen(twe); if (l >= sizeof(ws)) l = sizeof(ws) - 1;
        memcpy(ws, twe, l); ws[l] = 0;
    } else {
        char datadir[1024];
        const char *tdd = get_env("TF_DATA_DIR");
        if (tdd && *tdd) {
            usize l = strlen(tdd); if (l >= sizeof(datadir)) l = sizeof(datadir) - 1;
            memcpy(datadir, tdd, l); datadir[l] = 0;
        } else path_join(datadir, sizeof(datadir), g_cwd, ".terraform");
        char envp[1400];
        path_join(envp, sizeof(envp), datadir, "environment");
        if (!file_exists(envp)) {
            memcpy(ws, "default", 8);
        } else {
            char *txt = read_file_cstr(envp, 512, NULL);
            if (txt) {
                usize l = strlen(txt);
                while (l > 0 && (txt[l-1] == '\n' || txt[l-1] == '\r')) txt[--l] = 0;
                if (l >= sizeof(ws)) l = sizeof(ws) - 1;
                memcpy(ws, txt, l); ws[l] = 0;
            }
        }
    }
    VarVal vars[12]; int nv = 0;
    vadd(vars, &nv, "symbol", cfg_str("terraform", "symbol"));
    vadd(vars, &nv, "style", cfg_str("terraform", "style"));
    vadd(vars, &nv, "version", raw);
    vadd(vars, &nv, "version_raw", version);
    vadd(vars, &nv, "workspace", ws);
    Frag *f = frag_new();
    render_mod_fmt(f, "terraform", vars, nv);
    return f;
}

static void read_stack_snapshot(char *out, usize cap, int *has_stack) {
    out[0] = 0;
    *has_stack = 0;
    if (!check_file_exists_fast("stack.yaml")) return;
    *has_stack = 1;
    char path[1400];
    path_join(path, sizeof(path), g_cwd, "stack.yaml");
    usize len = 0;
    char *txt = read_file_cstr(path, 128 * 1024, &len);
    int got_key = 0;
    if (txt) {
        const char *p = txt;
        while (p && *p) {
            const char *nl = strchr(p, '\n');
            usize ll = nl ? (usize)(nl - p) : strlen(p);
            const char *q = p;
            usize ql = ll;
            while (ql > 0 && (*q == ' ' || *q == '\t')) { q++; ql--; }
            const char *k = NULL; usize kl = 0;
            if (ql >= 9 && !strncmp(q, "resolver:", 9)) { k = q + 9; kl = ql - 9; }
            else if (ql >= 9 && !strncmp(q, "snapshot:", 9)) { k = q + 9; kl = ql - 9; }
            if (k) {
                got_key = 1;
                while (kl > 0 && (*k == ' ' || *k == '\t')) { k++; kl--; }
                usize vl = 0;
                while (vl < kl && k[vl] != ' ' && k[vl] != '\t' && k[vl] != '\r' && k[vl] != '#') vl++;
                if (vl > 0 && ((vl >= 3 && !strncmp(k, "lts", 3)) || (vl >= 7 && !strncmp(k, "nightly", 7)) || (vl >= 3 && !strncmp(k, "ghc", 3)))) {
                    if (vl >= cap) vl = cap - 1;
                    memcpy(out, k, vl); out[vl] = 0;
                    return;
                }
            }
            if (!nl) break;
            p = nl + 1;
        }
    }
    if (got_key) { usize l = strlen("<custom snapshot>"); if (l >= cap) l = cap - 1; memcpy(out, "<custom snapshot>", l); out[l] = 0; }
}

static Frag *render_haskell(void) {
    char snap[256]; int has_stack = 0;
    read_stack_snapshot(snap, sizeof(snap), &has_stack);
    char ghc[128] = "";
    char gout[256];
    if (run_out("ghc --numeric-version", gout, sizeof(gout), 500)) {
        trim_both(gout);
        char *nl = (char*)strchr(gout, '\n'); if (nl) *nl = 0;
        trim_both(gout);
        usize l = strlen(gout); if (l >= sizeof(ghc)) l = sizeof(ghc) - 1;
        memcpy(ghc, gout, l); ghc[l] = 0;
    }
    const char *vraw = has_stack ? snap : ghc;
    VarVal vars[12]; int nv = 0;
    vadd(vars, &nv, "symbol", cfg_str("haskell", "symbol"));
    vadd(vars, &nv, "style", cfg_str("haskell", "style"));
    vadd(vars, &nv, "version", vraw ? vraw : "");
    vadd(vars, &nv, "version_raw", vraw ? vraw : "");
    vadd(vars, &nv, "ghc_version", ghc);
    vadd(vars, &nv, "snapshot", has_stack ? snap : "");
    Frag *f = frag_new();
    render_mod_fmt(f, "haskell", vars, nv);
    return f;
}

static int detect_any_lists(const char *mod) {
    const char *files = cfg_list(mod, "detect_files");
    const char *exts = cfg_list(mod, "detect_extensions");
    const char *folders = cfg_list(mod, "detect_folders");
    const char *envs = cfg_list(mod, "detect_env_vars");
    if (files && *files && match_pattern_list(files, 0)) return 1;
    if (exts && *exts && match_pattern_list(exts, 1)) return 1;
    if (folders && *folders && match_pattern_list(folders, 2)) return 1;
    if (envs && *envs && match_pattern_list(envs, 3)) return 1;
    return 0;
}

static Frag *render_pixi(void) {
    const char *envn = get_env("PIXI_ENVIRONMENT_NAME");
    if (!envn && !detect_any_lists("pixi")) return NULL;
    const char *env_out = envn ? envn : "";
    if (!cfg_bool("pixi", "show_default_environment", 1) && !strcmp(env_out, "default")) env_out = "";
    const char *proj = get_env("PIXI_PROJECT_NAME");
    char version[128] = "";
    const char *bins = cfg_list("pixi", "pixi_binary");
    const char *cand[4]; int nc = 0;
    if (bins && *bins) {
        const char *p = bins;
        while (*p && nc < 4) {
            const char *nl = strchr(p, '\n');
            usize ll = nl ? (usize)(nl - p) : strlen(p);
            char b[256];
            if (ll >= sizeof(b)) ll = sizeof(b) - 1;
            memcpy(b, p, ll); b[ll] = 0;
            trim_both(b);
            if (b[0]) cand[nc++] = xstrndup(b, strlen(b));
            if (!nl) break;
            p = nl + 1;
        }
    }
    for (int i = 0; i < nc; i++) {
        char cmd[320];
        int n = 0;
        for (const char *x = cand[i]; *x && n < 280; x++) cmd[n++] = *x;
        const char *suf = " --version";
        for (const char *x = suf; *x; x++) cmd[n++] = *x;
        cmd[n] = 0;
        char raw[128];
        if (command_version(0, cmd, raw, sizeof(raw)) && raw[0]) {
            expand_version(version, sizeof(version), cfg_str("pixi", "version_format"), raw);
            break;
        }
    }
    VarVal vars[10]; int nv = 0;
    vadd(vars, &nv, "symbol", cfg_str("pixi", "symbol"));
    vadd(vars, &nv, "style", cfg_str("pixi", "style"));
    vadd(vars, &nv, "version", version);
    vadd(vars, &nv, "environment", env_out);
    vadd(vars, &nv, "project_name", proj ? proj : "");
    Frag *f = frag_new();
    render_mod_fmt(f, "pixi", vars, nv);
    return f;
}

static int find_upwards_file(const char *name, char *out, usize cap) {
    char dir[1024];
    usize dl = strlen(g_cwd ? g_cwd : "/");
    if (dl >= sizeof(dir)) dl = sizeof(dir) - 1;
    memcpy(dir, g_cwd ? g_cwd : "/", dl); dir[dl] = 0;
    for (;;) {
        char p[1400];
        path_join(p, sizeof(p), dir, name);
        if (file_exists(p)) {
            usize l = strlen(p); if (l >= cap) l = cap - 1;
            memcpy(out, p, l); out[l] = 0;
            return 1;
        }
        if (!strcmp(dir, "/")) break;
        char parent[1024];
        if (path_dirname(dir, parent, sizeof(parent)) != 0) break;
        if (!strcmp(parent, dir)) break;
        memcpy(dir, parent, strlen(parent) + 1);
    }
    return 0;
}
static int yaml_get_flat(const char *txt, const char *key, char *out, usize cap) {
    usize kl = strlen(key);
    const char *p = txt;
    while (p && *p) {
        const char *nl = strchr(p, '\n');
        usize ll = nl ? (usize)(nl - p) : strlen(p);
        const char *q = p;
        while (q < p + ll && (*q == ' ' || *q == '\t')) q++;
        if ((usize)(p + ll - q) > kl && !strncmp(q, key, kl) && q[kl] == ':') {
            const char *v = q + kl + 1;
            while (v < p + ll && (*v == ' ' || *v == '\t')) v++;
            usize vl = 0;
            while (vl < (usize)(p + ll - v) && v[vl] != '\r') vl++;
            while (vl > 0 && (v[vl-1] == ' ' || v[vl-1] == '\t')) vl--;
            if (vl >= cap) vl = cap - 1;
            memcpy(out, v, vl); out[vl] = 0;
            return 1;
        }
        if (!nl) break;
        p = nl + 1;
    }
    return 0;
}
static int json_get_string_after(const char *txt, const char *needle, char *out, usize cap) {
    const char *p = strstr(txt, needle);
    if (!p) return 0;
    p += strlen(needle);
    while (*p && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r' || *p == ':')) p++;
    if (*p != '"') return 0;
    p++;
    const char *e = p;
    while (*e && *e != '"') e++;
    usize l = (usize)(e - p);
    if (l >= cap) l = cap - 1;
    memcpy(out, p, l); out[l] = 0;
    return 1;
}
static Frag *render_pulumi(void) {
    char projfile[1400] = "";
    int ok = find_upwards_file("Pulumi.yaml", projfile, sizeof(projfile));
    if (!ok) ok = find_upwards_file("Pulumi.yml", projfile, sizeof(projfile));
    if (!ok) return NULL;
    if (!cfg_bool("pulumi", "search_upwards", 1)) {
        char direct[1400];
        path_join(direct, sizeof(direct), g_cwd, "Pulumi.yaml");
        if (!file_exists(direct)) {
            path_join(direct, sizeof(direct), g_cwd, "Pulumi.yml");
            if (!file_exists(direct)) return NULL;
        }
        usize l = strlen(direct); if (l >= sizeof(projfile)) l = sizeof(projfile) - 1;
        memcpy(projfile, direct, l); projfile[l] = 0;
    }
    char pname[256] = "", backend_url[512] = "";
    usize plen = 0;
    char *ptxt = read_file_cstr(projfile, 128 * 1024, &plen);
    if (ptxt) {
        yaml_get_flat(ptxt, "name", pname, sizeof(pname));
        const char *bk = strstr(ptxt, "backend:");
        if (bk) yaml_get_flat(bk, "url", backend_url, sizeof(backend_url));
    }
    /* pulumi home */
    char phome[1024];
    const char *phe = get_env("PULUMI_HOME");
    if (phe && *phe) { usize l = strlen(phe); if (l >= sizeof(phome)) l = sizeof(phome) - 1; memcpy(phome, phe, l); phome[l] = 0; }
    else path_join(phome, sizeof(phome), home_dir(), ".pulumi");
    /* credentials */
    char username[128] = "", cred_current[512] = "";
    char credpath[1400];
    path_join(credpath, sizeof(credpath), phome, "credentials.json");
    usize clen = 0;
    char *ctxt = read_file_cstr(credpath, 128 * 1024, &clen);
    if (ctxt) {
        json_get_string_after(ctxt, "\"current\"", cred_current, sizeof(cred_current));
        if (cred_current[0]) {
            const char *acc = strstr(ctxt, "\"accounts\"");
            if (acc) {
                const char *found = strstr(acc, cred_current);
                if (found) {
                    const char *u = strstr(found, "\"username\"");
                    if (u) json_get_string_after(u - 1, "\"username\"", username, sizeof(username));
                }
            }
        }
    }
    char stack[256] = "";
    if (pname[0]) {
        char hex[41];
        sha1_hex_buf(projfile, strlen(projfile), hex);
        char wname[600];
        int n = 0;
        for (const char *x = pname; *x && n < 200; x++) wname[n++] = *x;
        wname[n++] = '-';
        for (const char *x = hex; *x && n < 500; x++) wname[n++] = *x;
        const char *suf = "-workspace.json";
        for (const char *x = suf; *x; x++) wname[n++] = *x;
        wname[n] = 0;
        char wsdir[1200], wspath[1400];
        path_join(wsdir, sizeof(wsdir), phome, "workspaces");
        path_join(wspath, sizeof(wspath), wsdir, wname);
        usize wlen = 0;
        char *wtxt = read_file_cstr(wspath, 64 * 1024, &wlen);
        if (wtxt) {
            const char *backend = NULL;
            const char *benv = get_env("PULUMI_BACKEND_URL");
            if (benv && *benv) backend = benv;
            else if (backend_url[0]) backend = backend_url;
            else if (cred_current[0]) backend = cred_current;
            int got = 0;
            if (backend) {
                const char *st = strstr(wtxt, "\"stacks\"");
                if (st) {
                    const char *bk = strstr(st, backend);
                    if (bk) {
                        const char *colon = strchr(bk, ':');
                        if (colon) {
                            const char *q = colon + 1;
                            while (*q == ' ' || *q == '\t' || *q == '\n' || *q == '\r') q++;
                            if (*q == '"') { q++; const char *e = q; while (*e && *e != '"') e++; usize l = (usize)(e - q); if (l >= sizeof(stack)) l = sizeof(stack) - 1; memcpy(stack, q, l); stack[l] = 0; got = l > 0; }
                        }
                    }
                }
            }
            if (!got) got = json_get_string_after(wtxt, "\"stack\"", stack, sizeof(stack));
        }
    }
    char ver[128] = "", vraw[128] = "";
    char vout[256];
    if (run_out("pulumi version", vout, sizeof(vout), 500)) {
        trim_both(vout);
        char *nl = (char*)strchr(vout, '\n'); if (nl) *nl = 0;
        trim_both(vout);
        char *v = vout;
        if (*v == 'v') v++;
        /* strip after 3rd dot-segment suffix (e.g. .1234+hash.dirty) */
        int periods = 0; usize cut = strlen(v);
        for (usize i = 0; v[i]; i++) { if (v[i] == '.') { if (periods == 2) { cut = i; break; } periods++; } }
        usize l = cut; if (l >= sizeof(vraw)) l = sizeof(vraw) - 1;
        memcpy(vraw, v, l); vraw[l] = 0;
        expand_version(ver, sizeof(ver), cfg_str("pulumi", "version_format"), vraw);
    }
    VarVal vars[10]; int nv = 0;
    vadd(vars, &nv, "symbol", cfg_str("pulumi", "symbol"));
    vadd(vars, &nv, "style", cfg_str("pulumi", "style"));
    vadd(vars, &nv, "version", ver);
    vadd(vars, &nv, "username", username);
    vadd(vars, &nv, "stack", stack);
    Frag *f = frag_new();
    render_mod_fmt(f, "pulumi", vars, nv);
    return f;
}

static void ini_get_section_key(const char *txt, const char *section, const char *key, char *out, usize cap) {
    out[0] = 0;
    const char *p = txt;
    int in = 0;
    while (p && *p) {
        const char *nl = strchr(p, '\n');
        usize ll = nl ? (usize)(nl - p) : strlen(p);
        const char *q = p; usize ql = ll;
        while (ql > 0 && (*q == ' ' || *q == '\t' || *q == '\r')) { q++; ql--; }
        while (ql > 0 && (q[ql-1] == ' ' || q[ql-1] == '\t' || q[ql-1] == '\r')) ql--;
        if (ql > 1 && q[0] == '[') {
            char sec[128]; usize sl = ql - 2;
            if (sl >= sizeof(sec)) sl = sizeof(sec) - 1;
            memcpy(sec, q + 1, sl); sec[sl] = 0;
            in = !strcmp(sec, section);
        } else if (in) {
            const char *eq = strchr(q, '=');
            if (eq && eq < q + ql) {
                usize kl = (usize)(eq - q);
                while (kl > 0 && (q[kl-1] == ' ' || q[kl-1] == '\t')) kl--;
                if (kl == strlen(key) && !memcmp(q, key, kl)) {
                    const char *v = eq + 1;
                    while (v < q + ql && (*v == ' ' || *v == '\t')) v++;
                    usize vl = (usize)(q + ql - v);
                    if (vl >= cap) vl = cap - 1;
                    memcpy(out, v, vl); out[vl] = 0;
                    return;
                }
            }
        }
        if (!nl) break;
        p = nl + 1;
    }
}
static const char *alias_get(const char *section, const char *key) {
    for (int i = cfg_user_count() - 1; i >= 0; i--) {
        CfgEntry *e = cfg_user_entry(i);
        if (!strcmp(e->section, section) && !strcmp(e->key, key)) return e->val;
    }
    return NULL;
}
static int detect_env_list_ok(const char *list) {
    if (!list || !*list) return 1;
    int anypos = 0, poshit = 0;
    const char *p = list;
    while (*p) {
        const char *nl = strchr(p, '\n');
        usize ll = nl ? (usize)(nl - p) : strlen(p);
        if (ll > 1 && p[0] == '!') {
            char nm[128]; usize l = ll - 1; if (l >= sizeof(nm)) l = sizeof(nm) - 1;
            memcpy(nm, p + 1, l); nm[l] = 0;
            if (get_env(nm) != NULL) return 0;
        } else if (ll > 0) {
            anypos = 1;
            char nm[128]; usize l = ll; if (l >= sizeof(nm)) l = sizeof(nm) - 1;
            memcpy(nm, p, l); nm[l] = 0;
            const char *v = get_env(nm);
            if (v && *v) poshit = 1;
        }
        if (!nl) break;
        p = nl + 1;
    }
    return anypos ? poshit : 1;
}
static Frag *render_gcloud(void) {
    const char *denv = cfg_list("gcloud", "detect_env_vars");
    if (denv && *denv && !detect_env_list_ok(denv)) return NULL;
    char cdir[1024];
    const char *ce = get_env("CLOUDSDK_CONFIG");
    if (ce && *ce) { usize l = strlen(ce); if (l >= sizeof(cdir)) l = sizeof(cdir) - 1; memcpy(cdir, ce, l); cdir[l] = 0; }
    else path_join(cdir, sizeof(cdir), home_dir(), ".config/gcloud");
    char active[256] = "";
    const char *ae = get_env("CLOUDSDK_ACTIVE_CONFIG_NAME");
    if (ae) { usize l = strlen(ae); if (l >= sizeof(active)) l = sizeof(active) - 1; memcpy(active, ae, l); active[l] = 0; }
    else {
        char ap[1400];
        path_join(ap, sizeof(ap), cdir, "active_config");
        usize l = 0;
        char *t = read_file_cstr(ap, 512, &l);
        if (t) {
            char *nl = (char*)strchr(t, '\n'); if (nl) *nl = 0;
            while (*t == ' ' || *t == '\t') t++;
            usize tl = strlen(t); while (tl > 0 && (t[tl-1] == '\r' || t[tl-1] == ' ')) t[--tl] = 0;
            if (tl >= sizeof(active)) tl = sizeof(active) - 1;
            memcpy(active, t, tl); active[tl] = 0;
        }
    }
    if (!active[0] || !strcmp(active, "NONE")) return NULL;
    char cfgname[300];
    int cn = 0;
    const char *pre = "config_";
    for (const char *x = pre; *x; x++) cfgname[cn++] = *x;
    for (const char *x = active; *x && cn < 290; x++) cfgname[cn++] = *x;
    cfgname[cn] = 0;
    char confdir[1200], confpath[1400];
    path_join(confdir, sizeof(confdir), cdir, "configurations");
    path_join(confpath, sizeof(confpath), confdir, cfgname);
    usize clen = 0;
    char *ctxt = read_file_cstr(confpath, 256 * 1024, &clen);
    char account_full[256] = "", project[256] = "", region[256] = "";
    if (ctxt) {
        ini_get_section_key(ctxt, "core", "account", account_full, sizeof(account_full));
        ini_get_section_key(ctxt, "core", "project", project, sizeof(project));
        ini_get_section_key(ctxt, "compute", "region", region, sizeof(region));
    }
    const char *pe = get_env("CLOUDSDK_CORE_PROJECT");
    if (pe && *pe) { usize l = strlen(pe); if (l >= sizeof(project)) l = sizeof(project) - 1; memcpy(project, pe, l); project[l] = 0; }
    const char *re = get_env("CLOUDSDK_COMPUTE_REGION");
    if (re && *re) { usize l = strlen(re); if (l >= sizeof(region)) l = sizeof(region) - 1; memcpy(region, re, l); region[l] = 0; }
    const char *pa = alias_get("gcloud.project_aliases", project);
    if (pa) { usize l = strlen(pa); if (l >= sizeof(project)) l = sizeof(project) - 1; memcpy(project, pa, l); project[l] = 0; }
    const char *ra = alias_get("gcloud.region_aliases", region);
    if (ra) { usize l = strlen(ra); if (l >= sizeof(region)) l = sizeof(region) - 1; memcpy(region, ra, l); region[l] = 0; }
    char account[256] = "", domain[256] = "";
    const char *at = strchr(account_full, '@');
    if (at) {
        usize al = (usize)(at - account_full); if (al >= sizeof(account)) al = sizeof(account) - 1;
        memcpy(account, account_full, al); account[al] = 0;
        usize dl = strlen(at + 1); if (dl >= sizeof(domain)) dl = sizeof(domain) - 1;
        memcpy(domain, at + 1, dl); domain[dl] = 0;
    } else {
        usize al = strlen(account_full); if (al >= sizeof(account)) al = sizeof(account) - 1;
        memcpy(account, account_full, al); account[al] = 0;
    }
    VarVal vars[12]; int nv = 0;
    vadd(vars, &nv, "symbol", cfg_str("gcloud", "symbol"));
    vadd(vars, &nv, "style", cfg_str("gcloud", "style"));
    vadd(vars, &nv, "account", account);
    vadd(vars, &nv, "domain", domain);
    vadd(vars, &nv, "region", region);
    vadd(vars, &nv, "project", project);
    vadd(vars, &nv, "active", active);
    Frag *f = frag_new();
    render_mod_fmt(f, "gcloud", vars, nv);
    return f;
}

static void parse_elixir_version_out(const char *out, char *otp, usize ocap, char *ver, usize vcap) {
    otp[0] = 0; ver[0] = 0;
    const char *p = out;
    /* line 1: Erlang/OTP 23 ... */
    {
        while (*p == ' ' || *p == '\t') p++;
        const char *e = strchr(p, '\n');
        usize ll = e ? (usize)(e - p) : strlen(p);
        const char *tok = p; int idx = 0;
        while (tok < p + ll) {
            while (tok < p + ll && (*tok == ' ' || *tok == '\t')) tok++;
            if (tok >= p + ll) break;
            const char *ts = tok;
            while (tok < p + ll && *tok != ' ' && *tok != '\t' && *tok != '\r') tok++;
            idx++;
            if (idx == 2) {
                usize l = (usize)(tok - ts); if (l >= ocap) l = ocap - 1;
                memcpy(otp, ts, l); otp[l] = 0;
                break;
            }
        }
        if (!e) return;
        p = e + 1;
    }
    /* skip blank line, then Elixir <ver> */
    while (*p == '\n' || *p == '\r') p++;
    const char *e = strchr(p, '\n');
    usize ll = e ? (usize)(e - p) : strlen(p);
    const char *tok = p; int idx = 0;
    while (tok < p + ll) {
        while (tok < p + ll && (*tok == ' ' || *tok == '\t')) tok++;
        if (tok >= p + ll) break;
        const char *ts = tok;
        while (tok < p + ll && *tok != ' ' && *tok != '\t' && *tok != '\r') tok++;
        idx++;
        if (idx == 2) {
            usize l = (usize)(tok - ts); if (l >= vcap) l = vcap - 1;
            memcpy(ver, ts, l); ver[l] = 0;
            break;
        }
    }
}

static Frag *render_lang(const char *mod, const LangDef *ld, const char *path) {
    (void)path;
    char vbuf[256] = "";
    const char *vf = cfg_str(mod, "version_format");
    char found_cmd[128] = "";
    if (!strcmp(mod, "terraform")) return render_terraform();
    if (!strcmp(mod, "haskell")) return render_haskell();
    char otp_ver[64] = "";
    if (!strcmp(mod, "erlang")) {
        char eo[512];
        const char *ecmd = "erl -noshell -eval 'Fn=filename:join([code:root_dir(),\"releases\",erlang:system_info(otp_release),\"OTP_VERSION\"]),{ok,Content}=file:read_file(Fn),io:format(\"~s\",[Content]),halt(0).'";
        if (run_out(ecmd, eo, sizeof(eo), 500)) {
            trim_both(eo);
            char *nl = (char*)strchr(eo, '\n'); if (nl) *nl = 0;
            trim_both(eo);
            if (eo[0]) expand_version(vbuf, sizeof(vbuf), vf, eo);
        }
    } else if (!strcmp(mod, "elixir")) {
        char shortv[128], eo[1024];
        if (run_out("elixir --short-version", shortv, sizeof(shortv), 500)) {
            trim_both(shortv);
            if (shortv[0] && !strchr(shortv, ' ')) {
                expand_version(vbuf, sizeof(vbuf), vf, shortv);
            }
        }
        if (run_out("elixir --version", eo, sizeof(eo), 500)) {
            char elver[128];
            parse_elixir_version_out(eo, otp_ver, sizeof(otp_ver), elver, sizeof(elver));
            if (!vbuf[0] && elver[0]) expand_version(vbuf, sizeof(vbuf), vf, elver);
        }
    } else {
        find_tool_version(ld->tools, vf, vbuf, sizeof(vbuf), found_cmd, sizeof(found_cmd));
    }
    VarVal vars[40]; int nv = 0;
    vadd(vars, &nv, "symbol", cfg_str(mod, "symbol"));
    vadd(vars, &nv, "style", cfg_str(mod, "style"));
    vadd(vars, &nv, "version", vbuf);
    vadd(vars, &nv, "version_raw", vbuf);
    const char *extra = ld->extra ? ld->extra : "";
    if (!strcmp(extra, "c")) {
        char name[32] = "";
        if (!strcmp(mod, "haskell")) { /* handled above */ }
        if (found_cmd[0]) {
            char co[512];
            if (run_out(found_cmd, co, sizeof(co), 500)) {
                if (strstr(co, "clang")) memcpy(name, "clang", 6);
                else if (strstr(co, "gcc") || strstr(co, "GCC") || strstr(co, "Free Software Foundation") || strstr(co, "g++") || strstr(co, "gfortran")) {
                    if (strstr(co, "clang")) memcpy(name, "clang", 6);
                    else memcpy(name, "gcc", 4);
                }
            }
        }
        if (!name[0] && found_cmd[0]) {
            const char *bn = path_basename(found_cmd);
            if (strstr(bn, "clang")) memcpy(name, "clang", 6);
            else if (strstr(bn, "gcc") || strstr(bn, "g++") || strstr(bn, "gfortran") || !strncmp(bn, "cc", 2) || !strncmp(bn, "c++", 3)) memcpy(name, "gcc", 4);
            else { usize l = strlen(bn); if (l > 30) l = 30; memcpy(name, bn, l); name[l] = 0; }
        }
        vadd(vars, &nv, "name", name);
    } else if (!strcmp(extra, "python")) {
        const char *ve = get_env("VIRTUAL_ENV");
        char venv[256] = "";
        if (ve && *ve) {
            const char *bn = path_basename(ve);
            usize bl = strlen(bn); if (bl >= sizeof(venv)) bl = sizeof(venv) - 1;
            memcpy(venv, bn, bl); venv[bl] = 0;
        }
        vadd(vars, &nv, "virtualenv", venv);
        const char *pyenv = get_env("PYENV_VERSION");
        char pyenv_path[512];
        const char *pyenv_cfg = "";
        if (pyenv && *pyenv && find_in_path("pyenv", pyenv_path, sizeof(pyenv_path))) pyenv_cfg = cfg_str(mod, "pyenv_prefix");
        vadd(vars, &nv, "pyenv_prefix", pyenv_cfg);
        vadd(vars, &nv, "venv", venv);
    }
    if (!strcmp(mod, "elixir") || !strcmp(mod, "erlang")) vadd(vars, &nv, "otp_version", otp_ver);
    vadd(vars, &nv, "name", found_cmd[0] ? path_basename(found_cmd) : mod);
    Frag *f = frag_new();
    if (!f) return NULL;
    render_mod_fmt(f, mod, vars, nv);
    return f;
}
static Frag *render_package(void) {
    char ver[128];
    if (!package_version(ver, sizeof(ver))) return NULL;
    char raw = 0; (void)raw;
    char expanded[160];
    expand_version(expanded, sizeof(expanded), cfg_str("package", "version_format"), ver);
    VarVal vars[16]; int nv = 0;
    vadd(vars, &nv, "symbol", cfg_str("package", "symbol"));
    vadd(vars, &nv, "style", cfg_str("package", "style"));
    vadd(vars, &nv, "version", expanded);
    Frag *f = frag_new();
    render_mod_fmt(f, "package", vars, nv);
    return f;
}

/* ---------- directory ---------- */
static const char *user_cfg_get(const char *section, const char *key) {
    for (int i = cfg_user_count() - 1; i >= 0; i--) {
        CfgEntry *e = cfg_user_entry(i);
        if (!strcmp(e->section, section) && !strcmp(e->key, key)) return e->val;
    }
    return NULL;
}
static int dir_substitutions_empty(void) {
    for (int i = 0; i < cfg_user_count(); i++) {
        CfgEntry *e = cfg_user_entry(i);
        if (!strcmp(e->section, "directory.substitutions")) return 0;
    }
    return 1;
}
static void apply_directory_substitutions(char *path, usize cap) {
    if (!cfg_user_count()) return;
    for (int i = 0; i < cfg_user_count(); i++) {
        CfgEntry *e = cfg_user_entry(i);
        if (!strcmp(e->section, "directory.substitutions")) {
            const char *from = e->key, *to = e->val;
            usize fl = strlen(from), tl = strlen(to);
            if (!fl) continue;
            char out[1024]; usize o = 0;
            const char *p = path;
            while (*p && o + 1 < cap) {
                const char *hit = strstr(p, from);
                if (!hit) { while (*p && o + 1 < cap) out[o++] = *p++; break; }
                while (p < hit && o + 1 < cap) out[o++] = *p++;
                for (usize k = 0; k < tl && o + 1 < cap; k++) out[o++] = to[k];
                p = hit + fl;
            }
            out[o] = 0;
            usize n = o < cap - 1 ? o : cap - 1;
            memcpy(path, out, n); path[n] = 0;
        }
    }
}
static void dir_contract_home(const char *display, const char *home, const char *home_sym, char *out, usize cap) {
    if (home && *home) {
        usize hl = strlen(home);
        while (hl > 1 && home[hl-1] == '/') hl--;
        usize dl = strlen(display);
        if (dl == hl && !strncmp(display, home, hl)) {
            usize sl = strlen(home_sym); if (sl >= cap) sl = cap - 1;
            memcpy(out, home_sym, sl); out[sl] = 0; return;
        }
        if (dl > hl && !strncmp(display, home, hl) && display[hl] == '/') {
            int o = 0;
            for (const char *x = home_sym; *x && o < (int)cap - 1; x++) out[o++] = *x;
            for (const char *x = display + hl; *x && o < (int)cap - 1; x++) out[o++] = *x;
            out[o] = 0; return;
        }
    }
    usize dl = strlen(display); if (dl >= cap) dl = cap - 1;
    memcpy(out, display, dl); out[dl] = 0;
}
static int dir_contract_repo(const char *display, const char *repo_root, char *out, usize cap) {
    if (!display || !repo_root || !*repo_root) return 0;
    usize dl = strlen(display), rl = strlen(repo_root);
    while (rl > 1 && repo_root[rl-1] == '/') rl--;
    if (dl == rl && !strncmp(display, repo_root, rl)) {
        basename_into(repo_root, out, cap); return 1;
    }
    if (dl > rl && !strncmp(display, repo_root, rl) && display[rl] == '/') {
        char base[256];
        basename_into(repo_root, base, sizeof(base));
        int o = 0;
        for (const char *x = base; *x && o < (int)cap - 1; x++) out[o++] = *x;
        for (const char *x = display + rl; *x && o < (int)cap - 1; x++) out[o++] = *x;
        out[o] = 0; return 1;
    }
    return 0;
}
static int dir_truncate(const char *in, i64 len, char *out, usize cap) {
    if (len <= 0) return 0;
    char tmp[1024];
    usize il = strlen(in); if (il >= sizeof(tmp)) il = sizeof(tmp) - 1;
    memcpy(tmp, in, il); tmp[il] = 0;
    const char *comps[128]; int nc = 0;
    char *p = tmp;
    if (*p == '/') p++;
    while (*p) {
        while (*p == '/') p++;
        if (!*p) break;
        comps[nc++] = p;
        while (*p && *p != '/') p++;
        if (*p) *p++ = 0;
        if (nc >= 128) break;
    }
    if (nc <= (int)len) return 0;
    int start = nc - (int)len;
    int o = 0;
    for (int i = start; i < nc; i++) {
        if (i > start && o + 1 < (int)cap) out[o++] = '/';
        usize cl = strlen(comps[i]);
        if (o + (int)cl >= (int)cap - 1) cl = (usize)((int)cap - 1 - o);
        memcpy(out + o, comps[i], cl);
        o += (int)cl;
    }
    out[o] = 0;
    return 1;
}
static void dir_fish_style(int fish_len, const char *full, const char *truncated, char *out, usize cap) {
    usize fl = strlen(full), tl = strlen(truncated);
    usize rl = fl;
    if (tl > 0 && tl <= fl && !memcmp(full + fl - tl, truncated, tl)) rl = fl - tl;
    const char *repl = full;
    int o = 0;
    usize i = 0;
    for (;;) {
        if (i > 0 && o < (int)cap - 1) out[o++] = '/';
        usize s = i;
        while (i < rl && repl[i] != '/') i++;
        usize wl = i - s;
        if (wl > 0) {
            if (wl <= (usize)fish_len) {
                for (usize k = 0; k < wl && o < (int)cap - 1; k++) out[o++] = repl[s + k];
            } else if (repl[s] == '.') {
                if (o < (int)cap - 1) out[o++] = '.';
                for (int k = 0; k < fish_len && o < (int)cap - 1; k++) out[o++] = repl[s + 1 + k];
            } else {
                for (int k = 0; k < fish_len && o < (int)cap - 1; k++) out[o++] = repl[s + k];
            }
        }
        if (i >= rl) break;
        i++;
        if (i == rl) {
            if (o < (int)cap - 1) out[o++] = '/';
            break;
        }
    }
    out[o] = 0;
}

static Frag *render_directory(void) {
    const char *fmt = cfg_str("directory", "format");
    const char *style = cfg_str("directory", "style");
    const char *ro_style = cfg_str("directory", "read_only_style");
    const char *home_sym = cfg_str("directory", "home_symbol");
    const char *trunc_sym = cfg_str("directory", "truncation_symbol");
    i64 trunc_len = cfg_int("directory", "truncation_length", 3);
    int trunc_repo = cfg_bool("directory", "truncate_to_repo", 1);
    int use_logical = cfg_bool("directory", "use_logical_path", 1);
    int fish_len = (int)cfg_int("directory", "fish_style_pwd_dir_length", 0);
    const char *display = (use_logical && g_logical_cwd && *g_logical_cwd) ? g_logical_cwd : g_cwd;
    if (!display) display = "/";
    const char *home = get_env("HOME");
    if (!home) home = "";
    const char *urs = user_cfg_get("directory", "repo_root_style");
    const char *ubrs = user_cfg_get("directory", "before_repo_root_style");
    int highlight_repo_root = (urs != NULL) || (ubrs != NULL);

    int have_repo = 0;
    char repo_root[1024]; repo_root[0] = 0;
    if (trunc_repo || highlight_repo_root) {
        GitInfo *gi = git_info(g_cwd);
        if (gi->is_repo && !gi->is_bare && gi->root[0]) {
            have_repo = 1;
            usize l = strlen(gi->root); if (l >= sizeof(repo_root)) l = sizeof(repo_root) - 1;
            memcpy(repo_root, gi->root, l); repo_root[l] = 0;
        }
    }
    char contracted_repo[1024]; contracted_repo[0] = 0;
    int have_contracted_repo = 0;
    if (have_repo) have_contracted_repo = dir_contract_repo(display, repo_root, contracted_repo, sizeof(contracted_repo));

    char dir_string[1024];
    int is_truncated = 0;
    int home_repo_same = 0;
    if (have_repo) {
        usize hl = strlen(home); while (hl > 1 && home[hl-1] == '/') hl--;
        usize rl = strlen(repo_root);
        if (hl == rl && !strncmp(home, repo_root, rl)) home_repo_same = 1;
    }
    if (trunc_repo && have_contracted_repo && !home_repo_same) {
        usize l = strlen(contracted_repo); if (l >= sizeof(dir_string)) l = sizeof(dir_string) - 1;
        memcpy(dir_string, contracted_repo, l); dir_string[l] = 0;
        is_truncated = 1;
    } else {
        dir_contract_home(display, home, home_sym, dir_string, sizeof(dir_string));
        is_truncated = 0;
    }
    apply_directory_substitutions(dir_string, sizeof(dir_string));
    char tbuf[1024];
    if (dir_truncate(dir_string, trunc_len, tbuf, sizeof(tbuf))) {
        memcpy(dir_string, tbuf, strlen(tbuf) + 1);
        is_truncated = 1;
    }
    char prefix[1024]; prefix[0] = 0;
    if (is_truncated) {
        if (fish_len > 0 && dir_substitutions_empty()) {
            char contracted_home[1024];
            dir_contract_home(display, home, home_sym, contracted_home, sizeof(contracted_home));
            dir_fish_style(fish_len, contracted_home, dir_string, prefix, sizeof(prefix));
        } else {
            usize l = strlen(trunc_sym); if (l >= sizeof(prefix)) l = sizeof(prefix) - 1;
            memcpy(prefix, trunc_sym, l); prefix[l] = 0;
        }
    }
    char p0[1024] = "", p1[1024] = "", p2[1024] = "";
    int split = 0;
    if (highlight_repo_root && have_contracted_repo) {
        usize cl = strlen(contracted_repo);
        usize first_slash = 0;
        while (first_slash < cl && contracted_repo[first_slash] != '/') first_slash++;
        const char *after = contracted_repo + first_slash;
        int num_segments = 1;
        for (const char *x = after; *x; x++) if (*x == '/') num_segments++;
        int cond = (trunc_len == 0) || ((num_segments - 1) < trunc_len);
        if (cond) {
            split = 1;
            /* repo root name = first component of contracted_repo */
            usize rnl = first_slash; if (rnl >= sizeof(p1)) rnl = sizeof(p1) - 1;
            memcpy(p1, contracted_repo, rnl); p1[rnl] = 0;
            usize al = strlen(after); if (al >= sizeof(p2)) al = sizeof(p2) - 1;
            memcpy(p2, after, al); p2[al] = 0;
            /* before_root = dir_string split at repo occurrence */
            const char *found = NULL;
            const char *search = dir_string;
            for (;;) {
                const char *hit = strstr(search, contracted_repo);
                if (!hit) break;
                found = hit;
                search = hit + 1;
            }
            if (found) {
                usize bl = (usize)(found - dir_string);
                if (bl >= sizeof(p0)) bl = sizeof(p0) - 1;
                int o = 0;
                for (const char *x = prefix; *x && o < (int)sizeof(p0) - 1; x++) p0[o++] = *x;
                /* starship: prefix + before_root */
                (void)bl;
                p0[o] = 0;
                /* actually prefix + before_root text */
                if (o + (int)bl < (int)sizeof(p0) - 1) {
                    memcpy(p0 + o, dir_string, bl);
                    p0[o + (int)bl] = 0;
                }
            } else {
                int o = 0;
                for (const char *x = prefix; *x && o < (int)sizeof(p0) - 1; x++) p0[o++] = *x;
                for (const char *x = dir_string; *x && o < (int)sizeof(p0) - 1; x++) p0[o++] = *x;
                p0[o] = 0;
            }
        }
    }
    if (!split) {
        int o = 0;
        for (const char *x = prefix; *x && o < (int)sizeof(p2) - 1; x++) p2[o++] = *x;
        for (const char *x = dir_string; *x && o < (int)sizeof(p2) - 1; x++) p2[o++] = *x;
        p2[o] = 0;
    }
    const char *display_format = (p0[0] == 0 && p1[0] == 0) ? fmt : cfg_str("directory", "repo_root_format");
    const char *repo_root_style = urs ? urs : style;
    const char *before_repo_root_style = ubrs ? ubrs : style;
    int read_only = !dir_writable(g_cwd);
    VarVal vars[20]; int nv = 0;
    vadd(vars, &nv, "path", p2);
    vadd(vars, &nv, "style", style);
    vadd(vars, &nv, "read_only", read_only ? cfg_str("directory", "read_only") : "");
    vadd(vars, &nv, "read_only_style", ro_style);
    vadd(vars, &nv, "before_root_path", p0);
    vadd(vars, &nv, "before_repo_root_style", before_repo_root_style);
    vadd(vars, &nv, "repo_root", p1);
    vadd(vars, &nv, "repo_root_style", repo_root_style);
    Frag *f = frag_new();
    module_format_to_frag(f, display_format ? display_format : fmt, vars, nv, NULL);
    return f;
}

/* ---------- character / line_break ---------- */
static Frag *render_character(void) {
    const char *fmt = cfg_str("character", "format");
    const char *keymap = g_keymap ? g_keymap : "viins";
    const char *sh = star_shell();
    int is_zsh = (!strcmp(sh, "zsh"));
    int is_fish = (!strcmp(sh, "fish"));
    const char *sym_fmt;
    if (g_status != 0) sym_fmt = cfg_str("character", "error_symbol");
    else if (is_zsh && !strcmp(keymap, "vicmd")) sym_fmt = cfg_str("character", "vimcmd_symbol");
    else if (is_fish && !strcmp(keymap, "visual")) sym_fmt = cfg_str("character", "vimcmd_visual_symbol");
    else if (is_fish && !strcmp(keymap, "replace")) sym_fmt = cfg_str("character", "vimcmd_replace_symbol");
    else if (is_fish && !strcmp(keymap, "replace_one")) sym_fmt = cfg_str("character", "vimcmd_replace_one_symbol");
    else sym_fmt = cfg_str("character", "success_symbol");
    Frag *sym = format_string_frag(sym_fmt, NULL);
    VarVal vars[8]; int nv = 0;
    vaddf(vars, &nv, "symbol", sym);
    Frag *f = frag_new();
    module_format_to_frag(f, fmt, vars, nv, NULL);
    return f;
}
static Frag *render_line_break(void) {
    Frag *f = frag_new();
    Style none; style_none(&none);
    frag_append(f, &none, "\n", 1);
    return f;
}

/* ---------- username / hostname / os / shell ---------- */
static const char *alias_lookup(const char *section_aliases, const char *name) {
    /* section_aliases e.g. "username.aliases"; user entries section */
    for (int i = cfg_user_count() - 1; i >= 0; i--) {
        CfgEntry *e = cfg_user_entry(i);
        if (!strcmp(e->section, section_aliases) && !strcmp(e->key, name)) return e->val;
    }
    return NULL;
}
static Frag *render_username(void) {
    int show_always = cfg_bool("username", "show_always", 0);
    int uid = (int)sc0(SYS_getuid);
    const char *ssh = get_env("SSH_CONNECTION"); if (!ssh || !*ssh) ssh = get_env("SSH_CLIENT"); if (!ssh || !*ssh) ssh = get_env("SSH_TTY");
    const char *det = cfg_list("username", "detect_env_vars");
    int detected = match_pattern_list(det, 3);
    if (!(uid == 0 || show_always || (ssh && *ssh) || detected)) return NULL;
    const char *user = get_env("USER");
    if (!user || !*user) user = get_env("LOGNAME");
    if (!user || !*user) user = "";
    const char *al = alias_lookup("username.aliases", user);
    if (al) user = al;
    VarVal vars[8]; int nv = 0;
    vadd(vars, &nv, "user", user);
    const char *st = uid == 0 ? cfg_str("username", "style_root") : cfg_str("username", "style_user");
    vadd(vars, &nv, "style", st);
    Frag *f = frag_new();
    render_mod_fmt(f, "username", vars, nv);
    return f;
}
static Frag *render_hostname(void) {
    int ssh_only = cfg_bool("hostname", "ssh_only", 1);
    const char *ssh = get_env("SSH_CONNECTION"); if (!ssh || !*ssh) ssh = get_env("SSH_CLIENT"); if (!ssh || !*ssh) ssh = get_env("SSH_TTY");
    const char *det = cfg_list("hostname", "detect_env_vars");
    int detected = match_pattern_list(det, 3);
    if (ssh_only && !(ssh && *ssh) && !detected) return NULL;
    /* uname */
    char uts[390];
    if (sc1(SYS_uname, (i64)uts) != 0) return NULL;
    char host[256];
    const char *nodename = uts + 65;
    usize nl = strlen(nodename);
    const char *trim = cfg_str("hostname", "trim_at");
    if (trim && *trim) {
        const char *hit = strstr(nodename, trim);
        if (hit) nl = (usize)(hit - nodename);
    }
    if (nl >= sizeof(host)) nl = sizeof(host) - 1;
    memcpy(host, nodename, nl); host[nl] = 0;
    const char *al = alias_lookup("hostname.aliases", host);
    if (al) {
        usize l = strlen(al); if (l >= sizeof(host)) l = sizeof(host) - 1;
        memcpy(host, al, l); host[l] = 0;
    }
    VarVal vars[8]; int nv = 0;
    vadd(vars, &nv, "hostname", host);
    vadd(vars, &nv, "style", cfg_str("hostname", "style"));
    vadd(vars, &nv, "ssh_symbol", (ssh && *ssh) ? cfg_str("hostname", "ssh_symbol") : "");
    Frag *f = frag_new();
    render_mod_fmt(f, "hostname", vars, nv);
    return f;
}
static int osrel_get(const char *txt, const char *key, char *out, usize cap) {
    out[0] = 0;
    if (!txt) return 0;
    usize kl = strlen(key);
    const char *p = txt;
    while (p && *p) {
        if (!strncmp(p, key, kl) && p[kl] == '=') {
            const char *v = p + kl + 1;
            if (*v == '"' || *v == '\'') v++;
            const char *e = v;
            while (*e && *e != '\n' && *e != '"' && *e != '\'' && *e != '\r') e++;
            usize l = (usize)(e - v);
            if (l >= cap) l = cap - 1;
            memcpy(out, v, l); out[l] = 0;
            return l > 0;
        }
        const char *nl = strchr(p, '\n');
        if (!nl) break;
        p = nl + 1;
    }
    return 0;
}
static Frag *render_os(void) {
    char id[64] = "", name_env[128] = "", pretty[256] = "", verid[128] = "", ver[256] = "", codename_env[128] = "", distrib[64] = "";
    usize len = 0;
    char *txt = read_file_cstr("/etc/os-release", 16384, &len);
    if (!txt) txt = read_file_cstr("/usr/lib/os-release", 16384, &len);
    if (txt) {
        osrel_get(txt, "ID", id, sizeof(id));
        osrel_get(txt, "NAME", name_env, sizeof(name_env));
        osrel_get(txt, "PRETTY_NAME", pretty, sizeof(pretty));
        osrel_get(txt, "VERSION_ID", verid, sizeof(verid));
        osrel_get(txt, "VERSION", ver, sizeof(ver));
        osrel_get(txt, "VERSION_CODENAME", codename_env, sizeof(codename_env));
        osrel_get(txt, "DISTRIB_ID", distrib, sizeof(distrib));
    }
    char lc[64];
    usize il = strlen(id);
    if (il >= sizeof(lc)) il = sizeof(lc) - 1;
    for (usize i = 0; i < il; i++) lc[i] = (id[i] >= 'A' && id[i] <= 'Z') ? (char)(id[i] + 32) : id[i];
    lc[il] = 0;
    const char *symkey = "Linux";
    const char *ostype = "Linux";
    const char *osname = NULL;
    const char *rolling_version = NULL;
    if (!strcmp(lc, "void")) { symkey = "Void"; ostype = "Void"; osname = "Void Linux"; rolling_version = "Rolling Release"; }
    else if (!strcmp(lc, "ubuntu")) { symkey = "Ubuntu"; ostype = "Ubuntu"; osname = "Ubuntu"; }
    else if (!strcmp(lc, "debian")) { symkey = "Debian"; ostype = "Debian"; osname = "Debian GNU/Linux"; }
    else if (!strcmp(lc, "arch") || !strcmp(lc, "archlinux")) { symkey = "Arch"; ostype = "Arch"; osname = "Arch Linux"; rolling_version = "Rolling Release"; }
    else if (!strcmp(lc, "fedora")) { symkey = "Fedora"; ostype = "Fedora"; osname = "Fedora Linux"; }
    else if (!strcmp(lc, "alpine")) { symkey = "Alpine"; ostype = "Alpine"; osname = "Alpine Linux"; }
    else if (!strcmp(lc, "nixos")) { symkey = "NixOS"; ostype = "NixOS"; osname = "NixOS"; }
    else if (!strcmp(lc, "linuxmint")) { symkey = "Mint"; ostype = "Mint"; osname = "Linux Mint"; }
    else if (!strcmp(lc, "manjaro") || !strcmp(lc, "manjaro-arch")) { symkey = "Manjaro"; ostype = "Manjaro"; osname = "Manjaro Linux"; }
    else if (!strcmp(lc, "opensuse") || !strncmp(lc, "opensuse", 8)) { symkey = "openSUSE"; ostype = "openSUSE"; osname = "openSUSE"; }
    else if (!strcmp(lc, "centos")) { symkey = "CentOS"; ostype = "CentOS"; osname = "CentOS"; }
    else if (!strcmp(lc, "rocky")) { symkey = "RockyLinux"; ostype = "RockyLinux"; osname = "Rocky Linux"; }
    else if (!strcmp(lc, "almalinux") || !strcmp(lc, "alma")) { symkey = "AlmaLinux"; ostype = "AlmaLinux"; osname = "AlmaLinux"; }
    else if (!strcmp(lc, "gentoo")) { symkey = "Gentoo"; ostype = "Gentoo"; osname = "Gentoo"; }
    else if (!strcmp(lc, "kali")) { symkey = "Kali"; ostype = "Kali"; osname = "Kali Linux"; }
    else if (!strcmp(lc, "pop")) { symkey = "Pop"; ostype = "Pop"; osname = "Pop!_OS"; }
    else if (!strcmp(lc, "raspbian")) { symkey = "Raspbian"; ostype = "Raspbian"; osname = "Raspbian"; }
    else if (!strcmp(lc, "elementary") || !strcmp(lc, "elementary OS")) { symkey = "Elementary"; ostype = "Elementary"; osname = "elementary OS"; }
    else if (!strcmp(lc, "endeavouros")) { symkey = "EndeavourOS"; ostype = "EndeavourOS"; osname = "EndeavourOS"; }
    else if (!strcmp(lc, "garuda")) { symkey = "Garuda"; ostype = "Garuda"; osname = "Garuda Linux"; }
    else if (!strcmp(lc, "solus")) { symkey = "Solus"; ostype = "Solus"; osname = "Solus"; }
    else if (!strcmp(lc, "redhat") || !strcmp(lc, "rhel")) { symkey = "RedHatEnterprise"; ostype = "RedHatEnterprise"; osname = "Red Hat Enterprise Linux"; }
    else if (!strcmp(lc, "oracle") || !strncmp(lc, "ol", 2)) { symkey = "OracleLinux"; ostype = "OracleLinux"; osname = "Oracle Linux"; }
    else if (!strcmp(lc, "amzn") || !strcmp(lc, "amazon")) { symkey = "Amazon"; ostype = "Amazon"; osname = "Amazon Linux"; }
    if (!osname) osname = pretty[0] ? pretty : (name_env[0] ? name_env : "Linux");
    char version[256] = "";
    if (rolling_version) { usize l = strlen(rolling_version); if (l >= sizeof(version)) l = sizeof(version) - 1; memcpy(version, rolling_version, l); version[l] = 0; }
    else if (verid[0]) { usize l = strlen(verid); if (l >= sizeof(version)) l = sizeof(version) - 1; memcpy(version, verid, l); version[l] = 0; }
    else if (ver[0]) { usize l = strlen(ver); if (l >= sizeof(version)) l = sizeof(version) - 1; memcpy(version, ver, l); version[l] = 0; }
    char codename[128] = "";
    if (codename_env[0]) { usize l = strlen(codename_env); if (l >= sizeof(codename)) l = sizeof(codename) - 1; memcpy(codename, codename_env, l); codename[l] = 0; }
    else if (distrib[0]) { usize l = strlen(distrib); if (l >= sizeof(codename)) l = sizeof(codename) - 1; memcpy(codename, distrib, l); codename[l] = 0; }
    const char *symbol = cfg_str("os.symbols", symkey);
    if (!symbol || !*symbol) symbol = cfg_str("os.symbols", "Linux");
    VarVal vars[12]; int nv = 0;
    vadd(vars, &nv, "symbol", symbol ? symbol : "");
    vadd(vars, &nv, "style", cfg_str("os", "style"));
    vadd(vars, &nv, "name", osname);
    vadd(vars, &nv, "type", ostype);
    vadd(vars, &nv, "version", version);
    vadd(vars, &nv, "codename", codename);
    vadd(vars, &nv, "edition", "");
    Frag *f = frag_new();
    render_mod_fmt(f, "os", vars, nv);
    return f;
}
static Frag *render_shell(void) {
    const char *sh = star_shell();
    const char *ind = cfg_str("shell", "unknown_indicator");
    if (!strcmp(sh, "bash")) ind = cfg_str("shell", "bash_indicator");
    else if (!strcmp(sh, "zsh")) ind = cfg_str("shell", "zsh_indicator");
    else if (!strcmp(sh, "fish")) ind = cfg_str("shell", "fish_indicator");
    else if (!strcmp(sh, "powershell") || !strcmp(sh, "pwsh")) ind = cfg_str("shell", "powershell_indicator");
    else if (!strcmp(sh, "ion")) ind = cfg_str("shell", "ion_indicator");
    else if (!strcmp(sh, "elvish")) ind = cfg_str("shell", "elvish_indicator");
    else if (!strcmp(sh, "tcsh")) ind = cfg_str("shell", "tcsh_indicator");
    else if (!strcmp(sh, "nu")) ind = cfg_str("shell", "nu_indicator");
    else if (!strcmp(sh, "xonsh")) ind = cfg_str("shell", "xonsh_indicator");
    else if (!strcmp(sh, "cmd")) ind = cfg_str("shell", "cmd_indicator");
    if (!ind || !*ind) return NULL;
    VarVal vars[8]; int nv = 0;
    vadd(vars, &nv, "indicator", ind);
    vadd(vars, &nv, "style", cfg_str("shell", "style"));
    Frag *f = frag_new();
    render_mod_fmt(f, "shell", vars, nv);
    return f;
}

/* ---------- status / cmd_duration / jobs / shlvl / time ---------- */
static void fmt_i64s(char *out, i64 v) {
    char b[24]; int n = 0;
    int neg = v < 0;
    if (neg) v = -v;
    if (!v) b[n++] = '0';
    while (v) { b[n++] = (char)('0' + (int)(v % 10)); v /= 10; }
    int o = 0;
    if (neg) out[o++] = '-';
    while (n) out[o++] = b[--n];
    out[o] = 0;
}
static const char *status_common_meaning(int ex) {
    if (ex > 128) return NULL;
    switch (ex) {
        case 0: return "";
        case 1: return "ERROR";
        case 2: return "USAGE";
        case 64: return "USAGE";
        case 65: return "DATAERR";
        case 66: return "NOINPUT";
        case 67: return "NOUSER";
        case 68: return "NOHOST";
        case 69: return "UNAVAILABLE";
        case 70: return "SOFTWARE";
        case 71: return "OSERR";
        case 72: return "OSFILE";
        case 73: return "CANTCREAT";
        case 74: return "IOERR";
        case 75: return "TEMPFAIL";
        case 76: return "PROTOCOL";
        case 77: return "NOPERM";
        case 78: return "CONFIG";
        case 126: return "NOPERM";
        case 127: return "NOTFOUND";
    }
    return NULL;
}
static const char *status_signal_name(int sig) {
    switch (sig) {
        case 1: return "HUP";
        case 2: return "INT";
        case 3: return "QUIT";
        case 4: return "ILL";
        case 5: return "TRAP";
        case 6: return "IOT";
        case 7: return "BUS";
        case 8: return "FPE";
        case 9: return "KILL";
        case 10: return "USR1";
        case 11: return "SEGV";
        case 12: return "USR2";
        case 13: return "PIPE";
        case 14: return "ALRM";
        case 15: return "TERM";
        case 16: return "STKFLT";
        case 17: return "CHLD";
        case 18: return "CONT";
        case 19: return "STOP";
        case 20: return "TSTP";
        case 21: return "TTIN";
        case 22: return "TTOU";
    }
    return NULL;
}
static void status_hex_i32(int v, char *out) {
    const char *hd = "0123456789ABCDEF";
    unsigned int u = (unsigned int)v;
    char b[16]; int n = 0;
    if (!u) b[n++] = '0';
    while (u) { b[n++] = hd[u & 15]; u >>= 4; }
    int o = 0;
    out[o++] = '0'; out[o++] = 'x';
    while (n) out[o++] = b[--n];
    out[o] = 0;
}
static Frag *status_render_code(const char *code_str, int code, const char *fmt,
                                Frag *pipestatus_frag, const char *style) {
    char hexs[16];
    status_hex_i32(code, hexs);
    const char *cm = status_common_meaning(code);
    int rec_sig = cfg_bool("status", "recognize_signal_code", 1);
    int sig_num = (rec_sig && code >= 129) ? code - 128 : 0;
    char signum[16] = "";
    if (sig_num) fmt_i64s(signum, sig_num);
    const char *sname = sig_num ? status_signal_name(sig_num) : NULL;
    if (sig_num && !sname && signum[0]) sname = signum;
    const char *maybe = (cm == NULL && sname == NULL) ? code_str : "";
    int map_sym = cfg_bool("status", "map_symbol", 0);
    const char *symbol;
    if (code == 0) symbol = cfg_str("status", "success_symbol");
    else if (code == 126 && map_sym) symbol = cfg_str("status", "not_executable_symbol");
    else if (code == 127 && map_sym) symbol = cfg_str("status", "not_found_symbol");
    else if (code == 130 && rec_sig && map_sym) symbol = cfg_str("status", "sigint_symbol");
    else if (code >= 129 && code < 256 && rec_sig && map_sym) symbol = cfg_str("status", "signal_symbol");
    else symbol = cfg_str("status", "symbol");
    if (!symbol) symbol = "";
    VarVal symvars[10]; int snv = 0;
    vadd(symvars, &snv, "status", code_str);
    vadd(symvars, &snv, "int", code_str);
    vadd(symvars, &snv, "hex_status", hexs);
    vadd(symvars, &snv, "maybe_int", maybe);
    vadd(symvars, &snv, "common_meaning", cm ? cm : "");
    vadd(symvars, &snv, "signal_number", signum);
    vadd(symvars, &snv, "signal_name", sname ? sname : "");
    vadd(symvars, &snv, "style", style ? style : "");
    Frag *symf = frag_new();
    module_format_to_frag(symf, symbol, symvars, snv, NULL);
    VarVal vars[14]; int nv = 0;
    vaddf(vars, &nv, "symbol", symf);
    vadd(vars, &nv, "style", style ? style : "");
    vadd(vars, &nv, "status", code_str);
    vadd(vars, &nv, "int", code_str);
    vadd(vars, &nv, "hex_status", hexs);
    vadd(vars, &nv, "maybe_int", maybe);
    vadd(vars, &nv, "common_meaning", cm ? cm : "");
    vadd(vars, &nv, "signal_number", signum);
    vadd(vars, &nv, "signal_name", sname ? sname : "");
    vaddf(vars, &nv, "pipestatus", pipestatus_frag);
    Frag *f = frag_new();
    module_format_to_frag(f, fmt ? fmt : "", vars, nv, NULL);
    return f;
}
static Frag *render_status(void) {
    if (g_status_invalid) return NULL;
    const char *style = cfg_str("status", "style");
    const char *suc_style = cfg_get_any("status", "success_style", NULL);
    const char *fail_style = cfg_get_any("status", "failure_style", NULL);
    int piped = 0;
    if (cfg_bool("status", "pipestatus", 0) && g_have_pipestatus && g_pipestatus_n > 1) piped = 1;
    int all_zero = 1;
    if (piped) {
        for (int i = 0; i < g_pipestatus_n; i++) if (g_pipestatus[i] != 0) { all_zero = 0; break; }
    }
    const char *ss = cfg_str("status", "success_symbol");
    if (g_status == 0 && (!ss || !*ss) && (!piped || all_zero)) return NULL;
    char code_str[32];
    fmt_i64s(code_str, g_status);
    int code = (int)g_status;
    Frag *psfrag = NULL;
    if (piped) {
        const char *seg_fmt = cfg_get_any("status", "pipestatus_segment_format", NULL);
        if (!seg_fmt || !*seg_fmt) seg_fmt = cfg_str("status", "format");
        const char *sep = cfg_str("status", "pipestatus_separator");
        if (!sep) sep = "";
        psfrag = frag_new();
        for (int i = 0; i < g_pipestatus_n; i++) {
            char cbuf[32];
            fmt_i64s(cbuf, g_pipestatus[i]);
            char full[2048];
            usize a = strlen(seg_fmt), b = strlen(sep);
            if (i < g_pipestatus_n - 1) {
                if (a + b + 1 < sizeof(full)) { memcpy(full, seg_fmt, a); memcpy(full + a, sep, b); full[a + b] = 0; }
                else { memcpy(full, seg_fmt, sizeof(full) - 1); full[sizeof(full) - 1] = 0; }
            } else {
                if (a < sizeof(full)) memcpy(full, seg_fmt, a + 1);
                else { memcpy(full, seg_fmt, sizeof(full) - 1); full[sizeof(full) - 1] = 0; }
            }
            const char *st = (g_pipestatus[i] == 0 && suc_style && *suc_style) ? suc_style
                           : (g_pipestatus[i] != 0 && fail_style && *fail_style) ? fail_style : style;
            Frag *ef = status_render_code(cbuf, (int)g_pipestatus[i], full, NULL, st);
            frag_append_frag(psfrag, ef);
        }
    }
    const char *fmt = piped ? (cfg_str("status", "pipestatus_format") ? cfg_str("status", "pipestatus_format") : cfg_str("status", "format"))
                            : cfg_str("status", "format");
    const char *st = (code == 0 && suc_style && *suc_style) ? suc_style
                   : (code != 0 && fail_style && *fail_style) ? fail_style : style;
    return status_render_code(code_str, code, fmt, psfrag, st);
}
static void fmt_unit(char *out, usize cap, int *o, i64 v, const char *unit) {
    char b[24]; int n = 0;
    if (!v) b[n++] = '0';
    while (v) { b[n++] = (char)('0' + (int)(v % 10)); v /= 10; }
    while (n && (usize)*o + 1 < cap) out[(*o)++] = b[--n];
    for (const char *p = unit; *p && (usize)*o + 1 < cap; p++) out[(*o)++] = *p;
}
static void format_duration(i64 ms, int show_ms, char *out, usize cap) {
    if (ms < 0) ms = 0;
    i64 total_s = ms / 1000;
    i64 rem_ms = ms % 1000;
    if (total_s == 0) {
        int o = 0;
        if (show_ms) { fmt_unit(out, cap, &o, rem_ms, "ms"); out[o] = 0; }
        else { if (cap > 2) { out[0] = '0'; out[1] = 's'; out[2] = 0; } else out[0] = 0; }
        return;
    }
    i64 d = total_s / 86400, h = (total_s % 86400) / 3600, m = (total_s % 3600) / 60, sec = total_s % 60;
    int o = 0;
    if (d > 0) { fmt_unit(out, cap, &o, d, "d"); fmt_unit(out, cap, &o, h, "h"); fmt_unit(out, cap, &o, m, "m"); fmt_unit(out, cap, &o, sec, "s"); }
    else if (h > 0) { fmt_unit(out, cap, &o, h, "h"); fmt_unit(out, cap, &o, m, "m"); fmt_unit(out, cap, &o, sec, "s"); }
    else if (m > 0) { fmt_unit(out, cap, &o, m, "m"); fmt_unit(out, cap, &o, sec, "s"); }
    else { fmt_unit(out, cap, &o, sec, "s"); }
    if (show_ms) fmt_unit(out, cap, &o, rem_ms, "ms");
    out[o] = 0;
}
static Frag *render_cmd_duration(void) {
    if (g_dur_invalid) return NULL;
    i64 min_time = cfg_int("cmd_duration", "min_time", 2000);
    if (g_cmd_duration < min_time) return NULL;
    char dur[64];
    format_duration(g_cmd_duration, cfg_bool("cmd_duration", "show_milliseconds", 0), dur, sizeof(dur));
    VarVal vars[8]; int nv = 0;
    vadd(vars, &nv, "duration", dur);
    vadd(vars, &nv, "style", cfg_str("cmd_duration", "style"));
    Frag *f = frag_new();
    render_mod_fmt(f, "cmd_duration", vars, nv);
    return f;
}
static Frag *render_jobs(void) {
    i64 threshold = cfg_int("jobs", "threshold", 1);
    if (g_jobs < threshold) return NULL;
    char num[16] = "";
    if (g_jobs >= cfg_int("jobs", "number_threshold", 2)) {
        char b[16]; int bi = 0; int v = g_jobs; if (!v) b[bi++] = '0';
        while (v) { b[bi++] = (char)('0' + v % 10); v /= 10; }
        int o = 0; while (bi) num[o++] = b[--bi]; num[o] = 0;
    }
    const char *sym = g_jobs >= cfg_int("jobs", "symbol_threshold", 1) ? cfg_str("jobs", "symbol") : "";
    VarVal vars[8]; int nv = 0;
    vadd(vars, &nv, "symbol", sym);
    vadd(vars, &nv, "number", num);
    vadd(vars, &nv, "style", cfg_str("jobs", "style"));
    Frag *f = frag_new();
    render_mod_fmt(f, "jobs", vars, nv);
    return f;
}
static Frag *render_shlvl(void) {
    i64 threshold = cfg_int("shlvl", "threshold", 2);
    i64 sh = g_shlvl;
    if (sh < threshold) return NULL;
    char num[24]; int o = 0; char b[16]; int bi = 0; i64 v = sh;
    if (!v) b[bi++] = '0';
    while (v) { b[bi++] = (char)('0' + v % 10); v /= 10; }
    while (bi) num[o++] = b[--bi]; num[o] = 0;
    const char *sym = cfg_str("shlvl", "symbol");
    char rbuf[256];
    if (cfg_bool("shlvl", "repeat", 0)) {
        i64 ro = cfg_int("shlvl", "repeat_offset", 0);
        i64 cnt = sh - ro;
        if (cnt < 0) cnt = 0;
        usize sl = sym ? strlen(sym) : 0;
        int o = 0;
        for (i64 k = 0; k < cnt && o + (int)sl < (int)sizeof(rbuf) - 1; k++) {
            if (sl) memcpy(rbuf + o, sym, sl);
            o += (int)sl;
        }
        rbuf[o] = 0;
        sym = rbuf;
    }
    VarVal vars[8]; int nv = 0;
    vadd(vars, &nv, "symbol", sym);
    vadd(vars, &nv, "shlvl", num);
    vadd(vars, &nv, "style", cfg_str("shlvl", "style"));
    Frag *f = frag_new();
    render_mod_fmt(f, "shlvl", vars, nv);
    return f;
}
static u32 be32(const u8 *p) { return ((u32)p[0]<<24)|((u32)p[1]<<16)|((u32)p[2]<<8)|p[3]; }
static int tzif_offset_for(const u8 *d, usize len, i64 now) {
    if (len < 44 || memcmp(d, "TZif", 4) != 0) return 0;
    /* check v2 */
    u32 ttisgmtcnt=be32(d+20), ttisstdcnt=be32(d+24), leapcnt=be32(d+28), timecnt=be32(d+32), typecnt=be32(d+36), charcnt=be32(d+40);
    usize pos = 44;
    int hdr = 0;
    if (d[4] >= '2') {
        usize v1 = (usize)timecnt*4 + timecnt + (usize)typecnt*6 + charcnt + (usize)leapcnt*8 + ttisstdcnt + ttisgmtcnt;
        usize p2 = 44 + v1;
        if (p2 + 44 <= len && memcmp(d + p2, "TZif", 4) == 0) {
            const u8 *h = d + p2;
            ttisgmtcnt=be32(h+20); ttisstdcnt=be32(h+24); leapcnt=be32(h+28); timecnt=be32(h+32); typecnt=be32(h+36); charcnt=be32(h+40);
            pos = p2 + 44; hdr = 1;
        }
    }
    usize tsize = hdr ? 8 : 4;
    if (pos + (usize)timecnt * tsize > len) return 0;
    const u8 *trans = d + pos;
    const u8 *idx = trans + (usize)timecnt * tsize;
    const u8 *types = idx + timecnt;
    if ((usize)(types - d) + (usize)typecnt * 6 > len) return 0;
    int ti = 0;
    for (u32 i = 0; i < timecnt; i++) {
        i64 t;
        if (hdr) t = ((i64)be32(trans + i*8) << 32) | (i64)be32(trans + i*8 + 4);
        else t = (i32)be32(trans + i*4);
        if (t <= now) ti = idx[i]; else break;
    }
    if (typecnt == 0 || (u32)ti >= typecnt) return 0;
    i32 gmtoff = (i32)be32(types + (usize)ti * 6);
    return (int)(gmtoff / 60);
}
static void tzif_info(const u8 *d, usize len, i64 now, int *off_min, char *abbr, usize acap) {
    *off_min = 0;
    if (abbr && acap) abbr[0] = 0;
    if (len < 44 || memcmp(d, "TZif", 4) != 0) return;
    u32 ttisgmtcnt = be32(d+20), ttisstdcnt = be32(d+24), leapcnt = be32(d+28), timecnt = be32(d+32), typecnt = be32(d+36), charcnt = be32(d+40);
    usize pos = 44;
    int hdr = 0;
    if (d[4] >= '2') {
        usize v1 = (usize)timecnt*4 + timecnt + (usize)typecnt*6 + charcnt + (usize)leapcnt*8 + ttisstdcnt + ttisgmtcnt;
        usize p2 = 44 + v1;
        if (p2 + 44 <= len && memcmp(d + p2, "TZif", 4) == 0) {
            const u8 *h = d + p2;
            ttisgmtcnt = be32(h+20); ttisstdcnt = be32(h+24); leapcnt = be32(h+28); timecnt = be32(h+32); typecnt = be32(h+36); charcnt = be32(h+40);
            pos = p2 + 44; hdr = 1;
        }
    }
    usize tsize = hdr ? 8 : 4;
    if (pos + (usize)timecnt * tsize > len) return;
    const u8 *trans = d + pos;
    const u8 *idx = trans + (usize)timecnt * tsize;
    const u8 *types = idx + timecnt;
    if ((usize)(types - d) + (usize)typecnt * 6 + charcnt > len) return;
    int ti = 0;
    for (u32 i = 0; i < timecnt; i++) {
        i64 t;
        if (hdr) t = ((i64)be32(trans + i*8) << 32) | (i64)be32(trans + i*8 + 4);
        else t = (i32)be32(trans + i*4);
        if (t <= now) ti = idx[i]; else break;
    }
    if (typecnt == 0 || (u32)ti >= typecnt) return;
    i32 gmtoff = (i32)be32(types + (usize)ti * 6);
    *off_min = (int)(gmtoff / 60);
    u8 ai = types[(usize)ti * 6 + 5];
    const char *chars = (const char*)(types + (usize)typecnt * 6);
    if (abbr && acap && ai < charcnt) {
        usize k = 0;
        while (ai + k < charcnt && chars[ai + k] && k + 1 < acap) { abbr[k] = chars[ai + k]; k++; }
        abbr[k] = 0;
    }
}
static void local_tz_info(i64 now, int *off_min, char *abbr, usize acap) {
    *off_min = 0;
    if (abbr && acap) abbr[0] = 0;
    const char *tz = get_env("TZ");
    char path[512];
    if (tz && *tz) {
        if (!strcmp(tz, "UTC") || !strcmp(tz, "GMT") || !strcmp(tz, "Etc/UTC")) {
            *off_min = 0;
            if (abbr && acap) { abbr[0] = 'U'; abbr[1] = 'T'; abbr[2] = 'C'; abbr[3] = 0; }
            return;
        }
        const char *p = tz[0] == ':' ? tz + 1 : tz;
        if (p[0] == '/') { usize n = strlen(p); if (n < sizeof(path)) memcpy(path, p, n + 1); else path[0] = 0; }
        else path_join(path, sizeof(path), "/usr/share/zoneinfo", p);
    } else {
        memcpy(path, "/etc/localtime", 15);
    }
    if (!path[0]) return;
    usize len = 0;
    char *d = read_file_cstr(path, 128 * 1024, &len);
    if (!d || len < 44) return;
    tzif_info((const u8*)d, len, now, off_min, abbr, acap);
}

static void frag_trim_trailing_ws(Frag *f) {
    if (!f) return;
    for (;;) {
        while (f->nruns > 0 && f->runs[f->nruns - 1].len == 0) f->nruns--;
        if (f->nruns == 0) { f->dlen = 0; return; }
        Run *r = &f->runs[f->nruns - 1];
        usize n = r->len;
        while (n > 0) {
            char c = f->data[r->off + n - 1];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') n--;
            else break;
        }
        if (n == r->len) return;
        r->len = n;
        f->dlen = r->off + n;
        if (n == 0) continue;
        return;
    }
}
static void put2(char *buf, int *o, int v, int lim) {
    if (*o < lim - 1) buf[(*o)++] = (char)('0' + (v / 10) % 10);
    if (*o < lim - 1) buf[(*o)++] = (char)('0' + v % 10);
}
static void putnum(char *buf, int *o, int lim, i64 v, int width, char pad) {
    char b[24]; int n = 0;
    int neg = v < 0;
    if (neg) v = -v;
    if (!v) b[n++] = '0';
    while (v) { b[n++] = (char)('0' + (int)(v % 10)); v /= 10; }
    if (neg && *o < lim - 1) buf[(*o)++] = '-';
    while (n < width && *o < lim - 1) { buf[(*o)++] = pad; width--; }
    while (n && *o < lim - 1) buf[(*o)++] = b[--n];
}
static Frag *render_time(void) {
    static const char *mon_abbr[] = {"Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec"};
    static const char *mon_full[] = {"January","February","March","April","May","June","July","August","September","October","November","December"};
    static const char *day_abbr[] = {"Sun","Mon","Tue","Wed","Thu","Fri","Sat"};
    static const char *day_full[] = {"Sunday","Monday","Tuesday","Wednesday","Thursday","Friday","Saturday"};
    static const int mdays[] = {31,28,31,30,31,30,31,31,30,31,30,31};
    struct timespec ts;
    sys_clock_gettime(0, &ts);
    i64 orig_secs = ts.sec;
    const char *off = cfg_str("time", "utc_time_offset");
    int offset_min = 0;
    char tzabbr[32] = "";
    if (!off || !*off || !strcmp(off, "local")) local_tz_info(ts.sec, &offset_min, tzabbr, sizeof(tzabbr));
    else if (off && (*off == '+' || *off == '-')) {
        int sign = *off == '-' ? -1 : 1;
        i64 h = 0, m = 0;
        const char *p = off + 1;
        while (*p >= '0' && *p <= '9') { h = h * 10 + (*p - '0'); p++; }
        if (*p == ':') { p++; while (*p >= '0' && *p <= '9') { m = m * 10 + (*p - '0'); p++; } }
        offset_min = sign * (int)(h * 60 + m);
    }
    i64 secs = ts.sec + offset_min * 60;
    i64 days = secs / 86400, rem = secs % 86400;
    if (rem < 0) { rem += 86400; days--; }
    int hh = (int)(rem / 3600), mm = (int)((rem % 3600) / 60), ss = (int)(rem % 60);
    int use12 = cfg_bool("time", "use_12hr", 0);
    i64 z = days + 719468;
    i64 era = (z >= 0 ? z : z - 146096) / 146097;
    i64 doe = z - era * 146097;
    i64 yoe = (doe - doe/1460 + doe/36524 - doe/146096) / 365;
    i64 yr = yoe + era * 400;
    i64 doy = doe - (365*yoe + yoe/4 - yoe/100);
    i64 mp = (5*doy + 2) / 153;
    i64 day = doy - (153*mp + 2)/5 + 1;
    i64 mon = mp + (mp < 10 ? 3 : -9);
    yr += (mon <= 2);
    int leap = (int)((yr % 4 == 0 && (yr % 100 != 0 || yr % 400 == 0)));
    int doy_num = (int)day;
    for (int i = 0; i < (int)mon - 1; i++) doy_num += mdays[i] + (i == 1 ? leap : 0);
    int wday = (int)(((days % 7) + 7 + 4) % 7);
    const char *tf = cfg_get_any("time", "time_format", NULL);
    if (!tf || !*tf) tf = use12 ? "%I:%M %p" : "%R";
    char tbuf[256]; int o = 0; int lim = (int)sizeof(tbuf);
    int h12 = hh % 12; if (!h12) h12 = 12;
    const char *ampm = hh < 12 ? "AM" : "PM";
    for (const char *q = tf; *q && o < lim - 2; q++) {
        if (*q != '%') { tbuf[o++] = *q; continue; }
        q++;
        if (!*q) break;
        char flag = 0;
        if (*q == '-' || *q == '_' || *q == '0') { flag = *q; q++; if (!*q) break; }
        int width = flag ? 0 : 2;
        char pad = (flag == '_') ? ' ' : ((flag == '-') ? '\0' : '0');
        switch (*q) {
            case '%': tbuf[o++] = '%'; break;
            case 'H': putnum(tbuf, &o, lim, hh, width, pad ? pad : '0'); break;
            case 'k': putnum(tbuf, &o, lim, hh, 2, ' '); break;
            case 'M': putnum(tbuf, &o, lim, mm, width, pad ? pad : '0'); break;
            case 'S': putnum(tbuf, &o, lim, ss, width, pad ? pad : '0'); break;
            case 'I': putnum(tbuf, &o, lim, h12, width, pad ? pad : '0'); break;
            case 'l': putnum(tbuf, &o, lim, h12, 2, ' '); break;
            case 'p': tbuf[o++] = ampm[0]; tbuf[o++] = ampm[1]; break;
            case 'P': tbuf[o++] = ampm[0] + 32; tbuf[o++] = ampm[1] + 32; break;
            case 'R': put2(tbuf, &o, hh, lim); tbuf[o++] = ':'; put2(tbuf, &o, mm, lim); break;
            case 'T': case 'X': put2(tbuf, &o, hh, lim); tbuf[o++] = ':'; put2(tbuf, &o, mm, lim); tbuf[o++] = ':'; put2(tbuf, &o, ss, lim); break;
            case 'r': put2(tbuf, &o, h12, lim); tbuf[o++] = ':'; put2(tbuf, &o, mm, lim); tbuf[o++] = ':'; put2(tbuf, &o, ss, lim); tbuf[o++] = ' '; tbuf[o++] = ampm[0]; tbuf[o++] = ampm[1]; break;
            case 'Y': putnum(tbuf, &o, lim, yr, flag ? 0 : 4, pad == '_' ? ' ' : '0'); break;
            case 'y': putnum(tbuf, &o, lim, ((yr % 100) + 100) % 100, 2, pad ? pad : '0'); break;
            case 'C': putnum(tbuf, &o, lim, yr / 100, flag ? 0 : 2, pad ? pad : '0'); break;
            case 'm': putnum(tbuf, &o, lim, mon, width, pad ? pad : '0'); break;
            case 'd': putnum(tbuf, &o, lim, day, width, pad ? pad : '0'); break;
            case 'e': putnum(tbuf, &o, lim, day, 2, ' '); break;
            case 'j': putnum(tbuf, &o, lim, doy_num, 3, pad == '_' ? ' ' : '0'); break;
            case 'F': putnum(tbuf, &o, lim, yr, 4, '0'); tbuf[o++] = '-'; put2(tbuf, &o, (int)mon, lim); tbuf[o++] = '-'; put2(tbuf, &o, (int)day, lim); break;
            case 'D': case 'x': put2(tbuf, &o, (int)mon, lim); tbuf[o++] = '/'; put2(tbuf, &o, (int)day, lim); tbuf[o++] = '/'; putnum(tbuf, &o, lim, ((yr % 100) + 100) % 100, 2, '0'); break;
            case 'b': case 'h': { const char *nm = mon_abbr[(mon - 1) % 12]; while (*nm && o < lim - 1) tbuf[o++] = *nm++; break; }
            case 'B': { const char *nm = mon_full[(mon - 1) % 12]; while (*nm && o < lim - 1) tbuf[o++] = *nm++; break; }
            case 'a': { const char *nm = day_abbr[wday % 7]; while (*nm && o < lim - 1) tbuf[o++] = *nm++; break; }
            case 'A': { const char *nm = day_full[wday % 7]; while (*nm && o < lim - 1) tbuf[o++] = *nm++; break; }
            case 'w': tbuf[o++] = (char)('0' + wday); break;
            case 'u': tbuf[o++] = (char)('0' + (wday == 0 ? 7 : wday)); break;
            case 'z': {
                int om = offset_min;
                tbuf[o++] = om >= 0 ? '+' : '-';
                if (om < 0) om = -om;
                put2(tbuf, &o, om / 60, lim);
                put2(tbuf, &o, om % 60, lim);
                break;
            }
            case 'Z': { const char *nm = tzabbr; while (*nm && o < lim - 1) tbuf[o++] = *nm++; break; }
            case 's': putnum(tbuf, &o, lim, orig_secs, 0, ' '); break;
            case 'n': tbuf[o++] = '\n'; break;
            case 't': tbuf[o++] = '\t'; break;
            default: tbuf[o++] = *q; break;
        }
    }
    tbuf[o] = 0;
    const char *range = cfg_str("time", "time_range");
    if (range && *range && strcmp(range, "-")) {
        int r1 = -1, r2 = -1;
        const char *dash = strchr(range, '-');
        if (dash) {
            int a = 0, b = 0;
            const char *p = range; while (p < dash && *p >= '0' && *p <= '9') { a = a * 10 + (*p - '0'); p++; }
            if (p < dash && *p == ':') { p++; int m = 0; while (p < dash && *p >= '0' && *p <= '9') { m = m * 10 + (*p - '0'); p++; } a = a * 60 + m; }
            p = dash + 1; while (*p && *p >= '0' && *p <= '9') { b = b * 10 + (*p - '0'); p++; }
            if (*p == ':') { p++; int m = 0; while (*p >= '0' && *p <= '9') { m = m * 10 + (*p - '0'); p++; } b = b * 60 + m; }
            r1 = a; r2 = b;
        }
        int nowm = hh * 60 + mm;
        if (r1 >= 0 && r2 >= 0) {
            int inside = (r1 <= r2) ? (nowm >= r1 && nowm <= r2) : (nowm >= r1 || nowm <= r2);
            if (!inside) return NULL;
        }
    }
    VarVal vars[8]; int nv = 0;
    vadd(vars, &nv, "time", tbuf);
    vadd(vars, &nv, "style", cfg_str("time", "style"));
    Frag *f = frag_new();
    const char *ufmt = NULL;
    if (cfg_user_count() > 0) {
        for (int i = cfg_user_count() - 1; i >= 0; i--) {
            CfgEntry *e = cfg_user_entry(i);
            if (!strcmp(e->section, "time") && !strcmp(e->key, "format")) { ufmt = e->val; break; }
        }
    }
    module_format_to_frag(f, ufmt ? ufmt : "[$time]($style)", vars, nv, NULL);
    frag_trim_trailing_ws(f);
    return f;
}

/* ---------- memory / battery / container / netns / environment modules ---------- */
static i64 read_meminfo_kb(const char *key) {
    usize len = 0;
    char *txt = read_file_cstr("/proc/meminfo", 32768, &len);
    if (!txt) return -1;
    const char *p = strstr(txt, key);
    if (!p) return -1;
    p += strlen(key);
    while (*p == ' ' || *p == ':' || *p == '\t') p++;
    i64 v = 0; while (*p >= '0' && *p <= '9') { v = v * 10 + (*p - '0'); p++; }
    return v;
}
static void format_bytes_kb(i64 kb, int binary, int use_units, char *out, usize cap) {
    (void)binary; (void)use_units; (void)kb; (void)out; (void)cap;
    /* starship memory_usage format uses e.g. "1.2 GiB"? implemented simple */
    i64 v = kb * 1024;
    const char *units = "B";
    double dv = (double)v;
    if (dv >= 1024) { dv /= 1024; units = "KiB"; }
    if (dv >= 1024) { dv /= 1024; units = "MiB"; }
    if (dv >= 1024) { dv /= 1024; units = "GiB"; }
    int iv = (int)(dv + 0.5);
    int o = 0;
    char b[24]; int bi = 0; int whole = iv;
    if (!whole) b[bi++] = '0';
    while (whole) { b[bi++] = (char)('0' + whole % 10); whole /= 10; }
    while (bi && o + 1 < (int)cap) out[o++] = b[--bi];
    out[o++] = ' ';
    for (const char *p = units; *p && o + 1 < (int)cap; p++) out[o++] = *p;
    out[o] = 0;
}
static Frag *render_memory_usage(void) {
    i64 total = read_meminfo_kb("MemTotal:");
    i64 avail = read_meminfo_kb("MemAvailable:");
    if (total <= 0 || avail < 0) return NULL;
    i64 used = total - avail;
    int pct = (int)((used * 100) / total);
    i64 threshold = cfg_int("memory_usage", "threshold", 75);
    if (pct < threshold) return NULL;
    char ram[64], swap[64] = "";
    char u[32], t[32];
    format_bytes_kb(used, 0, 1, u, sizeof(u));
    format_bytes_kb(total, 0, 1, t, sizeof(t));
    { int o=0; for (const char *p=u; *p; p++) if (*p!=' ') ram[o++]=*p; ram[o++]='/'; for (const char *p=t; *p; p++) if (*p!=' ') ram[o++]=*p; ram[o]=0; }
    i64 st = read_meminfo_kb("SwapTotal:"), sf = read_meminfo_kb("SwapFree:");
    if (st > 0 && sf >= 0) {
        char su[32], stt[32];
        format_bytes_kb(st - sf, 0, 1, su, sizeof(su));
        format_bytes_kb(st, 0, 1, stt, sizeof(stt));
        int o=0; for (const char *p=su; *p; p++) if (*p!=' ') swap[o++]=*p; swap[o++]='/'; for (const char *p=stt; *p; p++) if (*p!=' ') swap[o++]=*p; swap[o]=0;
    }
    char ramp[16], swapp[16];
    { int o=0; int v=pct; char b[8]; int bi=0; if(!v)b[bi++]='0'; while(v){b[bi++]=(char)('0'+v%10);v/=10;} while(bi)ramp[o++]=b[--bi]; ramp[o++]='%'; ramp[o]=0; }
    int spct = (st > 0 && sf >= 0) ? (int)(((st - sf) * 100) / st) : 0;
    { int o=0; int v=spct; char b[8]; int bi=0; if(!v)b[bi++]='0'; while(v){b[bi++]=(char)('0'+v%10);v/=10;} while(bi)swapp[o++]=b[--bi]; swapp[o++]='%'; swapp[o]=0; }
    VarVal vars[12]; int nv = 0;
    vadd(vars, &nv, "symbol", cfg_str("memory_usage", "symbol"));
    vadd(vars, &nv, "style", cfg_str("memory_usage", "style"));
    vadd(vars, &nv, "ram", ram);
    vadd(vars, &nv, "swap", swap);
    vadd(vars, &nv, "ram_pct", ramp);
    vadd(vars, &nv, "swap_pct", swapp);
    Frag *f = frag_new();

    render_mod_fmt(f, "memory_usage", vars, nv); return f;
}

/* ---------- battery / container / netns / localip / sudo / docker ---------- */
static Frag *render_battery(void) {
    i64 now = now_ms();
    char cbuf[128];
    int found = 0, pct = 0;
    char status[32] = "";
    int have = 0;
    if (cache_get("battery-v1", cbuf, sizeof(cbuf))) {
        const char *p = cbuf;
        i64 ts = 0; while (*p >= '0' && *p <= '9') { ts = ts * 10 + (*p - '0'); p++; }
        if (*p == '|' && now - ts >= 0 && now - ts < 5000) {
            p++;
            pct = 0; while (*p >= '0' && *p <= '9') { pct = pct * 10 + (*p - '0'); p++; }
            if (*p == '|') {
                p++;
                usize sl = strlen(p); if (sl >= sizeof(status)) sl = sizeof(status) - 1;
                memcpy(status, p, sl); status[sl] = 0;
                if (pct >= 0) { have = 1; found = 1; } else return NULL;
            }
        }
    }
    if (!have) {
        i64 fd = sys_openat(AT_FDCWD, "/sys/class/power_supply", O_RDONLY | O_DIRECTORY | O_CLOEXEC, 0);
        if (fd < 0) { cache_put("battery-v1", "-1|0|"); return NULL; }
        i64 cap_sum = 0; int cap_n = 0;
        char buf[4096];
        for (;;) {
            i64 r = sys_getdents64((int)fd, buf, sizeof(buf));
            if (r <= 0) break;
            usize pos = 0;
            while (pos < (usize)r) {
                struct linux_dirent64 *d = (struct linux_dirent64*)(buf + pos);
                pos += d->reclen;
                if (!d->reclen) break;
                if (strncmp(d->name, "BAT", 3) != 0) continue;
                char p[512];
                int pn = 0; const char *pre = "/sys/class/power_supply/";
                for (const char *x = pre; *x; x++) p[pn++] = *x;
                for (const char *x = d->name; *x; x++) p[pn++] = *x;
                p[pn] = 0;
                char f1[600]; path_join(f1, sizeof(f1), p, "capacity");
                char *c = read_file_cstr(f1, 32, NULL);
                i64 v; if (c && parse_int(c, &v)) { cap_sum += v; cap_n++; found = 1; }
                path_join(f1, sizeof(f1), p, "status");
                char *s = read_file_cstr(f1, 32, NULL);
                if (s) {
                    while (*s && (*s == ' ' || *s == '\n')) s++;
                    usize sl = strlen(s); while (sl && (s[sl-1] == '\n' || s[sl-1] == '\r')) sl--;
                    if (sl < sizeof(status)) { memcpy(status, s, sl); status[sl] = 0; }
                }
            }
        }
        sys_close((int)fd);
        if (!found || cap_n == 0) { cache_put("battery-v1", "-1|0|"); return NULL; }
        pct = (int)(cap_sum / cap_n);
        char wb[128]; int wn = 0;
        char nb[24]; int ni = 0; i64 tv = now; if (!tv) nb[ni++] = '0';
        while (tv) { nb[ni++] = (char)('0' + tv % 10); tv /= 10; }
        while (ni) wb[wn++] = nb[--ni];
        wb[wn++] = '|';
        ni = 0; int pv = pct; if (!pv) nb[ni++] = '0';
        while (pv) { nb[ni++] = (char)('0' + pv % 10); pv /= 10; }
        while (ni) wb[wn++] = nb[--ni];
        wb[wn++] = '|';
        for (const char *q = status; *q && wn < 120; q++) wb[wn++] = *q;
        wb[wn] = 0;
        cache_put("battery-v1", wb);
    }
    const char *style = NULL;
    for (int ri = 0; ri < 16; ri++) {
        char sec[64]; int sn = 0;
        for (const char *q = "battery.display."; *q; q++) sec[sn++] = *q;
        char nb[8]; int ni = 0; int tv = ri;
        if (!tv) nb[ni++] = '0';
        while (tv) { nb[ni++] = (char)('0' + tv % 10); tv /= 10; }
        while (ni) sec[sn++] = nb[--ni]; sec[sn] = 0;
        const char *ts = cfg_get_any(sec, "threshold", NULL);
        if (!ts) break;
        i64 th; if (!parse_int(ts, &th)) break;
        int hidden = cfg_bool(sec, "hidden", 0);
        if (!hidden && pct <= (int)th) { style = cfg_str(sec, "style"); break; }
    }
    if (!style) return NULL;
    const char *sym;
    if (pct >= 100) sym = cfg_str("battery", "full_symbol");
    else if (!strcmp(status, "Charging")) sym = cfg_str("battery", "charging_symbol");
    else if (!strcmp(status, "Not charging") || !strcmp(status, "Full")) sym = cfg_str("battery", "full_symbol");
    else if (!strcmp(status, "Unknown")) sym = cfg_str("battery", "unknown_symbol");
    else sym = cfg_str("battery", "discharging_symbol");
    char pcts[8]; int o = 0;
    if (pct >= 100) { pcts[o++] = '1'; pcts[o++] = '0'; pcts[o++] = '0'; }
    else { if (pct >= 10) pcts[o++] = (char)('0' + pct / 10); pcts[o++] = (char)('0' + pct % 10); }
    pcts[o++] = '%'; pcts[o] = 0;
    VarVal vars[12]; int nv = 0;
    vadd(vars, &nv, "symbol", sym);
    vadd(vars, &nv, "percentage", pcts);
    vadd(vars, &nv, "style", style);
    vadd(vars, &nv, "state", status);
    Frag *f = frag_new(); render_mod_fmt(f, "battery", vars, nv); return f;
}
static Frag *render_container(void) {
    const char *name = NULL;
    if (file_exists("/run/.containerenv")) name = "podman";
    else if (file_exists("/.dockerenv")) name = "docker";
    if (!name) return NULL;
    VarVal vars[8]; int nv = 0;
    vadd(vars, &nv, "name", name);
    vadd(vars, &nv, "symbol", cfg_str("container", "symbol"));
    vadd(vars, &nv, "style", cfg_str("container", "style"));
    Frag *f = frag_new(); render_mod_fmt(f, "container", vars, nv); return f;
}
static Frag *render_netns(void) {
    struct kstat sa, sb;
    if (sys_kstat("/proc/self/ns/net", &sa) != 0) return NULL;
    if (sys_kstat("/proc/1/ns/net", &sb) != 0) return NULL;
    if (sa.st_ino == sb.st_ino) return NULL;
    char a[128];
    i64 al = sys_readlink("/proc/self/ns/net", a, sizeof(a) - 1);
    if (al <= 0) return NULL;
    a[al] = 0;
    VarVal vars[8]; int nv = 0;
    const char *name = get_env("STARSHIP_NETNS_NAME");
    if (!name || !*name) name = a;
    vadd(vars, &nv, "name", name);
    vadd(vars, &nv, "symbol", cfg_str("netns", "symbol"));
    vadd(vars, &nv, "style", cfg_str("netns", "style"));
    Frag *f = frag_new(); render_mod_fmt(f, "netns", vars, nv); return f;
}
static Frag *render_localip(void) {
    int ssh_only = cfg_bool("localip", "ssh_only", 1);
    const char *ssh = get_env("SSH_CONNECTION"); if (!ssh || !*ssh) ssh = get_env("SSH_CLIENT"); if (!ssh || !*ssh) ssh = get_env("SSH_TTY");
    if (ssh_only && !(ssh && *ssh)) return NULL;
    usize len = 0;
    char *txt = read_file_cstr("/proc/net/fib_trie", 256 * 1024, &len);
    if (!txt) return NULL;
    char ip[32] = "";
    const char *p = txt;
    while (*p) {
        const char *nl = strchr(p, '\n');
        usize ll = nl ? (usize)(nl - p) : strlen(p);
        usize s0 = 0;
        while (s0 < ll && (p[s0] == ' ' || p[s0] == '\t')) s0++;
        if (ll - s0 > 4 && !strncmp(p + s0, "|-- ", 4)) {
            char cand[32]; usize cl = ll - s0 - 4;
            if (cl < sizeof(cand)) {
                memcpy(cand, p + s0 + 4, cl); cand[cl] = 0;
                const char *rest = nl ? nl + 1 : p + ll;
                const char *nl2 = strchr(rest, '\n');
                usize rl = nl2 ? (usize)(nl2 - rest) : strlen(rest);
                usize r0 = 0; while (r0 < rl && (rest[r0] == ' ' || rest[r0] == '\t')) r0++;
                const char *rtrim = rest + r0;
                if (rl - r0 >= 8 && !strncmp(rtrim, "/32 host", 8)) {
                    if (strncmp(cand, "127.", 4) != 0) { memcpy(ip, cand, cl + 1); break; }
                }
            }
        }
        if (!nl) break;
        p = nl + 1;
    }
    if (!ip[0]) return NULL;
    VarVal vars[8]; int nv = 0;
    vadd(vars, &nv, "localipv4", ip);
    vadd(vars, &nv, "style", cfg_str("localip", "style"));
    Frag *f = frag_new(); render_mod_fmt(f, "localip", vars, nv); return f;
}
static Frag *render_sudo(void) {
    const char *user = get_env("SUDO_USER");
    if (!user || !*user) user = get_env("DOAS_USER");
    int legacy = cfg_bool("sudo", "use_legacy_check", 0);
    if (!legacy) {
        char sudo_path[512];
        if (!find_in_path("sudo", sudo_path, sizeof(sudo_path))) return NULL;
        CmdResult res;
        char *argv[4]; argv[0] = sudo_path; argv[1] = (char*)"-n"; argv[2] = (char*)"true"; argv[3] = NULL;
        if (spawn_capture(argv, 500, &res) != 0 || res.exit_code != 0) return NULL;
        if (!user || !*user) user = "root";
    } else { if (!user || !*user) return NULL; }
    VarVal vars[8]; int nv = 0;
    vadd(vars, &nv, "symbol", cfg_str("sudo", "symbol"));
    vadd(vars, &nv, "user", user);
    vadd(vars, &nv, "style", cfg_str("sudo", "style"));
    Frag *f = frag_new(); render_mod_fmt(f, "sudo", vars, nv); return f;
}
static int json_get_string_after(const char *txt, const char *needle, char *out, usize cap);
static Frag *render_docker_context(void) {
    if (cfg_bool("docker_context", "only_with_files", 1)) {
        if (!detect_any_lists("docker_context")) return NULL;
    }
    char ctx[512] = "";
    const char *envnames[3] = { "DOCKER_MACHINE_NAME", "DOCKER_HOST", "DOCKER_CONTEXT" };
    const char *found = NULL;
    for (int i = 0; i < 3; i++) {
        const char *v = get_env(envnames[i]);
        if (v && *v) { found = v; break; }
    }
    if (found) {
        usize l = strlen(found); if (l >= sizeof(ctx)) l = sizeof(ctx) - 1;
        memcpy(ctx, found, l); ctx[l] = 0;
    } else {
        char cdir[1024];
        const char *dc = get_env("DOCKER_CONFIG");
        if (dc && *dc) { usize l = strlen(dc); if (l >= sizeof(cdir)) l = sizeof(cdir) - 1; memcpy(cdir, dc, l); cdir[l] = 0; }
        else path_join(cdir, sizeof(cdir), home_dir(), ".docker");
        char cp[1400];
        path_join(cp, sizeof(cp), cdir, "config.json");
        usize l = 0;
        char *txt = read_file_cstr(cp, 256 * 1024, &l);
        if (!txt) return NULL;
        if (!json_get_string_after(txt, "\"currentContext\"", ctx, sizeof(ctx))) return NULL;
        if (!ctx[0]) return NULL;
    }
    if (!strcmp(ctx, "default") || !strcmp(ctx, "desktop-linux") || !strncmp(ctx, "unix://", 7)) return NULL;
    VarVal vars[8]; int nv = 0;
    vadd(vars, &nv, "context", ctx);
    vadd(vars, &nv, "symbol", cfg_str("docker_context", "symbol"));
    vadd(vars, &nv, "style", cfg_str("docker_context", "style"));
    Frag *f = frag_new(); render_mod_fmt(f, "docker_context", vars, nv); return f;
}
static void truncate_components(const char *in, i64 n, char *out, usize cap) {
    if (!in) { out[0] = 0; return; }
    usize il = strlen(in);
    if (n <= 0) { usize l = il < cap - 1 ? il : cap - 1; memcpy(out, in, l); out[l] = 0; return; }
    int total = 0;
    const char *p = in;
    while (*p) {
        while (*p == '/') p++;
        if (!*p) break;
        while (*p && *p != '/') p++;
        total++;
    }
    if (total <= (int)n) { usize l = il < cap - 1 ? il : cap - 1; memcpy(out, in, l); out[l] = 0; return; }
    int skip = total - (int)n;
    p = in;
    while (skip > 0 && *p) {
        while (*p == '/') p++;
        while (*p && *p != '/') p++;
        skip--;
    }
    while (*p == '/') p++;
    usize l = strlen(p); if (l >= cap) l = cap - 1;
    memcpy(out, p, l); out[l] = 0;
}
static Frag *render_conda(void) {
    const char *denv = cfg_list("conda", "detect_env_vars");
    if (denv && *denv && !detect_env_list_ok(denv)) return NULL;
    const char *env = get_env("CONDA_DEFAULT_ENV");
    const char *prefix = get_env("CONDA_PREFIX");
    if (!env || !*env) {
        if (!prefix || !*prefix) return NULL;
        env = path_basename(prefix);
    }
    if (cfg_bool("conda", "ignore_base", 1) && !strcmp(env, "base")) return NULL;
    char envbuf[512];
    truncate_components(env, cfg_int("conda", "truncation_length", 1), envbuf, sizeof(envbuf));
    VarVal vars[8]; int nv = 0;
    vadd(vars, &nv, "environment", envbuf);
    vadd(vars, &nv, "symbol", cfg_str("conda", "symbol"));
    vadd(vars, &nv, "style", cfg_str("conda", "style"));
    Frag *f = frag_new(); render_mod_fmt(f, "conda", vars, nv); return f;
}
static Frag *render_spack(void) {
    const char *env = get_env("SPACK_ENV");
    if (!env || !*env) return NULL;
    char buf[512];
    truncate_components(env, cfg_int("spack", "truncation_length", 1), buf, sizeof(buf));
    VarVal vars[8]; int nv = 0;
    vadd(vars, &nv, "environment", buf);
    vadd(vars, &nv, "symbol", cfg_str("spack", "symbol"));
    vadd(vars, &nv, "style", cfg_str("spack", "style"));
    Frag *f = frag_new(); render_mod_fmt(f, "spack", vars, nv); return f;
}
static int path_has_nix_store(void) {
    const char *p = get_env("PATH");
    if (!p) return 0;
    while (*p) {
        const char *e = strchr(p, ':');
        usize l = e ? (usize)(e - p) : strlen(p);
        if (l >= 10 && !strncmp(p, "/nix/store", 10) && (l == 10 || p[10] == '/')) return 1;
        if (!e) break;
        p = e + 1;
    }
    return 0;
}
static Frag *render_nix_shell(void) {
    const char *in = get_env("IN_NIX_SHELL");
    const char *state_msg = NULL;
    if (in && !strcmp(in, "pure")) state_msg = cfg_str("nix_shell", "pure_msg");
    else if (in && !strcmp(in, "impure")) state_msg = cfg_str("nix_shell", "impure_msg");
    else if (in && *in) return NULL;
    else if (cfg_bool("nix_shell", "heuristic", 0) && path_has_nix_store()) state_msg = cfg_str("nix_shell", "unknown_msg");
    else return NULL;
    if (!state_msg) state_msg = "";
    const char *name = get_env("name");
    const char *level = get_env("NIX_SHELL_LEVEL");
    const char *style = cfg_str("nix_shell", "style");
    VarVal sv[4]; int sn = 0;
    vadd(sv, &sn, "name", name ? name : "");
    vadd(sv, &sn, "level", level ? level : "");
    vadd(sv, &sn, "style", style);
    Frag *statef = frag_new();
    module_format_to_frag(statef, state_msg, sv, sn, NULL);
    VarVal vars[10]; int nv = 0;
    vadd(vars, &nv, "symbol", cfg_str("nix_shell", "symbol"));
    vaddf(vars, &nv, "state", statef);
    vadd(vars, &nv, "name", name ? name : "");
    vadd(vars, &nv, "level", level ? level : "");
    vadd(vars, &nv, "style", style);
    Frag *f = frag_new(); render_mod_fmt(f, "nix_shell", vars, nv); return f;
}
static Frag *render_env_simple(const char *mod, const char *env_name, const char *var_name) {
    const char *v = get_env(env_name);
    if (!v || !*v) return NULL;
    VarVal vars[8]; int nv = 0;
    vadd(vars, &nv, var_name, v);
    vadd(vars, &nv, "symbol", cfg_str(mod, "symbol"));
    vadd(vars, &nv, "style", cfg_str(mod, "style"));
    vadd(vars, &nv, "environment", v);
    vadd(vars, &nv, "name", v);
    Frag *f = frag_new(); render_mod_fmt(f, mod, vars, nv); return f;
}

/* ---------- git ---------- */
static void dec_i64(char *out, i64 v) {
    char b[24]; int n = 0;
    int neg = v < 0;
    if (neg) v = -v;
    if (v == 0) b[n++] = '0';
    while (v > 0) { b[n++] = (char)('0' + (int)(v % 10)); v /= 10; }
    int o = 0;
    if (neg) out[o++] = '-';
    while (n) out[o++] = b[--n];
    out[o] = 0;
}
static int list_contains(const char *list, const char *name) {
    if (!list || !*list || !name || !*name) return 0;
    const char *p = list;
    usize nl = strlen(name);
    while (*p) {
        const char *e = strchr(p, '\n');
        usize ll = e ? (usize)(e - p) : strlen(p);
        if (ll == nl && !memcmp(p, name, nl)) return 1;
        if (!e) break;
        p = e + 1;
    }
    return 0;
}
static void branch_truncate(const char *s, i64 tl, const char *sym, char *out, usize cap) {
    if (!s) { out[0] = 0; return; }
    usize sl = strlen(s);
    if (tl <= 0) {
        if (sl >= cap) sl = cap - 1;
        memcpy(out, s, sl); out[sl] = 0; return;
    }
    usize count = 0, pos = 0;
    while (pos < sl) {
        u8 c = (u8)s[pos];
        usize step = 1;
        if (c >= 0xF0) step = 4; else if (c >= 0xE0) step = 3; else if (c >= 0xC0) step = 2;
        if (pos + step > sl) step = sl - pos;
        pos += step; count++;
    }
    if (count <= (usize)tl) {
        if (sl >= cap) sl = cap - 1;
        memcpy(out, s, sl); out[sl] = 0; return;
    }
    pos = 0; usize kept = 0;
    while (pos < sl && kept < (usize)tl) {
        u8 c = (u8)s[pos];
        usize step = 1;
        if (c >= 0xF0) step = 4; else if (c >= 0xE0) step = 3; else if (c >= 0xC0) step = 2;
        if (pos + step > sl) step = sl - pos;
        pos += step; kept++;
    }
    usize symlen = 0;
    if (sym && *sym) {
        u8 c = (u8)sym[0];
        symlen = 1;
        if (c >= 0xF0) symlen = 4; else if (c >= 0xE0) symlen = 3; else if (c >= 0xC0) symlen = 2;
        usize ssl = strlen(sym);
        if (symlen > ssl) symlen = ssl;
    }
    int o = 0;
    if (pos > cap - 1) pos = cap - 1;
    memcpy(out, s, pos); o = (int)pos;
    for (usize i = 0; i < symlen && (usize)o + 1 < cap; i++) out[o++] = sym[i];
    out[o] = 0;
}
static Frag *git_fmt_symbol(const char *sym, int have_count, int count, int have_ab, int ahead, int behind) {
    if (have_count && count <= 0) return NULL;
    if (!sym || !*sym) return NULL;
    VarVal vv[4]; int n = 0;
    char cb[24], ab[24], bb[24];
    if (have_count) { dec_i64(cb, count); vadd(vv, &n, "count", cb); }
    if (have_ab) {
        dec_i64(ab, ahead); dec_i64(bb, behind);
        vadd(vv, &n, "ahead_count", ab);
        vadd(vv, &n, "behind_count", bb);
    }
    Frag *f = frag_new();
    module_format_to_frag(f, sym, vv, n, NULL);
    return f;
}
static Frag *git_status_symbol(const char *key, int count) {
    if (count <= 0) return NULL;
    return git_fmt_symbol(cfg_str("git_status", key), 1, count, 0, 0, 0);
}

static Frag *render_git_module(const char *mod) {
    GitInfo *g = git_info(g_cwd);
    if (!g->is_repo) return NULL;
    VarVal vars[40]; int nv = 0;
    vadd(vars, &nv, "style", cfg_str(mod, "style"));
    if (!strcmp(mod, "git_branch")) {
        if (g->is_bare && cfg_bool("git_branch", "ignore_bare_repo", 0)) return NULL;
        if (!g->branch[0]) return NULL;
        if (cfg_bool("git_branch", "only_attached", 0) && g->is_detached) return NULL;
        if (list_contains(cfg_list("git_branch", "ignore_branches"), g->branch)) return NULL;
        i64 tl = cfg_int("git_branch", "truncation_length", 9223372036854775807LL);
        const char *ts = cfg_str("git_branch", "truncation_symbol");
        char brbuf[256], rbbuf[256], rnbuf[128];
        branch_truncate(g->branch, tl, ts, brbuf, sizeof(brbuf));
        branch_truncate(g->remote_branch, tl, ts, rbbuf, sizeof(rbbuf));
        branch_truncate(g->remote_name, tl, ts, rnbuf, sizeof(rnbuf));
        int show_remote = cfg_bool("git_branch", "always_show_remote", 0) ||
            (rbbuf[0] && strcmp(brbuf, rbbuf) != 0);
        int ignore_remote = list_contains(cfg_list("git_branch", "ignore_remotes"), g->remote_name);
        vadd(vars, &nv, "branch", brbuf);
        vadd(vars, &nv, "remote_branch", (show_remote && rbbuf[0]) ? rbbuf : "");
        vadd(vars, &nv, "remote_name", (show_remote && !ignore_remote && rnbuf[0]) ? rnbuf : "");
        vadd(vars, &nv, "symbol", cfg_str("git_branch", "symbol"));
        Frag *f = frag_new(); render_mod_fmt(f, mod, vars, nv); return f;
    }
    if (!strcmp(mod, "git_status")) {
        if (g->is_bare) return NULL;
        Frag *s_conf = git_status_symbol("conflicted", g->conflicted);
        Frag *s_stash = git_status_symbol("stashed", g->stashed);
        Frag *s_del = git_status_symbol("deleted", g->deleted);
        Frag *s_ren = git_status_symbol("renamed", g->renamed);
        Frag *s_mod = git_status_symbol("modified", g->modified);
        Frag *s_staged = git_status_symbol("staged", g->staged);
        Frag *s_type = git_status_symbol("typechanged", g->typechanged);
        Frag *s_unt = git_status_symbol("untracked", g->untracked);
        Frag *s_wa = git_status_symbol("worktree_added", g->worktree_added);
        Frag *s_wd = git_status_symbol("worktree_deleted", g->worktree_deleted);
        Frag *s_wm = git_status_symbol("worktree_modified", g->worktree_modified);
        Frag *s_wt = git_status_symbol("worktree_typechanged", g->worktree_typechanged);
        Frag *s_ia = git_status_symbol("index_added", g->index_added);
        Frag *s_id = git_status_symbol("index_deleted", g->index_deleted);
        Frag *s_im = git_status_symbol("index_modified", g->index_modified);
        Frag *s_it = git_status_symbol("index_typechanged", g->index_typechanged);
        vaddf(vars, &nv, "conflicted", s_conf);
        vaddf(vars, &nv, "stashed", s_stash);
        vaddf(vars, &nv, "deleted", s_del);
        vaddf(vars, &nv, "renamed", s_ren);
        vaddf(vars, &nv, "modified", s_mod);
        vaddf(vars, &nv, "staged", s_staged);
        vaddf(vars, &nv, "typechanged", s_type);
        vaddf(vars, &nv, "untracked", s_unt);
        vaddf(vars, &nv, "worktree_added", s_wa);
        vaddf(vars, &nv, "worktree_deleted", s_wd);
        vaddf(vars, &nv, "worktree_modified", s_wm);
        vaddf(vars, &nv, "worktree_typechanged", s_wt);
        vaddf(vars, &nv, "index_added", s_ia);
        vaddf(vars, &nv, "index_deleted", s_id);
        vaddf(vars, &nv, "index_modified", s_im);
        vaddf(vars, &nv, "index_typechanged", s_it);
        Frag *all = frag_new();
        Frag *order[8] = { s_conf, s_stash, s_del, s_ren, s_mod, s_type, s_staged, s_unt };
        for (int i = 0; i < 8; i++) if (order[i]) frag_append_frag(all, order[i]);
        vaddf(vars, &nv, "all_status", all);
        Frag *abf = NULL;
        if (g->has_upstream) {
            if (g->ahead > 0 && g->behind > 0)
                abf = git_fmt_symbol(cfg_str("git_status", "diverged"), 0, 0, 1, g->ahead, g->behind);
            else if (g->ahead > 0)
                abf = git_fmt_symbol(cfg_str("git_status", "ahead"), 1, g->ahead, 0, 0, 0);
            else if (g->behind > 0)
                abf = git_fmt_symbol(cfg_str("git_status", "behind"), 1, g->behind, 0, 0, 0);
            else
                abf = git_fmt_symbol(cfg_str("git_status", "up_to_date"), 0, 0, 0, 0, 0);
        }
        vaddf(vars, &nv, "ahead_behind", abf);
        Frag *f = frag_new(); render_mod_fmt(f, mod, vars, nv); return f;
    }
    if (!strcmp(mod, "git_commit")) {
        if (cfg_bool("git_commit", "only_detached", 1) && !g->is_detached) return NULL;
        if (!g->commit[0]) return NULL;
        i64 hl = cfg_int("git_commit", "commit_hash_length", 7);
        char hash[64]; usize cl = strlen(g->commit);
        if (hl > 0 && (usize)hl < cl) cl = (usize)hl;
        if (cl > 60) cl = 60;
        memcpy(hash, g->commit, cl); hash[cl] = 0;
        vadd(vars, &nv, "hash", hash);
        char tagbuf[128] = "";
        if (!cfg_bool("git_commit", "tag_disabled", 1) && g->tag[0]) {
            const char *tsym = cfg_str("git_commit", "tag_symbol");
            if (!tsym) tsym = "";
            int o = 0;
            usize tl2 = strlen(tsym);
            if (tl2 > 90) tl2 = 90;
            memcpy(tagbuf, tsym, tl2); o = (int)tl2;
            usize gl = strlen(g->tag);
            if ((usize)o + gl >= sizeof(tagbuf)) gl = sizeof(tagbuf) - (usize)o - 1;
            memcpy(tagbuf + o, g->tag, gl); tagbuf[o + (int)gl] = 0;
        }
        vadd(vars, &nv, "tag", tagbuf);
        Frag *f = frag_new(); render_mod_fmt(f, mod, vars, nv); return f;
    }
    if (!strcmp(mod, "git_state")) {
        if (!g->state[0]) return NULL;
        vadd(vars, &nv, "state", g->state);
        char cur[16] = "", tot[16] = "";
        if (g->prog_cur) { int o = 0, v = g->prog_cur; char b[16]; int bi = 0; while (v) { b[bi++] = (char)('0' + v % 10); v /= 10; } while (bi) cur[o++] = b[--bi]; cur[o] = 0; }
        if (g->prog_tot) { int o = 0, v = g->prog_tot; char b[16]; int bi = 0; while (v) { b[bi++] = (char)('0' + v % 10); v /= 10; } while (bi) tot[o++] = b[--bi]; tot[o] = 0; }
        vadd(vars, &nv, "progress_current", cur);
        vadd(vars, &nv, "progress_total", tot);
        Frag *f = frag_new(); render_mod_fmt(f, mod, vars, nv); return f;
    }
    return NULL;
}

/* ---------- custom / env_var ---------- */
static void collect_add(const char *sec, const char *prefix, char names[][128], int *count, int maxn) {
    usize pl = strlen(prefix);
    if (strncmp(sec, prefix, pl) || !sec[pl]) return;
    const char *sub = sec + pl;
    char nm[128]; usize nl = 0;
    while (sub[nl] && sub[nl] != '.' && nl < 127) { nm[nl] = sub[nl]; nl++; }
    nm[nl] = 0;
    for (int k = 0; k < *count; k++) if (!strcmp(names[k], nm)) return;
    if (*count < maxn) { memcpy(names[*count], nm, nl + 1); (*count)++; }
}
static void collect_sections(const char *prefix, char names[][128], int *count, int maxn) {
    for (int i = 0; i < cfg_section_count(); i++) collect_add(cfg_section_name(i), prefix, names, count, maxn);
    for (int i = 0; i < cfg_user_count(); i++) {
        CfgEntry *e = cfg_user_entry(i);
        collect_add(e->section, prefix, names, count, maxn);
    }
}
static int custom_run_shell(const char *cmd, const char *shell_cfg, int use_stdin_opt, int timeout_ms,
                            char *out, usize cap, int *exit_code) {
    if (out && cap) out[0] = 0;
    if (exit_code) *exit_code = -1;
    char shell_exe[256] = "";
    char sargs[8][256]; int nargs = 0;
    int user_specified = 0;
    if (shell_cfg && *shell_cfg) {
        user_specified = 1;
        const char *p = shell_cfg;
        int first = 1;
        while (*p && (first || nargs < 8)) {
            const char *nl = strchr(p, '\n');
            usize ll = nl ? (usize)(nl - p) : strlen(p);
            char tmp[256];
            if (ll >= sizeof(tmp)) ll = sizeof(tmp) - 1;
            memcpy(tmp, p, ll); tmp[ll] = 0;
            trim_both(tmp);
            if (tmp[0]) {
                if (first) { memcpy(shell_exe, tmp, strlen(tmp) + 1); first = 0; }
                else if (nargs < 8) { memcpy(sargs[nargs], tmp, strlen(tmp) + 1); nargs++; }
            }
            if (!nl) break;
            p = nl + 1;
        }
        if (!shell_exe[0] && nargs > 0) { memcpy(shell_exe, sargs[0], sizeof(shell_exe)); for (int i = 1; i < nargs; i++) memcpy(sargs[i-1], sargs[i], 256); nargs--; }
    } else {
        const char *envsh = get_env("STARSHIP_SHELL");
        if (envsh && *envsh) {
            usize l = strlen(envsh); if (l >= sizeof(shell_exe)) l = sizeof(shell_exe) - 1;
            memcpy(shell_exe, envsh, l); shell_exe[l] = 0;
        } else {
            memcpy(shell_exe, "sh", 3);
        }
    }
    if (!shell_exe[0]) memcpy(shell_exe, "sh", 3);
    char resolved[1024];
    const char *rp = find_in_path(shell_exe, resolved, sizeof(resolved));
    if (!rp) {
        if (user_specified && nargs > 0) {
            /* fallback to /usr/bin/env sh with stdin */
            char shp[1024];
            const char *sr = find_in_path("sh", shp, sizeof(shp));
            if (!sr) return 0;
            CmdResult res;
            char *argv[5];
            int ai = 0;
            argv[ai++] = shp;
            argv[ai++] = "-c";
            argv[ai++] = (char*)cmd;
            argv[ai] = NULL;
            if (spawn_capture_ex(argv, timeout_ms, &res, 0) != 0) return 0;
            if (exit_code) *exit_code = res.exit_code;
            if (out && cap) {
                usize l = res.outlen < cap - 1 ? res.outlen : cap - 1;
                memcpy(out, res.out, l); out[l] = 0;
                trim_both(out);
            }
            return 1;
        }
        return 0;
    }
    char base[256];
    basename_into(shell_exe, base, sizeof(base));
    int no_args = (nargs == 0);
    const char *extra[4]; int nextra = 0;
    int use_stdin = 1;
    if (!strcmp(base, "pwsh") || !strcmp(base, "powershell")) {
        if (no_args) { extra[nextra++] = "-NoProfile"; extra[nextra++] = "-Command"; extra[nextra++] = "-"; }
        use_stdin = 1;
    } else if (!strcmp(base, "cmd")) {
        if (no_args) extra[nextra++] = "/C";
        use_stdin = 0;
    } else if (!strcmp(base, "nu")) {
        if (no_args) extra[nextra++] = "-c";
        use_stdin = 0;
    }
    if (use_stdin_opt >= 0) use_stdin = use_stdin_opt;
    char *argv[64]; int ai = 0;
    argv[ai++] = (char*)rp;
    for (int i = 0; i < nargs && ai < 60; i++) argv[ai++] = sargs[i];
    for (int i = 0; i < nextra && ai < 60; i++) argv[ai++] = (char*)extra[i];
    int appended = 0;
    if (use_stdin) {
        if (no_args && nextra == 0) {
            argv[ai++] = "-c";
            argv[ai++] = (char*)cmd;
            appended = 1;
        } else if (nextra > 0 && !strcmp(base, "pwsh")) {
            /* can't feed stdin to -Command -; append as arg fallback */
            argv[ai++] = (char*)cmd;
            appended = 1;
        }
        /* if user provided args, leave as-is (emulates stdin-expected behavior; no -c appended) */
    } else {
        argv[ai++] = (char*)cmd;
        appended = 1;
    }
    (void)appended;
    argv[ai] = NULL;
    CmdResult res;
    if (spawn_capture_ex(argv, timeout_ms, &res, 0) != 0) return 0;
    if (exit_code) *exit_code = res.exit_code;
    if (out && cap) {
        usize l = res.outlen < cap - 1 ? res.outlen : cap - 1;
        memcpy(out, res.out, l); out[l] = 0;
        trim_both(out);
    }
    return 1;
}

static Frag *render_custom_all(void) {
    char names[32][128]; int nnames = 0;
    collect_sections("custom.", names, &nnames, 32);
    if (!nnames) return NULL;
    Frag *out = frag_new();
    int timeout = (int)cfg_int("", "command_timeout", 500);
    for (int i = 0; i < nnames; i++) {
        char sec[160]; int sn = 0; const char *pre = "custom.";
        for (const char *p = pre; *p; p++) sec[sn++] = *p;
        for (const char *p = names[i]; *p; p++) sec[sn++] = *p;
        sec[sn] = 0;
        if (cfg_bool(sec, "disabled", 0)) continue;
        const char *osv = cfg_get_any(sec, "os", NULL);
        if (osv && *osv && strcmp(osv, "linux") && strcmp(osv, "unix")) continue;
        if (cfg_bool(sec, "require_repo", 0)) {
            GitInfo *gi = git_info(g_cwd);
            if (!gi->is_repo) continue;
        }
        const char *shell_cfg = cfg_get_any(sec, "shell", NULL);
        int use_stdin_opt = -1;
        const char *usv = cfg_get_any(sec, "use_stdin", NULL);
        if (usv) { int b; if (parse_bool(usv, &b)) use_stdin_opt = b; }
        int ignore_timeout = cfg_bool(sec, "ignore_timeout", 0);
        int tmo = ignore_timeout ? 0 : timeout;
        const char *when_s = cfg_get_any(sec, "when", NULL);
        const char *df = cfg_get_any(sec, "detect_files", NULL);
        const char *de = cfg_get_any(sec, "detect_extensions", NULL);
        const char *dfo = cfg_get_any(sec, "detect_folders", NULL);
        int matched = 0;
        if (df && *df && match_pattern_list(df, 0)) matched = 1;
        if (!matched && de && *de && match_pattern_list(de, 1)) matched = 1;
        if (!matched && dfo && *dfo && match_pattern_list(dfo, 2)) matched = 1;
        if (!matched) {
            if (!when_s || !*when_s) continue;
            int wb;
            if (parse_bool(when_s, &wb)) { if (!wb) continue; }
            else {
                int ec = -1;
                char dum[8];
                if (!custom_run_shell(when_s, shell_cfg, use_stdin_opt, tmo, dum, sizeof(dum), &ec) || ec != 0) continue;
            }
        }
        const char *cmd = cfg_get_any(sec, "command", NULL);
        if (!cmd || !*cmd) continue;
        char outbuf[4096]; outbuf[0] = 0;
        int rc_exit = -1;
        if (!custom_run_shell(cmd, shell_cfg, use_stdin_opt, tmo, outbuf, sizeof(outbuf), &rc_exit)) outbuf[0] = 0;
        const char *fmt = cfg_get_any(sec, "format", NULL);
        if (!fmt) fmt = "[$symbol($output )]($style)";
        const char *style = cfg_get_any(sec, "style", NULL);
        if (!style) style = "green bold";
        const char *symbol = cfg_get_any(sec, "symbol", NULL);
        if (!symbol) symbol = "";
        VarVal vars[16]; int nv = 0;
        vadd(vars, &nv, "output", outbuf);
        vadd(vars, &nv, "symbol", symbol);
        vadd(vars, &nv, "style", style);
        vadd(vars, &nv, "name", names[i]);
        module_format_to_frag(out, fmt, vars, nv, NULL);
    }
    if (frag_empty(out)) return NULL;
    return out;
}
static Frag *render_env_var_all(void) {
    char names[32][128]; int nnames = 0;
    collect_sections("env_var.", names, &nnames, 32);
    if (!nnames) return NULL;
    Frag *out = frag_new();
    for (int i = 0; i < nnames; i++) {
        const char *val = get_env(names[i]);
        if (!val || !*val) continue;
        char sec[160]; int sn = 0; const char *pre = "env_var.";
        for (const char *p = pre; *p; p++) sec[sn++] = *p;
        for (const char *p = names[i]; *p; p++) sec[sn++] = *p;
        sec[sn] = 0;
        const char *fmt = cfg_get_any(sec, "format", NULL);
        if (!fmt) fmt = "with [$env_value]($style) ";
        const char *style = cfg_get_any(sec, "style", NULL);
        if (!style) style = "black bold dimmed";
        VarVal vars[16]; int nv = 0;
        vadd(vars, &nv, "env_value", val);
        vadd(vars, &nv, "env_name", names[i]);
        vadd(vars, &nv, "style", style);
        module_format_to_frag(out, fmt, vars, nv, NULL);
    }
    if (frag_empty(out)) return NULL;
    return out;
}

static int ini_has_section(const char *txt, const char *section) {
    if (!txt) return 0;
    const char *p = txt;
    while (p && *p) {
        const char *nl = strchr(p, '\n');
        usize ll = nl ? (usize)(nl - p) : strlen(p);
        const char *q = p; usize ql = ll;
        while (ql > 0 && (*q == ' ' || *q == '\t' || *q == '\r')) { q++; ql--; }
        while (ql > 0 && (q[ql-1] == ' ' || q[ql-1] == '\t' || q[ql-1] == '\r')) ql--;
        if (ql > 1 && q[0] == '[') {
            char sec[300]; usize sl = ql - 2; if (sl >= sizeof(sec)) sl = sizeof(sec) - 1;
            memcpy(sec, q + 1, sl); sec[sl] = 0;
            if (!strcmp(sec, section)) return 1;
        }
        if (!nl) break;
        p = nl + 1;
    }
    return 0;
}
static int ini_section_has_key(const char *txt, const char *section, const char *key) {
    if (!txt) return 0;
    const char *p = txt;
    int in = 0;
    while (p && *p) {
        const char *nl = strchr(p, '\n');
        usize ll = nl ? (usize)(nl - p) : strlen(p);
        const char *q = p; usize ql = ll;
        while (ql > 0 && (*q == ' ' || *q == '\t' || *q == '\r')) { q++; ql--; }
        while (ql > 0 && (q[ql-1] == ' ' || q[ql-1] == '\t' || q[ql-1] == '\r')) ql--;
        if (ql > 1 && q[0] == '[') {
            char sec[300]; usize sl = ql - 2; if (sl >= sizeof(sec)) sl = sizeof(sec) - 1;
            memcpy(sec, q + 1, sl); sec[sl] = 0;
            in = !strcmp(sec, section);
        } else if (in) {
            const char *eq = NULL;
            for (usize i = 0; i < ql; i++) if (q[i] == '=') { eq = q + i; break; }
            if (eq) {
                usize kl = (usize)(eq - q);
                while (kl > 0 && (q[kl-1] == ' ' || q[kl-1] == '\t')) kl--;
                if (kl == strlen(key) && !memcmp(q, key, kl)) return 1;
            }
        }
        if (!nl) break;
        p = nl + 1;
    }
    return 0;
}
static int parse_iso_epoch(const char *s, i64 *out) {
    if (!s || strlen(s) < 19) return 0;
    int Y=0,Mo=0,D=0,H=0,Mi=0,S=0;
    const char *p = s;
    int idx = 0; int vals[6] = {0,0,0,0,0,0};
    while (*p && idx < 6) {
        while (*p == '-' || *p == 'T' || *p == ':' || *p == ' ') p++;
        if (*p < '0' || *p > '9') break;
        int v = 0;
        while (*p >= '0' && *p <= '9') { v = v * 10 + (*p - '0'); p++; }
        vals[idx++] = v;
    }
    if (idx < 6) return 0;
    Y=vals[0]; Mo=vals[1]; D=vals[2]; H=vals[3]; Mi=vals[4]; S=vals[5];
    i64 days = 0;
    for (int y = 1970; y < Y; y++) days += (y % 4 == 0 && (y % 100 != 0 || y % 400 == 0)) ? 366 : 365;
    static const int md[] = {31,28,31,30,31,30,31,31,30,31,30,31};
    for (int m = 1; m < Mo; m++) { days += md[m-1]; if (m == 2 && (Y % 4 == 0 && (Y % 100 != 0 || Y % 400 == 0))) days++; }
    days += D - 1;
    i64 t = days * 86400 + H * 3600 + Mi * 60 + S;
    if (*p == '+' || *p == '-') {
        int sign = *p == '-' ? -1 : 1;
        p++;
        int oh = 0, om = 0;
        while (*p >= '0' && *p <= '9' && oh < 2) { oh = oh * 10 + (*p - '0'); p++; }
        if (*p == ':') p++;
        while (*p >= '0' && *p <= '9' && om < 2) { om = om * 10 + (*p - '0'); p++; }
        t -= sign * (oh * 3600 + om * 60);
    }
    *out = t;
    return 1;
}
static Frag *render_aws(void) {
    char cpath[1024], crpath[1024];
    const char *cf = get_env("AWS_CONFIG_FILE");
    if (cf && *cf) { usize l = strlen(cf); if (l >= sizeof(cpath)) l = sizeof(cpath) - 1; memcpy(cpath, cf, l); cpath[l] = 0; }
    else path_join(cpath, sizeof(cpath), home_dir(), ".aws/config");
    const char *crf = get_env("AWS_SHARED_CREDENTIALS_FILE");
    if (!crf || !*crf) crf = get_env("AWS_CREDENTIALS_FILE");
    if (crf && *crf) { usize l = strlen(crf); if (l >= sizeof(crpath)) l = sizeof(crpath) - 1; memcpy(crpath, crf, l); crpath[l] = 0; }
    else path_join(crpath, sizeof(crpath), home_dir(), ".aws/credentials");
    char *ctxt = dir_exists(cpath) ? NULL : read_file_cstr(cpath, 256 * 1024, NULL);
    char *crtxt = dir_exists(crpath) ? NULL : read_file_cstr(crpath, 256 * 1024, NULL);
    const char *pvars[5] = { "AWSU_PROFILE", "AWS_VAULT", "AWSUME_PROFILE", "AWS_PROFILE", "AWS_SSO_PROFILE" };
    const char *rvars[2] = { "AWS_REGION", "AWS_DEFAULT_REGION" };
    char profile[256] = "", region[256] = "";
    for (int i = 0; i < 5; i++) {
        const char *v = get_env(pvars[i]);
        if (v && *v) { usize l = strlen(v); if (l >= sizeof(profile)) l = sizeof(profile) - 1; memcpy(profile, v, l); profile[l] = 0; break; }
    }
    for (int i = 0; i < 2; i++) {
        const char *v = get_env(rvars[i]);
        if (v && *v) { usize l = strlen(v); if (l >= sizeof(region)) l = sizeof(region) - 1; memcpy(region, v, l); region[l] = 0; break; }
    }
    char profsec[300] = "default";
    if (profile[0]) {
        int n = 0; const char *pre = "profile ";
        for (const char *x = pre; *x; x++) profsec[n++] = *x;
        for (const char *x = profile; *x && n < 290; x++) profsec[n++] = *x;
        profsec[n] = 0;
    }
    if (!region[0] && ctxt) {
        ini_get_section_key(ctxt, profsec, "region", region, sizeof(region));
    }
    if (!profile[0] && !region[0]) return NULL;
    const char *credsec = profile[0] ? profile : "default";
    int force = cfg_bool("aws", "force_display", 0);
    if (!force) {
        int ok = 0;
        const char *evars[5] = { "AWS_ACCESS_KEY_ID", "AWS_SECRET_ACCESS_KEY", "AWS_SESSION_TOKEN", "AWS_CONTAINER_CREDENTIALS_FULL_URI", "AWS_CONTAINER_CREDENTIALS_RELATIVE_URI" };
        for (int i = 0; i < 5 && !ok; i++) { const char *v = get_env(evars[i]); if (v != NULL) ok = 1; }
        if (!ok && crtxt && ini_section_has_key(crtxt, credsec, "aws_access_key_id")) ok = 1;
        if (!ok && ctxt && (ini_section_has_key(ctxt, profsec, "credential_process") || ini_section_has_key(ctxt, profsec, "sso_session") || ini_section_has_key(ctxt, profsec, "sso_start_url"))) ok = 1;
        if (!ok && crtxt && (ini_section_has_key(crtxt, credsec, "credential_process") || ini_section_has_key(crtxt, credsec, "sso_start_url"))) ok = 1;
        if (!ok && ctxt && ini_section_has_key(ctxt, profsec, "source_profile")) {
            char srcprof[256] = "";
            ini_get_section_key(ctxt, profsec, "source_profile", srcprof, sizeof(srcprof));
            if (srcprof[0]) {
                const char *ss = srcprof;
                if (crtxt && ini_section_has_key(crtxt, ss, "aws_access_key_id")) ok = 1;
                if (!ok) {
                    char spsec[300]; int n = 0;
                    for (const char *x = "profile "; *x; x++) spsec[n++] = *x;
                    for (const char *x = srcprof; *x && n < 290; x++) spsec[n++] = *x;
                    spsec[n] = 0;
                    if (ctxt && (ini_section_has_key(ctxt, spsec, "credential_process") || ini_section_has_key(ctxt, spsec, "sso_start_url") || ini_section_has_key(ctxt, spsec, "sso_session"))) ok = 1;
                }
            }
        }
        if (!ok) return NULL;
    }
    char duration[64] = "";
    const char *exps[3] = { "AWS_CREDENTIAL_EXPIRATION", "AWS_SESSION_EXPIRATION", "AWSUME_EXPIRATION" };
    char expbuf[128] = "";
    for (int i = 0; i < 3; i++) { const char *v = get_env(exps[i]); if (v && *v) { usize l = strlen(v); if (l >= sizeof(expbuf)) l = sizeof(expbuf) - 1; memcpy(expbuf, v, l); expbuf[l] = 0; break; } }
    if (!expbuf[0] && crtxt) {
        ini_get_section_key(crtxt, credsec, "expiration", expbuf, sizeof(expbuf));
        if (!expbuf[0]) ini_get_section_key(crtxt, credsec, "x_security_token_expires", expbuf, sizeof(expbuf));
    }
    if (expbuf[0]) {
        i64 exp;
        if (parse_iso_epoch(expbuf, &exp)) {
            struct timespec ts; sys_clock_gettime(0, &ts);
            i64 diff = exp - ts.sec;
            if (diff > 0) {
                int o = 0;
                i64 h = diff / 3600, m = (diff % 3600) / 60, s = diff % 60;
                char b[24]; int n;
                if (h > 0) { n = 0; i64 v = h; if (!v) b[n++] = '0'; while (v) { b[n++] = (char)('0' + v % 10); v /= 10; } while (n && o < 60) duration[o++] = b[--n]; duration[o++] = 'h'; }
                if (m > 0 || h > 0) { n = 0; i64 v = m; if (!v) b[n++] = '0'; while (v) { b[n++] = (char)('0' + v % 10); v /= 10; } while (n && o < 60) duration[o++] = b[--n]; if (s > 0 || h == 0) duration[o++] = 'm'; }
                if (s > 0 || (h == 0 && m == 0)) { n = 0; i64 v = s; if (!v) b[n++] = '0'; while (v) { b[n++] = (char)('0' + v % 10); v /= 10; } while (n && o < 60) duration[o++] = b[--n]; duration[o++] = 's'; }
                duration[o] = 0;
            } else {
                const char *es = cfg_str("aws", "expiration_symbol");
                if (es) { usize l = strlen(es); if (l >= sizeof(duration)) l = sizeof(duration) - 1; memcpy(duration, es, l); duration[l] = 0; }
            }
        }
    }
    const char *pa = alias_get("aws.profile_aliases", profile);
    if (pa) { usize l = strlen(pa); if (l < sizeof(profile)) { memcpy(profile, pa, l); profile[l] = 0; } }
    const char *ra = alias_get("aws.region_aliases", region);
    if (ra) { usize l = strlen(ra); if (l < sizeof(region)) { memcpy(region, ra, l); region[l] = 0; } }
    VarVal vars[10]; int nv = 0;
    vadd(vars, &nv, "symbol", cfg_str("aws", "symbol"));
    vadd(vars, &nv, "style", cfg_str("aws", "style"));
    vadd(vars, &nv, "profile", profile);
    vadd(vars, &nv, "region", region);
    vadd(vars, &nv, "duration", duration);
    Frag *f = frag_new();
    render_mod_fmt(f, "aws", vars, nv);
    return f;
}

/* ---------- dispatch + cache ---------- */
static const LangDef *find_lang(const char *mod) {
    for (usize i = 0; i < sizeof(LANGS)/sizeof(LANGS[0]); i++)
        if (!strcmp(LANGS[i].mod, mod)) return &LANGS[i];
    return NULL;
}
#define MAX_MOD_ID 128
#define SPECIAL_CUSTOM 120
#define SPECIAL_ENVVAR 121
static Frag *g_mod_cache[MAX_MOD_ID];
static unsigned char g_mod_cached[MAX_MOD_ID];

static Frag *modules_render_nocache_id(int id, const char *mod) {
    if (id == 120) return render_custom_all();
    if (id == 121) return render_env_var_all();
    int kind = module_kind_id(id);
    switch (kind) {
        case 1: return render_directory();
        case 2: return render_character();
        case 3: return render_line_break();
        case 4: return render_username();
        case 5: return render_hostname();
        case 6: return render_os();
        case 7: return render_shell();
        case 8: return render_status();
        case 9: return render_cmd_duration();
        case 10: return render_jobs();
        case 11: return render_shlvl();
        case 12: return render_time();
        case 13: return render_memory_usage();
        case 14: return render_battery();
        case 15: return render_container();
        case 16: return render_netns();
        case 17: return render_localip();
        case 18: return render_sudo();
        case 19: return render_docker_context();
        case 20: return render_conda();
        case 21: return render_nix_shell();
        case 22: return render_pixi();
        case 23: {
            if (!get_env("DIRENV_FILE") || !*get_env("DIRENV_FILE")) return NULL;
            VarVal vars[8]; int nv = 0;
            vadd(vars, &nv, "symbol", cfg_str("direnv", "symbol"));
            vadd(vars, &nv, "style", cfg_str("direnv", "style"));
            vadd(vars, &nv, "loaded", "loaded");
            vadd(vars, &nv, "allowed", "allowed");
            Frag *f = frag_new(); render_mod_fmt(f, "direnv", vars, nv); return f;
        }
        case 24: return render_spack();
        case 25: return render_env_simple("singularity", "SINGULARITY_NAME", "env");
        case 26: {
            if (!get_env("GUIX_ENVIRONMENT")) return NULL;
            VarVal vars[4]; int nv = 0;
            vadd(vars, &nv, "symbol", cfg_str("guix_shell", "symbol"));
            vadd(vars, &nv, "style", cfg_str("guix_shell", "style"));
            Frag *f = frag_new(); render_mod_fmt(f, "guix_shell", vars, nv); return f;
        }
        case 27: return render_aws();
        case 28: return render_gcloud();
        case 29: {
            const char *repo = get_env("VCSH_REPO_NAME");
            if (!repo || !*repo) return NULL;
            VarVal vars[8]; int nv = 0;
            vadd(vars, &nv, "repo", repo);
            vadd(vars, &nv, "style", cfg_str("vcsh", "style"));
            vadd(vars, &nv, "symbol", cfg_str("vcsh", "symbol"));
            Frag *f = frag_new(); render_mod_fmt(f, "vcsh", vars, nv); return f;
        }
        case 30: case 31: case 32: case 33: case 34: return render_git_module(mod);
        case 35: return render_package();
        case 38: {
            if (cfg_bool("fill", "disabled", 0)) return NULL;
            const char *sym = cfg_str("fill", "symbol");
            Frag *f = frag_new();
            if (sym && *sym) {
                Style st; style_parse_str(cfg_str("fill", "style"), &st);
                frag_append_str(f, &st, sym);
            }
            return f;
        }
        case 40: {
            if (!strcmp(mod, "pulumi")) return render_pulumi();
            if (!detect_by_config_id(id, mod)) return NULL;
            const LangDef *ld = find_lang(mod);
            if (!ld) return NULL;
            return render_lang(mod, ld, g_cwd);
        }
        default: return NULL;
    }
}
static int module_cache_id(const char *mod) {
    if (!strcmp(mod, "custom")) return SPECIAL_CUSTOM;
    if (!strcmp(mod, "env_var")) return SPECIAL_ENVVAR;
    int id = module_index(mod);
    if (id < 0 || id >= 120) return -1;
    return id;
}
Frag *modules_render_frag_by_id(int id, const char *mod) {
    if (id < 0 || id >= MAX_MOD_ID) return NULL;
    if (g_mod_cached[id]) return g_mod_cache[id];
    i64 t0 = g_timing_enabled ? now_ms() : 0;
    Frag *f = modules_render_nocache_id(id, mod);
    if (f && frag_empty(f)) f = NULL;
    i64 dt = g_timing_enabled ? now_ms() - t0 : 0;
    g_mod_cache[id] = f; g_mod_cached[id] = 1;
    if (g_timing_enabled && f && g_timing_count < 128) {
        ModuleTiming *t = &g_timings[g_timing_count++];
        t->name = xstrdup(mod ? mod : "");
        t->rendered = 1;
        t->elapsed_ms = dt;
        SB tmp; char buf[4096]; sb_init(&tmp, buf, sizeof(buf));
        int old = g_wrap_ansi; g_wrap_ansi = 0;
        frag_flatten(f, &tmp);
        g_wrap_ansi = old;
        t->output = xstrndup(tmp.buf, tmp.len);
        t->outlen = tmp.len;
    }
    return f;
}
Frag *modules_render_frag(const char *mod) {
    int cid = module_cache_id(mod);
    if (cid < 0) return NULL;
    return modules_render_frag_by_id(cid, mod);
}

int g_fill_mode = 2;
int g_fill_count = 0;
Frag *make_fill_frag(int cells, int sentinel) {
    Frag *f = frag_new();
    if (!f) return NULL;
    if (sentinel) {
        Style none; style_none(&none);
        frag_append(f, &none, "\x01", 1);
        return f;
    }
    const char *sym = cfg_str("fill", "symbol");
    if (!sym || !*sym) return f;
    Style st; style_parse_str(cfg_str("fill", "style"), &st);
    int total = 0;
    while (total < cells) {
        const char *p = sym;
        int added_any = 0;
        while (*p && total < cells) {
            usize nb; int cw = utf8_width(p, &nb);
            if (cw <= 0) { p += nb; continue; }
            if (total + cw > cells) goto done;
            frag_append(f, &st, p, nb);
            total += cw;
            p += nb;
            added_any = 1;
        }
        if (!added_any) break;
    }
done:
    return f;
}
static Frag *resolve_all_cb(void *ud, const char *name) {
    if (!strcmp(name, "fill")) {
        if (cfg_bool("fill", "disabled", 0)) return NULL;
        if (g_fill_mode == 0) return make_fill_frag(0, 1);
        int cells = (g_fill_mode == 1) ? g_fill_count : g_terminal_width;
        if (cells < 1) cells = 1;
        return make_fill_frag(cells, 0);
    }
    (void)ud;
    if (!strcmp(name, "all")) {
        Frag *out = frag_new();
        int noload = cfg_user_count() == 0;
        const short *ids = noload ? ALL_ON_IDS : ALL_IDS;
        int nids = noload ? ALL_ON_IDS_COUNT : ALL_IDS_COUNT;
        for (int i = 0; i < nids; i++) {
            int id = ids[i];
            const char *m = (id == 120) ? "custom" : (id == 121) ? "env_var" : module_name_id(id);
            if (!noload && id < 120 && cfg_bool(m, "disabled", 0)) continue;
            Frag *f = modules_render_frag_by_id(id, m);
            if (f) frag_append_frag(out, f);
        }
        if (frag_empty(out)) return NULL;
        return out;
    }
    if (!module_in_list(name) && strcmp(name, "custom") && strcmp(name, "env_var")) return NULL;
    if (cfg_bool(name, "disabled", 0)) return NULL;
    return modules_render_frag(name);
}
Frag *prompt_resolve_cb(void *ud, const char *name) { return resolve_all_cb(ud, name); }

static char g_module_obuf[8192];
const char *render_module(const char *name, const char *arg, const char *path, usize *outlen, int *rendered) {
    (void)arg; (void)path;
    *rendered = 0;
    if (cfg_bool(name, "disabled", 0)) { g_module_obuf[0] = 0; *outlen = 0; return g_module_obuf; }
    Frag *f = modules_render_frag(name);
    if (!f) { g_module_obuf[0] = 0; *outlen = 0; return g_module_obuf; }
    SB sb; sb_init(&sb, g_module_obuf, sizeof(g_module_obuf));
    g_wrap_ansi = 1;
    frag_flatten(f, &sb);
    *rendered = 1;
    *outlen = sb.len;
    return g_module_obuf;
}
void modules_reset(void) {
    for (int i = 0; i < MAX_MOD_ID; i++) { g_mod_cache[i] = NULL; g_mod_cached[i] = 0; }
    g_entries_loaded = 0;
    g_entry_count = 0;
    g_entries_truncated = 0;
    g_timing_count = 0;
    git_reset();
}
void render_all_prompt(SB *out, int mode, const char *profile, const char *arg) {
    (void)arg;
    const char *fmt;
    if (mode == 1) fmt = cfg_str("", "right_format");
    else if (mode == 2) fmt = "";
    else {
        fmt = cfg_str("", "format");
        if (profile && *profile) {
            const char *pf = cfg_get_any("profiles", profile, NULL);
            if (pf) fmt = pf;
        }
    }
    if (!fmt || !*fmt) return;
    if (!strcmp(fmt, "$all")) {
        Frag total; frag_init(&total);
        int noload = cfg_user_count() == 0;
        const short *ids = noload ? ALL_ON_IDS : ALL_IDS;
        int nids = noload ? ALL_ON_IDS_COUNT : ALL_IDS_COUNT;
        for (int i = 0; i < nids; i++) {
            int id = ids[i];
            const char *m = (id == 120) ? "custom" : (id == 121) ? "env_var" : module_name_id(id);
            if (!noload && id < 120 && cfg_bool(m, "disabled", 0)) continue;
            Frag *f = modules_render_frag_by_id(id, m);
            if (f) frag_append_frag(&total, f);
        }
        frag_flatten(&total, out);
        return;
    }
    FmtEnv env = { NULL, 0, prompt_resolve_cb, NULL };
    Frag total; frag_init(&total);
    format_to_frag(&total, fmt, &env, NULL);
    frag_flatten(&total, out);
}

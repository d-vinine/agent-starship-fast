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
            in_section = (hl == strlen(section) && !memcmp(hs, section, hl));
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
    /* check "private": true at top-level? starship skips private packages if display_private false */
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

static Frag *render_lang(const char *mod, const LangDef *ld, const char *path) {
    (void)path;
    char vbuf[256];
    const char *vf = cfg_str(mod, "version_format");
    char found_cmd[128];
    find_tool_version(ld->tools, vf, vbuf, sizeof(vbuf), found_cmd, sizeof(found_cmd));
    VarVal vars[40]; int nv = 0;
    vadd(vars, &nv, "symbol", cfg_str(mod, "symbol"));
    vadd(vars, &nv, "style", cfg_str(mod, "style"));
    vadd(vars, &nv, "version", vbuf);
    vadd(vars, &nv, "version_raw", vbuf);
    const char *extra = ld->extra ? ld->extra : "";
    if (!strcmp(extra, "c")) {
        char name[32] = "";
        if (strstr(found_cmd, "clang")) memcpy(name, "clang", 6);
        else if (found_cmd[0]) {
            /* check version output for GCC by consulting cached? use tool name heuristics */
            if (strstr(found_cmd, "gcc") || strstr(found_cmd, "g++") || strstr(found_cmd, "gfortran")) memcpy(name, "gcc", 4);
            else if (strstr(found_cmd, "cc") || strstr(found_cmd, "c++")) memcpy(name, "gcc", 4);
            else memcpy(name, path_basename(found_cmd), strlen(path_basename(found_cmd)) < 30 ? strlen(path_basename(found_cmd)) : 30);
        }
        vadd(vars, &nv, "name", name);
    } else if (!strcmp(extra, "python")) {
        const char *ve = get_env("VIRTUAL_ENV");
        char venv[256] = "";
        if (ve && *ve) {
            const char *bn = path_basename(ve);
            usize bl = strlen(bn); if (bl >= sizeof(venv)) bl = sizeof(venv) - 1;
            /* skip common default names? keep */
            memcpy(venv, bn, bl); venv[bl] = 0;
        }
        vadd(vars, &nv, "virtualenv", venv);
        const char *pyenv = get_env("PYENV_VERSION");
        char pyenv_path[512];
        const char *pyenv_cfg = "";
        if (pyenv && *pyenv && find_in_path("pyenv", pyenv_path, sizeof(pyenv_path))) pyenv_cfg = cfg_str(mod, "pyenv_prefix");
        vadd(vars, &nv, "pyenv_prefix", pyenv_cfg);
        vadd(vars, &nv, "venv", venv);
    } else if (!strcmp(extra, "elixir")) {
        vadd(vars, &nv, "otp_version", "");
    } else if (!strcmp(extra, "erlang")) {
        vadd(vars, &nv, "otp_version", vbuf);
    }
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
static void apply_directory_substitutions(char *path, usize cap) {
    /* user entries under section directory.substitutions */
    if (!cfg_user_count()) return;
    for (int i = 0; i < cfg_user_count(); i++) {
        CfgEntry *e = cfg_user_entry(i);
        if (!strcmp(e->section, "directory.substitutions")) {
            const char *from = e->key, *to = e->val;
            usize fl = strlen(from), tl = strlen(to);
            if (!fl) continue;
            /* replace occurrences of from as path component or substring? starship substitutes components matching */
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
    const char *path = (use_logical && g_logical_cwd) ? g_logical_cwd : g_cwd;
    if (!path) path = "";
    if (!*path) {
        /* starship still renders styled empty path */
        VarVal vars[16]; int nv = 0;
        vadd(vars, &nv, "path", "");
        vadd(vars, &nv, "style", style);
        vadd(vars, &nv, "read_only", "");
        vadd(vars, &nv, "read_only_style", ro_style);
        vadd(vars, &nv, "before_root_path", "");
        vadd(vars, &nv, "before_repo_root_style", style);
        vadd(vars, &nv, "repo_root", "");
        vadd(vars, &nv, "repo_root_style", style);
        Frag *f = frag_new();
        render_mod_fmt(f, "directory", vars, nv);
        return f;
    }
    char pbuf[1024];
    usize pl = strlen(path);
    if (pl >= sizeof(pbuf)) pl = sizeof(pbuf) - 1;
    memcpy(pbuf, path, pl); pbuf[pl] = 0;
    /* home substitution */
    const char *home = get_env("HOME");
    if (home && *home) {
        usize hl = strlen(home);
        while (hl > 1 && home[hl-1] == '/') hl--;
        if (!strncmp(pbuf, home, hl) && (pbuf[hl] == 0 || pbuf[hl] == '/')) {
            char tmp[1024];
            usize sl = strlen(home_sym);
            if (sl >= sizeof(tmp)) sl = sizeof(tmp) - 1;
            memcpy(tmp, home_sym, sl);
            usize rest = strlen(pbuf + hl);
            usize total = sl + rest + 1;
            if (total < sizeof(tmp)) {
                memcpy(tmp + sl, pbuf + hl, rest + 1);
                memcpy(pbuf, tmp, sl + rest + 1);
            }
        }
    }
    apply_directory_substitutions(pbuf, sizeof(pbuf));
    /* git repo truncation */
    int in_repo = 0;
    char repo_root[1024]; repo_root[0] = 0;
    char repo_rel[1024]; repo_rel[0] = 0;
    if (trunc_repo) {
        GitInfo *gi = git_info(g_cwd);
        if (gi->is_repo && gi->root[0]) {
            /* compute repo root path relative to logical? starship uses physical repo root */
            in_repo = 1;
            /* repo root basename + subpath from physical g_cwd */
            const char *phys = g_cwd ? g_cwd : "";
            usize rl = strlen(gi->root);
            char base[256];
            basename_into(gi->root, base, sizeof(base));
            /* Also replace home in repo root display? starship repo_root is basename relative if below? */
            if (strlen(phys) > rl && !memcmp(phys, gi->root, rl) && phys[rl] == '/') {
                const char *sub = phys + rl + 1;
                usize bl = strlen(base);
                if (bl + 1 + strlen(sub) < sizeof(repo_rel)) {
                    memcpy(repo_rel, base, bl); repo_rel[bl] = '/';
                    memcpy(repo_rel + bl + 1, sub, strlen(sub) + 1);
                } else memcpy(repo_rel, base, bl + 1);
            } else {
                memcpy(repo_rel, base, strlen(base) + 1);
            }
            memcpy(repo_root, base, strlen(base) + 1);
        }
    }
    /* truncate components */
    char final_path[1024];
    int did_trunc = 0;
    if (in_repo) {
        usize n = strlen(repo_rel);
        if (n >= sizeof(final_path)) n = sizeof(final_path) - 1;
        memcpy(final_path, repo_rel, n + 1);
    } else {
        /* split components, keep last trunc_len (if > 0) */
        const char *comps[128]; int nc = 0;
        char *w = pbuf;
        while (*w) {
            while (*w == '/') w++;
            if (!*w) break;
            comps[nc++] = w;
            while (*w && *w != '/') w++;
            if (*w) *w++ = 0;
            if (nc >= 128) break;
        }
        int start = 0;
        if (trunc_len > 0 && nc > trunc_len) { start = nc - (int)trunc_len; did_trunc = 1; }
        usize o = 0;
        if (!did_trunc && pbuf[0] == '/') { final_path[o++] = '/'; }
        if (did_trunc && trunc_sym && *trunc_sym) {
            usize tl = strlen(trunc_sym);
            if (o + tl < sizeof(final_path)) { memcpy(final_path + o, trunc_sym, tl); o += tl; }
        }
        for (int i = start; i < nc; i++) {
            if (i > start && o && final_path[o-1] != '/') { if (o + 1 < sizeof(final_path)) final_path[o++] = '/'; }
            usize cl = strlen(comps[i]);
            if (o + cl >= sizeof(final_path)) break;
            if (fish_len > 0 && i < nc - 1 && (int)cl > fish_len) {
                /* fish style shorten non-last components to N chars */
                memcpy(final_path + o, comps[i], (usize)fish_len);
                o += (usize)fish_len;
            } else {
                memcpy(final_path + o, comps[i], cl); o += cl;
            }
        }
        final_path[o] = 0;
    }
    int read_only = !dir_writable(g_cwd);
    VarVal vars[20]; int nv = 0;
    vadd(vars, &nv, "path", in_repo ? repo_rel : final_path);
    vadd(vars, &nv, "style", style);
    vadd(vars, &nv, "read_only", read_only ? cfg_str("directory", "read_only") : "");
    vadd(vars, &nv, "read_only_style", ro_style);
    vadd(vars, &nv, "before_root_path", "");
    vadd(vars, &nv, "before_repo_root_style", style);
    vadd(vars, &nv, "repo_root", in_repo ? "" : repo_root);
    vadd(vars, &nv, "repo_root_style", style);
    Frag *f = frag_new();
    if (in_repo && cfg_get_any("directory", "repo_root_format", NULL)) {
        module_format_to_frag(f, cfg_str("directory", "repo_root_format"), vars, nv, NULL);
    } else {
        (void)fmt;
        module_format_to_frag(f, fmt, vars, nv, NULL);
    }
    return f;
}

/* ---------- character / line_break ---------- */
static Frag *render_character(void) {
    const char *fmt = cfg_str("character", "format");
    const char *keymap = g_keymap ? g_keymap : "viins";
    const char *sh = star_shell();
    int keymap_ok = (!strcmp(sh, "zsh"));
    const char *sym_fmt;
    if (g_status != 0) sym_fmt = cfg_str("character", "error_symbol");
    else if (keymap_ok && !strcmp(keymap, "vicmd")) sym_fmt = cfg_str("character", "vicmd_symbol");
    else if (!strcmp(keymap, "visual")) sym_fmt = cfg_str("character", "vimcmd_visual_symbol");
    else if (!strcmp(keymap, "replace")) sym_fmt = cfg_str("character", "vimcmd_replace_symbol");
    else if (!strcmp(keymap, "replace_one")) sym_fmt = cfg_str("character", "vimcmd_replace_one_symbol");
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
static Frag *render_os(void) {
    char id[64] = "Linux";
    const char *p = NULL;
    usize len = 0;
    char *txt = read_file_cstr("/etc/os-release", 8192, &len);
    if (!txt) txt = read_file_cstr("/usr/lib/os-release", 8192, &len);
    if (txt) {
        const char *idline = strstr(txt, "\nID="); if (idline) idline += 1; else if (!strncmp(txt, "ID=", 3)) idline = txt;
        if (!idline) { const char *nl = strstr(txt, "\nNAME="); if (nl) idline = nl + 6; }
        if (idline) {
            const char *eq = strchr(idline, '=');
            if (eq) {
                const char *v = eq + 1;
                if (*v == '"' || *v == '\'') v++;
                const char *e = v; while (*e && *e != '\n' && *e != '"' && *e != '\'') e++;
                usize vl = (usize)(e - v); if (vl >= sizeof(id)) vl = sizeof(id) - 1;
                memcpy(id, v, vl); id[vl] = 0;
            }
        }
    }
    (void)p;
    const char *sym = id;
    /* map id to starship symbol keys */
    if (!strcmp(id, "void") || !strcmp(id, "Void")) sym = "Void";
    else if (!strcmp(id, "ubuntu") || !strcmp(id, "Ubuntu")) sym = "Ubuntu";
    else if (!strcmp(id, "debian") || !strcmp(id, "Debian")) sym = "Debian";
    else if (!strcmp(id, "arch") || !strcmp(id, "Arch")) sym = "Arch";
    else if (!strcmp(id, "fedora") || !strcmp(id, "Fedora")) sym = "Fedora";
    else sym = "Linux";
    char sec[128]; int sn = 0;
    for (const char *q = "os.symbols"; *q; q++) sec[sn++] = *q;
    sec[sn] = 0;
    const char *symbol = cfg_str(sec, sym);
    VarVal vars[8]; int nv = 0;
    vadd(vars, &nv, "symbol", symbol);
    vadd(vars, &nv, "style", cfg_str("os", "style"));
    vadd(vars, &nv, "name", id);
    vadd(vars, &nv, "type", "Linux");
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
static Frag *render_status(void) {
    i64 code = g_status;
    if (code == 0 && !(g_have_pipestatus && g_pipestatus_n > 1)) {
        const char *ss = cfg_str("status", "success_symbol");
        if (!ss || !*ss) return NULL;
        VarVal vars[16]; int nv = 0;
        vadd(vars, &nv, "symbol", ss);
        vadd(vars, &nv, "style", cfg_str("status", "style"));
        vadd(vars, &nv, "status", "");
        vadd(vars, &nv, "int", "0");
        vadd(vars, &nv, "common_meaning", "");
        vadd(vars, &nv, "signal_name", "");
        vadd(vars, &nv, "maybe_int", "");
        vadd(vars, &nv, "pipestatus", "");
        Frag *f = frag_new();
        render_mod_fmt(f, "status", vars, nv);
        return f;
    }
    const char *symbol = cfg_str("status", "symbol");
    const char *meaning = "";
    int map_symbol = cfg_bool("status", "map_symbol", 0);
    if (map_symbol) {
        if (code == 127) { symbol = cfg_str("status", "not_found_symbol"); meaning = "NOT FOUND"; }
        else if (code == 126) { symbol = cfg_str("status", "not_executable_symbol"); meaning = "NOT EXECUTABLE"; }
        else if (code == 130) { symbol = cfg_str("status", "sigint_symbol"); meaning = "SIGINT"; }
        else if (code > 128) { symbol = cfg_str("status", "signal_symbol"); meaning = "SIGNAL"; }
    } else {
        if (code == 127) meaning = "NOT FOUND";
        else if (code == 126) meaning = "NOT EXECUTABLE";
        else if (code == 130) meaning = "SIGINT";
        else if (code > 128) meaning = "SIGNAL";
    }
    char status_s[32]; int sn = 0;
    {
        char b[24]; int bi = 0; i64 v = code;
        if (v < 0) { status_s[sn++] = '-'; v = -v; }
        if (!v) b[bi++] = '0';
        while (v) { b[bi++] = (char)('0' + v % 10); v /= 10; }
        while (bi) status_s[sn++] = b[--bi];
    }
    status_s[sn] = 0;
    char maybe[32];
    if (code > 128 && (cfg_bool("status", "recognize_signal_code", 1))) maybe[0] = 0;
    else memcpy(maybe, status_s, (usize)sn + 1);
    VarVal vars[16]; int nv = 0;
    vadd(vars, &nv, "symbol", symbol);
    vadd(vars, &nv, "style", cfg_str("status", "style"));
    vadd(vars, &nv, "status", status_s);
    vadd(vars, &nv, "int", status_s);
    vadd(vars, &nv, "common_meaning", meaning);
    vadd(vars, &nv, "signal_name", meaning);
    vadd(vars, &nv, "maybe_int", maybe);
    vadd(vars, &nv, "pipestatus", "");
    Frag *f = frag_new();
    render_mod_fmt(f, "status", vars, nv);
    return f;
}
static void format_duration(i64 ms, int show_ms, char *out, usize cap) {
    if (ms < 1000) {
        if (show_ms) { int o = 0; char b[16]; int bi = 0; i64 v = ms; if (!v) b[bi++] = '0'; while (v) { b[bi++] = (char)('0' + v % 10); v /= 10; } while (bi && o + 1 < (int)cap) out[o++] = b[--bi]; out[o++] = 'm'; out[o++] = 's'; out[o] = 0; }
        else { if (cap > 3) { out[0] = '0'; out[1] = 's'; out[2] = 0; } }
        return;
    }
    i64 total_s = ms / 1000;
    if (total_s < 60) {
        char b[16]; int bi = 0; i64 v = total_s;
        while (v) { b[bi++] = (char)('0' + v % 10); v /= 10; }
        int o = 0; while (bi && o < (int)cap - 2) out[o++] = b[--bi];
        out[o++] = 's'; out[o] = 0;
    } else {
        i64 m = total_s / 60, s = total_s % 60;
        int o = 0;
        char b[16]; int bi = 0; i64 v = m;
        if (!v) b[bi++] = '0';
        while (v) { b[bi++] = (char)('0' + v % 10); v /= 10; }
        while (bi && o < (int)cap - 1) out[o++] = b[--bi];
        out[o++] = 'm';
        bi = 0; v = s; if (!v) b[bi++] = '0';
        while (v) { b[bi++] = (char)('0' + v % 10); v /= 10; }
        while (bi && o < (int)cap - 2) out[o++] = b[--bi];
        out[o++] = 's'; out[o] = 0;
    }
}
static Frag *render_cmd_duration(void) {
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
    VarVal vars[8]; int nv = 0;
    vadd(vars, &nv, "symbol", cfg_str("shlvl", "symbol"));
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
static int local_tz_offset_min(i64 now) {
    const char *tz = get_env("TZ");
    char path[512];
    if (tz && *tz) {
        if (!strcmp(tz, "UTC") || !strcmp(tz, "GMT") || !strcmp(tz, "Etc/UTC")) return 0;
        const char *p = tz[0] == ':' ? tz + 1 : tz;
        if (p[0] == '/') { usize n = strlen(p); if (n < sizeof(path)) { memcpy(path, p, n + 1); } else path[0] = 0; }
        else { path_join(path, sizeof(path), "/usr/share/zoneinfo", p); }
    } else {
        memcpy(path, "/etc/localtime", 15);
    }
    if (!path[0]) return 0;
    usize len = 0;
    char *d = read_file_cstr(path, 128 * 1024, &len);
    if (!d || len < 44) return 0;
    return tzif_offset_for((const u8*)d, len, now);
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
static Frag *render_time(void) {
    struct timespec ts;
    sys_clock_gettime(0, &ts);
    i64 secs = ts.sec;
    /* apply utc offset config: local via TZif, or +/-H[:M] */
    const char *off = cfg_str("time", "utc_time_offset");
    int offset_min = 0;
    if (!off || !*off || !strcmp(off, "local")) offset_min = local_tz_offset_min(ts.sec);
    else if (off && (*off == '+' || *off == '-')) {
        int sign = *off == '-' ? -1 : 1;
        i64 h = 0, m = 0;
        const char *p = off + 1;
        while (*p >= '0' && *p <= '9') { h = h * 10 + (*p - '0'); p++; }
        if (*p == ':') { p++; while (*p >= '0' && *p <= '9') { m = m * 10 + (*p - '0'); p++; } }
        offset_min = sign * (int)(h * 60 + m);
    }
    secs += offset_min * 60;
    i64 days = secs / 86400, rem = secs % 86400;
    if (rem < 0) { rem += 86400; days--; }
    int hh = (int)(rem / 3600), mm = (int)((rem % 3600) / 60), ss = (int)(rem % 60);
    int use12 = cfg_bool("time", "use_12hr", 0);
    /* civil date from days since epoch (Howard Hinnant algorithm) */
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
    const char *tf = cfg_get_any("time", "time_format", NULL);
    if (!tf || !*tf) tf = use12 ? "%I:%M %p" : "%R";  /* HH:MM default */
    char tbuf[128]; int o = 0;
    for (const char *q = tf; *q && o < 120; q++) {
        if (*q != '%') { tbuf[o++] = *q; continue; }
        q++;
        if (!*q) break;
        int h12 = hh % 12; if (!h12) h12 = 12;
        const char *ampm = hh < 12 ? "AM" : "PM";
        switch (*q) {
            case '%': tbuf[o++] = '%'; break;
            case 'H': tbuf[o++] = (char)('0' + hh/10); tbuf[o++] = (char)('0' + hh%10); break;
            case 'M': tbuf[o++] = (char)('0' + mm/10); tbuf[o++] = (char)('0' + mm%10); break;
            case 'S': tbuf[o++] = (char)('0' + ss/10); tbuf[o++] = (char)('0' + ss%10); break;
            case 'I': tbuf[o++] = (char)('0' + h12/10); tbuf[o++] = (char)('0' + h12%10); break;
            case 'p': tbuf[o++] = ampm[0]; tbuf[o++] = ampm[1]; break;
            case 'R': tbuf[o++] = (char)('0' + hh/10); tbuf[o++] = (char)('0' + hh%10); tbuf[o++] = ':'; tbuf[o++] = (char)('0' + mm/10); tbuf[o++] = (char)('0' + mm%10); break;
            case 'T': tbuf[o++] = (char)('0' + hh/10); tbuf[o++] = (char)('0' + hh%10); tbuf[o++] = ':'; tbuf[o++] = (char)('0' + mm/10); tbuf[o++] = (char)('0' + mm%10); tbuf[o++] = ':'; tbuf[o++] = (char)('0' + ss/10); tbuf[o++] = (char)('0' + ss%10); break;
            case 'r': tbuf[o++] = (char)('0' + h12/10); tbuf[o++] = (char)('0' + h12%10); tbuf[o++] = ':'; tbuf[o++] = (char)('0' + mm/10); tbuf[o++] = (char)('0' + mm%10); tbuf[o++] = ':'; tbuf[o++] = (char)('0' + ss/10); tbuf[o++] = (char)('0' + ss%10); tbuf[o++] = ' '; tbuf[o++] = ampm[0]; tbuf[o++] = ampm[1]; break;
            case 'Y': { char b[8]; int bi=0; i64 v=yr; if(v<0){tbuf[o++]='-';v=-v;} if(!v)b[bi++]='0'; while(v){b[bi++]=(char)('0'+v%10);v/=10;} while(bi) tbuf[o++]=b[--bi]; break; }
            case 'm': tbuf[o++] = (char)('0' + mon/10); tbuf[o++] = (char)('0' + mon%10); break;
            case 'd': tbuf[o++] = (char)('0' + day/10); tbuf[o++] = (char)('0' + day%10); break;
            case 'F': tbuf[o++] = (char)('0' + (yr/1000)%10); tbuf[o++] = (char)('0' + (yr/100)%10); tbuf[o++] = (char)('0' + (yr/10)%10); tbuf[o++] = (char)('0' + yr%10); tbuf[o++] = '-'; tbuf[o++] = (char)('0' + mon/10); tbuf[o++] = (char)('0' + mon%10); tbuf[o++] = '-'; tbuf[o++] = (char)('0' + day/10); tbuf[o++] = (char)('0' + day%10); break;
            default: tbuf[o++] = *q; break;
        }
    }
    tbuf[o] = 0;
    const char *range = cfg_str("time", "time_range");
    if (range && *range && strcmp(range, "-")) {
        /* parse HH:MM-HH:MM; skip if outside */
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
    /* default output is just the clock (no "at " prefix / trailing space); honor user format if set */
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
static Frag *render_docker_context(void) {
    if (cfg_bool("docker_context", "only_with_files", 1)) {
        const char *det = cfg_list("docker_context", "detect_files");
        if (!det || !match_pattern_list(det, 0)) return NULL;
    }
    const char *ctx = NULL;
    const char *dh = get_env("DOCKER_HOST");
    if (dh && *dh) {
        const char *p = strstr(dh, "unix://");
        if (p) ctx = path_basename(p + 7);
        else ctx = dh;
    } else if (get_env("DOCKER_MACHINE_NAME") && *get_env("DOCKER_MACHINE_NAME")) ctx = get_env("DOCKER_MACHINE_NAME");
    else if (get_env("DOCKER_CONTEXT") && *get_env("DOCKER_CONTEXT")) ctx = get_env("DOCKER_CONTEXT");
    else ctx = "default";
    if (!ctx || !*ctx) return NULL;
    VarVal vars[8]; int nv = 0;
    vadd(vars, &nv, "context", ctx);
    vadd(vars, &nv, "symbol", cfg_str("docker_context", "symbol"));
    vadd(vars, &nv, "style", cfg_str("docker_context", "style"));
    Frag *f = frag_new(); render_mod_fmt(f, "docker_context", vars, nv); return f;
}
static Frag *render_conda(void) {
    const char *env = get_env("CONDA_DEFAULT_ENV");
    const char *prefix = get_env("CONDA_PREFIX");
    if (!env || !*env) {
        if (!prefix || !*prefix) return NULL;
        env = path_basename(prefix);
    }
    VarVal vars[8]; int nv = 0;
    vadd(vars, &nv, "environment", env);
    vadd(vars, &nv, "symbol", cfg_str("conda", "symbol"));
    vadd(vars, &nv, "style", cfg_str("conda", "style"));
    Frag *f = frag_new(); render_mod_fmt(f, "conda", vars, nv); return f;
}
static Frag *render_nix_shell(void) {
    const char *in = get_env("IN_NIX_SHELL");
    const char *name = get_env("name");
    if ((!in || !*in) && (!name || !*name)) return NULL;
    const char *state = "";
    if (in && !strcmp(in, "pure")) state = cfg_str("nix_shell", "pure_msg");
    else if (in && !strcmp(in, "impure")) state = cfg_str("nix_shell", "impure_msg");
    else state = cfg_str("nix_shell", "unknown_msg");
    VarVal vars[8]; int nv = 0;
    vadd(vars, &nv, "symbol", cfg_str("nix_shell", "symbol"));
    vadd(vars, &nv, "state", state);
    vadd(vars, &nv, "name", (name && *name) ? name : "");
    vadd(vars, &nv, "style", cfg_str("nix_shell", "style"));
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
static Frag *render_git_module(const char *mod) {
    GitInfo *g = git_info(g_cwd);
    if (!g->is_repo) return NULL;
    VarVal vars[32]; int nv = 0;
    vadd(vars, &nv, "style", cfg_str(mod, "style"));
    if (!strcmp(mod, "git_branch")) {
        if (!g->branch[0]) return NULL;
        const char *branch = g->branch;
        if (cfg_bool("git_branch", "only_attached", 0) && g->is_detached) return NULL;
        char brbuf[256];
        i64 tl = cfg_int("git_branch", "truncation_length", 9223372036854775807LL);
        usize bl = strlen(branch);
        if (tl >= 0 && (u64)tl < bl) {
            char sbuf[256]; int so = 0;
            const char *ts = cfg_str("git_branch", "truncation_symbol");
            usize tsl = strlen(ts);
            usize keep = (usize)tl;
            if (tsl + keep >= sizeof(brbuf)) keep = sizeof(brbuf) - tsl - 1;
            memcpy(sbuf, ts, tsl); so = (int)tsl;
            while (keep > 0 && bl > 0) {
                usize k = bl - 1;
                while (k > 0 && ((u8)branch[k] & 0xC0) == 0x80) k--;
                bl = k; keep--;
            }
            usize cl = strlen(branch + bl);
            if ((usize)so + cl >= sizeof(sbuf)) cl = sizeof(sbuf) - (usize)so - 1;
            memcpy(sbuf + so, branch + bl, cl); sbuf[so + (int)cl] = 0;
            memcpy(brbuf, sbuf, strlen(sbuf) + 1);
        } else memcpy(brbuf, branch, bl + 1);
        vadd(vars, &nv, "branch", brbuf);
        vadd(vars, &nv, "symbol", cfg_str("git_branch", "symbol"));
        vadd(vars, &nv, "remote_branch", g->remote_branch);
        Frag *f = frag_new(); render_mod_fmt(f, mod, vars, nv); return f;
    }
    if (!strcmp(mod, "git_status")) {
        const char *sym_conf = cfg_str("git_status", "conflicted");
        const char *sym_del = cfg_str("git_status", "deleted");
        const char *sym_ren = cfg_str("git_status", "renamed");
        const char *sym_mod = cfg_str("git_status", "modified");
        const char *sym_staged = cfg_str("git_status", "staged");
        const char *sym_type = cfg_str("git_status", "typechanged");
        const char *sym_unt = cfg_str("git_status", "untracked");
        vadd(vars, &nv, "conflicted", g->conflicted ? sym_conf : "");
        vadd(vars, &nv, "deleted", g->deleted ? sym_del : "");
        vadd(vars, &nv, "renamed", g->renamed ? sym_ren : "");
        vadd(vars, &nv, "modified", g->modified ? sym_mod : "");
        vadd(vars, &nv, "staged", g->staged ? sym_staged : "");
        vadd(vars, &nv, "typechanged", g->typechanged ? sym_type : "");
        vadd(vars, &nv, "untracked", g->untracked ? sym_unt : "");
        vadd(vars, &nv, "stashed", g->stashed ? cfg_str("git_status", "stashed") : "");
        char all[128]; int ao = 0;
        #define APPEND_SYM(s) do { if ((s) && *(s)) { usize sl = strlen(s); if (ao + (int)sl < 120) { memcpy(all + ao, s, sl); ao += (int)sl; } } } while (0)
        if (g->conflicted) APPEND_SYM(sym_conf);
        if (g->deleted) APPEND_SYM(sym_del);
        if (g->renamed) APPEND_SYM(sym_ren);
        if (g->modified) APPEND_SYM(sym_mod);
        if (g->staged) APPEND_SYM(sym_staged);
        if (g->typechanged) APPEND_SYM(sym_type);
        if (g->untracked) APPEND_SYM(sym_unt);
        #undef APPEND_SYM
        all[ao] = 0;
        vadd(vars, &nv, "all_status", all);
        char ab[64]; int abo = 0;
        const char *ahead_sym = cfg_str("git_status", "ahead");
        const char *behind_sym = cfg_str("git_status", "behind");
        if (g->ahead > 0 && g->behind > 0) {
            const char *d = cfg_str("git_status", "diverged");
            usize dl = strlen(d); if (dl > 60) dl = 60; memcpy(ab, d, dl); abo = (int)dl;
        } else if (g->ahead > 0) {
            usize al = strlen(ahead_sym); memcpy(ab, ahead_sym, al); abo = (int)al;
            char b[16]; int bi = 0; int v = g->ahead; if (!v) b[bi++] = '0'; while (v) { b[bi++] = (char)('0' + v % 10); v /= 10; }
            while (bi) ab[abo++] = b[--bi];
        } else if (g->behind > 0) {
            usize bl = strlen(behind_sym); memcpy(ab, behind_sym, bl); abo = (int)bl;
            char b[16]; int bi = 0; int v = g->behind; if (!v) b[bi++] = '0'; while (v) { b[bi++] = (char)('0' + v % 10); v /= 10; }
            while (bi) ab[abo++] = b[--bi];
        } else if (g->stashed) {
            const char *s = cfg_str("git_status", "stashed"); usize sl = strlen(s); if (sl > 60) sl = 60; memcpy(ab, s, sl); abo = (int)sl;
        } else {
            const char *utd = cfg_str("git_status", "up_to_date"); usize ul = strlen(utd); if (ul > 60) ul = 60; memcpy(ab, utd, ul); abo = (int)ul;
        }
        ab[abo] = 0;
        vadd(vars, &nv, "ahead_behind", ab);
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
        vadd(vars, &nv, "tag", "");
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
        const char *when_s = cfg_get_any(sec, "when", NULL);
        if (when_s) {
            int wb;
            if (parse_bool(when_s, &wb)) { if (!wb) continue; }
            else if (*when_s) {
                CmdResult wr;
                if (run_command(when_s, NULL, timeout, &wr, 1) != 0 || wr.exit_code != 0) continue;
            }
        }
        int detect_ok = 1, has_detect = 0;
        const char *df = cfg_get_any(sec, "detect_files", NULL);
        const char *de = cfg_get_any(sec, "detect_extensions", NULL);
        const char *dfo = cfg_get_any(sec, "detect_folders", NULL);
        const char *denv = cfg_get_any(sec, "detect_env_vars", NULL);
        if (df && *df) { has_detect = 1; detect_ok = detect_ok && match_pattern_list(df, 0); }
        if (de && *de) { has_detect = 1; detect_ok = detect_ok && match_pattern_list(de, 1); }
        if (dfo && *dfo) { has_detect = 1; detect_ok = detect_ok && match_pattern_list(dfo, 2); }
        if (denv && *denv) { has_detect = 1; detect_ok = detect_ok && match_pattern_list(denv, 3); }
        if (!has_detect || !detect_ok) continue;
        const char *cmd = cfg_get_any(sec, "command", NULL);
        if (!cmd || !*cmd) continue;
        CmdResult res;
        int rc = run_command(cmd, NULL, timeout, &res, 1);
        char *outbuf = "";
        if (rc == 0 && res.out) {
            usize l = res.outlen;
            while (l > 0 && (res.out[l-1] == '\n' || res.out[l-1] == '\r')) l--;
            res.out[l] = 0;
            outbuf = res.out;
        }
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
        case 22: return render_env_simple("pixi", "PIXI_PROJECT_NAME", "project");
        case 23: {
            if (!get_env("DIRENV_FILE") || !*get_env("DIRENV_FILE")) return NULL;
            VarVal vars[8]; int nv = 0;
            vadd(vars, &nv, "symbol", cfg_str("direnv", "symbol"));
            vadd(vars, &nv, "style", cfg_str("direnv", "style"));
            vadd(vars, &nv, "loaded", "loaded");
            vadd(vars, &nv, "allowed", "allowed");
            Frag *f = frag_new(); render_mod_fmt(f, "direnv", vars, nv); return f;
        }
        case 24: return render_env_simple("spack", "SPACK_ENV", "environment");
        case 25: return render_env_simple("singularity", "SINGULARITY_NAME", "env");
        case 26: {
            if (!get_env("GUIX_ENVIRONMENT")) return NULL;
            VarVal vars[4]; int nv = 0;
            vadd(vars, &nv, "symbol", cfg_str("guix_shell", "symbol"));
            vadd(vars, &nv, "style", cfg_str("guix_shell", "style"));
            Frag *f = frag_new(); render_mod_fmt(f, "guix_shell", vars, nv); return f;
        }
        case 27: {
            const char *prof = get_env("AWS_PROFILE"); if (!prof || !*prof) prof = get_env("AWS_DEFAULT_PROFILE");
            const char *reg = get_env("AWS_REGION"); if (!reg || !*reg) reg = get_env("AWS_DEFAULT_REGION");
            const char *awsfile = get_env("AWS_CONFIG_FILE");
            int have_cfg = awsfile && *awsfile && file_exists(awsfile);
            if (!have_cfg) { char p[512]; path_join(p, sizeof(p), home_dir(), ".aws/config"); have_cfg = file_exists(p); }
            if (!have_cfg || ((!prof || !*prof) && (!reg || !*reg))) return NULL;
            VarVal vars[8]; int nv = 0;
            vadd(vars, &nv, "symbol", cfg_str("aws", "symbol"));
            vadd(vars, &nv, "style", cfg_str("aws", "style"));
            vadd(vars, &nv, "profile", prof ? prof : "");
            vadd(vars, &nv, "region", reg ? reg : "");
            vadd(vars, &nv, "duration", "");
            Frag *f = frag_new(); render_mod_fmt(f, "aws", vars, nv); return f;
        }
        case 28: {
            const char *acct = get_env("CLOUDSDK_CORE_ACCOUNT");
            const char *proj = get_env("CLOUDSDK_CORE_PROJECT");
            if ((!acct || !*acct) && (!proj || !*proj)) return NULL;
            VarVal vars[8]; int nv = 0;
            vadd(vars, &nv, "symbol", cfg_str("gcloud", "symbol"));
            vadd(vars, &nv, "style", cfg_str("gcloud", "style"));
            vadd(vars, &nv, "account", acct ? acct : "");
            vadd(vars, &nv, "domain", "");
            vadd(vars, &nv, "region", "");
            vadd(vars, &nv, "project", proj ? proj : "");
            Frag *f = frag_new(); render_mod_fmt(f, "gcloud", vars, nv); return f;
        }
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
        t->name = mod;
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

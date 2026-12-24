#include "minic.h"

int g_argc; char **g_argv; char **g_envp;
const char *g_exe_path = "starship";

static char g_exe_storage[1024];

const char *g_cwd = "";
const char *g_logical_cwd = "";
static char g_cwd_storage[1024];
static char g_logical_storage[1024];
i64 g_status = 0;
i64 g_cmd_duration = 0;
int g_jobs = 0;
int g_shlvl = 1;
int g_terminal_width = 80;
const char *g_keymap = "viins";
i64 g_pipestatus[16];
int g_pipestatus_n = 0;
int g_have_pipestatus = 0;
int g_arg_path_set = 0;
const char *g_module_only = NULL;
char *g_cmd_out_buf = NULL;
usize g_cmd_out_len = 0;

#include "assets.inc"
#include "mod_index.inc"

static int g_assets_fd = -2;
static void assets_open(void) {
    if (g_assets_fd != -2) return;
    g_assets_fd = -1;
    char p[1200];
    const char *envp = get_env("STARSHIP_FAST_ASSETS");
    if (envp && *envp) {
        g_assets_fd = (int)sys_openat(AT_FDCWD, envp, O_RDONLY, 0);
        if (g_assets_fd >= 0) return;
    }
    if (g_exe_path[0] == '/') {
        char dir[1024];
        if (path_dirname(g_exe_path, dir, sizeof(dir)) == 0) {
            path_join(p, sizeof(p), dir, "../data/assets.bin");
            g_assets_fd = (int)sys_openat(AT_FDCWD, p, O_RDONLY, 0);
            if (g_assets_fd < 0) {
                path_join(p, sizeof(p), dir, "data/assets.bin");
                g_assets_fd = (int)sys_openat(AT_FDCWD, p, O_RDONLY, 0);
            }
            if (g_assets_fd < 0) {
                path_join(p, sizeof(p), dir, "../assets.bin");
                g_assets_fd = (int)sys_openat(AT_FDCWD, p, O_RDONLY, 0);
            }
        }
    }
    if (g_assets_fd < 0) g_assets_fd = (int)sys_openat(AT_FDCWD, "/usr/share/starship-fast/assets.bin", O_RDONLY, 0);
    if (g_assets_fd < 0) g_assets_fd = (int)sys_openat(AT_FDCWD, "/usr/local/share/starship-fast/assets.bin", O_RDONLY, 0);
    if (g_assets_fd < 0) g_assets_fd = (int)sys_openat(AT_FDCWD, "data/assets.bin", O_RDONLY, 0);
}
static const char *g_asset_cache[ASSET_COUNT];
static usize g_asset_cache_len[ASSET_COUNT];
const char *asset_get_compressed(const char *name, usize *len) { (void)name; if (len) *len = 0; return NULL; }
const char *asset_get(const char *name, usize *len) {
    for (int i = 0; i < ASSET_COUNT; i++) {
        if (!strcmp(ASSETS[i].name, name)) {
            if (g_asset_cache[i]) { if (len) *len = g_asset_cache_len[i]; return g_asset_cache[i]; }
            assets_open();
            if (g_assets_fd < 0) { if (len) *len = 0; return NULL; }
            unsigned int clen = ASSETS[i].clen;
            char *cbuf = (char*)arena_alloc_raw(clen + 1);
            if (!cbuf) { if (len) *len = 0; return NULL; }
            sc3(SYS_lseek, g_assets_fd, (i64)ASSETS[i].off, 0);
            usize got = 0;
            while (got < clen) {
                i64 r = sys_read(g_assets_fd, cbuf + got, clen - got);
                if (r <= 0) break;
                got += (usize)r;
            }
            if (got != clen) { if (len) *len = 0; return NULL; }
            usize cap = ASSETS[i].rawlen ? ASSETS[i].rawlen + 1 : 512 * 1024;
            char *out = (char*)arena_alloc_raw(cap + 1);
            if (!out) { if (len) *len = 0; return NULL; }
            usize olen = 0;
            if (zlib_inflate((const u8*)cbuf, clen, (u8*)out, cap, &olen) != 0) { if (len) *len = 0; return NULL; }
            out[olen] = 0;
            g_asset_cache[i] = out; g_asset_cache_len[i] = olen;
            if (len) *len = olen;
            return out;
        }
    }
    if (len) *len = 0;
    return NULL;
}
void print_version(void) { sys_write(1, "starship 1.28.0\n", 17); }
static void print_help_to(int fd) {
    const char *h =
        "The cross-shell prompt for astronauts.\n\n"
        "Usage: starship <COMMAND>\n\n"
        "Commands:\n"
        "  bug-report    Create a pre-populated GitHub issue with information about your configuration\n"
        "  completions   Generate starship shell completions for your shell to stdout\n"
        "  config        Edit the starship configuration\n"
        "  explain       Explains the currently showing modules\n"
        "  init          Prints the shell function used to execute starship\n"
        "  module        Prints a specific prompt module\n"
        "  preset        Prints a preset config\n"
        "  print-config  Prints the computed starship configuration\n"
        "  prompt        Prints the full starship prompt\n"
        "  session       Generate random session key\n"
        "  statusline    Prints the statusline with a specific profile\n"
        "  timings       Prints timings of all active modules\n"
        "  toggle        Toggle a given starship module\n"
        "  help          Print this message or the help of the given subcommand(s)\n\n"
        "Options:\n"
        "  -h, --help     Print help\n"
        "  -V, --version  Print version\n";
    sys_write(fd, h, strlen(h));
}
void print_help(void) { print_help_to(1); }

/* ---------- option parsing ---------- */
typedef struct {
    int right, continuation;
    const char *profile;
    const char *path;
    const char *logical_path;
    i64 status, cmd_duration;
    int jobs;
    int shlvl;
    int has_shlvl;
    int width;
    const char *keymap;
    const char *pipestatus;
} PromptOpts;

static void opts_init(PromptOpts *o) {
    zero_mem(o, sizeof(*o));
    o->width = 80;
    o->keymap = "viins";
}
static const char *opt_value(int argc, char **argv, int *i, const char *arg, const char *name) {
    usize nl = strlen(name);
    if (!strncmp(arg, name, nl) && arg[nl] == '=') return arg + nl + 1;
    if (!strcmp(arg, name)) {
        if (*i + 1 < argc) { (*i)++; return argv[*i]; }
    }
    return NULL;
}
static int parse_prompt_opts(int argc, char **argv, int start, PromptOpts *o, int *out_idx) {
    int i = start;
    for (; i < argc; i++) {
        const char *a = argv[i];
        if (!strcmp(a, "--right")) { o->right = 1; continue; }
        if (!strcmp(a, "--continuation")) { o->continuation = 1; continue; }
        const char *v;
        if ((v = opt_value(argc, argv, &i, a, "--profile"))) { o->profile = v; continue; }
        if ((v = opt_value(argc, argv, &i, a, "--path")) || (v = opt_value(argc, argv, &i, a, "-p"))) { o->path = v; continue; }
        if ((v = opt_value(argc, argv, &i, a, "--logical-path")) || (v = opt_value(argc, argv, &i, a, "-P"))) { o->logical_path = v; continue; }
        if ((v = opt_value(argc, argv, &i, a, "--status")) || (v = opt_value(argc, argv, &i, a, "-s"))) { parse_int(v, &o->status); continue; }
        if ((v = opt_value(argc, argv, &i, a, "--cmd-duration")) || (v = opt_value(argc, argv, &i, a, "-d"))) { parse_int(v, &o->cmd_duration); continue; }
        if ((v = opt_value(argc, argv, &i, a, "--terminal-width")) || (v = opt_value(argc, argv, &i, a, "-w"))) { i64 w; if (parse_int(v, &w) && w > 0) o->width = (int)w; continue; }
        if ((v = opt_value(argc, argv, &i, a, "--keymap")) || (v = opt_value(argc, argv, &i, a, "-k"))) { o->keymap = v; continue; }
        if ((v = opt_value(argc, argv, &i, a, "--jobs")) || (v = opt_value(argc, argv, &i, a, "-j"))) { i64 j; if (parse_int(v, &j)) o->jobs = (int)j; continue; }
        if ((v = opt_value(argc, argv, &i, a, "--shlvl"))) { i64 s; if (parse_int(v, &s)) { o->shlvl = (int)s; o->has_shlvl = 1; } continue; }
        if ((v = opt_value(argc, argv, &i, a, "--pipestatus"))) { o->pipestatus = v; continue; }
        if (!strcmp(a, "-h") || !strcmp(a, "--help")) { print_help(); return -2; }
        /* positional or unknown: stop for module command */
        if (a[0] != '-') { if (out_idx) *out_idx = i; return 0; }
        if (out_idx) *out_idx = i;
        return 0;
    }
    if (out_idx) *out_idx = i;
    return 0;
}
static char g_pwd_buf[1024];
static void setup_context(const PromptOpts *o) {
    /* physical cwd */
    char cwd[1024];
    if (sys_getcwd(cwd, sizeof(cwd)) < 0) memcpy(cwd, "/", 2);
    if (o && o->path && *o->path) {
        if (o->path[0] == '/') {
            usize n = strlen(o->path); if (n >= sizeof(g_cwd_storage)) n = sizeof(g_cwd_storage) - 1;
            memcpy(g_cwd_storage, o->path, n); g_cwd_storage[n] = 0;
        } else {
            path_join(g_cwd_storage, sizeof(g_cwd_storage), cwd, o->path);
        }
    } else {
        usize n = strlen(cwd); if (n >= sizeof(g_cwd_storage)) n = sizeof(g_cwd_storage) - 1;
        memcpy(g_cwd_storage, cwd, n); g_cwd_storage[n] = 0;
    }
    /* strip trailing slash except root */
    usize cl = strlen(g_cwd_storage);
    while (cl > 1 && g_cwd_storage[cl-1] == '/') g_cwd_storage[--cl] = 0;
    g_cwd = g_cwd_storage;
    /* logical path */
    if (o && o->logical_path && *o->logical_path) {
        usize n = strlen(o->logical_path); if (n >= sizeof(g_logical_storage)) n = sizeof(g_logical_storage) - 1;
        memcpy(g_logical_storage, o->logical_path, n); g_logical_storage[n] = 0;
    } else {
        const char *pwd = env_lookup(g_envp, "PWD");
        if (pwd) {
            usize n = strlen(pwd); if (n >= sizeof(g_logical_storage)) n = sizeof(g_logical_storage) - 1;
            memcpy(g_logical_storage, pwd, n); g_logical_storage[n] = 0;
        } else {
            usize n = strlen(g_cwd_storage);
            memcpy(g_logical_storage, g_cwd_storage, n + 1);
        }
    }
    g_logical_cwd = g_logical_storage;
    (void)g_pwd_buf;
    if (o) {
        g_status = o->status;
        g_cmd_duration = o->cmd_duration;
        g_jobs = o->jobs;
        if (o->has_shlvl) g_shlvl = o->shlvl;
        else {
            const char *sh = get_env("SHLVL");
            i64 v;
            if (sh && parse_int(sh, &v)) g_shlvl = (int)v;
        }
        g_terminal_width = o->width;
        g_keymap = o->keymap ? o->keymap : "viins";
        if (o->pipestatus) {
            g_pipestatus_n = 0;
            const char *p = o->pipestatus;
            while (*p && g_pipestatus_n < 16) {
                while (*p == ' ' || *p == ',') p++;
                if (!*p) break;
                int neg = 0;
                if (*p == '-') { neg = 1; p++; }
                i64 v = 0; int any = 0;
                while (*p >= '0' && *p <= '9') { v = v * 10 + (*p - '0'); p++; any = 1; }
                if (any) { g_pipestatus[g_pipestatus_n++] = neg ? -v : v; }
                else break;
            }
            g_have_pipestatus = g_pipestatus_n > 0;
        }
    }
    modules_reset();
}

/* ---------- commands ---------- */
static void render_fmt_content(SB *out, const char *fmt) {
    FmtEnv env = { NULL, 0, prompt_resolve_cb, NULL };
    Frag total; frag_init(&total);
    format_to_frag(&total, fmt, &env, NULL);
    frag_flatten(&total, out);
}
static int fmt_has_fill(const char *fmt) {
    if (!fmt) return 0;
    const char *p = fmt;
    while ((p = strstr(p, "fill")) != NULL) {
        if (p > fmt && p[-1] == '$') return 1;
        if (p > fmt + 1 && p[-1] == '{' && p[-2] == '$') return 1;
        p += 4;
    }
    return 0;
}
static void render_fmt_with_fill(SB *out, const char *fmt) {
    if (!fmt || !*fmt) return;
    if (!fmt_has_fill(fmt) || cfg_bool("fill", "disabled", 0)) { render_fmt_content(out, fmt); return; }
    char measbuf[8192];
    SB meas; sb_init(&meas, measbuf, sizeof(measbuf));
    g_fill_mode = 0;
    render_fmt_content(&meas, fmt);
    /* locate sentinel and measure its line */
    isize si = -1;
    for (usize i = 0; i < meas.len; i++) if (meas.buf[i] == 1) { si = (isize)i; break; }
    int cells = g_terminal_width - 1;
    if (si >= 0) {
        usize s0 = (usize)si;
        while (s0 > 0 && meas.buf[s0-1] != '\n') s0--;
        usize e0 = (usize)si;
        while (e0 < meas.len && meas.buf[e0] != '\n') e0++;
        char saved = meas.buf[e0];
        meas.buf[e0] = 0;
        usize w = visible_width(meas.buf + s0);
        meas.buf[e0] = saved;
        cells = g_terminal_width - (int)w;
        if (cells < 1) cells = 1;
    }
    g_fill_count = cells;
    g_fill_mode = 1;
    render_fmt_content(out, fmt);
    g_fill_mode = 2;
}
int cmd_prompt(int argc, char **argv) {
    PromptOpts o; opts_init(&o);
    int idx = 0;
    parse_prompt_opts(argc, argv, 2, &o, &idx);
    setup_context(&o);
    config_load(NULL);
    g_wrap_ansi = 1;
    char stackbuf[4096];
    SB out; sb_init(&out, stackbuf, sizeof(stackbuf));
    const char *fmt;
    int is_left = 1, is_cont = 0;
    if (o.continuation) {
        is_left = 0; is_cont = 1;
        fmt = cfg_str("", "continuation_prompt");
    } else if (o.right) {
        is_left = 0;
        fmt = cfg_str("", "right_format");
    } else if (o.profile && *o.profile) {
        const char *pf = cfg_get_any("profiles", o.profile, NULL);
        if (!pf) {
            sys_write(1, ">", 1);
            return 0;
        }
        fmt = pf;
    } else {
        fmt = cfg_str("", "format");
    }
    int fish = !strcmp(star_shell(), "fish");
    if (is_left && fish) sb_puts(&out, "\x1b[J");
    if (is_left && cfg_bool("", "add_newline", 1)) sb_putc(&out, '\n');
    if (is_cont) {
        render_fmt_with_fill(&out, fmt);
    } else if (o.right) {
        render_fmt_with_fill(&out, fmt);
    } else if (fmt && *fmt) {
        if (fmt[0] == '$' && !strcmp(fmt, "$all")) {
            render_all_prompt(&out, 0, o.profile, NULL);
        } else {
            render_fmt_with_fill(&out, fmt);
        }
    }
    sb_flush_fd(&out, 1);
    return 0;
}

int cmd_module(int argc, char **argv) {
    PromptOpts o; opts_init(&o);
    int idx = 0;
    int rc = parse_prompt_opts(argc, argv, 2, &o, &idx);
    if (rc == -2) return 0;
    setup_context(&o);
    config_load(NULL);
    g_wrap_ansi = 1;
    /* check --list */
    for (int i = 2; i < argc; i++) {
        if (!strcmp(argv[i], "-l") || !strcmp(argv[i], "--list")) {
            usize len = 0;
            const char *d = asset_get("module-list", &len);
            if (d) sys_write(1, d, len);
            return 0;
        }
    }
    if (idx >= argc) {
        const char *err = "error: the following required arguments were not provided:\n  <NAME>\n";
        sys_write(2, err, strlen(err));
        return 2;
    }
    const char *name = argv[idx];
    if (!module_in_list(name) && strcmp(name, "custom") && strcmp(name, "env_var")) {
        char buf[256]; SB sb; sb_init(&sb, buf, sizeof(buf));
        sb_puts(&sb, "Error: Unknown module "); sb_puts(&sb, name);
        sb_puts(&sb, ". Use starship module --list to list out all supported modules\n");
        sb_flush_fd(&sb, 2);
        return 0;
    }
    usize len = 0;
    int rendered = 0;
    const char *s = render_module(name, NULL, g_cwd, &len, &rendered);
    if (len) sys_write(1, s, len);
    return 0;
}

static void timings_print(void) {
    /* sort g_timings descending by elapsed_ms, keep insertion order for ties */
    for (int i = 0; i < g_timing_count; i++) {
        for (int j = i + 1; j < g_timing_count; j++) {
            if (g_timings[j].elapsed_ms > g_timings[i].elapsed_ms) {
                ModuleTiming t = g_timings[i]; g_timings[i] = g_timings[j]; g_timings[j] = t;
            }
        }
    }
    char buf[256];
    SB sb; sb_init(&sb, buf, sizeof(buf));
    sb_puts(&sb, "\n Here are the timings of modules in your prompt (>=1ms or output):\n");
    for (int i = 0; i < g_timing_count; i++) {
        ModuleTiming *t = &g_timings[i];
        sb_puts(&sb, " ");
        sb_puts(&sb, t->name);
        int pad = 11 - (int)strlen(t->name);
        if (pad < 1) pad = 1;
        while (pad-- > 0) sb_putc(&sb, ' ');
        sb_puts(&sb, " -  ");
        if (t->elapsed_ms >= 1) { sb_putc(&sb, ' '); sb_int(&sb, t->elapsed_ms); sb_puts(&sb, "ms"); }
        else sb_puts(&sb, "<1ms");
        sb_puts(&sb, "  -   \"");
        const char *o = t->output ? t->output : "";
        for (usize k = 0; k < t->outlen; k++) {
            char ch = o[k];
            if (ch == '\n') sb_puts(&sb, "\\n");
            else if (ch == '\r') sb_puts(&sb, "\\r");
            else if (ch == '\t') sb_puts(&sb, "\\t");
            else if (ch == '\\') sb_puts(&sb, "\\\\");
            else if (ch == '"') sb_puts(&sb, "\\\"");
            else sb_putc(&sb, ch);
        }
        sb_puts(&sb, "\"\n");
    }
    sb_flush_fd(&sb, 1);
}
int cmd_timings(int argc, char **argv) {
    PromptOpts o; opts_init(&o);
    int idx = 0;
    parse_prompt_opts(argc, argv, 2, &o, &idx);
    setup_context(&o);
    config_load(NULL);
    g_wrap_ansi = 1;
    g_timing_enabled = 1;
    char stackbuf[4096];
    SB out; sb_init(&out, stackbuf, sizeof(stackbuf));
    const char *fmt = cfg_str("", "format");
    FmtEnv env = { NULL, 0, prompt_resolve_cb, NULL };
    Frag total; frag_init(&total);
    format_to_frag(&total, fmt, &env, NULL);
    frag_flatten(&total, &out);
    timings_print();
    return 0;
}
static const char *module_desc(const char *n) {
    if (!strcmp(n, "directory")) return "The current working directory";
    if (!strcmp(n, "character")) return "A character (usually an arrow) beside where the text is entered in your terminal";
    if (!strcmp(n, "git_branch")) return "The active branch of the current Git repo";
    if (!strcmp(n, "git_status")) return "Symbols representing the state of the current Git repo, filtered to your current directory";
    if (!strcmp(n, "git_state")) return "The current Git state";
    if (!strcmp(n, "git_commit")) return "The current Git commit hash";
    if (!strcmp(n, "git_metrics")) return "The current Git metrics";
    if (!strcmp(n, "package")) return "The package version of the current directory's project";
    if (!strcmp(n, "python")) return "The currently installed version of Python";
    if (!strcmp(n, "rust")) return "The currently installed version of Rust";
    if (!strcmp(n, "c")) return "The current C version";
    if (!strcmp(n, "cpp")) return "The current C++ version";
    if (!strcmp(n, "lua")) return "The current Lua version";
    if (!strcmp(n, "perl")) return "The current Perl version";
    if (!strcmp(n, "nodejs")) return "The current Node.js version";
    if (!strcmp(n, "golang")) return "The current Go version";
    if (!strcmp(n, "username")) return "The current user's username";
    if (!strcmp(n, "hostname")) return "The system hostname";
    if (!strcmp(n, "os")) return "The operating system";
    if (!strcmp(n, "shell")) return "The shell currently being used";
    if (!strcmp(n, "cmd_duration")) return "How long the last command took to execute";
    if (!strcmp(n, "status")) return "The status of the last command";
    if (!strcmp(n, "time")) return "The current time";
    if (!strcmp(n, "battery")) return "The current charge of the battery";
    if (!strcmp(n, "jobs")) return "The number of currently running jobs";
    if (!strcmp(n, "shlvl")) return "The current shell nesting level";
    if (!strcmp(n, "memory_usage")) return "The current memory usage";
    if (!strcmp(n, "conda")) return "The current conda environment";
    if (!strcmp(n, "nix_shell")) return "The current nix shell";
    if (!strcmp(n, "line_break")) return "A line break";
    if (!strcmp(n, "custom")) return "Custom modules";
    if (!strcmp(n, "env_var")) return "Environment variable values";
    return n;
}
int cmd_explain(int argc, char **argv) {
    PromptOpts o; opts_init(&o);
    int idx = 0;
    parse_prompt_opts(argc, argv, 2, &o, &idx);
    setup_context(&o);
    config_load(NULL);
    g_wrap_ansi = 1;
    typedef struct { char *buf; usize len; const char *name; usize width; } ExLine;
    static ExLine lines[128]; int nl = 0; usize maxw = 0;
    int noload = cfg_user_count() == 0;
    const short *ids = noload ? ALL_ON_IDS : ALL_IDS;
    int nids = noload ? ALL_ON_IDS_COUNT : ALL_IDS_COUNT;
    for (int i = 0; i < nids && nl < 128; i++) {
        int id = ids[i];
        const char *m = (id == 120) ? "custom" : (id == 121) ? "env_var" : module_name_id(id);
        if (!noload && id < 120 && cfg_bool(m, "disabled", 0)) continue;
        Frag *f = modules_render_frag_by_id(id, m);
        if (!f || frag_empty(f)) continue;
        SB mb; char stack[1024]; sb_init(&mb, stack, sizeof(stack));
        g_wrap_ansi = 1;
        frag_flatten(f, &mb);
        usize w = visible_width(mb.buf);
        if (w == 0) continue;
        ExLine *L = &lines[nl++];
        L->buf = xstrndup(mb.buf, mb.len); L->len = mb.len; L->name = m; L->width = w;
        if (w > maxw) maxw = w;
    }
    char outstack[4096];
    SB out; sb_init(&out, outstack, sizeof(outstack));
    sb_puts(&out, "\n Here's a breakdown of your prompt:\n");
    for (int i = 0; i < nl; i++) {
        ExLine *L = &lines[i];
        sb_puts(&out, " ");
        sb_putn(&out, L->buf, L->len);
        usize pad = maxw - L->width + 2;
        while (pad--) sb_putc(&out, ' ');
        sb_puts(&out, "-  ");
        sb_puts(&out, module_desc(L->name));
        sb_puts(&out, "\n");
    }
    sb_flush_fd(&out, 1);
    return 0;
}

/* patch default config text with user overrides for print-config */
static void print_default_config_patched(void) {
    usize dlen = 0;
    const char *def = asset_get("default-config", &dlen);
    if (!def) return;
    if (!config_loaded_user() || cfg_user_count() == 0) {
        sys_write(1, def, dlen);
        return;
    }
    /* For each line in default config, if section+key matches user override, replace value */
    char stackbuf[4096];
    SB out; sb_init(&out, stackbuf, sizeof(stackbuf));
    char section[256] = "";
    const char *p = def, *end = def + dlen;
    while (p < end) {
        const char *nl = p;
        while (nl < end && *nl != '\n') nl++;
        usize ll = (usize)(nl - p);
        if (ll > 0 && p[0] == '[' && p[1] != '[') {
            usize k = 1; usize so = 0;
            while (k < ll && p[k] != ']' && so < sizeof(section) - 1) section[so++] = p[k++];
            section[so] = 0;
        }
        int replaced = 0;
        if (ll > 0 && p[0] != '[') {
            /* parse key = value */
            usize ki = 0;
            while (ki < ll && p[ki] == ' ') ki++;
            usize ks = ki;
            while (ki < ll && p[ki] != '=' && p[ki] != ' ') ki++;
            usize ke = ki;
            if (ke > ks) {
                char key[128]; usize kl = ke - ks; if (kl >= sizeof(key)) kl = sizeof(key) - 1;
                memcpy(key, p + ks, kl); key[kl] = 0;
                for (int i = cfg_user_count() - 1; i >= 0; i--) {
                    CfgEntry *e = cfg_user_entry(i);
                    if (!strcmp(e->section, section) && !strcmp(e->key, key)) {
                        /* write key = value (quote string unless bool/int) */
                        sb_puts(&out, key);
                        sb_puts(&out, " = ");
                        int t = e->type;
                        if (t == 1 || t == 2) sb_puts(&out, e->val);
                        else {
                            sb_putc(&out, '"');
                            for (const char *q = e->val; *q; q++) {
                                if (*q == '"' || *q == '\\') sb_putc(&out, '\\');
                                if (*q == '\n') { sb_puts(&out, "\\n"); continue; }
                                sb_putc(&out, *q);
                            }
                            sb_putc(&out, '"');
                        }
                        sb_putc(&out, '\n');
                        replaced = 1; break;
                    }
                }
            }
        }
        if (!replaced) sb_putn(&out, p, ll), sb_putc(&out, '\n');
        p = (nl < end) ? nl + 1 : end;
    }
    /* append custom/env_var/palettes/profiles sections not in default config */
    for (int i = 0; i < cfg_user_count(); i++) {
        CfgEntry *e = cfg_user_entry(i);
        if (cstr_has_prefix(e->section, "custom.") || cstr_has_prefix(e->section, "env_var.") ||
            cstr_has_prefix(e->section, "palettes.") || cstr_has_prefix(e->section, "profiles.")) {
            /* append as minimal table per section once */
            int seen = 0;
            for (int j = 0; j < i; j++) if (!strcmp(cfg_user_entry(j)->section, e->section)) { seen = 1; break; }
            if (seen) continue;
            sb_puts(&out, "\n["); sb_puts(&out, e->section); sb_puts(&out, "]\n");
            for (int j = i; j < cfg_user_count(); j++) {
                CfgEntry *e2 = cfg_user_entry(j);
                if (strcmp(e2->section, e->section)) continue;
                sb_puts(&out, e2->key); sb_puts(&out, " = ");
                int t = e2->type;
                if (t == 1 || t == 2) sb_puts(&out, e2->val);
                else {
                    sb_putc(&out, '"');
                    for (const char *q = e2->val; *q; q++) { if (*q == '"' || *q == '\\') sb_putc(&out, '\\'); sb_putc(&out, *q); }
                    sb_putc(&out, '"');
                }
                sb_putc(&out, '\n');
            }
        }
    }
    sb_flush_fd(&out, 1);
}
int cmd_print_config(int argc, char **argv) {
    int is_default = 0; int start = 2;
    for (int i = 2; i < argc; i++) {
        if (!strcmp(argv[i], "-d") || !strcmp(argv[i], "--default")) is_default = 1;
        else if (argv[i][0] != '-') break;
    }
    (void)start;
    config_load(NULL);
    if (is_default) {
        usize dlen = 0;
        const char *def = asset_get("default-config", &dlen);
        if (def) sys_write(1, def, dlen);
        return 0;
    }
    print_default_config_patched();
    return 0;
}

static void write_asset_subst(const char *name, const char *from, const char *to) {
    usize len = 0;
    const char *d = asset_get(name, &len);
    if (!d) return;
    if (!from || !*from) { sys_write(1, d, len); return; }
    usize fl = strlen(from), tl = strlen(to);
    const char *p = d, *end = d + len;
    while (p < end) {
        const char *hit = strstr(p, from);
        if (!hit || hit >= end) { sys_write(1, p, (usize)(end - p)); break; }
        sys_write(1, p, (usize)(hit - p));
        sys_write(1, to, tl);
        p = hit + fl;
    }
    (void)tl;
}
int cmd_init(int argc, char **argv) {
    const char *shell = NULL; int full = 0;
    for (int i = 2; i < argc; i++) {
        if (!strcmp(argv[i], "--print-full-init")) full = 1;
        else if (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help")) { print_help(); return 0; }
        else if (argv[i][0] != '-') shell = argv[i];
    }
    if (!shell) { sys_write(2, "error: missing shell name\n", 26); return 2; }
    char assetname[64];
    SB nm; char nb[64]; sb_init(&nm, nb, sizeof(nb));
    sb_puts(&nm, full ? "initfull:" : "init:");
    sb_puts(&nm, shell);
    memcpy(assetname, nb, nm.len + 1);
    usize len = 0;
    if (!asset_get(assetname, &len)) {
        sb_clear(&nm);
        sys_write(2, "error: unsupported shell\n", 25);
        return 2;
    }
    write_asset_subst(assetname, "/usr/sbin/starship", g_exe_path);
    return 0;
}
int cmd_completions(int argc, char **argv) {
    const char *shell = NULL;
    for (int i = 2; i < argc; i++) {
        if (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help")) { print_help(); return 0; }
        else if (argv[i][0] != '-') shell = argv[i];
    }
    if (!shell) { sys_write(2, "error: missing shell\n", 21); return 2; }
    const char *name;
    if (!strcmp(shell, "nushell")) name = "completions:nushell";
    else if (!strcmp(shell, "nu")) name = "completions:nushell";
    else {
        static char nb[64];
        usize l = strlen(shell); if (l > 50) l = 50;
        memcpy(nb, "completions:", 12); memcpy(nb + 12, shell, l); nb[12 + l] = 0;
        name = nb;
    }
    usize len = 0;
    const char *d = asset_get(name, &len);
    if (!d || !len) { sys_write(2, "error: unsupported shell\n", 25); return 2; }
    sys_write(1, d, len);
    return 0;
}
int cmd_preset(int argc, char **argv) {
    int list = 0, force = 0;
    const char *name = NULL; const char *output = NULL;
    for (int i = 2; i < argc; i++) {
        const char *a = argv[i];
        if (!strcmp(a, "-l") || !strcmp(a, "--list")) list = 1;
        else if (!strcmp(a, "-f") || !strcmp(a, "--force")) force = 1;
        else if ((!strcmp(a, "-o") || !strcmp(a, "--output")) && i + 1 < argc) output = argv[++i];
        else if (!strncmp(a, "--output=", 9)) output = a + 9;
        else if (a[0] != '-') name = a;
    }
    (void)force;
    if (list || !name) {
        usize len = 0;
        const char *d = asset_get("preset-list", &len);
        if (d) sys_write(1, d, len);
        return 0;
    }
    char key[128]; int k = 0;
    const char *pre = "preset:";
    for (const char *p = pre; *p; p++) key[k++] = *p;
    for (const char *p = name; *p && k < 120; p++) key[k++] = *p;
    key[k] = 0;
    usize len = 0;
    const char *d = asset_get(key, &len);
    if (!d) {
        char buf[256]; SB sb; sb_init(&sb, buf, sizeof(buf));
        sb_puts(&sb, "error: invalid value '"); sb_puts(&sb, name); sb_puts(&sb, "' for '[NAME]'\n");
        sb_flush_fd(&sb, 2);
        return 2;
    }
    if (output) {
        i64 fd = sys_openat(AT_FDCWD, output, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd < 0) { sys_write(2, "error: cannot write output\n", 27); return 1; }
        sys_write((int)fd, d, len);
        sys_close((int)fd);
        return 0;
    }
    sys_write(1, d, len);
    return 0;
}
int cmd_session(int argc, char **argv) {
    (void)argc; (void)argv;
    const char *alphabet = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
    unsigned char rnd[16];
    i64 got = sys_getrandom(rnd, sizeof(rnd), 0);
    if (got < 0) {
        i64 t = now_ms();
        for (int i = 0; i < 16; i++) rnd[i] = (unsigned char)((t >> (i % 8)) ^ (i * 37 + (int)sc0(SYS_getpid)));
    }
    char key[20];
    for (int i = 0; i < 16; i++) key[i] = alphabet[rnd[i] % 62];
    key[16] = '\n';
    sys_write(1, key, 17);
    return 0;
}
int cmd_time(int argc, char **argv) {
    (void)argc; (void)argv;
    char buf[32]; int o = 0;
    i64 ms = now_ms();
    char b[24]; int bi = 0;
    if (!ms) b[bi++] = '0';
    while (ms) { b[bi++] = (char)('0' + ms % 10); ms /= 10; }
    while (bi) buf[o++] = b[--bi];
    buf[o++] = '\n';
    sys_write(1, buf, (usize)o);
    return 0;
}
int cmd_toggle(int argc, char **argv) {
    if (argc < 3) { sys_write(2, "error: missing module name\n", 27); return 2; }
    const char *name = argv[2];
    const char *key = argc >= 4 ? argv[3] : "disabled";
    const char *path = cfg_user_path();
    usize len = 0;
    char *text = read_file_cstr(path, 512 * 1024, &len);
    if (!text) {
        char msg[256]; SB sb; sb_init(&sb, msg, sizeof(msg));
        sb_puts(&sb, "Given module '"); sb_puts(&sb, name); sb_puts(&sb, "' not found in config file\n");
        sb_flush_fd(&sb, 2); return 0;
    }
    const char *target_sec = NULL; int found = 0;
    /* scan lines, track section */
    char section[256] = "";
    const char *p = text;
    const char *section_start = NULL;
    struct { const char *start; const char *end; } out_line = {0,0};
    const char *key_val_start = NULL, *key_val_end = NULL;
    int in_target = 0;
    while (*p) {
        const char *nl = strchr(p, '\n');
        usize ll = nl ? (usize)(nl - p) : strlen(p);
        const char *line = p;
        usize i = 0;
        while (i < ll && (line[i] == ' ' || line[i] == '\t')) i++;
        if (i < ll && line[i] == '[' && i + 1 < ll && line[i+1] != '[') {
            usize so = 0; usize k = i + 1;
            while (k < ll && line[k] != ']' && so < sizeof(section) - 1) section[so++] = line[k++];
            section[so] = 0;
            in_target = (!strcmp(section, name));
            if (in_target) section_start = line;
        } else if (in_target) {
            usize ks = i, ke = i;
            while (ke < ll && line[ke] != '=' && line[ke] != ' ' && line[ke] != '\t') ke++;
            if (ke > ks) {
                char ktmp[128]; usize kl = ke - ks; if (kl >= sizeof(ktmp)) kl = sizeof(ktmp) - 1;
                memcpy(ktmp, line + ks, kl); ktmp[kl] = 0;
                if (!strcmp(ktmp, key)) {
                    const char *v = line + ke;
                    while (v < line + ll && (*v == ' ' || *v == '\t' || *v == '=')) v++;
                    const char *ve = v; while (ve < line + ll) ve++;
                    key_val_start = v; key_val_end = ve; found = 1;
                    break;
                }
            }
        }
        if (!nl) break;
        p = nl + 1;
    }
    if (!found) {
        char msg[256]; SB sb; sb_init(&sb, msg, sizeof(msg));
        sb_puts(&sb, "Given module '"); sb_puts(&sb, name); sb_puts(&sb, "' not found in config file\n");
        sb_flush_fd(&sb, 2); return 0;
    }
    /* rebuild file replacing value true<->false */
    char outbuf[4096]; SB out; sb_init(&out, outbuf, sizeof(outbuf));
    /* find prev newline of key_val_start */
    const char *line_start = key_val_start;
    while (line_start > text && line_start[-1] != '\n') line_start--;
    sb_putn(&out, text, (usize)(key_val_start - text));
    int is_true = 0, is_false = 0;
    const char *v = key_val_start;
    while (v < key_val_end && (*v == ' ' || *v == '\t')) v++;
    if ((usize)(key_val_end - v) >= 4 && !strncmp(v, "true", 4)) is_true = 1;
    else if ((usize)(key_val_end - v) >= 5 && !strncmp(v, "false", 5)) is_false = 1;
    if (is_true) sb_puts(&out, "false");
    else if (is_false) sb_puts(&out, "true");
    else { sb_puts(&out, "true"); }
    usize rest = (usize)((text + len) - key_val_end);
    if (rest) sb_putn(&out, key_val_end, rest);
    (void)out_line; (void)target_sec; (void)section_start;
    i64 fd = sys_openat(AT_FDCWD, path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return 1;
    sys_write((int)fd, out.buf, out.len);
    sys_close((int)fd);
    return 0;
}
int cmd_statusline(int argc, char **argv) {
    PromptOpts o; opts_init(&o);
    parse_prompt_opts(argc, argv, 2, &o, NULL);
    /* provider argument ignored for now; render prompt */
    setup_context(&o);
    config_load(NULL);
    char stackbuf[4096];
    SB out; sb_init(&out, stackbuf, sizeof(stackbuf));
    const char *fmt = cfg_str("", "format");
    FmtEnv env = { NULL, 0, prompt_resolve_cb, NULL };
    Frag total; frag_init(&total);
    format_to_frag(&total, fmt, &env, NULL);
    g_wrap_ansi = 1;
    frag_flatten(&total, &out);
    sb_flush_fd(&out, 1);
    return 0;
}
int cmd_config(int argc, char **argv) {
    const char *path = cfg_user_path();
    if (argc >= 4) {
        /* set key value: append to config */
        const char *key = argv[2], *val = argv[3];
        usize len = 0;
        char *text = read_file_cstr(path, 512 * 1024, &len);
        char stackbuf[4096];
        SB out; sb_init(&out, stackbuf, sizeof(stackbuf));
        if (text) sb_puts(&out, text);
        if (out.len && out.buf[out.len-1] != '\n') sb_putc(&out, '\n');
        sb_puts(&out, key); sb_puts(&out, " = \""); sb_puts(&out, val); sb_puts(&out, "\"\n");
        i64 fd = sys_openat(AT_FDCWD, path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd < 0) return 1;
        sys_write((int)fd, out.buf, out.len);
        sys_close((int)fd);
        return 0;
    }
    if (argc >= 3) { sys_write(1, path, strlen(path)); sys_write(1, "\n", 1); return 0; }
    const char *ed = get_env("EDITOR");
    if (ed && *ed) {
        char cmd[1400];
        int n = 0;
        for (const char *p = ed; *p && n < 1300; p++) cmd[n++] = *p;
        cmd[n++] = ' ';
        for (const char *p = path; *p && n < 1390; p++) cmd[n++] = *p;
        cmd[n] = 0;
        CmdResult res;
        run_command(cmd, NULL, 30000, &res, 1);
        return 0;
    }
    sys_write(1, path, strlen(path)); sys_write(1, "\n", 1);
    return 0;
}
int cmd_bug_report(int argc, char **argv) {
    (void)argc; (void)argv;
    const char *t =
        "### Starship bug report\n\n"
        "#### Version\n\nstarship 1.28.0\n\n"
        "#### Shell\n\n" ;
    sys_write(1, t, strlen(t));
    sys_write(1, star_shell(), strlen(star_shell()));
    sys_write(1, "\n", 1);
    return 0;
}

int dispatch(int argc, char **argv) {
    if (argc < 2) { print_help_to(2); return 2; }
    const char *cmd = argv[1];
    if (!strcmp(cmd, "--version") || !strcmp(cmd, "-V") || !strcmp(cmd, "version")) { print_version(); return 0; }
    if (!strcmp(cmd, "--help") || !strcmp(cmd, "-h") || !strcmp(cmd, "help")) { print_help(); return 0; }
    if (!strcmp(cmd, "prompt")) return cmd_prompt(argc, argv);
    if (!strcmp(cmd, "module")) return cmd_module(argc, argv);
    if (!strcmp(cmd, "timings")) return cmd_timings(argc, argv);
    if (!strcmp(cmd, "explain")) return cmd_explain(argc, argv);
    if (!strcmp(cmd, "print-config")) return cmd_print_config(argc, argv);
    if (!strcmp(cmd, "init")) return cmd_init(argc, argv);
    if (!strcmp(cmd, "completions")) return cmd_completions(argc, argv);
    if (!strcmp(cmd, "preset")) return cmd_preset(argc, argv);
    if (!strcmp(cmd, "session")) return cmd_session(argc, argv);
    if (!strcmp(cmd, "toggle")) return cmd_toggle(argc, argv);
    if (!strcmp(cmd, "statusline")) return cmd_statusline(argc, argv);
    if (!strcmp(cmd, "time")) return cmd_time(argc, argv);
    if (!strcmp(cmd, "config")) return cmd_config(argc, argv);
    if (!strcmp(cmd, "bug-report")) return cmd_bug_report(argc, argv);
    char buf[256]; SB sb; sb_init(&sb, buf, sizeof(buf));
    sb_puts(&sb, "error: unrecognized subcommand '"); sb_puts(&sb, cmd); sb_puts(&sb, "'\n");
    sb_flush_fd(&sb, 2);
    return 2;
}

int cmain(long *sp) {
    g_argc = (int)sp[0];
    g_argv = (char**)&sp[1];
    g_envp = g_argv + g_argc + 1;
    i64 r = sys_readlink("/proc/self/exe", g_exe_storage, sizeof(g_exe_storage) - 1);
    if (r > 0) { g_exe_storage[r] = 0; g_exe_path = g_exe_storage; }
    return dispatch(g_argc, g_argv);
}

#include "minic.h"

struct pollfd { int fd; short events; short revents; };

const char *find_in_path(const char *name, char *out, usize cap) {
    if (!name || !*name) return NULL;
    if (strchr(name, '/')) {
        if (sys_faccessat(name, X_OK) == 0) {
            usize n = strlen(name); if (n >= cap) return NULL;
            memcpy(out, name, n + 1); return out;
        }
        return NULL;
    }
    const char *path = get_env("PATH");
    if (!path) path = "/usr/local/bin:/usr/bin:/bin";
    const char *p = path;
    while (1) {
        const char *e = strchr(p, ':');
        usize plen = e ? (usize)(e - p) : strlen(p);
        char full[1024];
        usize nl = strlen(name);
        if (plen == 0) {
            if (nl + 3 > sizeof(full)) { if (!e) break; p = e + 1; continue; }
            full[0] = '.'; full[1] = '/';
            memcpy(full + 2, name, nl + 1);
        } else {
            if (plen + 1 + nl + 1 > sizeof(full)) { if (!e) break; p = e + 1; continue; }
            memcpy(full, p, plen);
            full[plen] = '/';
            memcpy(full + plen + 1, name, nl + 1);
        }
        struct statx st;
        if (sys_statx(full, &st) == 0 && (st.mode & S_IFMT) == S_IFREG && (st.mode & 0111)) {
            usize n = strlen(full);
            if (n < cap) { memcpy(out, full, n + 1); return out; }
        }
        if (!e) break;
        p = e + 1;
    }
    return NULL;
}

int split_argv(const char *cmd, char *buf, usize bufsz, char **argv, int maxargv) {
    usize n = strlen(cmd);
    if (n + 1 > bufsz) return 0;
    memcpy(buf, cmd, n + 1);
    int argc = 0;
    char *p = buf;
    while (*p && argc < maxargv - 1) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;
        if (*p == '\'' || *p == '"') {
            char q = *p++;
            argv[argc++] = p;
            while (*p && *p != q) p++;
            if (*p) *p++ = 0;
        } else {
            argv[argc++] = p;
            while (*p && *p != ' ' && *p != '\t') p++;
            if (*p) *p++ = 0;
        }
    }
    argv[argc] = NULL;
    return argc;
}

int spawn_capture_ex(char *const argv[], int timeout_ms, CmdResult *res, int merge_err) {
    zero_mem(res, sizeof(*res));
    res->exit_code = -1;
    int pfd[2];
    if (sys_pipe2(pfd, O_CLOEXEC) != 0) return -1;
    long pid = sc6(SYS_clone, 17 /*SIGCHLD*/, 0, 0, 0, 0, 0);
    if (pid == 0) {
        /* child */
        sys_close(pfd[0]);
        i64 dn = sys_openat(AT_FDCWD, "/dev/null", O_RDONLY, 0);
        if (dn >= 0) { sc3(SYS_dup2, dn, 0, 0); if (dn != 0) sys_close((int)dn); }
        sc3(SYS_dup2, pfd[1], 1, 0);
        if (merge_err) sc3(SYS_dup2, pfd[1], 2, 0);
        else {
            i64 de = sys_openat(AT_FDCWD, "/dev/null", O_WRONLY, 0);
            if (de >= 0) { sc3(SYS_dup2, de, 2, 0); if (de != 2) sys_close((int)de); }
        }
        if (pfd[1] != 1) sys_close(pfd[1]);
        sc3(SYS_execve, (i64)argv[0], (i64)argv, (i64)g_envp);
        sc1(SYS_exit_group, 127);
        for (;;) {}
    }
    sys_close(pfd[1]);
    if (pid < 0) { sys_close(pfd[0]); res->exec_failed = 1; return -1; }
    usize cap = 4096, len = 0;
    char *buf = (char*)arena_alloc(cap);
    if (!buf) { sys_close(pfd[0]); return -1; }
    i64 start = now_ms();
    int fdopen = 1;
    while (fdopen) {
        struct pollfd pf = { pfd[0], 1 /*POLLIN*/, 0 };
        int rem = timeout_ms;
        i64 el = now_ms() - start;
        if (timeout_ms > 0) {
            rem = (int)(timeout_ms - el);
            if (rem <= 0) { res->timed_out = 1; break; }
        }
        int pr = (int)sys_poll(&pf, 1, rem);
        if (pr < 0) { if (pr == -EINTR) continue; break; }
        if (pr == 0) { res->timed_out = 1; break; }
        if (len + 2048 > cap) {
            usize ncap = cap * 2;
            char *nb = (char*)arena_alloc(ncap);
            if (!nb) break;
            memcpy(nb, buf, len); buf = nb; cap = ncap;
        }
        i64 r = sys_read(pfd[0], buf + len, cap - len - 1);
        if (r < 0) { if (r == -EINTR) continue; break; }
        if (r == 0) { fdopen = 0; break; }
        len += (usize)r;
    }
    sys_close(pfd[0]);
    int status = 0;
    struct rusage ru;
    if (res->timed_out) {
        sys_kill(pid, 9);
        sys_wait4(pid, &status, 0, &ru);
    } else {
        /* drain remaining maybe */
        while (1) {
            i64 r = sys_wait4(pid, &status, 1 /*WNOHANG*/, &ru);
            if (r == pid) break;
            if (r == 0) {
                struct timespec ts = { 0, 200000 };
                /* nanosleep syscall 35 */
                sc2(35, (i64)&ts, 0);
                if (now_ms() - start > (timeout_ms > 0 ? timeout_ms + 200 : 60000)) { sys_kill(pid, 9); sys_wait4(pid, &status, 0, &ru); break; }
                continue;
            }
            break;
        }
    }
    if ((status & 0x7f) == 0) res->exit_code = (status >> 8) & 0xff;
    else res->exit_code = 128 + (status & 0x7f);
    buf[len] = 0;
    res->out = buf; res->outlen = len;
    return 0;
}
int spawn_interactive(char *const argv[]) {
    long pid = sc6(SYS_clone, 17 /*SIGCHLD*/, 0, 0, 0, 0, 0);
    if (pid == 0) {
        sc3(SYS_execve, (i64)argv[0], (i64)argv, (i64)g_envp);
        sc1(SYS_exit_group, 127);
        for (;;) {}
    }
    if (pid < 0) return -1;
    int status = 0;
    struct rusage ru;
    for (;;) {
        i64 r = sys_wait4(pid, &status, 0, &ru);
        if (r == pid) break;
        if (r < 0 && r != -EINTR) break;
    }
    return status;
}
int spawn_capture(char *const argv[], int timeout_ms, CmdResult *res) {
    return spawn_capture_ex(argv, timeout_ms, res, 0);
}

int run_command(const char *cmd, char *const *envp, int timeout_ms, CmdResult *res, int with_shell) {
    (void)envp;
    if (with_shell) {
        char *argv[5];
        argv[0] = (char*)"/bin/sh";
        argv[1] = (char*)"-c";
        argv[2] = (char*)cmd;
        argv[3] = NULL;
        return spawn_capture(argv, timeout_ms, res);
    }
    char buf[2048];
    char *argv[128];
    int n = split_argv(cmd, buf, sizeof(buf), argv, 128);
    if (n <= 0) { zero_mem(res, sizeof(*res)); res->exit_code = -1; return -1; }
    /* resolve first arg in PATH if needed */
    char resolved[1024];
    if (!strchr(argv[0], '/')) {
        const char *fp = find_in_path(argv[0], resolved, sizeof(resolved));
        if (!fp) { zero_mem(res, sizeof(*res)); res->exit_code = 127; res->exec_failed = 1; return -1; }
        argv[0] = resolved;
    }
    return spawn_capture(argv, timeout_ms, res);
}
int command_output(const char *cmd, char *buf, usize cap, int timeout_ms) {
    CmdResult r;
    if (run_command(cmd, NULL, timeout_ms, &r, 1) != 0) { if (cap) buf[0] = 0; return -1; }
    usize n = r.outlen < cap - 1 ? r.outlen : cap - 1;
    if (n) memcpy(buf, r.out, n);
    buf[n] = 0;
    while (n > 0 && (buf[n-1] == '\n' || buf[n-1] == '\r' || buf[n-1] == ' ')) buf[--n] = 0;
    return 0;
}

/* ---------- tiny cache ---------- */
static char g_cache_dir[1024];
static int g_cache_dir_init = 0;
static char g_cache_slash[1024];
const char *cache_dir(void) {
    if (g_cache_dir_init) return g_cache_dir;
    g_cache_dir_init = 1;
    g_cache_dir[0] = 0;
    const char *v = get_env("STARSHIP_FAST_CACHE");
    int ok = -1;
    if (v && *v) {
        usize n = strlen(v); if (n >= sizeof(g_cache_dir)) n = sizeof(g_cache_dir) - 1;
        memcpy(g_cache_dir, v, n); g_cache_dir[n] = 0;
        ok = 0;
    } else {
        const char *xdg = get_env("XDG_CACHE_HOME");
        if (xdg && *xdg) ok = path_join(g_cache_dir, sizeof(g_cache_dir), xdg, "starship-fast");
        else {
            const char *h = get_env("HOME");
            if (h && *h) ok = path_join(g_cache_dir, sizeof(g_cache_dir), h, ".cache/starship-fast");
            else {
                const char *t = get_env("TMPDIR");
                if (!t || !*t) t = "/tmp";
                ok = path_join(g_cache_dir, sizeof(g_cache_dir), t, "starship-fast-cache");
            }
        }
    }
    if (ok != 0 || !g_cache_dir[0]) {
        const char *fb = "/tmp/starship-fast-cache";
        usize n = strlen(fb); if (n >= sizeof(g_cache_dir)) n = sizeof(g_cache_dir) - 1;
        memcpy(g_cache_dir, fb, n); g_cache_dir[n] = 0;
    }
    return g_cache_dir;
}
static int mkdir_p(const char *path) {
    char tmp[1024];
    usize n = strlen(path);
    if (n >= sizeof(tmp)) return -1;
    memcpy(tmp, path, n + 1);
    for (usize i = 1; i < n; i++) {
        if (tmp[i] == '/') {
            tmp[i] = 0;
            sc2(SYS_mkdir, (i64)tmp, 0700);
            tmp[i] = '/';
        }
    }
    i64 r = sc2(SYS_mkdir, (i64)tmp, 0700);
    if (r < 0 && r != -17 /*EEXIST*/) return -1;
    return 0;
}
int cache_build_path(const char *key, char *out, usize cap, int ensure_dir) {
    const char *dir = cache_dir();
    if (ensure_dir) { if (mkdir_p(dir) != 0) return -1; }
    u64 h = hash64(key);
    int n = 0;
    if (cap < 32) return -1;
    for (const char *p = dir; *p && n < (int)cap - 26; p++) out[n++] = *p;
    out[n++] = '/';
    out[n++] = 'v'; out[n++] = '-';
    char hex[20]; int hn = 0; u64 x = h;
    const char *hd = "0123456789abcdef";
    if (!x) hex[hn++] = '0';
    while (x) { hex[hn++] = hd[x & 15]; x >>= 4; }
    while (hn) out[n++] = hex[--hn];
    out[n++] = '.'; out[n++] = 'c'; out[n] = 0;
    return 0;
}
int cache_get(const char *key, char *val, usize cap) {
    const char *dir = cache_dir();
    u64 h = hash64(key);
    int n = 0;
    for (const char *p = dir; *p && n < 1000; p++) g_cache_slash[n++] = *p;
    g_cache_slash[n++] = '/';
    g_cache_slash[n++] = 'v'; g_cache_slash[n++] = '-';
    char hex[20]; int hn = 0; u64 x = h;
    const char *hd = "0123456789abcdef";
    if (!x) hex[hn++] = '0';
    while (x) { hex[hn++] = hd[x & 15]; x >>= 4; }
    while (hn) g_cache_slash[n++] = hex[--hn];
    const char *suf = ".c";
    for (const char *p = suf; *p; p++) g_cache_slash[n++] = *p;
    g_cache_slash[n] = 0;
    usize len = 0;
    char *text = read_file_cstr(g_cache_slash, 8192, &len);
    if (!text) return 0;
    const char *nl = strchr(text, '\n');
    if (!nl) return 0;
    usize klen = strlen(key);
    if ((usize)(nl - text) != klen || memcmp(text, key, klen) != 0) return 0;
    const char *v = nl + 1;
    const char *nl2 = strchr(v, '\n');
    usize vlen = nl2 ? (usize)(nl2 - v) : strlen(v);
    if (vlen >= cap) vlen = cap - 1;
    memcpy(val, v, vlen); val[vlen] = 0;
    return 1;
}
int cache_put(const char *key, const char *val) {
    const char *dir = cache_dir();
    if (mkdir_p(dir) != 0) return -1;
    u64 h = hash64(key);
    int n = 0;
    for (const char *p = dir; *p && n < 1000; p++) g_cache_slash[n++] = *p;
    g_cache_slash[n++] = '/';
    g_cache_slash[n++] = 'v'; g_cache_slash[n++] = '-';
    char hex[20]; int hn = 0; u64 x = h;
    const char *hd = "0123456789abcdef";
    if (!x) hex[hn++] = '0';
    while (x) { hex[hn++] = hd[x & 15]; x >>= 4; }
    while (hn) g_cache_slash[n++] = hex[--hn];
    const char *suf = ".c";
    for (const char *p = suf; *p; p++) g_cache_slash[n++] = *p;
    g_cache_slash[n] = 0;
    i64 fd = sys_openat(AT_FDCWD, g_cache_slash, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) return -1;
    sys_write((int)fd, key, strlen(key));
    sys_write((int)fd, "\n", 1);
    sys_write((int)fd, val, strlen(val));
    sys_write((int)fd, "\n", 1);
    sys_close((int)fd);
    return 0;
}

int command_version(const char *name, const char *cmd_fmt, char *ver_out, usize cap) {
    (void)name;
    char cmd[512];
    usize n = strlen(cmd_fmt);
    if (n >= sizeof(cmd)) return 0;
    memcpy(cmd, cmd_fmt, n + 1);
    /* find executable part */
    char exe[256]; int ei = 0;
    for (const char *p = cmd; *p && *p != ' ' && ei < 240; p++) exe[ei++] = *p;
    exe[ei] = 0;
    char resolved[1024];
    if (!find_in_path(exe, resolved, sizeof(resolved))) return 0;
    struct statx st;
    if (sys_statx(resolved, &st) != 0) return 0;
    char key[1400];
    int kn = 0;
    const char *pre = "ver|";
    for (const char *p = pre; *p; p++) key[kn++] = *p;
    for (const char *p = cmd_fmt; *p && kn < 1200; p++) key[kn++] = *p;
    key[kn++] = '|';
    char nums[80]; int nn = 0;
    u64 vals[4] = { st.ino, (u64)st.mtime.sec, (u64)st.mtime.nsec, (u64)st.size };
    for (int vi = 0; vi < 4; vi++) {
        char t[24]; int ti = 0; u64 v = vals[vi];
        if (!v) t[ti++] = '0';
        while (v) { t[ti++] = (char)('0' + v % 10); v /= 10; }
        while (ti && nn < 70) nums[nn++] = t[--ti];
        nums[nn++] = ',';
    }
    for (int i = 0; i < nn && kn < 1390; i++) key[kn++] = nums[i];
    key[kn] = 0;
    if (cache_get(key, ver_out, cap)) return 1;
    CmdResult res;
    char vbuf[2048];
    char *vargv[128];
    int vn = split_argv(cmd_fmt, vbuf, sizeof(vbuf), vargv, 128);
    int vres = -1;
    if (vn > 0) {
        if (!strchr(vargv[0], '/')) {
            char vp[1024];
            const char *fp = find_in_path(vargv[0], vp, sizeof(vp));
            if (fp) { vargv[0] = resolved; }
        }
        i64 cto = cfg_int("", "command_timeout", 500);
        if (cto < 1) cto = 1;
        if (cto > 600000) cto = 600000;
        vres = spawn_capture_ex(vargv, (int)cto, &res, 1);
    }
    if (vres == 0 && res.outlen > 0) {
        /* extract first version-like token: digits[.digits]+ */
        char *o = res.out;
        char found[128]; usize fl = 0;
        for (usize i = 0; i < res.outlen && fl == 0; i++) {
            if (o[i] >= '0' && o[i] <= '9') {
                usize j = i; int dots = 0;
                while (j < res.outlen && ((o[j] >= '0' && o[j] <= '9') || o[j] == '.')) {
                    if (o[j] == '.') dots++;
                    j++;
                }
                while (j > i && o[j-1] == '.') { j--; dots--; }
                if (dots > 0) {
                    usize l = j - i; if (l >= sizeof(found)) l = sizeof(found) - 1;
                    memcpy(found, o + i, l); found[l] = 0; fl = l;
                    break;
                }
                i = j;
            }
        }
        if (fl) {
            memcpy(ver_out, found, fl + 1);
            cache_put(key, ver_out);
            return 1;
        }
    }
    /* fallback: cache empty? no */
    if (cap) ver_out[0] = 0;
    return 0;
}

#ifndef MINIC_H
#define MINIC_H
/* Freestanding C runtime header for starship-fast (Linux x86_64, raw syscalls). */
typedef unsigned char u8;
typedef signed char i8;
typedef unsigned short u16;
typedef short i16;
typedef unsigned int u32;
typedef int i32;
typedef unsigned long u64;
typedef long i64;
typedef u64 usize;
typedef i64 isize;
#define NULL ((void*)0)
#define true 1
#define false 0
typedef int bool;

void *memset(void *d, int c, usize n);
static inline void zero_mem(void *p, usize n) { memset(p, 0, n); }

/* ---------- syscalls ---------- */
static inline i64 sc6(i64 n, i64 a, i64 b, i64 c, i64 d, i64 e, i64 f) {
    i64 r;
    register i64 r10 __asm__("r10") = d;
    register i64 r8 __asm__("r8") = e;
    register i64 r9 __asm__("r9") = f;
    __asm__ volatile("syscall" : "=a"(r) : "a"(n), "D"(a), "S"(b), "d"(c),
                     "r"(r10), "r"(r8), "r"(r9) : "rcx", "r11", "memory");
    return r;
}
static inline i64 sc0(i64 n) { return sc6(n,0,0,0,0,0,0); }
static inline i64 sc1(i64 n, i64 a) { return sc6(n,a,0,0,0,0,0); }
static inline i64 sc2(i64 n, i64 a, i64 b) { return sc6(n,a,b,0,0,0,0); }
static inline i64 sc3(i64 n, i64 a, i64 b, i64 c) { return sc6(n,a,b,c,0,0,0); }
static inline i64 sc4(i64 n, i64 a, i64 b, i64 c, i64 d) { return sc6(n,a,b,c,d,0,0); }
static inline i64 sc5(i64 n, i64 a, i64 b, i64 c, i64 d, i64 e) { return sc6(n,a,b,c,d,e,0); }

#define SYS_read 0
#define SYS_write 1
#define SYS_openat 257
#define SYS_close 3
#define SYS_lseek 8
#define SYS_mmap 9
#define SYS_munmap 11
#define SYS_getpid 39
#define SYS_getuid 102
#define SYS_geteuid 107
#define SYS_getgid 104
#define SYS_getegid 108
#define SYS_getppid 110
#define SYS_clone 56
#define SYS_execve 59
#define SYS_exit 60
#define SYS_exit_group 231
#define SYS_fstat 5
#define SYS_newfstatat 262
#define SYS_wait4 61
#define SYS_kill 62
#define SYS_uname 63
#define SYS_fcntl 72
#define SYS_getcwd 79
#define SYS_readlink 89
#define SYS_readlinkat 267
#define SYS_getdents64 217
#define SYS_clock_gettime 228
#define SYS_statx 332
#define SYS_pipe2 293
#define SYS_poll 7
#define SYS_getrandom 318
#define SYS_rt_sigaction 13
#define SYS_faccessat2 439
#define SYS_ioctl 16
#define SYS_dup2 33
#define SYS_mkdir 83
#define SYS_rename 82
#define SYS_unlink 87

#define AT_FDCWD (-100)
#define AT_SYMLINK_NOFOLLOW 0x100
#define AT_EACCESS 0x200
#define STATX_BASIC_STATS 0x7ff
#define STATX_TYPE 0x1
#define STATX_MODE 0x2
#define STATX_NLINK 0x4
#define STATX_UID 0x8
#define STATX_GID 0x10
#define STATX_ATIME 0x20
#define STATX_MTIME 0x40
#define STATX_CTIME 0x80
#define STATX_INO 0x100
#define STATX_SIZE 0x200

#define O_RDONLY 0
#define O_WRONLY 1
#define O_RDWR 2
#define O_CREAT 0100
#define O_EXCL 0200
#define O_TRUNC 01000
#define O_APPEND 02000
#define O_DIRECTORY 0200000
#define O_NOFOLLOW 0400000
#define O_CLOEXEC 02000000
#define O_NONBLOCK 04000

#define F_OK 0
#define R_OK 4
#define X_OK 1
#define W_OK 2

#define EINTR 4
#define ENOENT 2
#define EACCES 13
#define EPIPE 32
#define EAGAIN 11
#define ECHILD 10

struct timespec { i64 sec; i64 nsec; };
struct kstat {
    u64 st_dev, st_ino, st_nlink;
    u32 st_mode, st_uid, st_gid;
    u32 __pad0;
    u64 st_rdev;
    i64 st_size, st_blksize, st_blocks;
    struct timespec st_atim, st_mtim, st_ctim;
    i64 __unused[3];
};
struct timeval { i64 sec; i64 usec; };
struct rusage {
    struct timeval utime;
    struct timeval stime;
    i64 maxrss, ixrss, idrss, isrss, minflt, majflt, nswap, inblock, oublock, msgsnd, msgrcv, nsignals, nvcsw, nivcsw;
};
struct statx_timestamp { i64 sec; u32 nsec; i32 reserved; };
struct statx {
    u32 mask, blksize;
    u64 attributes;
    u32 nlink, uid, gid;
    u16 mode, spare0;
    u64 ino, size, blocks, attributes_mask;
    struct statx_timestamp atime, btime, ctime, mtime;
    u32 rdev_major, rdev_minor, dev_major, dev_minor;
    u64 mnt_id;
    u32 dio_mem_align, dio_offset_align;
    u64 subvol;
    u32 atomic_write_unit_min, atomic_write_unit_max;
    u32 atomic_write_segments_max;
    u32 dio_read_offset_align;
    u64 spare3[9];
};
struct linux_dirent64 { u64 ino; i64 off; u16 reclen; u8 type; char name[]; };

#define S_IFMT 0170000
#define S_IFDIR 0040000
#define S_IFREG 0100000
#define S_IFLNK 0120000

static inline i64 sys_write(int fd, const void *buf, usize n) { return sc3(SYS_write, fd, (i64)buf, (i64)n); }
static inline i64 sys_read(int fd, void *buf, usize n) { return sc3(SYS_read, fd, (i64)buf, (i64)n); }
static inline i64 sys_openat(int dirfd, const char *path, int flags, int mode) { return sc4(SYS_openat, dirfd, (i64)path, flags, mode); }
static inline int sys_close(int fd) { return (int)sc1(SYS_close, fd); }
static inline i64 sys_readlink(const char *p, char *buf, usize n) { return sc3(SYS_readlink, (i64)p, (i64)buf, (i64)n); }
static inline i64 sys_getcwd(char *buf, usize n) { return sc2(SYS_getcwd, (i64)buf, (i64)n); }
static inline i64 sys_statx(const char *path, struct statx *st) {
    return sc5(SYS_statx, AT_FDCWD, (i64)path, 0, STATX_BASIC_STATS, (i64)st);
}
static inline i64 sys_lstatx(const char *path, struct statx *st) {
    return sc5(SYS_statx, AT_FDCWD, (i64)path, AT_SYMLINK_NOFOLLOW, STATX_BASIC_STATS, (i64)st);
}
static inline i64 sys_kstat(const char *path, struct kstat *st) {
    return sc4(SYS_newfstatat, AT_FDCWD, (i64)path, (i64)st, 0);
}
static inline i64 sys_lkstat(const char *path, struct kstat *st) {
    return sc4(SYS_newfstatat, AT_FDCWD, (i64)path, (i64)st, AT_SYMLINK_NOFOLLOW);
}
static inline i64 sys_fstat(int fd, struct kstat *st) {
    return sc2(SYS_fstat, fd, (i64)st);
}
static inline i64 sys_fstatat(int dirfd, const char *name, struct kstat *st, int flags) {
    return sc4(SYS_newfstatat, dirfd, (i64)name, (i64)st, flags);
}
static inline i64 sys_readlinkat(int dirfd, const char *name, char *buf, usize n) {
    return sc4(SYS_readlinkat, dirfd, (i64)name, (i64)buf, (i64)n);
}
static inline int sys_faccessat(const char *path, int mode) { return (int)sc4(SYS_faccessat2, AT_FDCWD, (i64)path, mode, AT_EACCESS); }
static inline i64 sys_getdents64(int fd, void *buf, usize n) { return sc3(SYS_getdents64, fd, (i64)buf, (i64)n); }
static inline i64 sys_pipe2(int *fds, int flags) { return sc2(SYS_pipe2, (i64)fds, flags); }
static inline i64 sys_kill(i64 pid, int sig) { return sc2(SYS_kill, pid, sig); }
static inline i64 sys_wait4(i64 pid, int *status, int options, struct rusage *ru) { return sc4(SYS_wait4, pid, (i64)status, options, (i64)ru); }
static inline i64 sys_clock_gettime(int clk, struct timespec *ts) { return sc2(SYS_clock_gettime, clk, (i64)ts); }
static inline i64 sys_getrandom(void *buf, usize n, unsigned flags) { return sc3(SYS_getrandom, (i64)buf, (i64)n, flags); }
static inline i64 sys_poll(void *fds, u64 nfds, int timeout) { return sc3(SYS_poll, (i64)fds, nfds, timeout); }
static inline i64 sys_mmap_anon(usize len) {
    return sc6(SYS_mmap, 0, (i64)len, 3 /*RW*/, 0x22 /*PRIVATE|ANON*/, -1, 0);
}
static inline i64 sys_brk(void *addr) { return sc1(12, (i64)addr); }

/* runtime helpers (util.c) */
void *memcpy(void *d, const void *s, usize n);
void *memmove(void *d, const void *s, usize n);
int memcmp(const void *a, const void *b, usize n);
usize strlen(const char *s);
int strcmp(const char *a, const char *b);
int strncmp(const char *a, const char *b, usize n);
const char *strchr(const char *s, int c);
const char *strstr(const char *h, const char *n);
static inline usize cstr_len(const char *s) { return strlen(s); }

/* allocator */
void *arena_alloc(usize n);
void *xmalloc(usize n);
char *xstrdup(const char *s);
char *xstrndup(const char *s, usize n);

/* dynamic string builder */
typedef struct {
    char *buf;
    usize len;
    usize cap;
    int fixed;   /* if 1 buf is caller stack buffer, can't free */
    int err;
} SB;
void sb_init(SB *sb, char *stackbuf, usize cap);
void sb_reserve(SB *sb, usize extra);
void sb_putc(SB *sb, char c);
void sb_putmem(SB *sb, const void *p, usize n);
void sb_puts(SB *sb, const char *s);
void sb_putn(SB *sb, const char *s, usize n);
void sb_int(SB *sb, i64 v);
void sb_uint_hex(SB *sb, u64 v, int minwidth);
void sb_flush_fd(SB *sb, int fd);
void sb_clear(SB *sb);

/* small utilities */
int cstr_has_suffix(const char *s, const char *suf);
int cstr_has_prefix(const char *s, const char *pre);
int path_join(char *out, usize cap, const char *a, const char *b);
const char *path_basename(const char *p);
int path_dirname(const char *p, char *out, usize cap);
void basename_into(const char *p, char *out, usize cap);
int canonicalize_rel(char *out, usize cap, const char *in);
char *get_env(const char *name);
int env_is_set(const char *name);
int file_exists(const char *path);
int dir_exists(const char *path);
i64 file_size(const char *path);
int read_file_alloc(const char *path, char **out, usize *outlen, usize maxlen);
char *read_file_cstr(const char *path, usize maxlen, usize *outlen);
char *home_dir(void);
const char *star_shell(void);
int utf8_width(const char *s, usize *bytes);
usize visible_width(const char *s);
void truncate_visible(SB *sb, const char *s, usize maxw);
int parse_int(const char *s, i64 *out);
int parse_bool(const char *s, int *out);
u64 hash64(const char *s);
i64 now_ms(void);
void set_var(char *const *envp, char *name, char *val);
const char *env_lookup(char *const *envp, const char *name);

/* config */
typedef struct {
    char *section; /* owned string */
    char *key;
    char *val;
    int type;      /* 0=string, 1=bool, 2=int, 3=array(lines), 4=table */
} CfgEntry;

void config_load(const char *path);
const char *cfg_str(const char *section, const char *key);
i64 cfg_int(const char *section, const char *key, i64 def);
int cfg_bool(const char *section, const char *key, int def);
/* returns newline separated list or NULL */
const char *cfg_list(const char *section, const char *key);
int cfg_has(const char *section, const char *key);
extern char *g_starship_config_path;
const char *cfg_user_path(void);
int config_loaded_user(void);
/* iterate user sections/keys */
int cfg_user_count(void);
int cfg_section_count(void);
const char *cfg_section_name(int i);
CfgEntry *cfg_user_entry(int i);
const char *cfg_get_any(const char *section, const char *key, int *type);
/* generated defaults */
const char *def_global_str(const char *key);
i64 def_global_int(const char *key, i64 d);
int def_global_bool(const char *key, int d);
const char *def_mod_str(const char *mod, const char *key);
i64 def_mod_int(const char *mod, const char *key, i64 d);
int def_mod_bool(const char *mod, const char *key, int d);
int def_mod_exists(const char *mod);
const char *def_mod_list(const char *mod, const char *key);
int module_in_list(const char *mod);
int module_kind(const char *mod);
int module_index(const char *mod);
const char *module_name_id(int id);
int module_kind_id(int id);
int module_disabled_default_id(int id);
int module_detect_mask_id(int id);
const char *module_hot_id(int id, int field);
void *arena_alloc_raw(usize n);
usize arena_used(void);
const char *module_hot(const char *mod, const char *key);

/* format engine */
typedef struct {
    u32 attrs;
    u8 fg_kind, bg_kind; /* 0 none, 1 basic 0-15, 2 ansi256, 3 rgb */
    u32 fg, bg;
} Style;
typedef struct { usize off, len; Style style; } Run;
typedef struct {
    char *data;
    usize dlen, dcap;
    Run *runs;
    int nruns, rcap;
} Frag;

typedef struct { const char *name; const char *plain; const Frag *frag; } VarVal;
struct FmtEnv;
typedef Frag *(*FmtResolveFn)(void *ud, const char *name);
typedef struct FmtEnv {
    VarVal *vars;
    int nvars;
    FmtResolveFn resolve;
    void *ud;
} FmtEnv;

extern int g_wrap_ansi;
extern int g_fill_mode;
extern int g_fill_count;
void style_none(Style *s);
int style_eq(const Style *a, const Style *b);
int style_parse_str(const char *spec, Style *out);
void style_emit_prefix(SB *sb, const Style *st, const Style *from, int *wrote);
void style_transition(SB *out, const Style *from, const Style *to);
void frag_init(Frag *f);
Frag *frag_new(void);
void frag_append(Frag *f, const Style *st, const char *s, usize n);
void frag_append_str(Frag *f, const Style *st, const char *s);
void frag_append_frag(Frag *dst, const Frag *src);
int frag_empty(const Frag *f);
void frag_flatten(const Frag *f, SB *out);
void format_to_frag(Frag *out, const char *fmt, FmtEnv *env, const Style *cur);
Frag *format_string_frag(const char *fmt, FmtEnv *env);
const char *format_style_spec(const char *spec, usize len, FmtEnv *env, char *buf, usize cap);
void module_format_to_frag(Frag *out, const char *fmt, VarVal *vars, int nvars, FmtEnv *outer_env);

/* modules */
typedef struct {
    const char *name;
    int rendered;
    i64 elapsed_ms;
    char *output;
    usize outlen;
} ModuleTiming;
void modules_reset(void);
Frag *prompt_resolve_cb(void *ud, const char *name);
Frag *make_fill_frag(int cells, int sentinel);
Frag *modules_render_frag(const char *mod);
Frag *modules_render_frag_by_id(int id, const char *mod);
/* render module by name, returns pointer into internal buffer, length */
const char *render_module(const char *name, const char *arg, const char *path, usize *outlen, int *rendered);
void render_all_prompt(SB *out, int mode /*0=left,1=right,2=profile*/, const char *profile, const char *arg);
extern const char *g_cwd;
extern const char *g_logical_cwd;
extern i64 g_status;
extern i64 g_cmd_duration;
extern int g_jobs;
extern int g_shlvl;
extern int g_terminal_width;
extern const char *g_keymap;
extern i64 g_pipestatus[16];
extern int g_pipestatus_n;
extern int g_have_pipestatus;
extern int g_arg_path_set;
extern int g_status_invalid;
extern int g_dur_invalid;
extern ModuleTiming g_timings[128];
extern int g_timing_count;
extern int g_timing_enabled;
extern const char *g_module_only;
extern char *g_cmd_out_buf;
extern usize g_cmd_out_len;

/* cli */
int cmd_prompt(int argc, char **argv);
int cmd_module(int argc, char **argv);
int cmd_timings(int argc, char **argv);
int cmd_explain(int argc, char **argv);
int cmd_print_config(int argc, char **argv);
int cmd_init(int argc, char **argv);
int cmd_completions(int argc, char **argv);
int cmd_preset(int argc, char **argv);
int cmd_session(int argc, char **argv);
int cmd_toggle(int argc, char **argv);
int cmd_statusline(int argc, char **argv);
int cmd_time(int argc, char **argv);
int cmd_config(int argc, char **argv);
int cmd_bug_report(int argc, char **argv);
void print_help(void);
void print_version(void);
int dispatch(int argc, char **argv);
extern int g_argc; extern char **g_argv; extern char **g_envp;
extern const char *g_exe_path;

/* assets */
const char *asset_get(const char *name, usize *len);
const char *asset_get_compressed(const char *name, usize *len);
void asset_list_init(void);

/* spawn/exec */
typedef struct {
    char *out;
    usize outlen;
    int exit_code;
    int timed_out;
    int exec_failed;
} CmdResult;
int run_command(const char *cmd, char *const *envp, int timeout_ms, CmdResult *res, int with_shell);
int spawn_capture(char *const argv[], int timeout_ms, CmdResult *res);
int spawn_interactive(char *const argv[]);
int spawn_capture_ex(char *const argv[], int timeout_ms, CmdResult *res, int merge_err);
int split_argv(const char *cmd, char *buf, usize bufsz, char **argv, int maxargv);
const char *find_in_path(const char *name, char *out, usize cap);
char *which_cacheable(const char *name, char *path_out, usize cap);
int cache_get(const char *key, char *val, usize cap);
int cache_build_path(const char *key, char *out, usize cap, int ensure_dir);
int cache_put(const char *key, const char *val);
const char *cache_dir(void);
int command_output(const char *cmd, char *buf, usize cap, int timeout_ms);
int command_version(const char *name, const char *cmd_fmt, char *ver_out, usize cap);

/* git */
typedef struct {
    int is_repo;
    int is_bare;
    int has_upstream;
    char root[1024];
    char branch[256];
    char remote_name[128];
    char remote_branch[256];
    char commit[64];
    char tag[64];
    char state[64];
    int prog_cur, prog_tot;
    int staged, modified, untracked, conflicted, deleted, renamed, stashed, typechanged;
    int worktree_added, worktree_deleted, worktree_modified, worktree_typechanged;
    int index_added, index_deleted, index_modified, index_typechanged;
    int ahead, behind;
    char status_code[8];
    int status_all;
    char all_status[128];
    int duration_secs;
    int has_duration;
    int duration_id;
    int is_detached;
} GitInfo;
void git_reset(void);
void sha1_hex_buf(const void *data, usize len, char out[41]);
int zlib_inflate(const u8 *in, usize inlen, u8 *out, usize outcap, usize *outlen);
GitInfo *git_info(const char *path);

#endif

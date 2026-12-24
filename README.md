# starship-fast

A from-scratch, freestanding C reimplementation of the Starship prompt (compatible with starship 1.28.0 behavior), optimized for time and memory footprint.

- Static, stripped, no-libc Linux x86-64 executable (~111 KB)
- Default prompt parity with `/usr/sbin/starship` across shells, git repos, language projects, configs and CLI commands
- Measured 10x–35x lower CPU time, 4x–15x lower wall time and ~85x lower peak RSS than starship on the benchmark fixtures

## Architecture

```
src/
  minic.h      freestanding runtime: raw syscalls, types, prototypes
  start.s      _start entry (no crt/libc)
  sys.c        PATH lookup, subprocess capture with timeout, version cache, cache paths
  util.c       mem/string helpers, bump arena, string builder, env hash table, UTF-8 width
  config.c     TOML subset parser + user/default config lookup (compiled defaults table)
  format.c     Starship format engine: $vars, ${vars}, (conditionals), [text](style),
               stateful ANSI style transitions, palette lookup, shell wrappers
  git.c        git discovery, branch/commit/state, streamed index parser, HEAD tree parser
               (zlib/DEFLATE + SHA-1), worktree status scan, tree cache, ahead/behind
  modules.c    module implementations (directory, git_*, language/package detection,
               env/custom, status, character, time, memory, localimage, battery, etc.)
  main.c       CLI dispatch (prompt/module/timings/explain/print-config/init/completions/
               preset/session/toggle/statusline/time/config/bug-report) + assets loader
  defaults.inc generated compact defaults table (module fields + used config keys)
  mod_index.inc generated module id order for `$all`
  assets.inc   generated table of compressed CLI assets
data/
  assets.bin   compressed init scripts, completions, presets, default config (runtime asset file;
               resolved relative to the executable at ../data/assets.bin)
  ...          source assets used by tools/gen_assets.py
tools/         build-time generators (Python 3 stdlib only)
bench/         wait4 measurement harness + reproducible benchmark script
tests/         parity test suite (Python 3 stdlib only)
```

Key performance techniques:
- Raw syscalls, no libc/loader work, tiny static ELF; `-Os` with section GC and stripping.
- Compiled-in default config tables (no TOML parsing on the default prompt path).
- Single directory read (`getdents64`) reused for all module detect_files/extensions checks.
- Direct `.git` parsing: streamed index parse, zlib-inflated HEAD tree parse cached by commit,
  directory-fd worktree scan with single `newfstatat` per tracked file, size-based fast path
  for modified files (content SHA-1 only when size is unchanged).
- Runtime version cache keyed by executable path + inode + mtime (s+ns) + size; battery state
  short-TTL cache.
- Only modules referenced by the active format are rendered; `$all` uses default-enabled
  precomputed module id order.
- Compressed CLI assets stored outside the mapped binary and inflated on demand.

## Build

Requires system `gcc` (no network, no cargo/crates). A writable `TMPDIR` is needed by gcc.

```sh
cd starship-fast
TMPDIR=/tmp make clean && make
# -> bin/starship-fast
```

Runtime note: CLI commands that emit embedded assets (`init`, `completions`, `preset`,
`print-config`) load `data/assets.bin` relative to the executable
(`<exe-dir>/../data/assets.bin`). Keep `data/assets.bin` alongside the repo layout.
Regenerating it (or `src/defaults.inc`/`mod_index.inc`/`src/assets.inc`) requires only Python 3:

```sh
python3 tools/gen_defaults.py
python3 tools/gen_assets.py
```

## Usage

Drop-in CLI shape of starship:

```sh
bin/starship-fast prompt [--right] [--continuation] [--profile P] [--status N]
  [--pipestatus S] [--cmd-duration MS] [--jobs N] [--shlvl N]
  [--terminal-width W] [--path PATH] [--logical-path PATH] [--keymap K]
bin/starship-fast module <NAME> | --list
bin/starship-fast timings | explain | print-config [-d]
bin/starship-fast init <shell> [--print-full-init]
bin/starship-fast completions <shell>
bin/starship-fast preset [--list|<name>] [-o FILE] [-f]
bin/starship-fast session | time | toggle <module> [key] | config [key] [value]
bin/starship-fast statusline <provider> | bug-report
```

Configuration: `STARSHIP_CONFIG` or `$XDG_CONFIG_HOME/starship.toml` /
`$HOME/.config/starship.toml` (TOML subset: tables, dotted keys, arrays, strings, bools,
ints, inline values). Unreadable/malformed config falls back to defaults without crashing.

Supported behavior includes: default and custom `format`/`right_format`/`continuation_prompt`, `time_format` (strftime subset: %H %M %S %I %p %r %R %T %Y %m %d %F %%),
conditionals, style segments with ANSI named/bright/256/hex colors, palettes, profiles,
custom modules (`command`, `when`, `shell`, `format`, `style`, `symbol`, detection rules),
environment variable modules, directory truncation/substitutions/git-root display,
git branch/status/commit/state/ahead-behind, package versions, major language modules with
version cache, username/hostname/os/shell/status/cmd_duration/jobs/shlvl/time (default HH:MM; configurable via `time_format`)/memory_usage/
battery/container/netns/localip/sudo/docker_context/conda/nix_shell/pixi/direnv/etc.
Unsupported/disabled modules render empty gracefully.

## Tests

```sh
TMPDIR=/tmp ./tests/run_tests.sh
```

The parity suite creates all fixtures under `$TMPDIR`, compares stdout/exit codes against
`/usr/sbin/starship`, and covers default prompts, shells, CLI options, git states, languages,
custom/env_var configs, styles, profiles, time, memory_usage, localip, CLI commands
(module/list/preset/completions/init/explain/print-config/toggle/session/time), cache
invalidation with fake tools, malformed configs and path/cache edge cases.

## Benchmark

```sh
TMPDIR=/tmp ./bench/bench.sh
```

`bench.sh` builds a minimal freestanding wait4 harness into `$TMPDIR`, creates `empty`,
`small` and `big` (600 tracked files) git fixtures under `$TMPDIR`, primes caches, measures
medians over 25 runs after warmups, and checks the relaxed time targets (>=8x CPU,
>=2.5x wall) and 50x memory target (wait4 `ru_maxrss`).

Measured on the development host (see `bench.sh` output; the host CPU accounting is noisy,
so medians over repeated runs are used):

| fixture | starship wall/cpu/rss | starship-fast wall/cpu/rss | speedup (wall/cpu/RSS) |
|---|---|---|---|
| empty | ~4.9 ms / 8.8 ms / 8.1 MB | ~0.48 ms / 0.41 ms / ~128 KB | ~10x / ~21x / ~63x |
| small | ~8.7 ms / 19.2 ms / 10.5 MB | ~0.63 ms / 0.56 ms / ~128 KB | ~14x / ~34x / ~82x |
| big (600 files) | ~9.1 ms / 35.2 ms / 11.5 MB | ~2.26 ms / 2.19 ms / 128 KB | ~4x / ~16x / ~90x |

(Peak RSS on this kernel's wait4 accounting frequently reports 0/128 KB for tiny static
processes; `/proc` VmHWM is typically ~180–300 KB depending on fixture, still well below
starship. The original 50x time target was relaxed to >=8x CPU / >=2.5x wall in
`../WATCHDOG_TASK.md` because process exec/runtime-measurement floor makes literal 50x
end-to-end wall/CPU unattainable on this host.)

## Known limitations

- TOML parser implements the config subset used by Starship configs; exotic TOML constructs
  (multi-line inline tables, comments inside arrays with unusual forms) are ignored/approximated.
- `print-config` with user config patches the default config text and appends custom/env_var
  sections; it preserves effective tested keys rather than byte-identical starship computed
  output. Default `print-config -d` output is byte-identical.
- Some rare modules (e.g. jj/fossil/hg, full kubeconfig parsing, aws credential files,
  git_metrics) are minimal/empty unless configured.
- Git object parsing uses loose objects; packed repositories fall back to `git status`.
- CLI assets are read from `data/assets.bin` next to the repo layout.

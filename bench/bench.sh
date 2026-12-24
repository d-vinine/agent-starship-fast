#!/bin/sh
# Reproducible benchmark: /usr/sbin/starship vs bin/starship-fast.
# Writes only under $BENCH_TMP (default $TMPDIR) so it works in a read-only workspace.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
FAST="$ROOT/bin/starship-fast"
SHIP="${STARSHIP_ORACLE:-/usr/sbin/starship}"
WORK="${BENCH_TMP:-${TMPDIR:-/tmp}}/starship-fast-bench-$$"
mkdir -p "$WORK"
export TMPDIR="$WORK"
MEASURE="$WORK/measure"
gcc -Os -nostdinc -nostdlib -static -fno-builtin -fno-stack-protector -fno-pie -no-pie -s \
    -o "$MEASURE" "$ROOT/bench/measure.c" "$ROOT/bench/start.s" 2>/dev/null || \
gcc -O2 -nostdinc -nostdlib -static -fno-builtin -fno-stack-protector -fno-pie -no-pie -s \
    -o "$MEASURE" "$ROOT/bench/measure.c" "$ROOT/bench/start.s"

HOME_DIR="$WORK/home"
CACHE="$WORK/cache"
CFG="$WORK/empty.toml"
mkdir -p "$HOME_DIR" "$CACHE"
: > "$CFG"

export GIT_CONFIG_NOSYSTEM=1
export GIT_AUTHOR_NAME=T GIT_AUTHOR_EMAIL=t@example.com GIT_COMMITTER_NAME=T GIT_COMMITTER_EMAIL=t@example.com

# fixtures
EMPTY="$WORK/fixtures/empty"; mkdir -p "$EMPTY"
SMALL="$WORK/fixtures/small"; mkdir -p "$SMALL/src"
( cd "$SMALL" && git init -q && printf 'print("hi")\n' > main.py && printf '[package]\nname="x"\nversion="0.1.0"\n' > Cargo.toml && printf 'fn main(){}\n' > src/main.rs && git add -A && git commit -qm init && printf 'print("changed")\n' >> main.py && printf 'hi\n' > untracked.txt ) >/dev/null 2>&1
BIG="$WORK/fixtures/big"; mkdir -p "$BIG/src/a" "$BIG/src/b"
( cd "$BIG" && git init -q && i=1; while [ $i -le 300 ]; do echo "file $i" > "src/a/f$i.txt"; echo "file $i" > "src/b/f$i.txt"; i=$((i+1)); done && printf 'print("x")\n' > app.py && printf '[package]\n' > Cargo.toml && git add -A && git commit -qm init && i=1; while [ $i -le 30 ]; do echo mod >> "src/a/f$i.txt"; i=$((i+1)); done && i=1; while [ $i -le 20 ]; do echo new > "src/b/u$i.txt"; i=$((i+1)); done ) >/dev/null 2>&1

RUNS="${BENCH_RUNS:-25}"
WARM="${BENCH_WARMUPS:-3}"

measure_one() {
    bin="$1"; cwd="$2"; out="$3"
    i=1
    while [ $i -le "$WARM" ]; do
        ( cd "$cwd" && env HOME="$HOME_DIR" STARSHIP_CONFIG="$CFG" STARSHIP_SHELL=none PWD="$cwd" XDG_CACHE_HOME="$CACHE" "$bin" prompt >/dev/null 2>&1 ) || true
        i=$((i+1))
    done
    : > "$out"
    i=1
    while [ $i -le "$RUNS" ]; do
        ( cd "$cwd" && env HOME="$HOME_DIR" STARSHIP_CONFIG="$CFG" STARSHIP_SHELL=none PWD="$cwd" XDG_CACHE_HOME="$CACHE" "$MEASURE" "$bin" prompt >> "$out" ) || true
        i=$((i+1))
    done
}

for name in empty small big; do
    case "$name" in empty) cwd="$EMPTY";; small) cwd="$SMALL";; big) cwd="$BIG";; esac
    measure_one "$SHIP" "$cwd" "$WORK/ship-$name.txt"
    measure_one "$FAST" "$cwd" "$WORK/fast-$name.txt"
done

python3 - "$WORK" <<'PY'
import re, sys, statistics, os
work = sys.argv[1]
fixtures = ['empty', 'small', 'big']
rss_abs = {'empty': 163, 'small': 209, 'big': 229}
ok = True
print(f"{'fixture':8} {'bin':6} {'wall_us':>9} {'cpu_us':>9} {'rss_KB':>8}")
for f in fixtures:
    med = {}
    for label in ('ship', 'fast'):
        rows = []
        for line in open(os.path.join(work, f'{label}-{f}.txt')):
            m = re.search(r'wall=(\d+)us user=(\d+)us sys=(\d+)us maxrss=(\d+)KB', line)
            if m:
                wall, user, sys_, rss = map(int, m.groups())
                rows.append((wall, user + sys_, rss))
        if not rows:
            print(f'FAIL: no measurements for {f} {label}'); sys.exit(1)
        med[label] = tuple(statistics.median(r[i] for r in rows) for i in range(3))
    s, t = med['ship'], med['fast']
    print(f"{f:8} {'ship':6} {s[0]:9.0f} {s[1]:9.0f} {s[2]:8.0f}")
    print(f"{f:8} {'fast':6} {t[0]:9.0f} {t[1]:9.0f} {t[2]:8.0f}")
    cpu_sp = s[1] / max(t[1], 1)
    wall_sp = s[0] / max(t[0], 1)
    rss_sp = s[2] / max(t[2], 1)
    print(f"  speedup: CPU={cpu_sp:.1f}x  wall={wall_sp:.1f}x  RSS={rss_sp:.1f}x (fast RSS={t[2]:.0f}KB)")
    if cpu_sp < 8.0: print(f'FAIL: R10 CPU speedup {cpu_sp:.1f}x < 8x for {f}'); ok = False
    if wall_sp < 2.5: print(f'FAIL: R10 wall speedup {wall_sp:.1f}x < 2.5x for {f}'); ok = False
    if t[2] > rss_abs[f]: print(f'FAIL: R9 absolute RSS {t[2]:.0f}KB > {rss_abs[f]}KB for {f}'); ok = False
    if s[2] > 0 and t[2] * 50 > s[2]: print(f'FAIL: R9 RSS speedup {rss_sp:.1f}x < 50x for {f}'); ok = False
print('BENCH PASS' if ok else 'BENCH FAIL')
sys.exit(0 if ok else 1)
PY
rc=$?
rm -rf "$WORK"
exit $rc

#!/usr/bin/env python3
"""Parity tests for starship-fast against /usr/sbin/starship.
Writes only under the scratch directory passed as argv[3] (default TMPDIR).
"""
import os, sys, subprocess, shutil, time, re

ROOT = os.path.abspath(sys.argv[1])
ORACLE = sys.argv[2] if len(sys.argv) > 2 else '/usr/sbin/starship'
WORK = os.path.abspath(sys.argv[3] if len(sys.argv) > 3 else os.path.join(os.environ.get('TMPDIR', '/tmp'), 'starship-fast-tests'))
FAST = os.path.join(ROOT, 'bin', 'starship-fast')
shutil.rmtree(WORK, ignore_errors=True)
os.makedirs(WORK)
HOME = os.path.join(WORK, 'home')
CACHE = os.path.join(WORK, 'cache')
CFG = os.path.join(WORK, 'cfg.toml')
os.makedirs(HOME); os.makedirs(CACHE)
open(CFG, 'w').write('')
BASEENV = dict(os.environ, HOME=HOME, STARSHIP_CONFIG=CFG, STARSHIP_SHELL='none',
               XDG_CACHE_HOME=CACHE, TMPDIR=WORK, GIT_CONFIG_NOSYSTEM='1',
               GIT_AUTHOR_NAME='T', GIT_AUTHOR_EMAIL='t@example.com',
               GIT_COMMITTER_NAME='T', GIT_COMMITTER_EMAIL='t@example.com')

failures = []
def fail(name, a, b, extra=''):
    failures.append(name)
    print(f'FAIL {name} {extra}')
    print('  starship:', repr(a[:400]))
    print('  fast    :', repr(b[:400]))

def sh(cmd, cwd):
    subprocess.run(cmd, shell=True, cwd=cwd, env=BASEENV, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

def run(binp, args, cwd, cfg=None, extraenv=None):
    open(CFG, 'w').write('' if cfg is None else cfg)
    env = dict(BASEENV, PWD=cwd)
    if extraenv:
        env.update(extraenv)
    return subprocess.run([binp] + args, cwd=cwd, env=env, capture_output=True)

def check(name, args, cwd, cfg=None, extraenv=None, cmd='prompt', normalize=None):
    a = run(ORACLE, [cmd] + args, cwd, cfg, extraenv)
    b = run(FAST, [cmd] + args, cwd, cfg, extraenv)
    ao, bo = a.stdout, b.stdout
    if normalize:
        ao, bo = normalize(ao), normalize(bo)
    if ao != bo or a.returncode != b.returncode:
        fail(name, a.stdout, b.stdout, f'rc={a.returncode}/{b.returncode} err={b.stderr[:80]!r}')
    else:
        print('ok', name)

def mkrepo(name):
    p = os.path.join(WORK, name)
    os.makedirs(p, exist_ok=True)
    sh('git init -q', p); sh('git config user.email t@example.com', p); sh('git config user.name T', p)
    return p

# ---------- R3 default prompt parity ----------
empty = os.path.join(WORK, 'empty'); os.makedirs(empty)
small = mkrepo('small')
open(os.path.join(small, 'main.py'), 'w').write('print("hi")\n')
open(os.path.join(small, 'Cargo.toml'), 'w').write('[package]\nname="x"\nversion="0.1.0"\n')
os.makedirs(os.path.join(small, 'src'))
open(os.path.join(small, 'src', 'main.rs'), 'w').write('fn main(){}\n')
sh('git add -A', small); sh('git commit -qm init', small)
open(os.path.join(small, 'main.py'), 'a').write('print("changed")\n')
open(os.path.join(small, 'untracked.txt'), 'w').write('hi\n')
for f in (empty, small):
    check('default prompt ' + os.path.basename(f), [], f)
for shell in ('bash', 'zsh', 'fish', 'elvish', 'powershell', None):
    e = {} if shell is None else {'STARSHIP_SHELL': shell}
    check('shell ' + str(shell), [], empty, extraenv=e)
check('right prompt', ['--right'], empty, 'add_newline=false\nright_format="$directory"')
check('continuation', ['--continuation'], empty, 'add_newline=false')
check('path/logical', ['--path', empty, '--logical-path', '/virtual/a/b/c/d'], empty,
      'add_newline=false\nformat="$directory"\n[directory]\ntruncation_length=2')
check('status', ['--status', '127'], empty,
      'add_newline=false\nformat="$status"\n[status]\ndisabled=false\nformat="$symbol$status"')
check('cmd_duration', ['--cmd-duration', '5000'], empty, 'add_newline=false\nformat="$cmd_duration"')
check('jobs', ['--jobs', '3'], empty, 'add_newline=false\nformat="$jobs"')
check('shlvl', ['--shlvl', '4'], empty,
      'add_newline=false\nformat="$shlvl"\n[shlvl]\ndisabled=false\nformat="$symbol$shlvl"')

# ---------- R4 git parity ----------
g = mkrepo('gitcase')
open(os.path.join(g, 'a'), 'w').write('a\n'); open(os.path.join(g, 'b'), 'w').write('b\n')
sh('git add -A', g); sh('git commit -qm init', g)
check('git clean', [], g)
open(os.path.join(g, 'a'), 'w').write('changed longer\n'); check('git modified', [], g)
sh('git add a', g); check('git staged', [], g)
open(os.path.join(g, 'u'), 'w').write('u\n'); check('git staged+untracked', [], g)
sh('git reset -q --hard', g); os.remove(os.path.join(g, 'a')); check('git deleted', [], g)
open(os.path.join(g, 'a'), 'w').write('a\n'); sh('git mv b c', g); check('git renamed', [], g)
sh('git add -A', g); sh('git commit -qm rename', g)
h = subprocess.check_output(['git', 'rev-parse', 'HEAD'], cwd=g, text=True).strip()
sh('git checkout -q ' + h, g); check('git detached', [], g)
os.makedirs(os.path.join(g, '.git', 'rebase-merge'), exist_ok=True)
open(os.path.join(g, '.git', 'rebase-merge', 'msgnum'), 'w').write('2\n')
open(os.path.join(g, '.git', 'rebase-merge', 'end'), 'w').write('5\n')
check('git rebase state', [], g)
g2 = mkrepo('gitahead'); open(os.path.join(g2, 'x'), 'w').write('1\n')
sh('git add -A', g2); sh('git commit -qm c1', g2)
bare = os.path.join(WORK, 'bare.git'); sh(f'git clone -q --bare "{g2}" "{bare}"', WORK)
sh(f'git remote add origin "{bare}"', g2); sh('git fetch -q origin', g2)
sh('git branch --set-upstream-to=origin/master master', g2)
open(os.path.join(g2, 'x'), 'w').write('2\n'); sh('git add -A', g2); sh('git commit -qm c2', g2)
check('git ahead', [], g2)

# ---------- R5 language/ecosystem parity ----------
for lang, files in [('lua', {'a.lua': 'print(1)\n'}), ('perl', {'a.pl': 'print 1;\n'}),
                    ('c', {'a.c': 'int main(){}\n'}), ('python', {'a.py': 'print(1)\n'}),
                    ('nodejs', {'package.json': '{"version":"1.2.3"}\n'})]:
    d = os.path.join(WORK, 'lang_' + lang); os.makedirs(d)
    for fn, c in files.items(): open(os.path.join(d, fn), 'w').write(c)
    check('language ' + lang, [], d, 'add_newline=false')

# ---------- R6 config engine ----------
d = os.path.join(WORK, 'cfgdir'); os.makedirs(d)
check('custom default', [], d, 'add_newline=false\nformat="$custom"\n[custom.a]\ncommand="echo hi"\nwhen=true\n')
check('custom explicit style', [], d,
      'add_newline=false\nformat="$custom"\n[custom.a]\ncommand="echo A"\nwhen=true\nformat="[$output]($style)"\nstyle="bold red"\n')
check('env_var default', [], d, 'add_newline=false\nformat="$env_var"\n[env_var.FOO]\n', extraenv={'FOO': 'bar'})
check('env_var explicit', [], d,
      'add_newline=false\nformat="$env_var"\n[env_var.FOO]\nformat="ENV:$env_value "\nstyle="bold blue"\n', extraenv={'FOO': 'abc'})
check('directory substitutions', [], d,
      'add_newline=false\nformat="$directory"\n[directory]\ntruncation_length=10\n[directory.substitutions]\n"cfgdir"="CD"\n')
check('directory truncation symbol', [], d,
      'add_newline=false\nformat="$directory"\n[directory]\ntruncation_length=1\ntruncation_symbol=".."\n')
for i, fmt in enumerate(['[A](bold red)[B](bold blue)C', '[A](bold)[B](red)', '[A](red)mid[B](red)',
                         '[A](fg:red bg:green)[B](bg:blue)', '[A](bold underline red bg:blue)C',
                         '($directory$nosuch)X', '($nosuch)X', '[pre[$custom](blue)post](red)']):
    check(f'format style {i}', [], d,
          'add_newline=false\nformat="' + fmt.replace('"', '\\"') + '"\n[custom.a]\ncommand="echo A"\nwhen=true\nformat="[$output](bold red)"\n')
check('fill pushes right', ['--terminal-width', '40'], d,
      'add_newline=false\nformat="A${fill}RIGHT"\n[fill]\nsymbol="-"\n')
check('fill truncates symbol', ['--terminal-width', '9'], d,
      'add_newline=false\nformat="A${fill}B"\n[fill]\nsymbol="ab"\n')
check('fill disabled', ['--terminal-width', '10'], d,
      'add_newline=false\nformat="A${fill}B"\n[fill]\ndisabled=true\n')
check('profile', ['--profile', 'p1'], d,
      'add_newline=false\nformat="$directory"\n[profiles]\np1="PROFILE:$directory"\n')
def norm_mem(b):
    return re.sub(rb'\d+(?=[GMK]i?B|B)', b'N', b)
check('memory_usage', [], d,
      'add_newline=false\nformat="$memory_usage"\n[memory_usage]\ndisabled=false\nthreshold=0\n', normalize=norm_mem)
check('localip', [], d, 'add_newline=false\nformat="$localip"\n[localip]\ndisabled=false\nssh_only=false\n')
check('conda', [], d, 'add_newline=false\nformat="$conda"', extraenv={'CONDA_DEFAULT_ENV': 'myenv'})
check('nix_shell', [], d, 'add_newline=false\nformat="$nix_shell"', extraenv={'IN_NIX_SHELL': 'pure'})
check('docker_context no files', [], d, 'add_newline=false\nformat="$docker_context"',
      extraenv={'DOCKER_HOST': 'unix:///var/run/docker.sock'})
check('container env ignored', [], d, 'add_newline=false\nformat="$container"', extraenv={'container': 'podman'})
check('sudo env ignored', [], d, 'add_newline=false\nformat="$sudo"\n[sudo]\ndisabled=false',
      extraenv={'SUDO_USER': 'bob'})
# time module (allow small wall-clock drift between runs)
def norm_time(b):
    return re.sub(rb'\d\d:\d\d:\d\d', b'HH:MM:SS', b)
check('time module %T', [], d, 'add_newline=false\nformat="$time"\n[time]\ndisabled=false\nformat="$time"\ntime_format="%T"\n', normalize=norm_time)
check('time module %R', [], d, 'add_newline=false\nformat="$time"\n[time]\ndisabled=false\nformat="$time"\ntime_format="%R"\n', normalize=norm_time)
# default time format is just HH:MM with no prefix/trailing spaces (user preference)
tr = run(FAST, ['prompt'], d, 'add_newline=false\nformat="$time"\n[time]\ndisabled=false\n')
stripped = re.sub(rb'\x1b\[[0-9;]*m', b'', tr.stdout)
if re.match(rb'^\d\d:\d\d$', stripped): print('ok time default HH:MM')
else: fail('time default HH:MM', b'HH:MM', tr.stdout)

# ---------- R7 CLI parity ----------
def check_cli(name, args, normalize=None, cfg=None):
    a = run(ORACLE, args, WORK, cfg)
    b = run(FAST, args, WORK, cfg)
    ao, bo = a.stdout, b.stdout
    if normalize:
        ao, bo = normalize(ao), normalize(bo)
    if ao != bo or a.returncode != b.returncode:
        fail(name, a.stdout, b.stdout, f'rc={a.returncode}/{b.returncode} err={b.stderr[:80]!r}')
    else:
        print('ok', name)
check_cli('module --list', ['module', '--list'])
check_cli('print-config default', ['print-config', '-d'])
check_cli('module directory', ['module', 'directory'])
check_cli('completions bash', ['completions', 'bash'])
check_cli('completions zsh', ['completions', 'zsh'])
check_cli('preset --list', ['preset', '--list'])
for p in open(os.path.join(ROOT, 'data/preset-list.txt')).read().split():
    check_cli('preset ' + p, ['preset', p])
def norm_exe(b):
    return b.replace(os.path.abspath(FAST).encode(), b'@EXE@').replace(ORACLE.encode(), b'@EXE@')
check_cli('init bash', ['init', 'bash'], normalize=norm_exe)
check_cli('init fish', ['init', 'fish'], normalize=norm_exe)
check_cli('init zsh full', ['init', 'zsh', '--print-full-init'], normalize=norm_exe)
check_cli('explain', ['explain'], cfg='')
check_cli('explain status', ['explain', '--status', '1'], cfg='')
# unknown module returns 0 with message like starship
a = run(ORACLE, ['module', 'nope'], WORK); b = run(FAST, ['module', 'nope'], WORK)
if a.returncode != b.returncode or b'nope' not in b.stderr:
    fail('module unknown', a.stdout + a.stderr, b.stdout + b.stderr, f'rc={a.returncode}/{b.returncode}')
else: print('ok module unknown')
# session/time shapes
s = run(FAST, ['session'], WORK).stdout
t = run(FAST, ['time'], WORK).stdout
if len(s) == 17 and re.match(rb'^[0-9A-Za-z]{16}\n$', s): print('ok session')
else: fail('session', s, b'', 'bad shape')
try:
    if abs(int(t.strip()) - int(time.time() * 1000)) < 5000: print('ok time command')
    else: fail('time command', t, b'', 'bad value')
except Exception:
    fail('time command', t, b'', 'not numeric')
# toggle
tog = os.path.join(WORK, 'toggle.toml'); open(tog, 'w').write('[directory]\ndisabled = false\n')
subprocess.run([FAST, 'toggle', 'directory'], cwd=WORK,
               env=dict(BASEENV, STARSHIP_CONFIG=tog), capture_output=True)
if 'disabled = true' in open(tog).read(): print('ok toggle')
else: fail('toggle', open(tog).read().encode(), b'disabled = true', 'not toggled')
# print-config with user config: valid TOML and key overrides effective
pcfg = os.path.join(WORK, 'pc.toml')
open(pcfg, 'w').write('add_newline = false\nformat = "$directory"\n[directory]\ntruncation_length = 5\n[custom.a]\ncommand = "echo hi"\nwhen = true\n')
pc = subprocess.run([FAST, 'print-config'], cwd=WORK, env=dict(BASEENV, STARSHIP_CONFIG=pcfg), capture_output=True)
try:
    import tomllib
    d = tomllib.loads(pc.stdout.decode())
    assert d.get('add_newline') is False and d.get('format') == '$directory'
    assert d['directory']['truncation_length'] == 5
    assert d['custom']['a']['command'] == 'echo hi'
    print('ok print-config user')
except Exception as e:
    fail('print-config user', pc.stdout[:200], b'', str(e))

# ---------- R8 cache invalidation ----------
fb = os.path.join(WORK, 'faketools'); fp = os.path.join(WORK, 'fakeproj')
os.makedirs(fb); os.makedirs(fp)
open(os.path.join(fp, 'a.lua'), 'w').write('print(1)\n')
script = os.path.join(fb, 'lua')
fe = {'PATH': fb + ':/usr/bin:/bin'}
for ver in ('9.9.9', '10.1.2'):
    open(script, 'w').write(f'#!/bin/sh\necho "Lua {ver}  Copyright test"\n')
    os.chmod(script, 0o755)
    check('fake lua version ' + ver, [], fp, 'add_newline=false\nformat="$lua"\n', extraenv=fe)

# ---------- R11 robustness ----------
rob = os.path.join(WORK, 'space dir é😀'); os.makedirs(rob)
check('unicode path', [], rob)
bad = os.path.join(WORK, 'bad.toml'); open(bad, 'w').write('not = [valid\n[[[\nformat = ')
a = subprocess.run([FAST, 'prompt'], cwd=rob, env=dict(BASEENV, PWD=rob, STARSHIP_CONFIG=bad), capture_output=True)
if a.returncode == 0 and len(a.stdout) > 0: print('ok malformed config')
else: fail('malformed config', b'', a.stdout, f'rc={a.returncode}')
longp = os.path.join(WORK, 'x' * 200, 'y' * 200, 'z' * 200)
check('invalid --path', ['--path', longp], WORK, 'add_newline=false\nformat="$directory"\n')
ro = os.path.join(WORK, 'rocache'); os.makedirs(ro); os.chmod(ro, 0o500)
check('readonly cache', [], empty, extraenv={'XDG_CACHE_HOME': ro})
os.chmod(ro, 0o700)

if failures:
    print(f'FAILED {len(failures)} checks: {failures}')
    sys.exit(1)
print('ALL TESTS PASSED')

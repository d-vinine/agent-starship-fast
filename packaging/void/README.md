# Packaging for Void Linux (XBPS)

The binary needs `data/assets.bin` for `init`, `completions`, `preset`, and
`print-config`. At runtime it searches, in order:

1. `$STARSHIP_FAST_ASSETS`
2. `<exe-dir>/../data/assets.bin` and `<exe-dir>/data/assets.bin` (repo layout)
3. `/usr/share/starship-fast/assets.bin`
4. `/usr/local/share/starship-fast/assets.bin`
5. `data/assets.bin` relative to cwd

## Recommended: build with xbps-src

1. Clone `void-packages` (if you don't already have it).
2. Bump `version=` in `packaging/void/template`, commit/tag the release, then
   create the source tarball:
   ```sh
   ./packaging/void/mk-release-tarball.sh   # -> starship-fast-<version>.tar.gz
   ```
   (equivalent to `git archive --format=tar.gz --prefix=starship-fast-<version>/ <ref>`).
3. Upload `starship-fast-<version>.tar.gz` as a GitHub Release asset, copy
   `packaging/void/template` to `void-packages/srcpkgs/starship-fast/template`,
   and fill `checksum=` with `xgensum -i template` (sha256 of the tarball).
4. Build and install:
   ```sh
   cd void-packages
   ./xbps-src pkg starship-fast
   doas xbps-install --repository=$PWD/hostdir/binpkgs starship-fast
   ```
   (Or use `./xbps-src xi starship-fast`.)

`make` runs with only `gcc`; no network or crates are needed. The package
installs:
- `/usr/bin/starship-fast`
- `/usr/share/starship-fast/assets.bin`

## Make it a drop-in `starship` replacement

By default this installs `/usr/bin/starship-fast` so it coexists with Void's
`starship` package. To make it replace `starship` while keeping existing
dotfiles (`eval "$(starship init zsh)"`, etc.):

- In the template, change `vbin bin/starship-fast` to
  `vbin bin/starship-fast usr/bin/starship`
- Uncomment `conflicts="starship>=0"` / `replaces="starship>=0"` (and optionally
  `provides="starship-1.28.0_1"`).
- Uninstall Void's `starship` first if xbps complains about file conflicts:
  `doas xbps-remove -R starship`, then install this package.

The generated `init` scripts embed the executable path, so if you install as
`/usr/bin/starship-fast`, add to your shell rc:

```sh
# zsh
eval "$(starship-fast init zsh)"
# bash
eval "$(starship-fast init bash)"
# fish
starship-fast init fish | source
```

If installed as `/usr/bin/starship`, keep the usual `starship init ...` lines.

## Quick local package without void-packages

You can also create a `.xbps` directly from a staged tree (requires
`xbps-create`):

```sh
stage=$(mktemp -d)
install -Dm755 bin/starship-fast "$stage/usr/bin/starship-fast"
install -Dm644 data/assets.bin "$stage/usr/share/starship-fast/assets.bin"
mkdir -p localrepo
( cd localrepo && xbps-create -A x86_64 -n starship-fast-1.0.0_1 \
    -s "Fast Starship-compatible prompt" -D "Fast Starship-compatible prompt" \
    -H "https://example.com/starship-fast" -m "Your Name <you@example.com>" \
    -l "MIT" "$stage" )
xbps-rindex -a localrepo/*.xbps
doas xbps-install --repository=$PWD/localrepo starship-fast
```

(If you install a local unsigned repo, you may need to sign it with
`xbps-rindex -s` or use your own trusted local repository setup.)

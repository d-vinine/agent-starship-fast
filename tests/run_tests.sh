#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
WORK="${TMPDIR:-/tmp}/starship-fast-tests-$$"
mkdir -p "$WORK"
python3 "$ROOT/tests/test_parity.py" "$ROOT" "${STARSHIP_ORACLE:-/usr/sbin/starship}" "$WORK"
rc=$?
rm -rf "$WORK"
exit $rc

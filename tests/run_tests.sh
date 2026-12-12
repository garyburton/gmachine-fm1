#!/usr/bin/env bash
# Host tests that need no FM-1 hardware.
set -euo pipefail
cd "$(dirname "$0")/.."
TMP="$(mktemp -d)"; trap 'rm -rf "$TMP"' EXIT

cc -std=c99 -O2 -ffp-contract=off -Wall -Wextra -DGM_CORE_LIBM -Iapp \
   tests/test_core.c app/gm_core.c app/euclid.c -o "$TMP/test_core" -lm
"$TMP/test_core"

# Host simulator script (needs Pillow from base setup).
PY=python3
[ -x base/.venv/bin/python ] && PY=base/.venv/bin/python
if "$PY" -c 'import PIL' 2>/dev/null; then
    "$PY" base/tools/build.py app --host >/dev/null
    app/build/host/gmachine_host app/tests/basic.txt app/build/host
else
    echo "skip: host sim (Pillow not installed; run base/tools/setup_toolchain.sh)"
fi
echo "ALL TESTS PASSED"

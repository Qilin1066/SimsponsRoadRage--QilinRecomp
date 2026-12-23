#!/usr/bin/env bash
# Full local check against your own copy of the game (not run in CI: the XBE
# can't be distributed).
#
#   tools/check/check_xbe.sh /path/to/default.xbe [build-dir]
#
# 1. unit tests
# 2. function discovery / CFG summary
# 3. Zydis vs LLVM cross-check on every reachable instruction (strict) and on a
#    linear sweep of every code section (known-benign classes reported;
#    skipped if there is no libLLVM)
# 4. differential test of the lifted C++ against the original x86 under
#    Unicorn (skipped if the unicorn or mpmath Python package is missing)
#
# The build directory is a single-configuration one (the qilin executables
# directly in it); for a Visual Studio build, pass build/Release. CXX may be
# a command with options, such as "zig c++".
set -euo pipefail
XBE=${1:?usage: check_xbe.sh /path/to/default.xbe [build-dir]}
BUILD=${2:-build}
HERE=$(CDPATH= cd "$(dirname "$0")" && pwd)
OUT=$(mktemp -d)
trap 'rm -rf "$OUT"' EXIT
PYTHON=${PYTHON:-python3}

"$BUILD/qilin_tests"
"$BUILD/qilin" cfg "$XBE"
"$BUILD/qilin" insns "$XBE" -o "$OUT/reach.txt"
"$BUILD/qilin" insns "$XBE" --linear -o "$OUT/linear.txt"
decoder=0
"$PYTHON" "$HERE/verify_decoder.py" --reachable "$OUT/reach.txt" --linear "$OUT/linear.txt" || decoder=$?
if [ "$decoder" -eq 3 ]; then
    echo "skipping the decoder cross-check: no libLLVM (set LIBLLVM)"
elif [ "$decoder" -ne 0 ]; then
    exit "$decoder"
fi
if "$PYTHON" -c "import unicorn, mpmath" 2>/dev/null; then
    "$PYTHON" "$HERE/../difftest/difftest.py" --qilin "$BUILD/qilin" --xbe "$XBE" --work "$OUT/difftest" \
        --cxx "${CXX:-c++}" --trials 8 --variants 2
else
    echo "skipping differential test: pip install unicorn mpmath"
fi

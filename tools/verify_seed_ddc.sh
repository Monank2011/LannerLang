#!/usr/bin/env bash
# Diverse double-compilation check for the trust-root seed.
#
# Usage: verify_seed_ddc.sh ROOT SEED_IR NATIVE_CORE ORACLE_BIN [ORACLE_BIN ...]
#   ROOT         repository root
#   SEED_IR      the uncompressed trust-root IR (pinned by bootstrap/seed/SEED.sha256)
#   NATIVE_CORE  a native stage-3 core, as produced by bootstrap.sh
#   ORACLE_BIN   C++ reference compiler binaries. Give them built by DIFFERENT toolchains from the
#                same oracle source (for example clang and gcc). Diversity is what makes this a
#                real check: one toolchain alone can hide a backdoor that a second would expose.
#
# For each oracle: it builds selfhost/compiler.lan, the resulting compiler regenerates the seed IR
# byte-for-byte (identity), and it agrees with NATIVE_CORE on every corpus program, both on
# emitted IR and on refusal exit codes (behavior).
set -euo pipefail
ROOT="${1:?usage: verify_seed_ddc.sh ROOT SEED_IR NATIVE_CORE ORACLE_BIN...}"
SEED_IR="${2:?missing SEED_IR}"
NATIVE_CORE="${3:?missing NATIVE_CORE}"
shift 3
[[ $# -ge 1 ]] || { echo "error: give at least one oracle binary" >&2; exit 2; }
[[ $# -ge 2 ]] || echo "note: one oracle proves little; diverse toolchains are what this check needs" >&2
export LANNER_CLANG="${LANNER_CLANG:-$(command -v clang-18 || command -v clang)}"
export LANNER_RUNTIME="$ROOT/src/runtime/lanner_runtime.c"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

fail=0
i=0
for oracle in "$@"; do
    i=$((i + 1))
    c1="$WORK/compiler-$i"
    if ! "$oracle" "$ROOT/selfhost/compiler.lan" -o "$c1" > "$WORK/build-$i.log" 2>&1; then
        echo "error: $oracle could not build selfhost/compiler.lan" >&2
        fail=1
        continue
    fi
    (cd "$ROOT" && LANNER_SELFHOST_INPUT=selfhost/compiler.lan "$c1" > "$WORK/regen-$i.ll")
    if cmp -s "$WORK/regen-$i.ll" "$SEED_IR"; then
        echo "identity: $oracle reproduces the seed IR byte-for-byte"
    else
        echo "identity: $oracle DIFFERS from the seed IR" >&2
        fail=1
    fi

    total=0
    mismatches=0
    for f in "$ROOT"/examples/native_selfhost/*.lan "$ROOT"/examples/oracle_rejected/*.lan; do
        total=$((total + 1))
        ra=0; rb=0
        "$c1" "$f" --emit-llvm > "$WORK/a.ll" 2>/dev/null || ra=$?
        "$NATIVE_CORE" "$f" --emit-llvm > "$WORK/b.ll" 2>/dev/null || rb=$?
        if [[ $ra -ne $rb ]] || ! cmp -s "$WORK/a.ll" "$WORK/b.ll"; then
            mismatches=$((mismatches + 1))
            echo "  behavior mismatch: $(basename "$f")" >&2
        fi
    done
    echo "behavior: $oracle agrees with the native core on $((total - mismatches))/$total corpus programs"
    [[ $mismatches -eq 0 ]] || fail=1
done

if [[ $fail -eq 0 ]]; then
    echo "DDC: PASS"
else
    echo "DDC: FAIL" >&2
    exit 1
fi

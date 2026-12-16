#!/usr/bin/env bash
# One-command release gate for the native bootstrap distribution.
#
# Runs, in order: source manifest, C++ reference oracles, trust-root DDC check, native driver,
# native self-host corpus, native linkage check, frontend worker parity, native-vs-oracle sweep,
# and bootstrap scope. Every step must pass. This script does not build a CMake/CTest tree;
# the source drop does not contain one.
#
# usage: tools/verify_bootstrap_release.sh [WORK_DIR]
# env:   LANNER_BOOTSTRAP_CLANG  clang used for native codegen (default: clang-18 if present, else clang)
#        LANNER_ORACLE_CXX       C++ compiler for the second, independent oracle (default: g++)
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
WORK="${1:-${TMPDIR:-/tmp}/lanner-release-gate}"
mkdir -p "$WORK"

CLANG="${LANNER_BOOTSTRAP_CLANG:-$(command -v clang-18 || command -v clang)}"
CXX2="${LANNER_ORACLE_CXX:-g++}"
export LANNER_CLANG="$CLANG"

N="$ROOT/dist-native/bin"
step() { printf '\n== %s\n' "$1"; }

step "1/9 source manifest"
bash "$ROOT/tools/verify_sha256sums.sh" "$ROOT" "$ROOT/SHA256SUMS.txt"

step "2/9 reference oracles (default clang++ and $CXX2)"
bash "$ROOT/tools/build_reference_oracle.sh" "$WORK/oracle-clang"
bash "$ROOT/tools/build_reference_oracle.sh" "$WORK/oracle-gcc" "$CXX2"
ORACLE="$WORK/oracle-clang"

step "3/9 trust-root DDC (seed, native core, both oracles)"
gzip -dc "$ROOT/bootstrap/seed/lanner-native-seed.ll.gz" > "$WORK/seed.ll"
bash "$ROOT/tools/verify_seed_ddc.sh" "$ROOT" "$WORK/seed.ll" "$N/lanner-native-core" \
    "$WORK/oracle-clang" "$WORK/oracle-gcc"

step "4/9 native toolchain driver"
LANNER_NATIVE_CORE="$N/lanner-native-core" LANNER_NATIVE_FRONTEND_DIR="$N/frontend" \
    bash "$ROOT/tools/verify_native_driver.sh"

step "5/9 native self-host corpus"
LANNERC="$ORACLE" bash "$ROOT/tools/verify_native_selfhost.sh"

step "6/9 native linkage (no C++ runtime or symbols)"
bash "$ROOT/tools/verify_native_no_cpp_linkage.sh" "$N/lanner-native-core"

step "7/9 frontend worker parity"
LANNER_REFERENCE="$ORACLE" LANNER_NATIVE_CORE="$N/lanner-native-core" LANNER_NATIVE_FRONTEND_DIR="$N/frontend" \
    bash "$ROOT/tools/verify_native_frontend_workers.sh"

step "8/9 native-vs-oracle sweep over examples"
ORACLE="$ORACLE" LANNER_NATIVE_CORE="$N/lanner-native-core" LANNER_NATIVE_FRONTEND_DIR="$N/frontend" \
    bash "$ROOT/tools/sweep_against_oracle.sh" "$WORK/sweep.tsv"

step "9/9 bootstrap scope"
bash "$ROOT/tools/verify_bootstrap_scope.sh" "$WORK/sweep.tsv"

printf '\nRELEASE GATE: PASS\n'

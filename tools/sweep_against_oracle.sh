#!/usr/bin/env bash
# Runs every top-level example through the C++ oracle and the native driver and compares exit codes.
# usage: tools/sweep_against_oracle.sh OUT.tsv
# env:   ORACLE          path to the reference compiler built by tools/build_reference_oracle.sh (required)
#        LANNER_NATIVE_CORE / LANNER_NATIVE_FRONTEND_DIR   native core and frontend workers (default: from bootstrap)
#        LANNER_CLANG    clang used by the native driver (default: clang)
#        LIMIT           optional: run only the first N examples (for quick checks)
# Output rows: name, oracle exit, native exit, AGREE | DISAGREE | TIMEOUT. A program with examples/NAME.stdin gets that file as stdin.
set -u
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="${1:?usage: sweep_against_oracle.sh OUT.tsv}"
: "${ORACLE:?set ORACLE to the reference compiler binary}"
export LANNER_CLANG="${LANNER_CLANG:-clang}"
export LANNER_NATIVE_CORE="${LANNER_NATIVE_CORE:-$ROOT/build-native-seeded-bootstrap/lanner-native-core}"
export LANNER_NATIVE_FRONTEND_DIR="${LANNER_NATIVE_FRONTEND_DIR:-$ROOT/dist-native/bin/frontend}"
export LANNER_RUNTIME_SOURCE="$ROOT/src/runtime/lanner_runtime.c"
DRV="$ROOT/tools/lanner-native-driver.sh"
: > "$OUT"
count=0
for f in "$ROOT"/examples/*.lan; do
  n=$(basename "$f" .lan)
  in=/dev/null
  [ -f "$ROOT/examples/$n.stdin" ] && in="$ROOT/examples/$n.stdin"
  wd=$(mktemp -d)
  cp -r "$ROOT/examples/modules" "$wd/" 2>/dev/null || true
  (cd "$wd" && timeout 60 "$ORACLE" "$f" --run > "$wd/o.out" 2>&1 < "$in"); o=$?
  (cd "$wd" && timeout 120 bash "$DRV" "$f" --run > "$wd/n.out" 2>&1 < "$in"); r=$?
  if [ "$o" = 124 ] || [ "$r" = 124 ]; then st=TIMEOUT
  elif [ "$o" = "$r" ]; then st=AGREE
  else st=DISAGREE; fi
  printf '%s\toracle=%s\tnative=%s\t%s\n' "$n" "$o" "$r" "$st" >> "$OUT"
  rm -rf "$wd"
  count=$((count+1))
  if [ -n "${LIMIT:-}" ] && [ "$count" -ge "$LIMIT" ]; then break; fi
done
printf 'REGRESS_DONE\n' >> "$OUT"
echo "rows written: $count -> $OUT"

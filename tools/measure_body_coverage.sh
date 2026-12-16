#!/usr/bin/env bash
# How much of the repository's function bodies does the Lanner-written body checker really check?
# Prints checked / skipped counts overall and for selfhost/compiler.lan. Migration goal: skipped == 0.
set -euo pipefail
ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
LANNER="${LANNER:-${LANNER_BUILD_DIR:-$ROOT_DIR/build}/lanner}"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
cd "$ROOT_DIR"
"$LANNER" selfhost/frontend/bodycoverage_dump.lan -o "$WORK/cov" >/dev/null
tot=0; chk=0; skp=0; ext=0; isk=0; rej=0
for f in selfhost/compiler.lan selfhost/frontend/*_dump.lan examples/*.lan examples/native_selfhost/*.lan; do
    "$LANNER" "$f" --expand-imports > "$WORK/flat.lan" 2>/dev/null || cp "$f" "$WORK/flat.lan"
    line="$(LANNER_SELFHOST_INPUT="$WORK/flat.lan" timeout 90 "$WORK/cov" 2>/dev/null | grep '^COVERAGE' || true)"
    [[ -n "$line" ]] || continue
    set -- $line; tot=$((tot+$2)); chk=$((chk+$3)); skp=$((skp+$4)); ext=$((ext+$5)); isk=$((isk+$6)); rej=$((rej+$7))
done
printf 'functions=%d checked=%d skipped(syntax)=%d extern=%d skipped(inference)=%d rejected-within-checked=%d  => %d.%d%% checked\n' "$tot" "$chk" "$skp" "$ext" "$isk" "$rej" $((100*chk/tot)) $(( (1000*chk/tot) % 10 ))
"$LANNER" selfhost/compiler.lan --expand-imports > "$WORK/flat.lan" 2>/dev/null
printf 'selfhost/compiler.lan: %s\n' "$(LANNER_SELFHOST_INPUT="$WORK/flat.lan" timeout 90 "$WORK/cov" | grep '^COVERAGE')"

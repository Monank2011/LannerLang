#!/usr/bin/env bash
# usage: verify_bootstrap_scope.sh SWEEP.tsv [SCOPE_FILE]
# Passes when every example outside the scope file agrees with the oracle (exact status match).
set -u
TSV="$1"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SCOPE="${2:-$ROOT/bootstrap-scope.txt}"
excluded=$(awk '!/^#/ && NF>0 {print $1}' "$SCOPE")
bad=0; agree=0; out=0; unexpected=""
while IFS=$'\t' read -r name oracle native status; do
  [ "$name" = "REGRESS_DONE" ] && continue
  if printf '%s\n' $excluded | grep -qx "$name"; then
    out=$((out+1))
    [ "$status" = "AGREE" ] && echo "note: excluded $name now AGREE (scope could shrink)"
    continue
  fi
  if [ "$status" = "AGREE" ]; then agree=$((agree+1)); else bad=$((bad+1)); unexpected="$unexpected $name($status)"; fi
done < "$TSV"
echo "in scope AGREE: $agree   excluded: $out   in scope not agreeing: $bad"
if [ "$bad" -ne 0 ]; then echo "BOOTSTRAP SCOPE: FAIL:$unexpected"; exit 1; fi
echo "BOOTSTRAP SCOPE: PASS"

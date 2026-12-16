#!/usr/bin/env bash
# Builds selfhost/compiler.lan with the production native LLVM compiler, then runs every
# program in examples/native_selfhost through the SELF-HOSTED native LLVM path,
# compiles the emitted IR with clang, runs it, and checks the exit code.
#
# Override LANNERC=/path/to/lanner to use a different stage-0 compiler.
set -u
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"
LANNERC="${LANNERC:-$ROOT/build/lanner}"
CLANG="${LANNER_CLANG:-clang}"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

# During a recursive native bootstrap, use stage 3 directly. It already is the
# generated compiler core, so rebuilding selfhost/compiler.lan here is redundant
# and doubles the most expensive front-end pass in the release gate.
if [ -n "${LANNER_NATIVE_SELFHOST_CORE:-}" ]; then
  SELFHOST="$LANNER_NATIVE_SELFHOST_CORE"
  [ -x "$SELFHOST" ] || { echo "FAIL: LANNER_NATIVE_SELFHOST_CORE is not executable"; exit 1; }
  echo "using native-generated self-host core: $SELFHOST"
else
  SELFHOST="$WORK/selfhost"
  "$LANNERC" "$ROOT/selfhost/compiler.lan" --backend=llvm -o "$SELFHOST" >/dev/null || { echo "FAIL: could not build selfhost/compiler.lan"; exit 1; }
fi

pass=0; fail=0
while read -r name expect; do
  case "$name" in ''|'#'*) continue;; esac
  LANNER_SELFHOST_INPUT="$ROOT/examples/native_selfhost/$name.lan" "$SELFHOST" > "$WORK/$name.ll" 2>"$WORK/$name.err"
  emit_status=$?
  # Pass 101: report a refused program as EMIT_FAILED (the compiler exited non-zero), and only check IR that
  # the compiler claims is valid: exit 0 with IR that clang rejects is INVALID_IR.
  if [ "$emit_status" -ne 0 ]; then
    got=EMIT_FAILED
  elif ! "$CLANG" -c -Wno-override-module "$WORK/$name.ll" -o "$WORK/$name.o" 2>/dev/null; then
    got=INVALID_IR
  elif "$CLANG" "$WORK/$name.ll" -o "$WORK/$name" 2>/dev/null; then
    if [ "$name" = "args_basic" ]; then
      "$WORK/$name" alpha beta >/dev/null 2>&1; got=$?
    else
      "$WORK/$name" >/dev/null 2>&1; got=$?
    fi
  else
    got=NO_BINARY
  fi
  if [ "$got" = "$expect" ]; then pass=$((pass+1)); echo "PASS $name"; else fail=$((fail+1)); echo "FAIL $name (got $got, want $expect)"; fi
done < "$ROOT/examples/native_selfhost/EXPECTED.txt"
echo "native selfhost: $pass passed, $fail failed"

# Cover the production module-loader path too: the import supplies a namespaced
# struct and enum, and the main module uses an ordinary `condition -> return`
# guard. This has caught separate enum-name and inline-guard lowering bugs in
# the native compiler, so keep it outside the narrower 65-example corpus.
module_fail=0
module_name="modules_main"
printf '[native-module] compiling namespaced struct/enum + arrow-guard fixture\n'
if LANNER_SELFHOST_INPUT="$ROOT/examples/modules/main_modules_native.lan" "$SELFHOST" > "$WORK/$module_name.ll" 2> "$WORK/$module_name.err"; then
  if "$CLANG" -Wno-override-module "$WORK/$module_name.ll" -o "$WORK/$module_name" 2>/dev/null; then
    "$WORK/$module_name" >/dev/null 2>&1
    module_rc=$?
    if [ "$module_rc" = 0 ]; then
      echo 'PASS modules_main'
    else
      echo "FAIL modules_main (exit $module_rc, want 0)"
      module_fail=1
    fi
  else
    echo 'FAIL modules_main (generated LLVM did not link)'
    module_fail=1
  fi
else
  echo 'FAIL modules_main (native LLVM emission failed)'
  cat "$WORK/$module_name.err" >&2
  module_fail=1
fi
[ "$fail" = 0 ] && [ "$module_fail" = 0 ]

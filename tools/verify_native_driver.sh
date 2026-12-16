#!/usr/bin/env bash
set -euo pipefail
ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
DRIVER="${LANNER_NATIVE_DRIVER:-$ROOT_DIR/tools/lanner-native-driver.sh}"
WORK="${LANNER_NATIVE_DRIVER_TEST_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/lanner-native-driver-test.XXXXXXXX")}"
CLANG="${LANNER_CLANG:-$(command -v clang || true)}"
mkdir -p "$WORK"
cleanup() { if [[ -z "${LANNER_NATIVE_DRIVER_TEST_DIR:-}" ]]; then rm -rf "$WORK"; fi; }
trap cleanup EXIT HUP INT TERM
[[ -n "$CLANG" ]] || { echo 'native driver test requires Clang' >&2; exit 1; }
fail() { echo "native driver verification failed: $*" >&2; exit 1; }

FRONTEND_DIR="${LANNER_NATIVE_FRONTEND_DIR:-$ROOT_DIR/dist-native/bin/frontend}"
if [[ ! -x "$FRONTEND_DIR/lanner-check-bodies" ]]; then
    [[ -n "${LANNER_NATIVE_CORE:-}" && -x "${LANNER_NATIVE_CORE:-}" ]] || fail 'Lanner body checker is missing and LANNER_NATIVE_CORE was not provided to build it'
    FRONTEND_DIR="$WORK/frontend"
    bash "$ROOT_DIR/tools/build_native_frontend_tools.sh" "$LANNER_NATIVE_CORE" "$CLANG" "$FRONTEND_DIR" || fail 'could not build Lanner frontend workers from native core'
fi
export LANNER_NATIVE_FRONTEND_DIR="$FRONTEND_DIR"

printf '[1/9] compiler core and integrated Lanner check mode\n'
"$DRIVER" "$ROOT_DIR/examples/hello.lan" --check >"$WORK/check.out"
grep -q 'OK: input accepted' "$WORK/check.out" || fail '--check did not accept hello.lan'

printf '[2/9] emit LLVM via the Lanner-native compiler\n'
"$DRIVER" "$ROOT_DIR/examples/hello.lan" --emit-llvm -o "$WORK/hello.ll"
test -s "$WORK/hello.ll" || fail '--emit-llvm did not write an output file'
grep -q 'define .*@main' "$WORK/hello.ll" || fail 'LLVM output has no main definition'

printf '[3/9] produce a native object file\n'
"$DRIVER" "$ROOT_DIR/examples/hello.lan" --emit-object -o "$WORK/hello.o"
test -s "$WORK/hello.o" || fail '--emit-object did not write an object file'
file "$WORK/hello.o" | grep -q 'relocatable' || fail 'object output is not relocatable'

printf '[4/9] produce target assembly\n'
"$DRIVER" "$ROOT_DIR/examples/hello.lan" --emit-asm -o "$WORK/hello.s"
test -s "$WORK/hello.s" || fail '--emit-asm did not write assembly'

printf '[5/9] exercise four native optimization profiles and independent host tuning\n'
for profile in -raw -balance -fast -superfast; do
    output="$WORK/profile-${profile#-}.o"
    "$DRIVER" "$ROOT_DIR/examples/hello.lan" --emit-object "$profile" -o "$output"
    test -s "$output" || fail "$profile did not produce a native object"
done
"$DRIVER" "$ROOT_DIR/examples/hello.lan" --emit-llvm -balance -o "$WORK/hello-balanced.ll"
test -s "$WORK/hello-balanced.ll" || fail '-balance did not produce optimized LLVM IR'
"$DRIVER" "$ROOT_DIR/examples/hello.lan" --emit-object -fast -native -o "$WORK/hello-fast-native.o"
test -s "$WORK/hello-fast-native.o" || fail '-fast -native did not produce a host-tuned object'
"$DRIVER" "$ROOT_DIR/examples/hello.lan" --emit-object -native -o "$WORK/hello-default-native.o"
test -s "$WORK/hello-default-native.o" || fail '-native did not use the default profile and produce an object'
"$DRIVER" "$ROOT_DIR/examples/hello.lan" --emit-llvm -fast -native -o "$WORK/hello-native.ll"
test -s "$WORK/hello-native.ll" || fail '-fast -native did not produce optimized target-aware LLVM IR'
rc=0
"$DRIVER" "$ROOT_DIR/examples/hello.lan" --emit-object -fast -balance -o "$WORK/conflict.o" >"$WORK/profile-conflict.out" 2>&1 || rc=$?
[[ "$rc" -eq 2 ]] || fail 'conflicting profiles should exit 2'
rc=0
"$DRIVER" "$ROOT_DIR/examples/hello.lan" --emit-object -O2 -o "$WORK/legacy.o" >"$WORK/profile-legacy.out" 2>&1 || rc=$?
[[ "$rc" -eq 2 ]] || fail 'legacy -O levels should be rejected by the native driver'
rc=0
"$DRIVER" "$ROOT_DIR/examples/hello.lan" --target=x86_64-unknown-linux-gnu --emit-object -superfast -o "$WORK/superfast-cross.o" >"$WORK/profile-cross.out" 2>&1 || rc=$?
[[ "$rc" -eq 2 ]] || fail '-superfast cross-target builds should be rejected'
rc=0
"$DRIVER" "$ROOT_DIR/examples/hello.lan" --target=x86_64-unknown-linux-gnu --emit-object -fast -native -o "$WORK/native-cross.o" >"$WORK/native-cross.out" 2>&1 || rc=$?
[[ "$rc" -eq 2 ]] || fail '-native cross-target builds should be rejected'

printf '[6/9] link and run the resulting native executable\n'
"$DRIVER" "$ROOT_DIR/examples/hello.lan" -o "$WORK/hello"
test -x "$WORK/hello" || fail 'default build did not create an executable'
"$WORK/hello" >"$WORK/hello.out"
grep -q 'Hello, LANNER!' "$WORK/hello.out" || fail 'compiled executable output mismatch'
if command -v ld.lld >/dev/null 2>&1; then
    "$DRIVER" "$ROOT_DIR/examples/hello.lan" --run -superfast >"$WORK/superfast-run.out"
    grep -q 'Hello, LANNER!' "$WORK/superfast-run.out" || fail '-superfast ThinLTO run output mismatch'
fi

printf '[7/9] --run executes a temporary native binary\n'
"$DRIVER" "$ROOT_DIR/examples/hello.lan" --run >"$WORK/run.out"
grep -q 'Hello, LANNER!' "$WORK/run.out" || fail '--run did not execute program'

printf '[8/9] target selection and fail-closed project modes\n'
"$DRIVER" "$ROOT_DIR/examples/hello.lan" --target=x86_64-unknown-linux-gnu --emit-object -o "$WORK/hello-target.o"
test -s "$WORK/hello-target.o" || fail 'explicit host target did not produce object'
rc=0
"$DRIVER" "$ROOT_DIR/examples/hello.lan" --game-project "$WORK/game" >"$WORK/unsupported.out" 2>&1 || rc=$?
[[ "$rc" -eq 2 ]] || fail 'unsupported project generation should exit 2'
grep -q 'not yet migrated' "$WORK/unsupported.out" || fail 'project mode was not explicitly rejected'

printf '[9/9] Lanner declaration/static/body check integration\n'
"$DRIVER" "$ROOT_DIR/selfhost/compiler.lan" --check >"$WORK/check-compiler.out" || fail 'integrated --check rejected selfhost/compiler.lan'
grep -qx 'OK: input accepted' "$WORK/check-compiler.out" || fail 'integrated --check did not preserve success output'
"$DRIVER" "$ROOT_DIR/tests/bootstrap/function_body/valid_builtin_output.lan" --check >"$WORK/builtin-valid.out" || fail 'integrated --check rejected valid builtin output calls'
"$DRIVER" "$ROOT_DIR/tests/bootstrap/function_body/valid_builtin_text_and_file.lan" --check >"$WORK/builtin-text-valid.out" || fail 'integrated --check rejected valid text/file builtins'
for source in \
    tests/bootstrap/function_body/bad_builtin_output_type.lan \
    tests/bootstrap/function_body/bad_builtin_print_arity.lan \
    tests/bootstrap/function_body/bad_builtin_getenv_arity.lan \
    tests/bootstrap/function_body/bad_builtin_parsef64_arity.lan; do
    rc=0
    "$DRIVER" "$ROOT_DIR/$source" --check >"$WORK/builtin-bad.out" 2>"$WORK/builtin-bad.err" || rc=$?
    [[ "$rc" -eq 1 ]] || fail "integrated --check did not reject $source (status=$rc)"
    grep -q '^ERROR Type error at [0-9][0-9]*:[0-9][0-9]*:' "$WORK/builtin-bad.out" || fail "Lanner body checker did not diagnose $source"
done
# Pass 103: ref_forward was changed to `xs.len() as i64`, so the C++ oracle and native --check now
# both accept it. The four programs the oracle rejects (integ, view_methods, view_empty,
# comptime_bool) were moved to examples/oracle_rejected/ in pass 101. No documented production
# rejects remain, so every EXPECTED.txt entry must pass --check.
declare -A known_check_rejects=()
corpus_pass=0
corpus_reject=0
corpus_total=0
while read -r name expect; do
    case "$name" in ''|'#'*) continue;; esac
    corpus_total=$((corpus_total + 1))
    rc=0
    "$DRIVER" "$ROOT_DIR/examples/native_selfhost/$name.lan" --check >"$WORK/corpus.out" 2>"$WORK/corpus.err" || rc=$?
    if [[ "${known_check_rejects[$name]:-0}" -eq 1 ]]; then
        [[ "$rc" -eq 1 ]] || fail "integrated --check did not preserve the documented production rejection of $name (status=$rc)"
        corpus_reject=$((corpus_reject + 1))
    else
        [[ "$rc" -eq 0 ]] || fail "integrated --check rejected expected-valid native corpus example $name (status=$rc)"
        corpus_pass=$((corpus_pass + 1))
    fi
done < "$ROOT_DIR/examples/native_selfhost/EXPECTED.txt"
[[ "$corpus_total" -eq 81 && "$corpus_pass" -eq 81 && "$corpus_reject" -eq 0 ]] || fail "unexpected native corpus check accounting: total=$corpus_total pass=$corpus_pass known-reject=$corpus_reject"
echo "native integrated semantic check corpus: $corpus_pass/81 expected-pass; $corpus_reject/0 documented production-parity rejects; $corpus_total total"

printf 'native toolchain driver verification: 9/9 phases PASS, including all four profiles (C++ compiler not invoked)\n'

#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
REFERENCE="${LANNER_REFERENCE:-${LANNER_BUILD_DIR:-$ROOT_DIR/build}/lanner}"
NATIVE="${LANNER_NATIVE_DRIVER:-$ROOT_DIR/tools/lanner-native-driver.sh}"
FRONTEND_DIR="${LANNER_NATIVE_FRONTEND_DIR:-$ROOT_DIR/dist-native/bin/frontend}"
[[ -x "$REFERENCE" ]] || { echo "error: production reference compiler not found: $REFERENCE" >&2; exit 2; }
[[ -x "$NATIVE" ]] || { echo "error: native driver not executable: $NATIVE" >&2; exit 2; }
[[ -x "$FRONTEND_DIR/lanner-dump-ast" && -x "$FRONTEND_DIR/lanner-dump-comptime" && -x "$FRONTEND_DIR/lanner-dump-decls" && -x "$FRONTEND_DIR/lanner-check-static" && -x "$FRONTEND_DIR/lanner-check-bodies" ]] || {
    echo "error: native frontend workers not found under $FRONTEND_DIR; run bootstrap.sh first" >&2; exit 2;
}

WORK="$(mktemp -d "${TMPDIR:-/tmp}/lanner-native-frontend-parity.XXXXXXXX")"
trap 'rm -rf "$WORK"' EXIT

compare_mode() {
    local label="$1" flag="$2"
    local total=0 failed=0
    printf '[%s] comparing production reference with native Lanner worker\n' "$label"
    while IFS= read -r -d '' file; do
        total=$((total + 1))
        local input="$file"
        if "$REFERENCE" "$file" --expand-imports > "$WORK/flat.lan" 2>/dev/null; then
            input="$WORK/flat.lan"
        fi
        local ref_rc=0 native_rc=0
        set +e
        "$REFERENCE" "$input" "$flag" >"$WORK/reference.out" 2>"$WORK/reference.err"
        ref_rc=$?
        "$NATIVE" "$input" "$flag" >"$WORK/native.out" 2>"$WORK/native.err"
        native_rc=$?
        set -e
        if [[ "$ref_rc" -ne "$native_rc" ]] || ! cmp -s "$WORK/reference.out" "$WORK/native.out"; then
            failed=$((failed + 1))
            echo "MISMATCH [$label]: ${file#$ROOT_DIR/} (reference=$ref_rc native=$native_rc)" >&2
            diff -u "$WORK/reference.out" "$WORK/native.out" | head -12 >&2 || true
        fi
    done < <(find "$ROOT_DIR" -name '*.lan' \
        -not -path '*/build*/*' -not -path '*/dist-native/*' -not -path '*/.bootstrap/*' -not -path '*/.git/*' \
        -print0 | sort -z)
    echo "$label: files=$total mismatches=$failed"
    [[ "$failed" -eq 0 ]]
}

compare_mode lexer --dump-tokens
compare_mode parser --dump-ast
compare_mode comptime --dump-comptime
compare_mode declarations --dump-decls

# Regression fixture is also part of the general 377+ file-mode parity corpus.
# It forces dynamic-array storage of CValue structs containing an f64 field;
# previously the native layout calculation reported zero bytes and trapped.
set +e
"$REFERENCE" "$ROOT_DIR/tests/bootstrap/native_frontend/comptime_struct_float_array.lan" --dump-comptime >"$WORK/comptime-float-reference.out" 2>"$WORK/comptime-float-reference.err"
ref_rc=$?
"$NATIVE" "$ROOT_DIR/tests/bootstrap/native_frontend/comptime_struct_float_array.lan" --dump-comptime >"$WORK/comptime-float-native.out" 2>"$WORK/comptime-float-native.err"
native_rc=$?
set -e
if [[ "$ref_rc" -ne 0 || "$native_rc" -ne 0 ]] || ! cmp -s "$WORK/comptime-float-reference.out" "$WORK/comptime-float-native.out"; then
    echo "FAIL: comptime struct/f64 dynamic-array regression (reference=$ref_rc native=$native_rc)" >&2
    cat "$WORK/comptime-float-reference.err" "$WORK/comptime-float-native.err" >&2
    diff -u "$WORK/comptime-float-reference.out" "$WORK/comptime-float-native.out" >&2 || true
    exit 1
fi
echo 'PASS comptime struct/f64 dynamic-array regression'

echo 'Native frontend canonical-output parity: PASS'

check_case() {
    local label="$1" file="$2" expect="$3"
    local ref_rc=0 native_rc=0
    if [[ ! -f "$ROOT_DIR/$file" ]]; then
        echo "FAIL: $label gate case refers to a missing file: $file" >&2
        return 1
    fi
    set +e
    "$REFERENCE" "$ROOT_DIR/$file" --check >"$WORK/reference.out" 2>&1
    ref_rc=$?
    if [[ "$label" == static ]]; then
        (cd "$ROOT_DIR" && LANNER_SELFHOST_INPUT="$ROOT_DIR/$file" "$FRONTEND_DIR/lanner-check-static") >"$WORK/native.out" 2>&1
        native_rc=$?
    else
        (cd "$ROOT_DIR" && LANNER_SELFHOST_INPUT="$ROOT_DIR/$file" "$FRONTEND_DIR/lanner-check-bodies") >"$WORK/native.out" 2>&1
        native_rc=$?
    fi
    set -e
    if [[ "$expect" == pass && ( "$ref_rc" -ne 0 || "$native_rc" -ne 0 ) ]]; then
        echo "FAIL: expected $label case to pass: $file (reference=$ref_rc native=$native_rc)" >&2
        cat "$WORK/reference.out" "$WORK/native.out" >&2
        return 1
    fi
    if [[ "$expect" == fail && ( "$ref_rc" -eq 0 || "$native_rc" -eq 0 ) ]]; then
        echo "FAIL: expected $label case to fail: $file (reference=$ref_rc native=$native_rc)" >&2
        cat "$WORK/reference.out" "$WORK/native.out" >&2
        return 1
    fi
    if [[ "$ref_rc" -eq 0 || "$native_rc" -eq 0 ]]; then
        if [[ "$ref_rc" -ne "$native_rc" ]]; then
            echo "FAIL: $label acceptance mismatch for $file (reference=$ref_rc native=$native_rc)" >&2
            cat "$WORK/reference.out" "$WORK/native.out" >&2
            return 1
        fi
    fi
    printf '  PASS %-8s %s (%s)\n' "$label" "$file" "$expect"
}

printf '[semantic slices] checking bounded Lanner semantic workers against production --check\n'
check_case static tests/bootstrap/static_init/valid_constants.lan pass
check_case static tests/bootstrap/static_init/bad_scalar_type.lan fail
check_case static tests/bootstrap/static_init/bad_array_count.lan fail
check_case static tests/bootstrap/static_init/bad_array_element.lan fail
check_case static tests/bootstrap/static_init/bad_struct_field_type.lan fail
check_case static tests/bootstrap/static_init/bad_struct_missing_field.lan fail
check_case static tests/bootstrap/static_init/bad_struct_duplicate_field.lan fail
check_case static tests/bootstrap/static_init/bad_function_signature.lan fail
check_case static tests/bootstrap/static_init/bad_mixed_width_arithmetic.lan fail
check_case static tests/bootstrap/static_init/bad_string_arithmetic.lan fail
check_case static tests/bootstrap/static_init/bad_float_modulo.lan fail
check_case static tests/bootstrap/static_init/bad_unsigned_overflow.lan fail
check_case static tests/bootstrap/static_init/bad_signed_overflow.lan fail
check_case static tests/bootstrap/static_init/bad_atomic_overflow.lan fail
check_case body tests/bootstrap/function_body/valid_basics.lan pass
check_case body tests/bootstrap/function_body/valid_range_loops.lan pass
check_case body tests/bootstrap/function_body/valid_member_index.lan pass
check_case body tests/bootstrap/function_body/valid_aggregate_projection.lan pass
check_case body tests/bootstrap/function_body/valid_nested_projection.lan pass
check_case body tests/bootstrap/function_body/valid_collection_iteration.lan pass
check_case body tests/bootstrap/function_body/valid_const_projection_write.lan pass
check_case body tests/bootstrap/function_body/valid_returning_branches.lan pass
check_case body tests/bootstrap/function_body/valid_edit_view_projection_write.lan pass
check_case body tests/bootstrap/function_body/valid_slice_array.lan pass
check_case body tests/bootstrap/function_body/valid_slice_view.lan pass
check_case body tests/bootstrap/function_body/bad_local_type.lan fail
check_case body tests/bootstrap/function_body/bad_return_type.lan fail
check_case body tests/bootstrap/function_body/bad_call_argument.lan fail
check_case body tests/bootstrap/function_body/bad_unknown_identifier.lan fail
check_case body tests/bootstrap/function_body/bad_unknown_function.lan fail
check_case body tests/bootstrap/function_body/bad_if_condition.lan fail
check_case body tests/bootstrap/function_body/bad_while_condition.lan fail
check_case body tests/bootstrap/function_body/bad_branch_local_type.lan fail
check_case body tests/bootstrap/function_body/bad_call_arity.lan fail
check_case body tests/bootstrap/function_body/bad_reassignment_type.lan fail
check_case body tests/bootstrap/function_body/bad_float_range.lan fail
check_case body tests/bootstrap/function_body/bad_mixed_range_types.lan fail
check_case body tests/bootstrap/function_body/bad_mutate_loop_variable.lan fail
check_case body tests/bootstrap/function_body/bad_break_outside_loop.lan fail
check_case body tests/bootstrap/function_body/bad_continue_outside_loop.lan fail
check_case body tests/bootstrap/function_body/bad_unknown_field.lan fail
check_case body tests/bootstrap/function_body/bad_noninteger_index.lan fail
check_case body tests/bootstrap/function_body/bad_nonindexable.lan fail
check_case body tests/bootstrap/function_body/bad_fixed_array_oob.lan fail
check_case body tests/bootstrap/function_body/bad_projection_type.lan fail
check_case body tests/bootstrap/function_body/bad_scalar_collection_loop.lan fail
check_case body tests/bootstrap/function_body/bad_string_collection_loop.lan fail
check_case body tests/bootstrap/function_body/bad_struct_unknown_field_body.lan fail
check_case body tests/bootstrap/function_body/bad_struct_missing_field_body.lan fail
check_case body tests/bootstrap/function_body/bad_struct_duplicate_field_body.lan fail
check_case body tests/bootstrap/function_body/bad_array_count_body.lan fail
check_case body tests/bootstrap/function_body/bad_array_element_body.lan fail
check_case body tests/bootstrap/function_body/bad_fallthrough_return.lan fail
check_case body tests/bootstrap/function_body/bad_unreachable_statement.lan fail
check_case body tests/bootstrap/function_body/bad_view_projection_write.lan fail
check_case body tests/bootstrap/function_body/bad_owner_write_while_view_live.lan fail
check_case body tests/bootstrap/function_body/valid_owner_write_after_view_last_use.lan pass
check_case body tests/bootstrap/function_body/bad_shared_exclusive_view_overlap.lan fail
check_case body tests/bootstrap/function_body/bad_shared_reference_while_exclusive_live.lan fail
check_case body tests/bootstrap/function_body/valid_multiple_shared_views.lan pass
check_case body tests/bootstrap/function_body/valid_edit_view_mutation.lan pass
check_case body tests/bootstrap/function_body/bad_owner_rebind_with_live_view.lan fail
check_case body tests/bootstrap/function_body/bad_scalar_rebind_with_live_reference.lan fail
check_case body tests/bootstrap/function_body/valid_disjoint_field_borrow.lan pass
check_case body tests/bootstrap/function_body/bad_same_field_borrow_write.lan fail
check_case body tests/bootstrap/function_body/bad_slice_nonindexable.lan fail
check_case body tests/bootstrap/function_body/bad_slice_noninteger_bound.lan fail
check_case body tests/bootstrap/function_body/bad_slice_fixed_oob.lan fail
check_case body tests/bootstrap/function_body/bad_slice_reversed.lan fail
# Pass 9: borrow-origin/escape checks, local comptime lexical scope, and prior false accepts.
check_case body tests/bootstrap/function_body/valid_return_parameter_view.lan pass
check_case body tests/bootstrap/function_body/valid_return_sliced_parameter_view.lan pass
check_case body tests/bootstrap/function_body/valid_return_reference_parameter.lan pass
check_case body tests/bootstrap/function_body/valid_return_reference_alias_parameter.lan pass
check_case body tests/bootstrap/function_body/valid_local_comptime_condition.lan pass
check_case body tests/bootstrap/function_body/valid_comptime_shadow_scope.lan pass
check_case body tests/bootstrap/function_body/bad_return_local_view.lan fail
check_case body tests/bootstrap/function_body/bad_return_alias_local_view.lan fail
check_case body tests/bootstrap/function_body/bad_return_owned_param_view.lan fail
check_case body tests/bootstrap/function_body/bad_return_local_reference.lan fail
check_case body tests/bootstrap/function_body/bad_return_aggregate_local_view.lan fail
check_case body tests/bootstrap/function_body/bad_comptime_scope_escape.lan fail
check_case body examples/oracle_rejected/view_methods.lan fail
check_case body examples/oracle_rejected/view_empty.lan fail
check_case body examples/oracle_rejected/comptime_bool.lan fail
# The legacy fixture name predates the nested aggregate-origin paths added in Pass 58.
# This local-scoped struct literal has a directly trackable View origin, so both compilers
# should accept it. Do not preserve a stale expected-divergence assertion here.
set +e
"$REFERENCE" "$ROOT_DIR/tests/bootstrap/function_body/conservative_reject_aggregate_view_store.lan" --check >"$WORK/aggregate-reference.out" 2>&1
aggregate_reference_rc=$?
(cd "$ROOT_DIR" && LANNER_SELFHOST_INPUT="$ROOT_DIR/tests/bootstrap/function_body/conservative_reject_aggregate_view_store.lan" "$FRONTEND_DIR/lanner-check-bodies") >"$WORK/aggregate-native.out" 2>&1
aggregate_native_rc=$?
set -e
if [[ "$aggregate_reference_rc" -ne 0 || "$aggregate_native_rc" -ne 0 ]]; then
    echo "FAIL: trackable local aggregate View origin must agree with production (reference=$aggregate_reference_rc native=$aggregate_native_rc)" >&2
    cat "$WORK/aggregate-reference.out" "$WORK/aggregate-native.out" >&2
    exit 1
fi
echo '  PASS body     conservative_reject_aggregate_view_store.lan (tracked local aggregate origin; acceptance agrees)'

echo 'Native bounded semantic slice gates: PASS (tracked local aggregate origin agrees with production)'

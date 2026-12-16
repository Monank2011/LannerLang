#!/usr/bin/env bash
set -euo pipefail

# Build Lanner-written frontend/checking workers using only a Lanner-native
# compiler core plus Clang. This does not invoke the production C++ compiler.
ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
# Windows PE binaries default to a 1 MiB stack reserve, too small for the deep recursive
# checking and emission passes (about 4-8 MiB). Reserve 64 MiB at link time, matching the
# soft limit the driver raises on Linux/macOS. MSVC-target toolchains take /STACK:bytes;
# MinGW/GNU-style linkers take --stack bytes. Non-Windows targets get no extra flag.
stack_link_flags() {
    local triple
    triple="$("$1" --print-target-triple 2>/dev/null | tr -d '\r\n')"
    case "$triple" in
        *windows-msvc*) printf '%s' '-Wl,/STACK:67108864' ;;
        *windows*|*mingw*) printf '%s' '-Wl,--stack,67108864' ;;
        *) : ;;
    esac
}

CORE="${1:-${LANNER_NATIVE_CORE:-}}"
CLANG_REQUEST="${2:-${LANNER_BOOTSTRAP_CLANG:-clang}}"
OUT_DIR="${3:-$ROOT_DIR/dist-native/bin/frontend}"
CLANG="$(command -v "$CLANG_REQUEST" || true)"

if [[ -z "$CORE" || ! -x "$CORE" ]]; then
    echo 'error: pass a Lanner-native core executable as argument 1 or set LANNER_NATIVE_CORE' >&2
    exit 2
fi
if [[ -z "$CLANG" || ! -x "$CLANG" ]]; then
    echo "error: Clang not found: $CLANG_REQUEST" >&2
    exit 2
fi

mkdir -p "$OUT_DIR"
OUT_DIR="$(cd "$OUT_DIR" && pwd)"
WORK="$(mktemp -d "${TMPDIR:-/tmp}/lanner-frontend-build.XXXXXXXX")"
trap 'rm -rf "$WORK"' EXIT

build_worker() {
    local source="$1" output="$2"
    printf '  native compile %-28s -> %s\n' "$source" "$output"
    if ! "$CORE" "$ROOT_DIR/selfhost/frontend/$source" --emit-llvm >"$WORK/worker.ll"; then
        echo "error: native core could not emit LLVM for $source" >&2
        exit 1
    fi
    if ! "$CLANG" -O1 -Wno-override-module $(stack_link_flags "$CLANG") "$WORK/worker.ll" -o "$WORK/worker"; then
        echo "error: Clang could not assemble native frontend worker $source" >&2
        exit 1
    fi
    install -m 0755 "$WORK/worker" "$OUT_DIR/$output"
    bash "$ROOT_DIR/tools/verify_native_no_cpp_linkage.sh" "$OUT_DIR/$output"
}

build_worker parse_dump.lan lanner-dump-ast
build_worker comptime_dump.lan lanner-dump-comptime
build_worker decls_dump.lan lanner-dump-decls
build_worker staticcheck_dump.lan lanner-check-static
build_worker bodycheck_dump.lan lanner-check-bodies

cat >"$OUT_DIR/README.md" <<'README'
# Lanner-native frontend workers

These standalone workers are compiled from `selfhost/frontend/*.lan` by the
Lanner-native compiler core and Clang. No C++ compiler implementation is used
in their build or execution path.

- `lanner-dump-ast`: Lanner lexer/parser canonical AST output.
- `lanner-dump-comptime`: Lanner comptime value and fixed-array-size output.
- `lanner-dump-decls`: Lanner declaration registry/checker output.
- `lanner-check-static`: bounded static-initializer typechecking pass.
- `lanner-check-bodies`: bounded function-body typechecking pass. It includes
  a limited local borrow/liveness analysis for `&`/`&mut` and `View`/`EditView`:
  conflicting overlapping borrows are rejected, writes through a live shared
  view are rejected, writes through an exclusive `EditView` are allowed, disjoint
  struct fields remain independent, and tracked borrows expire after their last
  syntactic use in the supported statement subset. Unsupported body constructs
  are skipped rather than claimed as checked; this is not the full production
  checker or a complete escape/move/control-flow analysis.

Pass input through `LANNER_SELFHOST_INPUT=/path/to/file.lan` when invoking a
worker directly. The `lanner-native-driver.sh` wrapper exposes these as CLI modes.
README

echo "Native frontend workers built in: $OUT_DIR"

#!/usr/bin/env bash
# Build the C++ reference oracle from the shipped src/ tree, without CMake.
#
# Usage: tools/build_reference_oracle.sh OUT_BINARY [CXX]
#   OUT_BINARY  where to write the oracle executable
#   CXX         optional C++ compiler; default: clang++-18, then clang++, then g++
#
# Use this, not any prebuilt binary, as the reference for parity and DDC. The flags below are the
# ones used for the pass-104 reference builds: C++17 without extensions, -O1, -fno-strict-aliasing.
# LANNER_CLANG_EXECUTABLE names the clang the oracle calls for final code generation.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT="${1:?usage: build_reference_oracle.sh OUT_BINARY [CXX]}"
CXX_BIN="${2:-}"
if [[ -z "$CXX_BIN" ]]; then
    CXX_BIN="$(command -v clang++-18 || command -v clang++ || command -v g++ || true)"
fi
[[ -n "$CXX_BIN" ]] || { echo "error: no C++ compiler found (need clang++-18, clang++ or g++)" >&2; exit 2; }
CLANG_EXE="${LANNER_CLANG_EXECUTABLE:-clang-18}"

SOURCES=(
    src/lexer/lexer.cpp
    src/parser/parser.cpp
    src/parser/ast_dump.cpp
    src/sema/symbol_table.cpp
    src/sema/typechecker.cpp
    src/sema/ownership_cfg.cpp
    src/sema/comptime_dump.cpp
    src/sema/decl_dump.cpp
    src/comptime/comptime_eval.cpp
    src/diagnostics/diagnostic.cpp
    src/main.cpp
    src/driver/compiler_driver.cpp
    src/driver/module_namespaces.cpp
    src/driver/compiler_driver_mobile.cpp
    src/driver/compiler_driver_game.cpp
    src/codegen/llvm_codegen.cpp
)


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

WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT
objs=()
for s in "${SOURCES[@]}"; do
    o="$WORK/$(echo "$s" | tr '/' '_').o"
    echo "compile $s"
    "$CXX_BIN" -std=c++17 -O1 -fno-strict-aliasing \
        -DLANNER_CLANG_EXECUTABLE=\"$CLANG_EXE\" \
        -DLANNER_RUNTIME_SOURCE=\"$ROOT/src/runtime/lanner_runtime.c\" \
        -I"$ROOT/src" -c "$ROOT/$s" -o "$o"
    objs+=("$o")
done
# Reserve a 64 MiB stack for the oracle itself when its toolchain targets Windows
# (native Windows build or cross compile); other platforms size the stack at run time.
ORACLE_STACK_FLAGS="$(stack_link_flags "$CXX_BIN")"
"$CXX_BIN" "${objs[@]}" $ORACLE_STACK_FLAGS -o "$OUT"
echo "built reference oracle: $OUT ($("$CXX_BIN" --version | head -1))"

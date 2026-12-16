#!/usr/bin/env bash
set -euo pipefail

if [[ $# -ne 1 ]]; then
    echo "usage: $0 <native-compiler-binary>" >&2
    exit 2
fi
BIN="$1"
if [[ ! -x "$BIN" ]]; then
    echo "error: native compiler is missing or not executable: $BIN" >&2
    exit 2
fi

# The native self-hosted compiler should be generated from Lanner -> LLVM and
# linked against the platform C runtime, not the C++ compiler implementation.
if command -v ldd >/dev/null 2>&1; then
    DEPS="$(ldd "$BIN" 2>&1 || true)"
    if grep -Eiq 'libstdc\+\+|libc\+\+|libcxxabi' <<<"$DEPS"; then
        echo "error: native compiler links a C++ runtime:" >&2
        echo "$DEPS" >&2
        exit 1
    fi
fi

# If a symbol reader is available, reject obvious C++ runtime/compiler symbols.
# This is a useful regression check, not a proof that all source-level C++ has
# been removed from the repository or that the native language is feature-equal.
if command -v nm >/dev/null 2>&1; then
    SYMBOLS="$(nm -C "$BIN" 2>/dev/null || true)"
    if grep -Eiq 'std::|__cxx11|__gxx_personality|__dynamic_cast|typeinfo for ' <<<"$SYMBOLS"; then
        echo "error: C++-specific symbols found in native compiler:" >&2
        grep -Ei 'std::|__cxx11|__gxx_personality|__dynamic_cast|typeinfo for ' <<<"$SYMBOLS" >&2
        exit 1
    fi
fi

echo "native compiler linkage check: PASS (no detected C++ runtime or C++ symbols)"

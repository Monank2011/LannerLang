#!/usr/bin/env bash
set -euo pipefail

# Rebuild the Lanner-native compiler without compiling or invoking the C++
# production compiler. A previously built Lanner-native stage-0 seed is required.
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

SEED="${LANNER_NATIVE_SEED:-}"
OUT_DIR="${LANNER_NATIVE_BOOTSTRAP_DIR:-$ROOT_DIR/build-native-seeded-bootstrap}"
CLANG_REQUEST="${LANNER_BOOTSTRAP_CLANG:-clang}"
CLANG="$(command -v "$CLANG_REQUEST" || true)"
STAGE1_OPT="${LANNER_NATIVE_STAGE1_OPT:-0}"
OPT="${LANNER_NATIVE_BOOTSTRAP_OPT:-1}"

if [[ -z "$SEED" || ! -x "$SEED" ]]; then
    echo 'error: set LANNER_NATIVE_SEED to an executable Lanner native-core stage-0 seed' >&2
    echo '       Example: LANNER_NATIVE_SEED=/path/to/bin/lanner-native-core bash tools/bootstrap_native_seed.sh' >&2
    exit 2
fi
if [[ -z "$CLANG" || ! -x "$CLANG" ]]; then
    echo 'error: Clang is required to assemble the generated LLVM IR' >&2
    exit 2
fi
if [[ ! "$OPT" =~ ^[0-3]$ || ! "$STAGE1_OPT" =~ ^[0-3]$ ]]; then
    echo 'error: native bootstrap optimization levels must be one of 0, 1, 2, or 3' >&2
    exit 2
fi

SEED="$(cd "$(dirname "$SEED")" && pwd)/$(basename "$SEED")"
mkdir -p "$OUT_DIR"
OUT_DIR="$(cd "$OUT_DIR" && pwd)"
STAGE1="$OUT_DIR/stage1-native-seeded"
STAGE2_LL="$OUT_DIR/stage2-native-seeded.ll"
STAGE2="$OUT_DIR/stage2-native-seeded"
STAGE3_LL="$OUT_DIR/stage3-native-seeded.ll"
STAGE3="$OUT_DIR/lanner-native-core"

printf '[1/8] native stage-0 seed -> stage 1 compiler (Clang optimization O%s)\n' "$STAGE1_OPT"
# Stage 1 is emitted by the seed core directly, not through the driver: the driver needs frontend
# workers, and those are only built from the stage-3 core below. Frontend workers are built later.
(
    cd "$ROOT_DIR"
    LANNER_SELFHOST_INPUT=selfhost/compiler.lan "$SEED" > "$OUT_DIR/stage1-native-seeded.ll"
)
"$CLANG" "-O$STAGE1_OPT" -Wno-override-module $(stack_link_flags "$CLANG") "$OUT_DIR/stage1-native-seeded.ll" -o "$STAGE1"

printf '[2/8] native stage 1 -> stage 2 LLVM\n'
(
    cd "$ROOT_DIR"
    LANNER_SELFHOST_INPUT=selfhost/compiler.lan "$STAGE1" > "$STAGE2_LL"
)

printf '[3/8] assemble stage 2 compiler with Clang -O%s\n' "$OPT"
STACK_FLAGS="$(stack_link_flags "$CLANG")"
"$CLANG" "-O$OPT" -Wno-override-module $STACK_FLAGS "$STAGE2_LL" -o "$STAGE2"

printf '[4/8] native stage 2 -> stage 3 LLVM\n'
(
    cd "$ROOT_DIR"
    LANNER_SELFHOST_INPUT=selfhost/compiler.lan "$STAGE2" > "$STAGE3_LL"
)

printf '[5/8] enforce the recursive fixed point\n'
if ! cmp -s "$STAGE2_LL" "$STAGE3_LL"; then
    echo 'native-seeded bootstrap mismatch: stage-2 and stage-3 LLVM differ' >&2
    sha256sum "$STAGE2_LL" "$STAGE3_LL" >&2
    exit 1
fi
sha256sum "$STAGE2_LL" "$STAGE3_LL"
"$CLANG" "-O$OPT" -Wno-override-module $STACK_FLAGS "$STAGE3_LL" -o "$STAGE3"

printf '[6/8] build the frontend workers with the stage-3 core and verify the toolchain lane\n'
bash "$ROOT_DIR/tools/verify_native_no_cpp_linkage.sh" "$STAGE3"
FRONTEND_DIR="$OUT_DIR/frontend"
bash "$ROOT_DIR/tools/build_native_frontend_tools.sh" "$STAGE3" "$CLANG" "$FRONTEND_DIR"
export LANNER_NATIVE_FRONTEND_DIR="$FRONTEND_DIR"
LANNER_NATIVE_CORE="$STAGE3" LANNER_CLANG="$CLANG" \
    LANNER_NATIVE_DRIVER="$ROOT_DIR/tools/lanner-native-driver.sh" \
    bash "$ROOT_DIR/tools/verify_native_driver.sh"

printf '[7/8] smoke-test the native-seeded result\n'

LANNER_NATIVE_CORE="$STAGE3" \
    "$ROOT_DIR/tools/lanner-native-driver.sh" "$ROOT_DIR/examples/hello.lan" --run

printf '[8/8] run the native self-host executable corpus using stage 3 as the driver\n'
LANNER_NATIVE_SELFHOST_CORE="$STAGE3" LANNER_CLANG="$CLANG" \
    bash "$ROOT_DIR/tools/verify_native_selfhost.sh"
printf '\nNative-seeded bootstrap passed. Stage-3 compiler: %s\n' "$STAGE3"
printf 'This path does not invoke C++, CMake, or the production C++ compiler.\n'
printf 'It verifies the implemented native subset only; full production feature parity is tracked separately.\n'

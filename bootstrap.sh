#!/usr/bin/env bash
set -euo pipefail

# Official native bootstrap entry point.
#
# Trust root: bootstrap/seed/lanner-native-seed.ll.gz. This is a Lanner-native LLVM IR snapshot
# of the compiler's own output. It is pinned by SHA-256 (bootstrap/seed/SEED.sha256), and it must
# regenerate itself byte-for-byte from selfhost/compiler.lan before anything is built from it.
# No C++ compiler and no externally supplied binary takes part. Clang/LLVM is the platform
# toolchain and remains an external dependency.
ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
OUT_DIR="${LANNER_NATIVE_BOOTSTRAP_DIR:-$ROOT_DIR/build-native-seeded-bootstrap}"
RELEASE_DIR="${LANNER_NATIVE_RELEASE_DIR:-$ROOT_DIR/dist-native}"
CLANG="${LANNER_BOOTSTRAP_CLANG:-$(command -v clang || true)}"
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

SEED_GZ="$ROOT_DIR/bootstrap/seed/lanner-native-seed.ll.gz"
SEED_PIN="$ROOT_DIR/bootstrap/seed/SEED.sha256"
MANIFEST="$ROOT_DIR/SHA256SUMS.txt"

if [[ -z "$CLANG" || ! -x "$CLANG" ]]; then
    echo 'error: Clang is required to assemble Lanner-generated LLVM IR' >&2
    exit 2
fi
# The seed compiler validates the IR it emits by calling $LANNER_CLANG, so pin it to the Clang in use.
export LANNER_CLANG="$CLANG"

printf '[0/8] verify the source manifest\n'
bash "$ROOT_DIR/tools/verify_sha256sums.sh" "$ROOT_DIR" "$MANIFEST"

printf '[0/8] unpack the trust-root seed and check its pin\n'
mkdir -p "$OUT_DIR/seed"
SEED_LL="$OUT_DIR/seed/lanner-native-seed.ll"
gzip -dc "$SEED_GZ" > "$SEED_LL"
want="$(awk 'NR==1 {print $1}' "$SEED_PIN")"
got="$(sha256sum "$SEED_LL" | awk '{print $1}')"
if [[ "$got" != "$want" ]]; then
    echo "error: trust-root seed hash mismatch: want $want, got $got" >&2
    exit 1
fi

printf '[0/8] assemble the seed compiler with Clang\n'
SEED="$OUT_DIR/seed/lanner-native-seed"
STACK_FLAGS="$(stack_link_flags "$CLANG")"
"$CLANG" -O1 -Wno-override-module $STACK_FLAGS "$SEED_LL" -o "$SEED"

printf '[0/8] the seed must reproduce its own IR from selfhost/compiler.lan\n'
(
    cd "$ROOT_DIR"
    LANNER_SELFHOST_INPUT=selfhost/compiler.lan "$SEED" > "$OUT_DIR/seed/seed-regen.ll"
)
if ! cmp -s "$SEED_LL" "$OUT_DIR/seed/seed-regen.ll"; then
    echo 'error: trust-root seed does not reproduce itself' >&2
    exit 1
fi

LANNER_NATIVE_SEED="$SEED" \
LANNER_NATIVE_BOOTSTRAP_DIR="$OUT_DIR" \
LANNER_BOOTSTRAP_CLANG="$CLANG" \
bash "$ROOT_DIR/tools/bootstrap_native_seed.sh"

CORE="$OUT_DIR/lanner-native-core"
[[ -x "$CORE" ]] || { echo "error: bootstrap did not produce $CORE" >&2; exit 1; }
mkdir -p "$RELEASE_DIR/bin" "$RELEASE_DIR/share/lanner/docs"
install -m 0755 "$CORE" "$RELEASE_DIR/bin/lanner-native-core"
install -m 0755 "$ROOT_DIR/tools/lanner-native-driver.sh" "$RELEASE_DIR/bin/lanner"
mkdir -p "$RELEASE_DIR/share/lanner/runtime"
install -m 0644 "$ROOT_DIR/src/runtime/lanner_runtime.c" "$RELEASE_DIR/share/lanner/runtime/lanner_runtime.c"

# Build the Lanner-written parser/comptime/declaration/semantic workers with the
# freshly generated native stage-3 core, never with the production C++ compiler.
bash "$ROOT_DIR/tools/build_native_frontend_tools.sh" "$CORE" "$CLANG" "$RELEASE_DIR/bin/frontend"

# Regression gate for the installed driver: runtime-backed programs must link and match the C++ oracle
# exit codes (process, sync and dynamic-array runtime helpers). Without the runtime link these fail at link.
printf '[regression] runtime-backed examples through the installed driver\n'
for spec in backend_process:42 backend_sync:42 dynamic_array_capacity:3 regex_family:42 backend_poller:42 net_clock_family:42 net_raw_family:42 backend_network:42 backend_cloud:42 cpu_simd:6 scalar_reference:12 static_function_pointer:42 function_pointer_calls:7 selfhost_bootstrap:2 memory_ownership:13 push_struct_literals:5 guard_loop_control:4 range_loops:0 atomic_fetch_values:8 atomic_threads:41 thread_ctx:123 raw_pointer_roundtrip:7 ffi_qsort:210 raw_index_pointer:1 uci_engine:0 systems_intrinsics:2 systems_low_level:38 nnue_simd_kernel:42 simd_negative_lanes:216 ml_autodiff:0 ml_tensor:0 deref_method_call:104; do
    name="${spec%%:*}"
    want="${spec##*:}"
    set +e
    stdin_file="$ROOT_DIR/examples/$name.stdin"
    [[ -f "$stdin_file" ]] || stdin_file=/dev/null
    "$RELEASE_DIR/bin/lanner" "$ROOT_DIR/examples/$name.lan" --run <"$stdin_file" >/dev/null 2>&1
    got=$?
    set -e
    if [[ "$got" != "$want" ]]; then
        echo "error: runtime-backed example $name exited $got, expected $want (runtime link or behaviour)" >&2
        exit 1
    fi
    printf 'PASS %s (exit %s)\n' "$name" "$got"
done

# devops_script takes two arguments and writes files in its working directory, so it runs with arguments from an empty temp dir.
devops_tmp="$(mktemp -d)"
set +e
(cd "$devops_tmp" && "$RELEASE_DIR/bin/lanner" "$ROOT_DIR/examples/devops_script.lan" --script -- alpha BETA >/dev/null 2>&1)
devops_got=$?
set -e
rm -rf "$devops_tmp"
if [[ "$devops_got" != "42" ]]; then
    echo "error: devops_script exited $devops_got with arguments alpha BETA, expected 42" >&2
    exit 1
fi
printf 'PASS devops_script (exit %s, with arguments)\n' "$devops_got"
for doc in NATIVE_SELFHOST_RELEASE.md SELFHOST_DRIVER_MIGRATION.md; do
    if [[ -f "$ROOT_DIR/docs/$doc" ]]; then
        install -m 0644 "$ROOT_DIR/docs/$doc" "$RELEASE_DIR/share/lanner/docs/$doc"
    fi
done
cat > "$RELEASE_DIR/README.md" <<'README'
# Lanner 4.0.0 native bootstrap distribution

This distribution was rebuilt from the self-reproducing Lanner-native trust-root seed
(bootstrap/seed/lanner-native-seed.ll.gz) through stages 1, 2, and 3. The stage-2 and stage-3 LLVM outputs were checked byte-for-byte.
No C++ compiler, CMake production build, or production C++ compiler was invoked
by the native bootstrap script. Clang/LLVM and the hosted C runtime remain
external platform dependencies.

Use `bin/lanner --help` for the supported native toolchain interface. The
Lanner-written AST/comptime/declaration workers and bounded semantic passes are
installed under `bin/frontend/` and exposed by native CLI modes.

Important scope boundary: this is the verified native compiler subset, not yet
a feature-equivalent replacement for the full production compiler. The native
checker/backend and project-generation workflows still have documented gaps.
The C++ production implementation is retained as a reference until differential
parity is established; do not treat this subset bundle as the full production
C++ distribution.
README
(cd "$RELEASE_DIR" && find bin -type f -print0 | sort -z | xargs -0 sha256sum > SHA256SUMS)
{
    echo 'Lanner native C++-free seeded bootstrap distribution'
    echo "Core SHA-256: $(sha256sum "$RELEASE_DIR/bin/lanner-native-core" | awk '{print $1}')"
    echo 'Bootstrap mode: native seed -> stage 1 -> stage 2 -> stage 3'
    echo 'Stage-2/stage-3 equality: verified by tools/bootstrap_native_seed.sh'
    echo 'Native example corpus: verified by tools/bootstrap_native_seed.sh'
    echo 'Full production feature parity: incomplete; see bootstrap report and docs/BOOTSTRAP_COMPLETION_AUDIT.md'
} > "$RELEASE_DIR/MANIFEST.txt"
printf '\nC++-free native bootstrap distribution created at: %s\n' "$RELEASE_DIR"

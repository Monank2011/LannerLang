#!/usr/bin/env bash
# Toolchain-only driver for the Lanner-generated native LLVM compiler.
# This wrapper never invokes or links the C++ production compiler: it asks the
# Lanner native core to emit LLVM, then asks Clang to assemble/link that IR.
set -euo pipefail

# Windows PE binaries default to a 1 MiB stack reserve, too small for the deep recursive
# checking and emission passes (about 4-8 MiB). Reserve 64 MiB at link time, matching the
# soft limit raised above on Linux/macOS. MSVC-target toolchains take /STACK:bytes;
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


# The native core recurses once per expression level: about 4 MB of stack at the 2048-level limit.
# Raise the soft stack limit where the system allows it (a no-op when it is already large enough).
stack_now="$(ulimit -s)"
if [[ "$stack_now" != unlimited ]] && (( stack_now < 65536 )); then
    ulimit -s 65536 2>/dev/null || true
fi

SELF_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "$SELF_DIR/.." && pwd)"
if [[ -n "${LANNER_NATIVE_CORE:-}" ]]; then
    CORE="$LANNER_NATIVE_CORE"
elif [[ -x "$SELF_DIR/lanner-native-core" ]]; then
    CORE="$SELF_DIR/lanner-native-core"
elif [[ -x "$ROOT_DIR/build-native-selfhost-release/stage3-native-llvm" ]]; then
    CORE="$ROOT_DIR/build-native-selfhost-release/stage3-native-llvm"
else
    echo "lanner-native: cannot find the Lanner-generated compiler core; set LANNER_NATIVE_CORE" >&2
    exit 127
fi
CLANG="${LANNER_CLANG:-}"
if [[ -z "$CLANG" ]]; then
    # Newest first, so a machine with only a recent LLVM (24, 25, ...) is found without renaming anything.
    for (( candidate_major = 60; candidate_major >= 15; candidate_major-- )); do
        if command -v "clang-$candidate_major" >/dev/null 2>&1; then CLANG="$(command -v "clang-$candidate_major")"; break; fi
    done
    if [[ -z "$CLANG" ]] && command -v clang >/dev/null 2>&1; then CLANG="$(command -v clang)"; fi
fi
CLANG_MAJOR=""
if [[ -n "$CLANG" ]]; then
    CLANG_MAJOR="$("$CLANG" --version 2>/dev/null | sed -n 's/.*version \([0-9][0-9]*\).*/\1/p' | head -1)"
    if [[ -n "$CLANG_MAJOR" ]] && (( CLANG_MAJOR < 15 )); then
        echo "lanner-native: Clang/LLVM 15 or newer is required; '$CLANG' is LLVM $CLANG_MAJOR (set LANNER_CLANG to a newer clang)" >&2
        exit 127
    fi
fi
# Clang is only needed by the IR-emitting and linking modes. The source-inspection
# modes below (help, version, checks, dumps, expand-imports) work without a Clang
# install, so the driver must not exit before it has parsed the requested mode.
# require_clang is invoked after argument parsing for llvm/object/asm/build/run/script.
require_clang() {
    if [[ -z "$CLANG" ]]; then
        echo "lanner-native: Clang/LLVM 15 or newer is required for this mode (the emitted IR is validated and linked with Clang); install it or set LANNER_CLANG" >&2
        exit 127
    fi
}
if [[ -n "$CLANG" ]]; then
    export LANNER_CLANG="$CLANG"
fi

usage() {
    cat <<'HELP'
Lanner 4.0.0 native toolchain driver
Usage: lanner <file.lan> [mode] [options] [-- program-args]

Modes:
  --check          run native core + Lanner declaration/static/body checks
  --emit-llvm      emit LLVM IR optimized with the selected profile (-raw preserves emitted IR)
  --emit-object    emit a native object file using Clang
  --emit-asm       emit assembly using Clang
  --run            compile and launch a temporary executable
  --script         compile and launch, forwarding arguments after --
  --dump-tokens    dump tokens with the Lanner-written lexer
  --dump-ast       dump the AST with the Lanner-written parser
  --dump-comptime  dump Lanner comptime values and fixed-array sizes
  --dump-decls     dump the Lanner-checked declaration registry
  --check-static   validate supported static initializer semantics
  --check-bodies   validate the explicitly supported function-body/borrow subset
  --expand-imports emit flattened source with module namespaces resolved

Options:
  -o PATH          output file for IR/object/assembly/executable modes
  -raw             emit/compile with LLVM optimization disabled (-O0)
  -balance         conservative optimizations (-O1), portable target baseline
  -fast            strong general optimizations (-O2), portable target baseline (default)
  -superfast       aggressive optimizations (-O3) + host CPU tuning; host-specific binary
  -native          tune code for this host CPU (-march=native / -mcpu=native); combine with any profile
  --target TRIPLE  select a Clang target triple
  --sysroot PATH   select a Clang sysroot
  --linker NAME    select a Clang linker (for example lld or mold)
  --linker-script PATH  use a linker script for executable builds
  --link ARG       pass one extra argument to the final executable link
  --entry SYMBOL   set the entry symbol (required by --freestanding executables)
  --freestanding   no hosted runtime or startup: link with -nostdlib, enter at --entry SYMBOL
  --help, -h       show this help
  --version        show the native-core version

Profile notes: `-balance` and `-fast` keep the selected target's portable baseline ISA.
`-native` independently specializes code generation for the build host and can be combined
with `-raw`, `-balance`, or `-fast`; it cannot be combined with `--target` or `--sysroot`.
`-superfast` remains the convenience combination of `-O3` plus host CPU tuning. Host tuning
may emit instructions unavailable on older CPUs. Executable `-superfast` links use ThinLTO
when `ld.lld` is available and no custom linker setup blocks it. Profiles affect code
generation, not semantic checking.
Clang/LLVM 15+ is required by --emit-llvm, --emit-object, --emit-asm, executable builds,
--run and --script. The help, version, check, dump and expand-imports modes work without it.

Scope: this driver never delegates compiler semantics to C++. `--check` runs
the native core checker, then its integrated Lanner-written declaration/static/body
checker over the import-expanded source. The body checker is a bounded semantic slice.
It reports `LANNER_CHECK_STATUS=complete` only when every hosted body was checked; skipped
or unsupported bodies produce `LANNER_CHECK_STATUS=partial` and a nonzero result, blocking
code generation instead of implying full validation. `--check-static` and `--check-bodies`
expose those workers directly (`--check-bodies` returns 0 for complete, 2 for partial, and
1 for a semantic/parse rejection). Web/mobile/game project generation and unsupported
language constructs are not silently delegated to C++.
HELP
}

if [[ "${1:-}" == "--help" || "${1:-}" == "-h" ]]; then usage; exit 0; fi
if [[ "${1:-}" == "--version" ]]; then exec "$CORE" --version; fi

MODE="build"
MODE_SET=0
INPUT=""
OUTPUT=""
PROFILE="fast"
PROFILE_SET=0
NATIVE_TUNING=0
TARGET=""
SYSROOT=""
LINKER=""
LINKER_SCRIPT=""
ENTRY=""
FREESTANDING=0
WEB=0
LINK_ARGS=()
PROGRAM_ARGS=()
AFTER_SEPARATOR=0

set_mode() {
    local next="$1"
    if [[ "$MODE_SET" -ne 0 && "$MODE" != "$next" ]]; then
        echo "lanner-native: choose only one compilation mode" >&2
        exit 2
    fi
    MODE="$next"
    MODE_SET=1
}

while (($#)); do
    arg="$1"
    shift
    if [[ "$AFTER_SEPARATOR" -eq 1 ]]; then
        PROGRAM_ARGS+=("$arg")
        continue
    fi
    case "$arg" in
        --)
            AFTER_SEPARATOR=1
            ;;
        --check) set_mode check ;;
        --emit-llvm) set_mode llvm ;;
        --emit-object) set_mode object ;;
        --emit-asm) set_mode asm ;;
        --run) set_mode run ;;
        --script) set_mode script ;;
        --dump-tokens) set_mode tokens ;;
        --dump-ast) set_mode ast ;;
        --dump-comptime) set_mode comptime ;;
        --dump-decls) set_mode decls ;;
        --check-static) set_mode check-static ;;
        --check-bodies) set_mode check-bodies ;;
        --expand-imports) set_mode expand ;;
        -raw|-balance|-fast|-superfast)
            if [[ "$PROFILE_SET" -ne 0 ]]; then
                echo 'lanner-native: choose only one optimization profile (-raw, -balance, -fast, or -superfast)' >&2
                exit 2
            fi
            PROFILE="${arg#-}"
            PROFILE_SET=1
            ;;
        -native)
            NATIVE_TUNING=1
            ;;
        -O0|-O1|-O2|-O3)
            echo "lanner-native: '$arg' is a legacy LLVM level; use -raw, -balance, -fast, or -superfast" >&2
            exit 2
            ;;
        --target)
            (($#)) || { echo 'lanner-native: --target requires a triple' >&2; exit 2; }
            TARGET="$1"; shift ;;
        --target=*) TARGET="${arg#*=}"; [[ -n "$TARGET" ]] || { echo 'lanner-native: --target requires a triple' >&2; exit 2; } ;;
        --sysroot)
            (($#)) || { echo 'lanner-native: --sysroot requires a path' >&2; exit 2; }
            SYSROOT="$1"; shift ;;
        --sysroot=*) SYSROOT="${arg#*=}"; [[ -n "$SYSROOT" ]] || { echo 'lanner-native: --sysroot requires a path' >&2; exit 2; } ;;
        --linker)
            (($#)) || { echo 'lanner-native: --linker requires a name' >&2; exit 2; }
            LINKER="$1"; shift ;;
        --linker-script)
            (($#)) || { echo 'lanner-native: --linker-script requires a path' >&2; exit 2; }
            LINKER_SCRIPT="$1"; shift ;;
        --freestanding) FREESTANDING=1 ;;
        --web) WEB=1 ;;
        --entry)
            (($#)) || { echo 'lanner-native: --entry requires a symbol' >&2; exit 2; }
            ENTRY="$1"; shift ;;
        --link)
            (($#)) || { echo 'lanner-native: --link requires an argument' >&2; exit 2; }
            LINK_ARGS+=("$1"); shift ;;
        -o)
            (($#)) || { echo 'lanner-native: -o requires a path' >&2; exit 2; }
            OUTPUT="$1"; shift ;;
        --backend=auto|--backend=llvm) ;;
        --backend=hir)
            echo 'lanner-native: --backend=hir was retired; use --backend=llvm' >&2; exit 2 ;;
        --web|--android|--ios|--mobile-project|--game-project|--game-name|--game-backend|--mobile-name|--bundle-id|--deployment|--abi|--emit-hir|--emit-llvm-hir|--emit-opt-hir|--emit-opt-llvm-hir|--keep-symbols)
            echo "lanner-native: '$arg' requires production project/toolchain features not yet migrated" >&2; exit 2 ;;
        -* )
            echo "lanner-native: unsupported option '$arg'; use --help" >&2
            exit 2 ;;
        * )
            if [[ -z "$INPUT" ]]; then INPUT="$arg";
            elif [[ "$INPUT" != "$arg" ]]; then
                echo 'lanner-native: multiple input files are not supported' >&2; exit 2
            fi ;;
    esac
done

if [[ -z "$INPUT" ]]; then
    echo 'lanner-native: input file required' >&2
    usage >&2
    exit 2
fi
if [[ ! -f "$INPUT" ]]; then
    echo "lanner-native: input file not found: $INPUT" >&2
    exit 1
fi

# IR emission and linking go through Clang (the native core validates its emitted
# IR with Clang, and object/assembly/executable builds assemble and link with it).
# Every other mode keeps working on a machine without a Clang install.
case "$MODE" in
    llvm|object|asm|build|run|script) require_clang ;;
esac

# --web: a wasm32 Web module. The checker sees LANNER_NATIVE_WEB=1 (Web namespace allowed). Code generation for the
# web target waits on pointer-width lowering in the native backend, so emission fails closed instead of guessing.
if (( WEB )); then
    if [[ "$TARGET" != wasm32* ]]; then
        echo 'lanner-native: --web requires a wasm32 target triple' >&2
        exit 1
    fi
    case "$MODE" in
        object|asm)
            echo 'lanner-native: --web produces a WebAssembly module; do not combine it with --emit-object or --emit-asm' >&2
            exit 1 ;;
        run|script)
            echo 'lanner-native: --web modules run in a browser; build with -o and load the generated loader, or use --run with the C++ oracle' >&2
            exit 1 ;;
    esac
    export LANNER_NATIVE_WEB=1
fi

# A cross target sets the IR triple and the pointer width in the core (LANNER_NATIVE_TARGET), as the oracle does.
if [[ -n "$TARGET" ]]; then export LANNER_NATIVE_TARGET="$TARGET"; fi

# Freestanding builds: the core reads LANNER_NATIVE_ENTRY to make the entry symbol external and to
# skip the `main` requirement. Executables must name their entry, matching the C++ production driver.
if (( FREESTANDING )); then
    if [[ "$MODE" == build || "$MODE" == run || "$MODE" == script ]] && [[ -z "$ENTRY" ]]; then
        echo 'lanner-native: freestanding executable builds require --entry <symbol>' >&2
        exit 1
    fi
    if [[ -n "$ENTRY" ]]; then export LANNER_NATIVE_ENTRY="$ENTRY"; fi
fi

# Optimization level and CPU targeting are independent controls. -native can
# accompany any profile; -superfast is the convenience combination of -O3
# plus host CPU tuning. Host-specific flags are applied exactly once.
OPT_FLAGS=()
HOST_CPU_FLAGS=()
# The LLVM host-CPU probe can warn about valid host feature sets (for example AVX10 widths on some
# hosts). Those warnings are not Lanner diagnostics, so they are silenced for -native builds only.
NATIVE_WARNING_FLAGS=(-Wno-invalid-feature-combination -Wno-unknown-warning-option)
case "$PROFILE" in
    raw)
        OPT_FLAGS=(-O0)
        ;;
    balance)
        OPT_FLAGS=(-O1)
        ;;
    fast)
        OPT_FLAGS=(-O2)
        ;;
    superfast)
        OPT_FLAGS=(-O3)
        NATIVE_TUNING=1
        ;;
    *)
        echo "lanner-native: internal unknown optimization profile '$PROFILE'" >&2
        exit 2
        ;;
esac

if [[ "$NATIVE_TUNING" -eq 1 ]]; then
    if [[ -n "$TARGET" || -n "$SYSROOT" ]]; then
        echo 'lanner-native: -native is host-specific and cannot be combined with --target or --sysroot; remove -native or build for the host' >&2
        exit 2
    fi
    HOST_ARCH="$(uname -m 2>/dev/null || printf unknown)"
    case "$HOST_ARCH" in
        x86_64|amd64|i386|i486|i586|i686)
            HOST_CPU_FLAGS=(-march=native)
            ;;
        aarch64|arm64)
            HOST_CPU_FLAGS=(-mcpu=native)
            ;;
        *)
            echo "lanner-native: host CPU tuning is not implemented for '$HOST_ARCH'; remove -native or add target-specific support" >&2
            exit 2
            ;;
    esac
    if ! printf 'int lanner_native_probe;\n' | "$CLANG" "${HOST_CPU_FLAGS[@]}" -x c -fsyntax-only - >/dev/null 2>&1; then
        echo "lanner-native: Clang '$CLANG' cannot apply host CPU flags for '$HOST_ARCH'" >&2
        exit 2
    fi
    OPT_FLAGS+=("${HOST_CPU_FLAGS[@]}")
    OPT_FLAGS+=("${NATIVE_WARNING_FLAGS[@]}")
fi

FRONTEND_DIR="${LANNER_NATIVE_FRONTEND_DIR:-$SELF_DIR/frontend}"
if [[ ! -d "$FRONTEND_DIR" && -d "$ROOT_DIR/dist-native/bin/frontend" ]]; then
    FRONTEND_DIR="$ROOT_DIR/dist-native/bin/frontend"
fi
BODY_CHECKER="$FRONTEND_DIR/lanner-check-bodies"
case "$MODE" in
    check|llvm|object|asm|build|run|script)
        if [[ ! -x "$BODY_CHECKER" ]]; then
            echo "lanner-native: Lanner semantic checker missing: $BODY_CHECKER" >&2
            echo "lanner-native: run bootstrap.sh to build the native frontend workers" >&2
            exit 127
        fi
        ;;
esac
if [[ "$MODE" == "check" || "$MODE" == "tokens" || "$MODE" == "ast" || "$MODE" == "comptime" || "$MODE" == "decls" || "$MODE" == "check-static" || "$MODE" == "check-bodies" || "$MODE" == "expand" || "$MODE" == "llvm" ]]; then
    if [[ ( -n "$TARGET" && "$WEB" -eq 0 && "$MODE" != "llvm" ) || -n "$SYSROOT" || -n "$LINKER" || -n "$LINKER_SCRIPT" || -n "$ENTRY" || ${#LINK_ARGS[@]} -gt 0 ]]; then
        echo "lanner-native: target/sysroot/link options require object, assembly, executable, or run mode" >&2
        exit 2
    fi
    case "$MODE" in
        check)
            FRONTEND_DIR="${LANNER_NATIVE_FRONTEND_DIR:-$SELF_DIR/frontend}"
            if [[ ! -d "$FRONTEND_DIR" && -d "$ROOT_DIR/dist-native/bin/frontend" ]]; then
                FRONTEND_DIR="$ROOT_DIR/dist-native/bin/frontend"
            fi
            BODY_CHECKER="$FRONTEND_DIR/lanner-check-bodies"
            if [[ ! -x "$BODY_CHECKER" ]]; then
                echo "lanner-native: Lanner semantic checker missing: $BODY_CHECKER" >&2
                echo "lanner-native: run bootstrap.sh to build the native frontend workers" >&2
                exit 127
            fi
            CHECK_WORK="$(mktemp -d "${TMPDIR:-/tmp}/lanner-native-check.XXXXXXXX")"
            # Expand first so the native core's integrated Lanner body checker sees
            # the same namespace-resolved source as the parser/backend pipeline.
            if ! "$CORE" "$INPUT" --expand-imports >"$CHECK_WORK/input.lan" 2>"$CHECK_WORK/expand.err"; then
                cat "$CHECK_WORK/expand.err" >&2
                rm -rf "$CHECK_WORK"
                exit 1
            fi
            CHECK_STATUS=0
            if LANNER_SELFHOST_BODYCHECK="$BODY_CHECKER" LANNER_SELFHOST_PARSECHECK="$FRONTEND_DIR/lanner-dump-ast" "$CORE" "$CHECK_WORK/input.lan" --check >"$CHECK_WORK/core.out" 2>"$CHECK_WORK/core.err"; then
                cat "$CHECK_WORK/core.out"
                rm -rf "$CHECK_WORK"
                exit 0
            else
                CHECK_STATUS=$?
                cat "$CHECK_WORK/core.out"
                cat "$CHECK_WORK/core.err" >&2
                rm -rf "$CHECK_WORK"
                exit "$CHECK_STATUS"
            fi
            ;;
        ast|comptime|decls|check-static|check-bodies)
            FRONTEND_DIR="${LANNER_NATIVE_FRONTEND_DIR:-$SELF_DIR/frontend}"
            if [[ ! -d "$FRONTEND_DIR" && -d "$ROOT_DIR/dist-native/bin/frontend" ]]; then
                FRONTEND_DIR="$ROOT_DIR/dist-native/bin/frontend"
            fi
            case "$MODE" in
                ast) HELPER="$FRONTEND_DIR/lanner-dump-ast" ;;
                comptime) HELPER="$FRONTEND_DIR/lanner-dump-comptime" ;;
                decls) HELPER="$FRONTEND_DIR/lanner-dump-decls" ;;
                check-static) HELPER="$FRONTEND_DIR/lanner-check-static" ;;
                check-bodies) HELPER="$FRONTEND_DIR/lanner-check-bodies" ;;
            esac
            if [[ ! -x "$HELPER" ]]; then
                echo "lanner-native: Lanner frontend worker missing: $HELPER" >&2
                echo "lanner-native: run bootstrap.sh to build the native frontend workers" >&2
                exit 127
            fi
            if [[ -n "$OUTPUT" ]]; then
                tmpout="${OUTPUT}.tmp.$$.$RANDOM"
                if LANNER_SELFHOST_INPUT="$INPUT" "$HELPER" >"$tmpout"; then
                    mv -f -- "$tmpout" "$OUTPUT"
                else
                    rc=$?
                    rm -f -- "$tmpout"
                    exit "$rc"
                fi
            else
                if [[ "$MODE" == "check-bodies" ]]; then
                    exec env LANNER_SELFHOST_INPUT="$INPUT" LANNER_SELFHOST_REPORT_COMPLETENESS=1 "$HELPER"
                fi
                if [[ "$MODE" == "ast" ]]; then
            exec env LANNER_SELFHOST_INPUT="$INPUT" LANNER_SELFHOST_AST_DUMP=1 "$HELPER"
        fi
        exec env LANNER_SELFHOST_INPUT="$INPUT" "$HELPER"
            fi
            exit 0
            ;;
        llvm)
            # Raw LLVM is still a compilation product: validate the import-expanded
            # source with the integrated Lanner body/borrow checker before emitting IR.
            llvm_check_work="$(mktemp -d "${TMPDIR:-/tmp}/lanner-native-llvm-check.XXXXXXXX")"
            if ! "$CORE" "$INPUT" --expand-imports >"$llvm_check_work/input.lan" 2>"$llvm_check_work/expand.err"; then
                cat "$llvm_check_work/expand.err" >&2
                rm -rf "$llvm_check_work"
                exit 1
            fi
            if ! LANNER_SELFHOST_BODYCHECK="$BODY_CHECKER" LANNER_SELFHOST_PARSECHECK="$FRONTEND_DIR/lanner-dump-ast" "$CORE" "$llvm_check_work/input.lan" --check >"$llvm_check_work/check.out" 2>&1; then
                cat "$llvm_check_work/check.out" >&2
                rm -rf "$llvm_check_work"
                exit 1
            fi
            args=("$CORE" "$llvm_check_work/input.lan" --emit-llvm)
            RAW_LLVM_OUT="$llvm_check_work/native-raw.ll"
            if ! "${args[@]}" > "$RAW_LLVM_OUT"; then
                rm -rf "$llvm_check_work"
                exit 1
            fi
            if [[ "$PROFILE" == "superfast" ]]; then
                echo 'lanner-native: note: host CPU flags are passed during LLVM optimization, but textual IR may not serialize the host CPU selection; use -native with object/assembly/executable output for dependable host-specific code' >&2
            fi
            if [[ "$PROFILE" == "raw" ]]; then
                if [[ -n "$OUTPUT" ]]; then
                    cp -- "$RAW_LLVM_OUT" "$OUTPUT"
                else
                    cat "$RAW_LLVM_OUT"
                fi
            else
                OPT_LLVM_OUT="$llvm_check_work/native-optimized.ll"
                llvm_target_flag=()
                if [[ -n "$TARGET" ]]; then llvm_target_flag=(--target="$TARGET"); fi
                if ! "$CLANG" -Wno-override-module "${llvm_target_flag[@]}" "${OPT_FLAGS[@]}" -S -emit-llvm "$RAW_LLVM_OUT" -o "$OPT_LLVM_OUT"; then
                    rm -rf "$llvm_check_work"
                    exit 1
                fi
                if [[ -n "$TARGET" ]]; then
                    # The module names the triple exactly as requested, as the C++ oracle does.
                    sed -i "s#^target triple = .*#target triple = \"$TARGET\"#" "$OPT_LLVM_OUT"
                fi
                if [[ -n "$OUTPUT" ]]; then
                    cp -- "$OPT_LLVM_OUT" "$OUTPUT"
                else
                    cat "$OPT_LLVM_OUT"
                fi
            fi
            rc=$?
            rm -rf "$llvm_check_work"
            exit "$rc"
            ;;
        *)
            args=("$CORE" "$INPUT")
            case "$MODE" in
                check) args+=(--check) ;;
                tokens) args+=(--dump-tokens) ;;
                expand) args+=(--expand-imports) ;;
            esac
            if [[ -n "$OUTPUT" ]]; then exec "${args[@]}" > "$OUTPUT"; fi
            # These core source/diagnostic modes have no downstream Clang phase.
            exec "${args[@]}"
            ;;
    esac
fi

if [[ ${#PROGRAM_ARGS[@]} -gt 0 && "$MODE" != "run" && "$MODE" != "script" ]]; then
    echo 'lanner-native: program arguments are only valid with --run/--script' >&2
    exit 2
fi
if [[ ${#LINK_ARGS[@]} -gt 0 && ( "$MODE" == "object" || "$MODE" == "asm" ) ]]; then
    echo 'lanner-native: --link is only valid when building an executable' >&2
    exit 2
fi
if [[ ( "$MODE" == "run" || "$MODE" == "script" ) && -n "$OUTPUT" ]]; then
    echo 'lanner-native: -o is not supported with --run/--script; use an executable build instead' >&2
    exit 2
fi
if [[ ( "$MODE" == "object" || "$MODE" == "asm" ) && ( -n "$LINKER" || -n "$LINKER_SCRIPT" || ( -n "$ENTRY" && "$FREESTANDING" -eq 0 ) ) ]]; then
    echo 'lanner-native: linker options require executable build or run mode' >&2
    exit 2
fi

TMPDIR_BASE="${TMPDIR:-/tmp}"
WORK="$(mktemp -d "$TMPDIR_BASE/lanner-native.XXXXXXXX")"
cleanup() { rm -rf "$WORK"; }
trap cleanup EXIT HUP INT TERM
LLVM_OUT="$WORK/input.ll"
EXPANDED_INPUT="$WORK/input-expanded.lan"
if ! "$CORE" "$INPUT" --expand-imports >"$EXPANDED_INPUT" 2>"$WORK/expand.err"; then
    cat "$WORK/expand.err" >&2
    echo 'lanner-native: import expansion failed before code generation' >&2
    exit 1
fi
if ! LANNER_SELFHOST_BODYCHECK="$BODY_CHECKER" LANNER_SELFHOST_PARSECHECK="$FRONTEND_DIR/lanner-dump-ast" "$CORE" "$EXPANDED_INPUT" --check >"$WORK/check.out" 2>&1; then
    cat "$WORK/check.out" >&2
    echo 'lanner-native: semantic validation failed before code generation' >&2
    exit 1
fi
set +e
"$CORE" "$EXPANDED_INPUT" --emit-llvm >"$LLVM_OUT"
emit_status=$?
set -e
if [[ $emit_status -ne 0 ]]; then
    if [[ $emit_status -eq 6 ]]; then
        echo 'lanner: expression nesting is too deep (the native limit is 2048 levels); split the expression into named intermediate values' >&2
    else
        echo 'lanner-native: native LLVM generation failed' >&2
    fi
    exit 1
fi

clang_args=("$CLANG" -Wno-override-module "${OPT_FLAGS[@]}")
if [[ -n "$TARGET" ]]; then clang_args+=(--target="$TARGET"); fi
if [[ -n "$SYSROOT" ]]; then clang_args+=(--sysroot="$SYSROOT"); fi
if [[ -n "$LINKER" ]]; then clang_args+=("-fuse-ld=$LINKER"); fi
if [[ -n "$LINKER_SCRIPT" ]]; then clang_args+=("-Wl,-T,$LINKER_SCRIPT"); fi
if [[ -n "$ENTRY" && "$MODE" != object && "$MODE" != asm ]]; then clang_args+=("-Wl,-e,$ENTRY"); fi
if (( FREESTANDING )); then clang_args+=(-ffreestanding); fi

# The LLD linker for ThinLTO: the one matching clang's major version if present, else any ld.lld.
find_lld() {
    local major="$1" found=""
    if [[ -n "$major" ]]; then found="$(command -v "ld.lld-$major" 2>/dev/null || true)"; fi
    if [[ -z "$found" ]]; then found="$(command -v ld.lld 2>/dev/null || true)"; fi
    printf '%s' "$found"
}

# ThinLTO is useful for the host-specialized profile, but only enable it for
# final executable links when the compatible LLVM lld linker is available.
# Object and assembly outputs remain ordinary native outputs, not LTO bitcode.
if [[ "$PROFILE" == "superfast" && ( "$MODE" == "build" || "$MODE" == "run" || "$MODE" == "script" ) ]]; then
    if [[ "$LINKER" == "lld" ]]; then
        clang_args+=(-flto=thin)
    elif [[ -z "$LINKER" && -z "$LINKER_SCRIPT" ]] && LLD_PATH="$(find_lld "$CLANG_MAJOR")" && [[ -n "$LLD_PATH" ]]; then
        clang_args+=(-flto=thin "--ld-path=$LLD_PATH")
    else
        echo 'lanner-native: note: ThinLTO skipped (custom linker setup or ld.lld unavailable); keeping -O3 host CPU tuning' >&2
    fi
fi

# Hosted executables link the Lanner C runtime (process, buffer, sync and array helpers that the
# native backend calls). Freestanding, sysroot, cross-target and linker-script builds are unchanged.
RUNTIME_SRC=""
if [[ -n "${LANNER_RUNTIME_SOURCE:-}" ]]; then
    RUNTIME_SRC="$LANNER_RUNTIME_SOURCE"
elif [[ -f "$SELF_DIR/../share/lanner/runtime/lanner_runtime.c" ]]; then
    RUNTIME_SRC="$SELF_DIR/../share/lanner/runtime/lanner_runtime.c"
elif [[ -f "$ROOT_DIR/src/runtime/lanner_runtime.c" ]]; then
    RUNTIME_SRC="$ROOT_DIR/src/runtime/lanner_runtime.c"
fi
HOSTED_LINK=0
if [[ -z "$TARGET" && -z "$SYSROOT" && -z "$LINKER_SCRIPT" && -z "$ENTRY" ]]; then HOSTED_LINK=1; fi

case "$MODE" in
    object)
        [[ ${#LINK_ARGS[@]} -eq 0 ]] || { echo 'lanner-native: --link is not valid with --emit-object' >&2; exit 2; }
        [[ -n "$OUTPUT" ]] || OUTPUT="${INPUT%.*}.o"
        "${clang_args[@]}" -c "$LLVM_OUT" -o "$OUTPUT"
        ;;
    asm)
        [[ ${#LINK_ARGS[@]} -eq 0 ]] || { echo 'lanner-native: --link is not valid with --emit-asm' >&2; exit 2; }
        [[ -n "$OUTPUT" ]] || OUTPUT="${INPUT%.*}.s"
        "${clang_args[@]}" -S "$LLVM_OUT" -o "$OUTPUT"
        ;;
    build)
        [[ -n "$OUTPUT" ]] || OUTPUT="${INPUT%.*}"
        clang_args+=("$LLVM_OUT" -o "$OUTPUT")
        if (( FREESTANDING )); then clang_args+=(-nostdlib -nodefaultlibs -nostartfiles -static); fi
        if (( WEB )); then clang_args+=(-nostdlib -nodefaultlibs -nostartfiles -Wl,--no-entry -Wl,--export-all -Wl,--allow-undefined); fi
        if (( HOSTED_LINK )) && [[ -n "$RUNTIME_SRC" ]]; then clang_args+=("$RUNTIME_SRC" -lm -lpthread); fi
        clang_args+=("${LINK_ARGS[@]}")
        "${clang_args[@]}" || exit $?
        if (( WEB )); then
            # The loader matches the C++ oracle's: it sits beside the module, named by the output without its extension.
            web_js="${OUTPUT%.wasm}.js"
            sed "s#@WASM_FILE@#$(basename "$OUTPUT")#g" "$SELF_DIR/web/loader.js.in" > "$web_js" || exit $?
        fi
        ;;
    run|script)
        exe="$WORK/program"
        clang_args+=("$LLVM_OUT" -o "$exe")
        if (( FREESTANDING )); then clang_args+=(-nostdlib -nodefaultlibs -nostartfiles -static); fi
        if (( HOSTED_LINK )) && [[ -n "$RUNTIME_SRC" ]]; then clang_args+=("$RUNTIME_SRC" -lm -lpthread); fi
        clang_args+=("${LINK_ARGS[@]}")
        "${clang_args[@]}"
        "$exe" "${PROGRAM_ARGS[@]}"
        ;;
    *)
        echo "lanner-native: internal unsupported mode '$MODE'" >&2
        exit 2 ;;
esac

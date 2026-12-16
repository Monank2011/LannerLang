#!/usr/bin/env bash
# Lanner installer (rustup-style).
#
#   curl --proto '=https' --tlsv1.2 -sSf "$LANNER_DIST_URL/lanner-init.sh" | sh
#
# Installs the Lanner compiler under ~/.lanner and puts `lanner` on your PATH.
# If Clang/LLVM 15 or newer is already installed, it is used; otherwise the pinned
# official LLVM/Clang 23.1.2 is downloaded (about 2 GB) into ~/.lanner/llvm.
#
# Options:
#   -y                 answer yes to every prompt (also: LANNER_ASSUME_YES=1)
#   --no-modify-path   do not edit shell start-up files
#   --no-llvm          never download LLVM; require a system Clang 15+
#   --archive FILE     install from a local Lanner package (offline; FILE.sha256 must sit next to it)
#   --llvm-archive FILE  use a local LLVM 23.1.2 tarball (checked against the pinned SHA-256)
#   -h, --help         show this help
#
# Environment:
#   LANNER_DIST_URL    base URL that holds lanner-<version>-linux-x86_64.tar.gz and its .sha256
#   LANNER_HOME        install root (default: ~/.lanner)
set -euo pipefail

LANNER_VERSION="4.0.0"
LLVM_VERSION="23.1.2"
LLVM_ARCHIVE_NAME="LLVM-${LLVM_VERSION}-Linux-X64.tar.xz"
LLVM_URL="https://github.com/llvm/llvm-project/releases/download/llvmorg-${LLVM_VERSION}/${LLVM_ARCHIVE_NAME}"
LLVM_SHA256="b5ed9675149cc837c282e9b6962c276c9fa62863d5b2f91537b60848552995b7"
PACKAGE_NAME="lanner-${LANNER_VERSION}-linux-x86_64.tar.gz"
MARK_BEGIN="# >>> lanner >>>"
MARK_END="# <<< lanner <<<"

ASSUME_YES="${LANNER_ASSUME_YES:-0}"
MODIFY_PATH=1
ALLOW_LLVM_DOWNLOAD=1
PACKAGE_FILE=""
LLVM_FILE=""
LANNER_HOME="${LANNER_HOME:-${HOME}/.lanner}"

usage() { sed -n '2,22p' "$0" | sed 's/^# \{0,1\}//'; }

while (( $# > 0 )); do
    case "$1" in
        -y) ASSUME_YES=1 ;;
        --no-modify-path) MODIFY_PATH=0 ;;
        --no-llvm) ALLOW_LLVM_DOWNLOAD=0 ;;
        --archive) PACKAGE_FILE="${2:?--archive needs a file}"; shift ;;
        --llvm-archive) LLVM_FILE="${2:?--llvm-archive needs a file}"; shift ;;
        -h|--help) usage; exit 0 ;;
        *) echo "error: unknown option '$1' (see --help)" >&2; exit 2 ;;
    esac
    shift
done

say() { printf '%s\n' "$*"; }
die() { printf 'error: %s\n' "$*" >&2; exit 1; }

# ---- platform ---------------------------------------------------------------
case "$(uname -s)-$(uname -m)" in
    Linux-x86_64|Linux-amd64) ;;
    *) die "this installer supports Linux x86_64. On Windows use tools/install.ps1; on other systems build from source (see README.md)." ;;
esac

# ---- downloads --------------------------------------------------------------
fetch() { # fetch URL DEST
    if command -v curl >/dev/null 2>&1; then
        curl --proto '=https' --tlsv1.2 --fail --location --retry 3 --output "$2" "$1"
    elif command -v wget >/dev/null 2>&1; then
        wget --https-only -O "$2" "$1"
    else
        die "curl or wget is required"
    fi
}

verify_sha256() { # verify_sha256 FILE EXPECTED
    local actual
    actual="$(sha256sum "$1" | awk '{print $1}')"
    [[ "$actual" == "$2" ]] || die "checksum mismatch for $(basename "$1"): expected $2, got $actual"
}

TMP_DIR="$(mktemp -d "${TMPDIR:-/tmp}/lanner-init.XXXXXX")"
trap 'rm -rf "$TMP_DIR"' EXIT

# ---- the Lanner package -----------------------------------------------------
say "Fetching Lanner ${LANNER_VERSION}..."
if [[ -n "$PACKAGE_FILE" ]]; then
    [[ -f "$PACKAGE_FILE" ]] || die "no such file: $PACKAGE_FILE"
    [[ -f "$PACKAGE_FILE.sha256" ]] || die "missing $PACKAGE_FILE.sha256 next to the package"
    cp "$PACKAGE_FILE" "$TMP_DIR/$PACKAGE_NAME"
    cp "$PACKAGE_FILE.sha256" "$TMP_DIR/$PACKAGE_NAME.sha256"
else
    [[ -n "${LANNER_DIST_URL:-}" ]] || die "set LANNER_DIST_URL to the release location, or use --archive FILE"
    fetch "${LANNER_DIST_URL%/}/${PACKAGE_NAME}" "$TMP_DIR/$PACKAGE_NAME"
    fetch "${LANNER_DIST_URL%/}/${PACKAGE_NAME}.sha256" "$TMP_DIR/$PACKAGE_NAME.sha256"
fi
expected_pkg="$(awk '{print $1}' "$TMP_DIR/$PACKAGE_NAME.sha256")"
verify_sha256 "$TMP_DIR/$PACKAGE_NAME" "$expected_pkg"

mkdir -p "$TMP_DIR/unpack"
tar -xzf "$TMP_DIR/$PACKAGE_NAME" -C "$TMP_DIR/unpack"
PKG_ROOT="$(find "$TMP_DIR/unpack" -mindepth 1 -maxdepth 1 -type d -print -quit)"
[[ -n "$PKG_ROOT" && -x "$PKG_ROOT/bin/lanner" ]] || die "the package has an unexpected layout"

COMPILER_DIR="$LANNER_HOME/$LANNER_VERSION"
mkdir -p "$LANNER_HOME"
rm -rf "$COMPILER_DIR.new"
mkdir -p "$COMPILER_DIR.new"
cp -a "$PKG_ROOT/bin" "$PKG_ROOT/share" "$COMPILER_DIR.new/"
[[ -d "$PKG_ROOT/examples" ]] && cp -a "$PKG_ROOT/examples" "$COMPILER_DIR.new/"
rm -rf "$COMPILER_DIR"
mv "$COMPILER_DIR.new" "$COMPILER_DIR"
say "  installed compiler to $COMPILER_DIR"

# ---- Clang/LLVM -------------------------------------------------------------
find_system_clang() { # print the newest clang >= 15 on PATH, or nothing
    local v
    for (( v = 60; v >= 15; v-- )); do
        if command -v "clang-$v" >/dev/null 2>&1; then command -v "clang-$v"; return 0; fi
    done
    if command -v clang >/dev/null 2>&1; then
        local major
        major="$(clang --version 2>/dev/null | sed -n 's/.*version \([0-9][0-9]*\).*/\1/p' | head -1)"
        if [[ -n "$major" ]] && (( major >= 15 )); then command -v clang; return 0; fi
    fi
    return 1
}

TOOLCHAIN_BIN=""
CLANG_PATH=""
if CLANG_PATH="$(find_system_clang)"; then
    say "  using system Clang: $CLANG_PATH"
else
    if (( ALLOW_LLVM_DOWNLOAD == 0 )); then
        die "no Clang/LLVM 15 or newer found, and --no-llvm was given. Install clang, or rerun without --no-llvm."
    fi
    if [[ "$ASSUME_YES" != 1 ]]; then
        if [[ -r /dev/tty ]]; then
            printf 'No Clang/LLVM 15+ found. Download official LLVM %s (about 2 GB) into %s? [y/N] ' "$LLVM_VERSION" "$LANNER_HOME" > /dev/tty
            read -r answer < /dev/tty || answer=""
        else
            die "no Clang/LLVM 15+ found and no terminal to confirm the LLVM download. Rerun with -y, or install clang."
        fi
        case "$answer" in y|Y|yes|YES) ;; *) die "LLVM download declined. Install clang 15+ and rerun." ;; esac
    fi
    LLVM_DIR="$LANNER_HOME/llvm/$LLVM_VERSION"
    if [[ ! -x "$LLVM_DIR/bin/clang" ]]; then
        if [[ -n "$LLVM_FILE" ]]; then
            [[ -f "$LLVM_FILE" ]] || die "no such file: $LLVM_FILE"
            cp "$LLVM_FILE" "$TMP_DIR/$LLVM_ARCHIVE_NAME"
        else
            say "Downloading LLVM ${LLVM_VERSION} (about 2 GB)..."
            fetch "$LLVM_URL" "$TMP_DIR/$LLVM_ARCHIVE_NAME"
        fi
        verify_sha256 "$TMP_DIR/$LLVM_ARCHIVE_NAME" "$LLVM_SHA256"
        # Only the compiler is needed: clang, its resource headers and the clang++ alias. The archive's other
        # tools (lldb, MLIR, sanitizers, the static libraries) would take several gigabytes and are not used.
        # LLD is not bundled either: the bundled linker needs its own ICU, and the driver uses a system ld.lld when present.
        LLVM_MAJOR="${LLVM_VERSION%%.*}"
        mkdir -p "$TMP_DIR/llvm-unpack"
        tar -xJf "$TMP_DIR/$LLVM_ARCHIVE_NAME" -C "$TMP_DIR/llvm-unpack" \
            --wildcards "*/bin/clang-${LLVM_MAJOR}" "*/bin/clang" "*/bin/clang++" "*/lib/clang/*"
        LLVM_ROOT="$(find "$TMP_DIR/llvm-unpack" -mindepth 1 -maxdepth 1 -type d -print -quit)"
        [[ -n "$LLVM_ROOT" && -x "$LLVM_ROOT/bin/clang" ]] || die "the LLVM archive has an unexpected layout"
        mkdir -p "$LANNER_HOME/llvm"
        rm -rf "$LLVM_DIR"
        mv "$LLVM_ROOT" "$LLVM_DIR"
    fi
    CLANG_PATH="$LLVM_DIR/bin/clang"
    TOOLCHAIN_BIN="$LLVM_DIR/bin"
    say "  installed LLVM ${LLVM_VERSION} to $LLVM_DIR"
fi

# ---- the `lanner` command ---------------------------------------------------
mkdir -p "$LANNER_HOME/bin"
{
    echo '#!/usr/bin/env bash'
    echo 'set -e'
    printf 'export LANNER_CLANG=%q\n' "$CLANG_PATH"
    if [[ -n "$TOOLCHAIN_BIN" ]]; then
        printf 'export PATH=%q:"$PATH"\n' "$TOOLCHAIN_BIN"
    fi
    printf 'exec %q "$@"\n' "$COMPILER_DIR/bin/lanner"
} > "$LANNER_HOME/bin/lanner"
chmod +x "$LANNER_HOME/bin/lanner"
if [[ -f "$(dirname "$0")/lanner-uninstall.sh" ]]; then
    cp "$(dirname "$0")/lanner-uninstall.sh" "$LANNER_HOME/bin/lanner-uninstall"
    chmod +x "$LANNER_HOME/bin/lanner-uninstall"
fi
say "  wrote $LANNER_HOME/bin/lanner"

# ---- prerequisites ----------------------------------------------------------
# Lanner links programs with the system linker (binutils `ld`), like any C toolchain does.
if ! command -v ld >/dev/null 2>&1; then
    die "the GNU linker 'ld' is required (install binutils, for example: sudo apt install binutils)."
fi

# ---- PATH -------------------------------------------------------------------
path_line="export PATH=\"${LANNER_HOME}/bin:\$PATH\""
add_path_block() { # add_path_block FILE
    local file="$1"
    if [[ -f "$file" ]] && grep -qF "$MARK_BEGIN" "$file"; then return 0; fi
    {
        printf '\n%s\n%s\n%s\n' "$MARK_BEGIN" "$path_line" "$MARK_END"
    } >> "$file"
    say "  added Lanner to PATH in $file"
}
if (( MODIFY_PATH )); then
    touched=0
    for rc in "$HOME/.profile" "$HOME/.bashrc" "$HOME/.zshrc"; do
        if [[ "$rc" == "$HOME/.profile" || -f "$rc" ]]; then add_path_block "$rc"; touched=1; fi
    done
    (( touched )) || say "  (no shell start-up file found; add ${LANNER_HOME}/bin to your PATH)"
else
    say "  PATH not changed (--no-modify-path). Add ${LANNER_HOME}/bin to your PATH."
fi

# ---- smoke test -------------------------------------------------------------
HELLO="$COMPILER_DIR/examples/hello.lan"
if [[ -f "$HELLO" ]]; then
    say "Checking the install..."
    out="$("$LANNER_HOME/bin/lanner" "$HELLO" --run 2>&1)" || die "the smoke test failed: $out"
    [[ "$out" == *"Hello, LANNER!"* ]] || die "unexpected smoke-test output: $out"
fi

cat <<DONE

Lanner ${LANNER_VERSION} is installed.

Open a new terminal (or run: . "$HOME/.profile"), then:

    lanner hello.lan --run

To remove Lanner later: lanner-uninstall
DONE

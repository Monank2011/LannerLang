#!/usr/bin/env bash
# Lanner 4.0.0 in-package installer.
#
# Run it from the root of an extracted release package:
#
#   tar -xzf lanner-4.0.0-linux-x86_64.tar.gz
#   cd lanner-4.0.0-linux-x86_64
#   ./install.sh                     # user install under ~/.local/lanner/4.0.0
#   sudo ./install.sh --system       # system install under /usr/local/lib/lanner/4.0.0
#
# It installs the complete native toolchain from the package: the `lanner` driver,
# `lanner-native-core`, the Lanner-written frontend workers, the runtime sources under
# share/lanner, and the examples. If a system Clang/LLVM 15 or newer is present it is
# reused; otherwise the pinned official LLVM/Clang 23.1.2 (about 2 GB) is downloaded
# side by side into the Lanner prefix (never over a system LLVM).
#
# Options:
#   --system                    install under /usr/local/lib/lanner/4.0.0 (needs root)
#   -y                          answer yes to every prompt (also: LANNER_ASSUME_YES=1)
#   --no-modify-path            do not edit shell start-up files
#   --no-llvm                   never download LLVM; require a system Clang 15+
#   --llvm-archive FILE         use a local LLVM 23.1.2 tarball (checked against the pinned SHA-256)
#   -h, --help                  show this help
#
# Environment:
#   LANNER_PREFIX               install prefix (default: ~/.local/lanner/4.0.0)
set -euo pipefail

LANNER_VERSION="4.0.0"
LLVM_VERSION="23.1.2"
LLVM_ARCHIVE_NAME="LLVM-${LLVM_VERSION}-Linux-X64.tar.xz"
LLVM_URL="https://github.com/llvm/llvm-project/releases/download/llvmorg-${LLVM_VERSION}/${LLVM_ARCHIVE_NAME}"
LLVM_SHA256="b5ed9675149cc837c282e9b6962c276c9fa62863d5b2f91537b60848552995b7"
MARK_BEGIN="# >>> lanner >>>"
MARK_END="# <<< lanner <<<"

ASSUME_YES="${LANNER_ASSUME_YES:-0}"
MODIFY_PATH=1
SYSTEM=0
ALLOW_LLVM_DOWNLOAD=1
LLVM_FILE=""

usage() { sed -n '2,26p' "$0" | sed 's/^# \{0,1\}//'; }

while (( $# > 0 )); do
    case "$1" in
        --system) SYSTEM=1 ;;
        -y) ASSUME_YES=1 ;;
        --no-modify-path) MODIFY_PATH=0 ;;
        --no-llvm) ALLOW_LLVM_DOWNLOAD=0 ;;
        --llvm-archive) LLVM_FILE="${2:?--llvm-archive needs a file}"; shift ;;
        -h|--help) usage; exit 0 ;;
        *) echo "error: unknown option '$1' (see --help)" >&2; exit 2 ;;
    esac
    shift
done

say() { printf '%s\n' "$*"; }
die() { printf 'error: %s\n' "$*" >&2; exit 1; }

# ---- where this package lives and where it installs ---------------------------
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
if [[ "$SYSTEM" == 1 ]]; then
    PREFIX="${LANNER_PREFIX:-/usr/local/lib/lanner/${LANNER_VERSION}}"
else
    PREFIX="${LANNER_PREFIX:-${HOME}/.local/lanner/${LANNER_VERSION}}"
fi
SYSTEM_BIN_DIR=""
if [[ "$PREFIX" == /usr/local/* ]]; then
    SYSTEM_BIN_DIR="/usr/local/bin"
fi
if (( SYSTEM )) && [[ "$(id -u)" != 0 && ! -w /usr/local/lib ]]; then
    die "a --system install under $PREFIX needs root; rerun with: sudo ./install.sh --system"
fi

# ---- the package layout is checked before anything is touched ------------------
[[ -x "$SCRIPT_DIR/bin/lanner" ]] || die "this is not a Lanner package: '$SCRIPT_DIR/bin/lanner' is missing"
[[ -x "$SCRIPT_DIR/bin/lanner-native-core" ]] || die "package incomplete: '$SCRIPT_DIR/bin/lanner-native-core' is missing"
[[ -x "$SCRIPT_DIR/bin/frontend/lanner-check-bodies" ]] || die "package incomplete: '$SCRIPT_DIR/bin/frontend/lanner-check-bodies' is missing"
[[ -f "$SCRIPT_DIR/share/lanner/runtime/lanner_runtime.c" ]] || die "package incomplete: '$SCRIPT_DIR/share/lanner/runtime/lanner_runtime.c' is missing"

# ---- prerequisites ----------------------------------------------------------------
command -v sha256sum >/dev/null 2>&1 || die "sha256sum is required (install coreutils)"
command -v tar >/dev/null 2>&1 || die "tar is required"
if ! command -v ld >/dev/null 2>&1; then
    die "the GNU linker 'ld' is required (install binutils, for example: sudo apt install binutils)."
fi
fetch() { # fetch URL DEST
    if command -v curl >/dev/null 2>&1; then
        curl --proto '=https' --tlsv1.2 --fail --location --retry 3 --output "$2" "$1"
    elif command -v wget >/dev/null 2>&1; then
        wget --https-only -O "$2" "$1"
    else
        die "downloading LLVM needs curl or wget (or pass --llvm-archive FILE)"
    fi
}
verify_sha256() { # verify_sha256 FILE EXPECTED
    local actual
    actual="$(sha256sum "$1" | awk '{print $1}')"
    [[ "$actual" == "$2" ]] || die "checksum mismatch for $(basename "$1"): expected $2, got $actual"
}

# ---- install the toolchain ----------------------------------------------------------
say "Installing Lanner ${LANNER_VERSION} to ${PREFIX}..."
mkdir -p "$PREFIX"
rm -rf "${PREFIX}.new"
mkdir -p "${PREFIX}.new"
cp -a "$SCRIPT_DIR/bin" "$SCRIPT_DIR/share" "${PREFIX}.new/"
[[ -d "$SCRIPT_DIR/examples" ]] && cp -a "$SCRIPT_DIR/examples" "${PREFIX}.new/"
[[ -f "$SCRIPT_DIR/LICENSE" ]] && cp -a "$SCRIPT_DIR/LICENSE" "${PREFIX}.new/"
[[ -f "$SCRIPT_DIR/VERSION" ]] && cp -a "$SCRIPT_DIR/VERSION" "${PREFIX}.new/"
# The package's `bin/lanner` is the toolchain driver; the user-facing `lanner`
# command is the wrapper written below, so the driver moves aside to `lanner-native`
# and keeps its native core and frontend workers next to it.
mv "${PREFIX}.new/bin/lanner" "${PREFIX}.new/bin/lanner-native"
rm -rf "$PREFIX"
mv "${PREFIX}.new" "$PREFIX"
say "  installed the native toolchain to $PREFIX"

# ---- Clang/LLVM ---------------------------------------------------------------------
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
            printf 'No Clang/LLVM 15+ found. Download official LLVM %s (about 2 GB) into %s? [y/N] ' "$LLVM_VERSION" "$PREFIX" > /dev/tty
            read -r answer < /dev/tty || answer=""
        else
            die "no Clang/LLVM 15+ found and no terminal to confirm the LLVM download. Rerun with -y, or install clang."
        fi
        case "$answer" in y|Y|yes|YES) ;; *) die "LLVM download declined. Install clang 15+ and rerun." ;; esac
    fi
    LLVM_DIR="$PREFIX/llvm/$LLVM_VERSION"
    if [[ ! -x "$LLVM_DIR/bin/clang" ]]; then
        TMP_DIR="$(mktemp -d "${TMPDIR:-/tmp}/lanner-install.XXXXXX")"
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
        mkdir -p "$PREFIX/llvm"
        rm -rf "$LLVM_DIR"
        mv "$LLVM_ROOT" "$LLVM_DIR"
        rm -rf "$TMP_DIR"
    fi
    CLANG_PATH="$LLVM_DIR/bin/clang"
    TOOLCHAIN_BIN="$LLVM_DIR/bin"
    say "  installed LLVM ${LLVM_VERSION} to $LLVM_DIR"
fi

# ---- the `lanner` command --------------------------------------------------------------
{
    echo '#!/usr/bin/env bash'
    echo 'set -e'
    printf 'export LANNER_CLANG=%q\n' "$CLANG_PATH"
    if [[ -n "$TOOLCHAIN_BIN" ]]; then
        printf 'export PATH=%q:"$PATH"\n' "$TOOLCHAIN_BIN"
    fi
    printf 'exec %q "$@"\n' "$PREFIX/bin/lanner-native"
} > "$PREFIX/bin/lanner"
chmod +x "$PREFIX/bin/lanner"

# The uninstaller knows the exact prefix and PATH markers used here.
cat > "$PREFIX/bin/lanner-uninstall" <<UNINSTALL
#!/usr/bin/env bash
# Remove this Lanner $LANNER_VERSION install (created by install.sh).
set -euo pipefail
PREFIX="$PREFIX"
MARK_BEGIN="$MARK_BEGIN"
MARK_END="$MARK_END"
if [[ "\${1:-}" != "-y" ]]; then
    printf 'Remove Lanner %s and its PATH entries? [y/N] ' "\$PREFIX"
    read -r answer || answer=""
    case "\$answer" in y|Y|yes|YES) ;; *) echo "cancelled"; exit 0 ;; esac
fi
if [[ "$SYSTEM_BIN_DIR" == /usr/local/bin && -L /usr/local/bin/lanner ]]; then
    rm -f /usr/local/bin/lanner
    echo "removed /usr/local/bin/lanner"
fi
for rc in "\$HOME/.profile" "\$HOME/.bashrc" "\$HOME/.zshrc"; do
    [[ -f "\$rc" ]] || continue
    if grep -qF "\$MARK_BEGIN" "\$rc"; then
        tmp="\$(mktemp)"
        awk -v b="\$MARK_BEGIN" -v e="\$MARK_END" '
            index(\$0, b) == 1 { skip = 1; next }
            index(\$0, e) == 1 { skip = 0; next }
            !skip { print } ' "\$rc" > "\$tmp"
        cat "\$tmp" > "\$rc"
        rm -f "\$tmp"
        echo "removed PATH entries from \$rc"
    fi
done
rm -rf "\$PREFIX"
echo "removed \$PREFIX"
echo "Lanner has been uninstalled. Open a new terminal to refresh PATH."
UNINSTALL
chmod +x "$PREFIX/bin/lanner-uninstall"
say "  wrote $PREFIX/bin/lanner (and lanner-uninstall)"

# ---- PATH --------------------------------------------------------------------------------
if [[ -n "$SYSTEM_BIN_DIR" ]]; then
    if [[ -w "$SYSTEM_BIN_DIR" ]]; then
        ln -sf "$PREFIX/bin/lanner" "$SYSTEM_BIN_DIR/lanner"
        ln -sf "$PREFIX/bin/lanner-uninstall" "$SYSTEM_BIN_DIR/lanner-uninstall"
        say "  linked lanner into $SYSTEM_BIN_DIR"
    else
        say "  add $PREFIX/bin to PATH, for example: export PATH=\"$PREFIX/bin:\$PATH\""
    fi
elif (( MODIFY_PATH )); then
    path_line="export PATH=\"${PREFIX}/bin:\$PATH\""
    add_path_block() { # add_path_block FILE
        local file="$1"
        if [[ -f "$file" ]] && grep -qF "$MARK_BEGIN" "$file"; then return 0; fi
        printf '\n%s\n%s\n%s\n' "$MARK_BEGIN" "$path_line" "$MARK_END" >> "$file"
        say "  added Lanner to PATH in $file"
    }
    touched=0
    for rc in "$HOME/.profile" "$HOME/.bashrc" "$HOME/.zshrc"; do
        if [[ "$rc" == "$HOME/.profile" || -f "$rc" ]]; then add_path_block "$rc"; touched=1; fi
    done
    (( touched )) || say "  (no shell start-up file found; add ${PREFIX}/bin to your PATH)"
else
    say "  PATH not changed (--no-modify-path). Add ${PREFIX}/bin to your PATH."
fi

# ---- smoke test ------------------------------------------------------------------------------
HELLO="$PREFIX/examples/hello.lan"
if [[ -f "$HELLO" ]]; then
    say "Checking the install..."
    out="$("$PREFIX/bin/lanner" "$HELLO" --run 2>&1)" || die "the smoke test failed: $out"
    [[ "$out" == *"Hello, LANNER!"* ]] || die "unexpected smoke-test output: $out"
    say "  $out"
fi

cat <<DONE

Lanner ${LANNER_VERSION} is installed.

Open a new terminal (or run: . "$HOME/.profile"), then:

    lanner hello.lan --run

To remove Lanner later: lanner-uninstall
DONE

#!/usr/bin/env bash
# Build and install the Lanner production C++ compiler from source with g++.
#
#   curl -fsSL https://raw.githubusercontent.com/Monank2011/LannerLang/main/tools/install-from-source-g++.sh | bash
#
# Or, to build a local checkout/extracted source tree instead of cloning:
#
#   LANNER_SOURCE_DIR=/path/to/LannerLang bash tools/install-from-source-g++.sh
#
# Requirements: git (only when cloning), g++ with C++17 support, CMake 3.16 or newer.
# Clang/LLVM 15 or newer is needed only to compile Lanner programs to native code
# (the compiler itself does not link against LLVM). The installed `lanner` wrapper
# finds a system Clang automatically or honors LANNER_CLANG.
#
# Installs under LANNER_PREFIX (default ~/.local/lanner/source):
#   bin/lanner-bin     the production C++ compiler
#   bin/lanner         wrapper providing Clang and runtime discovery
#   bin/lanner-uninstall
#   share/lanner/runtime/lanner_runtime.c
#   examples/
set -euo pipefail

REPO_URL="${LANNER_REPO_URL:-https://github.com/Monank2011/LannerLang.git}"
SOURCE_DIR="${LANNER_SOURCE_DIR:-}"
PREFIX="${LANNER_PREFIX:-${HOME}/.local/lanner/source}"
MARK_BEGIN="# >>> lanner >>>"
MARK_END="# <<< lanner <<<"

say() { printf '%s\n' "$*"; }
die() { printf 'error: %s\n' "$*" >&2; exit 1; }

if [[ -n "$SOURCE_DIR" ]]; then
    [[ -f "$SOURCE_DIR/CMakeLists.txt" ]] || die "$SOURCE_DIR has no CMakeLists.txt; is it the LannerLang source tree?"
    say "Building from local source: $SOURCE_DIR"
else
    command -v git >/dev/null || die 'git is required to clone the source (or set LANNER_SOURCE_DIR)'
fi
command -v g++ >/dev/null || die 'g++ is required'
command -v cmake >/dev/null || die 'cmake is required'

WORK_DIR="$(mktemp -d)"
cleanup() { rm -rf "$WORK_DIR"; }
trap cleanup EXIT

if [[ -n "$SOURCE_DIR" ]]; then
    SRC="$SOURCE_DIR"
else
    git clone --depth 1 "$REPO_URL" "$WORK_DIR/LANNER"
    SRC="$WORK_DIR/LANNER"
fi

say 'Configuring and building the compiler with CMake + g++ (this takes a few minutes)...'
cmake -S "$SRC" -B "$WORK_DIR/build" -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=g++ -DLANNER_BUILD_TESTS=OFF
cmake --build "$WORK_DIR/build" --parallel
[[ -x "$WORK_DIR/build/lanner" ]] || die 'the build did not produce lanner'

# A quick sanity check on the freshly built compiler before installing it.
"$WORK_DIR/build/lanner" "$SRC/examples/hello.lan" --check >/dev/null

say "Installing under $PREFIX..."
mkdir -p "$PREFIX/bin" "$PREFIX/share/lanner/runtime" "$PREFIX/examples"
install -m 0755 "$WORK_DIR/build/lanner" "$PREFIX/bin/lanner-bin"
install -m 0644 "$SRC/src/runtime/lanner_runtime.c" "$PREFIX/share/lanner/runtime/lanner_runtime.c"
cp -a "$SRC/examples/." "$PREFIX/examples/"
[[ -f "$SRC/LICENSE" ]] && install -m 0644 "$SRC/LICENSE" "$PREFIX/LICENSE"

# The user-facing `lanner` command: finds a Clang/LLVM 15+ and points the compiler
# at its hosted runtime, then execs the production binary.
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
CLANG_PATH=""
if CLANG_PATH="$(find_system_clang)"; then
    say "  using system Clang: $CLANG_PATH"
else
    say "  note: no Clang/LLVM 15+ found; native compilation modes will ask for one until it is installed"
fi
{
    echo '#!/usr/bin/env bash'
    echo 'set -e'
    printf 'export LANNER_RUNTIME=%q\n' "$PREFIX/share/lanner/runtime/lanner_runtime.c"
    if [[ -n "$CLANG_PATH" ]]; then
        printf 'export LANNER_CLANG=%q\n' "$CLANG_PATH"
    fi
    printf 'exec %q "$@"\n' "$PREFIX/bin/lanner-bin"
} > "$PREFIX/bin/lanner"
chmod +x "$PREFIX/bin/lanner"

cat > "$PREFIX/bin/lanner-uninstall" <<UNINSTALL
#!/usr/bin/env bash
# Remove this Lanner source-build install (created by install-from-source-g++.sh).
set -euo pipefail
PREFIX="$PREFIX"
MARK_BEGIN="$MARK_BEGIN"
MARK_END="$MARK_END"
if [[ "\${1:-}" != "-y" ]]; then
    printf 'Remove the Lanner source install at %s and its PATH entries? [y/N] ' "\$PREFIX"
    read -r answer || answer=""
    case "\$answer" in y|Y|yes|YES) ;; *) echo "cancelled"; exit 0 ;; esac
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
echo "Lanner (source build) has been uninstalled. Open a new terminal to refresh PATH."
UNINSTALL
chmod +x "$PREFIX/bin/lanner-uninstall"

# Add the install to PATH, rustup-style, unless the caller opted out.
if [[ "${LANNER_NO_MODIFY_PATH:-0}" != 1 ]]; then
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
    say "  PATH not changed (LANNER_NO_MODIFY_PATH=1). Add ${PREFIX}/bin to your PATH."
fi

# Verify the installed wrapper end to end (front-end modes need no Clang).
"$PREFIX/bin/lanner" "$PREFIX/examples/hello.lan" --check >/dev/null

cat <<DONE

Lanner built from the latest source by Monank Gohil.
Compiler: $PREFIX/bin/lanner
Runtime:  $PREFIX/share/lanner/runtime/lanner_runtime.c
Examples: $PREFIX/examples

Open a new terminal (or run: . "$HOME/.profile"), then:

    lanner $PREFIX/examples/hello.lan --check

To remove this install later: lanner-uninstall
DONE

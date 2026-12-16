#!/usr/bin/env bash
# Build the Lanner release package for Linux x86_64 from the native distribution.
#
#   tools/package-release.sh OUT_DIR
#
# Output (in OUT_DIR):
#   lanner-<version>-linux-x86_64.tar.gz          the package the installer unpacks
#   lanner-<version>-linux-x86_64.tar.gz.sha256   its SHA-256 (the installer checks it)
#   lanner-init.sh, lanner-uninstall.sh           the installer scripts to publish next to it
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT="${1:?usage: package-release.sh OUT_DIR}"
VERSION="$(tr -d '[:space:]' < "$ROOT/VERSION")"
TARGET="linux-x86_64"
NAME="lanner-${VERSION}-${TARGET}"
DIST="$ROOT/dist-native"

[[ -x "$DIST/bin/lanner" && -x "$DIST/bin/lanner-native-core" ]] || {
    echo "error: $DIST is not built; run bootstrap.sh first" >&2; exit 1; }
[[ -f "$DIST/SHA256SUMS" ]] || { echo "error: $DIST/SHA256SUMS is missing" >&2; exit 1; }
[[ -f "$ROOT/tools/install.sh" ]] || { echo "error: $ROOT/tools/install.sh is missing" >&2; exit 1; }
[[ -f "$ROOT/examples/hello.lan" ]] || { echo "error: $ROOT/examples/hello.lan is missing" >&2; exit 1; }
(cd "$DIST" && sha256sum -c --quiet SHA256SUMS) || { echo "error: distribution checksums fail" >&2; exit 1; }

STAGE="$(mktemp -d)"
trap 'rm -rf "$STAGE"' EXIT
PKG="$STAGE/$NAME"
mkdir -p "$PKG"
cp -a "$DIST/bin" "$DIST/share" "$PKG/"
cp -a "$ROOT/examples" "$PKG/examples"
cp "$ROOT/LICENSE" "$ROOT/VERSION" "$PKG/"
# The in-package installer is what `lanner-install` (packaging/python) and the release
# README invoke after unpacking: <package>/install.sh with bin/ and share/ beside it.
install -m 0755 "$ROOT/tools/install.sh" "$PKG/install.sh"
cat > "$PKG/README.txt" <<README
Lanner ${VERSION} for Linux x86_64
==================================

Quick start:

  ./install.sh                # user install under ~/.local/lanner/${VERSION}
  sudo ./install.sh --system  # system install under /usr/local/lib/lanner/${VERSION}

install.sh installs the complete native toolchain (bin/, share/lanner, examples/) and
either reuses a system Clang/LLVM 15+ or downloads the pinned official LLVM/Clang
23.1.2 side by side into the Lanner prefix (about 2 GB). Options: --no-llvm,
--llvm-archive FILE, --no-modify-path, -y. See ./install.sh --help.

After a user install, open a new terminal and try:

  lanner examples/hello.lan --run

Package layout:

  bin/lanner              toolchain driver (also installed as lanner-native)
  bin/lanner-native-core  the Lanner-generated native compiler core
  bin/frontend/           Lanner-written lexer/parser/comptime/declaration workers
  share/lanner/runtime/  the hosted C runtime linked into Lanner programs
  examples/               the Lanner example corpus
  install.sh              this package's installer
  SHA256SUMS              checksums of every file in this package
  LICENSE, VERSION        license and version of this package

SHA-256 of this archive is published next to it as
lanner-${VERSION}-linux-x86_64.tar.gz.sha256.
README

# The package manifest describes everything the user unpacks (bin, share, examples
# and the installer), so it is regenerated here instead of shipping the dist-native
# one, which only covers bin/.
(cd "$PKG" && find . -type f -not -name SHA256SUMS -print0 | sort -z | xargs -0 sha256sum > SHA256SUMS)

mkdir -p "$OUT"
tar --owner=0 --group=0 --numeric-owner -czf "$OUT/$NAME.tar.gz" -C "$STAGE" "$NAME"
(cd "$OUT" && sha256sum "$NAME.tar.gz" > "$NAME.tar.gz.sha256")
cp "$ROOT/tools/lanner-init.sh" "$ROOT/tools/lanner-uninstall.sh" "$OUT/"
echo "packaged: $OUT/$NAME.tar.gz"
cat "$OUT/$NAME.tar.gz.sha256"

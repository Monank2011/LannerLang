#!/usr/bin/env bash
set -euo pipefail
# Verify a SHA256SUMS manifest against the source tree it describes.
# Usage: verify_sha256sums.sh ROOT MANIFEST
ROOT="${1:?usage: verify_sha256sums.sh ROOT MANIFEST}"
MANIFEST="${2:?usage: verify_sha256sums.sh ROOT MANIFEST}"
cd "$ROOT"
if ! sha256sum -c --quiet "$MANIFEST"; then
    echo "error: source manifest check failed: $MANIFEST" >&2
    exit 1
fi
echo "source manifest: $(wc -l < "$MANIFEST") files verified against $(basename "$MANIFEST")"

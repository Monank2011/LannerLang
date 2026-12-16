#!/usr/bin/env bash
# Remove a Lanner install made by lanner-init.sh: the install root and the PATH lines it added.
set -euo pipefail
LANNER_HOME="${LANNER_HOME:-${HOME}/.lanner}"
MARK_BEGIN="# >>> lanner >>>"
MARK_END="# <<< lanner <<<"

if [[ "${1:-}" != "-y" ]]; then
    printf 'Remove Lanner from %s and its PATH entries? [y/N] ' "$LANNER_HOME"
    read -r answer || answer=""
    case "$answer" in y|Y|yes|YES) ;; *) echo "cancelled"; exit 0 ;; esac
fi

for rc in "$HOME/.profile" "$HOME/.bashrc" "$HOME/.zshrc"; do
    [[ -f "$rc" ]] || continue
    if grep -qF "$MARK_BEGIN" "$rc"; then
        tmp="$(mktemp)"
        awk -v b="$MARK_BEGIN" -v e="$MARK_END" '
            index($0, b) == 1 { skip = 1; next }
            index($0, e) == 1 { skip = 0; next }
            !skip { print }' "$rc" > "$tmp"
        cat "$tmp" > "$rc"
        rm -f "$tmp"
        echo "removed PATH entries from $rc"
    fi
done

if [[ -d "$LANNER_HOME" ]]; then
    rm -rf "$LANNER_HOME"
    echo "removed $LANNER_HOME"
fi
echo "Lanner has been uninstalled. Open a new terminal to refresh PATH."

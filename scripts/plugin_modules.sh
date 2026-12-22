#!/usr/bin/env bash
# Takes the modules (ELF shared objects, Mach-O bundles) out of plugin files, for tools that look at them.
#
#   scripts/plugin_modules.sh <dir> <plugin file>...     -> <dir>/<plugin file's name>.module
set -euo pipefail
[ $# -ge 2 ] || { sed -n '2,4p' "$0"; exit 2; }
DEST="$1"; shift
mkdir -p "$DEST"
for f in "$@"; do
  size="$(LC_ALL=C sed -n 's/^SIZE = \([0-9]*\)$/\1/p;/^$/q' "$f")"
  [ -n "$size" ] || { echo "plugin_modules: $f is not a plugin file" >&2; exit 1; }
  tail -c "$size" "$f" > "$DEST/$(basename "$f").module"
done

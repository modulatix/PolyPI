#!/bin/sh
# Prints the version of a PolyPI package, from project(polypi VERSION x.y.z) in CMakeLists.txt and git:
#   x.y.z                      HEAD is tagged vx.y.z (a release; the tag must match CMakeLists.txt)
#   x.y.z~git<N>.<sha>         otherwise: a snapshot before the release x.y.z (N = commits in HEAD)
#   ...+dirty                  uncommitted changes (local builds only)
# The "~" sorts before the release in Debian's ordering, so the release replaces any snapshot of it.
#   scripts/version.sh            -> 0.1.0~git12.040a8af
#   scripts/version.sh --base     -> 0.1.0 (for Info.plist's CFBundleShortVersionString)
set -eu
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
base="$(sed -n 's/^project(polypi VERSION \([0-9][0-9.]*\).*/\1/p' "$ROOT/CMakeLists.txt")"
[ -n "$base" ] || { echo "version.sh: no project(polypi VERSION ...) in CMakeLists.txt" >&2; exit 1; }
if [ "${1:-}" = --base ]; then echo "$base"; exit 0; fi

if ! git -C "$ROOT" rev-parse HEAD >/dev/null 2>&1; then
  echo "$base"
  exit 0
fi
tag="$(git -C "$ROOT" describe --tags --exact-match --match 'v[0-9]*' HEAD 2>/dev/null || true)"
dirty=""
git -C "$ROOT" diff --quiet HEAD -- 2>/dev/null || dirty="+dirty"
if [ -n "$tag" ]; then
  [ "${tag#v}" = "$base" ] || {
    echo "version.sh: tag $tag does not match project(polypi VERSION $base) in CMakeLists.txt" >&2; exit 1; }
  echo "$base$dirty"
else
  n="$(git -C "$ROOT" rev-list --count HEAD)"
  sha="$(git -C "$ROOT" rev-parse --short=7 HEAD)"
  echo "$base~git$n.$sha$dirty"
fi

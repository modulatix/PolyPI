#!/usr/bin/env bash
# Puts the PolyPI plugin SDK together: everything needed to build synth engines and Sample Editor effects for
# PolyPI with an ordinary compiler (sdk/README.md). The build uses it for the plugins PolyPI comes with, and the
# packages carry a copy.
#
#   scripts/make_plugin_sdk.sh <dir> [firmware sources]
#     <dir>              e.g. ~/polypi-sdk; then: ~/polypi-sdk/build_plugin.sh <your synth's folder>
#     firmware sources   the patched copy a build made (build/<preset>/tracker-src); default: made here
#
#   -> <dir>/build_plugin.sh, README.md, include/, synths/ (this repository's sdk/)
#      <dir>/tracker-ce/   the firmware's SDK headers, examples and effects, with patches/ applied, and its licence
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
[ $# -ge 1 ] || { sed -n '2,13p' "$0"; exit 2; }
DEST="$1"
SRC="${2:-}"
if [ -z "$SRC" ]; then
  [ -f "$ROOT/external/tracker-ce/LICENSE" ] || { echo "make_plugin_sdk: external/tracker-ce is empty (git submodule update --init)" >&2; exit 1; }
  SRC="$(mktemp -d "${TMPDIR:-/tmp}/polypi-sdk.XXXXXX")"
  trap 'rm -rf "$SRC" "$SRC.stage"' EXIT
  "$ROOT/scripts/prepare_tracker.sh" "$SRC" >/dev/null
fi

mkdir -p "$DEST/tracker-ce"
# By content and without times: files that did not change are not touched, and the plugins are not built again.
rsync -rlp --checksum --delete --exclude /tracker-ce --exclude .DS_Store "$ROOT/sdk/" "$DEST/"
# Of util/3rdparty only what the synth headers use: Boost is here for container/static_vector.hpp.
keep=(/LICENSE /synth/ '/synth/include/***' '/synth/config/***'
  /util/ '/util/include/***' /util/3rdparty/ /util/3rdparty/enum_util.h '/util/3rdparty/tiny/***'
  /util/3rdparty/fmt/ '/util/3rdparty/fmt/*.h' /util/3rdparty/fmt/LICENSE.rst /util/3rdparty/boost/
  /synth-plugin-sdk/ /editor-fx-sdk/ /editor-fx-sdk/tracker_plugin.h '/editor-fx-sdk/effects/***')
for d in config container core detail intrusive move predef; do keep+=("/util/3rdparty/boost/$d/***"); done
for f in assert config cstdint static_assert version; do keep+=("/util/3rdparty/boost/$f.hpp"); done
for d in include engines examples; do keep+=("/synth-plugin-sdk/$d/***"); done
rules=()
for k in "${keep[@]}"; do rules+=(--include "$k"); done
rsync -rlp --checksum --delete --delete-excluded "${rules[@]}" --exclude '*' "$SRC/" "$DEST/tracker-ce/"
echo "make_plugin_sdk: $DEST ready"

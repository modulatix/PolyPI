#!/usr/bin/env bash
# Builds synth engines and Sample Editor effects for PolyPI: one plugin file each, for one platform, to be
# copied to the card. The sources are the ones for the Polyend hardware (synth-plugin-sdk, editor-fx-sdk).
#
#   build_plugin.sh [options] SOURCE...
#     SOURCE            a synth: a folder with a psyn.conf (its keys: README.md)   -> <CODE_NAME>.<platform>.synth
#                       an effect: a .c file with "// PTFX_NAME: ..." comments     -> <file name>.<platform>.effect
#     -o, --out DIR     where the files go (default: the current folder)
#     --card DIR        put them on this card: DIR/System/Synths and DIR/System/Effects (~/PolyPI is the usual one)
#     --platform NAME   armhf, arm64 (Raspberry Pi OS 32-bit, 64-bit), x86_64, i686 (a Linux PC) or macos (Apple
#                       Silicon and Intel in one file). Default: what the compiler makes programs for.
#     -h, --help
#
# Needs a C and C++20 compiler (Debian, Raspberry Pi OS: sudo apt install g++; macOS: xcode-select --install) and
# nothing else. Environment: CC, CXX (default cc, c++; a cross compiler for another platform), CFLAGS, CXXFLAGS,
# LDFLAGS (added to the ones below). A failed build leaves the old file alone.
set -euo pipefail
SELF="$0"
while [ -L "$SELF" ]; do # through a link such as /usr/bin/polypi-build-plugin
  LINK="$(readlink "$SELF")"
  case "$LINK" in /*) SELF="$LINK" ;; *) SELF="$(dirname "$SELF")/$LINK" ;; esac
done
SDK="$(cd "$(dirname "$SELF")" && pwd)"
TRACKER="$SDK/tracker-ce"
CC="${CC:-cc}"
CXX="${CXX:-c++}"

die() { echo "build_plugin: $*" >&2; exit 1; }
usage() { sed -n '2,/^[^#]/s/^# \{0,1\}//p' "$0"; }

OUT="."
CARD=""
PLATFORM=""
BUNDLED=0
SOURCES=()
while [ $# -gt 0 ]; do
  case "$1" in
    -o|--out) [ $# -ge 2 ] || die "$1 needs a folder"; OUT="$2"; shift 2 ;;
    --card) [ $# -ge 2 ] || die "$1 needs a folder"; CARD="$2"; shift 2 ;;
    --platform) [ $# -ge 2 ] || die "$1 needs a name"; PLATFORM="$2"; shift 2 ;;
    --bundled) BUNDLED=1; shift ;; # the plugins PolyPI comes with: it may replace them on a card (src/plugins/BundledPlugins)
    -h|--help) usage; exit 0 ;;
    -*) die "unknown option $1 (--help lists them)" ;;
    *) SOURCES+=("$1"); shift ;;
  esac
done
[ ${#SOURCES[@]} -gt 0 ] || { usage >&2; exit 2; }
[ -f "$TRACKER/synth-plugin-sdk/include/psyn/psyn_plugin.h" ] ||
  die "the SDK's headers are missing in $TRACKER (in a PolyPI source tree: scripts/make_plugin_sdk.sh DIR, then DIR/build_plugin.sh)"
command -v "$CC" >/dev/null || die "no C compiler ($CC): install one, or name it in CC"

CLANG=0
if "$CC" --version 2>/dev/null | grep -qi clang; then CLANG=1; fi

# ---- the platform and its flags. The CPUs are the oldest ones PolyPI itself supports.
if [ -z "$PLATFORM" ]; then
  machine="$("$CC" -dumpmachine)"
  case "$machine" in
    arm*-linux-gnueabihf) PLATFORM=armhf ;;
    aarch64*-linux*) PLATFORM=arm64 ;;
    x86_64*-linux*) PLATFORM=x86_64 ;;
    i?86*-linux*) PLATFORM=i686 ;;
    *-apple-darwin*) PLATFORM=macos ;;
    *) die "$CC makes programs for $machine: say --platform armhf, arm64, x86_64, i686 or macos" ;;
  esac
fi
case "$PLATFORM" in
  armhf) ARCH=(-mcpu=cortex-a7 -mfpu=neon-vfpv4 -mfloat-abi=hard -mthumb) ;;
  arm64) ARCH=(-mcpu=cortex-a53) ;;
  x86_64) ARCH=(-m64 -march=x86-64 -mtune=generic) ;;
  i686) ARCH=(-m32 -march=pentium4 -mtune=generic -mfpmath=sse) ;;
  macos) ARCH=(-arch arm64 -arch x86_64 -mmacosx-version-min=13.0) ;;
  *) die "unknown platform $PLATFORM (armhf, arm64, x86_64, i686, macos)" ;;
esac
COMMON=("${ARCH[@]}" -O2 -fPIC -fvisibility=hidden -fno-common -ffunction-sections -fdata-sections -I"$SDK/include")
if [ "$PLATFORM" = macos ]; then
  LINK=("${ARCH[@]}" -bundle -Wl,-dead_strip)
else
  # The C++ library goes in, so the plugin does not depend on the version the system has.
  LINK=("${ARCH[@]}" -shared -s -Wl,--gc-sections -Wl,--no-undefined -static-libstdc++)
fi
# The synths' DSP is written for -ffast-math (synth-plugin-sdk/Makefile). Not for linking: it would switch the
# whole program's rounding of tiny numbers.
SYNTH=(-DPLATFORM_RPI=1 -DPRODUCT_WAVE=1 -DNDEBUG -ffast-math -fno-math-errno)
for d in synth-plugin-sdk/include synth/include synth/config util/include util/3rdparty; do
  SYNTH+=(-isystem "$TRACKER/$d")
done
CXX20=(-std=gnu++20 -fno-exceptions -fno-rtti -include polypi_synth_prefix.h)
[ "$PLATFORM" != armhf ] || [ "$CLANG" = 1 ] || SYNTH+=(-mfp16-format=ieee) # GCC's __fp16, which clang always has
if [ "$CLANG" = 1 ]; then
  # clang 16-19 take a check in util/3rdparty/enum_util.h for an error; later ones do not know the option.
  CXX20+=(-Wno-enum-constexpr-conversion -Wno-unknown-warning-option -Wno-inconsistent-missing-override)
fi

WORK="$(mktemp -d "${TMPDIR:-/tmp}/polypi-plugin.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT
export TMPDIR="$WORK" # the compilers' own temporary files go with it
trap 'exit 130' INT TERM
JOBS="$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 2)"

# compile <object> <source> [flags]: in the background, as many at a time as there are cores
compile() {
  local obj="$1" src="$2"; shift 2
  while [ "$(jobs -rp | wc -l)" -ge "$JOBS" ]; do sleep 0.05; done
  case "$src" in
    *.c) "$CC" "${COMMON[@]}" -std=gnu11 "$@" ${CFLAGS:-} -c "$src" -o "$obj" & ;;
    *) "$CXX" "${COMMON[@]}" "${CXX20[@]}" "$@" ${CXXFLAGS:-} -c "$src" -o "$obj" & ;;
  esac
}

# link <compiler> <output> <exported name> <object>...: everything else stays inside, so that nothing in a plugin
# can get mixed up with the program or another plugin
link() {
  local compiler="$1" out="$2" name="$3" export; shift 3
  if [ "$PLATFORM" = macos ]; then
    export="-Wl,-exported_symbol,_$name"
  else
    echo "{ global: $name; local: *; };" > "$out.map"
    export="-Wl,--version-script=$out.map"
  fi
  "$compiler" "${LINK[@]}" "$export" "$@" ${LDFLAGS:-} -lm -o "$out"
}

# pack <output file> <module> <header line>...: the plugin file, format in src/plugins/PluginFile.h
pack() {
  local file="$1" module="$2" tmp; shift 2
  { printf 'PolyPI plugin 1\n'; printf '%s\n' "$@"; [ "$BUNDLED" = 0 ] || echo "BUNDLED = 1"
    echo "SIZE = $(($(wc -c < "$module")))"; } > "$WORK/head"
  local sum; sum="$({ cat "$WORK/head"; echo; cat "$module"; } | cksum)"
  mkdir -p "$(dirname "$file")"
  tmp="$(dirname "$file")/.$(basename "$file").new"
  { cat "$WORK/head"; echo "CKSUM = ${sum%% *}"; echo; cat "$module"; } > "$tmp"
  mv -f "$tmp" "$file"
  echo "build_plugin: $file ($(($(wc -c < "$file") / 1024)) KB)"
}

target_dir() { if [ -n "$CARD" ]; then echo "$CARD/System/$1"; else echo "$OUT"; fi; }

# ---- a synth: psyn.conf holds the arguments of synth-plugin-sdk/tools/psyn_builder.py in capitals
build_synth() {
  local dir="$1" conf="$1/psyn.conf" s i n=0
  conf() { # conf KEY DEFAULT
    local v; v="$(sed -n "s/^$1[[:space:]]*=[[:space:]]*//p" "$conf" | head -n 1 | sed 's/[[:space:]]*$//')"
    printf '%s' "${v:-$2}"
  }
  number() { # number KEY DEFAULT MIN MAX
    local v; v="$(conf "$1" "$2")"
    case "$v" in ""|*[!0-9]*) die "$conf: $1 = $v is not a number" ;; esac
    { [ "$v" -ge "$3" ] && [ "$v" -le "$4" ]; } || die "$conf: $1 = $v, must be $3 to $4"
    echo "$1 = $v"
  }
  text() { # text KEY DEFAULT MAXLENGTH
    local v; v="$(conf "$1" "$2")"
    [ ${#v} -le "$3" ] || die "$conf: $1 = \"$v\" is longer than $3 characters"
    echo "$1 = $v"
  }
  local code; code="$(conf CODE_NAME "")"
  case "$code" in
    "") die "$conf: CODE_NAME is missing" ;;
    *[!A-Za-z0-9_-]*) die "$conf: CODE_NAME = $code: letters, digits, - and _ only" ;;
  esac
  local srcs; srcs="$(conf SOURCES "")"
  [ -n "$srcs" ] || die "$conf: SOURCES is missing"
  local head=("KIND = synth" "PLATFORM = $PLATFORM"
    "API = $(sed -n 's/^#define PSYN_API_VERSION \([0-9]*\).*/\1/p' "$TRACKER/synth-plugin-sdk/include/psyn/psyn_plugin.h")")
  local line
  # (an assignment each, so that a failed check ends the script)
  line="$(text CODE_NAME "" 7)"; head+=("$line")
  line="$(text DISPLAY_NAME "$code" 23)"; head+=("$line")
  line="$(text PATCH_FOLDER "$code" 15)"; head+=("$line")
  line="$(number TYPE_ID_WAVE 0 0 998)"; head+=("$line")
  line="$(number TYPE_ID_PLAY_TRACKER 0 0 998)"; head+=("$line")
  line="$(number DEFAULT_VOICES 4 1 8)"; head+=("$line")
  line="$(number MAX_VOICES 8 1 8)"; head+=("$line")
  line="$(number OUTPUT_CHANNELS 2 1 2)"; head+=("$line")
  for s in RENDERS_AUX HAS_SAMPLE_SLOTS SUPPORTS_IDLE_SLEEP HAS_VOICE_TICK_IDLE HAS_RANDOMIZE_PATCH; do
    line="$(number "$s" 0 0 1)"; head+=("$line")
  done
  local flags=("${SYNTH[@]}")
  for i in $(conf INCLUDES ""); do flags+=(-I"$dir/$i"); done

  local o="$WORK/$code" objs=() pids=() linker="$CC"
  mkdir -p "$o"
  for s in $srcs; do
    [ -f "$dir/$s" ] || die "$conf: no source file $dir/$s"
    case "$s" in *.c) ;; *) linker="$CXX" ;; esac
    n=$((n + 1))
    compile "$o/$n.o" "$dir/$s" "${flags[@]}"
    pids+=($!)
    objs+=("$o/$n.o")
  done
  compile "$o/module.o" "$SDK/include/polypi_synth_module.c" "${SYNTH[@]}"
  pids+=($!)
  local failed=0 # wait for all of them: they write into the folder that goes away with this script
  for i in "${pids[@]}"; do wait "$i" || failed=1; done
  [ "$failed" = 0 ] || die "$code: compiling failed"
  link "$linker" "$o/module" polypi_synth "$o/module.o" "${objs[@]}" || die "$code: linking failed"
  pack "$(target_dir Synths)/$code.$PLATFORM.synth" "$o/module" "${head[@]}"
}

# ---- an effect: what editor-fx-sdk/ptfx_builder.py takes from the comments
build_effect() {
  local src="$1" id v flag flags=0
  id="$(basename "$src" .c)"
  src="$(cd "$(dirname "$src")" && pwd)/$(basename "$src")"
  meta() { sed -n "s|^//[[:space:]]*PTFX_$1[[:space:]]*:[[:space:]]*||p" "$src" | head -n 1 | tr -d '\r' | sed 's/[[:space:]]*$//'; }
  for flag in $(meta FLAGS | tr ',|' '  '); do
    case "$(echo "$flag" | tr a-z A-Z)" in
      EFFECT) ;; GENERATOR) flags=$((flags | 1)) ;; STEREO) flags=$((flags | 2)) ;; WAVETABLE) flags=$((flags | 4)) ;;
      CONVERT_TO_MONO) flags=$((flags | 8)) ;; IMX_ONLY) flags=$((flags | 16)) ;;
      *) die "$src: PTFX_FLAGS: unknown flag $flag" ;;
    esac
  done
  v="$(meta SCRATCH)"
  case "${v:-0}" in *[!0-9]*) die "$src: PTFX_SCRATCH: $v is not a number" ;; esac
  local o="$WORK/$id" name; name="$(meta NAME)"
  mkdir -p "$o"
  # The file is included, not compiled on its own: its PLUGIN_PARAMS array gives the parameter count.
  printf '#include "%s"\n#include "polypi_effect_module.c"\n' "$src" > "$o/module.c"
  "$CC" "${COMMON[@]}" -std=gnu11 -I"$TRACKER/editor-fx-sdk" ${CFLAGS:-} -c "$o/module.c" -o "$o/module.o" ||
    die "$id: compiling failed"
  link "$CC" "$o/module" polypi_effect "$o/module.o" || die "$id: linking failed"
  pack "$(target_dir Effects)/$id.$PLATFORM.effect" "$o/module" "KIND = effect" "PLATFORM = $PLATFORM" "API = 1" \
    "NAME = $(echo "${name:-$id}" | cut -c1-31)" "AUTHOR = $(meta AUTHOR | cut -c1-15)" "FLAGS = $flags" "SCRATCH = ${v:-0}"
}

[ -z "$CARD" ] || [ -d "$CARD" ] || die "no card folder $CARD"
for s in "${SOURCES[@]}"; do
  s="${s%/psyn.conf}"
  if [ -f "$s/psyn.conf" ]; then build_synth "${s%/}"
  elif [ -d "$s" ]; then die "$s has no psyn.conf (README.md describes it)"
  elif [ ! -f "$s" ]; then die "no $s"
  elif [ "${s%.c}" != "$s" ] && grep -q 'PLUGIN_PARAMS' "$s"; then build_effect "$s"
  else die "$s: a synth is a folder with a psyn.conf, an effect a .c file with PLUGIN_PARAMS"
  fi
done

#!/bin/sh
# PolyPI @VERSION@ for a Linux PC (@ARCH@): a self-extracting installer, made by scripts/make_linux_run.sh.
# A short POSIX sh script followed by a tar.gz of the program, from line @PAYLOAD_LINE@ on.
# Run it with "sh <this file> --help". Installed, a copy of this script without the program is uninstall.sh.
set -u
VERSION='@VERSION@'
ARCH='@ARCH@'
PAYLOAD_LINE=@PAYLOAD_LINE@
PAYLOAD_SHA256='@PAYLOAD_SHA256@'
PAYLOAD_CKSUM='@PAYLOAD_CKSUM@'
GLIBC_MIN='@GLIBC_MIN@'
MARKER=.polypi-install

usage() {
  cat <<EOF
PolyPI $VERSION for Linux ($ARCH): the Polyend Tracker CE firmware as a program.

  sh ${SELF_NAME} [option]

  (no option)          install for this user, or update an installation (the card and settings stay):
                         the program into ~/.local/share/polypi, "polypi" into ~/.local/bin,
                         "PolyPI" into the applications menu. As root: /opt/polypi, /usr/local/bin and
                         /usr/local/share/applications, for every user.
  --install-dir DIR    install into (or uninstall from) DIR instead
  --no-menu            no applications menu entry and no "polypi" command, only the files
  --uninstall          remove the installation (the card ~/PolyPI and the settings stay)
  --run [ARGS...]      run PolyPI without installing it (unpacked into ~/.cache, removed on exit);
                         ARGS go to polypi, e.g. --run --fullscreen, --run --help
  --extract DIR        only unpack the program into DIR
  --check              check the file, the computer and the libraries, install nothing
  --version            print the version
  --help               this text

The music (the "SD card") is the folder ~/PolyPI, the settings are ~/.config/polypi/polypi.ini.
More: https://github.com/modulatix/PolyPI/blob/main/docs/linux.md
EOF
}

say() { printf '%s\n' "$*"; }
warn() { printf 'polypi: %s\n' "$*" >&2; }
die() { printf 'polypi: %s\n' "$*" >&2; exit 1; }

SELF="$0"
SELF_NAME="$(basename -- "$SELF")"
[ -f "$SELF" ] || die "cannot read myself ($SELF): save the file, then run: sh PolyPI-$VERSION-$ARCH.run"

has_payload() {
  [ "$(wc -l < "$SELF" | tr -d ' ')" -ge "$PAYLOAD_LINE" ]
}
payload() { tail -n +"$PAYLOAD_LINE" "$SELF"; }

verify() {
  has_payload || die "the program is not in this file (an uninstall.sh does only --uninstall)"
  if command -v sha256sum >/dev/null 2>&1; then
    sum="$(payload | sha256sum | cut -d' ' -f1)"
    [ "$sum" = "$PAYLOAD_SHA256" ] || die "the file is damaged (SHA-256 mismatch): download it again"
  else
    sum="$(payload | cksum | tr -s ' \t' ' ')"
    [ "$sum" = "$PAYLOAD_CKSUM" ] || die "the file is damaged (checksum mismatch): download it again"
  fi
}

# The machine: the CPU, the dynamic loader of this build's architecture, glibc.
check_system() {
  [ "$(uname -s)" = Linux ] || die "this is PolyPI for Linux; this system is $(uname -s)"
  m="$(uname -m)"
  case "$ARCH" in
    x86_64)
      case "$m" in x86_64|amd64) ;; *) die "this is the 64-bit x86 (x86_64) build; this computer is $m" ;; esac
      loader=/lib64/ld-linux-x86-64.so.2 ;;
    i686)
      case "$m" in i686|i586|i486|i386|x86_64|amd64) ;; *) die "this is the 32-bit x86 (i686) build; this computer is $m" ;; esac
      loader=/lib/ld-linux.so.2 ;;
  esac
  if [ ! -e "$loader" ]; then
    if [ "$ARCH" = i686 ]; then
      die "no 32-bit x86 libraries on this system ($loader). On a 64-bit system use the x86_64 build, or add
  the 32-bit libraries: Debian/Ubuntu: sudo dpkg --add-architecture i386 && sudo apt update &&
  sudo apt install libc6:i386 libgcc-s1:i386 libasound2:i386 (Ubuntu 24.04+, Debian 13+: libasound2t64:i386)"
    fi
    die "the system's dynamic loader $loader is missing: PolyPI needs a glibc-based distribution"
  fi
  glibc="$(getconf GNU_LIBC_VERSION 2>/dev/null | sed -n 's/^glibc //p')"
  if [ -z "$glibc" ]; then
    warn "cannot tell the C library's version (getconf GNU_LIBC_VERSION); PolyPI needs glibc $GLIBC_MIN or later"
  elif ! printf '%s\n%s\n' "$GLIBC_MIN" "$glibc" | awk -F. '
      NR == 1 { a = $1; b = $2 } NR == 2 { exit !($1 > a || ($1 == a && $2 >= b)) }'; then
    die "PolyPI needs glibc $GLIBC_MIN or later, this system has $glibc (Debian 12, Ubuntu 22.04, Fedora 35 and later have it)"
  fi
}

# Does the program start? Tells which library is missing, if one is.
check_libs() {
  out="$("$1/polypi" --help 2>&1 >/dev/null)" && return 0
  lib="$(printf '%s\n' "$out" | sed -n 's/.*error while loading shared libraries: \([^:]*\):.*/\1/p' | head -n 1)"
  if [ -n "$lib" ]; then
    case "$lib" in
      libasound.so.2) hint="the ALSA library: alsa-lib (Fedora, Arch, openSUSE), libasound2 (Debian, Ubuntu)" ;;
      libgcc_s.so.1) hint="GCC's runtime library: libgcc (Fedora, Arch), libgcc-s1 (Debian, Ubuntu)" ;;
      *) hint="$lib" ;;
    esac
    [ "$ARCH" = i686 ] && [ "$(uname -m)" = x86_64 ] && hint="$hint, the 32-bit (i386 / i686) package"
    warn "PolyPI does not start: $lib is missing. Install $hint."
  else
    warn "PolyPI does not start: $out"
  fi
  return 1
}

extract_to() {
  mkdir -p "$1" || die "cannot create $1"
  payload | gzip -dc | tar -xf - -C "$1" || die "unpacking into $1 failed (disk full?)"
}

# Where things go: for the user, or for everyone (root).
locations() {
  data="${XDG_DATA_HOME:-$HOME/.local/share}"
  if [ "$(id -u)" = 0 ]; then
    def_dest=/opt/polypi; bindir=/usr/local/bin; appsdir=/usr/local/share/applications
  else
    def_dest="$data/polypi"; bindir="$HOME/.local/bin"; appsdir="$data/applications"
  fi
  dest="${INSTALL_DIR:-$def_dest}"
  case "$dest" in /*) ;; *) dest="$(pwd)/$dest" ;; esac
  dest="${dest%/}"
}

desktop_entry() {
  cat <<EOF
[Desktop Entry]
Type=Application
Name=PolyPI
GenericName=Music tracker
Comment=Polyend Tracker CE (Tracker+ firmware), played from the keyboard
Exec="$dest/polypi"
TryExec=$dest/polypi
Icon=$dest/polypi.svg
Terminal=false
Categories=AudioVideo;Audio;Music;
Keywords=tracker;sequencer;sampler;synth;polyend;
StartupWMClass=polypi
X-PolyPI-Install=$dest
EOF
}

do_install() {
  verify
  check_system
  locations
  if [ -e "$dest" ] && [ ! -f "$dest/$MARKER" ] && [ -n "$(ls -A "$dest" 2>/dev/null)" ]; then
    die "$dest is not empty and is not a PolyPI installation: choose another --install-dir"
  fi
  parent="$(dirname "$dest")"
  mkdir -p "$parent" || die "cannot create $parent"
  new="$dest.new.$$"
  old="$dest.old.$$"
  trap 'rm -rf "$new"' EXIT
  trap 'exit 1' INT TERM
  extract_to "$new"
  head -n "$((PAYLOAD_LINE - 1))" "$SELF" > "$new/uninstall.sh" && chmod 755 "$new/uninstall.sh"
  previous=""
  [ -f "$dest/$MARKER" ] && previous="$(sed -n 's/^version=//p' "$dest/$MARKER")"
  menu=1
  [ "$NO_MENU" = 1 ] && menu=0
  {
    echo "version=$VERSION"
    echo "arch=$ARCH"
    if [ "$menu" = 1 ]; then
      echo "bin=$bindir/polypi"
      echo "desktop=$appsdir/polypi.desktop"
    fi
  } > "$new/$MARKER"
  # The program's files are replaced as a whole; a running PolyPI keeps the old ones until it quits.
  if [ -e "$dest" ]; then
    mv "$dest" "$old" || die "cannot replace $dest"
  fi
  mv "$new" "$dest" || { [ -e "$old" ] && mv "$old" "$dest"; die "cannot install into $dest"; }
  trap - EXIT
  rm -rf "$old"

  if [ "$menu" = 1 ]; then
    mkdir -p "$bindir" "$appsdir"
    if [ -e "$bindir/polypi" ] && [ ! -L "$bindir/polypi" ]; then
      warn "$bindir/polypi exists and is not ours: left as it is (PolyPI is $dest/polypi)"
    else
      ln -sfn "$dest/polypi" "$bindir/polypi"
    fi
    desktop_entry > "$appsdir/polypi.desktop"
    chmod 644 "$appsdir/polypi.desktop"
    command -v update-desktop-database >/dev/null 2>&1 && update-desktop-database -q "$appsdir" 2>/dev/null
  fi

  if [ -n "$previous" ]; then say "PolyPI $previous updated to $VERSION in $dest"; else say "PolyPI $VERSION installed in $dest"; fi
  check_libs "$dest" || warn "installed anyway: it starts once the library is there"
  if [ "$menu" = 1 ]; then
    say "Start it from the applications menu (PolyPI) or with: polypi"
    case ":$PATH:" in *":$bindir:"*) ;; *) say "  ($bindir is not in PATH yet: log in again, or run $dest/polypi)" ;; esac
  else
    say "Start it with: $dest/polypi"
  fi
  say "Uninstall: sh $dest/uninstall.sh"
  say "The card is ~/PolyPI (filled at the first start), the settings ~/.config/polypi; updates leave them alone."
}

do_uninstall() {
  locations
  if [ -z "$INSTALL_DIR" ] && ! has_payload; then
    dest="$(cd "$(dirname -- "$SELF")" && pwd)" # uninstall.sh inside the installation
  fi
  if [ -z "$INSTALL_DIR" ] && [ ! -f "$dest/$MARKER" ] && [ -L "$bindir/polypi" ]; then
    d="$(dirname "$(readlink "$bindir/polypi")")"
    [ -f "$d/$MARKER" ] && dest="$d"
  fi
  [ -f "$dest/$MARKER" ] || die "no PolyPI installation in $dest (give it with --install-dir)"
  bin="$(sed -n 's/^bin=//p' "$dest/$MARKER")"
  desktop="$(sed -n 's/^desktop=//p' "$dest/$MARKER")"
  if [ -n "$bin" ] && [ -L "$bin" ] && [ "$(readlink "$bin")" = "$dest/polypi" ]; then rm -f "$bin"; fi
  if [ -n "$desktop" ] && [ -f "$desktop" ] && grep -qxF "X-PolyPI-Install=$dest" "$desktop"; then
    rm -f "$desktop"
    command -v update-desktop-database >/dev/null 2>&1 && update-desktop-database -q "$(dirname "$desktop")" 2>/dev/null
  fi
  rm -rf "$dest" || die "cannot remove $dest"
  say "PolyPI removed from $dest."
  say "Kept: the card ~/PolyPI, the settings ~/.config/polypi and ~/.polypi (delete them by hand if you like)."
}

do_run() {
  verify
  check_system
  cache="${XDG_CACHE_HOME:-$HOME/.cache}"
  mkdir -p "$cache" || die "cannot create $cache"
  dir="$(mktemp -d "$cache/polypi-run.XXXXXX")" || die "cannot create a folder in $cache"
  trap 'rm -rf "$dir"' EXIT
  trap 'exit 130' INT TERM
  extract_to "$dir"
  check_libs "$dir" || exit 1
  "$dir/polypi" "$@"
}

do_check() {
  verify
  say "File: PolyPI $VERSION ($ARCH), checksum correct."
  check_system
  say "System: $(uname -m), glibc ${glibc:-unknown} (needs $GLIBC_MIN)."
  dir="$(mktemp -d "${TMPDIR:-/tmp}/polypi-check.XXXXXX")" || die "cannot create a temporary folder"
  trap 'rm -rf "$dir"' EXIT
  extract_to "$dir"
  if check_libs "$dir"; then say "Libraries: PolyPI starts."; else exit 1; fi
}

INSTALL_DIR=""
NO_MENU=0
ACTION=install
has_payload || ACTION=uninstall
while [ $# -gt 0 ]; do
  case "$1" in
    --install-dir) [ $# -ge 2 ] || die "--install-dir needs a folder"; INSTALL_DIR="$2"; shift 2 ;;
    --install-dir=*) INSTALL_DIR="${1#*=}"; shift ;;
    --no-menu) NO_MENU=1; shift ;;
    --uninstall) ACTION=uninstall; shift ;;
    --run) shift; do_run "$@"; exit $? ;;
    --extract) [ $# -ge 2 ] || die "--extract needs a folder"; verify; extract_to "$2"; say "Unpacked into $2"; exit 0 ;;
    --check) ACTION=check; shift ;;
    --version) say "PolyPI $VERSION ($ARCH)"; exit 0 ;;
    -h|--help) usage; exit 0 ;;
    *) die "unknown option $1 (--help lists them)" ;;
  esac
done
[ -n "${HOME:-}" ] || die "HOME is not set"
case "$ACTION" in
  install) do_install ;;
  uninstall) do_uninstall ;;
  check) do_check ;;
esac
exit 0

#!/usr/bin/env python3
"""Build a Debian bookworm sysroot for cross-compiling to Raspberry Pi or a Linux PC.

Usage: python3 -I scripts/make_sysroot.py <armhf|arm64|amd64|i386> <out_dir>

armhf  -> 32-bit ARMv7 hard-float (Raspberry Pi 2, 3, 4, 5, Zero 2)
arm64  -> 64-bit AArch64          (Raspberry Pi 3, 4, 5, Zero 2)
amd64  -> 64-bit x86_64 PC        (cmake/linux-x86_64.cmake)
i386   -> 32-bit x86 PC           (cmake/linux-i686.cmake)

Downloads .deb packages from deb.debian.org, resolves dependencies of the
seed packages below and unpacks them into <out_dir>. Absolute symlinks are
rewritten to relative ones so the tree works as a --sysroot.
"""
import io, lzma, os, subprocess, sys, tarfile, urllib.request

MIRROR = "https://deb.debian.org/debian"
SUITE = "bookworm"

SEEDS = [
    "libc6-dev", "linux-libc-dev", "libgcc-12-dev", "libstdc++-12-dev",
    # SDL3 backends for the console: KMSDRM video + GLES, ALSA audio, udev/evdev input
    "libasound2-dev", "libdrm-dev", "libgbm-dev", "libegl-dev", "libgles-dev",
    "libudev-dev", "libdbus-1-dev",
    # ... and for a desktop session (SDL loads them at run time, only where present):
    # Wayland (+ libdecor for window frames on GNOME), X11, the PipeWire / PulseAudio sound servers
    "libwayland-dev", "wayland-protocols", "libxkbcommon-dev", "libdecor-0-dev",
    "libx11-dev", "libxext-dev", "libxrandr-dev", "libxcursor-dev", "libxi-dev", "libxfixes-dev",
    "libxss-dev", "libxtst-dev",
    "libpulse-dev", "libpipewire-0.3-dev",
]
# Per architecture: a PC's SDL also has the desktop OpenGL renderer (GLX on X11, EGL on Wayland/KMSDRM),
# which needs the GL headers; a Pi uses OpenGL ES only.
EXTRA_SEEDS = {
    "amd64": ["libgl-dev"],
    "i386": ["libgl-dev"],
}
# Bump when SEEDS change: scripts/build_sdl3.sh rebuilds a sysroot with an older version.
SYSROOT_VERSION = 2
# Runtime-only/tooling packages we never need inside a sysroot.
SKIP = {
    "debconf", "dpkg", "perl-base", "install-info", "libc-bin", "tzdata",
    "sensible-utils", "init-system-helpers", "adduser", "lsb-base",
    "pkg-config", "pkgconf", "python3", "libdpkg-perl", "readline-common",
    "libc-dev-bin", "rpcsvc-proto", "systemd", "dbus", "dbus-bin", "dbus-daemon",
    "dbus-session-bus-common", "dbus-system-bus-common", "udev",
    "libasound2-data", "libdrm-common", "mesa-vulkan-drivers",
    # GPU driver blobs: only needed at runtime on the Pi, not for linking
    "libgl1-mesa-dri", "libllvm15", "libz3-4", "libicu72", "libsensors5", "libsensors-config",
    # pulled in by the -dev packages' tool dependencies (glib, pipewire), never linked
    "python3-minimal", "libpython3.11-minimal", "libpython3-stdlib", "python3-distutils",
    "python3-lib2to3", "libglib2.0-bin", "libglib2.0-dev-bin", "libglib2.0-data", "shared-mime-info",
    "xdg-user-dirs", "pipewire-bin", "pipewire", "libpipewire-0.3-modules", "libpipewire-0.3-common",
    "libspa-0.2-modules", "wireplumber", "pulseaudio", "libpulsedsp",
}


def fetch(url):
    with urllib.request.urlopen(url) as r:
        return r.read()


def parse_packages(text):
    pkgs, provides = {}, {}
    for stanza in text.split("\n\n"):
        f, key = {}, None
        for line in stanza.splitlines():
            if line.startswith(" ") and key:
                f[key] += "\n" + line
            elif ":" in line:
                key, _, val = line.partition(":")
                f[key] = val.strip()
        if "Package" not in f:
            continue
        pkgs[f["Package"]] = f
        for p in f.get("Provides", "").split(","):
            p = p.split("(")[0].strip()
            if p:
                provides.setdefault(p, f["Package"])
    return pkgs, provides


def deps_of(f):
    out = []
    for field in ("Pre-Depends", "Depends"):
        for group in f.get(field, "").split(","):
            alts = [a.split("(")[0].split(":")[0].strip() for a in group.split("|")]
            alts = [a for a in alts if a]
            if alts:
                out.append(alts)
    return out


def resolve(pkgs, provides, seeds):
    todo, chosen = list(seeds), set()
    while todo:
        name = todo.pop()
        if name in SKIP or name in chosen:
            continue
        real = name if name in pkgs else provides.get(name)
        if real is None:
            print(f"  ! no package for {name}, skipping")
            continue
        if real in chosen or real in SKIP:
            continue
        chosen.add(real)
        for alts in deps_of(pkgs[real]):
            pick = next((a for a in alts if a in chosen), None) or \
                next((a for a in alts if a in pkgs or a in provides), None)
            if pick:
                todo.append(pick)
    return sorted(chosen)


def ar_members(data):
    assert data[:8] == b"!<arch>\n", "not an ar archive"
    pos = 8
    while pos < len(data):
        hdr = data[pos:pos + 60]
        name = hdr[:16].decode().strip().rstrip("/")
        size = int(hdr[48:58].decode().strip())
        yield name, data[pos + 60:pos + 60 + size]
        pos += 60 + size + (size & 1)


def extract_deb(deb, out):
    for name, blob in ar_members(deb):
        if not name.startswith("data.tar"):
            continue
        if name.endswith(".zst"):
            blob = subprocess.run(["zstd", "-dc"], input=blob, capture_output=True, check=True).stdout
            mode = "r:"
        else:
            mode = "r:*"
        with tarfile.open(fileobj=io.BytesIO(blob), mode=mode) as t:
            for m in t.getmembers():
                if m.isdev():
                    continue
                t.extract(m, out, filter="tar" if hasattr(tarfile, "data_filter") else None)
        return
    raise RuntimeError("no data.tar in deb")


def fix_symlinks(root):
    root = os.path.abspath(root)
    for d, dirs, files in os.walk(root):
        for n in dirs + files:
            p = os.path.join(d, n)
            if os.path.islink(p):
                tgt = os.readlink(p)
                if tgt.startswith("/"):
                    new = os.path.relpath(root + tgt, d)
                    os.unlink(p)
                    os.symlink(new, p)


def main():
    arch, out = sys.argv[1], sys.argv[2]
    os.makedirs(out, exist_ok=True)
    cache = os.path.join(out, ".debcache")
    os.makedirs(cache, exist_ok=True)
    print(f"Fetching package index for {SUITE}/{arch} ...")
    idx = lzma.decompress(fetch(f"{MIRROR}/dists/{SUITE}/main/binary-{arch}/Packages.xz")).decode()
    pkgs, provides = parse_packages(idx)
    chosen = resolve(pkgs, provides, SEEDS + EXTRA_SEEDS.get(arch, []))
    print(f"{len(chosen)} packages")
    for name in chosen:
        fn = pkgs[name]["Filename"]
        local = os.path.join(cache, os.path.basename(fn))
        if not os.path.exists(local):
            print(f"  get {name} {pkgs[name]['Version']}")
            with open(local, "wb") as fh:
                fh.write(fetch(f"{MIRROR}/{fn}"))
        with open(local, "rb") as fh:
            extract_deb(fh.read(), out)
    # Debian bookworm is merged-/usr: make /lib and /lib64 point into /usr.
    for d in ("lib", "bin", "sbin"):
        p = os.path.join(out, d)
        if not os.path.lexists(p):
            os.symlink(f"usr/{d}", p)
    fix_symlinks(out)
    with open(os.path.join(out, "PACKAGES.txt"), "w") as fh:
        fh.write("\n".join(f"{n} {pkgs[n]['Version']}" for n in chosen) + "\n")
    with open(os.path.join(out, ".sysroot-version"), "w") as fh:
        fh.write(f"{SYSROOT_VERSION}\n")
    print("done:", out)


if __name__ == "__main__":
    main()

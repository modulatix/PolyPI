#!/usr/bin/env python3
"""Plays a PolyPI key script (tests/keys/*.keys) on the Raspberry Pi through a virtual keyboard.

The keys go to polypi_uinput on the Pi over ssh (a uinput keyboard: polypi sees it like a real USB
keyboard, the whole SDL evdev path included); "shot"/"frame" grab a picture of the Pi's HDMI output
from the grabber stream (scripts/grabber_stream.sh running in Terminal.app on this Mac).

  scripts/pi_keys.py [--host pi@IP] [--out DIR] [--grab URL] script.keys
  scripts/pi_keys.py -c "tap F12" -c "wait 500" -c "shot ${OUT}/menu.png"

Script commands as in src/frontend/KeyScript.h: tap, down, up, hold, repeat, caps, type, wait,
taptime, shot, frame, log, quit ("quit" only ends the script: polypi keeps running). Pictures are
whatever the grabber sees (e.g. 1920x1080), saved in the format of the file name's extension.
"""
import argparse
import os
import subprocess
import sys
import time

# Linux key codes (linux/input-event-codes.h) for the Keymap names used in key scripts.
CODES = {
    "ESC": 1, "MINUS": 12, "EQUALS": 13, "BACKSPACE": 14, "TAB": 15, "LBRACKET": 26, "RBRACKET": 27,
    "ENTER": 28, "RETURN": 28, "LCTRL": 29, "SEMICOLON": 39, "APOSTROPHE": 40, "GRAVE": 41, "LSHIFT": 42,
    "BACKSLASH": 43, "COMMA": 51, "PERIOD": 52, "SLASH": 53, "RSHIFT": 54, "KP_MULTIPLY": 55, "LALT": 56,
    "SPACE": 57, "CAPSLOCK": 58, "NUMLOCK": 69, "SCROLLLOCK": 70, "KP_7": 71, "KP_8": 72, "KP_9": 73,
    "KP_MINUS": 74, "KP_4": 75, "KP_5": 76, "KP_6": 77, "KP_PLUS": 78, "KP_1": 79, "KP_2": 80, "KP_3": 81,
    "KP_0": 82, "KP_PERIOD": 83, "NONUSBACKSLASH": 86, "F11": 87, "F12": 88, "KP_ENTER": 96, "RCTRL": 97,
    "KP_DIVIDE": 98, "RALT": 100, "HOME": 102, "UP": 103, "PAGEUP": 104, "LEFT": 105, "RIGHT": 106,
    "END": 107, "DOWN": 108, "PAGEDOWN": 109, "INSERT": 110, "DELETE": 111, "LGUI": 125, "RGUI": 126,
}
for i, c in enumerate("1234567890"):
    CODES[c] = 2 + i
for i in range(10):
    CODES["F%d" % (i + 1)] = 59 + i
for row, first in (("QWERTYUIOP", 16), ("ASDFGHJKL", 30), ("ZXCVBNM", 44)):
    for i, c in enumerate(row):
        CODES[c] = first + i
MODS = {"CTRL": 29, "ALT": 56, "GUI": 125, "SHIFT": 42}
# Characters for "type": (key, shift)
CHARS = {" ": ("SPACE", False), "-": ("MINUS", False), "_": ("MINUS", True), "=": ("EQUALS", False),
         ".": ("PERIOD", False), ",": ("COMMA", False), "/": ("SLASH", False), ":": ("SEMICOLON", True),
         "~": ("GRAVE", True), "'": ("APOSTROPHE", False)}


def chord(name):
    parts = name.upper().split("+")
    mods = [MODS[p] for p in parts[:-1]]
    key = parts[-1]
    if key not in CODES:
        raise ValueError("unknown key '%s'" % name)
    return mods, CODES[key]


class Pi:
    def __init__(self, host, binary):
        self.proc = subprocess.Popen(["ssh", "-o", "BatchMode=yes", host, "sudo -n " + binary],
                                     stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, bufsize=1)
        if self.proc.stdout.readline().strip() != "ready":
            raise SystemExit("polypi_uinput did not start on %s" % host)
        self.hold_ms, self.gap_ms = 60, 60
        self.down_keys = set()

    def send(self, line):
        self.proc.stdin.write(line + "\n")
        self.proc.stdin.flush()

    def sync(self):
        self.send("p")
        self.proc.stdout.readline()

    def down(self, name):
        mods, code = chord(name)
        for m in mods:
            self.send("d %d" % m)
        self.send("d %d" % code)
        self.down_keys.add(name)
        self.sync()

    def up(self, name):
        mods, code = chord(name)
        self.send("u %d" % code)
        for m in reversed(mods):
            self.send("u %d" % m)
        self.down_keys.discard(name)
        self.sync()

    def tap(self, name):
        self.down(name)
        time.sleep(self.hold_ms / 1000)
        self.up(name)
        time.sleep(self.gap_ms / 1000)

    def close(self):
        for k in list(self.down_keys):
            self.up(k)
        self.proc.stdin.close()
        self.proc.wait(timeout=5)


def grab(url, path):
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    for _ in range(3):
        r = subprocess.run(["ffmpeg", "-hide_banner", "-loglevel", "quiet", "-y", "-i", url, "-frames:v", "1",
                            "-update", "1", path], timeout=20)
        if r.returncode == 0 and os.path.exists(path):
            return True
    print("pi_keys: no picture from the grabber (%s): is scripts/grabber_stream.sh running?" % url, file=sys.stderr)
    return False


def run(pi, lines, out, url, shots=True):
    caps = False
    for n, raw in enumerate(lines, 1):
        line = raw.split("#", 1)[0].strip() if not raw.lstrip().startswith("type ") else raw.strip()
        if not line:
            continue
        line = line.replace("${OUT}", out)
        words = line.split()
        cmd, args = words[0], words[1:]
        reps = 1
        if cmd == "repeat":
            reps, cmd, args = int(args[0]), args[1], args[2:]
        for _ in range(reps):
            if cmd == "tap":
                for k in args:
                    pi.tap(k)
            elif cmd == "down":
                pi.down(args[0])
            elif cmd == "up":
                pi.up(args[0])
            elif cmd == "hold":
                pi.down(args[0])
                time.sleep(int(args[1]) / 1000)
                pi.up(args[0])
            elif cmd == "caps":
                want = args[0] == "on"
                if want != caps:
                    pi.tap("CAPSLOCK")
                    caps = want
            elif cmd == "type":
                for ch in line[5:]:
                    if ch.upper() in CODES and len(ch) == 1 and (ch.isalnum()):
                        pi.tap(("SHIFT+" if ch.isupper() else "") + ch.upper())
                    elif ch in CHARS:
                        k, shift = CHARS[ch]
                        pi.tap(("SHIFT+" if shift else "") + k)
            elif cmd == "wait":
                time.sleep(int(args[0]) / 1000)
            elif cmd == "taptime":
                pi.hold_ms, pi.gap_ms = int(args[0]), int(args[1])
            elif cmd in ("shot", "frame"):
                if shots:
                    grab(url, args[0])
            elif cmd == "log":
                print("pi_keys: " + " ".join(args))
            elif cmd == "quit":
                return
            else:
                raise SystemExit("line %d: unknown command '%s'" % (n, cmd))


def default_host():
    """$PI_HOST, else PI_HOST=... in local.env at the repository root (git-ignored)."""
    if os.environ.get("PI_HOST"):
        return os.environ["PI_HOST"]
    env = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "local.env")
    try:
        with open(env) as f:
            for line in f:
                key, _, value = line.strip().partition("=")
                if key == "PI_HOST":
                    return value.strip().strip('"')
    except OSError:
        pass
    return None


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("script", nargs="?")
    ap.add_argument("-c", action="append", default=[], help="a script line (several allowed)")
    ap.add_argument("--host", default=default_host(), help="pi@IP (default: $PI_HOST or local.env)")
    ap.add_argument("--binary", default="polypi/polypi_uinput", help="polypi_uinput on the Pi (home-relative)")
    ap.add_argument("--out", default=".", help="${OUT} in the script")
    ap.add_argument("--grab", default=os.environ.get("GRAB_URL", "udp://127.0.0.1:23000"))
    ap.add_argument("--no-shots", action="store_true",
                    help="skip shot/frame: another reader of the grabber's UDP stream (e.g. a recording) "
                         "would lose packets to them")
    a = ap.parse_args()
    if not a.host:
        raise SystemExit("no Pi address: --host pi@IP, PI_HOST=pi@IP, or PI_HOST in local.env")
    lines = list(a.c)
    if a.script:
        with open(a.script) as f:
            lines += f.read().splitlines()
    pi = Pi(a.host, a.binary)
    # Give SDL time to notice the new keyboard (udev hotplug).
    time.sleep(1.0)
    try:
        run(pi, lines, a.out, a.grab, not a.no_shots)
    finally:
        pi.close()


if __name__ == "__main__":
    main()

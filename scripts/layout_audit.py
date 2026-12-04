#!/usr/bin/env python3
"""Compare in-memory layouts of the structures the firmware writes to files.

The hardware build is arm-none-eabi-gcc for Cortex-M (AAPCS, 32-bit pointers, *short enums*:
arm-none-eabi defaults to -fshort-enums, Linux EABI does not). Its layouts are reproduced here with
clang for armv7 Linux + -fshort-enums ("ref"), and compared with what the PolyPI builds produce
(host, armhf, arm64) using `-Xclang -fdump-record-layouts`.

Usage (after scripts/prepare_tracker.sh and configuring build/polypi-{host,armhf,arm64}):
    python3 -I scripts/layout_audit.py [--all] [--show RECORD] [--check REC1,REC2,...]

Prints every non-std record whose layout differs from the reference. By default only the
translation units that read/write files are scanned (FILE_TUS); --all scans every core TU.
"""
import argparse
import json
import os
import re
import shlex
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

FILE_TUS = [
    "core/FileManager/fileManagerInstrument.cpp",
    "core/FileManager/fileManagerPattern.cpp",
    "core/FileManager/fileManagerProject.cpp",
    "core/FileManager/fileManagerSong.cpp",
    "core/FileManager/ProjectSave.cpp",
    "core/FileManager/ProjectOpen.cpp",
    "core/FileManager/PatternsMetadata.cpp",
    "core/FileManager/fileTransfer.cpp",
    "core/FileManager/fileManagerExport.cpp",
    "core/FileManager/fileManagerImportIt.cpp",
    "core/FileManager/fileManagerImportMod.cpp",
    "core/FileManager/fileManagerExportToMod.cpp",
    "core/FileManager/mtFileManagerOldVersionRecovery.cpp",
    "core/FileManager/instrumentFileValidation.cpp",
    "core/FileManager/fileManagerUndo.cpp",
    "core/FileManager/fileManagerWorkspace.cpp",
    "core/source/mtConfig.cpp",
    "core/source/SdStream.cpp",
    "core/interface/sampleEditor/fSampleEdit.cpp",
    "core/interface/fileBrowser/GlobalFileBrowser.cpp",
    "core/libs/NewDisplay/display.cpp",
    "core/synth/Synth.cpp",
    "core/effector/ptfx_loader.cpp",
]

HEADER = "*** Dumping AST Record Layout"


def load_commands(build_dir):
    with open(os.path.join(build_dir, "compile_commands.json")) as f:
        return {os.path.realpath(e["file"]): e for e in json.load(f)}


def dump(entry, extra):
    args = shlex.split(entry["command"])
    # drop output / dependency options, compile only to layouts
    out, skip = [], False
    for a in args:
        if skip:
            skip = False
            continue
        if a in ("-o", "-MF", "-MT", "-MQ"):
            skip = True
            continue
        if a in ("-c", "-MD", "-MMD"):
            continue
        out.append(a)
    out += ["-fsyntax-only", "-Xclang", "-fdump-record-layouts", "-w"] + extra
    r = subprocess.run(out, cwd=entry["directory"], capture_output=True, text=True)
    if r.returncode != 0:
        sys.stderr.write(r.stderr[-2000:])
    return r.stdout


def parse(text):
    records = {}
    for block in text.split(HEADER)[1:]:
        lines = [l.rstrip() for l in block.splitlines()[1:] if l.strip()]
        if not lines:
            continue
        m = re.match(r"\s*0 \| (?:struct|class|union) (.+)$", lines[0])
        if not m:
            continue
        name = m.group(1).strip()
        if name.startswith(("std::", "__", "(anonymous", "(lambda", "ScopeExit<", "boost::", "fmt::", "tiny::")):
            continue
        body, has_ptr = [], False
        for l in lines:
            if "[sizeof=" in l or "nvsize=" in l:
                body.append(re.sub(r"\s+", " ", l.split("|", 1)[-1].strip()))
            elif "|" in l:
                off, _, decl = l.partition("|")
                has_ptr |= "*" in decl or "vtable pointer" in decl
                # offsets + field names only: a field may legitimately change type (SamplePtr32)
                body.append(f"{off.strip()} {decl.split()[-1] if decl.split() else ''}")
        records.setdefault(name, ("\n".join(body), has_ptr))
    return records


def size_line(body):
    m = re.search(r"\[sizeof=(\d+), (?:dsize=\d+, )?align=(\d+)", body)
    return (int(m.group(1)), int(m.group(2))) if m else (None, None)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--build-prefix", default="build/polypi-", help="build dirs are <prefix>{host,armhf,arm64}")
    ap.add_argument("--tracker-src", default="build/<preset>/tracker-src")
    ap.add_argument("--all", action="store_true")
    ap.add_argument("--show", help="print full layouts of this record")
    ap.add_argument("--check", help="comma-separated records that must be identical to the reference")
    a = ap.parse_args()

    root = os.path.realpath(a.tracker_src)
    cmds = {t: load_commands(a.build_prefix + t) for t in ("armhf", "arm64", "host")}
    tus = sorted(k for k in cmds["armhf"] if "/core/" in k) if a.all else [os.path.join(root, t) for t in FILE_TUS]

    configs = {
        "ref": ("armhf", ["-fshort-enums"]),
        "armhf": ("armhf", []),
        "arm64": ("arm64", []),
        "host": ("host", []),
    }
    layouts = {c: {} for c in configs}

    def job(args):
        cfg, tu = args
        tgt, extra = configs[cfg]
        e = cmds[tgt].get(os.path.realpath(tu))
        return cfg, (parse(dump(e, extra)) if e else {})

    with ThreadPoolExecutor(max_workers=os.cpu_count()) as ex:
        for cfg, recs in ex.map(job, [(c, t) for c in configs for t in tus]):
            for k, v in recs.items():
                layouts[cfg].setdefault(k, v)

    if a.show:
        for c in configs:
            print(f"===== {c}\n{layouts[c].get(a.show, ('(none)',))[0]}\n")
        return

    ref = layouts["ref"]
    groups = {False: [], True: []}
    differing = set()
    for name in sorted(ref):
        body, has_ptr = ref[name]
        bad = []
        for c in ("armhf", "arm64", "host"):
            other = layouts[c].get(name)
            if other is not None and other[0] != body:
                bad.append(f"{c}={size_line(other[0])}")
        if bad:
            differing.add(name)
            groups[has_ptr].append(f"  {name}: ref={size_line(body)} " + " ".join(bad))
    print("Plain-data records that differ (candidates for file-format breakage):")
    print("\n".join(groups[False]) or "  (none)")
    print("\nRecords with pointers/vtables that differ (runtime-only, expected):")
    print("\n".join(groups[True]) or "  (none)")
    if a.check:
        for name in a.check.split(","):
            state = "missing" if name not in ref else ("DIFFERS" if name in differing else "identical")
            print(f"check {name}: {state} ref={size_line(ref[name][0]) if name in ref else '-'}")
    print(f"\n{len(ref)} records checked", file=sys.stderr)


if __name__ == "__main__":
    main()

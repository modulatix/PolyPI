#!/usr/bin/env python3
"""Compares the headers and parameter texts PolyPI makes for its effects (src/plugins/EffectPlugins.cpp; dumped by
polypi_plugins_test into <out>/fx-headers) with what editor-fx-sdk/ptfx_builder.py would put into the .ptfx of the
same effect (its own source parser and string table layout), field by field.

    python3 -I scripts/effect_header_check.py <tracker-ce/editor-fx-sdk> <out>/fx-headers
"""
import sys, struct, os, importlib.util
sdk, sd = sys.argv[1], sys.argv[2]
spec = importlib.util.spec_from_file_location("pb", os.path.join(sdk, "ptfx_builder.py")); pb = importlib.util.module_from_spec(spec); spec.loader.exec_module(pb)
bad = 0
for c in sorted(os.listdir(os.path.join(sdk, "effects"))):
    src = open(os.path.join(sdk, "effects", c)).read()
    meta = pb.parse_comments(src); params = pb.parse_params_from_source(src)
    data = open(os.path.join(sd, c[:-2] + ".ptfx"), "rb").read()
    magic, ver, flags = struct.unpack_from("<IHH", data, 0)
    name = data[8:40].split(b"\0")[0].decode(); n = data[56]; scratch, coff, csize = struct.unpack_from("<III", data, 60)
    payload = data[472:472 + csize]
    errs = []
    if name != meta.get("NAME"): errs.append(f"name {name!r}")
    if n != len(params): errs.append(f"params {n} vs {len(params)}")
    if scratch != int(meta.get("SCRATCH", 0)): errs.append("scratch")
    for i, p in enumerate(params[:n]):
        off = 88 + 32 * i
        lbl, mn, mx, df, st, unit, dt = struct.unpack_from("<8sffff6sB", data, off)
        lbl = lbl.split(b"\0")[0].decode()
        if lbl != p["label"] or chr(dt) != p["type"]: errs.append(f"p{i} label/type {lbl}/{chr(dt)} vs {p['label']}/{p['type']}")
        for a, b, k in ((mn, p["min"], "min"), (mx, p["max"], "max"), (df, p["default"], "def"), (st, p["step"], "step")):
            if abs(a - b) > 1e-6 * max(1, abs(b)): errs.append(f"p{i} {k} {a} vs {b}")
        if p["type"] == "l":
            o, cnt = struct.unpack_from("<HB", unit)
            opts = payload[o:].split(b"\0")[:cnt]
            if [x.decode() for x in opts] != p["options"]: errs.append(f"p{i} options {opts} vs {p['options']}")
        elif p["type"] == "t":
            o, cnt = struct.unpack_from("<HB", unit)
            if payload[o:].split(b"\0")[0].decode() != p.get("default_text", ""): errs.append(f"p{i} text")
        elif unit.split(b"\0")[0].decode() != p["unit"]: errs.append(f"p{i} unit {unit} vs {p['unit']}")
    print(("OK  " if not errs else "BAD ") + c, "; ".join(errs)); bad += bool(errs)
sys.exit(1 if bad else 0)

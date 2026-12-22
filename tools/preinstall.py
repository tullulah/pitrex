#!/usr/bin/env python3
"""preinstall.py CARD PACKAGE.uvp... -- a package installed on the card while it is built, as the
menu installs one (uvmc2-sdk/uvm2-sdk/uvm2_uvp.c): its files where the PiTrex keeps them, and its
record in .uvp/<id>.toml, which is how the menu lists it (and Settings > Uninstall game removes it).
The package itself does not go on the card: installed there, it was installed again by the menu
the first time it started, and again after every update (2026-12-22)."""
import os, sys, zipfile

# uvm2_uvp.c's MAP for the PiTrex; a package's uvmc2/ is not for this card
MAP = [("pitrex/zero2/", "/games/"), ("pitrex/zero1/", "/piZero1/"),
       ("gamedata/", "/gamedata/"), ("roms/", "/roms/")]
RECORDS = ".uvp"

def destination(name):
    for frm, to in MAP:
        if name.startswith(frm) and not name.endswith("/"):
            return to + name[len(frm):]
    return None

def install(card, package):
    with zipfile.ZipFile(package) as z:
        manifest = z.read("manifest.toml").decode()
        ident = next((l.split("=", 1)[1].strip().strip('"') for l in manifest.splitlines()
                      if l.strip().startswith("id")), None)
        if not ident: sys.exit("%s: no id in its manifest" % package)
        files, total = [], 0
        for e in z.infolist():
            dst = destination(e.filename)
            if not dst: continue
            out = os.path.join(card, dst.lstrip("/"))
            os.makedirs(os.path.dirname(out), exist_ok=True)
            with open(out, "wb") as f: f.write(z.read(e))
            files.append(dst); total += e.file_size
    # the record, as the console writes it: the manifest without its [[file]] list, then [installed]
    head = manifest.split("\n[[file]]")[0].rstrip("\n") + "\n"
    record = head + "\n[installed]\nfiles = [" + ", ".join('"%s"' % f for f in files) + "]\nbytes = %d\n" % total
    os.makedirs(os.path.join(card, RECORDS), exist_ok=True)
    with open(os.path.join(card, RECORDS, ident + ".toml"), "w") as f: f.write(record)
    print("preinstall: %s, %d files" % (ident, len(files)))

if len(sys.argv) < 3: sys.exit(__doc__)
for p in sys.argv[2:]: install(sys.argv[1], p)

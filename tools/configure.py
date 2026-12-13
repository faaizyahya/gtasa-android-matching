#!/usr/bin/env python3
"""Write the Makefile's per-unit rules (build/units.mk) from config/units.csv.

    python tools/configure.py [config/units.csv] [-o build/units.mk]

Every game object of the original link becomes build/obj/<its original path>
(ARM-Android-NVIDIA/OSWFinalRelease/General.o): compiled with tools/cc.sh when its source exists under src/
(src/Code/Core/General.cpp) into build/cc and given its piece's debug info by tools/graft.py, copied from its piece in
build/split/obj otherwise (only units with no code are left: the pieces tools/orig.py unpacks from orig/ have no code
or data). Each object depends on a mode file
(build/units/<object>.mode, "src", "thirdparty" or "piece") that's only rewritten when the mode changes, so adding or
removing a source rebuilds just that object.

Third-party libraries with source (docs/third-party.md) are built the same way from the upstream copies committed
under thirdparty/, with the library flags (tools/cc.sh --lib): config/thirdparty.csv maps a unit's source to its
file there. A row's `source` ending in "/" is a directory of the original tree and its `path` a directory under
thirdparty/: the unit RWMBR/SDK/tool/png/zlib113/adler32.c is thirdparty/zlib-1.1.3/adler32.c. File names are
matched ignoring case, as the original was built on Windows (libjpeg's JCAPISTD.C is jcapistd.c). Otherwise the row
names one file and `path` one file. `flags` are extra compile flags (include directories). These units are compiled
and grafted like src/ ones and checked by `make diff`, but they aren't decompiled and the progress report doesn't
count them (tools/report.py leaves the thirdparty area out).

Compiling (build/cc, `make compile`) needs only src/ and the NDK; grafting and linking need the pieces (orig/).
config/nonmatching.csv's rows are checked before they reach a recipe; --from-piece needs pieces with their code,
split from the original (make orig-data writes them into build/orig-split).

    python tools/configure.py --arch arm64 [config/units-arm64.csv] [-o build/arm64/units.mk]

The arm64 build (lib/arm64-v8a; docs/toolchain.md#arm64-flags, docs/source-layout.md#the-arm64-build): the same
src/ and thirdparty/ units compiled with tools/cc.sh --arch arm64 into build/arm64/cc (ARM64_CC_OBJS,
`make compile ARCH=arm64`; build/arm64/decompiled.txt lists them for tools/funcdiff.py --list), grafted onto the
arm64 pieces into build/arm64/obj and linked (`make ARCH=arm64`). A unit config/nonmatching-arm64.csv lists (whole,
with an empty function) is linked from its piece instead: its arm64 code doesn't match yet (tools/arm64link.py
finds them). config/nonmatching.csv is armv7's.
"""
import argparse
import csv
import os
import re
import sys

SRC = "src"
BUILD = "build"
THIRDPARTY = "thirdparty"
# extra compile flags by source path prefix. Third-party headers the game's own sources include: the upstream trees
# committed under thirdparty/ with the game's configuration (Code/jpeg/jpeg.cpp includes libjpeg's jpeglib.h;
# docs/third-party.md#vendored-copies). The OS wrapper's unity build compiles NVIDIA's Tegra helpers from
# thirdparty/nvidia-tegra (<nvidia-tegra/nv_math/nv_matrix.cpp>), which include each other through the original's
# include path OS_AND/BUILD/jnilibs: War Drum's headers there (src/) first, then the pack's own. It was a release
# build (no assert calls are left in the helpers): NDEBUG
FLAGS = {"Code/jpeg/": [f"-I{THIRDPARTY}/jpeg-6b"],
         "Code/Android/OSWrapperInt.cpp": [f"-I{SRC}/OSWrapper/OS_AND/BUILD/jnilibs", f"-I{THIRDPARTY}/nvidia-tegra",
                                           f"-I{THIRDPARTY}", "-DNDEBUG"]}


def esc(path):
    """A path in a make target or prerequisite (one original file name has a space: "WidgetButtonVCShoot .cpp")."""
    return path.replace(" ", "\\ ")


def write_if_changed(path, text):
    try:
        with open(path) as f:
            if f.read() == text:
                return
    except OSError:
        pass
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w") as f:
        f.write(text)


def thirdparty_sources(path):
    """[(source prefix or file, file or directory under thirdparty/, [flags])] from config/thirdparty.csv."""
    rows = []
    with open(path) as f:
        for r in csv.DictReader(f):
            if r["source"].endswith("/") != r["path"].endswith("/"):
                sys.exit(f"{path}: {r['source']}: a directory maps to a directory, a file to a file")
            rows.append((r["source"], f"{THIRDPARTY}/{r['path']}", r["flags"].split()))
    return rows


def thirdparty_source(rows, source):
    """(thirdparty/ file, extra flags) of a unit's source, or None: the file's name matched ignoring case."""
    for prefix, path, flags in rows:
        if prefix.endswith("/"):
            if not source.startswith(prefix):
                continue
            want = os.path.join(path, source[len(prefix):])
        elif source == prefix:
            want = path
        else:
            continue
        if os.path.isfile(want):
            return want, flags
        d, name = os.path.split(want)
        found = [f for f in (os.listdir(d) if os.path.isdir(d) else ()) if f.lower() == name.lower()]
        if len(found) == 1:
            return os.path.join(d, found[0]), flags
        return None
    return None


def main():
    global BUILD
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("units", nargs="?", default="config/units.csv")
    ap.add_argument("-o", "--out")
    ap.add_argument("--arch", choices=("armv7", "arm64"), default="armv7")
    ap.add_argument("--build-root", default=BUILD,
                    help="root directory for generated objects and unit rules (default: build)")
    args = ap.parse_args()
    BUILD = args.build_root
    if args.arch == "arm64":
        return arm64(args.units, args.out or f"{BUILD}/arm64/units.mk")
    args.out = args.out or f"{BUILD}/units.mk"

    with open(args.units) as f:
        units = [u for u in csv.DictReader(f) if u["area"] != "ndk"]
    # functions of decompiled units that don't match yet, taken from their pieces (tools/graft.py --from-piece)
    nonmatching = {}
    with open(os.path.join(os.path.dirname(args.units), "nonmatching.csv")) as f:
        for r in csv.DictReader(f):
            nonmatching.setdefault(r["object"], []).append(r["function"])
    thirdparty = thirdparty_sources(os.path.join(os.path.dirname(args.units), "thirdparty.csv"))
    known = {u["object"] for u in units}
    for obj, funcs in nonmatching.items():
        whole_unit = funcs == ["*"]
        bad = [] if whole_unit else [f for f in funcs if f == "*" or not re.fullmatch(r"[A-Za-z0-9_]+", f)]
        if obj not in known or bad:
            sys.exit(f"config/nonmatching.csv: {obj}: unknown object or bad function name {bad}")
    objs, rules, decompiled, ccobjs, vendored = [], [], [], [], []
    for u in units:
        obj = f"{BUILD}/obj/{u['object']}"
        mode_file = f"{BUILD}/units/{u['object']}.mode"
        objs.append(esc(obj))
        src = f"{SRC}/{u['source']}" if u["source"] and nonmatching.get(u["object"]) != ["*"] else None
        opts = (["--lib"] if u["area"] == "thirdparty" else []) + ([f"--{u['language']}"] if u["language"] else [])
        incs = "".join(f" {f}" for prefix, flags in FLAGS.items() if u["source"].startswith(prefix) for f in flags)
        # an upstream source under thirdparty/ (config/thirdparty.csv), only for third-party units
        lib = thirdparty_source(thirdparty, u["source"]) if u["area"] == "thirdparty" and u["source"] else None
        if lib and src and os.path.isfile(src):
            sys.exit(f"{u['source']}: both {src} and {lib[0]}; third-party units build from thirdparty/")
        if lib:
            # upstream's warnings aren't ours to fix: -w (it changes no code)
            vendored.append(u["object"])
            decompiled.append(esc(obj))
            write_if_changed(mode_file, "thirdparty\n")
            compiled = f"{BUILD}/cc/{u['object']}"
            ccobjs.append(esc(compiled))
            extra = "".join(f" {f}" for f in lib[1])
            rules.append(f"{esc(compiled)}: {esc(lib[0])} {esc(mode_file)} tools/cc.sh config/thirdparty.csv\n"
                         f"\ttools/cc.sh {' '.join(opts)} '$<' '$@'{extra} -w -MMD -MP -MF '$@.d' -MQ '$@'\n")
            rules.append(f"{esc(obj)}: {esc(compiled)} tools/graft.py config/nonmatching.csv $(SPLIT_STAMP)\n"
                         f"\t$(PY) tools/graft.py '$<' '$(SPLIT)/obj/{u['object']}' '$@'\n")
        elif src and os.path.isfile(src):
            decompiled.append(esc(obj))
            write_if_changed(mode_file, "src\n")
            compiled = f"{BUILD}/cc/{u['object']}"
            ccobjs.append(esc(compiled))
            taken = "".join(f" --from-piece {f}" for f in nonmatching.get(u["object"], ()))
            rules.append(f"{esc(compiled)}: {esc(src)} {esc(mode_file)} tools/cc.sh\n"
                         f"\ttools/cc.sh {' '.join(opts)} '$<' '$@' -I{SRC}{incs} -MMD -MP -MF '$@.d' -MQ '$@'\n")
            rules.append(f"{esc(obj)}: {esc(compiled)} tools/graft.py config/nonmatching.csv $(SPLIT_STAMP)\n"
                         f"\t$(PY) tools/graft.py '$<' '$(SPLIT)/obj/{u['object']}' '$@'{taken}\n")
        else:
            write_if_changed(mode_file, "piece\n")
            rules.append(f"{esc(obj)}: $(SPLIT_STAMP) {esc(mode_file)}\n\t@mkdir -p '$(@D)'\n"
                         f"\tcp '$(SPLIT)/obj/{u['object']}' '$@'\n")
    late = f"{BUILD}/obj/late_commons.o"
    rules.append(f"{late}: $(SPLIT_STAMP)\n\t@mkdir -p $(@D)\n\tcp $(SPLIT)/obj/late_commons.o $@\n")
    text = ["# Written by tools/configure.py from config/units.csv; don't edit.\n",
            "OBJS := \\\n" + "".join(f"  {o} \\\n" for o in objs + [late]) + "\n",
            "DECOMPILED := \\\n" + "".join(f"  {o} \\\n" for o in decompiled) + "\n",
            "CC_OBJS := \\\n" + "".join(f"  {o} \\\n" for o in ccobjs) + "\n",
            *rules]
    write_if_changed(args.out, "\n".join(text))
    # the compiled objects (decompiled and third-party), for tools/funcdiff.py --list when the library doesn't match
    built = set(vendored) | {u["object"] for u in units if u["source"] and u["object"] not in vendored
                             and os.path.isfile(f"{SRC}/{u['source']}")}
    write_if_changed(os.path.join(os.path.dirname(args.out), "decompiled.txt"),
                     "".join(f"{BUILD}/cc/{u['object']}\t{' '.join(nonmatching.get(u['object'], ()))}\n"
                             for u in units if u["object"] in built))
    print(f"{args.out}: {len(objs)} units, {len(decompiled) - len(vendored)} from {SRC}/, {len(vendored)} from"
          f" {THIRDPARTY}/")


def nonmatching_arm64(path, known, standalone=False):
    """{object: [functions]} from config/nonmatching-arm64.csv; an empty function means the whole unit."""
    out = {}
    if standalone or not os.path.isfile(path):
        return out
    with open(path) as f:
        for r in csv.DictReader(f):
            if r["object"] not in known or (r["function"] and not re.fullmatch(r"[A-Za-z0-9_]+", r["function"])):
                sys.exit(f"{path}: {r['object']}: unknown object or bad function name {r['function']!r}")
            out.setdefault(r["object"], []).append(r["function"])
    return out


def arm64(units_csv, out):
    """The arm64 build's rules (lib/arm64-v8a, docs/source-layout.md#the-arm64-build): every unit with a source under
    src/ or thirdparty/ compiled into build/arm64/cc (ARM64_CC_OBJS), and every object of the original link in
    build/arm64/obj (ARM64_OBJS): grafted onto its piece (build/arm64/split/obj, tools/split64.py) when it compiles
    and config/nonmatching-arm64.csv doesn't send it back to its piece, copied from its piece otherwise.
    build/arm64/decompiled.txt lists the compiled objects (tools/funcdiff.py --list) and build/arm64/linked.txt the
    ones linked from source (tools/report.py --linked)."""
    if os.path.basename(units_csv) == "units.csv" and os.path.isfile(units_csv.replace("units.csv", "units-arm64.csv")):
        units_csv = units_csv.replace("units.csv", "units-arm64.csv")
    with open(units_csv) as f:
        units = [u for u in csv.DictReader(f) if u["area"] != "ndk"]
    config = os.path.dirname(units_csv)
    thirdparty = thirdparty_sources(os.path.join(config, "thirdparty.csv"))
    pieces = nonmatching_arm64(os.path.join(config, "nonmatching-arm64.csv"), {u["object"] for u in units},
                               standalone=os.environ.get("GTASA_BUILD_PROFILE") == "standalone")
    cc, objdir, modes = f"{BUILD}/arm64/cc", f"{BUILD}/arm64/obj", f"{BUILD}/arm64/units"
    rules, ccobjs, objs, listed, linked = [], [], [], [], []
    for u in units:
        opts = ["--arch arm64"] + (["--lib"] if u["area"] == "thirdparty" else []) + \
            ([f"--{u['language']}"] if u["language"] else [])
        incs = "".join(f" {f}" for prefix, flags in FLAGS.items() if u["source"].startswith(prefix) for f in flags)
        src = f"{SRC}/{u['source']}" if u["source"] else None
        lib = thirdparty_source(thirdparty, u["source"]) if u["area"] == "thirdparty" and u["source"] else None
        compiled = f"{cc}/{u['object']}"
        obj = f"{objdir}/{u['object']}"
        mode_file = f"{modes}/{u['object']}.mode"
        objs.append(esc(obj))
        if lib:
            extra = "".join(f" {f}" for f in lib[1])
            rules.append(f"{esc(compiled)}: {esc(lib[0])} tools/cc.sh config/thirdparty.csv\n"
                         f"\ttools/cc.sh {' '.join(opts)} '$<' '$@'{extra} -w -MMD -MP -MF '$@.d' -MQ '$@'\n")
        elif src and os.path.isfile(src):
            rules.append(f"{esc(compiled)}: {esc(src)} tools/cc.sh\n"
                         f"\ttools/cc.sh {' '.join(opts)} '$<' '$@' -I{SRC}{incs} -MMD -MP -MF '$@.d' -MQ '$@'\n")
        else:
            compiled = None
        if compiled:
            ccobjs.append(esc(compiled))
            listed.append(compiled)
        if compiled and "" not in pieces.get(u["object"], ()):
            if pieces.get(u["object"]):
                sys.exit(f"config/nonmatching-arm64.csv: {u['object']}: taking functions from the piece isn't "
                         f"supported for arm64 yet")
            write_if_changed(mode_file, "src\n")
            linked.append(u["object"])
            rules.append(f"{esc(obj)}: {esc(compiled)} tools/graft.py config/nonmatching-arm64.csv "
                         f"$(SPLIT64_STAMP) {esc(mode_file)}\n"
                         f"\t$(PY) tools/graft.py '$<' '$(SPLIT64)/obj/{u['object']}' '$@'\n")
        else:
            write_if_changed(mode_file, "piece\n")
            rules.append(f"{esc(obj)}: $(SPLIT64_STAMP) {esc(mode_file)}\n\t@mkdir -p '$(@D)'\n"
                         f"\tcp '$(SPLIT64)/obj/{u['object']}' '$@'\n")
    late = f"{objdir}/late_commons.o"
    rules.append(f"{late}: $(SPLIT64_STAMP)\n\t@mkdir -p $(@D)\n\tcp $(SPLIT64)/obj/late_commons.o $@\n")
    text = [f"# Written by tools/configure.py --arch arm64 from {units_csv}; don't edit.\n",
            "ARM64_CC_OBJS := \\\n" + "".join(f"  {o} \\\n" for o in ccobjs) + "\n",
            "ARM64_OBJS := \\\n" + "".join(f"  {o} \\\n" for o in objs + [late]) + "\n", *rules]
    write_if_changed(out, "\n".join(text))
    write_if_changed(os.path.join(os.path.dirname(out), "decompiled.txt"), "".join(f"{c}\n" for c in listed))
    write_if_changed(os.path.join(os.path.dirname(out), "linked.txt"), "".join(f"{o}\n" for o in linked))
    print(f"{out}: {len(ccobjs)} units to compile for arm64, {len(linked)} linked from source")


if __name__ == "__main__":
    main()

#!/usr/bin/env python3
"""The original's data the build needs, committed under orig/ so that `make` needs no game files (no APK, no lib/).

    python tools/orig.py unpack --arch armv7|arm64 [-o build/split]   # what `make` runs
    python tools/orig.py check --arch armv7|arm64 LIBRARY              # the hash check `make` ends with
    python tools/orig.py pack --arch armv7|arm64 SPLIT                 # maintainer: rewrite orig/<arch>/ (needs lib/)

The build links every unit from its compiled source, grafted with its piece's debug info and symbols
(tools/graft.py), and a few objects with no code at all from their pieces (docs/source-layout.md#the-build). So
what it needs from the original is the pieces without their code and data: their DWARF slices, .debug_str parts,
symbol tables, section headers and section groups. `pack` takes the pieces tools/split.py (or tools/split64.py)
wrote from the original into SPLIT/obj and writes them, stripped, into orig/<arch>/pieces.tar.zst (zstd -19):

- every section's header stays (name, type, flags, size, alignment, links), so section indices, counts and groups
  are the pieces' (graft64 pads to the piece's count);
- the contents of the debug sections, .comment, .ARM.attributes (both from a probe tools/cc.sh compiled, not the
  original's), the symbol and string tables and the group sections stay;
- every other section with contents (code, data, unwind tables) becomes SHT_NOBITS of the same size, and the
  relocation sections become empty: nothing of the original's code or data bytes is committed;
- armv7's graft keeps a compiled string section nothing references when the piece has it byte for byte (a string
  the backend turned into immediate stores): `<piece>.strings` lists those sections' names and SHA-256s instead;
- objects.txt is the pieces in link order, and late_commons.o (DisabledEffects's common) is included as it is.

The pieces linked as they are (units with no code: no source under src/) must be unchanged by the stripping:
`pack` checks that they have no contents to strip, and so does the build, which links them.

The libraries the original was linked against (armv7: libSCAnd.so, libImmEmulatorJ.so, libOpenAL32.so; arm64:
libSCAnd.so, libOpenAL64.so) are stubs: orig/<arch>/<library>.txt is the library as text (ELF header fields,
DT_NEEDED and DT_SONAME, its section headers, version references, .ARM.attributes and every .dynsym entry in order:
name, value, size, type, binding, visibility, section and version), and `unpack` writes a shared object from it
with the same dynamic symbols, versions and sections, but no contents (code and data sections are SHT_NOBITS).
libOpenAL32.so's .bss alignment is the lowered one tools/split.py's PATCHED_LIBS gives the link.

orig/originals.txt has each original's SHA-256 and size; `check` compares a built library with them. `unpack` also
writes SPLIT/link.sh, the original's link (tools/split.py's and tools/split64.py's), against the stubs.
"""
import argparse
import hashlib
import io
import os
import struct
import subprocess
import sys
import tarfile

TOOLS = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(TOOLS)
ORIG = os.path.join(ROOT, "orig")
sys.path.insert(0, TOOLS)

ARCHES = {
    "armv7": {"lib": "lib/armeabi-v7a", "split": "build/split", "stubs": ["libSCAnd.so", "libImmEmulatorJ.so",
                                                                          "libOpenAL32.so"]},
    "arm64": {"lib": "lib/arm64-v8a", "split": "build/arm64/split", "stubs": ["libSCAnd.so", "libOpenAL64.so"]},
}

SHT_NULL, SHT_PROGBITS, SHT_SYMTAB, SHT_STRTAB, SHT_RELA, SHT_HASH, SHT_DYNAMIC = 0, 1, 2, 3, 4, 5, 6
SHT_NOBITS, SHT_REL, SHT_DYNSYM, SHT_GROUP = 8, 9, 11, 17
SHT_ARM_ATTRIBUTES = 0x70000003
SHT_GNU_VERSYM, SHT_GNU_VERNEED, SHT_GNU_VERDEF = 0x6FFFFFFF, 0x6FFFFFFE, 0x6FFFFFFD
SHF_ALLOC, SHF_MERGE, SHF_STRINGS = 0x2, 0x10, 0x20
KEPT_TYPES = (SHT_NULL, SHT_SYMTAB, SHT_STRTAB, SHT_GROUP, SHT_NOBITS)
KEPT_NAMES = (".comment", ".ARM.attributes")


def sha256(data):
    return hashlib.sha256(data).hexdigest()


# -- ELF objects: reading and rewriting section headers -------------------------------------------------------------

class Elf:
    """Just enough of an ELF file (32 or 64-bit, little-endian) to rewrite its sections."""

    def __init__(self, data):
        if data[:4] != b"\x7fELF" or data[5] != 1:
            raise ValueError("not a little-endian ELF file")
        self.data = data
        self.is64 = data[4] == 2
        if self.is64:
            self.shoff, = struct.unpack_from("<Q", data, 0x28)
            self.shentsize, self.shnum, self.shstrndx = struct.unpack_from("<HHH", data, 0x3A)
            self.fmt = "<IIQQQQIIQQ"
        else:
            self.shoff, = struct.unpack_from("<I", data, 0x20)
            self.shentsize, self.shnum, self.shstrndx = struct.unpack_from("<HHH", data, 0x2E)
            self.fmt = "<IIIIIIIIII"
        # [name, type, flags, addr, offset, size, link, info, align, entsize]
        self.shdrs = [list(struct.unpack_from(self.fmt, data, self.shoff + i * self.shentsize))
                      for i in range(self.shnum)]
        strtab = self.shdrs[self.shstrndx]
        self.names = [self.cstr(strtab[4] + h[0]) for h in self.shdrs]

    def cstr(self, off):
        return self.data[off:self.data.index(b"\0", off)].decode()

    def contents(self, i):
        h = self.shdrs[i]
        return b"" if h[1] == SHT_NOBITS else self.data[h[4]:h[4] + h[5]]


def strip_object(data):
    """(stripped object, [(name, sha256)] of the string sections stripped, whether anything was stripped)."""
    elf = Elf(data)
    header = bytearray(data[:0x40 if elf.is64 else 0x34])
    out = bytearray(header)
    shdrs, strings, stripped = [], [], False
    for i, (h, name) in enumerate(zip(elf.shdrs, elf.names)):
        h = list(h)
        body = elf.contents(i)
        if i and h[1] not in KEPT_TYPES and not name.startswith(".debug") and name not in KEPT_NAMES and h[5]:
            stripped = True
            if h[1] in (SHT_REL, SHT_RELA):
                h[5], body = 0, b""
            else:
                if h[2] & SHF_ALLOC and h[2] & SHF_MERGE and h[2] & SHF_STRINGS:
                    strings.append((name, sha256(body)))
                h[1], body = SHT_NOBITS, b""
        if body:
            align = max(h[8], 1)
            out += b"\0" * (-len(out) % align)
            h[4] = len(out)
            out += body
        else:
            h[4] = len(out)
        shdrs.append(h)
    out += b"\0" * (-len(out) % 8)
    shoff = len(out)
    for h in shdrs:
        out += struct.pack(elf.fmt, *h)
    if elf.is64:
        struct.pack_into("<Q", out, 0x28, shoff)
    else:
        struct.pack_into("<I", out, 0x20, shoff)
    return bytes(out), strings, stripped


def piece_strings(path):
    """{(section name, sha256)} a stripped piece's string sections had (its .strings file), or an empty set."""
    try:
        with open(path + ".strings") as f:
            return {tuple(line.split("\t")) for line in f.read().splitlines() if line}
    except OSError:
        return set()


# -- the stub libraries ---------------------------------------------------------------------------------------------

DT_NULL, DT_NEEDED, DT_HASH, DT_STRTAB, DT_SYMTAB, DT_STRSZ, DT_SYMENT, DT_SONAME = 0, 1, 4, 5, 6, 10, 11, 14
DT_RPATH, DT_BIND_NOW, DT_RUNPATH, DT_FLAGS, DT_FLAGS_1 = 15, 24, 29, 30, 0x6FFFFFFB
DT_VERSYM, DT_VERNEED, DT_VERNEEDNUM = 0x6FFFFFF0, 0x6FFFFFFE, 0x6FFFFFFF
STRING_TAGS = {DT_NEEDED: "needed", DT_SONAME: "soname", DT_RPATH: "rpath", DT_RUNPATH: "runpath"}
VALUE_TAGS = {DT_BIND_NOW: "bind_now", DT_FLAGS: "flags", DT_FLAGS_1: "flags_1"}
# sections the stub writes with contents of its own; every other section is SHT_NOBITS
GENERATED = (SHT_DYNSYM, SHT_HASH, SHT_GNU_VERSYM, SHT_GNU_VERNEED, SHT_DYNAMIC)


def stub_dump(path, aligns=None):
    """A shared library as the text stub_write builds a stub from (see the module docstring)."""
    with open(path, "rb") as f:
        elf = Elf(f.read())
    d = elf.data
    e_machine, = struct.unpack_from("<H", d, 18)
    e_flags, = struct.unpack_from("<I", d, 0x30 if elf.is64 else 0x24)
    lines = [f"# {os.path.basename(path)} as tools/orig.py's stub: no code or data, only what the link reads",
             f"elf {64 if elf.is64 else 32} {d[7]} {e_machine} {e_flags:#x}"]
    by_type = {}
    for i, h in enumerate(elf.shdrs):
        by_type.setdefault(h[1], i)
    dynsym, dynamic = by_type[SHT_DYNSYM], by_type[SHT_DYNAMIC]
    if SHT_GNU_VERDEF in by_type:
        raise ValueError(f"{path}: version definitions aren't supported")
    dynstr = elf.shdrs[dynsym][6]

    def dstr(off):
        return elf.cstr(elf.shdrs[dynstr][4] + off)
    entfmt = "<qQ" if elf.is64 else "<iI"
    body = elf.contents(dynamic)
    for tag, val in struct.iter_unpack(entfmt, body):
        if tag == DT_NULL:
            break
        if tag in STRING_TAGS:
            lines.append(f"{STRING_TAGS[tag]} {dstr(val)}")
        elif tag in VALUE_TAGS:
            lines.append(f"{VALUE_TAGS[tag]} {val:#x}")
    for i, (h, name) in enumerate(zip(elf.shdrs, elf.names)):
        if not i:
            continue
        align = (aligns or {}).get(name, h[8])
        lines.append(f"section {name} {h[1]:#x} {h[2]:#x} {h[3]:#x} {h[5]:#x} {align} {h[9]} {h[6]} {h[7]}")
        if h[1] == SHT_ARM_ATTRIBUTES:
            lines.append(f"contents {elf.contents(i).hex()}")
    if SHT_GNU_VERNEED in by_type:
        body = elf.contents(by_type[SHT_GNU_VERNEED])
        pos = 0
        while True:
            vn_version, vn_cnt, vn_file, vn_aux, vn_next = struct.unpack_from("<HHIII", body, pos)
            aux = pos + vn_aux
            for _ in range(vn_cnt):
                vna_hash, vna_flags, vna_other, vna_name, vna_next = struct.unpack_from("<IHHII", body, aux)
                lines.append(f"verneed {dstr(vn_file)} {dstr(vna_name)} {vna_hash:#x} {vna_flags} {vna_other}")
                aux += vna_next
            if not vn_next:
                break
            pos += vn_next
    versym = elf.contents(by_type[SHT_GNU_VERSYM]) if SHT_GNU_VERSYM in by_type else None
    h = elf.shdrs[dynsym]
    body = elf.contents(dynsym)
    lines.append(f"dynsym {h[7]}")
    symfmt = "<IBBHQQ" if elf.is64 else "<IIIBBH"
    for k, ent in enumerate(struct.iter_unpack(symfmt, body)):
        if elf.is64:
            name, info, other, shndx, value, size = ent
        else:
            name, value, size, info, other, shndx = ent
        ver = struct.unpack_from("<H", versym, 2 * k)[0] if versym is not None else 0
        lines.append(f"sym {value:#x} {size} {info:#x} {other} {shndx} {ver} {dstr(name)}")
    return "\n".join(lines) + "\n"


def elf_hash(name):
    h = 0
    for c in name.encode():
        h = (h << 4) + c
        g = h & 0xF0000000
        if g:
            h ^= g >> 24
        h &= ~g & 0xFFFFFFFF
    return h


def stub_write(text, path):
    """Write the shared object a stub_dump text describes."""
    sections, syms, verneed, tags, first_global = [], [], [], [], 0
    for line in text.splitlines():
        if not line or line.startswith("#"):
            continue
        word, _, rest = line.partition(" ")
        if word == "elf":
            cls, osabi, machine, flags = rest.split()
            is64, osabi, machine, e_flags = cls == "64", int(osabi), int(machine), int(flags, 16)
        elif word in STRING_TAGS.values() or word in VALUE_TAGS.values():
            tags.append((word, rest))
        elif word == "section":
            name, typ, flags, addr, size, align, entsize, link, info = rest.split()
            sections.append({"name": name, "type": int(typ, 16), "flags": int(flags, 16), "addr": int(addr, 16),
                             "size": int(size, 16), "align": int(align), "entsize": int(entsize),
                             "link": int(link), "info": int(info), "body": None})
        elif word == "contents":
            sections[-1]["body"] = bytes.fromhex(rest)
        elif word == "verneed":
            verneed.append(rest.split())
        elif word == "dynsym":
            first_global = int(rest)
        elif word == "sym":
            value, size, info, other, shndx, ver, name = rest.split(" ", 6)
            syms.append((name, int(value, 16), int(size), int(info, 16), int(other), int(shndx), int(ver)))
    index = {s["type"]: i + 1 for i, s in reversed(list(enumerate(sections)))}

    # .dynstr: the names the dynamic section, the version references and the symbols use
    strtab, offsets = bytearray(b"\0"), {"": 0}

    def string(s):
        if s not in offsets:
            offsets[s] = len(strtab)
            strtab.extend(s.encode() + b"\0")
        return offsets[s]
    for word, val in tags:
        if word in STRING_TAGS.values():
            string(val)
    for vn_file, name, *_ in verneed:
        string(vn_file)
        string(name)
    for s in syms:
        string(s[0])
    # .dynsym
    symfmt = "<IBBHQQ" if is64 else "<IIIBBH"
    dynsym = bytearray()
    for name, value, size, info, other, shndx, _ in syms:
        if is64:
            dynsym += struct.pack(symfmt, offsets[name], info, other, shndx, value, size)
        else:
            dynsym += struct.pack(symfmt, offsets[name], value, size, info, other, shndx)
    # .hash (SysV)
    nbucket = max(1, len(syms) // 2 | 1)
    buckets, chains = [0] * nbucket, [0] * len(syms)
    for k in range(len(syms) - 1, 0, -1):
        b = elf_hash(syms[k][0]) % nbucket
        chains[k], buckets[b] = buckets[b], k
    hash_body = struct.pack(f"<II{nbucket}I{len(syms)}I", nbucket, len(syms), *buckets, *chains)
    versym = struct.pack(f"<{len(syms)}H", *(s[6] for s in syms))
    # .gnu.version_r: one Verneed per file, in order, with its Vernaux entries
    files = []
    for vn_file, name, vhash, vflags, other in verneed:
        if not files or files[-1][0] != vn_file:
            files.append((vn_file, []))
        files[-1][1].append((name, int(vhash, 16), int(vflags), int(other)))
    vn = bytearray()
    for k, (vn_file, auxes) in enumerate(files):
        size = 16 + 16 * len(auxes)
        vn += struct.pack("<HHIII", 1, len(auxes), offsets[vn_file], 16, size if k + 1 < len(files) else 0)
        for j, (name, vhash, vflags, other) in enumerate(auxes):
            vn += struct.pack("<IHHII", vhash, vflags, other, offsets[name], 16 if j + 1 < len(auxes) else 0)

    shstr, shnames = bytearray(b"\0"), {}
    for s in sections:
        if s["name"] not in shnames:
            shnames[s["name"]] = len(shstr)
            shstr.extend(s["name"].encode() + b"\0")
    ehsize, phentsize = (0x40, 56) if is64 else (0x34, 32)
    out = bytearray(ehsize + 2 * phentsize)

    def place(body, align):
        out.extend(b"\0" * (-len(out) % max(align, 1)))
        at = len(out)
        out.extend(body)
        return at
    # the generated sections at addresses equal to their file offsets, below every original section's
    generated = {SHT_STRTAB: strtab, SHT_DYNSYM: dynsym, SHT_HASH: hash_body, SHT_GNU_VERSYM: versym,
                 SHT_GNU_VERNEED: vn}
    dynstr_index = sections[index[SHT_DYNSYM] - 1]["link"]
    where = {}
    for i, s in enumerate(sections, 1):
        if s["type"] in generated and (s["type"] != SHT_STRTAB or i == dynstr_index):
            where[i] = place(generated[s["type"]], s["align"])
    dyn_entries = []
    for word, val in tags:
        tag = {v: k for k, v in {**STRING_TAGS, **VALUE_TAGS}.items()}[word]
        dyn_entries.append((tag, offsets[val] if tag in STRING_TAGS else int(val, 16)))
    dyn_entries += [(DT_HASH, where[index[SHT_HASH]]), (DT_STRTAB, where[dynstr_index]),
                    (DT_SYMTAB, where[index[SHT_DYNSYM]]), (DT_STRSZ, len(strtab)),
                    (DT_SYMENT, 24 if is64 else 16)]
    if SHT_GNU_VERSYM in index:
        dyn_entries.append((DT_VERSYM, where[index[SHT_GNU_VERSYM]]))
    if SHT_GNU_VERNEED in index:
        dyn_entries += [(DT_VERNEED, where[index[SHT_GNU_VERNEED]]), (DT_VERNEEDNUM, len(files))]
    dyn_entries.append((DT_NULL, 0))
    dynamic = b"".join(struct.pack("<qQ" if is64 else "<iI", t, v) for t, v in dyn_entries)
    where[index[SHT_DYNAMIC]] = place(dynamic, 8)
    attrs = {i: place(s["body"], 1) for i, s in enumerate(sections, 1) if s["body"] is not None}
    where.update(attrs)
    shstr_at = place(bytes(shstr), 1)
    shoff = place(b"", 8)
    fmt = "<IIQQQQIIQQ" if is64 else "<IIIIIIIIII"
    hdrs = [struct.pack(fmt, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0)]
    shstrndx = None
    for i, s in enumerate(sections, 1):
        typ, addr, size, off = s["type"], s["addr"], s["size"], 0
        if i in where:
            off = where[i]
            size = len(s["body"]) if s["body"] is not None else {
                SHT_DYNSYM: len(dynsym), SHT_HASH: len(hash_body), SHT_GNU_VERSYM: len(versym),
                SHT_GNU_VERNEED: len(vn), SHT_DYNAMIC: len(dynamic), SHT_STRTAB: len(strtab)}[typ]
            addr = off if s["flags"] & SHF_ALLOC else 0
        elif s["name"] == ".shstrtab":
            off, size = shstr_at, len(shstr)
        else:
            # no contents. An allocated section keeps its type and size: ld takes a library's data symbol in a
            # section that isn't loaded (SHT_NOBITS) for a common, which a game common then overrides
            # (_bfd_elf_merge_symbol's newdyncommon), and the original imports libOpenAL's RTPrioLevel. Its header
            # points at the end of the file: ld never reads a library's code or data. The others (the original's
            # own symbol table, debug info) are left empty
            off = shoff
            if not s["flags"] & SHF_ALLOC:
                typ, size = SHT_NOBITS, 0
        info = s["info"]
        if typ == SHT_DYNSYM:
            info = first_global
        elif typ == SHT_GNU_VERNEED:
            info = len(files)
        if s["name"] == ".shstrtab":
            shstrndx = i
        hdrs.append(struct.pack(fmt, shnames[s["name"]], typ, s["flags"], addr, off, size, s["link"], info,
                                s["align"], s["entsize"]))
    out.extend(b"".join(hdrs))
    # ELF header and two program headers: one load segment over the file, the dynamic segment
    ident = b"\x7fELF" + bytes([2 if is64 else 1, 1, 1, osabi]) + b"\0" * 8
    dyn_at = where[index[SHT_DYNAMIC]]
    if is64:
        struct.pack_into("<16sHHIQQQIHHHHHH", out, 0, ident, 3, machine, 1, 0, ehsize, shoff, e_flags, ehsize,
                         phentsize, 2, 64, len(hdrs), shstrndx)
        struct.pack_into("<IIQQQQQQ", out, ehsize, 1, 5, 0, 0, 0, len(out), len(out), 0x10000)
        struct.pack_into("<IIQQQQQQ", out, ehsize + phentsize, 2, 6, dyn_at, dyn_at, dyn_at, len(dynamic),
                         len(dynamic), 8)
    else:
        struct.pack_into("<16sHHIIIIIHHHHHH", out, 0, ident, 3, machine, 1, 0, ehsize, shoff, e_flags, ehsize,
                         phentsize, 2, 40, len(hdrs), shstrndx)
        struct.pack_into("<IIIIIIII", out, ehsize, 1, 0, 0, 0, len(out), len(out), 5, 0x10000)
        struct.pack_into("<IIIIIIII", out, ehsize + phentsize, 2, dyn_at, dyn_at, dyn_at, len(dynamic),
                         len(dynamic), 6, 4)
    with open(path, "wb") as f:
        f.write(out)


# -- orig/<arch>: pack, unpack, check -------------------------------------------------------------------------------

def tar_member(tar, name, data):
    info = tarfile.TarInfo(name)
    info.size, info.mtime, info.mode = len(data), 0, 0o644
    tar.addfile(info, io.BytesIO(data))


def linked_pieces(arch):
    """The objects linked from their pieces as they are: the units tools/configure.py gives no source."""
    import configure
    units_csv = os.path.join(ROOT, "config", "units-arm64.csv" if arch == "arm64" else "units.csv")
    import csv
    rows = configure.thirdparty_sources(os.path.join(ROOT, "config", "thirdparty.csv"))
    out = []
    with open(units_csv) as f:
        for u in csv.DictReader(f):
            if u["area"] == "ndk":
                continue
            src = os.path.join(ROOT, configure.SRC, u["source"]) if u["source"] else None
            lib = configure.thirdparty_source(rows, u["source"]) if u["area"] == "thirdparty" and u["source"] \
                else None
            if not lib and not (src and os.path.isfile(src)):
                out.append(u["object"])
    return out


def pack(arch, split):
    """orig/<arch>/pieces.tar.zst from SPLIT/obj (tools/split.py's pieces of the original), the stub texts from
    lib/, and the original's hash in orig/originals.txt."""
    cfg = ARCHES[arch]
    objdir = os.path.join(split, "obj")
    with open(os.path.join(split, "link.sh")) as f:
        script = f.read()
    # the objects in link order, as link.sh names them (relative to the object directory)
    import shlex
    objects = [w for w in shlex.split(script.strip().splitlines()[-1])
               if w.endswith((".o", ".obj")) and not w.startswith("/") and w != "late_commons.o"]
    keep = set(linked_pieces(arch)) | {"late_commons.o"}
    buf = io.BytesIO()
    total, kept = 0, 0
    with tarfile.open(fileobj=buf, mode="w", format=tarfile.GNU_FORMAT) as tar:
        tar_member(tar, "objects.txt", "".join(o + "\n" for o in objects).encode())
        for rel in objects + ["late_commons.o"]:
            with open(os.path.join(objdir, rel), "rb") as f:
                data = f.read()
            stripped, strings, changed = strip_object(data)
            if rel in keep and changed:
                sys.exit(f"{rel}: linked from its piece, but it has code or data")
            total += len(data)
            kept += len(stripped)
            tar_member(tar, "obj/" + rel, stripped)
            if strings and arch == "armv7":
                tar_member(tar, "obj/" + rel + ".strings", "".join(f"{n}\t{h}\n" for n, h in strings).encode())
    out_dir = os.path.join(ORIG, arch)
    os.makedirs(out_dir, exist_ok=True)
    tar_path = os.path.join(out_dir, "pieces.tar.zst")
    subprocess.run(["zstd", "-19", "-q", "-f", "-o", tar_path], input=buf.getvalue(), check=True)
    print(f"{tar_path}: {len(objects) + 1} objects, {total} bytes, {kept} stripped, "
          f"{os.path.getsize(tar_path)} compressed")
    from split import PATCHED_LIBS
    for name in cfg["stubs"]:
        text = stub_dump(os.path.join(ROOT, cfg["lib"], name), PATCHED_LIBS.get(name) if arch == "armv7" else None)
        with open(os.path.join(out_dir, name + ".txt"), "w") as f:
            f.write(text)
        print(f"{out_dir}/{name}.txt: {text.count(chr(10))} lines")
    binary = os.path.join(ROOT, cfg["lib"], "libGTASA.so")
    with open(binary, "rb") as f:
        data = f.read()
    rows = dict(read_originals())
    rows[arch] = (sha256(data), len(data), cfg["lib"] + "/libGTASA.so")
    with open(os.path.join(ORIG, "originals.txt"), "w") as f:
        f.write("# the originals' SHA-256 and size: tools/orig.py check (make's last step) compares the build's with "
                "them\n")
        for a in ARCHES:
            if a in rows:
                f.write(f"{a} {rows[a][0]} {rows[a][1]} {rows[a][2]}\n")


def read_originals():
    try:
        with open(os.path.join(ORIG, "originals.txt")) as f:
            for line in f:
                if line.strip() and not line.startswith("#"):
                    arch, digest, size, path = line.split()
                    yield arch, (digest, int(size), path)
    except OSError:
        return


def unpack(arch, split, standalone=False):
    """SPLIT/obj from orig/<arch>/pieces.tar.zst, SPLIT/libs from the stub texts, and SPLIT/link.sh."""
    if standalone and arch != "arm64":
        sys.exit("the standalone profile is currently supported only for arm64")
    cfg = ARCHES[arch]
    src = os.path.join(ORIG, arch)
    objdir = os.path.abspath(os.path.join(split, "obj"))
    libdir = os.path.abspath(os.path.join(split, "libs"))
    for d in (objdir, libdir):
        if os.path.isdir(d):
            subprocess.run(["rm", "-rf", d], check=True)
        os.makedirs(d)
    data = subprocess.run(["zstd", "-d", "-q", "-c", os.path.join(src, "pieces.tar.zst")], check=True,
                          capture_output=True).stdout
    objects = None
    with tarfile.open(fileobj=io.BytesIO(data)) as tar:
        for m in tar.getmembers():
            if not m.isfile() or m.name.startswith("/") or ".." in m.name.split("/"):
                sys.exit(f"{m.name}: not a plain file in the pieces' archive")
            body = tar.extractfile(m).read()
            if m.name == "objects.txt":
                objects = body.decode().splitlines()
                continue
            path = os.path.join(objdir, m.name[len("obj/"):])
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, "wb") as f:
                f.write(body)
    for name in cfg["stubs"]:
        with open(os.path.join(src, name + ".txt")) as f:
            stub_write(f.read(), os.path.join(libdir, name))
    out = os.path.abspath(os.path.join(split, "libGTASA.so"))
    if arch == "arm64":
        import split64
        split64.write_link_script(os.path.join(split, "link.sh"), objdir, out, objects, [libdir],
                                  writer="tools/orig.py", standalone=standalone)
    else:
        import split as split32
        split32.write_link_script(os.path.join(split, "link.sh"), objdir, out, objects, [libdir],
                                  writer="tools/orig.py")
    print(f"{split}: {len(objects)} pieces (debug info and symbols only) and {len(cfg['stubs'])} stub libraries "
          f"from {os.path.relpath(src, ROOT)}")


def check(arch, library):
    rows = dict(read_originals())
    if arch not in rows:
        sys.exit(f"orig/originals.txt has no {arch} row")
    digest, size, path = rows[arch]
    with open(library, "rb") as f:
        data = f.read()
    if len(data) == size and sha256(data) == digest:
        print(f"{library}: identical to the original")
        return 0
    print(f"{library}: differs from the original ({len(data)} bytes, sha256 {sha256(data)}; the original's is "
          f"{size} bytes, {digest})")
    return 1


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("action", choices=("pack", "unpack", "check", "stub-dump", "stub-write"))
    ap.add_argument("--arch", choices=tuple(ARCHES), default="armv7")
    ap.add_argument("--standalone", action="store_true",
                    help="arm64 only: omit Social Club and fail the link on unresolved imports")
    ap.add_argument("path", nargs="?", help="pack: the split directory; check: the library; stub-*: the input")
    ap.add_argument("-o", "--out", help="unpack: the split directory (build/split, build/arm64/split); "
                                        "stub-*: the output")
    args = ap.parse_args()
    if args.action == "pack":
        return pack(args.arch, args.path or os.path.join(ROOT, "build", "orig-split", args.arch))
    if args.action == "unpack":
        return unpack(args.arch, args.out or ARCHES[args.arch]["split"], standalone=args.standalone)
    if args.action == "check":
        return check(args.arch, args.path)
    if args.action == "stub-dump":
        text = stub_dump(args.path)
        if args.out:
            with open(args.out, "w") as f:
                f.write(text)
        else:
            sys.stdout.write(text)
        return 0
    with open(args.path) as f:
        stub_write(f.read(), args.out)
    return 0


if __name__ == "__main__":
    sys.exit(main())

#!/usr/bin/env python3
"""Split the arm64 libGTASA.so into one ELF64 object per original object, and relink them into the same file.

    split.py lib/arm64-v8a/libGTASA.so [-o build/arm64/split] [--link] [--compare]   (split.py hands it over)

The AArch64 counterpart of tools/split.py (docs/source-layout.md#the-arm64-relink). The arm64 original keeps more
than armv7's: every object's own FILE symbol (its source, as the compiler was given it) and LLVM's numbered mapping
symbols ($x.N, $d.N) at the start of every section it had contents in, debug sections included. So each object's
input sections, and its slice of every debug section, can be read off its local symbols (but a .data that starts with
a fill has its first mapping symbol further in: _unmarked_starts). The pieces hold:

- their bytes, split into the original's input sections ($x.N in .text; $d.N in the data sections; .bss from its
  variables, which don't all have a mapping symbol), with the instruction ld moved into a Cortex-A53 erratum 843419
  veneer put back (the relink's ld makes the veneers again: --fix-cortex-a53-843419); C's common symbols as commons;
- clang's mergeable constant pools (.rodata.cst4/8/16/32) and string literals (.rodata.str1.1 and .16) as mergeable
  sections again, in the object that really had them, so a unit built from source drops what an earlier object had
  and merges with what later ones use, as the original did (_constant_pools, _foreign_tails, _foreign_heads);
- .eh_frame: clang's CIE and the object's FDEs, with R_AARCH64_PREL32 to their functions (ld merges the CIEs, so
  the original has one, and builds .eh_frame_hdr);
- their slice of each debug section, and .debug_str's strings they use;
- the original's local symbols (FILE first) and the global symbols they define and mention;
- only the relocations the linker needs: calls through the PLT (R_AARCH64_CALL26/JUMP26), GOT loads
  (ADR_GOT_PAGE/LD64_GOT_LO12_NC) and pointers in data (ABS64: against the symbol, or against the piece's own
  section for what became R_AARCH64_RELATIVE);
- as many sections as the original object had (padded with empty ones): ld names the erratum veneers after the
  section numbers it gives every input section (plan_counts).

The model is cached in build/.cache (elfmodel64-*).
"""
import argparse
import bisect
import collections
import csv
import math
import os
import pickle
import re
import shlex
import struct
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import dwarflayout  # noqa: E402
import elf64  # noqa: E402
import elfwriter  # noqa: E402
import units as units_mod  # noqa: E402

NDK = os.environ.get("ANDROID_NDK_HOME", "")
TC = f"{NDK}/toolchains/aarch64-linux-android-4.9/prebuilt/linux-x86_64"
PLAT = f"{NDK}/platforms/android-24/arch-arm64/usr/lib"
LD = f"{TC}/bin/aarch64-linux-android-ld.bfd"
# DT_NEEDED's order (no library code is linked in: the arm64 original has no compile unit of the NDK's libraries)
LINK_LIBS = ["-lSCAnd", "-landroid", "-lc", "-lm", "-llog", "-lEGL", "-lGLESv2", "-lOpenSLES", "-lOpenAL64",
             "-lstdc++", "-ldl"]
LD_OPTIONS = ["--fix-cortex-a53-843419"]
# DisabledEffects is the only defined symbol with version index 0, as in armv7 (tools/split.py): a common that
# libOpenAL64.so also defines keeps version 0 (and takes the library's section alignment, 16) only when the library's
# definition is seen first, so it's defined in a common block of its own after the libraries; its object still
# mentions it
LATE_COMMONS = {"DisabledEffects"}

ALLOC = [".text", ".rodata", ".eh_frame", ".init_array", ".fini_array", ".data.rel.ro", ".data", ".bss"]
DEBUG = [".debug_info", ".debug_abbrev", ".debug_line", ".debug_loc", ".debug_ranges", ".debug_macinfo",
         ".debug_pubnames", ".debug_pubtypes"]
INPUT = {  # input section name -> (type, flags)
    ".text.startup": (elfwriter.SHT_PROGBITS, elfwriter.SHF_ALLOC | elfwriter.SHF_EXECINSTR),
    ".text": (elfwriter.SHT_PROGBITS, elfwriter.SHF_ALLOC | elfwriter.SHF_EXECINSTR),
    ".rodata": (elfwriter.SHT_PROGBITS, elfwriter.SHF_ALLOC),
    ".eh_frame": (elfwriter.SHT_PROGBITS, elfwriter.SHF_ALLOC),
    ".init_array": (elfwriter.SHT_INIT_ARRAY, elfwriter.SHF_ALLOC | elfwriter.SHF_WRITE),
    ".fini_array": (elfwriter.SHT_FINI_ARRAY, elfwriter.SHF_ALLOC | elfwriter.SHF_WRITE),
    ".data.rel.ro": (elfwriter.SHT_PROGBITS, elfwriter.SHF_ALLOC | elfwriter.SHF_WRITE),
    ".data": (elfwriter.SHT_PROGBITS, elfwriter.SHF_ALLOC | elfwriter.SHF_WRITE),
    ".bss": (elfwriter.SHT_NOBITS, elfwriter.SHF_ALLOC | elfwriter.SHF_WRITE),
}
GRP_COMDAT = 1
R = {"ABS64": 257, "PREL32": 261, "ADR_GOT_PAGE": 311, "LD64_GOT_LO12_NC": 312, "JUMP26": 282, "CALL26": 283,
     "RELATIVE": 1027, "GLOB_DAT": 1025, "JUMP_SLOT": 1026}
E_MACHINE_AARCH64 = 183


def align_of(addr, cap):
    a = 1
    while a < cap and addr % (a * 2) == 0:
        a *= 2
    return a


def lnds(points):
    """The longest subsequence of [(address, owner)] (sorted by address) whose owners don't decrease."""
    tails, tail_idx, prev = [], [], [None] * len(points)
    for i, (_, o) in enumerate(points):
        k = bisect.bisect_right(tails, o)
        if k == len(tails):
            tails.append(o)
            tail_idx.append(i)
        else:
            tails[k] = o
            tail_idx[k] = i
        prev[i] = tail_idx[k - 1] if k else None
    out, i = [], tail_idx[-1] if tail_idx else None
    while i is not None:
        out.append(points[i])
        i = prev[i]
    return out[::-1]


class InSec:
    """One input section of a piece: [start, end) of an output section."""
    __slots__ = ("out", "name", "start", "end", "owner", "signature", "align", "entsize")

    def __init__(self, out, name, start, end, owner):
        self.out, self.name, self.start, self.end, self.owner = out, name, start, end, owner
        self.signature = None  # COMDAT group signature
        self.align = 1
        self.entsize = 0  # a mergeable constant section (clang's .rodata.cstN): its entries' size

    def __repr__(self):
        return f"<{self.name} {self.start:#x}-{self.end:#x} {self.owner}>"


class Model:
    """What the split needs from the arm64 original, cached."""

    def __init__(self, binary, units_csv):
        self.binary = binary
        f = elf64.ElfFile(binary)
        self.f = f
        with open(units_csv) as fh:
            self.units = [u for u in csv.DictReader(fh)]
        self.problems = []
        self.secname = {s.index: s.name for s in f.sections}
        self.mentions = collections.defaultdict(set)
        self.out_align = {s.name: s.align for s in f.sections}
        self._objects()
        self._veneers()
        self._input_sections()
        self._globals()
        self._relocs()
        self._constant_pools()
        self._eh_frame()
        self._debug()
        del self.f  # not pickled: reopened on load

    # -- objects -----------------------------------------------------------------------------------------------------

    def _objects(self):
        """FILE groups -> unit order (by source); each object's local symbols in order."""
        f = self.f
        by_src = {u["source"]: int(u["order"]) for u in self.units if u["source"]}
        files = [s for s in f.symtab if s.type == 4]
        self.group_order = {}
        for k, s in enumerate(files):
            if s.name == "crtbegin_so.c":
                self.group_order[k] = "crtbegin"
                continue
            if s.name == "":
                self.group_order[k] = "linker"
                continue
            src = units_mod.tree_path(s.name)
            if src not in by_src:
                self.problems.append(f"FILE {s.name!r}: no unit for {src}")
                continue
            self.group_order[k] = by_src[src]
        self.locals = collections.defaultdict(list)  # order -> [Symbol] (FILE first)
        for s in f.symtab:
            if s.obj is not None and s.bind == 0:
                self.locals[self.group_order.get(s.obj)].append(s)
        self.orders = sorted(o for o in self.group_order.values() if isinstance(o, int))
        self.unit = {int(u["order"]): u for u in self.units}
        # mapping symbols per output section: [(address, order, name)]
        self.marks = collections.defaultdict(list)
        for o, syms in self.locals.items():
            for s in syms:
                if s.type == 0 and s.name.startswith("$") and s.shndx < 0xFF00:
                    self.marks[self.secname[s.shndx]].append((s.value, o, s.name))
        for v in self.marks.values():
            v.sort(key=lambda x: (x[0], str(x[1])))

    def _veneers(self):
        """ld's erratum 843419 stub sections in .text: [(start, end)], and the instructions it moved into them:
        {address in the code: original instruction}."""
        f = self.f
        text = f.sec[".text"]
        lsyms = self.locals.get("linker", [])
        stubs = sorted(s.value for s in lsyms if s.name == "$x" and s.shndx == text.index)
        veneers = sorted((s.value, s.name) for s in lsyms if s.type == 2 and s.name.startswith("e843419@"))
        self.stub_ranges = []
        self.restored = {}
        self.veneer_names = []
        starts = sorted({a for a in stubs} - {a for a, _ in veneers})
        for a in starts:
            w = f.u32(a)
            if w >> 26 != 0x05:
                self.problems.append(f"stub section at {a:#x} doesn't start with a branch")
                continue
            self.stub_ranges.append((a, a + ((w & 0x3FFFFFF) << 2)))
        for v, name in veneers:
            insn, back = f.u32(v), f.u32(v + 4)
            off = back & 0x3FFFFFF
            if off & 0x2000000:
                off -= 1 << 26
            site = v + 4 + 4 * off - 4
            if f.u32(site) >> 26 != 0x05:
                self.problems.append(f"{name}: no branch at {site:#x}")
            self.restored[site] = insn
            self.veneer_names.append((name, site))

    def read_code(self, addr, n):
        """Bytes of .text with the erratum sites restored."""
        data = bytearray(self.f.read(addr, n))
        for a, insn in self.restored.items():
            if addr <= a < addr + n:
                struct.pack_into("<I", data, a - addr, insn)
        return bytes(data)

    # -- input sections ----------------------------------------------------------------------------------------------

    def _input_sections(self):
        f = self.f
        self.insecs = collections.defaultdict(list)  # order -> [InSec] in address order per output section
        crt = [s for s in self.locals.get("crtbegin", []) if s.name.startswith("$")]
        crtx = sorted(s.value for s in crt if self.secname.get(s.shndx) == ".text")
        # crtbegin_so: .text.exit (12 bytes, first), .text (0x30, after every .text.startup), .data (__dso_handle),
        # .fini_array (first entry); crtend_so: the last .init_array and .fini_array entries
        self.main_start = crtx[-1]
        ndk = {".text": [(crtx[0], crtx[0] + 12), (crtx[-1], crtx[-1] + 0x30)],
               ".data": [(f.sec[".data"].addr, f.sec[".data"].addr + 8)],
               ".fini_array": [(f.sec[".fini_array"].addr, f.sec[".fini_array"].addr + 8),
                               (f.sec[".fini_array"].end - 8, f.sec[".fini_array"].end)],
               ".init_array": [(f.sec[".init_array"].end - 8, f.sec[".init_array"].end)]}
        self.ndk_ranges = ndk
        self.bss_anchor_points = self._bss_anchors()
        for name in ALLOC:
            if name == ".eh_frame":
                continue
            sec = f.sec[name]
            if name == ".bss":
                pts = self.bss_anchor_points
            else:
                first = {}
                for a, o, _ in self.marks.get(name, ()):
                    if isinstance(o, int) and (a not in first or o < first[a]):
                        first[a] = o
                if name == ".data":
                    self._unmarked_starts(sec, first)
                pts = sorted(first.items())
            if name == ".bss":
                pts = self._commons(pts)
            if name == ".text":  # the .text.startup sections come first, in link order, then the .text ones
                keep = lnds([p for p in pts if p[0] < self.main_start]) + lnds([p for p in pts
                                                                                 if p[0] >= self.main_start])
            else:
                keep = lnds([p for p in pts if p[1] is not None])
            dropped = sum(1 for p in pts if p[1] is not None) - len(keep)
            if dropped and name not in (".rodata",):
                self.problems.append(f"{name}: {dropped} ownership points out of link order")
            starts = dict(keep)
            blocked = sorted(set(ndk.get(name, ())) | (set(self.stub_ranges) if name == ".text" else set()))
            if name == ".bss" and self.commons:
                blocked.append((self.commons_start, sec.end))
            bounds = sorted(set(starts) | {x for r in blocked for x in r} | {sec.addr, sec.end})
            cur = None
            for a, b in zip(bounds, bounds[1:]):
                if b > sec.end or any(x <= a < y for x, y in blocked):
                    continue
                if a in starts:
                    cur = starts[a]
                    iname = name
                    if name == ".text":
                        iname = ".text.startup" if a < self.main_start else ".text"
                    self.insecs[cur].append(InSec(name, iname, a, b, cur))
                elif cur is not None and self.insecs[cur] and self.insecs[cur][-1].end == a:
                    self.insecs[cur][-1].end = b
                else:
                    self.problems.append(f"{name}: [{a:#x}, {b:#x}) has no owner")
        # one .bss per object (but COMDAT ones): merge runs
        for o, lst in self.insecs.items():
            out = []
            for s in lst:
                if out and s.out == ".bss" and out[-1].out == ".bss" and out[-1].end == s.start:
                    out[-1].end = s.end
                else:
                    out.append(s)
            self.insecs[o] = out
        for lst in self.insecs.values():
            for s in lst:
                cap = self.out_align[s.out]
                s.align = align_of(s.start, cap)
        # every output section's start must come out where it is: the first input section must not ask for less
        # than what aligns the end of the section before to it (ld aligns the output section to its inputs' largest)
        self._comdats()

    def _bss_anchors(self):
        """[(address, owner)] in .bss: each object's local symbols and mapping symbols there, and the variables its
        compile unit defines (DWARF)."""
        f = self.f
        bss = f.sec[".bss"]
        pts = {}

        def add(a, o):
            if bss.addr <= a < bss.end and isinstance(o, int) and (a not in pts or o < pts[a]):
                pts[a] = o
        for o, syms in self.locals.items():
            for s in syms:
                if s.shndx == bss.index and s.type in (0, 1):
                    add(s.value, o)
        self.cu_vars = self._cu_variables()
        for o, addrs in self.cu_vars.items():
            for a in addrs:
                add(a, o)
        return sorted(pts.items())

    def _unmarked_starts(self, sec, first):
        """An input section can start before its first mapping symbol: a variable that's all one byte value is
        emitted as a fill, which doesn't make one (VehicleModelInfo.o's .data starts with ms_compsToUse, {-1, -1}, and
        its $d.16 is 4 bytes in). Such a variable is in its compile unit's DWARF and not in the one of the object
        whose mark is before it. An object whose .data is only such variables has no mark at all (WeaponEffects.o's
        increFlag, two zeros), so the objects between the two marks count too. Adds those starts to `first`
        ({address: owner})."""
        marks = sorted(first.items())
        for (pa, po), (a, o) in zip(marks, marks[1:]):
            if o != po:
                before = set(self.cu_vars.get(po, ()))
                for q in [x for x in self.orders if po < x < o] + [o]:
                    hidden = [v for v in self.cu_vars.get(q, ()) if pa < v < a and sec.addr <= v and v not in before]
                    if hidden:
                        if q == o:
                            del first[a]
                        first[min(hidden)] = q

    def _commons(self, pts):
        """C tentative definitions (common symbols) end .bss: ld gives each object a COMMON block after every .bss
        section, in link order, holding its commons in symbol hash table order (.dynsym's). They're the anchors
        out of link order at the end; each gets the smallest alignment that puts it where it is. Returns the
        anchors before them."""
        f = self.f
        bss = f.sec[".bss"]
        keep = set(lnds(pts))
        dropped = [a for a, o in pts if (a, o) not in keep]
        self.commons = []  # (Symbol, alignment, owner, late)
        if not dropped:
            return pts
        start = min(dropped)
        owner = dict(pts)
        syms = sorted((s for s in f.dynsym if s.shndx == bss.index and s.type == 1 and start <= s.value < bss.end),
                      key=lambda s: s.value)
        pos = start
        for s in syms:
            align = 1
            while (pos + align - 1) // align * align != s.value:
                align *= 2
                if align > 1 << 12:
                    self.problems.append(f"common {s.name} at {s.value:#x} can't follow {pos:#x}")
                    break
            o = owner.get(s.value)
            if o is None:
                self.problems.append(f"common {s.name}: no owner")
            self.commons.append((s, align, o, s.name in LATE_COMMONS))
            pos = s.value + s.size
        self.commons_start = start
        return [(a, o) for a, o in pts if a < start] + [(start, None)]

    def _cu_variables(self):
        """{order: [variable addresses]} from the DWARF, matching compile units to objects by their .debug_info
        mapping symbol."""
        info_start = {a: o for a, o, _ in self.marks.get(".debug_info", ())}
        lay = dwarflayout.layout(self.binary)
        offsets = [c["info"] for c in lay["cus"]]
        variables = units_mod.variable_addresses(self.binary)
        out = {}
        for off, addrs in zip(offsets, variables):
            o = info_start.get(off)
            if isinstance(o, int):
                out[o] = addrs
        self.cus = lay
        return out

    def _comdats(self):
        """Weak functions and data had a COMDAT group (section) each: the input section that starts at a weak
        symbol, and holds nothing else, gets its name as signature."""
        f = self.f
        weak = collections.defaultdict(list)
        for s in f.symtab:
            if s.bind == 2 and s.shndx < 0xFF00 and s.shndx:
                weak[s.value].append(s)
        named = sorted({s.value for s in f.symtab if s.shndx < 0xFF00 and s.shndx and s.type in (1, 2)})
        for o, lst in self.insecs.items():
            for sec in lst:
                ws = weak.get(sec.start)
                if not ws:
                    continue
                i = bisect.bisect_right(named, sec.start)
                if i < len(named) and named[i] < sec.end:
                    continue  # something else is defined in the section
                names = sorted({s.name for s in ws})
                sec.signature = names[0] if len(names) == 1 else names
                if sec.out == ".text" and sec.name == ".text":
                    sec.name = ".text." + names[0]

    def position(self, out, o):
        """Where ld would put an empty input section of object o (alignment 1) in an output section: right after
        every earlier object's sections there (before the padding of the next one's)."""
        best = self.f.sec[out].addr
        for x in self.orders:
            if x > o:
                break
            for s in self.insecs.get(x, ()):
                if s.out == out:
                    best = max(best, s.end)
        return best

    # -- symbols -----------------------------------------------------------------------------------------------------

    def plain_sections(self, o):
        """Object o's input sections with its .rodata in one piece: the pools and strings aren't mergeable then."""
        out = []
        for s in sorted(self.insecs.get(o, []), key=lambda x: x.start):
            if s.out != ".rodata" or s.signature:
                out.append(s)
            elif out and out[-1].out == ".rodata" and not out[-1].signature and out[-1].end == s.start:
                out[-1].end = s.end
            else:
                x = InSec(".rodata", ".rodata", s.start, s.end, o)
                x.align = align_of(x.start, self.out_align[x.out])
                out.append(x)
        return out

    def owner_section(self, addr, out=None):
        i = bisect.bisect_right(self._starts, addr) - 1
        if i >= 0:
            s = self._all[i]
            if s.start <= addr < s.end and (out is None or s.out == out):
                return s
        return None

    def _globals(self):
        f = self.f
        self._all = sorted((s for lst in self.insecs.values() for s in lst if s.end > s.start),
                           key=lambda s: s.start)
        self._starts = [s.start for s in self._all]
        self.defs = collections.defaultdict(list)  # order -> [Symbol] globals defined
        self.global_owner = {}
        self.comms = collections.defaultdict(list)  # order -> [(Symbol, alignment)] its commons
        for c, align, o, late in self.commons:
            if late:
                self.mentions[o].add(c.name)
            else:
                self.comms[o].append((c, align))
        commons = {c[0].name for c in self.commons}
        for c, align, o, late in self.commons:
            self.global_owner[c.name] = o
        for s in f.symtab:
            if s.bind == 0 or s.shndx == 0 or s.shndx >= 0xFF00 or s.name in commons:
                continue
            sec = self.owner_section(s.value)
            if sec is None and s.size == 0 and s.value:
                sec = self.owner_section(s.value - 1)
            if sec is None:
                if s.name not in ("_edata", "__bss_start", "__bss_start__", "__bss_end__", "__end__", "_end",
                                  "_bss_end__"):
                    self.problems.append(f"global {s.name} at {s.value:#x} isn't in a piece")
                continue
            self.defs[sec.owner].append(s)
            self.global_owner[s.name] = sec.owner

    # -- relocations -------------------------------------------------------------------------------------------------

    def _relocs(self):
        """Per object: {address: [(type, symbol name or None, addend)]} and the names it mentions."""
        f = self.f
        dyn = f.dynsym
        self.relocs = collections.defaultdict(dict)
        plt = f.sec[".plt"]
        jslots = f.rela(".rela.plt")
        self.plt_sym = {}
        for i, r in enumerate(jslots):
            a = plt.addr + 32 + 16 * i
            self.plt_sym[a] = dyn[r.sym].name
            # check: the entry loads that slot
            w0, w1 = f.u32(a), f.u32(a + 4)
            page = self._adrp(w0, a)
            if page + ((w1 >> 10) & 0xFFF) * 8 != r.offset:
                self.problems.append(f"PLT entry {a:#x} doesn't load {r.offset:#x}")
        got = {r.offset: dyn[r.sym].name for r in f.rela(".rela.dyn") if r.type == R["GLOB_DAT"]}
        gsec = f.sec[".got"]
        # code
        for o, lst in self.insecs.items():
            for sec in lst:
                if sec.out != ".text":
                    continue
                data = self.read_code(sec.start, sec.end - sec.start)
                n = len(data) // 4
                words = struct.unpack(f"<{n}I", data[:4 * n])
                for k, w in enumerate(words):
                    a = sec.start + 4 * k
                    if w >> 26 in (0x25, 0x05):  # bl, b
                        off = w & 0x3FFFFFF
                        if off & 0x2000000:
                            off -= 1 << 26
                        t = a + 4 * off
                        if plt.addr <= t < plt.end:
                            name = self.plt_sym.get(t)
                            if name is None:
                                self.problems.append(f"{a:#x}: branch into the PLT header")
                                continue
                            self.relocs[o][a] = [("CALL26" if w >> 26 == 0x25 else "JUMP26", name, 0)]
                            self.mentions[o].add(name)
                    elif w & 0x9F000000 == 0x90000000:  # adrp
                        page = self._adrp(w, a)
                        if not (gsec.addr & ~0xFFF) <= page < gsec.end:
                            continue
                        # its ldr: the scheduler may have moved it a few instructions down (the first load based
                        # on the register, before another adrp sets it)
                        rd = w & 31
                        for j in range(k + 1, min(n, k + 64)):
                            w2 = words[j]
                            if w2 & 0x9F00001F == 0x90000000 | rd:
                                break
                            if w2 & 0xFFC00000 == 0xF9400000 and (w2 >> 5) & 31 == rd:
                                slot = page + ((w2 >> 10) & 0xFFF) * 8
                                if slot in got:
                                    name = got[slot]
                                    self.relocs[o][a] = [("ADR_GOT_PAGE", name, 0)]
                                    self.relocs[o][sec.start + 4 * j] = [("LD64_GOT_LO12_NC", name, 0)]
                                    self.mentions[o].add(name)
                                elif gsec.addr <= slot < gsec.end:
                                    self.problems.append(f"{a:#x}: GOT slot {slot:#x} without GLOB_DAT")
                                break
        # data
        ndk = [r for lst in self.ndk_ranges.values() for r in lst]
        for r in f.rela(".rela.dyn"):
            if any(a <= r.offset < b for a, b in ndk):
                continue  # crtbegin_so's and crtend_so's
            if r.type in (R["RELATIVE"], R["ABS64"]):
                sec = self.owner_section(r.offset)
                if sec is None:
                    self.problems.append(f"dynamic relocation at {r.offset:#x} isn't in a piece")
                    continue
                if r.type == R["RELATIVE"]:
                    self.relocs[sec.owner][r.offset] = [("ABS64", None, r.addend)]
                else:
                    name = dyn[r.sym].name
                    self.relocs[sec.owner][r.offset] = [("ABS64", name, r.addend)]
                    self.mentions[sec.owner].add(name)
            elif r.type != R["GLOB_DAT"]:
                self.problems.append(f"unexpected dynamic relocation type {r.type} at {r.offset:#x}")

    def _rodata_refs(self):
        """{address in .rodata: {(kind, size)}} of the code's references: "add" for an address (adrp + add), "ld"
        for a load of `size` bytes into a SIMD&FP register (adrp + ldr; the only loads from .rodata)."""
        f = self.f
        rod = f.sec[".rodata"]
        refs = collections.defaultdict(set)
        self.rodata_users = collections.defaultdict(set)  # address -> the objects whose code refers to it
        for lst in self.insecs.values():
            for sec in lst:
                if sec.out != ".text":
                    continue
                data = self.read_code(sec.start, sec.end - sec.start)
                words = struct.unpack(f"<{len(data) // 4}I", data[:len(data) // 4 * 4])
                n = len(words)
                for k, w in enumerate(words):
                    if w & 0x9F000000 != 0x90000000:
                        continue
                    page = self._adrp(w, sec.start + 4 * k)
                    if not (rod.addr & ~0xFFF) <= page < rod.end:
                        continue
                    rd = w & 31
                    for j in range(k + 1, min(n, k + 64)):
                        w2 = words[j]
                        if w2 & 0x9F00001F == 0x90000000 | rd:
                            break
                        if (w2 >> 5) & 31 != rd:
                            continue
                        if w2 & 0xFF800000 == 0x91000000:  # add xd, xn, #lo12
                            refs[page + ((w2 >> 10) & 0xFFF)].add(("add", 0))
                            self.rodata_users[page + ((w2 >> 10) & 0xFFF)].add(sec.owner)
                            break
                        if w2 & 0x3B000000 == 0x39000000:  # load/store, unsigned offset
                            size, v, opc = (w2 >> 30) & 3, (w2 >> 26) & 1, (w2 >> 22) & 3
                            size = 16 if v and opc & 2 and size == 0 else 1 << size
                            refs[page + ((w2 >> 10) & 0xFFF) * size].add(("ld" if v else "ldx", size))
                            self.rodata_users[page + ((w2 >> 10) & 0xFFF) * size].add(sec.owner)
                            break
        return refs

    def _constant_pools(self):
        """Split the pieces' .rodata where clang's mergeable constant pools were (.rodata.cst4/8/16): runs of
        entries the code loads whole into SIMD&FP registers (one size; it may take their address too), outside named
        data. ld merged them with every earlier object's, in place, so the pieces' are
        already unique; as mergeable sections again, a unit built from source drops the constants an earlier
        object had, as the original did. An entry that's already in an earlier pool of its size isn't one."""
        f = self.f
        refs = self._rodata_refs()
        # named data (a const array) isn't a pool, nor part of one: but for a file's own constants of 4, 8, 16 or 32
        # bytes, which LLVM puts in the mergeable sections too (unnamed_addr, no relocations: getKindForGlobal)
        inside = set()
        named = {}
        for s in f.symtab:
            # (not the section symbol: it would make the first entry of .rodata named data)
            if self.secname.get(s.shndx) == ".rodata" and not s.name.startswith("$") and s.type not in (3, 4):
                if s.bind == 0 and s.size in (4, 8, 16, 32):
                    named[s.value] = s.size
                else:
                    inside.update(range(s.value, s.value + max(s.size, 1)))
        # a pool's class is its entry size and alignment (ld merges only within one): float and double constants
        # are aligned to their size, small constant arrays copied with one load (clang's .rodata.cst8/16 too) to 4.
        # An entry goes to the first class that doesn't have it yet
        seen = collections.defaultdict(set)
        self._string_targets = {a for lst in self.relocs.values() for rs in lst.values() for _, _, a in rs
                                if a is not None}
        # another object's mapping symbol inside an object's .rodata is the start of that object's mergeable section,
        # whose first entry was merged into this one: there's an entry of a mergeable section there, whatever it looks like
        self._foreign_marks = set()
        for a, o, _ in self.marks.get(".rodata", ()):
            x = self.owner_section(a, ".rodata")
            if x is not None and isinstance(o, int) and x.owner != o:
                self._foreign_marks.add(a)
        for o in self.orders:
            out = []
            for sec in self.insecs.get(o, []):
                if sec.out != ".rodata" or sec.signature:
                    out.append(sec)
                    continue
                runs = []  # [start, end, size, align]
                a = sec.start
                while a < sec.end:
                    r = refs.get(a, ())
                    sizes = {sz for k, sz in r if k == "ld"}
                    size = sizes.pop() if len(sizes) == 1 and all(k in ("ld", "add") for k, _ in r) else None
                    cls = None
                    if a in named and a + named[a] <= sec.end and \
                            not any(x in inside for x in range(a, a + named[a])):
                        size = named[a]
                        value = f.read(a, size)
                        if value not in seen[size, align_of(a, size)]:
                            cls = (size, align_of(a, size))
                    elif size and a + size <= sec.end and \
                            not any(refs.get(x) for x in range(a + 1, a + size)) and \
                            not any(x in inside for x in range(a, a + size)):
                        value = f.read(a, size)
                        for align in (size, 4) if size > 4 else (size,):
                            if a % align == 0 and value not in seen[size, align]:
                                cls = (size, align)
                                break
                    if cls is None:
                        a += 1
                        continue
                    if runs and runs[-1][1] == a and tuple(runs[-1][2:4]) == cls:
                        runs[-1][1] = a + size
                        runs[-1][4] += [(a, value)]
                    else:
                        runs.append([a, a + size, *cls, [(a, value)]])
                    a += size
                # a named constant in the middle of the plain arrays is one of them (its address counts); next to a
                # pool, or alone at either end of the section, it's in the pool
                chains = []
                for run in runs:
                    if chains and chains[-1][-1][1] == run[0]:
                        chains[-1].append(run)
                    else:
                        chains.append([run])
                runs = []
                for chain in chains:
                    if chain[0][0] != sec.start and chain[-1][1] != sec.end and \
                            all(x in named for run in chain for x, _ in run[4]):
                        continue
                    runs += chain
                pool = None if runs else self._marked_pool(sec, inside, seen)
                if pool:
                    size, align = pool
                    entries = [(x, f.read(x, size)) for x in range(sec.start, sec.end, size)]
                    runs.append([sec.start, sec.end, size, align, entries])
                for start, end, size, align, entries in runs:
                    seen[size, align].update(v for _, v in entries)
                pos = sec.start
                for start, end, size, align, _ in runs:
                    if start > pos:
                        out.append(InSec(".rodata", ".rodata", pos, start, o))
                    pool = InSec(".rodata", f".rodata.cst{size}", start, end, o)
                    pool.entsize, pool.align = size, align
                    out.append(pool)
                    pos = end
                if pos < sec.end:
                    out.append(InSec(".rodata", ".rodata", pos, sec.end, o))
            # string literals (clang's .rodata.str1.1): sections of non-empty NUL-terminated text, no named data and
            # no constant loads; mergeable again, a unit's strings that an earlier object had are dropped (and
            # tail-merged) as in the original. The zeros after the last one are the next section's padding
            strs = []
            for sec in out:
                if sec.out != ".rodata" or sec.entsize or sec.signature:
                    strs.append(sec)
                    continue
                begin = self._string_start(sec, inside, refs)
                n = self._string_length(InSec(".rodata", ".rodata", begin, sec.end, o), inside, refs) \
                    if begin is not None else 0
                if not n:
                    strs.append(sec)
                    continue
                if begin > sec.start:
                    strs.append(InSec(".rodata", ".rodata", sec.start, begin, o))
                lit = InSec(".rodata", ".rodata.str1.1", begin, begin + n, o)
                lit.entsize, lit.align = 1, 1
                strs.append(lit)
                if begin + n < sec.end:
                    strs.append(InSec(".rodata", ".rodata", begin + n, sec.end, o))
            out = strs
            for sec in out:
                if not sec.entsize:
                    sec.align = align_of(sec.start, self.out_align[sec.out])
            self.insecs[o] = out
        # a string section whose start has text before it (its mapping symbol points into a string: the section's
        # first string was merged away, as the suffix of that one) begins earlier, where that string does: the text
        # moves over from the plain section before
        targets = self._string_targets
        rod = sorted((x for lst in self.insecs.values() for x in lst if x.out == ".rodata"), key=lambda x: x.start)
        for prev, x in zip(rod, rod[1:]):
            if not x.name.startswith(".rodata.str") or prev.entsize or prev.signature or prev.end != x.start:
                continue
            k = 0
            while prev.end - k > prev.start and 0x20 <= f.read(prev.end - k - 1, 1)[0] <= 0x7E and \
                    prev.end - k - 1 not in inside:
                k += 1
            # only to where a string starts: the code or a pointer in data takes its address
            while k and not (("add", 0) in refs.get(prev.end - k, ()) or prev.end - k in targets):
                k -= 1
            if k:
                prev.end -= k
                x.start -= k
        for o in self.insecs:
            self.insecs[o] = [x for x in self.insecs[o] if x.end > x.start]
        self._named_strings()
        self._string_conflicts()
        self._foreign_tails()
        self._foreign_heads()
        self._join_pools(inside)
        self._join_fills()
        self._shared_pools(inside)
        self._aligned_strings()
        # zeros between a pool and the next section that the next section's alignment puts back were padding
        rod = sorted((x for lst in self.insecs.values() for x in lst if x.out == ".rodata"), key=lambda x: x.start)
        drop = set()
        for prev, x, nxt in zip(rod, rod[1:], rod[2:]):
            if not x.entsize and x.end - x.start < nxt.align and \
                    not any(self.f.read(x.start, x.end - x.start)) and \
                    (prev.end + nxt.align - 1) // nxt.align * nxt.align == nxt.start and \
                    not any(prev.end <= s.value < nxt.start for s in self.locals.get(x.owner, ())
                            if self.secname.get(s.shndx) == ".rodata"):
                drop.add(id(x))
        for o in self.insecs:
            self.insecs[o] = [x for x in self.insecs[o] if id(x) not in drop]
        self._all = sorted((s for lst in self.insecs.values() for s in lst if s.end > s.start),
                           key=lambda s: s.start)
        self._starts = [s.start for s in self._all]

    def _own_marks(self, o):
        """Object o's mapping symbols in .rodata: where its sections start, whoever's bytes they point at."""
        return {s.value for s in self.locals.get(o, ()) if self.secname.get(s.shndx) == ".rodata" and
                s.name.startswith("$")}

    def _named_strings(self):
        """A file's own char arrays are string literals too when they end in a NUL (LLVM's getKindForGlobal): they
        open the object's .rodata.str1.1, and being named data they aren't taken for strings, which then seem to start
        after them. So plain bytes that are whole strings with a local symbol each, right before an object's string
        section that has no mapping symbol of its own, with one where they start, are that section's
        (pngerror.o's digits and valid_parameters)."""
        arrays = collections.defaultdict(set)  # order -> {(start, end)} of its local arrays
        for o in self.orders:
            for s in self.locals.get(o, ()):
                if self.secname.get(s.shndx) == ".rodata" and s.type == 1 and s.size:
                    arrays[o].add((s.value, s.value + s.size))
        for o in self.orders:
            marks = self._own_marks(o)
            rod = sorted((x for x in self.insecs.get(o, []) if x.out == ".rodata"), key=lambda x: x.start)
            for prev, x in zip(rod, rod[1:]):
                if prev.end != x.start or prev.entsize or prev.signature or not x.name.startswith(".rodata.str") or \
                        x.start in marks or prev.start not in marks:
                    continue
                data = self.f.read(prev.start, prev.end - prev.start)
                if data[-1:] != b"\0" or b"\0\0" in data or \
                        any((b < 0x20 or b > 0x7E) and b not in (0, 9, 10, 13) for b in data):
                    continue
                edges = [prev.start] + [prev.start + i + 1 for i, b in enumerate(data) if b == 0]
                if set(zip(edges, edges[1:])) == {a for a in arrays[o] if prev.start <= a[0] < prev.end}:
                    x.start = prev.start
                    self.insecs[o].remove(prev)

    def _foreign_tails(self):
        """A mergeable section's mapping symbol points at its first entry, and when an earlier object had that entry
        the symbol points there, out of link order: the section has no ownership point, and the rest of it looks like
        the end of the object before. But an entry sits in the first object that has it, so its owner can't come
        after the first object that uses it: what ends an object's .rodata, which the object's own code doesn't
        touch and a later object's does, is that object's: constants entry by entry, strings literal by literal.
        (A unit built from source then has its own, and the object before doesn't lose or gain any.) Global data,
        relocated data and the object's own local symbols stay: those say the object does have something there. A
        local symbol says whose it is whoever's tail it's in."""
        users = {a: set(u) for a, u in self.rodata_users.items()}
        for o, rs in self.relocs.items():
            for addr, lst in rs.items():
                for _, _, a in lst:
                    if a is not None:
                        users.setdefault(a, set()).add(o)
        fixed = {}
        for o, syms in self.locals.items():
            fixed[o] = {s.value for s in syms if self.secname.get(s.shndx) == ".rodata" and s.type != 4}
            for s in syms:  # a file's own symbol says whose it is
                if self.secname.get(s.shndx) == ".rodata" and s.type != 4 and not s.name.startswith("$"):
                    users.setdefault(s.value, set()).add(o)
        inside = {x for s in self.f.symtab if s.bind and self.secname.get(s.shndx) == ".rodata"
                  for x in range(s.value, s.value + max(s.size, 1))}  # another object's isn't in the way
        relocated = {a for rs in self.relocs.values() for a in rs}

        def rodata(o):
            return sorted((x for x in self.insecs.get(o, []) if x.out == ".rodata"), key=lambda x: x.start)

        firsts = {o: rodata(o)[0].start for o in self.orders if rodata(o)}  # each object's first .rodata address

        def own(o, a, b):
            return any(o in users.get(x, ()) or x in inside or x in relocated for x in range(a, b))

        for k, o in enumerate(self.orders):
            secs = rodata(o)
            moved = []  # (section, from where)
            while secs:
                x = secs[-1]
                if x.signature:
                    break
                if x.name.startswith(".rodata.str"):  # by literals
                    data = self.f.read(x.start, x.end - x.start)
                    ends = [x.start + i + 1 for i, b in enumerate(data[:-1]) if b == 0]
                    edges = [x.start] + ends + [x.end]
                else:
                    step = x.entsize or x.end - x.start
                    edges = list(range(x.start, x.end + 1, step))
                i = len(edges) - 1
                while i and not own(o, edges[i - 1], edges[i]) and \
                        not any(a in fixed.get(o, ()) for a in range(edges[i - 1] + (i == 1), edges[i])):
                    i -= 1
                cut = edges[i]
                if cut == x.end:
                    break
                moved.append((x, cut))
                if cut > x.start:
                    break
                secs.pop()
                # the object's mapping symbol at the section's start: the section is the object's
                if x.start in fixed.get(o, ()) and x.start != rodata(o)[0].start:
                    moved.pop()
                    break
            if not moved:
                continue
            start = moved[-1][1]
            end = moved[0][0].end
            refd = sorted(a for a in users if start <= a < end)
            if not refd or o in users[refd[0]]:
                continue
            target = min(users[refd[0]])
            if target <= o:
                continue
            # no other object's .rodata between them
            for q in self.orders[k + 1:]:
                if q > target:
                    break
                if q in firsts and firsts[q] >= end:
                    target = min(target, q)
                    break
            for x, cut in moved:
                if cut > x.start:
                    rest = InSec(".rodata", x.name, cut, x.end, target)
                    rest.entsize, rest.align = x.entsize, x.align
                    x.end = cut
                    self.insecs[target].append(rest)
                else:
                    self.insecs[o].remove(x)
                    x.owner = target
                    self.insecs[target].append(x)
            firsts[target] = min(firsts.get(target, start), start)
        self._rodata_owners = users

    def _foreign_heads(self):
        """The other way round: a mergeable section's mapping symbol that points back at the end of the object before
        is in link order, so it reads as the object's start and the rest of the earlier object's section falls to it
        (pngread.o's string section's first string was in pngpread.o's, and with it everything after). What starts an
        object's mergeable section and the object before it uses is that object's: an entry sits in the first object
        that has it."""
        users = self._rodata_owners
        rod = sorted((x for lst in self.insecs.values() for x in lst if x.out == ".rodata"), key=lambda x: x.start)
        for prev, x in zip(rod, rod[1:]):
            if prev.owner >= x.owner or prev.end != x.start or prev.signature or x.signature or not x.entsize or \
                    (prev.name, prev.entsize, prev.align) != (x.name, x.entsize, x.align):
                continue
            if x.name.startswith(".rodata.str"):
                data = self.f.read(x.start, x.end - x.start)
                edges = [x.start] + [x.start + i + 1 for i, b in enumerate(data) if b == 0]
            else:
                edges = list(range(x.start, x.end + 1, x.entsize))
            cut = x.start
            for a, b in zip(edges, edges[1:]):
                who = {o for k in range(a, b) for o in users.get(k, ())}
                if prev.owner in who:
                    cut = b
                elif who:
                    break
            if cut > x.start:
                prev.end = x.start = cut
        for o in self.insecs:
            self.insecs[o] = [x for x in self.insecs[o] if x.end > x.start]

    def _aligned_strings(self):
        """LLVM's printf("...\\n") -> puts("...") makes a global of its own with no alignment, so one over 16 bytes gets
        the preferred alignment (DataLayout::getPreferredAlignment) and goes to .rodata.str1.16, not .rodata.str1.1; ld
        doesn't merge between them. The zeros before it are padding. (Only a string given to puts: a string after zeros
        at a 16-byte boundary is usually that by chance.)"""
        f = self.f
        for rs in list(self.relocs.values()):
            for a, lst in rs.items():
                if lst[0][:2] not in (("CALL26", "puts"), ("JUMP26", "puts")):
                    continue
                for b in range(a - 4, a - 36, -4):  # add x0, xn, #lo12 and its adrp
                    add = f.u32(b)
                    if add & 0xFF80001F == 0x91000000:
                        for c in range(b - 4, b - 68, -4):
                            adrp = f.u32(c)
                            if adrp & 0x9F00001F == 0x90000000 | ((add >> 5) & 31):
                                self._align_string(self._adrp(adrp, c) + ((add >> 10) & 0xFFF))
                                break
                        break

    def _align_string(self, addr):
        x = next((y for y in self._all_rodata() if y.start <= addr < y.end), None)
        if x is None or not x.name.startswith(".rodata.str") or addr % 16:
            return
        data = self.f.read(addr, x.end - addr)
        end = addr + data.index(b"\0") + 1
        if end - addr <= 16:
            return
        for a, b in ((x.start, addr), (end, x.end)):  # the strings around it stay
            if b > a:
                rest = InSec(".rodata", x.name, a, b, x.owner)
                rest.entsize, rest.align = x.entsize, x.align
                self.insecs[x.owner].append(rest)
        x.start, x.end, x.name, x.align = addr, end, ".rodata.str1.16", 16
        before = [y for y in self._all_rodata() if y.end == addr and not y.entsize and not y.signature]
        for y in before:
            n = y.end - y.start
            data = self.f.read(y.start, n).rstrip(b"\0")
            if (y.start + len(data) + 15) // 16 * 16 == addr:
                y.end = y.start + len(data)

    def _all_rodata(self):
        return [x for lst in self.insecs.values() for x in lst if x.out == ".rodata"]

    def _join_pools(self, inside):
        """An object has one mergeable section per class. Next to each other, two of a class are one; and the plain
        bytes next to a pool can be entries of it, that the code reaches in ways _rodata_refs doesn't take as a
        constant load (an integer load, an address and a copy). A short run of them joins it, entry by entry from the
        pool, as long as no pool has the value (ld would have dropped it); anything longer is a section of its own,
        whose chunks would all pass that test. So is what starts at one of the object's own mapping symbols, which is
        a section's start (batexdb_runtime.o's 8-byte .rodata.cst8 of two floats after its .rodata.cst4)."""
        values = collections.defaultdict(set)
        for lst in self.insecs.values():
            for x in lst:
                if x.out == ".rodata" and x.entsize > 1:
                    for a in range(x.start, x.end, x.entsize):
                        values[x.entsize, x.align].add(self.f.read(a, x.entsize))

        def entries(pool, start, end, step):
            """How many entries of `pool`'s class [start, end) gives, going `step` from it."""
            size, cls, n = pool.entsize, values[pool.entsize, pool.align], 0
            if end - start > 32:
                return 0
            at = start if step > 0 else end - size
            while start <= at and at + size <= end and at % pool.align == 0 and \
                    not any(x in inside for x in range(at, at + size)):
                value = self.f.read(at, size)
                if value in cls:
                    break
                cls.add(value)
                n += 1
                at += step * size
            return n * size

        for o, lst in self.insecs.items():
            rod = sorted((x for x in lst if x.out == ".rodata"), key=lambda x: x.start)
            marks = self._own_marks(o)
            for prev, x in zip(rod, rod[1:]):
                if prev.end != x.start or prev.signature or x.signature or x.start in marks:
                    continue
                if prev.entsize > 1 and not x.entsize:
                    n = entries(prev, x.start, x.end, 1)
                    prev.end += n
                    x.start += n
                    x.align = align_of(x.start, self.out_align[x.out])
                elif x.entsize > 1 and not prev.entsize:
                    n = entries(x, prev.start, prev.end, -1)
                    prev.end -= n
                    x.start -= n
            out = []
            for x in sorted((x for x in lst if x.out == ".rodata" and x.end > x.start), key=lambda x: x.start):
                if out and out[-1].end == x.start and out[-1].entsize and out[-1].name == x.name and \
                        (out[-1].entsize, out[-1].align) == (x.entsize, x.align):
                    out[-1].end = x.end
                    x.end = x.start
                    continue
                out.append(x)
            self.insecs[o] = [x for x in lst if x.end > x.start]

    def _join_fills(self):
        """A variable that starts with a run of one byte value starts with a fill, which makes no mapping symbol, so
        the object's mark is further in (_unmarked_starts, in .rodata): a mark inside a variable isn't a section's start
        (rtcharse.o's charSetBits, 15 zeros in)."""
        for o, lst in self.insecs.items():
            spans = [(s.value, s.value + s.size) for s in self.locals.get(o, ())
                     if self.secname.get(s.shndx) == ".rodata" and s.size]
            out = []
            for x in sorted(lst, key=lambda x: x.start):
                if out and x.out == ".rodata" and out[-1].out == ".rodata" and out[-1].end == x.start and \
                        not out[-1].entsize and not x.entsize and not out[-1].signature and not x.signature and \
                        any(a < x.start < b for a, b in spans):
                    out[-1].end = x.end
                else:
                    out.append(x)
            self.insecs[o] = out

    def _shared_pools(self, inside):
        """Code only reaches another object's .rodata through a merged entry: there's no symbol to go by, so what a
        later object refers to in a plain section with no named data is a pool, one _rodata_refs couldn't tell (small
        arrays copied whole, an integer load or a load pair). The references and the end of the entries give the entry
        size; the zeros after them are the next section's padding. As plain bytes a compiled unit's copy of the entry
        wouldn't merge (roadblocks.o's .rodata.cst8, whose first entry is in Bike.o's too). The class is what the
        section's start allows: 4 is LLVM's for such an array, a start aligned to the entry is taken as an entry's."""
        users = self._rodata_owners
        refs = sorted(users)
        values = collections.defaultdict(set)
        for x in self._all_rodata():
            if x.entsize > 1:
                values[x.entsize, x.align].update(self.f.read(a, x.entsize) for a in range(x.start, x.end, x.entsize))
        for o in self.orders:
            for x in [x for x in self.insecs.get(o, []) if x.out == ".rodata" and not x.entsize and not x.signature]:
                seen = refs[bisect.bisect_left(refs, x.start):bisect.bisect_left(refs, x.end)]
                if not any(users[a] - {o} for a in seen) or any(a in inside for a in range(x.start, x.end)):
                    continue
                end = x.start + (len(self.f.read(x.start, x.end - x.start).rstrip(b"\0")) + 3 & ~3)
                size = end - x.start
                for a in seen:
                    size = math.gcd(size, a - x.start)
                if size not in (8, 16, 32) or x.start % 4:
                    continue
                align = size if x.start % size == 0 else 4
                entries = [self.f.read(a, size) for a in range(x.start, end, size)]
                if len(set(entries)) != len(entries) or values[size, align] & set(entries):
                    continue
                values[size, align].update(entries)
                if end < x.end:
                    rest = InSec(".rodata", ".rodata", end, x.end, o)
                    rest.align = align_of(end, self.out_align[x.out])
                    self.insecs[o].append(rest)
                x.name, x.end, x.entsize, x.align = f".rodata.cst{size}", end, size, align

    def _string_conflicts(self):
        """ld merges equal strings and drops a string that ends another (tail merging), across every mergeable
        string section: a string that's another's suffix in the original can't have been in one of them (a char
        array in plain .rodata). Such sections go back to plain .rodata (the shorter string's), until none is left."""
        f = self.f
        while True:
            secs = [x for lst in self.insecs.values() for x in lst if x.name.startswith(".rodata.str")]
            strings = {}
            for x in secs:
                for part in f.read(x.start, x.end - x.start - 1).split(b"\0"):
                    strings.setdefault(part, []).append(x)
            suffixes = set()
            for part in strings:
                for i in range(1, len(part)):
                    suffixes.add(part[i:])
            bad = set()
            for part, owners in strings.items():
                if part in suffixes:
                    bad.update(id(x) for x in owners)
                elif len(owners) > 1:
                    bad.update(id(x) for x in owners[1:])
            if not bad:
                return
            for lst in self.insecs.values():
                for x in lst:
                    if id(x) in bad:
                        x.name, x.entsize = ".rodata", 0
                        x.align = align_of(x.start, self.out_align[x.out])

    def _string_start(self, sec, inside, refs):
        """Where the string literals that end a section begin: a section whose first strings an earlier object had
        (merged away) has no mapping symbol where its others are, so they can follow other data of the object (a
        jump table). Back from the end over text, to the byte that can't be a string's, or two NULs: literals don't
        hold those, so that's padding, or the end of other data."""
        data = self.f.read(sec.start, sec.end - sec.start)
        end = len(data.rstrip(b"\0"))
        if not end:
            return None
        i = end
        while i > 0 and (0x20 <= data[i - 1] <= 0x7E or data[i - 1] in (0, 9, 10, 13)) and \
                data[i - 1:i + 1] != b"\0\0" and sec.start + i - 1 not in inside:
            i -= 1
        while i < end and data[i] == 0:
            i += 1
        if i > 0:
            # inside the section: only a real string (two characters or more) after something that can't be one, or
            # one that another object's mapping symbol points at ("wb" after bastream.o's jump tables)
            first = data[i:].split(b"\0", 1)[0]
            if len(first) < 2 or (end - i < 4 and sec.start + i not in self._foreign_marks):
                return None
        return sec.start + i

    def _marked_pool(self, sec, inside, seen):
        """(entry size, alignment) when a plain section with another object's mapping symbol in it is a pool, that
        the code reaches in ways _rodata_refs doesn't take as a constant load: the symbols and what the code refers to
        sit on entries, so their offsets and the section's size give the entry size (a lone symbol at the start says
        nothing: DXTTextureSwizzler.o's two 16-byte arrays, the first merged with RQES2ATCConversion.o's lut). The
        alignment is a pool's: the entry's size, or 4 for a small array. Text after the symbol is a string
        (_string_start)."""
        marks = sorted(a for a in self._foreign_marks if sec.start <= a < sec.end)
        if not marks:
            return None
        if self._marks_text(marks[0], sec.end) or any(x in inside for x in range(sec.start, sec.end)):
            return None
        size = sec.end - sec.start
        for a in marks + [x for x in self.rodata_users if sec.start <= x < sec.end]:
            size = math.gcd(size, a - sec.start)
        size = next((n for n in (32, 16, 8, 4) if size % n == 0), None)
        if size is None:
            return None
        align = min(size, self.out_align[sec.out]) if sec.start % size == 0 else 4
        values = [self.f.read(a, size) for a in range(sec.start, sec.end, size)]
        if sec.start % align or len(set(values)) != len(values) or seen[size, align] & set(values):
            return None
        return size, align

    def _marks_text(self, a, end):
        """Does [a, end) hold strings, two characters or more in the first?"""
        data = self.f.read(a, end - a).rstrip(b"\0")
        return len(data) >= 2 and data[0] and data[1] and \
            all(0x20 <= b <= 0x7E or b in (0, 9, 10, 13) for b in data)

    def _string_length(self, sec, inside, refs):
        """The length of the string literals [sec.start, ...) is made of (through the last one's NUL), or 0."""
        data = self.f.read(sec.start, sec.end - sec.start)
        body = data.rstrip(b"\0")
        if not body or data[0] == 0 or len(body) == len(data):
            return 0
        n = len(body) + 1
        if any((b < 0x20 or b > 0x7E) and b not in (0, 9, 10, 13) for b in body) or b"\0\0" in body:
            return 0
        if any(a in inside for a in range(sec.start, sec.start + n)) or \
                any(k != "add" for a in range(sec.start, sec.start + n) for k, _ in refs.get(a, ())):
            return 0
        # a char array with a NUL inside ("%[^\0]") was plain .rodata, and its tail isn't a string of its own: nothing
        # refers to it. But for a real string that can be too: clang folds strcpy(x, "Gift") into immediates and
        # keeps the literal
        pos = sec.start
        for part in data[:n - 1].split(b"\0"):
            if len(part) < 2 and not any(("add", 0) in refs.get(a, ()) or a in self._string_targets
                                         for a in range(pos, pos + len(part) + 1)):
                return 0
            pos += len(part) + 1
        return n

    @staticmethod
    def _adrp(w, a):
        imm = (((w >> 5) & 0x7FFFF) << 2) | ((w >> 29) & 3)
        if imm & 0x100000:
            imm -= 1 << 21
        return (a & ~0xFFF) + (imm << 12)

    # -- unwind tables -----------------------------------------------------------------------------------------------

    def _eh_frame(self):
        """The CIE, and per object its FDEs [(pc_begin address, bytes)] (CIE pointer and pc_begin to be relocated)."""
        f = self.f
        sec = f.sec[".eh_frame"]
        data = f.read(sec.addr, sec.size)
        entries, p = [], 0
        self.cie = None
        while p < len(data):
            ln, = struct.unpack_from("<I", data, p)
            if ln == 0:
                self.problems.append(f".eh_frame: terminator at {sec.addr + p:#x}")
                p += 4
                continue
            cid, = struct.unpack_from("<I", data, p + 4)
            body = data[p:p + 4 + ln]
            if cid == 0:
                if self.cie is not None:
                    self.problems.append(f".eh_frame: second CIE at {sec.addr + p:#x}")
                self.cie = (sec.addr + p, body)
            else:
                rel, = struct.unpack_from("<i", data, p + 8)
                entries.append((sec.addr + p, sec.addr + p + 8 + rel, body))
            p += 4 + ln
        self.fdes = collections.defaultdict(list)
        self.eh_start = {}
        for a, o, _ in self.marks.get(".eh_frame", ()):
            if isinstance(o, int):
                self.eh_start[o] = a
        for addr, pc, body in entries:
            s = self.owner_section(pc, ".text")
            if s is None:
                self.problems.append(f"FDE at {addr:#x} for {pc:#x}: not a piece's code")
                continue
            self.fdes[s.owner].append((addr, pc, body))

    # -- debug info --------------------------------------------------------------------------------------------------

    def _debug(self):
        """Per object, its slice of each debug section, from its mapping symbols there."""
        f = self.f
        self.debug = collections.defaultdict(dict)
        for name in DEBUG:
            sec = f.sec.get(name)
            if sec is None:
                continue
            pts = sorted((a, o) for a, o, _ in self.marks.get(name, ()) if isinstance(o, int))
            for (a, o), nxt in zip(pts, pts[1:] + [(sec.size, None)]):
                if o in self.debug and name in self.debug[o]:
                    self.problems.append(f"{name}: two slices for object {o}")
                self.debug[o][name] = (a, nxt[0])
        self.cu_strings = {}
        info_start = {a: o for a, o, _ in self.marks.get(".debug_info", ())}
        for c in self.cus["cus"]:
            o = info_start.get(c["info"])
            if isinstance(o, int):
                self.cu_strings[o] = c["strp"]


# -- how many sections each object had ----------------------------------------------------------------------------

# ld numbers every section it reads (bfd's section->id, from 0x10, counting the output file's and its own too), and the
# erratum veneers are named after the owner's ids: e843419@<bfd id>_<section id>_<offset>. So the pieces need the
# original objects' section counts, discarded COMDAT copies included, up to the last veneer. With crtbegin_so's
# sections counted, the first game object's first section is FIRST_ID; game objects are bfd ids order + 2.
FIRST_ID = 34
PAD = ".note.GNU-stack"  # what a piece is padded with: empty, and excluded from the output by ld


def counted(sections):
    """The sections bfd makes a section of: not the symbol and string tables, nor relocations."""
    return [s for s in sections if s.type not in (0, 2, 3, 4, 9)]


def _model_counts(m):
    """Each object's section count, estimated: LLVM gives every section a numbered mapping symbol when it first
    emits into it, so the highest number says how many sections had contents, discarded COMDAT copies included (the
    numbers ld dropped with them); each discarded copy also had its group. Then the empty ones (.text, .debug_loc,
    .debug_ranges, .note.GNU-stack), the kept groups and .bss without a mapping symbol. And a number for each kept
    COMDAT data section with relocations: reading an object, ld makes a section .rela<name> in the dynamic object for
    every new name (_bfd_elf_make_dynamic_reloc_section, from check_relocs), and it takes the next id, between that
    object's sections and the next object's (fxPrim.o's two vtables move Events.o's ids by 2). The pieces have
    such a section under the output section's name, so their padding stands for those ids (graft.py's piece_name64)."""
    out = {}
    for o in m.orders:
        nums = set()
        where = collections.Counter()
        for s in m.locals[o]:
            mm = re.match(r"^\$[xd]\.(\d+)$", s.name)
            if mm:
                nums.add(int(mm.group(1)))
                where[m.secname.get(s.shndx)] += 1
        mx = max(nums) + 1 if nums else 0
        missing = mx - len(nums)
        insecs = m.insecs.get(o, [])
        empties = 1  # .note.GNU-stack
        empties += (not where.get(".debug_ranges")) + (not where.get(".debug_loc"))
        empties += not any(x.name == ".text" for x in insecs)
        empties += bool(any(x.out == ".bss" for x in insecs) and not where.get(".bss"))
        groups = len({x.signature if isinstance(x.signature, str) else x.signature[0] for x in insecs
                      if x.signature})
        relocated = sorted(m.relocs.get(o, ()))
        dynamic = sum(1 for x in insecs if x.signature and x.out != ".text" and
                      bisect.bisect_left(relocated, x.start) != bisect.bisect_left(relocated, x.end))
        out[o] = mx + missing + empties + groups + dynamic
    return out


def load(binary, units_csv):
    st = os.stat(binary)
    us = os.stat(units_csv)
    me = os.stat(os.path.abspath(__file__))
    cache = os.path.join("build", ".cache", f"elfmodel64-arm64-{st.st_size}-{int(st.st_mtime)}-{int(us.st_mtime)}-"
                                            f"{int(me.st_mtime)}.pickle")
    try:
        with open(cache, "rb") as fh:
            m = pickle.load(fh)
        m.f = elf64.ElfFile(binary)
        return m
    except (OSError, pickle.PickleError, EOFError, AttributeError):
        pass
    m = Model(binary, units_csv)
    os.makedirs(os.path.dirname(cache), exist_ok=True)
    with open(cache, "wb") as fh:
        pickle.dump(m, fh, protocol=pickle.HIGHEST_PROTOCOL)
    m.f = elf64.ElfFile(binary)
    return m


def plan_counts(m, mins, natural):
    """{order: sections the piece must have} and {(order, input section start): index} for the sections a veneer
    names: the estimate (_model_counts), corrected at every veneer. mins: {order: sections the piece has}."""
    crt = len(counted(elf64.ElfFile(f"{PLAT}/crtbegin_so.o").sections))
    counts = _model_counts(m)
    for o in counts:
        counts[o] = max(counts[o], mins.get(o, 0))
    # ld makes a COMMON section in each object with common symbols, after its own
    commons = {c[2] for c in m.commons}
    m.placed = {}
    checks = []
    for name, site in m.veneer_names:
        bid, sid, _ = (int(x, 16) for x in re.match(r"e843419@([0-9a-f]+)_([0-9a-f]+)_([0-9a-f]+)",
                                                    name).groups())
        sec = m.owner_section(site, ".text")
        if sec is None or sec.owner != bid - 2:
            m.problems.append(f"{name}: its section isn't object {bid - 2}'s")
            continue
        checks.append((sec.owner, sid - FIRST_ID - crt, sec))
    checks.sort(key=lambda c: (c[0], c[1]))
    orders = m.orders
    fixed = -1  # objects up to here are counted at a veneer before: a later correction can't touch them
    overfull = []  # objects between veneers whose pieces have more sections than the original objects had
    for o, want, sec in checks:
        before = sum(counts[x] + (x in commons) for x in orders if x < o)
        if sec.name == ".text":
            delta = want - before
            if delta:
                # the estimate missed some sections before this object: give them to the closest object before
                # it with discarded copies (or the one before it); taken back from padding where it's over
                prev = [x for x in orders if fixed < x < o]
                if delta < 0:
                    # the estimate is further off the more discarded copies an object has, and a small object's is
                    # usually exact (a unit built from source can't have fewer than its compiled sections): from
                    # the objects with the most room first
                    while delta < 0:
                        x = max(prev, key=lambda y: (counts[y] - mins.get(y, 0), y), default=None)
                        if x is None or counts[x] <= mins.get(x, 0):
                            break
                        counts[x] -= 1
                        delta += 1
                    if delta:
                        overfull.append((prev, -delta))
                        m.problems.append(f"veneer in {o}: {-delta} sections too many before it")
                elif prev:
                    counts[prev[-1]] += delta
                else:
                    m.problems.append(f"veneer in {o}: {delta} sections missing before it")
            m.placed[o, sec.start] = 0
        else:
            idx = want - before
            m.placed[o, sec.start] = idx
            # padding goes in before it
            counts[o] = max(counts[o], mins.get(o, 0) + idx - natural.get((o, sec.start), idx))
            if not 0 <= idx < counts[o]:
                m.problems.append(f"veneer in {o} {sec.name}: section index {idx} out of 0..{counts[o]}")
        fixed = o - 1 if sec.name == ".text" else o
    for o in orders:
        if counts[o] < mins.get(o, 0):
            m.problems.append(f"{o}: estimated {counts[o]} sections, but the piece has {mins[o]}")
    return counts, m.placed, overfull


# -- writing the pieces ----------------------------------------------------------------------------------------------

class Builder:
    def __init__(self, m, comment):
        self.m = m
        self.comment = comment
        self.plain = set()  # the objects without their pools: nothing can merge into their sections
        f = m.f
        self.debug_data = {name: f.section_data(f.sec[name]) for name in DEBUG + [".debug_str"] if name in f.sec}

    def data_of(self, sec, o):
        m = self.m
        if sec.out == ".bss":
            return b""
        if sec.out == ".text":
            return bytearray(m.read_code(sec.start, sec.end - sec.start))
        return bytearray(m.f.read(sec.start, sec.end - sec.start))

    def merged_entry(self, w, sym, sym_owner, made):
        """A mapping symbol at an entry an earlier object's mergeable section has: what the original had. The piece's
        section of that class (a new one if it has none) gets the entry back, last so that nothing else moves; ld
        drops it again and maps the symbol through the merge. The object then has the section it had, whose number
        plan_counts must count (rtpng.o's "1.6.34", in pngwrite.o's strings). Returns (section, offset) or None."""
        m = self.m
        there = m.owner_section(sym.value, ".rodata")
        if there is None or not there.entsize or there.owner in self.plain:
            return None
        if there.entsize > 1:
            if (sym.value - there.start) % there.entsize:
                return None
            entry = m.f.read(sym.value, there.entsize)
        else:
            data = m.f.read(sym.value, there.end - sym.value)
            entry = data[:data.index(b"\0") + 1]
        w.merged = True
        x = next((x for s2, x in made if s2.out == ".rodata" and
                  (s2.name, s2.entsize, s2.align) == (there.name, there.entsize, there.align)), None)
        if x is None:  # the object's section of that class held only what was merged away
            flags = elfwriter.SHF_ALLOC | elfwriter.SHF_MERGE
            flags |= elfwriter.SHF_STRINGS if there.name.startswith(".rodata.str") else 0
            x = w.section(there.name, elfwriter.SHT_PROGBITS, flags, b"", align=there.align, entsize=there.entsize)
            sec = InSec(".rodata", there.name, 0, 0, sym_owner)
            sec.entsize, sec.align = there.entsize, there.align
            made.append((sec, x))
        offset = len(x.data)
        x.data = bytes(x.data) + bytes(entry)
        x.size = len(x.data)
        return x, offset

    def build(self, o, plain=False):
        """The piece of object o; plain: without its constant pools split out (fewer sections)."""
        m = self.m
        w = elfwriter.ObjectWriter(0, elf64=True, machine=E_MACHINE_AARCH64)
        made = []  # (InSec, Section)
        comdat = []  # (group Section, signature, member)
        # the object's own .text first (clang's first section), then the rest by output section and address
        secs = sorted(m.plain_sections(o) if plain else m.insecs.get(o, []),
                      key=lambda s: (ALLOC.index(s.out), s.name != ".text", s.start))
        # .text first, even an empty one: ld writes an object's local symbols when it first meets one of its sections
        texts = [s for s in secs if s.out == ".text"]
        if not any(s.name == ".text" for s in texts):
            w.section(".text", *INPUT[".text"], b"", align=4)
        for s in secs:
            if s.out == ".eh_frame":
                continue
            typ, flags = INPUT[s.out if s.out != ".text" else s.name if s.name in INPUT else ".text"]
            data = self.data_of(s, o)
            group = None
            if s.signature:
                group = w.group_section(None, GRP_COMDAT, [])
                flags |= elfwriter.SHF_GROUP
            entsize = 0
            if s.entsize:
                flags |= elfwriter.SHF_MERGE | (elfwriter.SHF_STRINGS if s.name.startswith(".rodata.str") else 0)
                entsize = s.entsize
            sec = w.section(s.name, typ, flags, bytes(data), size=s.end - s.start, align=s.align, entsize=entsize)
            if group:
                group.group[2].append(sec)
                comdat.append((group, s.signature if isinstance(s.signature, str) else s.signature[0], sec))
            made.append((s, sec))
        # .eh_frame after the code and data, as clang writes it
        eh = None
        eh_relocs = []
        fdes = m.fdes.get(o, [])
        if fdes:
            cie = m.cie[1]
            data = bytearray(cie)
            for addr, pc, body in fdes:
                pos = len(data)
                b = bytearray(body)
                struct.pack_into("<I", b, 4, pos + 4)  # CIE pointer: back to offset 0
                struct.pack_into("<i", b, 8, 0)
                tsec = next((x for s2, x in made if s2.start <= pc < s2.end and s2.out == ".text"), None)
                t2 = next((s2 for s2, x in made if s2.start <= pc < s2.end and s2.out == ".text"), None)
                eh_relocs.append((pos + 8, tsec, pc - t2.start))
                data += b
            eh = w.section(".eh_frame", *INPUT[".eh_frame"], bytes(data), align=8)
        # debug sections
        debug = {}
        for name in DEBUG:
            a, b = m.debug.get(o, {}).get(name, (None, None))
            if a is None:
                sec = w.section(name, elfwriter.SHT_PROGBITS, 0, b"")
                debug[name] = (sec, 0)
            else:
                debug[name] = (w.section(name, elfwriter.SHT_PROGBITS, 0, self.debug_data[name][a:b]), a)
        # .debug_str: the strings the unit uses, the one its mapping symbol points at first
        dstr = self.debug_data[".debug_str"]
        locals_ = m.locals.get(o, [])
        first = [s.value for s in locals_ if m.secname.get(s.shndx) == ".debug_str"]
        used = sorted(set(m.cu_strings.get(o, ())) | set(first))
        order = first[:1] + [x for x in used if x not in first[:1]]
        strings, string_at = bytearray(), {}
        for off in order:
            end = dstr.index(b"\0", off)
            string_at[off] = len(strings)
            strings += dstr[off:end + 1]
        debug[".debug_str"] = (w.section(".debug_str", elfwriter.SHT_PROGBITS, elfwriter.SHF_MERGE |
                                         elfwriter.SHF_STRINGS, bytes(strings), entsize=1), None)
        comment = w.section(".comment", elfwriter.SHT_PROGBITS, elfwriter.SHF_MERGE | elfwriter.SHF_STRINGS,
                            self.comment, entsize=1)
        w.section(".note.GNU-stack", elfwriter.SHT_PROGBITS, 0, b"")

        # local symbols, in the original's order
        for s in locals_:
            if s.type == 4:
                w.symbol(s.name, 0, 0, elfwriter.STT_FILE, elfwriter.STB_LOCAL, 0, elfwriter.SHN_ABS)
                continue
            name = m.secname.get(s.shndx)
            sec, value = None, None
            if name == ".debug_str":
                sec, value = debug[".debug_str"][0], string_at[s.value]
            elif name == ".comment":
                sec, value = comment, 0
            elif name in debug:
                sec, value = debug[name][0], s.value - debug[name][1]
            elif name == ".eh_frame":
                if eh is None:
                    m.problems.append(f"{o}: local {s.name} in .eh_frame, but no FDEs")
                    continue
                sec, value = eh, 0
            elif s.shndx == elf64.SHN_ABS:
                sec, value = elfwriter.SHN_ABS, s.value
            else:
                best = None
                for s2, x in made:
                    if s2.out != name:
                        continue
                    if s2.start <= s.value < s2.end or (s.value == s2.end and best is None and not s2.entsize):
                        best = (x, s.value - s2.start)
                        if s2.start <= s.value < s2.end:
                            break
                if best is None and name == ".rodata":
                    best = self.merged_entry(w, s, o, made)
                if best is None:
                    # a mapping symbol that isn't at an entry: keep it at that address, relative to the piece's first
                    # section there
                    cands = [(s2, x) for s2, x in made if s2.out == name and not s2.entsize]
                    if cands:
                        s2, x = cands[0]
                        best = (x, (s.value - s2.start) & 0xFFFFFFFFFFFFFFFF)
                if best is None and name in INPUT:
                    # the object has no section left there (all its constants or strings were merged into an
                    # earlier object's): an empty one, which ld places where the object's would be
                    empty = w.section(name, *INPUT[name], b"")
                    w.uses_position = True
                    made.append((InSec(name, name, m.position(name, o), m.position(name, o), o), empty))
                    best = (empty, (s.value - m.position(name, o)) & 0xFFFFFFFFFFFFFFFF)
                if best is None:
                    m.problems.append(f"{o}: local {s.name} at {s.value:#x} ({name}) has no section")
                    continue
                sec, value = best
            w.symbol(s.name, value, s.size, s.type, elfwriter.STB_LOCAL, s.other, sec)
        for _, x in made:
            w.section_symbol(x)
        # globals, sorted by name (as clang writes them)
        defs = {s.name: s for s in m.defs.get(o, [])}
        comms = {c.name: (c, a) for c, a in m.comms.get(o, [])}
        names = set(defs) | set(comms) | m.mentions.get(o, set())
        for name in sorted(names):
            s = defs.get(name)
            if name in comms:
                c, align = comms[name]
                w.symbol(name, align, c.size, elfwriter.STT_OBJECT, elfwriter.STB_GLOBAL, 0, elfwriter.SHN_COMMON)
            elif s is not None:
                sec = next((x for s2, x in made if s2.start <= s.value < s2.end), None)
                start = next((s2.start for s2, x in made if s2.start <= s.value < s2.end), None)
                if sec is None:
                    sec = next((x for s2, x in made if s2.end == s.value), None)
                    start = next((s2.start for s2, x in made if s2.end == s.value), None)
                if sec is None:
                    m.problems.append(f"{o}: global {name} at {s.value:#x} isn't in the piece")
                    w.symbol(name)
                    continue
                w.symbol(name, s.value - start, s.size, s.type, s.bind, s.other, sec)
            else:
                w.symbol(name)
        for group, signature, member in comdat:
            sym = w.by_name.get(signature)
            if sym is None:
                m.problems.append(f"{o}: COMDAT signature {signature} isn't a symbol of the piece")
                sym = w.symbol(signature)
            group.group = (sym, GRP_COMDAT, group.group[2])
        # relocations
        for addr in sorted(m.relocs.get(o, {})):
            for typ, target, addend in m.relocs[o][addr]:
                hit = next(((s2, x) for s2, x in made if s2.start <= addr < s2.end), None)
                if hit is None:
                    m.problems.append(f"{o}: relocation at {addr:#x} isn't in the piece")
                    continue
                s2, x = hit
                if target is None:
                    # against this section: R_AARCH64_RELATIVE's target, from the section's start
                    w.reloc(x, addr - s2.start, R[typ], x.symbol or w.section_symbol(x), addend - s2.start)
                else:
                    w.reloc(x, addr - s2.start, R[typ], w.by_name[target], addend)
        for off, tsec, addend in eh_relocs:
            w.reloc(eh, off, R["PREL32"], tsec.symbol, addend)
        w.made = made
        return w


def pad(w, count, placed):
    """Pad a piece with empty sections to `count` sections, first putting each section of placed {Section: index}
    at its index (its group, if it has one, just before it)."""
    for target, idx in sorted(placed.items(), key=lambda x: x[1]):
        i = w.sections.index(target) - 1
        if target.flags & elfwriter.SHF_GROUP:
            i -= 1  # its group section comes first
            idx -= 1
        if idx < i:
            raise ValueError(f"section {target.name} is at {i}, past {idx}")
        for _ in range(idx - i):
            w.sections.insert(i + 1, elfwriter.Section(0, PAD, elfwriter.SHT_PROGBITS, 0, b"", 0, 1, 0, 0, 0))
    while len(counted(w.sections)) < count:
        w.sections.append(elfwriter.Section(0, PAD, elfwriter.SHT_PROGBITS, 0, b"", 0, 1, 0, 0, 0))
    for k, sec in enumerate(w.sections):
        sec.index = k


def piece_path(m, o):
    return m.unit[o]["object"]


def clang_comment(split_root="build/arm64/split"):
    """.comment of an object the arm64 compiler writes."""
    tools = os.path.dirname(os.path.abspath(__file__))
    tmp = os.path.join(split_root, "probe")
    os.makedirs(tmp, exist_ok=True)
    src, obj = os.path.join(tmp, "probe.cpp"), os.path.join(tmp, "probe.o")
    with open(src, "w") as fh:
        fh.write("int probe(int x) { return x + 1; }\n")
    if not os.path.exists(obj) or os.path.getmtime(obj) < os.path.getmtime(src):
        subprocess.run([os.path.join(tools, "cc.sh"), "--arch", "arm64", src, obj], check=True)
    o = elf64.ElfFile(obj)
    return o.section_data(o.sec[".comment"])


def write_link_script(path, objdir, out, objs, libdirs, ld_options=(), writer="tools/split64.py",
                      standalone=False):
    """The original's link as a script: link.sh [OBJDIR [OUTPUT]] (objects relative to OBJDIR)."""
    # The standalone profile compiles the repository's OpenAL unity source into libGTASA.so.
    # Social Club is intentionally absent and OpenAL must resolve from that real compiled source,
    # never from orig/arm64's metadata-only link stub.
    excluded = {"-lSCAnd", "-lOpenAL64"} if standalone else set()
    link_libs = [lib for lib in LINK_LIBS if lib not in excluded]
    strict = ["--no-undefined"] if standalone else []
    cmd = [LD, *LD_OPTIONS, *ld_options, *strict, f"--sysroot={NDK}/platforms/android-24/arch-arm64", "-m",
           "aarch64linux", "-shared", "--eh-frame-hdr", "--hash-style=sysv", "-z", "now", "-z", "relro", "-z",
           "noexecstack", "-soname", "libGTASA.so", "-Map", "@OUT@.map", "-o", "@OUT@", f"{PLAT}/crtbegin_so.o",
           *objs, *(f"-L{d}" for d in libdirs), f"-L{PLAT}", *link_libs, "late_commons.o",
           f"{PLAT}/crtend_so.o"]
    line = " ".join(shlex.quote(c) for c in cmd).replace("@OUT@", '"$out"')
    with open(path, "w") as fh:
        fh.write(f"#!/bin/sh\n# written by {writer}\nset -e\nobjdir=$(realpath \"${{1:-{objdir}}}\")\n"
                 f"out=$(realpath -m \"${{2:-{out}}}\")\ncd \"$objdir\"\n{line}\n")
    os.chmod(path, 0o755)
    return os.path.abspath(path)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("binary")
    ap.add_argument("-o", "--out", default="build/arm64/split")
    ap.add_argument("--units", default="config/units-arm64.csv")
    ap.add_argument("--link", action="store_true")
    ap.add_argument("--compare", action="store_true")
    ap.add_argument("--ld-option", action="append", default=[])
    ap.add_argument("--diff", metavar="LIBRARY")
    ap.add_argument("--only", type=int, action="append", help="write only these objects (debugging)")
    args = ap.parse_args(argv)
    import split
    if args.diff:
        return split.compare(args.binary, args.diff)
    m = load(args.binary, args.units)
    b = Builder(m, clang_comment(args.out))
    objdir = os.path.abspath(os.path.join(args.out, "obj"))
    for root, dirs, files in os.walk(objdir):
        for fn in files:
            if fn.endswith((".o", ".obj")):
                os.remove(os.path.join(root, fn))
    objs = []
    writers = {}
    for o in m.orders:
        objs.append(piece_path(m, o))
        if args.only and o not in args.only:
            continue
        writers[o] = b.build(o)
    # where the pieces with their constant pools split out have more sections than the originals between two veneers,
    # those objects go without (their pools aren't mergeable then)
    plain = set()
    for _ in range(5):
        mins = {o: len(counted(w.sections)) for o, w in writers.items()}
        natural = {(o, s.start): w.sections.index(sec) - 1 for o, w in writers.items() for s, sec in w.made}
        problems = len(m.problems)
        counts, placed, overfull = plan_counts(m, mins, natural)
        if not overfull:
            break
        del m.problems[problems:]
        # the objects that gain the most sections from their pools go without them first
        for objects, deficit in overfull:
            gains = []
            for o in objects:
                if o in plain or o not in writers:
                    continue
                w = b.build(o, plain=True)
                gains.append((mins[o] - len(counted(w.sections)), o, w))
            for gain, o, w in sorted(gains, key=lambda g: (-g[0], g[1])):
                if deficit <= 0 or gain <= 0:
                    break
                plain.add(o)
                writers[o] = w
                deficit -= gain
        b.plain = plain
    if plain:
        print(f"{len(plain)} objects without their constant pools split out (section counts)")
        for o, w in list(writers.items()):
            if getattr(w, "uses_position", False) or getattr(w, "merged", False):
                writers[o] = b.build(o, plain=o in plain)
    for o, w in writers.items():
        targets = {sec: placed[o, s.start] for s, sec in w.made if (o, s.start) in placed and s.name != ".text"}
        pad(w, counts[o], targets)
        rel = piece_path(m, o)
        os.makedirs(os.path.join(objdir, os.path.dirname(rel)), exist_ok=True)
        w.write(os.path.join(objdir, rel))
    late = elfwriter.ObjectWriter(0, elf64=True, machine=E_MACHINE_AARCH64)
    for c, align, o, is_late in m.commons:
        if is_late:
            late.symbol(c.name, align, c.size, elfwriter.STT_OBJECT, elfwriter.STB_GLOBAL, 0, elfwriter.SHN_COMMON)
    late.write(os.path.join(objdir, "late_commons.o"))
    print(f"wrote {len(objs)} objects to {objdir}")
    for p in m.problems[:40]:
        print("  " + p)
    if len(m.problems) > 40:
        print(f"  ... {len(m.problems) - 40} more problems")
    out = os.path.abspath(os.path.join(args.out, "libGTASA.so"))
    link_sh = write_link_script(os.path.join(args.out, "link.sh"), objdir, out, objs,
                                [os.path.abspath(os.path.dirname(args.binary))], args.ld_option)
    if not args.link:
        return 0
    r = subprocess.run([link_sh], capture_output=True, text=True)
    if r.returncode:
        print("link failed:\n" + r.stderr[:4000])
        return 1
    if r.stderr:
        print(r.stderr[:2000])
    print(f"linked {out}")
    if args.compare:
        return split.compare(args.binary, out)
    return 0


if __name__ == "__main__":
    sys.exit(main())

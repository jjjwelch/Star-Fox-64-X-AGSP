"""A reader for 32-bit little-endian x86 ELF relocatable objects (what
tinycc and zig/gcc write with -c), presenting the interface tools/xbox/coff.py
does, so tools/xbox/build_assets.py's Placed can lay them out. Data objects
only: the one relocation kind they carry is R_386_32 (and R_386_NONE)."""
import struct

IMAGE_SYM_ABSOLUTE = -1
IMAGE_REL_I386_DIR32 = 1       # R_386_32
IMAGE_REL_I386_ABSOLUTE = 0    # R_386_NONE

SHT_PROGBITS, SHT_SYMTAB, SHT_STRTAB, SHT_RELA, SHT_NOBITS, SHT_REL = 1, 2, 3, 4, 8, 9
SHF_WRITE, SHF_ALLOC, SHF_EXEC = 1, 2, 4
SHN_UNDEF, SHN_ABS, SHN_COMMON = 0, 0xFFF1, 0xFFF2
STB_GLOBAL, STB_WEAK = 1, 2


class Section(object):
    def __init__(self, index, name, flags, data, relocs, size, align, is_bss, is_code, alloc):
        self.index = index
        self.name = name
        self.flags = flags
        self.data = data
        self.relocs = relocs
        self.size = size
        self.align = max(1, align)
        self.is_bss = is_bss
        self.is_code = is_code
        self.alloc = alloc

    @property
    def is_dropped(self):
        return (not self.alloc or self.name.startswith((".eh_frame", ".note", ".comment", ".debug", ".stab"))
                or self.name == ".llvm_addrsig")


class Symbol(object):
    def __init__(self, index, name, value, section, bind, typ):
        self.index = index
        self.name = name
        self.value = value
        self.section = section
        self.bind = bind
        self.type = typ

    @property
    def is_global_def(self):
        return self.bind in (STB_GLOBAL, STB_WEAK) and self.section > 0


class CoffObject(object):
    def __init__(self, path):
        d = open(path, "rb").read()
        if d[:4] != b"\x7fELF" or d[4] != 1 or d[5] != 1:
            raise ValueError("%s: not a 32-bit little-endian ELF object" % path)
        (_t, machine, _v, _e, _ph, shoff, _fl, _eh, _phs, _phn, shentsize, shnum,
         shstrndx) = struct.unpack_from("<HHIIIIIHHHHHH", d, 16)
        if machine != 3:
            raise ValueError("%s: not an i386 object (machine %d)" % (path, machine))
        raw = []
        for i in range(shnum):
            raw.append(struct.unpack_from("<IIIIIIIIII", d, shoff + i * shentsize))
        # (name, type, flags, addr, offset, size, link, info, align, entsize)
        strs = raw[shstrndx]

        def cstr(base, off):
            s = base + off
            return d[s:d.index(b"\0", s)].decode("ascii", "replace")

        names = [cstr(strs[4], r[0]) for r in raw]
        self.sections = []
        relmap = {}
        symtab = None
        for i, r in enumerate(raw):
            if r[1] == SHT_SYMTAB:
                symtab = (i, r)
            if r[1] in (SHT_REL, SHT_RELA):
                relmap.setdefault(r[7], []).append((i, r))
        for i, r in enumerate(raw):
            nm, typ, flags, _a, off, size, _l, _info, align, _es = r
            if typ not in (SHT_PROGBITS, SHT_NOBITS):
                sec = Section(i, names[i], flags, None, [], 0, 1, False, False, False)
            else:
                alloc = bool(flags & SHF_ALLOC)
                bss = typ == SHT_NOBITS
                sec = Section(i, names[i], flags, None if bss else d[off:off + size], [], size,
                              align, bss, bool(flags & SHF_EXEC), alloc)
            self.sections.append(sec)
        # relocations
        for target, lst in relmap.items():
            for (ri, r) in lst:
                _n, typ, _f, _a, off, size, _l, _info, _al, ent = r
                for k in range(size // ent):
                    o, info = struct.unpack_from("<II", d, off + k * ent)
                    add = struct.unpack_from("<i", d, off + k * ent + 8)[0] if typ == SHT_RELA else None
                    rt, si = info & 0xFF, info >> 8
                    if rt not in (0, 1):
                        raise SystemExit("elf32: %s: relocation type %d is not one data can carry" % (path, rt))
                    self.sections[target].relocs.append((o, si, rt))
                    if add is not None and self.sections[target].data is not None:
                        d2 = bytearray(self.sections[target].data)
                        struct.pack_into("<I", d2, o, add & 0xFFFFFFFF)
                        self.sections[target].data = bytes(d2)
        # symbols
        self.symbols = {}
        self.symlist = []
        if symtab is not None:
            _i, r = symtab
            strbase = raw[r[6]][4]
            for k in range(r[5] // 16):
                nm, val, sz, info, other, shndx = struct.unpack_from("<IIIBBH", d, r[4] + k * 16)
                sec = shndx
                if shndx == SHN_ABS:
                    sec = IMAGE_SYM_ABSOLUTE
                elif shndx >= 0xFF00:
                    sec = 0                    # COMMON etc. -- not in data objects
                s = Symbol(k, cstr(strbase, nm) if nm else "", val, sec, info >> 4, info & 0xF)
                self.symbols[k] = s
                self.symlist.append(s)
        # a section's number in a symbol is its ELF index (0 = undefined); the
        # sections list above is 0-based by that index, with index 0 the null one
        self.sections = [s for s in self.sections]

    def section(self, number):
        return self.sections[number]

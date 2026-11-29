#!/usr/bin/env python3
"""Asset segments for the ARM console build: tools/xbox/build_assets.py with
zig cc as the (x86, 32-bit) compiler -- the data layout is the game's own
structs at i386 sizes, as for the Xbox -- writing Platform/arm/gen/.

Environment (the Windows converter sets these; they default to this tree):
  SF64_DATA_DIR  where the .bin files go (default data/sf_data)
  SF64_GEN_DIR   where asset_symbols.c and seg_sizes.h go (default Platform/arm/gen)
  SF64_OBJ_DIR   scratch objects
  SF64_CC        a compile command prefix, e.g. "tcc.exe -B..." (ELF objects, via
                 elf32.py); default: python -m ziglang cc -target x86-windows-gnu (COFF)
"""
import os, sys, shlex, subprocess, re

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(ROOT, "tools", "xbox"))
sys.path.insert(0, HERE)
import xbconfig                      # noqa: E402
import build_assets as ba            # noqa: E402

COMMON = ["-std=gnu17", "-ffp-contract=off", "-fno-strict-aliasing", "-fwrapv", "-fno-common",
          "-fno-zero-initialized-in-bss", "-O0", "-fno-asynchronous-unwind-tables", "-fno-stack-protector", "-mno-ms-bitfields", "-msse", "-mfpmath=sse",
          "-Wno-int-conversion", "-Wno-incompatible-pointer-types", "-Wno-implicit-function-declaration",
          "-w", "-U_WIN32", "-U_WIN64", "-U__MINGW32__"]


def compile_command(src, obj, extra=()):
    cc = os.environ.get("SF64_CC")
    ccv = [cc] if cc and os.path.isfile(cc) else (shlex.split(cc) if cc else [])
    if ccv and "tcc" in os.path.basename(ccv[0]).lower():
        # TinyCC (the Windows converter's compiler): i386 ELF objects; its own headers
        # stand in for the C library's. TARGET_ARM keeps the game's headers off <xmmintrin.h>.
        td = os.environ["SF64_TCC_DIR"]
        cmd = ccv + ["-nostdinc", "-B", td, "-I", os.path.join(td, "include"),
                                 "-I", os.path.join(td, "sysinc")]
        for p in xbconfig.INCLUDE_PATHS:
            cmd += ["-I", os.path.join(ROOT, p)]
        cmd += ["-DTARGET_ARM=1"] + ["-D" + d for d in xbconfig.DEFINES] + ["-w", "-c", src, "-o", obj]
        return cmd
    if cc:
        cmd = ccv
    else:
        cmd = [sys.executable, "-m", "ziglang", "cc", "-target", "x86-linux-gnu"]
    for p in xbconfig.INCLUDE_PATHS:
        cmd += ["-I", os.path.join(ROOT, p)]
    cmd += ["-D" + d for d in xbconfig.DEFINES]
    cmd += COMMON + list(extra)
    cmd += ["-c", src, "-o", obj]
    return cmd


xbconfig.compile_command = compile_command
ba.OBJ_DIR = os.environ.get("SF64_OBJ_DIR", os.path.join(ROOT, "build", "arm_assets"))
ba.DATA_DIR = os.environ.get("SF64_DATA_DIR", os.path.join(ROOT, "data", "sf_data"))
ba.GEN_DIR = os.environ.get("SF64_GEN_DIR", os.path.join(ROOT, "Platform", "arm", "gen"))

# The radio messages (src/dc/ast_radio.c) and the AICA sample table are made
# from the ROM too, so the program itself must not hold them: they are laid out
# as one more segment, "extra", at 0x10000000, which xbox_segments.c loads.
EXTRA = "ast_extra"
ba.SEGMENTS.append((EXTRA, 0x10, "extra.bin"))
ba.ASSET_ELFS.append(EXTRA)
_orig_compile_one = ba.compile_one


def compile_one(name):
    if name != EXTRA:
        return _orig_compile_one(name)
    os.makedirs(ba.OBJ_DIR, exist_ok=True)
    src = os.path.join(ba.OBJ_DIR, EXTRA + ".c")
    with open(src, "w") as f:
        f.write('#include "src/dc/ast_radio.c"\n#include "src/audio/aica_sample_table.c"\n')
    obj = os.path.join(ba.OBJ_DIR, EXTRA + ".obj")
    if os.path.exists(obj):
        os.remove(obj)
    r = subprocess.run(compile_command(src, obj, xbconfig.ASSET_FLAGS), cwd=ROOT,
                       capture_output=True, text=True, encoding="utf-8", errors="replace")
    return (name, r.stderr[-4000:]) if r.returncode else (name, None)


ba.compile_one = compile_one

import elf32
ba.coff = elf32               # ELF REL objects (tinycc, zig) read by the same Placed

ba.main()

# the size of the extra segment, for xbox_segments.c
sz = os.path.getsize(os.path.join(ba.DATA_DIR, "extra.bin"))
p = os.path.join(ba.GEN_DIR, "seg_sizes.h")
t = open(p).read()
if "ARM_EXTRA_SIZE" not in t:
    t = t.replace("#endif", "#define ARM_EXTRA_SIZE 0x%06x\n\n#endif" % sz)
    open(p, "w").write(t)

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
    if cc:
        cmd = shlex.split(cc)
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

import elf32
ba.coff = elf32               # ELF REL objects (tinycc, zig) read by the same Placed

ba.main()


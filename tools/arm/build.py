#!/usr/bin/env python3
"""Build the ARM console port with zig cc.

    python3 tools/arm/build.py [--jobs N] [--check] [--sdl DIR]

Output: build/arm/sf64.arm (glibc 2.29, hard-float, Cortex-A7). Needs
`pip install ziglang`, a static SDL2 built for ARM (see tools/arm/README)
and data/ made from the ROM (Platform/arm/gen/ from build_assets)."""
import argparse, json, os, subprocess, sys, shutil, hashlib
from concurrent.futures import ThreadPoolExecutor

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
TARGET = "arm-linux-gnueabihf.2.29"
ZIG = [sys.executable, "-m", "ziglang", "cc", "-target", TARGET, "-mcpu=cortex_a7"]

SWAP = {  # upstream Xbox file -> ARM replacement
    "Platform/xbox/pvr_xbox.c": "Platform/arm/gpu_draw_arm.c",
    "src/gfx/gfx_pvr.c": "Platform/arm/gfx_arm.c",
    "Platform/xbox/kos_maple_xbox.c": "Platform/arm/kos_maple_arm.c",
    "Platform/xbox/aica/aica_mixer_xbox.c": "Platform/arm/aica_mixer_arm.c",
    "Platform/xbox/xbox_main.c": "Platform/arm/arm_main.c",
}
ROM_DERIVED = ("src/dc/ast_radio.c", "src/audio/aica_sample_table.c")
EXTRA = ["Platform/arm/winshim.c", "Platform/arm/arm_video.c", "Platform/arm/arm_window.c", "Platform/arm/gl_shim.c", "Platform/arm/drm_shim.c", "Platform/arm/tex_hd.c"]

DEFS = ["TARGET_XBOX=1", "TARGET_ARM=1", "COMPILER_GCC", "NON_MATCHING=1", "AVOID_UB=1", "GBI_FLOATS",
        "VERSION_US=1", "_MIPS_SZLONG=32", "F3DEX_GBI", "LANGUAGE_C", "_LANGUAGE_C",
        "BUILD_VERSION=VERSION_H", "NDEBUG", "__BEGIN_DECLS=", "__END_DECLS=", "_GNU_SOURCE"]
CFLAGS = ["-std=gnu17", "-O2", "-g1", "-ffp-contract=off", "-fno-strict-aliasing", "-fwrapv", "-fsigned-char",
          "-fcommon", "-mfloat-abi=hard", "-mfpu=neon-vfpv4",
          "-Wno-int-conversion", "-Wno-incompatible-pointer-types", "-Wno-implicit-function-declaration",
          "-Wno-unused-variable", "-Wno-parentheses", "-Wno-missing-braces", "-Wno-switch",
          "-Wno-unknown-pragmas", "-Wno-pragma-pack", "-Wno-macro-redefined", "-Wno-int-to-pointer-cast",
          "-Wno-pointer-to-int-cast", "-Wno-error", "-w"]


def sources():
    j = json.load(open(os.path.join(ROOT, "rxdk.project.json")))
    srcs = j["configurations"]["Release"]["sources"]
    out = []
    for s in srcs:
        if s == "Platform/xbox/gen/asset_symbols.c":
            s = "Platform/arm/gen/asset_symbols.c"
        if s in ROM_DERIVED:
            continue            # the converter lays these out from the ROM (extra.bin)
        out.append(SWAP.get(s, s))
    return out + EXTRA


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--jobs", type=int, default=os.cpu_count() or 2)
    ap.add_argument("--check", action="store_true", help="compile only, list errors")
    ap.add_argument("--sdl", default=os.environ.get("SF64_SDL", os.path.expanduser("~/arm/sdl")))
    ap.add_argument("--out", default=os.path.join(ROOT, "build", "arm"))
    a = ap.parse_args()
    obj = os.path.join(a.out, "obj")
    os.makedirs(obj, exist_ok=True)
    inc = ["Platform/xbox", "include", ".", "src/audio", "src/gfx", a.sdl, "Platform/arm", "Platform/arm/gl"]
    base = ZIG + CFLAGS + ["-D" + d for d in DEFS] + ["-I" + os.path.join(ROOT, i) if not os.path.isabs(i) else "-I" + i for i in inc]
    base += ["-include", os.path.join(ROOT, "Platform/arm/pre.h")]
    srcs = sources()
    for s in srcs:
        if not os.path.isfile(os.path.join(ROOT, s)):
            print("missing:", s)

    def comp(s):
        o = os.path.join(obj, s.replace("/", "__") + ".o")
        src = os.path.join(ROOT, s)
        if not os.path.isfile(src):
            return s, 1, "missing"
        # rebuild when the source or any header newer (cheap: source only + pre.h)
        r = subprocess.run(base + ["-c", src, "-o", o], capture_output=True, text=True, cwd=ROOT)
        return s, r.returncode, r.stderr

    bad = 0
    with ThreadPoolExecutor(a.jobs) as ex:
        for s, rc, err in ex.map(comp, srcs):
            if rc:
                bad += 1
                print("FAIL", s)
                print("\n".join(err.splitlines()[:12]))
    print("compiled %d, failed %d" % (len(srcs) - bad, bad))
    if bad or a.check:
        sys.exit(1 if bad else 0)
    exe = os.path.join(a.out, "sf64.arm")
    objs = [os.path.join(obj, s.replace("/", "__") + ".o") for s in srcs]
    extra = sorted(glob_asset_objs(a.out))
    # SDL's KMS/DRM driver calls libdrm, gbm and EGL; on the console all of those come from
    # libmali.so.1. The program names it as a library it needs; for the link, a stand-in of
    # that name exports whatever the first link found undefined (the real one is used at run time).
    stub = os.path.join(a.out, "stub")
    os.makedirs(stub, exist_ok=True)

    def link(names):
        with open(os.path.join(stub, "stub.c"), "w") as f:
            f.write("int sf64_mali_stub;\n" + "".join("void %s(void){}\n" % n for n in names))
        r0 = subprocess.run(ZIG + ["-shared", "-Wl,-soname,libmali.so.1", "-o", os.path.join(stub, "libmali.so.1"),
                                   os.path.join(stub, "stub.c")], capture_output=True, text=True)
        if r0.returncode:
            sys.stdout.write(r0.stderr)
            sys.exit(1)
        c = ZIG + ["-o", exe] + objs + extra + [os.path.join(a.sdl, "libSDL2.a"),
               "-Wl,--image-base=0x20000000", "-Wl,--wrap=fopen", "-L" + stub, "-Wl,--no-as-needed", "-l:libmali.so.1",
               "-lm", "-lpthread", "-ldl", "-lrt"]
        return subprocess.run(c, capture_output=True, text=True)

    import re
    r = link([])
    if r.returncode:
        names = sorted(set(re.findall(r"undefined symbol: (\w+)", r.stderr)))
        if names and all(re.match(r"(drm|gbm_|egl|EGL)", n) for n in names):
            print("libmali provides:", " ".join(names))
            r = link(names)
    sys.stdout.write("\n".join(r.stderr.splitlines()[:40]) + "\n")
    if r.returncode:
        sys.exit(1)
    print("linked", exe, os.path.getsize(exe))


def glob_asset_objs(out):
    return []


if __name__ == "__main__":
    main()

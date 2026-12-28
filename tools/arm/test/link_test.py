#!/usr/bin/env python3
"""link_test.py BUILD_DIR OUT -- the console program with an off-screen Mesa context instead of SDL's video half (testsdl.c, testgame.c), from the
objects of build.py --out BUILD_DIR, for qemu-arm. The EGL headers come from KHR (an SDL source's src/video/khronos)."""
import os, re, subprocess, sys
HERE = os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0, os.path.dirname(HERE))
import build as B
D, out = sys.argv[1:3]; W = os.path.join(D, "test"); os.makedirs(W, exist_ok=True); SDL = os.environ.get("SF64_SDL", os.path.expanduser("~/arm/sdl"))
inc = ["Platform/xbox", "include", ".", "src/audio", "src/gfx", SDL, "Platform/arm", "Platform/arm/gl"]
base = B.ZIG + B.CFLAGS + ["-D" + d for d in B.DEFS] + ["-I" + i if os.path.isabs(i) else "-I" + os.path.join(B.ROOT, i) for i in inc] + ["-include", os.path.join(B.ROOT, "Platform/arm/pre.h")]
def cc(n, extra=[]):
    o = os.path.join(W, n + ".o"); subprocess.check_call(base[:len(B.ZIG)] + extra + base[len(B.ZIG):] + ["-c", os.path.join(HERE, n + ".c"), "-o", o], cwd=B.ROOT); return o
src = open(os.path.join(HERE, "testsdl.c")).read()
sdl = sum([["--redefine-sym", "SDL_%s=TS_%s" % (n, n)] for n in sorted(set(re.findall(r"\bTS_(\w+)\(", src)))], [])
objs = [cc("testsdl", ["-I", os.environ.get("KHR", "/tmp/sdl2/src/video/khronos")]), cc("testgame")]
for s in B.sources():
    b = s.replace("/", "__") + ".o"; o = os.path.join(D, "obj", b); red = []
    if re.search(r"arm_video|arm_window|kos_maple|drm_shim|gl_shim|hold_screen|arm_main", b): red = list(sdl)
    if "hold_screen" in b: red[red.index("SDL_GL_SwapWindow=TS_GL_SwapWindow")] = "SDL_GL_SwapWindow=T_no_swap"
    if "sys_main" in b: red = ["--redefine-sym", "Game_Update=T_Game_Update"]
    if "fox_game.c" in b: red = ["--redefine-sym", "Timer_CreateTask=T_Timer_CreateTask"]
    if re.search(r"fox_radio\.c|fox_map\.c", b): red = sum([["--redefine-sym", "%s=T_%s" % (n, n)] for n in ("Audio_PlayVoice", "Audio_GetCurrentVoice", "Audio_GetCurrentVoiceStatus")], [])
    if "sys_math" in b: red = ["--redefine-sym", "osGetTime=T_osGetTime"]
    if "kos_extra_xbox" in b: red = ["--redefine-sym", "D3DDevice_BlockUntilVerticalBlank=T_VerticalBlank"]
    if red: n = os.path.join(W, b); subprocess.check_call(["arm-linux-gnueabihf-objcopy"] + red + [o, n]); o = n
    objs.append(o)
r = subprocess.run(B.ZIG + ["-o", out] + objs + [os.path.join(SDL, "libSDL2.a"), "-Wl,--image-base=0x20000000", "-Wl,--wrap=fopen", "-L" + os.path.join(D, "stub"), "-Wl,--no-as-needed", "-l:libmali.so.1", "-lm", "-lpthread", "-ldl", "-lrt"], capture_output=True, text=True)
if r.returncode: print(r.stderr[-4000:]); sys.exit(1)
print("linked", out)

# The console (RK3036) build

`Platform/arm` and `tools/arm`: Star Fox 64 X as a native `.arm` program for the AGSP console (2x Cortex-A7 at 1.2 GHz, Mali-400, SDL2 on
KMS/DRM, glibc 2.29). It shares the game, the KallistiOS layer and the options menu with the Xbox port (`TARGET_XBOX` and `TARGET_ARM` are both
set); what the Xbox port does with Direct3D, DirectSound and XInput is done here natively. Changes to shared files are marked `ARM:`.

    python3 tools/arm/build.py --sdl DIR        # build/arm/sf64.arm; needs `pip install ziglang` and a static SDL2 for ARM

## Drawing

| File | |
| --- | --- |
| `src/gfx/gfx_retro_dc.c` | the display-list interpreter; its vertex and triangle halves have ARM versions (`arm_vertices`, `gfx_sp_tri1`) |
| `Platform/arm/gfx_arm.c` | in place of `gfx_pvr.c`: materials, textures, depth, the picture's description (`gpu_arm.h`) |
| `Platform/arm/gpu_draw_arm.c` | draws it with OpenGL ES 2, on a thread of its own |
| `Platform/arm/arm_window.c` | the window, the LOADING picture, and the way out: the screen is held until RetroArch has its own picture up |

There is no PowerVR in between: no texture memory, no twiddling, no polygon headers, no lists of vertices per triangle.

* A loaded vertex is transformed and lit with NEON, stays in clip space (nothing is divided) and is written into the picture once per state it is
  drawn with; triangles are indices. Back faces are told from the corners' determinant.
* The combiner is still evaluated per vertex as the Dreamcast port does (`pvr_cc_prepare` / `pvr_eval_combiner_fast`), with a NEON evaluator; the
  shaders do the texture, the offset colour, the fog and the alpha test, each only where a draw needs it (`gpu_programs.inc`: the ones the game
  asks for, built at the start; `sf64.log` names any that is met later).
* Depth: the interpreter's z runs from 3e-5 (backdrops) over the scene to the thousands (2D layers). It is mapped in four straight pieces
  (`gGpuDepthZ`), and a triangle across an edge is cut there, so depth is exact everywhere.
* Opaque and cutout triangles are grouped by material and drawn near to far wherever depth settles the result; what has to keep its place (the
  ground, which isn't depth-tested) does. Blended ones come in the N64's order, or sorted with SORT TRANSLUCENCY.
* The trails (Andross, the menus, boosting into a warp) are the N64's: it doesn't clear its frame buffer but fills it with the background's colour,
  `gBlurAlpha` of it. `gfx_arm_over` does that on the graphics chip with the last picture, with the N64's own values; nothing is read back.
* Straight to the screen at 1280x720, cleared first and with the depth thrown away, which is what a tiled chip likes.

## Pace

`arm_video.c`: the game's vertical blanks come from the clock, moved into step with the display's (`arm_display_beat`). Steps last `gVIsPerFrame`
blanks (`arm_pace`); one that took too long is made up for, and where a step's time is over before its picture is begun it goes without one
(`arm_step_late`), so the game and its music keep their speed. 60 fps (`xbox_interp.c`) is on by default here. Every ten seconds `sf64.log` gets a
line with pictures a second and where the time went.

## Sound

`aica_mixer_arm.c` mixes the 64 voices a hundred samples at a time with NEON into ALSA. It gives the same samples as the one that played the chip
sample by sample: `tools/arm/test/mixtest.c` compares them. Samples too long for a channel (the narration, long speeches) are written into a ring
in sound RAM as they play (`src/audio/aica_synth.c`), by where the mixer says the voice is: it mixes in bursts, when the device has room, so the
clock is no guide (what was still to be played was written over, an echo).

## Testing without the console

`tools/arm/test/link_test.py BUILD OUT` links the program with an off-screen Mesa display for qemu-arm. The environment says what happens: any level,
state or checkpoint, made-up pads, the options, which pictures are saved (see the top of `testsdl.c`). Without `SB_PACE` a run is the same every
time, picture for picture (with `keepspeed=0 renderthread=0` in `sf64.ini`), so two builds can be compared.

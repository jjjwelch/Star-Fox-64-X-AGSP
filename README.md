# Star Fox 64 for the AGSP console

A native ARM version of *Star Fox 64* (N64, 1997) for the AGSP, an RK3036 retro console (two Cortex-A7 cores at 1.2 GHz, Mali-400 graphics, 32-bit ARM Linux). It is the game's own code compiled for the console, with its own drawing and sound. It is not an emulator.

**Status:** finished, tested on the console, and in the AGSP Game Tool.

The console port is on the [`agsp-arm-port`](https://github.com/jjjwelch/Star-Fox-64-X-AGSP/tree/agsp-arm-port) branch. The default branch is the project it was made from.

## You need your own ROM

The **US v1.1** (Rev 1) release, `.z64`, SHA-1 `f7475fb11e7e6830f82883412638e8390791ab87`. No game data is in this repository.

## What it does

* The whole game: story mode, training, and versus for up to four players
* Drawn at 1280x720, with a widescreen mode
* A 60 fps mode, which goes back to 30 by itself where that is too much
* When a picture takes too long the game leaves one out and keeps its speed
* A menu on **Select**: widescreen, 60 fps, volume, cheats and extras

## Getting it onto the console

The [AGSP Game Tool](https://github.com/jjjwelch/AGSPGameTool) (Windows) makes the finished game folder from your ROM. Copy it to `Games/Native/` on the SD card and start it from the Native Launcher.

## Controls

| Game | Standard / PlayStation pad | The console's own joystick |
| --- | --- | --- |
| A: shoot | A / Cross | A |
| B: bomb | X / Square | B |
| Z | L2 or R2 | Select |
| L, R | L1, R1 | Menu, Trigger (the bumpers) |
| C buttons | right stick; also D-pad up and right, Y / Triangle (left), B / Circle (down) | |
| Fly | left stick | stick |
| The port's menu | Back / Share | |

Player 1 is the first pad that is plugged in or paired; the console's own joystick comes after those. Any button can be moved on the
[AGSP Game Tool](https://github.com/jjjwelch/AGSPGameTool)'s Controls tab, which writes a `buttons.txt` next to the game. Hold **Home** (the PS button) for about a second to leave.

## Settings

`sf64.ini` next to the game: `renderheight` (720), `renderwidth`, `keepspeed`, `filter` and more, explained in the [README that comes with the game](https://github.com/jjjwelch/Star-Fox-64-X-AGSP/blob/agsp-arm-port/tools/arm/package/README.txt).

## How it is put together

The Dreamcast version's graphics and sound chips are no longer imitated. In [`Platform/arm`](https://github.com/jjjwelch/Star-Fox-64-X-AGSP/tree/agsp-arm-port/Platform/arm), `gfx_arm.c` turns the game's display lists into vertices and materials, `gpu_draw_arm.c` draws them with OpenGL ES 2 on a thread of its own, and `aica_mixer_arm.c` mixes the sound with NEON. [`tools/arm/test`](https://github.com/jjjwelch/Star-Fox-64-X-AGSP/tree/agsp-arm-port/tools/arm/test) runs the game on a PC under qemu.

## Building

```
python3 tools/arm/build.py           # build/arm/sf64.arm
```

It needs `data/` made from your ROM first (see README.xbox.md, or let the Game Tool do it). The compiler is `pip install ziglang`; the static SDL2 all these ports use is built by [`build_sdl.sh`](https://github.com/jjjwelch/Diddy-Kong-Racing-X-AGSP/blob/agsp-arm-port/tools/arm/build_sdl.sh).

## Where it comes from

[Star-Fox-64-X](https://github.com/Team-Resurgent/Star-Fox-64-X) by Team Resurgent, made from [sf64-dc](https://github.com/jnmartin84/sf64-dc), jnmartin84's Dreamcast port of the [Star Fox 64 decompilation](https://github.com/sonicdcer/sf64).

The original README, about the Xbox version, is kept as [README.xbox.md](README.xbox.md), and the Dreamcast one as [README.dreamcast.md](README.dreamcast.md).

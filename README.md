# Force Unleashed PC Port

An unofficial, work-in-progress native Windows port of **Star Wars: The Force Unleashed** for the PSP (ULES00981, Europe), made by static recompilation. It reuses the translator and runtime of the Lethal Alliance PC port.

**No game files are included, and none will ever be provided. Bring your own copy.**

## How it works

`psp2c.py` reads the game's own program, `PSP_GAME/SYSDIR/BOOT.BIN` (the unencrypted copy of `EBOOT.BIN` that is on the disc), straight out of **your** ISO and translates its MIPS (Allegrex) code into C, one C function per game function. The `runtime/` folder is the C code that stands in for the PSP: its system calls (threads, files, memory), the screen, the controls, the sound, the movies and the GE graphics chip. The Zig C compiler then builds that into a Windows program on your PC.

The game's files are read straight from the ISO while it plays, so nothing has to be extracted.

When the game reaches code that wasn't translated yet, the program saves the address (`native_learned.txt`) and closes. The launcher translates that too, builds again and starts the game again. So the port keeps learning the game's code as it is played.

## What you need

- Your own dump of the game as an ISO (ULES00981, Europe).
- Python 3.12 or newer.
- Zig, for the C compiler: `winget install zig.zig`
- A 64-bit Windows PC, best with an x86-64-v3 processor (AVX2 and FMA).

## Building and playing

Put this folder, as `ForceUnleashedPC_update`, next to your ISO. Then run:

```
python ForceUnleashedPC_update\launcher.py
```

The launcher builds the game and starts it, and builds again by itself whenever the game learns new code. `--build` only builds, and `--clean` builds everything again from scratch.

`menu.c` is a start menu laid out like the Battlefront III PC launcher (LAUNCH, settings, controls, controller support), with settings (picture size and shape, smooth textures, full screen, language) that starts the launcher. Its first lines show how to build it.

**Playtesting:** `unlock_all=1` in `native_settings.txt` opens every character, arena, mission, costume, hilt, crystal, Force power and combo, and turns MULTIPLAYER in the main menu into ALL LEVELS, a list that starts any story level (`runtime/unlock.c`). The pause menu gets *Warp Points* (one press up from OPTIONS): each press jumps to the next place in the level. The bonus missions are under FORCE UNLEASHED: move left on *Scenario* to Historic Mission, then choose the *Location*.

**Waiting less:** `skip_intro=1` skips the logo movies and `fast_loading=1` shortens the loading screens. Both are on unless you set them to 0.

## Features

- Keyboard, Xbox-style controllers (XInput), and PlayStation controllers read directly, no Steam needed: the DualSense (PS5, also the Edge) and the DualShock 4 (PS4), by USB or Bluetooth. Buttons map one to one: Cross, Circle, Square, Triangle; L1 or L2 = L; R1 or R2 = R; Options = START; Create/Share = SELECT; d-pad and left stick. On an Xbox pad: A = Cross, B = Circle, X = Square, Y = Triangle, LB/LT = L, RB/RT = R, Start = START, Back = SELECT.
- Low-latency input polling and an unqueued Direct3D present path.
- Up to 4 times the PSP's resolution, 16:9 widescreen, smooth textures and full screen. Drawn with Direct3D 11 WARP on the processor, never on the graphics card.
- Optional local high-resolution texture replacements. The port reads 24-bit or 32-bit BMPs from `textures/` next to the game. Each file is named after a fingerprint of the original texture's pixels, so it only replaces that exact texture. The files are made from your own ISO and are not included here.
- The game's movies with their sound.
- F12 saves a bug report (a screenshot, every picture buffer and the list of what was drawn) into `bug_reports`.

### Make a local texture pack

In PowerShell, set `NATIVE_DUMP_TEX=all` before launching the game to save textures as they are used into `textures_dump/`. Play through the areas you want to cover, then run:

```
$env:NATIVE_DUMP_TEX = "all"
python ForceUnleashedPC_update\launcher.py
python -m pip install Pillow
python ForceUnleashedPC_update\tools\upscale_textures.py --scale 2
```

The tool writes 2x BMPs to `textures/`, where the runtime finds them on the next launch. Use `--scale 3` or `--scale 4` for larger replacements. Lanczos upscaling smooths the PSP source and does not invent new artwork detail; you can replace any BMP with your own enhanced image while keeping its filename. Texture dumps and packs stay beside your game and are made from your own ISO.

## Older processors

Processors without AVX2 (Intel Core before the 4th generation, AMD before 2015) get a build for any 64-bit processor automatically. `build.py --cpu baseline` or `--cpu v3` chooses by hand.

## Credits

- The start menu's layout (side bar, LAUNCH button, controller hints) and the release layout (one exe to download, README.txt, CHANGELOG.txt and VERSION.txt beside it) and the 0.x.y version
  numbers follow **xbenjames**' Star Wars Battlefront III PC port: https://github.com/xbenjames/SWBF3-PC
  No code from it is used here.
- The PPSSPP emulator project: the documentation of the PSP hardware and its system calls.
- Zig (the C compiler that builds the game on your PC) and PyInstaller (which packs the launcher into an exe).

## Legal

This is an unofficial fan project. It is not affiliated with, endorsed by or sponsored by Lucasfilm, LucasArts, Disney, Sony or any other rights holder. Star Wars and all related names and marks belong to their owners. PSP is a trademark of Sony Interactive Entertainment.

This repository holds only original source code: the translator, the runtime, the launcher and the start menu. It contains no game code, no game data and no assets from the game, and it gives no way to get them. To use it, you must own the game and dump it from your own UMD yourself. Do not ask for game files, and do not share them in this repository's issues or pull requests.

The port is provided as it is, with no warranty of any kind.

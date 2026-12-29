<p align="center"><img src="docs/banner.svg" alt="The Force Unleashed, from the PSP to Windows" width="100%"></p>

<p align="center">
  <a href="https://github.com/philippberk3l-ops/force-unleashed-psp-pc-port/releases/latest"><img src="https://img.shields.io/github/v/release/philippberk3l-ops/force-unleashed-psp-pc-port?label=latest%20version&color=2f81f7" alt="Latest version"></a>
  <a href="https://github.com/philippberk3l-ops/force-unleashed-psp-pc-port/releases"><img src="https://img.shields.io/github/downloads/philippberk3l-ops/force-unleashed-psp-pc-port/total?label=downloads&color=2ea043" alt="Total downloads"></a>
  <img src="https://img.shields.io/badge/Windows-64--bit-555" alt="For 64-bit Windows">
</p>

<p align="center">
  <b><a href="https://github.com/philippberk3l-ops/force-unleashed-psp-pc-port/releases/latest">Download</a></b> ·
  <a href="#play-in-three-steps">Install</a> ·
  <a href="#controls">Controls</a> ·
  <a href="#something-not-working">Help</a> ·
  <a href="CHANGELOG.txt">What's new</a>
</p>

# Force Unleashed PC Port

Play the PSP version of **Star Wars: The Force Unleashed** as a native Windows program. It's a work in progress: not every part of every level has been played through yet.

> [!IMPORTANT]
> **You need your own copy of the game.** No game files are included, and none will ever be provided.
>
> - **No game data is included.**
> - **Nothing is extracted.** The game's files and archives are read in place, straight from your ISO, which is never changed.

## Play in three steps

1. **Dump your own UMD** of the game to an `.iso` file.
2. **Put [ForceUnleashedPC.exe and ForceUnleashedMenu.exe](https://github.com/philippberk3l-ops/force-unleashed-psp-pc-port/releases/latest) in the folder with the ISO.**
3. **Double-click ForceUnleashedMenu.exe and press LAUNCH.** To skip the menu, double-click ForceUnleashedPC.exe.

The first start builds the game on your PC, which takes a few minutes. After that it starts in seconds. The game is read straight from your ISO, so there's nothing to extract.

| You need | |
|---|---|
| Game | The European PSP version (ULES00981) as an ISO |
| Processor | Best with AVX2 (Intel Core 4th generation or newer, AMD from 2015 on). Older 64-bit processors get their own, slower build |
| Anything else | No, the exe brings the rest |

## What you get

- **A sharper picture.** Up to 8 times the PSP's resolution with a graphics card (4 times with the processor), smoothed edges (also TAA and FSR 3 upscaling), 16:9 widescreen, smooth textures and full screen.
- **Your graphics card, if you like.** The processor draws until you choose Intel, NVIDIA or AMD on the start menu's Graphics page. If the game or the PC stops while a card draws, the processor takes over again at the next start.
- **Controllers.** Xbox controllers, and DualSense and DualShock 4 by USB or Bluetooth, without Steam.
- **Unlock everything.** One switch unlocks every character, arena, mission, costume, hilt, crystal and Force power, and lets you start any story level.
- **Shorter waiting.** The logo movies are skipped and loading screens are shorter. You can turn both off.
- **Movies with sound**, and [HD textures](#good-to-know) from your own copy, if you like.

## Controls

| PSP | Keyboard | Xbox | PlayStation |
|---|---|---|---|
| Move | WASD | Left stick | Left stick |
| D-pad | Arrow keys | D-pad | D-pad |
| Cross | K or Space | A | Cross |
| Circle | L | B | Circle |
| Square | J | X | Square |
| Triangle | I | Y | Triangle |
| L | Q | LB or LT | L1 or L2 |
| R | E | RB or RT | R1 or R2 |
| Start | Enter or Esc | Start | Options |
| Select | Backspace or Tab | Back | Create / Share |

**F3** shows the frames per second. **F11** or **Alt+Enter** switches full screen. **F12** saves a bug report.

## Something not working?

**The window closed and came back by itself.** That's normal. The game reached code that wasn't translated yet, so the port is building it in. Leave ForceUnleashedPC.exe open and it starts the game again.

**Something looks wrong.** Press **F12** right there. It saves a screenshot and a list of what was drawn in `bug_reports`.

**It's slow.** Choose your graphics card on the start menu's Graphics page, or a smaller picture size. TAA and FSR 3 cost speed. HD textures cost speed too.

**Windows warns about an unknown program.** The exe isn't signed. All of its code is in this repository, it never connects to the internet, and [SECURITY.md](SECURITY.md) shows how to check it.

Still stuck? [Open an issue](https://github.com/philippberk3l-ops/force-unleashed-psp-pc-port/issues) and add `native_log.txt` from the game's folder. Please never attach game files.

## Good to know

<details>
<summary><b>Unlock everything</b></summary>

Switch on *Unlock everything* in the start menu, or write `unlock_all=1` in `native_settings.txt`. It's off by default.

- **Any story level:** MULTIPLAYER in the main menu becomes ALL LEVELS.
- **Skip ahead:** the pause menu gets *Warp Points* (one press up from OPTIONS). Each press jumps to the next place in the level.
- **Bonus missions:** go to FORCE UNLEASHED, move left on *Scenario* to Historic Mission, then choose the *Location*.

What's unlocked is saved when the game saves. Keep a copy of `ForceUnleashedPC_saves` if you want your old progress back.

</details>

<details>
<summary><b>Bring back the logos or the normal loading screens</b></summary>

Write `skip_intro=0` or `fast_loading=0` in `native_settings.txt`.

</details>

<details>
<summary><b>Make an HD texture pack</b></summary>

In PowerShell, in the game's folder, start the game so that it saves its textures into `textures_dump`:

```
$env:NATIVE_DUMP_TEX = "all"
.\ForceUnleashedPC.exe
```

Play through the areas you want to cover. Then make the pack (this needs Python):

```
python -m pip install Pillow numpy
python ForceUnleashedPC_update\tools\upscale_textures.py --scale 2
```

It writes pictures of twice the size to `textures`, and the game uses them the next time it starts. `--scale 3` and `--scale 4` make bigger ones. Upscaling smooths the original art but doesn't add detail. You can also replace any BMP with your own picture: keep the filename.

The pack is made from your own ISO: keep it to yourself, and don't share it or add it to this repository.

</details>

<details>
<summary><b>How it works</b></summary>

This is a static recompilation, not an emulator. `psp2c.py` reads the game's own program, `PSP_GAME/SYSDIR/BOOT.BIN` (the unencrypted copy of `EBOOT.BIN` on the disc),, straight out of **your** ISO and translates its MIPS (Allegrex) code into C, one C function per game function. The `runtime/` folder is the C code that stands in for the PSP: its system calls (threads, files, memory), the screen, the controls, the sound, the movies and the GE graphics chip. The Zig C compiler turns all of that into a Windows program on your PC.

The picture is drawn with Direct3D 11: on the processor (WARP), or on the graphics card you choose on the start menu's Graphics page (`native_gpu.txt`). With a card, Vulkan can draw instead (Graphics page, or `api=vulkan` in `native_settings.txt`; `runtime/ge_vk.inc`). It is new: tested on one Intel chip and one NVIDIA card, not on AMD, and it has no TAA or FSR 3 yet. If it can't start, Direct3D 11 draws and `native_log.txt` says why.

When the game reaches code that wasn't translated yet, the program saves the address (`native_learned.txt`) and closes. The launcher translates that too, builds again and starts the game again. So the port keeps learning the game as you play it.

The translator and runtime come from the [Lethal Alliance port](https://github.com/philippberk3l-ops/lethal-alliance-pc-port).

</details>

<details>
<summary><b>Build it from the source</b></summary>

You need Python 3.12 or newer and [Zig](https://ziglang.org) on the PATH.

Put this folder, as `ForceUnleashedPC_update`, next to your ISO. Then run:

```
python ForceUnleashedPC_update\launcher.py
```

It builds the game, starts it, and builds again whenever the game learns new code. `--build` only builds, and `--clean` builds everything again from scratch.

`menu.c` is the start menu; its first lines show how to build it. `make_release.py` builds the release files.

Processors without AVX2 get a build for any 64-bit processor automatically. `build.py --cpu baseline` or `--cpu v3` chooses by hand.

</details>

## More ports

- [The Force Unleashed II](https://github.com/philippberk3l-ops/tfu2-wii-pc-port) (Wii)
- [The Clone Wars - Lightsaber Duels](https://github.com/philippberk3l-ops/lightsaber-duels-pc-port) (Wii)
- [Lethal Alliance](https://github.com/philippberk3l-ops/lethal-alliance-pc-port) (PSP)

## Credits

- **[Wastelander121](https://github.com/Wastelander121/tfu2-wii-pc-port)**: the smoothed edges, the sharper textures at a slant (anisotropic filtering), the frame rate display, TAA, FSR 3 upscaling and the Vulkan renderer follow their work on [The Force Unleashed II port](https://github.com/philippberk3l-ops/tfu2-wii-pc-port), where they built the anti-aliasing, the Vulkan renderer, faster drawing and many of the launcher's settings. The code here is written anew for the PSP games. Thank you!
- **[xbenjames](https://github.com/xbenjames/SWBF3-PC)**: the launcher's look, the release layout and the version numbers follow their Star Wars Battlefront III PC port. No code from it is used.
- **The PPSSPP emulator project**: the documentation of the PSP hardware and its system calls, and the ATRAC3plus sound decoder in `runtime/at3`, which comes from FFmpeg (LGPL 2.1, licence included).
- **The Khronos Group**: the part of the Vulkan headers in `runtime/vk_min.h` (Apache 2.0, `runtime/VULKAN_LICENSE.txt`).
- **[AMD FidelityFX SDK](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK)** by AMD, MIT licence ([FIDELITYFX_LICENSE.txt](FIDELITYFX_LICENSE.txt)): the FSR 3 upscaler. The part of its source that is used is in `tools` and in the release exe, unchanged; your PC builds it if you choose FSR 3.
- **Zig** (the C compiler that builds the game on your PC; the release exe carries it, MIT licence) and **PyInstaller** (which packs the launcher into an exe).

## Legal

This is an unofficial fan project. It is not affiliated with, endorsed by or sponsored by Lucasfilm, LucasArts, Disney, Sony or any other rights holder. Star Wars and all related names and marks belong to their owners. PSP is a trademark of Sony Interactive Entertainment.

This repository holds only source code written for this project, and open-source parts with their licences: the translator, the runtime, the launcher and the start menu. It contains no game code, no game data and no assets from the game, and it gives no way to get them. To use it, you must own the game and dump it from your own UMD yourself. Do not ask for game files, and do not share them in this repository's issues or pull requests.

It's free, made by a fan for fun, and not meant to replace the original game or to harm anyone.

**For rights holders:** if Sony, Lucasfilm, Disney or any other rights holder has a problem with this project, please contact me first: [open an issue](https://github.com/philippberk3l-ops/force-unleashed-psp-pc-port/issues) and I'll answer. If you want it gone, I'll take it down myself.

The port is provided as it is, with no warranty of any kind.

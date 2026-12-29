Star Wars: The Force Unleashed - PC (a native PC version of the PSP game)

This is an unofficial fan project. No game files are included, and none will ever be provided. Bring your own copy.
- No game data is included.
- Nothing is extracted. The game's files and archives are read in place, straight from your ISO, which is never changed.

HOW TO INSTALL: you need ForceUnleashedPC.exe and your own copy of the game as an ISO.

1. Dump your own UMD of Star Wars: The Force Unleashed (Europe, ULES00981) to an .iso file.
2. Put ForceUnleashedPC.exe (and ForceUnleashedMenu.exe, the start menu with the settings) in the folder with the ISO.
3. Double-click ForceUnleashedMenu.exe for the start menu, or ForceUnleashedPC.exe to start straight away.
4. Nothing else to install. The first time, the game's code is translated into PC code and ForceUnleashedNative.exe
   is built. That takes a few minutes; afterwards it starts in seconds.

KEEPS LEARNING: when the game reaches code that wasn't translated yet, it notes it, closes, and ForceUnleashedPC.exe
builds it in and starts the game again by itself. So it is normal that the window closes and comes back now and then.

PROCESSOR: best with AVX2 and FMA (Intel Core from the 4th generation, 2013, on; AMD from 2015 on, and every Ryzen).
The processor draws the picture, so a bigger picture size costs speed. A graphics card is much faster:
choose it on the start menu's Graphics page.
With a card you can also choose Vulkan instead of Direct3D 11. That is
new, tested on one Intel chip and one NVIDIA card, and has no TAA or FSR 3 yet. If it
can't start, Direct3D 11 draws.

CONTROLS: keyboard (WASD move, arrows d-pad, K/Space Cross, L Circle, J Square, I Triangle, Q/E L/R, Enter Start,
Backspace Select), an Xbox controller, or a PlayStation controller by USB or Bluetooth, without Steam: DualSense
(PS5, also the Edge) and DualShock 4 (PS4). Cross/Circle/Square/Triangle are the same buttons as on the PSP, L1/R1
and L2/R2 are L/R, Options is Start, Create/Share is Select. On an Xbox pad A/B/X/Y are Cross/Circle/Square/Triangle.
F11 or Alt+Enter = full screen. F12 = bug report: when
something looks wrong, press F12 right there; a screenshot and the frame's draw list are saved in
the game folder's bug_reports folder. The start menu's Controls page lists them all.

TEXTURE PACK: in PowerShell, run $env:NATIVE_DUMP_TEX = "all" then
.\ForceUnleashedPC.exe to dump the textures the game uses into textures_dump. Then (needs Python and Pillow)
python ForceUnleashedPC_update\tools\upscale_textures.py --scale 2 makes a local 2x pack in textures.
The images are made from your own ISO and are not included. Upscaling smooths the original art; it does not
add details that were not in the PSP textures.

SETTINGS: in the start menu, or in native_settings.txt next to the game.

UNLOCK EVERYTHING: the switch in the start menu (unlock_all=1) opens all characters, arenas, missions, costumes,
hilts, crystals and Force powers. MULTIPLAYER in the main menu becomes ALL LEVELS, a list that starts any story level,
and the pause menu gets WARP POINTS (one press up from OPTIONS): each press jumps to the next place in the level.
What is unlocked is saved when the game saves, so keep a copy of ForceUnleashedPC_saves if you want your old progress.

FILES IT MAKES next to the ISO: ForceUnleashedPC_update (the translator and runtime), ForceUnleashedPC_recomp and
ForceUnleashedPC_build (the translated code and the build), ForceUnleashedNative.exe, native_settings.txt,
native_log.txt (what happened in the last run). The ISO itself is never changed.

LEGAL: not affiliated with, endorsed by or sponsored by Lucasfilm, LucasArts, Disney, Sony or any other rights holder.
Star Wars and all related names and marks belong to their owners. PSP is a trademark of Sony Interactive Entertainment.
This release holds only code written for this project (the launcher, the translator, the runtime and the start menu) and
open-source parts with their licences. It contains no
game code, game data or assets. Provided as it is, with no warranty.
RIGHTS HOLDERS: if Sony, Lucasfilm, Disney or any other rights holder has a problem with this project, please contact me
first: open an issue at github.com/philippberk3l-ops/force-unleashed-psp-pc-port/issues and I'll answer. If you want it gone,
I'll take it down myself.

OLDER PROCESSORS: processors without AVX2 (Intel Core before the 4th generation, 2013; AMD before 2015) get a
build for any 64-bit processor by themselves; it is a little slower. To choose by hand:
python ForceUnleashedPC_update\build.py --cpu baseline   (or --cpu v3 for AVX2)

VERSION: in the window title and on the first line of native_log.txt. CHANGELOG.txt says what changed.

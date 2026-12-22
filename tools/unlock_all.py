"""unlock_all.py - turn on every unlockable in your own Force Unleashed (PSP) profile save.

PROFILE.PRO is a plain list of 12-byte records: a 4-byte code (two letters and two numbers),
a value and a second value. The unlockable items are the records "IT" 0 n, where n is the
number of an item itNNN; the game's cheat list (Cheats.ini) gives each cheat code such an item
(MANDALORE = it043 and so on). The second value is how many you own: 1 = unlocked, the same as
entering its cheat code.

The game reads this file only for STORY MODE > CONTINUE GAME. To open everything in every mode,
levels included, set unlock_all=1 in native_settings.txt instead (runtime/unlock.c).

Usage:  python -I tools/unlock_all.py [PATH\\TO\\PROFILE.PRO]
Default path: ForceUnleashedPC_saves\\PSP\\SAVEDATA\\ULES00981SAVE00\\PROFILE.PRO beside the game.
The old file is kept as PROFILE.PRO.bak (the first backup is never overwritten).
"""
import os
import shutil
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
DEFAULT = os.path.join(HERE, "..", "..", "ForceUnleashedPC_saves", "PSP", "SAVEDATA", "ULES00981SAVE00", "PROFILE.PRO")


def records(d):
    """Yield (offset, tag, a, b, v1, v2) for every record, wherever the record blocks are."""
    o = 0
    while o + 12 <= len(d):
        t = d[o:o + 2]
        if 65 <= t[0] <= 90 and 65 <= t[1] <= 90:
            v1, v2 = struct.unpack_from("<II", d, o + 4)
            yield o, t.decode(), d[o + 2], d[o + 3], v1, v2
            o += 12
        else:
            o += 4


def main():
    path = os.path.normpath(sys.argv[1] if len(sys.argv) > 1 else DEFAULT)
    if not os.path.exists(path):
        sys.exit(f"no profile at {path}: start the game once so it makes one")
    d = bytearray(open(path, "rb").read())
    bak = path + ".bak"
    if not os.path.exists(bak):
        shutil.copyfile(path, bak)
        print(f"backup: {bak}")
    items = [r for r in records(d) if r[1] == "IT" and r[2] == 0]
    if not items:
        sys.exit("this profile has no unlock records yet: in the game choose STORY MODE, START GAME, play until the\n"
                 "first autosave, quit, and run this again")
    changed = 0
    for o, _, _, n, _, v2 in items:
        if v2 != 1:
            struct.pack_into("<I", d, o + 8, 1)
            changed += 1
    open(path, "wb").write(d)
    print(f"{len(items)} unlockable items found, {changed} newly unlocked: {path}")


if __name__ == "__main__":
    main()

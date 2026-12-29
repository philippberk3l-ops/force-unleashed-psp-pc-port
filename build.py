#!/usr/bin/env python3
"""
build.py - builds the Force Unleashed PC port and, with --run, plays it.

Put this folder (ForceUnleashedPC_update) next to your ISO, then:
    python ForceUnleashedPC_update\\build.py           build ForceUnleashedNative.exe
    python ForceUnleashedPC_update\\build.py --run     build, play, and rebuild by itself
                                                       whenever the game finds new code
    python ForceUnleashedPC_update\\build.py --clean   build everything again from scratch

ForceUnleashedPC.exe (launcher.py) does the same with a double-click.
"""
import argparse
import concurrent.futures as cf
import glob
import hashlib
import os
import shutil
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
GAME = os.path.dirname(HERE)
RUNTIME = os.path.join(HERE, "runtime")
RECOMP = os.path.join(GAME, "ForceUnleashedPC_recomp")
BUILD = os.path.join(GAME, "ForceUnleashedPC_build")
EXE = os.path.join(GAME, "ForceUnleashedNative.exe")
LEARNED = os.path.join(GAME, "native_learned.txt")
KNOWN = {0x089FF2F8, 0x08A81340}     # code found by playing that the translator does not see by itself
STAMP = os.path.join(BUILD, "stamp.txt")
LEARN_CODE = 76                       # the game closed because it found code that wasn't translated yet
BELOW_NORMAL = 0x4000 if os.name == "nt" else 0   # compiling doesn't slow the PC down

def has_avx2():
    """True when the processor runs AVX2 code (Intel 4th generation / 2013 on, AMD 2015 on, every Ryzen)."""
    if os.name != "nt":
        return True
    try:
        import ctypes
        return bool(ctypes.windll.kernel32.IsProcessorFeaturePresent(40))   # PF_AVX2_INSTRUCTIONS_AVAILABLE
    except Exception:
        return True


# Processors without AVX2 get code for any 64-bit processor, built in a folder of its own
# (NATIVE_CPU=baseline or =v3, or --cpu, chooses by hand).
CPU = os.environ.get("NATIVE_CPU") or ("v3" if has_avx2() else "baseline")
for _i, _a in enumerate(sys.argv):
    if _a == "--cpu" and _i + 1 < len(sys.argv):
        CPU = sys.argv[_i + 1]
MARCH = "-march=x86_64_v3" if CPU == "v3" else "-march=x86_64"
if CPU != "v3":
    BUILD = BUILD + "_x64"
    STAMP = os.path.join(BUILD, "stamp.txt")

CFLAGS = ["-target", "x86_64-windows-gnu", MARCH, "-O2", "-fwrapv", "-fno-strict-aliasing",
          "-gline-tables-only", "-I", RUNTIME, "-Wno-everything"]
try:
    VERSION = open(os.path.join(HERE, "VERSION.txt"), encoding="ascii").read().strip()
except OSError:
    VERSION = "dev"
RUNTIME_FLAGS = CFLAGS[:-1] + [f'-DPORT_VERSION="{VERSION}"', "-Wall", "-Wno-unused-function", "-Wno-unused-variable", "-Wno-unused-but-set-variable",
                               "-Wno-missing-braces"]
# the ATRAC3plus decoder (movie sound): PPSSPP's standalone copy of FFmpeg's, C++ (runtime/at3)
AT3 = os.path.join(RUNTIME, "at3")
CXXFLAGS = ["-target", "x86_64-windows-gnu", MARCH, "-O2", "-fno-exceptions", "-fno-rtti",
            "-I", AT3, "-I", os.path.join(AT3, "shim"), "-w"]
LIBS = ["-lwinmm", "-lgdi32", "-luser32", "-ld3d11", "-ldxgi", "-ld3dcompiler_47", "-ldxguid", "-lmfplat", "-lmfuuid", "-lole32"]


def find_iso():
    isos = sorted(glob.glob(os.path.join(GAME, "*.iso")))
    if not isos:
        sys.exit(f"No ISO found in {GAME}.\nPut your own dump of Star Wars: The Force Unleashed (an .iso file) in that folder.")
    return isos[0]


def find_zig():
    """The Zig compiler: the one the released exe unpacked next to this file, or an installed one."""
    mine = os.path.join(HERE, "zig", "zig.exe")
    if os.path.isfile(mine):
        return mine
    z = shutil.which("zig")
    if z:
        return z
    for root in (os.environ.get("LOCALAPPDATA", ""), r"C:\Program Files"):
        if not root:
            continue
        for dirpath, _, files in os.walk(os.path.join(root, "Microsoft", "WinGet", "Packages")):
            if "zig.exe" in files:
                return os.path.join(dirpath, "zig.exe")
    sys.exit("Building needs the Zig C compiler. The released ForceUnleashedPC.exe brings it along: start that instead,\n"
             "or put zig.exe on the PATH.")


def fingerprint(iso):
    """Everything the build depends on: when none of it changed, there is nothing to do."""
    h = hashlib.sha1()
    st = os.stat(iso)
    h.update(f"{os.path.basename(iso)} {st.st_size} {int(st.st_mtime)} {CPU}".encode())
    for p in [os.path.join(HERE, "psp2c.py"), os.path.join(HERE, "VERSION.txt"), LEARNED, *sorted(glob.glob(os.path.join(RUNTIME, "**", "*"), recursive=True))]:
        try:
            with open(p, "rb") as f:
                h.update(os.path.basename(p).encode() + b"\0" + f.read())
        except OSError:
            pass
    return h.hexdigest()


def translate(iso):
    sys.path.insert(0, HERE)
    import psp2c
    elf_iso = psp2c.Iso(iso)
    elf = psp2c.Elf(elf_iso.read(psp2c.GAME_ELF), psp2c.GAME_ELF)
    learned = psp2c.read_learned(LEARNED) | KNOWN
    if learned:
        print(f"    using {len(learned)} code addresses learned while playing")
    psp2c.write_output(elf, iso, RECOMP, "g", learned=learned, log=lambda m: None)


def needs(src, obj, extra=()):
    if not os.path.exists(obj):
        return True
    t = os.path.getmtime(obj)
    return any(os.path.getmtime(p) > t for p in (src, *extra))


def bar(done, total, t0):
    w = 30
    fill = int(w * done / max(total, 1))
    left = (time.time() - t0) / max(done, 1) * (total - done)
    sys.stdout.write(f"\r    [{'#' * fill}{'.' * (w - fill)}] {100 * done // max(total, 1):3d}%  {done}/{total} files"
                     + (f"  about {int(left) // 60}:{int(left) % 60:02d} left " if done and done < total else "            "))
    sys.stdout.flush()


def setting(name, key, default=""):
    """a value from one of the game's small text files (key None: its first word)"""
    try:
        with open(os.path.join(GAME, name), encoding="utf-8", errors="replace") as f:
            text = f.read()
    except OSError:
        return default
    if key is None:
        return (text.split() or [default])[0]
    return next((ln.split("=", 1)[1].strip() for ln in text.splitlines() if ln.startswith(key + "=")), default)


def fsr3():
    """With upscale=fsr3 and a graphics card: AMD's FSR 3 is built from its source, once (tools/make_fsr3.py). If that
    fails, the game plays with TAA instead."""
    if os.environ.get("NATIVE_UPSCALE", setting("native_settings.txt", "upscale"))[:4] != "fsr3":
        return
    if (os.environ.get("NATIVE_GPU") or setting("native_gpu.txt", None, "off")) == "off":
        return
    try:
        sys.path.insert(0, os.path.join(HERE, "tools"))
        import make_fsr3
        if not all(make_fsr3.ready(GAME, "d3d11")):
            make_fsr3.make(GAME, "d3d11", [find_zig()], game=EXE, creationflags=BELOW_NORMAL)
    except (Exception, SystemExit) as e:
        print(f"FSR 3 could not be made, the game plays without upscaling: {e}")


def build(clean=False):
    """The game, and what the settings ask for beside it. Returns True when the game is up to date."""
    if not build_game(clean):
        return False
    fsr3()
    return True


def build_game(clean=False):
    """Translate, compile what changed, link. Returns True when ForceUnleashedNative.exe is up to date."""
    iso = find_iso()
    if clean:
        shutil.rmtree(BUILD, ignore_errors=True)
    os.makedirs(BUILD, exist_ok=True)
    fp = fingerprint(iso)
    try:
        with open(STAMP, encoding="ascii") as f:
            if f.read().strip() == fp and os.path.isfile(EXE):
                print("Build: nothing changed.")
                return True
    except OSError:
        pass
    zig = find_zig()
    t0 = time.time()
    if CPU != "v3":
        print("This build runs on any 64-bit processor (no AVX2: " + ("chosen" if os.environ.get("NATIVE_CPU") or "--cpu" in sys.argv else "this PC has none") + ").")
    print("1/3 Translating the game's code to C...")
    translate(iso)
    headers = glob.glob(os.path.join(RUNTIME, "*.h")) + glob.glob(os.path.join(RUNTIME, "*.inc")) + [os.path.join(HERE, "VERSION.txt")]
    jobs = []
    for src in sorted(glob.glob(os.path.join(RECOMP, "*.c"))):
        obj = os.path.join(BUILD, os.path.basename(src)[:-2] + ".o")
        if needs(src, obj, [os.path.join(RUNTIME, "runtime.h"), os.path.join(RECOMP, "funcs.h")]):
            jobs.append((src, obj, CFLAGS))
    for src in sorted(glob.glob(os.path.join(RUNTIME, "*.c"))):
        obj = os.path.join(BUILD, "rt_" + os.path.basename(src)[:-2] + ".o")
        if needs(src, obj, headers):
            jobs.append((src, obj, RUNTIME_FLAGS))
    at3_headers = glob.glob(os.path.join(AT3, "*.h")) + glob.glob(os.path.join(AT3, "shim", "**", "*.h"), recursive=True)
    for src in sorted(glob.glob(os.path.join(AT3, "*.cpp"))):
        obj = os.path.join(BUILD, "at3_" + os.path.basename(src)[:-4] + ".o")
        if needs(src, obj, at3_headers):
            jobs.append((src, obj, CXXFLAGS))
    if jobs:
        n = os.cpu_count() or 2
        print(f"2/3 Compiling {len(jobs)} files, {n} at a time...")

        def compile_one(job):
            src, obj, flags = job
            r = subprocess.run([zig, "c++" if src.endswith(".cpp") else "cc", *flags, "-c", src, "-o", obj + ".tmp"], capture_output=True, text=True,
                               creationflags=BELOW_NORMAL)
            if not r.returncode:
                os.replace(obj + ".tmp", obj)
            return src, r.returncode, (r.stdout + r.stderr).strip()

        failed, done, t1 = [], 0, time.time()
        bar(0, len(jobs), t1)
        with cf.ThreadPoolExecutor(max_workers=n) as ex:
            for src, rc, out in ex.map(compile_one, jobs):
                done += 1
                if rc:
                    failed.append((src, out))
                bar(done, len(jobs), t1)
        print()
        for src, out in failed:
            print(f"--- {os.path.basename(src)}\n{out[-3000:]}")
        if failed:
            print(f"{len(failed)} file(s) didn't compile (messages above). Your last working exe is unchanged.")
            return False
    else:
        print("2/3 Compile: nothing changed.")
    print("3/3 Linking...")
    objs = sorted(glob.glob(os.path.join(BUILD, "*.o")))
    exe_tmp = EXE[:-4] + ".new.exe"
    r = subprocess.run([zig, "c++", "-target", "x86_64-windows-gnu", *objs, *LIBS, "-o", exe_tmp], capture_output=True, text=True,
                       creationflags=BELOW_NORMAL)
    if r.returncode:
        print(r.stdout + r.stderr)
        print("Linking failed. Your last working exe is unchanged.")
        return False
    for i in range(20):
        try:
            os.replace(exe_tmp, EXE)
            if os.path.isfile(exe_tmp[:-4] + ".pdb"):
                os.replace(exe_tmp[:-4] + ".pdb", EXE[:-4] + ".pdb")
            break
        except PermissionError:
            if i == 0:
                print("    ForceUnleashedNative.exe is still running: waiting for it to close...")
            time.sleep(3)
    else:
        print("Couldn't replace ForceUnleashedNative.exe. Close the game and start this again.")
        return False
    with open(STAMP, "w", encoding="ascii") as f:
        f.write(fp + "\n")
    # the exe now comes from this folder: the other processor build has to link again next time
    other = os.path.join(GAME, "ForceUnleashedPC_build" + ("_x64" if CPU == "v3" else ""), "stamp.txt")
    if os.path.isfile(other):
        os.remove(other)
    print(f"Build ready in {time.time() - t0:.0f} s: {EXE}")
    return True


def run_loop(args=()):
    """Play; every time the game finds new code, build it in and start again."""
    rounds = 0
    while True:
        r = subprocess.run([EXE, *args], cwd=GAME, env=dict(os.environ, NATIVE_LAUNCHER="1"))
        code = r.returncode & 0xFFFFFFFF
        if code != LEARN_CODE:
            return code
        rounds += 1
        print(f"\n=== The game reached code that wasn't translated yet. Adding it and building again (round {rounds}) ===")
        if rounds > 200 or not build():
            return 1


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--run", action="store_true", help="play after building; rebuild when new code is found")
    ap.add_argument("--clean", action="store_true", help="rebuild everything")
    ap.add_argument("--cpu", choices=["v3", "baseline"], help="v3: processors with AVX2 (faster); baseline: any 64-bit "
                    "processor. Default: what this PC has")
    a = ap.parse_args()
    if not build(a.clean):
        sys.exit(1)
    if a.run:
        sys.exit(run_loop())


if __name__ == "__main__":
    main()

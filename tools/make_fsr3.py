"""Builds AMD's FSR 3 upscaler on each player's PC, for the setting upscale=fsr3. Nothing is downloaded.

    python tools/make_fsr3.py <the game's folder>
    python tools/make_fsr3.py --compare <FidelityFX-SDK-1.1.4.zip or .tar.gz>

By Wastelander121, from the TFU2 Wii port (https://github.com/Wastelander121/tfu2-wii-pc-port), here without its Vulkan half.
Its source is beside this file (fsr3-1.1.4-source.tar.xz, licence in FIDELITYFX_LICENSE.txt). It makes, in the game's folder:
  native_fsr3.dll       AMD's code and ours that connects it to the game (fsr3.cpp), compiled with Zig
  native_fsr3_dx.bin    its shaders for Direct3D 11, compiled by Windows' own d3dcompiler_47.dll
                        (ForceUnleashedNative.exe --fsr3-shaders does that)
Normally not needed by hand: build.py does this when FSR 3 is chosen. Neither file is ever part of the repository or a release.

The source is AMD's own release, unchanged, without the parts that aren't used. --compare checks that: give it the release's
archive, from https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK/archive/refs/tags/v1.1.4.tar.gz
A few lines are changed on the way to the compilers (PATCHES below says which and why); the files stay as they are."""
import hashlib
import io
import os
import re
import shutil
import struct
import subprocess
import sys
import tarfile
import tempfile
import zipfile
import zlib

VERSION = "1.1.4"
HERE = os.path.dirname(os.path.abspath(__file__))
ARCHIVE, BRIDGE = "fsr3-%s-source.tar.xz" % VERSION, "fsr3.cpp"
SHA256 = "9cad049b3a830846310e1823af16d0dc0b5f40b528e95a6f600f3324c73a73e1"
CXX = ["-target", "x86_64-windows-gnu", "-O2", "-std=c++17", "-fno-exceptions", "-fno-rtti", "-w"]
SOURCES = ["src/components/fsr3upscaler/ffx_fsr3upscaler.cpp", "src/shared/ffx_object_management.cpp", "src/shared/ffx_assert.cpp", "src/shared/ffx_message.cpp"]
PASSES = ["prepare_inputs", "luma_pyramid", "shading_change_pyramid", "shading_change", "prepare_reactivity", "luma_instability", "accumulate", "rcas"]
# AMD's own switches (CMakeCompileFSR3UpscalerShaders.txt), set for this game: ordinary colours, the motion as fine as the
# drawn picture, no 16 bit numbers, no wave operations (Direct3D 11 has neither)
O = "FFX_FSR3UPSCALER_OPTION_"
DEFINES = [("FFX_GPU", 1), ("FFX_HALF", 0), ("FFX_SPD_NO_WAVE_OPERATIONS", 1), (O + "UPSAMPLE_SAMPLERS_USE_DATA_HALF", 0), (O + "ACCUMULATE_SAMPLERS_USE_DATA_HALF", 0),
           (O + "REPROJECT_SAMPLERS_USE_DATA_HALF", 0), (O + "POSTPROCESSLOCKSTATUS_SAMPLERS_USE_DATA_HALF", 0), (O + "UPSAMPLE_USE_LANCZOS_TYPE", 2),
           (O + "REPROJECT_USE_LANCZOS_TYPE", 0), (O + "HDR_COLOR_INPUT", 0), (O + "LOW_RESOLUTION_MOTION_VECTORS", 1), (O + "JITTERED_MOTION_VECTORS", 0),
           (O + "INVERTED_DEPTH", 0), (O + "APPLY_SHARPENING", 1)]
PATCHES = {
    "d3d11": [
        # Direct3D 11 reads back only plain 32 bit numbers from what a program writes: the small brightness pictures' two halves go in one
        ("RWTexture2D<FfxFloat32x2>                   rw_spd_mip", "RWTexture2D<FfxUInt32>                   rw_spd_mip", 5),
        ("globallycoherent RWTexture2D<FfxFloat32x2>  rw_spd_mip5", "globallycoherent RWTexture2D<FfxUInt32>  rw_spd_mip5", 1),
        ("return rw_spd_mip##idx[iPxPos]; \\", "FfxUInt32 both = rw_spd_mip##idx[iPxPos]; return f16tof32(FfxUInt32x2(both & 0xFFFFu, both >> 16)); \\", 1),
        ("rw_spd_mip##idx[iPxPos] = outValue; \\", "rw_spd_mip##idx[iPxPos] = f32tof16(outValue.x) | (f32tof16(outValue.y) << 16); \\", 1),
        # ... for the same reason the last picture's brightness is read from a copy (ge_fsr.inc makes it)
        ("    return rw_frame_info[FfxInt32x2(0, 0)];", "    return r_frame_info_before[FfxInt32x2(0, 0)];", 1),
        ("RWTexture2D<FfxFloat32x4> rw_frame_info :", "Texture2D<FfxFloat32x4> r_frame_info_before : register(t9);\nRWTexture2D<FfxFloat32x4> rw_frame_info :", 1),
        # ... and the locks are kept as 32 bit numbers
        ("RWTexture2D<unorm FfxFloat32> rw_new_locks", "RWTexture2D<FfxFloat32> rw_new_locks", 1),
        # its compiler wants every number set before a function changes some of them
        ("AccumulationPassCommonParams params;", "AccumulationPassCommonParams params = (AccumulationPassCommonParams)0;", None),
        ("AccumulationPassData data;", "AccumulationPassData data = (AccumulationPassData)0;", None),
    ],
}
NUMBERS = {"FSR3UPSCALER": "cbFSR3Upscaler", "SPD": "cbSPD", "RCAS": "cbRCAS"}
FILES = {"d3d11": "native_fsr3_dx.bin"}


def run(cmd, cwd, **how):
    p = subprocess.run(cmd, cwd=cwd, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace", **how)
    if p.returncode:
        raise RuntimeError(" ".join(cmd[-3:]) + ":\n" + p.stdout[-3000:])


def get_source(folder=HERE):
    with open(os.path.join(folder, ARCHIVE), "rb") as f:
        data = f.read()
    if hashlib.sha256(data).hexdigest() != SHA256:
        raise RuntimeError("%s isn't as it came (its checksum differs): nothing was built" % ARCHIVE)
    return data


def sums(folder=HERE):
    """(the dll's, the shaders'): tells whether what is there was made from these very files"""
    with open(os.path.join(folder, BRIDGE), "rb") as f:
        bridge = f.read().replace(b"\r\n", b"\n")
    return (zlib.crc32(repr((SHA256, CXX, SOURCES, 1)).encode() + bridge), zlib.crc32(repr((SHA256, PASSES, DEFINES, PATCHES, 1)).encode()))


def ready(out, api, folder=HERE):
    """(the dll, the shaders for this renderer) are there and up to date"""
    a, b = sums(folder)
    dll = shaders = False
    try:
        with open(os.path.join(out, "native_fsr3.dll"), "rb") as f:
            f.seek(-12, 2)
            dll = f.read() == b"TFU2FSR3" + struct.pack("<I", a)
    except OSError:
        pass
    try:
        with open(os.path.join(out, FILES[api]), "rb") as f:
            shaders = f.read(16) == b"TFU2FS1\n" + struct.pack("<2I", b, len(PASSES))
    except OSError:
        pass
    return dll, shaders


def put(path, data):
    with open(path + ".new", "wb") as f:                  # (never half a file there)
        f.write(data)
    os.replace(path + ".new", path)


def flat(path, folders):
    """a shader's text with everything it includes in place"""
    out = []
    with open(path, encoding="utf-8-sig") as f:
        for ln in f.read().split("\n"):
            m = re.match(r'\s*#\s*include\s+"([^"]+)"', ln)
            p = next((p for p in (os.path.join(d, *m.group(1).split("/")) for d in [os.path.dirname(path)] + folders) if os.path.isfile(p)), None) if m else None
            out.append(flat(p, folders) if p else ln)
    return "\n".join(out)


def patched(text, api, need):
    for a, b, n in PATCHES[api]:
        if (n is not None and text.count(a) != n) or (n is None and need and a not in text):
            raise RuntimeError("the shaders have changed: PATCHES must follow (%s)" % a[:50])
        text = text.replace(a, b)
    return text


def slots(text, calls):
    """what a program reads (0), writes (1) and its numbers (2): AMD's names for them, and where they go"""
    out, skip = [], 0
    for ln in text.split("#include \"fsr3upscaler", 1)[0].split("\n"):
        # (the one choice in there is about the motion, and DEFINES takes its first half)
        skip = 1 if ln.startswith("#else") else 0 if ln.startswith("#endif") else skip
        m = None if skip else re.match(r"#define FSR3UPSCALER_BIND_(SRV|UAV|CB)_(\w+)\s+(\d+)", ln)
        if not m:
            continue
        kind, what, at = m.groups()
        name = NUMBERS[what] if kind == "CB" else re.search(
            r"\b(rw?_\w+)\s*:\s*FFX_(?:FSR3UPSCALER_)?DECLARE_%s\(FSR3UPSCALER_BIND_%s_%s\)" % (kind, kind, what), calls).group(1)
        out.append((("SRV", "UAV", "CB").index(kind), int(at), name))
    return out


def make_dll(src, out, cc, folder, **how):
    shutil.copyfile(os.path.join(folder, BRIDGE), os.path.join(src, BRIDGE))
    run([*cc, "c++", *CXX, "-Iinclude", "-Isrc/shared", "-shared", "-s", *SOURCES, BRIDGE, "-o", "native_fsr3.dll"], src, **how)
    with open(os.path.join(src, "native_fsr3.dll"), "rb") as f:
        put(os.path.join(out, "native_fsr3.dll"), f.read() + b"TFU2FSR3" + struct.pack("<I", sums(folder)[0]))


def make_shaders(src, out, api, folder, glslang=None, game=None, **how):
    gpu = os.path.join(src, "include", "FidelityFX", "gpu")
    where, ext = ("dx12", "hlsl") if api == "d3d11" else ("vk", "glsl")
    with open(os.path.join(gpu, "fsr3upscaler", "ffx_fsr3upscaler_callbacks_hlsl.h"), encoding="utf-8-sig") as f:
        calls = f.read()                                  # (both kinds use the same names)
    work, parts = os.path.join(src, "work"), []
    os.makedirs(work, exist_ok=True)
    for name in PASSES:
        path = os.path.join(src, "src", "backends", where, "shaders", "fsr3upscaler", "ffx_fsr3upscaler_%s_pass.%s" % (name, ext))
        with open(path, encoding="utf-8-sig") as f:
            parts.append((name, slots(f.read(), calls)))
        text = patched(flat(path, [gpu, os.path.join(gpu, "fsr3upscaler")]), api, name == "accumulate")
        more = "".join("#define %s %d\n" % d for d in DEFINES + ([("FFX_HLSL", 1), ("FFX_HLSL_SM", 50)] if api == "d3d11" else [("FFX_GLSL", 1)]))
        text = more + text if api == "d3d11" else re.sub(r"(#version[^\n]*\n)", lambda m: m.group(1) + more, text, count=1)
        with open(os.path.join(work, name + "." + ext), "w", encoding="utf-8", newline="\n") as f:
            f.write(text)
    if api == "d3d11":
        run([game, "--fsr3-shaders", work], os.path.dirname(game) or ".", **how)
    else:
        for name in PASSES:
            run([glslang, "-V", "--target-env", "vulkan1.2", "-S", "comp", name + ".glsl", "-o", name + ".out"], work, **how)
    data = b"TFU2FS1\n" + struct.pack("<2I", sums(folder)[1], len(PASSES))
    for name, s in parts:
        with open(os.path.join(work, name + ".out"), "rb") as f:
            code = f.read()
        data += struct.pack("<32sI", name.encode(), len(s)) + b"".join(struct.pack("<2i56s", k, at, n.encode()) for k, at, n in s) + struct.pack("<I", len(code)) + code
    put(os.path.join(out, FILES[api]), data)


def make(out, api, cc, folder=HERE, glslang=None, game=None, say=print, **how):
    """makes what is missing or from another version. how: more for each program started (launcher.py: a low priority)"""
    dll, shaders = ready(out, api, folder)
    if dll and shaders:
        return
    data = get_source(folder)
    tmp = tempfile.mkdtemp(prefix="fsr3_")
    try:
        with tarfile.open(fileobj=io.BytesIO(data)) as t:
            t.extractall(tmp, **({"filter": "data"} if hasattr(tarfile, "data_filter") else {}))   # (older Pythons: no filter)
        src = os.path.join(tmp, "FidelityFX-SDK-" + VERSION, "sdk")
        if not dll:
            say("Building the FSR 3 upscaler from its source. This can take a few minutes the first time...")
            make_dll(src, out, cc, folder, **how)
        if not shaders:
            say("Making the FSR 3 shaders for %s..." % ("Direct3D 11" if api == "d3d11" else "Vulkan"))
            make_shaders(src, out, api, folder, glslang, game, **how)
        say("    FSR 3 is ready.")
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def compare(official):
    """every file of our archive is the same in the release's own one"""
    if zipfile.is_zipfile(official):
        z = zipfile.ZipFile(official)
        theirs = z.read
    else:
        t = tarfile.open(official)
        theirs = lambda n: t.extractfile(n).read()
    with tarfile.open(fileobj=io.BytesIO(get_source())) as ours:
        names = [m.name for m in ours.getmembers() if m.isfile()]
        other = [n for n in names if ours.extractfile(n).read() != theirs(n)]
    print("Different: " + ", ".join(other) if other else "All %d files are the same as in %s." % (len(names), official))
    return 1 if other else 0


def main():
    if len(sys.argv) > 2 and sys.argv[1] == "--compare":
        return compare(sys.argv[2])
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    sys.path.insert(0, os.path.dirname(HERE))
    import build
    out = os.path.abspath(sys.argv[1])
    make(out, "d3d11", [build.find_zig()], game=os.path.join(out, "ForceUnleashedNative.exe"))
    return 0


if __name__ == "__main__":
    sys.exit(main())

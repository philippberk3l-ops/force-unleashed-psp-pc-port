#!/usr/bin/env python3
"""Makes runtime/ge_vk_code.inc: the graphics card's programs for Vulkan, ready made, so that a build needs no compiler for them.

    python tools/make_vk_shaders.py [glslang.exe]

Needed again only when g_gd_hlsl in runtime/ge_d3d.inc changes: the game's log says when the two no longer fit. They are the
very programs Direct3D uses. What Direct3D compiles for one way of drawing at a time are numbers here that the card's driver
gets when the pipeline is made (specialization constants).
It needs Khronos' glslang (16.0.0 was used): from the Vulkan SDK, or built with tools/make_glslang.py of the TFU2 Wii port.
Where this comes from: the Vulkan renderer Wastelander121 made for the TFU2 Wii port (its vk_programs, vk_fix and vk_make)."""
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib

RUNTIME = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "runtime")
# the ways of drawing, in the order of vk_spec() in ge_vk.inc: Lethal Alliance's name for each, The Force Unleashed's
MODES = [("TEX_ON", "S_TEX"), ("TFUNC", "S_FUNC"), ("TALPHA", "S_TALPHA"), ("TDOUBLE", "S_DOUBLE"), ("FOG_ON", "S_FOG"), ("ATEST", "S_ATEST"),
         ("AFUNC", "S_AFUNC"), ("CLEARING", "S_CLEAR"), ("DEPAL", "S_DEPAL"), ("VRAMDATA", "S_BLOCK"), ("STALPHA", "S_STENCIL")]


def c_string(text, name):
    """what a string in the C source says"""
    piece = re.compile(r'\s*(?:/\*.*?\*/\s*)*("(?:[^"\\]|\\.)*"|;)', re.S)
    k, out = text.index("=", text.index("static const char *%s" % name)) + 1, []
    while True:
        m = piece.match(text, k)
        if m.group(1) == ";":
            return "".join(out)
        out.append(m.group(1)[1:-1].encode().decode("unicode_escape"))
        k = m.end()


def second_colour(data):
    """glslang makes a second picture of SV_Target1; it is the second colour for blending (location 0, index 1)"""
    w = struct.unpack("<%dI" % (len(data) // 4), data)
    parts, outs, at, done, out = [], set(), 5, 0, list(w[:5])
    while at < len(w):
        n = w[at] >> 16
        parts.append(list(w[at:at + n]))
        if w[at] & 0xFFFF == 59 and w[at + 3] == 3:       # OpVariable, Output
            outs.add(w[at + 2])
        at += n
    for p in parts:
        if p[0] & 0xFFFF == 71 and p[2:] == [30, 1] and p[1] in outs:      # OpDecorate Location 1
            p[3] = 0
            p += [4 << 16 | 71, p[1], 32, 1]
            done += 1
        out += p
    if done != 1:
        sys.exit("glslang gave an unexpected program (no second colour)")
    return struct.pack("<%dI" % len(out), *out)


def main():
    compiler = sys.argv[1] if len(sys.argv) > 1 else shutil.which("glslang") or shutil.which("glslangValidator")
    if not compiler and os.environ.get("VULKAN_SDK"):
        compiler = shutil.which("glslang", path=os.path.join(os.environ["VULKAN_SDK"], "Bin"))
    if not compiler:
        sys.exit(__doc__)
    with open(os.path.join(RUNTIME, "ge_d3d.inc"), encoding="utf-8") as f:
        hlsl = c_string(f.read(), "g_gd_hlsl")
    draw, blit = hlsl.split("cbuffer B ")
    push = "[[vk::push_constant]] cbuffer "
    draw, blit = draw.replace("cbuffer ", push).replace(" : register(b0)", ""), blit.replace(": register(b0)", "", 1)
    modes = "#define SPECIAL 1\n#define TWO_OUTPUTS 1\n" + "".join(
        "[[vk::constant_id(%d)]] const int sc%d = 0;\n#define %s sc%d\n#define %s sc%d\n" % (i, i, a, i, b, i) for i, (a, b) in enumerate(MODES))
    blit = "Texture2D tx : register(t0); SamplerState sm : register(s0);\n" + push + "B " + blit
    out = ["/* ge_vk_code.inc: made by tools/make_vk_shaders.py from g_gd_hlsl in ge_d3d.inc. Don't edit. */",
           "#define VK_CODE_SUM 0x%08Xu" % zlib.crc32(hlsl.encode())]
    tmp = tempfile.mkdtemp()
    try:
        for name, entry, text in (("draw_vs", "vs", draw), ("draw_ps", "ps", modes + draw), ("blit_vs", "vs_blit", blit), ("blit_ps", "ps_blit", blit)):
            with open(os.path.join(tmp, name + ".hlsl"), "w", newline="\n") as f:
                f.write(text)
            p = subprocess.run([compiler, "-D", "-V", "--target-env", "vulkan1.1", "-S", "vert" if "vs" in name else "frag", "-e", entry,
                                "--shift-texture-binding", "10", "--shift-sampler-binding", "20", name + ".hlsl", "-o", name + ".spv"],
                               cwd=tmp, stdin=subprocess.DEVNULL, capture_output=True, text=True, errors="replace")
            if p.returncode:
                sys.exit("%s: %s" % (name, p.stdout.strip()[-2000:]))
            with open(os.path.join(tmp, name + ".spv"), "rb") as f:
                data = f.read()
            if name == "draw_ps":
                data = second_colour(data)
            words = struct.unpack("<%dI" % (len(data) // 4), data)
            out.append("static const uint32_t vk_code_%s[] = {    /* %s */" % (name, entry))
            out += ["    " + ",".join("0x%X" % w for w in words[i:i + 16]) + "," for i in range(0, len(words), 16)]
            out.append("};")
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    with open(os.path.join(RUNTIME, "ge_vk_code.inc"), "w", newline="\n") as f:
        f.write("\n".join(out) + "\n")
    print("Ready: %s" % os.path.join(RUNTIME, "ge_vk_code.inc"))


if __name__ == "__main__":
    main()

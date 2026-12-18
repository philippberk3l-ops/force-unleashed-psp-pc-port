"""restore_cut.py - make a disc patch that brings back cut content, from the user's own ISO.

  python -I tools/restore_cut.py ISO OUT.tfup SWAP [SWAP ...]

A SWAP is one of:
  TARGET=SOURCE   two file names inside DATA_PP.RKV: when the game reads TARGET's entry
                  in the archive directory it gets SOURCE's size, place and checksum,
                  so it loads SOURCE's bytes under TARGET's name.
  level:KEY=OTHER the level list in levels.ini (every copy on the disc) sends the level
                  KEY to the settings of level OTHER.
  asajj-deathstar the cut Asajj Ventress duel on the Death Star, in the place of the
                  first Force Duel (Kento Nion): its gameplay layer RDSFD_003_AV, with the
                  Death Star duel's settings and the Jedi Temple Asajj duel's model and
                  sound lists. Tested: the level loads and the boss bar reads Asajj Ventress.
The patch holds only directory entries and 2-byte level-list links, never game data.
Run the game with --discpatch OUT.tfup.
"""
import struct
import sys


def iso_files(f):
    def read(off, n):
        f.seek(off)
        return f.read(n)
    files = {}

    def walk(lba, size, path):
        d = read(lba * 2048, size)
        o = 0
        while o < size:
            ln = d[o]
            if not ln:
                o = (o // 2048 + 1) * 2048
                continue
            r = d[o:o + ln]
            o += ln
            name = r[33:33 + r[32]]
            if name in (b"\0", b"\1"):
                continue
            p = path + "/" + name.decode("ascii", "replace").split(";")[0]
            elba, esz = struct.unpack_from("<II", r, 2)[0], struct.unpack_from("<I", r, 10)[0]
            if r[25] & 2:
                walk(elba, esz, p)
            else:
                files[p.upper()] = (elba, esz)
    pvd = read(16 * 2048, 2048)
    walk(struct.unpack_from("<I", pvd, 158)[0], struct.unpack_from("<I", pvd, 166)[0], "")
    return files, read


def rkv_dir(read, base):
    magic, count, names_sz, _, _, dir_off = struct.unpack_from("<4sIIIII", read(base, 0x80))
    if magic != b"RKV2":
        sys.exit("DATA_PP.RKV is not an RKV2 archive")
    ent = read(base + dir_off, count * 20)
    names = read(base + dir_off + count * 20, names_sz)
    out = {}
    for i in range(count):
        no, flags, sz, off, crc = struct.unpack_from("<IIIII", ent, i * 20)
        nm = names[no:names.index(b"\0", no)].decode("latin-1").lower()
        out[nm] = (base + dir_off + i * 20, no, flags, sz, off, crc)
    return out


def level_links(read, base, d):
    """Every copy of levels.ini.bni (loose and inside the .BPK packs) as (ISO offset, bytes)."""
    copies = []
    if "levels.ini.bni" in d:
        e = d["levels.ini.bni"]
        copies.append(base + e[4])
    for nm, e in d.items():
        if not nm.endswith(".bpk"):
            continue
        pb = base + e[4]
        for sub, se in rkv_dir(read, pb).items():
            if sub == "levels.ini.bni":
                copies.append(pb + se[4])
    size = d["levels.ini.bni"][3]
    return [(off, read(off, size)) for off in copies]


def bni_level_nodes(data):
    """The 'level = NAME' lines of levels.ini.bni: {NAME: (node offset, section index)}."""
    _, n, _, so, ao = struct.unpack_from("<5I", data, 0x20)
    t, a = 0x40 + so + 4, 0x40 + ao

    def s(i):
        p = t + 4 * i
        return data[p:data.index(b"\0", p)].decode("latin-1")
    out = {}
    for i in range(n):
        p = 0x44 + 16 * i
        kind, _, name, val, x = struct.unpack_from("<5H", data, p)
        if kind != 1:
            if out:
                break                                  # the level list is the first block
            continue
        if s(name) == "level":
            out[s(struct.unpack_from("<H", data, a + 2 * (val + 2))[0])] = (p + 8, x)
    return out


PRESETS = {
    "asajj-deathstar": [
        "level:RDS66FD_001_FC=RDSFD_001_CD",
        "RDSFD_001_CD.lv3.bni=RDSFD_003_AV.lv3.bni",
        "RDS66FD_001_FC.model.bni=RJTFD_001_AV.model.bni",
        "RDS66FD_001_FC.sound.bni=RJTFD_001_AV.sound.bni",
    ],
}


def main():
    if len(sys.argv) < 4:
        sys.exit(__doc__)
    with open(sys.argv[1], "rb") as f:
        files, read = iso_files(f)
        base = files["/PSP_GAME/USRDIR/DATA_PP.RKV"][0] * 2048
        d = rkv_dir(read, base)
        patches = []
        copies = None
        args = []
        for a in sys.argv[3:]:
            args += PRESETS.get(a.lower(), [a])
        for swap in args:
            if swap.startswith("level:"):
                key, other = swap[6:].split("=", 1)
                copies = copies or level_links(read, base, d)
                for off, data in copies:
                    lv = bni_level_nodes(data)
                    if key not in lv or other not in lv:
                        sys.exit(f"no level {key if key not in lv else other} in levels.ini")
                    patches.append((off + lv[key][0], struct.pack("<H", lv[other][1])))
                print(f"level {key} -> settings of {other} ({len(copies)} copies of levels.ini)")
                continue
            tgt, src = (s.strip().lower() for s in swap.split("=", 1))
            if tgt not in d or src not in d:
                sys.exit(f"not in DATA_PP.RKV: {tgt if tgt not in d else src}")
            t, s = d[tgt], d[src]
            patches.append((t[0], struct.pack("<IIIII", t[1], t[2], s[3], s[4], s[5])))
            print(f"{tgt} -> {src} ({s[3]} bytes)")
    with open(sys.argv[2], "wb") as o:
        o.write(b"TFUP" + struct.pack("<I", len(patches)))
        for off, data in patches:
            o.write(struct.pack("<QI", off, len(data)) + data)
    print(f"{len(patches)} patches written to {sys.argv[2]}")


if __name__ == "__main__":
    main()

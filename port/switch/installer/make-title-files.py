#!/usr/bin/env python3
"""The two files of the HOME menu icon's title, as far as a PC can make them.

Usage: make-title-files.py MAIN(nso) MAIN_NPDM ICON_JPG NAME AUTHOR VERSION TITLE_ID BUILD_ROMFS OUT_FOLDER

Writes program.nca (the launcher) and control.nca (name and icon) with a plain header. A console only reads them with
the header encrypted, under a key that is the console's: the installer does that there (title_install.cpp), and makes
the third file, which has the hashes of these two. No key of a console is needed or used here.

Formats: https://switchbrew.org/wiki/NCA, NPDM, RomFS.
"""
import hashlib
import secrets
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

MEDIA = 0x200
LANGUAGES = ["AmericanEnglish", "BritishEnglish", "Japanese", "French", "German", "LatinAmericanSpanish", "Spanish", "Italian",
             "Dutch", "CanadianFrench", "Portuguese", "Russian", "Korean", "TraditionalChinese", "SimplifiedChinese",
             "BrazilianPortuguese"]


def sha(data):
    return hashlib.sha256(data).digest()


def pad(data, to):
    return data + bytes(-len(data) % to)


def pfs0(files):
    names, entries, body = b"", b"", b""
    for name, data in files:
        entries += struct.pack("<QQII", len(body), len(data), len(names), 0)
        names += name.encode() + b"\0"
        body += data
    head = 16 + len(entries)
    names = names + bytes(-(head + len(names)) % 0x20)
    return b"PFS0" + struct.pack("<III", len(files), len(names), 0) + entries + names + body


def hashed_pfs0(files, block=0x10000):
    """Section with a table of hashes before the files, and its file system header."""
    fs = pfs0(files)
    table = b"".join(sha(fs[i:i + block]) for i in range(0, len(fs), block))
    start = len(pad(table, MEDIA))
    header = struct.pack("<HBBB3x", 2, 1, 2, 1) + sha(table) + struct.pack("<IIQQQQ", block, 2, 0, len(table), start, len(fs))
    return pad(pad(table, MEDIA) + fs, MEDIA), pad(header, 0x200)


def hashed_romfs(romfs, block=0x4000):
    """RomFS under five levels of hashes, each level padded to whole blocks."""
    levels = [pad(romfs, block)]
    for _ in range(5):
        below = levels[0]
        levels.insert(0, pad(b"".join(sha(below[i:i + block]) for i in range(0, len(below), block)), block))
    header = struct.pack("<HBBB3x", 2, 0, 3, 1) + b"IVFC" + struct.pack("<III", 0x20000, 0x20, 7)
    at = 0
    for level in levels:
        header += struct.pack("<QQII", at, len(level), 14, 0)
        at += len(level)
    header += bytes(0x20) + sha(levels[0])
    return b"".join(levels), pad(header, 0x200)


def nca(content_type, title, section, fs_header, sign=None):
    assert len(section) % MEDIA == 0 and len(fs_header) == 0x200
    size = 0xC00 + len(section)
    head = b"NCA3" + struct.pack("<BBBBQQIIB15x16x", 0, content_type, 0, 0, size, title, 0, 0x000C1100, 0)
    head += pad(struct.pack("<IIII", 0xC00 // MEDIA, size // MEDIA, 1, 0), 0x40)
    head = pad(head + sha(fs_header), 0x200)
    second = sign(head) if sign else bytes(0x100)
    return bytes(0x100) + second + head + pad(fs_header, 0x800) + section


# ---- The second signature: by a key that is made here, put into the program's own npdm, and then thrown away -----------
def prime(bits):
    while True:
        n = secrets.randbits(bits) | 3 << (bits - 2) | 1
        if any(n % p == 0 for p in (3, 5, 7, 11, 13, 17, 19, 23, 29, 31, 37)) or (n - 1) % 65537 == 0:
            continue
        d, s = n - 1, 0
        while d % 2 == 0:
            d, s = d // 2, s + 1
        for _ in range(24):
            x = pow(secrets.randbelow(n - 3) + 2, d, n)
            if x in (1, n - 1):
                continue
            for _ in range(s - 1):
                x = x * x % n
                if x == n - 1:
                    break
            else:
                break
        else:
            return n


def new_key():
    p, q = prime(1024), prime(1024)
    return p * q, pow(65537, -1, (p - 1) * (q - 1))


def mgf(seed, size):
    return b"".join(sha(seed + struct.pack(">I", i)) for i in range(size // 32 + 1))[:size]


def pss(n, d, message):
    salt = secrets.token_bytes(32)
    h = sha(bytes(8) + sha(message) + salt)
    db = bytes(256 - 32 - 32 - 2) + b"\1" + salt
    masked = bytearray(a ^ b for a, b in zip(db, mgf(h, len(db))))
    masked[0] &= 0x7F
    return pow(int.from_bytes(bytes(masked) + h + b"\xbc", "big"), d, n).to_bytes(256, "big")


def make_nacp(name, author, version, title):
    n = bytearray(0x4000)
    for i in range(16):
        n[i * 0x300:i * 0x300 + 0x200] = pad(name.encode(), 0x200)
        n[i * 0x300 + 0x200:i * 0x300 + 0x300] = pad(author.encode(), 0x100)
    struct.pack_into("<I", n, 0x302C, 0xFFFF)                       # every language has the name and the icon
    n[0x3040:0x3060] = b"\xff" * 0x20                               # no age ratings
    n[0x3060:0x3070] = pad(version.encode(), 0x10)
    struct.pack_into("<QQ", n, 0x3070, title + 0x1000, 0)           # add-ons' ids; no save data on the console
    n[0x30F0] = 2                                                   # LogoType: no line about a licence
    return bytes(n)


def main(argv):
    if len(argv) != 10:
        raise SystemExit(__doc__)
    main_file, npdm_file, icon_file, name, author, version, title, build_romfs, out = argv[1:]
    title, out = int(title, 16), Path(out)
    out.mkdir(parents=True, exist_ok=True)

    npdm = bytearray(Path(npdm_file).read_bytes())
    aci0, _, acid = struct.unpack_from("<III", npdm, 0x70)
    if npdm[:4] != b"META" or npdm[acid + 0x200:acid + 0x204] != b"ACID" or struct.unpack_from("<Q", npdm, aci0 + 0x10)[0] != title:
        raise SystemExit("main.npdm: not one for this title")
    n, d = new_key()
    npdm[acid + 0x100:acid + 0x200] = n.to_bytes(256, "big")
    section, fs_header = hashed_pfs0([("main", Path(main_file).read_bytes()), ("main.npdm", bytes(npdm))])
    (out / "program.nca").write_bytes(nca(0, title, section, fs_header, lambda head: pss(n, d, head)))

    icon = Path(icon_file).read_bytes()
    if icon[:2] != b"\xff\xd8" or len(icon) > 0x20000:
        raise SystemExit("the icon has to be a JPEG of 128 KB at most")
    with tempfile.TemporaryDirectory(dir=out) as work:
        files = Path(work) / "control"
        files.mkdir()
        (files / "control.nacp").write_bytes(make_nacp(name, author, version, title))
        for language in LANGUAGES:
            (files / f"icon_{language}.dat").write_bytes(icon)
        subprocess.run([build_romfs, str(files), str(Path(work) / "romfs.bin")], check=True)
        romfs = (Path(work) / "romfs.bin").read_bytes()
    section, fs_header = hashed_romfs(romfs)
    (out / "control.nca").write_bytes(nca(2, title, section, fs_header))


if __name__ == "__main__":
    main(sys.argv)

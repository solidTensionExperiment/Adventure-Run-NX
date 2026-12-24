#!/usr/bin/env python3
"""Builds and runs host_test.cpp and checks what it wrote. Linux, or Windows with g++ in WSL; Pillow and pycryptodome.

Usage: check_host_test.py ROM GAME_NRO TITLE_FOLDER(program.nca, control.nca) FONT_TTF WORK_FOLDER [KNOWN.keys]

KNOWN.keys: a console's own list of shaders, to compare the one made from the ROM with.
"""
import hashlib
import shutil
import struct
import subprocess
import sys
from pathlib import Path

from Crypto.Cipher import AES
from Crypto.Hash import SHA256
from Crypto.PublicKey import RSA
from Crypto.Signature import pss
from PIL import Image

here = Path(__file__).resolve().parent
rom, nro, title, font, work = [Path(a).resolve() for a in sys.argv[1:6]]
known = Path(sys.argv[6]).resolve() if len(sys.argv) > 6 else None
KEY = bytes((i * 7 + 1) & 0xFF for i in range(32))
TITLE = 0x0541525F4E580000
sha = lambda b: hashlib.sha256(b).digest()


windows = sys.platform == "win32"


def linux(p):
    """A path as the compiler and the test see it."""
    p = str(p).replace("\\", "/")
    return f"/mnt/{p[0].lower()}{p[2:]}" if windows and p[1:2] == ":" else p


def run(command, **options):
    before = ["wsl.exe", "--cd", str(work), "--"] if windows else []
    return subprocess.run(before + [linux(c) for c in command], cwd=work, **options)


def check(what, good):
    print(("ok    " if good else "FAIL  ") + what)
    check.bad += not good


check.bad = 0


def open_header(data):
    out = b""
    for sector in range(6):
        tweak = int.from_bytes(AES.new(KEY[16:], AES.MODE_ECB).encrypt(sector.to_bytes(16, "big")), "little")
        for at in range(sector * 0x200, sector * 0x200 + 0x200, 16):
            t = tweak.to_bytes(16, "little")
            x = bytes(a ^ b for a, b in zip(data[at:at + 16], t))
            out += bytes(a ^ b for a, b in zip(AES.new(KEY[:16], AES.MODE_ECB).decrypt(x), t))
            tweak = tweak << 1 ^ (0x87 if tweak >> 127 else 0)
            tweak &= (1 << 128) - 1
    return out


def files_of(p):
    count, names = struct.unpack_from("<II", p, 4)
    table = 16 + count * 24
    found = {}
    for i in range(count):
        at, size, name = struct.unpack_from("<QQI", p, 16 + i * 24)
        name = p[table + name:].split(b"\0")[0].decode()
        found[name] = p[table + names + at:table + names + at + size]
    return found


def section(name, data, kind):
    h = open_header(data)
    check(f"{name}: header opens, type, size, title", h[0x200:0x204] == b"NCA3" and h[0x205] == kind and
          struct.unpack_from("<QQ", h, 0x208) == (len(data), TITLE))
    start, end = struct.unpack_from("<II", h, 0x240)
    check(f"{name}: section and its header's hash", end * 0x200 == len(data) and h[0x280:0x2A0] == sha(h[0x400:0x600]) and h[0x404] == 1)
    return h, h[0x400:0x600], data[start * 0x200:end * 0x200]


def hashed_files(name, fs, body):
    block, _, table, table_size, at, size = struct.unpack_from("<IIQQQQ", fs, 0x28)
    hashes, p = body[table:table + table_size], body[at:at + size]
    check(f"{name}: hashes of the files", fs[8:0x28] == sha(hashes) and
          hashes == b"".join(sha(p[i:i + block]) for i in range(0, size, block)))
    return files_of(p)


shutil.rmtree(work, ignore_errors=True)
(work / "browse/Folder").mkdir(parents=True)
for i in range(12):
    (work / f"browse/Game {i}.{('z64', 'N64', 'v64')[i % 3]}").touch()
(work / "browse/notes.txt").touch()
(work / "card/switch").mkdir(parents=True)
(work / "art.rgba").write_bytes(Image.open(here / "../loading_art.png").convert("RGBA").tobytes())
run(["g++", "-std=c++20", "-DSETUP_CARD=\"card\"", "-O2", "-Wall", "-Wextra", "-g", "-fsanitize=address,undefined", "-I", here,
                "-I", here / "../../../lib/N64ModernRuntime/thirdparty/xxHash", here / "host_test.cpp", here / "setup.cpp",
                here / "shader_list.cpp", here / "screens.cpp", here / "title_files.cpp", "-o", work / "host_test"], check=True)
dumps = {"z64": rom.read_bytes()}
b = bytearray(dumps["z64"])
b[0::2], b[1::2] = b[1::2], b[0::2]
dumps["v64"] = bytes(b)
b = bytearray(dumps["z64"])
b[0::4], b[1::4], b[2::4], b[3::4] = b[3::4], b[2::4], b[1::4], b[0::4]
dumps["n64"] = bytes(b)
folder = work / "card/switch/adventurerunnx"
lists = []
for kind, data in dumps.items():
    shutil.rmtree(folder, ignore_errors=True)
    (work / f"rom.{kind}").write_bytes(data)
    done = run([work / "host_test", work / f"rom.{kind}", nro, title / "program.nca", title / "control.nca", font],
               capture_output=True, text=True, encoding="utf-8")
    print(done.stdout + done.stderr if kind == "z64" or done.returncode else kind)
    check(f"{kind}: runs, second time keeps the files", done.returncode == 0 and "rom 0\n" in done.stdout and
          "nro as rom 3, missing 1" in done.stdout and "game 0, rom 0, shaders 1" in done.stdout and "game 1, rom 1, shaders 1" in done.stdout)
    check(f"{kind}: game and ROM", (folder / "BeetleAdventureRacing.nro").read_bytes() == nro.read_bytes() and
          (folder / "bar.n64.us.z64").read_bytes() == dumps["z64"])
    check(f"{kind}: nothing half-written is left", not [p for p in folder.rglob("*") if p.suffix in (".part", ".new")])
    lists.append((folder / "shaders/GLideN64.f0c3613e.OpenGL.keys").read_bytes())
check("the same shaders from every dump", len(set(lists)) == 1)
if known:
    check("the same shaders as the console's own list, byte for byte", known.read_bytes() == lists[0])

sealed = [(work / f"sealed{i}.nca").read_bytes() for i in range(3)]
h, fs, body = section("program", sealed[0], 0)
files = hashed_files("program", fs, body)
npdm = files["main.npdm"]
aci0, _, acid = struct.unpack_from("<III", npdm, 0x70)
check("program: main and main.npdm", files["main"][:4] == b"NSO0" and struct.unpack_from("<Q", npdm, aci0 + 0x10)[0] == TITLE)
try:
    key = RSA.construct((int.from_bytes(npdm[acid + 0x100:acid + 0x200], "big"), 65537))
    pss.new(key, salt_bytes=32).verify(SHA256.new(h[0x200:0x400]), h[0x100:0x200])
    check("program: second signature, by the key in main.npdm", True)
except ValueError:
    check("program: second signature, by the key in main.npdm", False)

h, fs, body = section("control", sealed[1], 2)
magic, version, size, count = struct.unpack_from("<4sIII", fs, 8)
good, expected, level = magic == b"IVFC" and count == 7, fs[0xC8:0xE8], None
for i in range(6):
    at, size, log, _ = struct.unpack_from("<QQII", fs, 0x18 + i * 24)
    level = body[at:at + size]
    blocks = b"".join(sha(level[k:k + (1 << log)]) for k in range(0, size, 1 << log))
    good = good and expected[:len(blocks)] == blocks and not any(expected[len(blocks):])
    expected = level
check("control: all six levels of hashes", good)
check("control: name and icon", b"Adventure Run NX\0" in level and level.count((here / "../icon.jpg").read_bytes()) == 16)

h, fs, body = section("meta", sealed[2], 1)
(name, cnmt), = hashed_files("meta", fs, body).items()
check("meta: name", name == f"Application_{TITLE:016x}.cnmt" and struct.unpack_from("<QI", cnmt) == (TITLE, 0) and cnmt[12] == 0x80)
extended, contents = struct.unpack_from("<HH", cnmt, 0xE)
good = extended == 16 and contents == 2 and len(cnmt) == 0x20 + 16 + 2 * 0x38 + 0x20
for i, kind in enumerate((1, 2)):
    e = cnmt[0x30 + i * 0x38:0x30 + i * 0x38 + 0x38]
    good = good and e[:32] == sha(sealed[i]) and e[32:48] == e[:16] and int.from_bytes(e[48:53], "little") == len(sealed[i]) and e[54] == kind
check("meta: hashes, ids, sizes and types of the other two", good)

for p in sorted(work.glob("page_*.rgba")):
    Image.frombytes("RGBA", (1280, 720), p.read_bytes()).convert("RGB").save(p.with_suffix(".png"))
    p.unlink()
print(f"{check.bad} failed" if check.bad else "all good")
sys.exit(check.bad != 0)

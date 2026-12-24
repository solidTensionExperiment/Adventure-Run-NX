"""The files of a release: the two that the port's updater looks for (port/switch/platform/updater_switch.cpp), and the installer.

    python scripts/make-update.py dist/switch/adventurerunnx/BeetleAdventureRacing.nro <folder> [dist/switch/AdventureRunNX-Installer.nro]

Copies the .nro into the folder and writes update.txt beside it, with the version from the program itself. All are attached to a
GitHub release whose tag is "v" and the version, for example v1.1.9; the one marked "Latest" is what the consoles find.
"""
import hashlib
import pathlib
import re
import shutil
import struct
import sys

nro, folder = pathlib.Path(sys.argv[1]), pathlib.Path(sys.argv[2])
data = nro.read_bytes()
assert data[0x10:0x14] == b"NRO0", "not a .nro"
assets = struct.unpack_from("<I", data, 0x18)[0]                    # the size of the program: the icon and the NACP follow it
assert data[assets:assets + 4] == b"ASET", "no NACP in it"
nacp = assets + struct.unpack_from("<Q", data, assets + 0x18)[0]
version = data[nacp + 0x3060:nacp + 0x3070].split(b"\0")[0].decode()
header = (pathlib.Path(__file__).parent.parent / "port/switch/platform/platform.h").read_text(encoding="utf-8")
assert re.fullmatch(r"\d{1,4}\.\d{1,4}\.\d{1,4}", version), version
assert f'"{version}"' in header, f"the .nro is {version}, platform.h is not"
folder.mkdir(parents=True, exist_ok=True)
shutil.copyfile(nro, folder / "BeetleAdventureRacing.nro")
text = f"adventure-run-nx 1\nversion={version}\nsize={len(data)}\nsha256={hashlib.sha256(data).hexdigest()}\n"
(folder / "update.txt").write_bytes(text.encode())
if len(sys.argv) > 3:       # for the first time: it has to carry this very .nro
    installer = pathlib.Path(sys.argv[3]).read_bytes()
    assert data in installer, "the installer has another version of the game in it: build it again"
    (folder / "AdventureRunNX-Installer.nro").write_bytes(installer)
print(text, end="")

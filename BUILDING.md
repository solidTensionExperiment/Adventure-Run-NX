# Building

From your ROM to `BeetleAdventureRacing.nro`. Steps 1 to 3 are needed once.

## What you need

* Your own dump of *Beetle Adventure Racing!* (USA), SHA-1 `e5ab4d226c08d22f68a2edcc48870203e67454b8`
* [devkitPro](https://devkitpro.org) with `switch-dev`, `switch-sdl2`, `switch-mesa` and `switch-libdrm_nouveau`; on Windows also
  `cmake` and `ninja` in its MSYS2 (`pacman -S cmake ninja`)
* git, CMake, Ninja and a C++20 compiler for the PC, for the recompiler itself; Python 3 for the installer
* Linux or WSL for step 2

## 1. The recompiler

```sh
bash scripts/setup.sh        # Windows: scripts\setup.ps1
```

This builds `N64Recomp` from `lib/N64Recomp` and puts it in the repository's root.

## 2. The game as an ELF with symbols

N64Recomp reads the game's code from an ELF that knows its functions and its 133 loadable modules. The decompilation
project makes it from your ROM: get [BeetleDecomp](https://github.com/bryankruman/BeetleDecomp) (this port was made with commit `812bb7c`), set it up as its README
says, and run `make extract`, `make` and `make recomp` there. Then, in this repository:

```sh
DECOMP_DIR=/path/to/BeetleDecomp bash scripts/fetch-elf.sh        # copies build/recomp.elf to elf/recomp.elf
```

## 3. Recompile

```sh
bash scripts/recomp-switch.sh /path/to/your-rom.z64
```

N64Recomp writes `RecompiledFuncs/`, and `scripts/fix-recompiled.sh` makes the changes the port needs in it. The second
script is not optional: it checks each of its own rules and stops if one no longer fits.

## 4. The .nro

```powershell
powershell -ExecutionPolicy Bypass -File scripts\build-switch.ps1
```

On Linux, WSL or in devkitPro's MSYS2 shell: `bash scripts/build-switch.sh`. The script fetches GLideN64 at the pinned
revision into `lib/GLideN64/`, applies `port/switch/patches/gliden64-switch.patch` and builds
`dist/switch/adventurerunnx/BeetleAdventureRacing.nro`. Then it builds the installer with that file inside
(`port/switch/installer/`), `dist/switch/AdventureRunNX-Installer.nro`.

Copy that folder to the SD card's `switch/` folder with your ROM in it; [README-SWITCH.md](port/switch/README-SWITCH.md) goes on from
there, with the optional HD textures too.

## Never commit

The ROM, the ELF, `RecompiledFuncs/`, `hd_textures.bin` or anything else made from the game. `.gitignore` covers them.

## The PC version

It is not in this repository: see
[beetle-adventure-racing-recomp](https://github.com/danielgomesvieira2000/beetle-adventure-racing-recomp).

## 5. A release that the consoles find

From 1.1.8 on the game looks at this repository's latest release. For a new version:

1. Raise the version in `port/switch/platform/platform.h` (`kPortVersion`) and `port/switch/CMakeLists.txt` (`nx_generate_nacp`), both the same, three numbers, and build.
2. `python scripts/make-update.py dist/switch/adventurerunnx/BeetleAdventureRacing.nro <folder> dist/switch/AdventureRunNX-Installer.nro` writes the three files of the release into the folder.
3. Make a release with the tag `v<version>`, for example `v1.1.9`, attach the three files under the names they have, and publish it as the latest release.
   `BeetleAdventureRacing.nro` and `update.txt` are for the updater; `AdventureRunNX-Installer.nro` is for whoever has nothing yet.

The consoles compare the numbers: only a higher version than their own is offered. `update.txt` has the size and the SHA-256 of the `.nro`; a file that does not match is not installed.

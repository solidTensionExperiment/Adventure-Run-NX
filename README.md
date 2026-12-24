# Adventure Run NX

**An unofficial port of the Beetle Adventure Racing!**

The N64 game (USA) running natively on the Nintendo Switch, as a homebrew `.nro` for consoles running Atmosphère. The game's own code is recompiled ahead of time for the Switch's processor with
[N64Recomp](https://github.com/N64Recomp/N64Recomp), and drawn by [GLideN64](https://github.com/gonetz/GLideN64) on OpenGL.
It is not an emulator.

> **No game data is included**, here or in any build: no ROM, no textures, no sound. You need your own dump of the USA
> cartridge. This project has no connection with Nintendo, Electronic Arts, Paradigm or Volkswagen.

## What it does

* Races, the flight over the track, results, replays and the intro in 16:9, with the HUD at the screen's edges
* Four resolutions, from the N64's 320x240 up to 1280x960, and 30, 45 or 60 frames per second, changed while playing and kept apart for the dock and handheld mode
* Anti-aliasing, and a longer view than the original's
* Automatic overclock in handheld mode: the clocks rise only when the game needs it, which saves battery
* Optional HD textures (4x), which you make on a PC from your own ROM
* Joy-Cons, Pro Controller, Nintendo's N64 controller and up to four players, three custom profiles with free button mapping, steering by
  tilting the controller with its own settings for each profile, and the right stick to look around or as four more buttons
* Vibration where the N64 game used the Rumble Pak
* English, German and French as in the original, and Portuguese (Brazil) and Spanish
* Its options in the game's own menus, in the game's own style: resolution, frame rate, 16:9 or 4:3, anti-aliasing, HD textures, controls and rumble
* Four save states with pictures, from the pause menu and the main menu
* Updates from this page's [releases](https://github.com/solidTensionExperiment/Adventure-Run-NX/releases): the game says when there is one, and asks before it downloads anything
* A menu over the game as well, with − and + held for two seconds
* Saves in the same Controller Pak format as the PC port

**Status, version 1.2.0:** fully playable, with the features listed above, including save states, customizable controls, gyro steering, multiple video options and five languages. Version 1.1.10 was verified on a console; 1.2.0 changes only the loading picture and the version number.

## Playing

You need a Switch running Atmosphère and your own dump of the **USA** cartridge (`.z64`, `.n64` or `.v64`); other regions and
revisions are rejected.

Each release has two files to choose from:

| File | For |
|---|---|
| `AdventureRunNX-Installer.nro` | **the first installation: use this one** |
| `BeetleAdventureRacing.nro` | updates only, for a game that is already installed |

You rarely need the second one yourself: when the console is online, the game says at start that there is a new version and installs it if you
choose so ([Updates](#updates)). (`update.txt` is for the game's updater.)

### First installation

1. Download `AdventureRunNX-Installer.nro` from the [latest release](https://github.com/solidTensionExperiment/Adventure-Run-NX/releases/latest)
   and put it in the SD card's `switch/` folder. Put your ROM anywhere on the card.
2. Open hbmenu and start *Adventure Run NX Installer*. It asks where your ROM is and does the rest: it copies the game and the ROM to
   `sdmc:/switch/adventurerunnx/`, makes the shaders from your ROM, and puts an icon on the HOME menu.
3. Start *Adventure Run NX* from that icon. You can delete the installer.

The icon needs sigpatches on the console. Without them, start hbmenu **through a game, holding R while you launch it**, not from the Album,
and pick *Adventure Run NX* there.

**Without the installer:** put `BeetleAdventureRacing.nro` and your ROM (any file name) in `sdmc:/switch/adventurerunnx/` and start it from hbmenu
in the same way. There is no icon then, and the game stutters at first while it makes its shaders.

Coming from 1.1.9 or older, the game renames its old folder at the first start, with the ROM, saves, settings and HD
textures in it.

### Controls

| Button | In a race (*Standard* profile) |
|---|---|
| ZR / ZL | gas / brake |
| Y / B | shift up / shift down |
| Left stick | steer |
| Right stick | look around; pressed (R3): mirror |
| X | camera |
| A | hand brake |
| L or R | horn |
| + / − | pause / abort |
| − and + held 2 s | the port's menu (N64 controller: Z or ZR and Start) |

* **Custom profiles and gyro:** *Options > Controller*, then the player. **Y** switches gyro steering on or off for the profile shown.
* **Video:** *Options > Video > More Options* has resolution, frame rate, 16:9 or 4:3, anti-aliasing, brightness, contrast, HD textures,
  shaders (beta, can cause glitches) and Auto Overclock. Dock and handheld mode keep their own values. If races run slowly, try *Medium*.
* **Save states:** four slots, under *Load State* in the main menu and in the pause menu. They do not replace the game's own save.

### Updates

When the console is online, the game says at start if there is a newer version, and downloads nothing until you choose *Update Now*.
The previous version stays as `BeetleAdventureRacing.nro.bak`. Saves and settings are not touched. `update_check=0` turns this off.

If the console is never online, download `BeetleAdventureRacing.nro` from the latest release and put it over the one in `sdmc:/switch/adventurerunnx/`.

### Settings and saves

Everything is in `sdmc:/switch/adventurerunnx/`: `settings.ini` (written at every start with each key explained),
`mempak_p0.pak` (the save, the same format as the PC port's) and `states/` (the save states).

### HD textures (optional)

They are made on a PC from your own ROM and must not be shared. You need Python 3 with numpy and Pillow, a GPU with Vulkan,
[Real-ESRGAN](https://github.com/xinntao/Real-ESRGAN/releases/tag/v0.2.5.0), and Linux or WSL for the first step.

1. Write the ROM's textures to a folder with the [host test](port/switch/hosttest/README.md) (last section).
2. `python scripts/make-hd-textures.py <rom.z64> <that folder> <realesrgan folder> <work folder> hd_textures.bin`
3. Copy `hd_textures.bin` (about 118 MB) into the game folder.

### When something goes wrong

Send `bar.log` **and** `bar.prev.log` from the game folder with your report; after a crash, the crashed run's log is `bar.prev.log`.
If the picture disappears while the game goes on, delete `shaders/` once.

## Limitations

* **Stutters at first, without the installer.** The game stutters while it builds its shaders, the first time each effect appears on screen.
  The shaders are saved, so after that the same stutter does not happen again. The installer makes the list of them from your ROM
  beforehand; an effect that is not in it can still cause one stutter. Each start builds the ones in the list, which adds some
  seconds to the loading screen.

## Building

You need:

* Your ROM (USA), SHA-1 `e5ab4d226c08d22f68a2edcc48870203e67454b8`
* [devkitPro](https://devkitpro.org) with `switch-dev`, `switch-sdl2`, `switch-mesa` and `switch-libdrm_nouveau`; on Windows also
  `cmake` and `ninja` in its MSYS2
* git, CMake, Ninja, Python 3 and a C++20 compiler for the PC
* Linux or WSL for step 2

Steps 1 to 3 are needed once.

**1. Build the recompiler** (Windows: `scripts\setup.ps1`):

```sh
bash scripts/setup.sh
```

**2. Make the game's ELF.** Set up [BeetleDecomp](https://github.com/bryankruman/BeetleDecomp) (commit `812bb7c`) as its README says,
run `make extract`, `make` and `make recomp` there, then here:

```sh
DECOMP_DIR=/path/to/BeetleDecomp bash scripts/fetch-elf.sh
```

**3. Recompile:**

```sh
bash scripts/recomp-switch.sh /path/to/your-rom.z64
```

**4. Build the `.nro`** (Linux, WSL or MSYS2: `bash scripts/build-switch.sh`):

```powershell
powershell -ExecutionPolicy Bypass -File scripts\build-switch.ps1
```

The results are `dist/switch/adventurerunnx/BeetleAdventureRacing.nro` and `dist/switch/AdventureRunNX-Installer.nro`. Never commit the ROM, the ELF, `RecompiledFuncs/`,
`hd_textures.bin` or anything else made from the game.

## Documentation

| | |
|---|---|
| [Changelog](CHANGELOG.md) | what each version changed |
| [Engineering notes](port/switch/PORT-NOTES.md) | how the port works, with the measurements |
| [Host test](port/switch/hosttest/README.md) | runs the same code on Linux without a console |
| [Technical reference](docs/technical/README.md) | the game, its engine, the recompilation and the runtime |

## Where it comes from

This repository has only what the Switch build needs. It continues the PC port
[beetle-adventure-racing-recomp](https://github.com/danielgomesvieira2000/beetle-adventure-racing-recomp) (at commit `6497e67`),
which has the PC version, its launcher and the rest of the working notes. The Switch platform layer, the renderer's changes and the parts of
`src/`, `scripts/` and `lib/N64ModernRuntime` that serve them were added here.

## Credits

* **Daniel Gomes Vieira** ([@danielgomesvieira2000](https://github.com/danielgomesvieira2000)): the PC port this one is built on, with its
  widescreen, draw distance and Controller Pak work
* **Bryan Kruman** ([@bryankruman](https://github.com/bryankruman)): the original BeetleRecomp and
  [BeetleDecomp](https://github.com/bryankruman/BeetleDecomp)
* **SynaMax** ([@synamaxmusic](https://github.com/synamaxmusic)) and **LLONSIT**:
  [bar-decomp](https://github.com/synamaxmusic/bar-decomp) and its notes
* **Wiseguy** ([@Mr-Wiseguy](https://github.com/Mr-Wiseguy)) and the contributors of N64Recomp and
  [N64ModernRuntime](https://github.com/N64Recomp/N64ModernRuntime)
* **gonetz** and the contributors of GLideN64
* **[DK64Recomp-NX](https://github.com/Trinalord777/DK64Recomp-NX)**: the Switch platform layer started from it
* **devkitPro**, **switchbrew** (libnx) and the **Mesa** and nouveau developers
* **[Real-ESRGAN](https://github.com/xinntao/Real-ESRGAN)**: the tool that enlarges the HD textures

## License

[AGPL-3.0](COPYING), like the project it continues; libraries keep their own licenses
([THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)). Read the note on GLideN64's license there before you give a built `.nro` to anybody.

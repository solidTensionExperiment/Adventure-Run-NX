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

**Status, version 1.1.9:** playable. 0.5.7 was raced on a console in handheld mode at 30 frames/s with rare hitches, and 0.5.8 and 0.5.9 were played there too.
0.6.0 runs on a console too. So does 0.6.1. 0.7.0 adds save states, five screen shaders and clearer fences in the HD textures; 1.0 adds a choice between 16:9 and the original 4:3, and mends loading a Beetle Battle's state after a restart; 1.1 puts the port's options, rumble and save states into the game's own menus and leaves the screen shaders out; 1.1.1 adds Portuguese (Brazil), raises and lowers the clocks by itself in handheld mode, and brings the shaders back as a beta; 1.1.2 shows a picture of the game and tips about the port while it loads; 1.1.3 shows the legs of the curve signs from afar, offers a save state after a championship race, mends a flash in the menus with a shader on and has a PVM Monitor shader in place of Scanlines; 1.1.4 has three custom control profiles, steering by gyro with its own settings for every profile, a page for the controls in the pause menu, 30, 45 or 60 frames per second, separate video options for the dock and handheld mode, and texts that stay inside their boxes; 1.1.5 has brightness and contrast for the game's picture, three strengths of anti-aliasing and *Medium* as handheld mode's first resolution; 1.1.6 mends the gaps in the music when the menus change in Portuguese; 1.1.7 has new tips while it loads, in German and French too; 1.1.8 finds newer versions by itself and installs them when you say so; 1.1.9 speaks Spanish, and German and French stay chosen for the next start. The versions from 1.0 on were checked on Linux with the port's host test, not everything also on a console.

## Documentation

| | |
|---|---|
| [Playing](port/switch/README-SWITCH.md) | installation, controls, settings, HD textures, what to do when something goes wrong |
| [Building](BUILDING.md) | from your ROM to the `.nro` |
| [Engineering notes](port/switch/PORT-NOTES.md) | how the port works, version by version, with the measurements |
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

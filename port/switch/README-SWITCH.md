# Adventure Run NX

*An unofficial port of the Beetle Adventure Racing!, for a modded Nintendo Switch.*

The PC port's recompiled game and runtime, running as a homebrew `.nro` on a Switch with
Atmosphère, drawn by GLideN64 on OpenGL (Mesa/nouveau) instead of RT64.

**Status (2026-12-22): 0.5.3 played on a console through several races and menus without a freeze.**
0.5.4 added the Resolution option, the right-stick camera and the 16:9 intro and demo, and closed the thin
bluish lines on the road. 0.5.5 adds vibration, anti-aliasing, new buttons and the start-up screens in the
game's own font. 0.5.6 vibrates when the car lands on its wheels, loads behind the notice, switches the
vibration with X and removes a line of dots from the VW logo and some track titles. 0.5.7 shows the track in 16:9
before and after a race too, adds the resolution *Very High* (4x) and a complete set of HD textures, sends fewer
draws to the driver and closes a crash after a very long stall; on a console it ran much smoother, with rare hitches.
0.5.8 has cleaner letters and car logos, a notice that does not blink, a longer view, no Rumble Pak page, and keeps the HD
textures in video memory. 0.5.9 knows Nintendo's N64 controller, has a menu of its own (− and +), lets the right stick be used as
buttons, and mends the texts with several players and the cars in Mount Mayhem's haze. 0.6.0 has the name Adventure Run NX, sets up
all four controllers, gives Beetle Battle the gas and brake of a race, makes the N64 controller vibrate and mends the picture behind the
port's menu. 0.6.1 hides the sun's glare behind hills and in caves, closes the thin lines of sky in rock walls, shows Beetle Battle in 16:9, drops the Rumble Pak
text after a championship's save and brings the shaders that made Inferno Isle's first lap stop; 0.7.0 adds save states, five screen shaders and the version in the port's menu, and mends fences and trees of the HD textures at a distance. 1.0 adds 4:3 to that menu, has *HD Vivid* among the shaders and mends the loading of a Beetle Battle's state after a restart. 1.1 puts the port's options, the rumble and the save states into the game's own menus and takes the screen shaders out for now; 1.1.1 adds Portuguese, Auto Overclock and the shaders as a beta; 1.1.2 shows a picture of the game with tips while it loads; 1.1.3 shows the legs of the curve signs from afar, offers a save state after a championship race, skips the empty Rumble Pak page, mends a flash in the menus with a shader on and has *PVM Monitor* in place of *Scanlines*; 1.1.4 has three *Custom* profiles, steering by gyro with a page of its own for every profile, a page for the controls in the pause menu, 30, 45 or 60 frames per second, separate video options for the dock and handheld mode, and texts that stay inside their boxes; 1.1.5 has *Brightness* and *Contrast* for the game's picture, three strengths of anti-aliasing, *Medium* as handheld mode's first resolution and more sound kept ready; 1.1.6 mends the gaps in the music when the menus change in Portuguese; 1.1.7 has new tips while it loads, in German and French too; 1.1.8 looks for newer versions by itself and puts them in place when you say so, and has *Video* and *Graphics* first in the menus' Options; 1.1.9 speaks Spanish and keeps German and French for the next start too. 1.1 and later were checked on a Linux PC running the same code (`hosttest/README.md`), not everything also on a console. `PORT-NOTES.md` has the history.

## What you need

* A Switch running Atmosphère with the homebrew menu (hbmenu).
* Your own dump of the **USA** cartridge as `.z64`, `.n64` or `.v64`. Other regions and revisions are
  rejected: the game code is recompiled from that exact ROM (XXH3-64 `0x56cfec69d7951f9f`).

## Install

Up to 1.1.9 the folder was `switch/BeetleAdventureRacing/`. The game renames it at its first start, with everything in it.

**The easy way:** copy `AdventureRunNX-Installer.nro` to the card's `switch/` folder and your ROM anywhere on the card, and start the installer
from hbmenu (the Album's will do). It asks where the ROM is, then copies the game and the ROM, makes the list of shaders from the ROM, and
puts an icon on the HOME menu. The icon needs sigpatches. By hand:

1. Copy the folder `dist/switch/adventurerunnx/` to the SD card's `switch/` folder, so that
   the card holds `sdmc:/switch/adventurerunnx/BeetleAdventureRacing.nro`.
2. Copy your ROM into the same folder. Any file name works.
3. Start hbmenu **through a game, holding R while you launch it** (title takeover). Started from the
   Album, homebrew gets far less memory; that has not been tried, and `bar.log` says when it happens.
4. Pick *Adventure Run NX*. A notice comes first (an unofficial port, no game data
   included); press A to continue. The game loads behind it: the shaders saved so far are compiled, about
   14 s with the pre-made shader file (71 shaders), every start. Then comes a picture of the game with
   *Loading*, a yellow bar and tips on what this port does differently: left and right turn them over, otherwise they change by themselves. Once everything is loaded it
   stays a few seconds more, or until you press A.

The first start checks the ROM and keeps a byteswapped copy as `bar.n64.us.z64`; after that your
original file can be deleted. The first races stutter while GLideN64 compiles its shaders; they are
saved to `shaders/` and loaded at the next start.

The installer makes the list of the shaders the game uses from your ROM, and the stutter at the first races goes away. The game then takes a little
longer to start, because it compiles all of them first. Without it, the game builds the list itself as you play.

## Controls

In a race, with the **Standard** pattern:

| Button | |
|---|---|
| ZR / ZL | gas / brake |
| Y / B | shift up / shift down |
| Left stick | steer |
| X | camera |
| A | hand brake |
| L or R | horn |
| Right stick | looks to the sides, up to 90 degrees, and a little up and down; the view goes back behind the car as soon as the stick is released |
| Right stick pressed (R3) | mirror |
| − | abort |
| + | pause |

In the menus A selects, B goes back, and the left stick or the D-pad moves.

**The port's options are in the game's own menus:**

* *Options > Video > More Options*, in the menus and in the pause menu: **Resolution** (*Low* 320x240, fastest; *Medium* 640x480; *High* 960x720; *Very High*
  1280x960), **Frame Rate** (*30*, *45* or *60 FPS*, the most a race or battle draws), **Screen** (*16:9*, or *4:3*, the original game's picture everywhere), **Anti-Aliasing** (*Off*, *Low*, *Medium* or *High*), **Brightness** and **Contrast** (of the game's picture alone, in handheld mode and in the dock; the middle is the picture as the game draws it, and the console's own screen brightness is something else), **HD Graphics Pack** (*Not Installed* without
  `hd_textures.bin`), **Shaders - Beta** (filters over the finished picture; they can cause glitches and slow the game down, and the page says so while one is on) and
  **Auto Overclock** (handheld mode only, so it is grey in the dock). Left and right change them, at once, and they are kept in `settings.ini`.
  All but Auto Overclock are kept **twice, for handheld mode and for the dock**. The page says which of the two it shows, and the port changes over by itself when the
  console goes into the dock or comes out. At first handheld mode has *Medium* and the dock *Very High*; both have 60 FPS, 16:9, *Medium* anti-aliasing and the HD
  textures on and the shaders off.
* *Options > Language*, in the menus: English, German, French, and **Portuguese (Brazil)** and **Spanish**, which are the port's own. The game starts in the one you chose last. The voices and the words in the intro are English in every language.
* *Load State*, in the main menu after *Records*, and *Load State* and *Save State* in the pause menu of races and of Beetle Battle.
  After a championship race the game first asks *Save to Controller Pak?* (the N64's own save), then *Create a Save State?*.
* *Options > Controls > More Options* in a race's pause menu: the controller (1 or 2, when both are connected), its **Profile**, **Rumble**, **Gyro** and **Gyro Settings**.
  A Beetle Battle's pause menu, where the buttons are fixed, has **Rumble** instead: *Intensity* with one controller; with more, *Select Controller* shows all of them.
  The controller vibrates with each change of the strength.

**Save states** have four slots, each with a picture, the track and the time. The stick or the D-pad chooses one, A saves or loads, B goes back; a slot that is in use is
only replaced after *Yes*. A race that was saved while it ran waits for A after loading. A state keeps everything, in the middle of a race too, and also after the console was
off. It does not replace the game's own save: the Controller Pak file is not part of it, so loading does not take back a record saved since. States are for the same version of
the port or, as a rule, a later one.

**− and + held for 2 s** pause the game, wherever it is, and open the port's own menu over it: *Load State*, *Save State*, the strength of the vibration for each connected
player, anti-aliasing, the HD textures, *Resolution*, *Frames per Second*, *Shaders*, *Screen* and *Close Game*. The settings are the same as in the game's menus, those of the mode the console is in. Up and down choose, left and right change,
B goes back to the game. The version and the project's address are at the bottom.

**Nintendo's N64 controller** for the Switch is recognised and has the original game's controls and patterns (A gas, B brake, Z and R
the gears, the C buttons for the rest). *Options > Controller* shows its picture, and its controls are changed there like
the others'; they are kept apart from those of the other controllers. It has no −: **Z or ZR and Start held for 2 s** open
the port's menu.

**Auto Overclock** (on by default) works in handheld mode only, never in the dock. The port measures how busy the CPU and the GPU are while a race runs. It raises the clock of
the one that stays at 90 % or more, and lowers it after a long time below 60 %; when that turns out too low, the race keeps the higher one until its end. After a change in *More
Options* it looks closer until it is steady again. CPU 1020 to 1785 MHz, GPU 307 to 460 MHz (614 on the newer consoles); the memory's clock is left alone. If **sys-clk** sets the CPU's or
the GPU's clock for this title, the port leaves both to it and the page says *sys-clk*. The console's own clocks come back in the HOME menu and on exit.

**Beetle Battle** has buttons of its own, which no pattern changes. The page before it shows them; with N64 controllers only, it is the game's:

| | Switch controllers | N64 controller |
|---|---|---|
| Gas / brake | ZR / ZL | A / B |
| Reverse (together with gas) | Y | Z |
| Weapon | B | R |
| Hand brake | A | C down |
| Horn | L or R | C right |

*Options > Controller*: left and right choose player 1 or 2, among those who have a controller, and A opens the player's page. It has four
profiles, and the picture shows what each button does:

* **Standard**, as above.
* **Custom 1**, **Custom 2** and **Custom 3**: press A on one to open the list, pick an action, press A and then the button you want
  (the action that had it takes the old one). R3 can be chosen like any other button, and so can the right stick
  pushed up, down, left or right; the camera no longer follows a direction that has an action. The horn starts on
  *L / R*, both buttons; giving L or R to another action leaves the horn the other one. Then go up past *Gas* to **Accept** and press A; left or
  right there offers **Reset**, which brings the standard buttons back to that profile.

**Gyro**: **Y** on this page switches the steering by tilting on or off for the profile that is shown. When it goes on, its own page opens; the pause menu has the same page
under *Controls > Gyro Settings*. Every profile keeps its own:

| Row | |
|---|---|
| Gyro | on or off |
| Sensitivity | ten steps; full lock at 60 degrees of tilt down to 12, at first 25 |
| Dead Zone | how far one may tilt, 0 to 10 degrees, before the car turns; at first 1 |
| Response | *Linear*, or *Precise*: finer near the centre |
| Direction | *Normal* or *Inverted* |
| Left Stick | whether the stick steers as well |
| Set Center | takes the way you hold the controller now as straight ahead |
| Restore Defaults | all of the above as at first |

A bar at the bottom shows live how far the tilt steers. It works with the Joy-Cons on the console, a pair of Joy-Cons and a Pro Controller, but not with a single
Joy-Con held sideways or a controller without motion sensors. The gyro does not steer in a Beetle Battle, and Nintendo's N64 controller has none: its page has the game's
*Standard* and *Trigger* and the three Custom profiles, without the gyro.

Players 3 and 4 only play in Beetle Battles, whose buttons are fixed.

The game's Trigger and Wheel patterns are gone from the Switch controllers. A save that used Trigger goes to Standard, and a Custom list nobody had
changed starts from the new Standard.

The controllers vibrate where the N64 game drives a Rumble Pak: crashes, jumps, rough ground, and also
when the car lands on its wheels. The pause menu and the port's menu set the strength for each player; **X** in *Options > Controller* (C up on
the N64 controller) switches it on or off, and the screen shows which it is.

Handheld mode and the first controller both drive player 1. Controllers 2 to 4 are players 2 to 4.
HOME → *Close* also quits cleanly. Quitting returns to the HOME menu, not to hbmenu.

## Updates

From 1.1.8 on, when the console is connected to the internet, the game asks GitHub once per start whether there is a newer version. It does so in the background, and says nothing when there is none, when
there is no connection or when something goes wrong. When there is one, a page opens in the main menu:

* **Update Now** downloads it (about 17 MB; *Cancel* stops), checks it and puts it in place. Then the game starts again by itself. If the console does not manage that, it goes to the HOME menu, and the
  new version is there at the next start.
* **Not Now** (or B): the page comes back at the next start.
* **Skip This Version**: the page does not come back for this version, only for the one after it.

Nothing is downloaded before you choose *Update Now*. The version before stays beside the new one as `BeetleAdventureRacing.nro.bak`, only the last one. To go back to it, delete `BeetleAdventureRacing.nro` and take `.bak`
off the other's name. Saves, save states, settings and HD textures are not touched. `update_check=0` in `settings.ini` switches all of it off.

What GitHub gets to know is what any web site does: the console's internet address and the name of the file. The port sends nothing else.

## Settings

`settings.ini` in the game folder is written at every start with all keys and their meaning.
Changes to the file apply at the next start.

| Key | Default | Meaning |
|---|---|---|
| `handheld.resolution`, `docked.resolution` | `2`, `4` | the same as *More Options > Resolution*: rendering resolution in multiples of the N64's 320x240: `3` = 960x720 (the 720p screen's height), `2` = 640x480, `1` = native (fastest), `4` = 1280x960 (*Very High*); `0` = the screen's resolution |
| `handheld.frame_rate`, `docked.frame_rate` | `60` | *More Options > Frame Rate*: `30`, `45` or `60` |
| `handheld.widescreen`, `docked.widescreen` | `1` | everything that shows a track in 16:9 (the flight over it, the race, the result, the replay, the intro and the demo): the view is widened, nothing is stretched; the menus stay 4:3. `0` = everything in the original 4:3; *More Options > Screen* |
| `hud_edges` | `1` | in 16:9 races, the HUD at the screen's side edges; `0` = the HUD in the middle 4:3 |
| `stretch` | `0` | `1` stretches the menus (and races with `widescreen=0`) to fill the screen |
| `auto_clock` | `1` | *More Options > Auto Overclock*, handheld mode only: the CPU's and the GPU's clocks follow what the game needs; `0` = they do not |
| `cpu_boost` | `1` | runs the CPU at 1785 MHz while the game is in focus (restored in the HOME menu and on exit); in handheld mode only with `auto_clock=0` |
| `bilinear` | `1` | `0` uses the N64's own 3-point filtering |
| `swap_ab` | `0` | `1` swaps A and B |
| `rumble_1` to `rumble_4` | `100` | vibration strength of players 1 to 4 in percent, `0` = off; in the pause menu's options too |
| `handheld.antialias`, `docked.antialias` | `2` | smooths the edges of the 3D picture at every resolution: `0` = off, `1` = low, `2` = medium, `3` = high; also *More Options > Anti-Aliasing* |
| `handheld.brightness`, `docked.brightness` | `5` | *More Options > Brightness*, `0` to `10`, `5` = as the game draws it |
| `handheld.contrast`, `docked.contrast` | `5` | *More Options > Contrast*, the same |
| `handheld.hd_textures`, `docked.hd_textures` | `1` | uses the HD textures in `hd_textures.bin` when it is there (see below); also *More Options > HD Graphics Pack* |
| `handheld.shader`, `docked.shader` | `0` | *More Options > Shaders*, beta: `1` = PVM Monitor (Scanlines until 1.1.2), `2` = CRT TV, `3` = Curved CRT, `4` = Composite Video, `5` = HD Vivid |
| `update_check` | `1` | looks for a newer version on GitHub when the game starts, if the console is online; `0` = never |
| `update_refused` | | written by the game: the version for which *Skip This Version* was chosen |
| `portuguese` | `0` | `1` = Portuguese (Brazil) in place of English; *Options > Language* |
| `spanish` | `0` | `1` = Spanish in place of English, unless `portuguese` is `1`; *Options > Language* |
| `game_language` | `0` | the game's own language, *Options > Language*: `0` = English, `1` = German, `2` = French; Portuguese and Spanish need `0` |
| `controls.switch.1`, `controls.n64.1` ... | | written by the game: for each player and kind of controller, the profile, the buttons of the three Custom profiles and the gyro of each profile |
| `draw_distance` | `150` | how far one sees, in percent of the original, 100 to 200; more costs speed. Wicked Woods stays at 150 at most |

`resolution_factor` from older builds is no longer read: the file is rewritten with `resolution=3`.
A file written before 0.5.0 also has its `widescreen=0` (the old default) replaced by `1` once; the
`settings_version` line at the top records that. In the same way `rumble` and `vibration` of 0.5.8 become the four `rumble_` keys.
**1.1.5 starts handheld mode with *Medium* resolution once**, whatever 1.1.4 had there; its anti-aliasing, when on, becomes *Medium*, which is as strong as it was.
**1.1.4 starts with its own video options once**: `resolution`, `widescreen`, `antialias`, `hd_textures` and `shader` of an older file are not taken over. A player
who used the Wheel pattern gets Standard with the gyro on, as sensitive as `wheel_angle` was. If races run slowly, try Medium.

Any GLideN64 option can be set over the port's value with a line `gliden64.<Option>=<number>`, for
example `gliden64.EnableLOD=0`; the names are GLideN64's (its `Video-GLideN64` section). The port
already turns off `EnableCopyColorToRDRAM` and sets `BufferSwapMode=1` (`PORT-NOTES.md`,
*Rendering at 3x*); a line can turn them back. Leave `EnableFragmentDepthWrite` on: Mount Mayhem's
fog needs it.

## HD textures

`hd_textures.bin` (about 118 MB) in the game folder replaces the game's textures with 4x ones: tracks, cars, skies, menus,
letters and HUD. One made for an older version works, but without 0.6.0's Battle page, 0.7.0's fences 1.1.1's Portuguese letters and pictures and 1.1.9's Spanish ones, which are then
drawn at the N64's size. It is made from your own ROM on a PC and must not be shared; `dist/` never contains it in a
release. To make it you need Python 3 with numpy and Pillow, a GPU with Vulkan,
[Real-ESRGAN](https://github.com/xinntao/Real-ESRGAN/releases/tag/v0.2.5.0) (`realesrgan-ncnn-vulkan`), and WSL or Linux for the
first step:

1. Write the ROM's textures, the Battle page and two digits to a folder with the host test: `hosttest/README.md`, last section.
2. `python scripts/make-hd-textures.py <rom.z64> <that folder> <realesrgan folder> <work folder> hd_textures.bin`
3. Copy `hd_textures.bin` into the game folder. `bar.log` says how many textures it has (`HD textures:`).

It takes about 120 MB of memory: start the game from a title (hold R while opening a game), not from the album.
`hd_textures=0` or removing the file brings the original textures back. The `hires_texture/` folder and `cache/` of
0.5.0 to 0.5.6 are no longer read and can be deleted.

## Files in `sdmc:/switch/adventurerunnx/`

| File | |
|---|---|
| `BeetleAdventureRacing.nro` | the program |
| `BeetleAdventureRacing.nro.bak` | the version before the last update |
| `BeetleAdventureRacing.nro.new` | an update that is still being downloaded; one that was broken off is removed at the next start |
| your ROM, `bar.n64.us.z64` | the ROM and the port's validated copy |
| `mempak_p0.pak` | the save: BAR saves only to a Controller Pak. Same format as the PC port's file, so saves can be copied either way |
| `settings.ini` | the settings above |
| `states/slot1.sav` to `slot4.sav` | the save states |
| `shaders/` | the list of GLideN64 shaders seen so far, compiled again at each start |
| `hd_textures.bin` | the optional HD textures |
| `bar.log`, `bar.prev.log` | this run's log and the previous run's |

## When something goes wrong

Copy `bar.log` **and** `bar.prev.log` off the card: after a crash the next start moves the crashed
run's log to `bar.prev.log`. A crash writes the registers and a backtrace there as offsets into the
`.elf`, which resolve with

```sh
aarch64-none-elf-addr2line -f -C -e build/switch/BeetleAdventureRacing.elf <offset>
```

To read the log live on a PC instead, start the port with `nxlink -s BeetleAdventureRacing.nro`
(hbmenu's netloader, Y in hbmenu).

If the game runs slowly, the `perf:` lines `bar.log` gets every 5 s say why: *frames/s drawn* is
the game's frame rate, *draw* is how long GLideN64 took for one frame on the graphics thread,
*present* how long showing it took (including the wait for the screen), and *gfx thread N% drawing,
M% presenting* how busy that thread was. Near 100% in total means the graphics side is the limit;
try `resolution=2`. Please send `bar.log` with any report: it is what tells the console's speed.

If the picture ever disappears while the game goes on, delete `shaders/` once and say so in the
report, with both logs, and say how long you waited. `bar.log` gets a `picture: N% of the middle row
lit` line whenever the picture turns black or comes back, which tells a black picture from a missing
one.

## Building

Needs devkitPro with `switch-dev`, `switch-sdl2`, `switch-mesa` (with `switch-libdrm_nouveau`),
`cmake` and `ninja` in its MSYS2, git, and `RecompiledFuncs/` generated exactly as for the PC build
(`BUILDING.md`: N64Recomp, then `scripts/fix-recompiled.sh`). The scripts fetch GLideN64 at the
pinned revision into `lib/GLideN64/` and apply `port/switch/patches/gliden64-switch.patch`.

Windows (from the repository root):

```powershell
powershell -ExecutionPolicy Bypass -File scripts\build-switch.ps1
```

Linux, WSL or devkitPro's MSYS2 shell: `scripts/build-switch.sh`.

The result is `dist/switch/adventurerunnx/BeetleAdventureRacing.nro`; keep
`build/switch/BeetleAdventureRacing.elf` from the same build to resolve crash offsets. Never put the
ROM or anything extracted from it into the repository or a release.

## Known limitations

* The first race after an update can stutter a little while new shaders are compiled.
* Every start compiles the saved shaders again, about 190 ms each on the console (14 s for the
  pre-made file); the driver does not keep compiled shaders between starts.
* Split screen in 16:9 was looked at with 2 players in the host test. Beetle Battle was looked at with 2, 3 and 4, in one arena. While the
  game is paused the HUD returns to the middle 4:3.
* The PC port's settings UI is not part of this build: what the port's menu does not have is in `settings.ini`.
* Applet mode (launching from the Album) is untested.

# Host test: the Switch build's code on a Linux PC

`port/switch/hosttest/` compiles the Switch port's code for Linux and runs it without a console:
the recompiled game, N64ModernRuntime with its `__SWITCH__` branches, the platform layer in
`port/switch/platform/`, and GLideN64 configured as on the Switch. It replaces only libnx and SDL:

| File | Stands in for |
|---|---|
| `libnx_host.cpp` | libnx: a scripted controller on port 1, no clock control, error dialogs printed to stderr, `svcExitProcess` as `_exit` |
| `sdl_egl.cpp` | SDL2: video on an offscreen Mesa EGL pbuffer (desktop OpenGL, version and profile as requested), frames dumped as PPM, an audio sink that keeps statistics |
| `shim/switch.h`, `shim/SDL.h` | the headers for those two |

What it does **not** cover: the Switch GPU driver (nouveau on Tegra), libnx itself, the console's CPU
speed, the threads' core placement, and GLideN64's NEON code (the x86 build uses the generic paths).
A clean host run says the game logic, the runtime, the platform layer and the renderer integration
work; it cannot say the console will.

## Build (WSL or Linux)

Needs GCC, CMake >= 3.24, Ninja and Mesa's EGL runtime (`libegl1`, `libegl-mesa0`,
`libgl1-mesa-dri`). No `-dev` packages: the Khronos EGL headers are taken from devkitPro's portlibs,
the GL ones from GLideN64. `RecompiledFuncs/` and `lib/GLideN64/` must exist, as for the Switch
build.

```sh
cmake -S port/switch/hosttest -B ~/bar-hosttest/build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo \
      -DEGL_HEADERS=/mnt/c/devkitPro/portlibs/switch/include
cmake --build ~/bar-hosttest/build
```

`-DBAR_HOSTTEST_STRICT_ALIASING=ON` compiles `RecompiledFuncs/` without `-fno-strict-aliasing`, as
the Switch build before 2026-12 did, to measure what that flag changes.

## Run

The game's data folder is `sdmc:/switch/BeetleAdventureRacing`, relative to the working directory,
so run it from a scratch folder that holds a ROM there:

```sh
mkdir -p ~/bar-run/sdmc:/switch/BeetleAdventureRacing ~/bar-run/frames
cp /path/to/your/rom.z64 ~/bar-run/sdmc:/switch/BeetleAdventureRacing/
cd ~/bar-run
BAR_HOSTTEST_SECONDS=130 BAR_HOSTTEST_FRAMES=$PWD/frames \
BAR_HOSTTEST_INPUT="6:0.5:A,26:0.35:PLUS,50:0.35:A,55:0.35:A,60:0.35:A,65:0.35:A,70:0.35:A,75:0.35:A,80:0.35:A,84:0.35:A,100:40:ZR" \
LIBGL_ALWAYS_SOFTWARE=1 ~/bar-hosttest/build/bar_hosttest
```

That input reaches a race (A on the Controller Pak screen, + to skip the intro, A
through Single Race, Full Grid, Easy, Coventry Cove, car, transmission and the Rumble Pak note, then
ZR held as the gas; the race starts about 94 s in). It assumes a Controller Pak that already
holds a BAR note, as `mempak_p0.pak` does after a first run. Timings depend on the machine: check
the frames rather than trusting the seconds.

| Variable | Meaning |
|---|---|
| `BAR_HOSTTEST_SECONDS` | sends `SDL_QUIT` after this many seconds, which runs the port's normal exit path |
| `BAR_HOSTTEST_FRAMES` | folder that receives a PPM of the presented frame every `BAR_HOSTTEST_FRAME_INTERVAL` seconds (default 2) |
| `BAR_HOSTTEST_INPUT` | controller script, `start:duration:BUTTONS[:lx:ly[:rx:ry]]` items separated by commas; buttons are Switch names (`A B X Y L R ZL ZR PLUS MINUS R3 UP DOWN LEFT RIGHT`) joined with `+`, sticks -32767..32767 |
| `BAR_HOSTTEST_PADS` | which controllers there are, a letter for each port: `H` handheld (port 1), `P` Pro Controller, `N` the N64 one, `-` none; unset, `H`. In `BAR_HOSTTEST_INPUT` an item that starts with `2@` is controller 2's; the N64 one also has `CUP CDOWN CLEFT CRIGHT` |
| `BAR_HOSTTEST_ROUTE` | walks the menus by what they show instead of by the clock: `<page>:<BUTTONS>[*<times>],...`, explained at `route_buttons()` in `libnx_host.cpp`; bar.log has each page as `[hosttest] page` and `screen`. To Coventry Cove: `s2:PLUS*9,1F770:PLUS*9,1F808:A,A:A,3:A,8:A,1:A,5:A,6:A,E:A` |
| `BAR_HOSTTEST_KEYS` | `<KEY>[*<seconds held>][~<seconds after>] ...`, `.` for none: pressed one after the other once the route is through (and `BAR_HOSTTEST_KEYS_AT` seconds have gone by). A picture after each, `key_<nn>.ppm`, goes to `BAR_HOSTTEST_FRAMES`; the run ends with the last. Independent of how fast the machine is. A `-` before a key: no picture after it |
| `BAR_HOSTTEST_NRO` | `sdmc:/switch/BeetleAdventureRacing/BeetleAdventureRacing.nro`: the file that stands for the program, so the updater looks for a newer one; it is replaced for good. Unset, it does not look |
| `BAR_HOSTTEST_UPDATE_URL`, `BAR_HOSTTEST_UPDATE_CA` | where the releases are in place of GitHub (`https://localhost:<port>/`), and the authority of that server's certificate. `update_server.py` is such a server, with faults to choose from |
| `BAR_HOSTTEST_NETWORK`, `BAR_HOSTTEST_CARD`, `BAR_HOSTTEST_HANGING_THREAD` | a console without a network, a card that is full or fails, a restart that cannot be made: `network_host.cpp` |
| `BAR_HOSTTEST_RESOLUTION` | `seconds:factor`, changes the resolution that long into the run (a slow host gets to the scene at `1`) |
| `BAR_HOSTTEST_BURST` | `from:to`: every presented picture between the two seconds, `burst_<time>.ppm` in `BAR_HOSTTEST_FRAMES` |
| `BAR_HOSTTEST_CLOCKS` | `cpu,gpu[;event@seconds]...`: a console with clocks, whose cores need `cpu` MHz and whose GPU needs `gpu`. Events: `dock`, `undock`, `sysclk`, `nosysclk`, `cpu=MHz`, `gpu=MHz`, `reset`. Unset, there are no clocks. `BAR_HOSTTEST_MARIKO=1`: the newer console |
| `BAR_HOSTTEST_POKE` | `seconds:address:bytes:value,...` (address and value in hex) writes into the game's memory at a time; 0 bytes prints `value` words instead |
| `BAR_HOSTTEST_ROM_TEXTURES=<s>` | draws every texture file of the ROM once, with each of its palettes, that long into the run |
| `BAR_DUMP_PICTURES=<folder>` | writes each picture the port has repainted (controller screen, Custom list, Battle page; that one in parts too, `battle_*`) as raw little-endian RGBA16, `repainted_<name>_<w>x<h>_<tile w>x<tile h>.rgba16` |
| `BAR_DUMP_TEX=<folder>` | writes each new texture as raw RGBA8, `<key>_<w>x<h>_<edges>_<number in the ROM or -1>.rgba`; with an HD pack in use, only what the pack does not have |
| `BAR_HD_DECODE=1` | unpacks the HD textures before OpenGL gets them: llvmpipe takes seconds per frame with BC7 |
| `BAR_HOSTTEST_SAVE_PAGE=1` | *Save State* in a race's pause menu opens the page that the game shows after a championship race |
| `BAR_SCENERY_DETAIL=<n>` | how many times farther than the game's own scenery keeps its full model (4; 1 = the game's) |
| `BAR_DBG_TEXTURE_NAMES=<n>` | skips that many of the driver's texture names at the start, so that they differ from GLideN64's as they do on the console after a while |
| `BAR_DBG_SUN=1` | prints the sun's place and how much of it one sees |
| `BAR_DBG_TEXT=1` | prints each text the game draws with its place, and `OUTSIDE` or `OVERLAP` for one that leaves its box or covers another; `words`: also the width of every English text and its Portuguese, for each font (`src/main/bar_text.cpp`) |
| `BAR_DBG_DT=1` | prints simulated against real time once in a while |
| `BAR_NO_GL_BATCH=1` | every OpenGL call goes straight to the driver (`platform/gl_batch.cpp`) |
| `BAR_HOSTTEST_AUDIO_OUT` | file that receives the audio stream (stereo s16 at the game's rate) |
| `BAR_DBG_AUDIO=<ms>` | each chunk of sound that arrives with less than this left in the queue, and each `[gap]`; the sink takes 1024 frames at the game's own rate at a time, 46 ms, as SDL does on the console |
| `BAR_DBG_HOLD=<us>` | each stretch of the game's main thread, in its own CPU time, that long without a chance for the audio thread, with the two functions' offsets for `addr2line`, and the functions it came through (`[held]`) |
| `BAR_HOSTTEST_SLOW=<n>[@<s>]` | the game's main thread as on a machine n times slower than this one, from second s on: about 6 for the console (an estimate) |
| `BAR_AUDIO_BUFFER=<n>` | how much sound is kept ready, in half VIs (5 on the Switch, 2.5 until 1.1.4) |
| `BAR_HOSTTEST_VSYNC_HZ` | makes each swap block until the next refresh of a display at this rate, as the console's vsynced swap does (try `59.94`); unset, swaps never block |
| `BAR_HOSTTEST_GFX_DELAY_MS` | adds this many milliseconds to every graphics task, standing in for a slower GPU |
| `BAR_FOLD_SCREEN_UPDATES=0` | read by ultramodern itself: queue one screen update per VI, the behaviour before 2026-12-19, for comparison |
| `BAR_HOSTTEST_START_DELAY_MS` | makes GLideN64's start this much longer (try `14000`, the console's time with 71 stored shaders) |
| `BAR_HOSTTEST_AUDIO_DELAY_MS` | holds every audio task back this long (`12` makes the race-exit crash of 0.5.2 certain with `BAR_NO_STATE_WAIT=1`) |
| `BAR_HOSTTEST_TILT` | the controller's motion sensor, `start:duration:degrees` items separated by commas: turned like a wheel, right is positive |
| `BAR_HOSTTEST_STALL_AT`, `BAR_HOSTTEST_STALL_MS` | one stall of the graphics thread, `_MS` long, `_AT` seconds into the run (the console's HOME menu or a slow save) |
| `LIBGL_ALWAYS_SOFTWARE=1` | Mesa's llvmpipe instead of the host GPU; slower, but the same driver family everywhere |
| `BAR_DBG_RDP=1` | GLideN64 (patch) logs each distinct fill rectangle and scissor once, with the viewport and whether 16:9 adjust mode squeezed it |
| `BAR_DBG_FOG=1` | GLideN64 (patch) logs the first 12 texture rectangles that read the depth buffer (Mount Mayhem's fog) and what its fog path saw |
| `BAR_DBG_CLIPRECT=1` | logs the first 40 `uvGfxClipRect` calls and margin-strip fills the overscan hooks saw (`src/main/bar_frustum.cpp`) |
| `BAR_CRACK_SHOW=1`, `BAR_NO_CRACK_FILL=1` | paints the pixels the crack filter closes magenta; turns the filter off (`platform/crack_fill.cpp`) |
| `BAR_AA_SHOW=1`, `=2` | paints what the anti-aliasing changes; filters the left half of the picture only (`platform/anti_alias.cpp`) |
| `BAR_DBG_DRAWS=1` | logs the order of one display list in 30: 3D, flat, fill, rect, depth-rect with their counts |
| `BAR_HOSTTEST_NOTICE` | file that receives the start-up notice as a PPM |
| `BAR_HOSTTEST_NOTICE_WAIT=1` | the notice waits for A or + from the input script, as on the console; unset, the game starts by itself |
| `BAR_HOSTTEST_TIP=<n>`, `BAR_HOSTTEST_TIPS_STAY_MS=<ms>` | the first tip behind *Loading* (0 to 16), and how long that picture stays after the notice (with `BAR_HOSTTEST_NOTICE_WAIT=1`) |
| `BAR_DBG_SCENE=<folder>`, `BAR_DBG_SCENE_EVERY=<s>` | writes the finished 3D scene, without the HUD and at the resolution it is drawn in, as `scene_<time>.ppm` |
| `BAR_HOSTTEST_CAMERA` | `<seconds each>;<yaw>:<pitch>:<distance>;...`: the race camera at other places around the car, angles in radians added to the game's, distance 0 = the game's |
| `BAR_DBG_RECT=<row>` | GLideN64 (patch) logs every distinct texture rectangle over this row (0 to 239) of the N64's picture, with its tile |
| `BAR_RUMBLE_TRACE=1` | the game's motor writes and the modelled strength, once a second, and each landing on the wheels; `[hosttest] vibration:` and `N64 motor` lines say what the controllers were sent |
| `BAR_KEEP_OVERSCAN_INSET=1` | leaves BAR's CRT margin in place (the overscan hooks off) |

The run folder's `settings.ini` takes the port's own keys and `gliden64.<Option>=<n>` lines, so
GLideN64 options can be compared without a build. Start it with `settings_version=2`: without that
line the port treats the file as written by a build before 0.5.0 and ignores its `widescreen` key. A texture dump is `gliden64.txDump=1`; it lands in
`sdmc:/switch/BeetleAdventureRacing/texture_dump/` under the run folder. Measuring GPU cost here is
limited: llvmpipe renders on the CPU, so its times say where pixels cost, not what the Switch's GPU
spends.

The run writes `bar.log`, `settings.ini`, `mempak_p0.pak` and `shaders/` into that folder exactly as
the console would. The port sends stdout and stderr to `bar.log`, as on the console, so the
`[hosttest]` lines are there too: presents per second, audio statistics and any error dialog.

`clock_policy_test.cpp` is a program of its own: `g++ -std=c++17 -I../platform clock_policy_test.cpp` and run it.

`preload.c` (build line at its top) makes long runs short: `WARP="3:92"` runs the process's clocks three times as
fast until second 92 of the run. `PROF=<file>` samples the graphics thread.

The dump that `scripts/make-hd-textures.py` needs: `BAR_DUMP_TEX=<folder> BAR_HOSTTEST_ROM_TEXTURES=6
BAR_HOSTTEST_SECONDS=50` without a pack in the folder, 1,484 files. And, in a second run into the same folder, the
Battle page: `BAR_DUMP_PICTURES=<folder> BAR_HOSTTEST_PADS=HP BAR_HOSTTEST_SECONDS=90
BAR_HOSTTEST_INPUT="6:0.5:A" BAR_HOSTTEST_ROUTE="s2:PLUS*9,1F770:PLUS*9,1F808:DOWN,1F808:DOWN,1F808:A,B:A,2:A,4:A*1"`. Then the "3" and "4" of the
controller screens' titles, two runs with `BAR_DUMP_TEX=<another folder> BAR_HOSTTEST_PADS=HPPP` and the route
`...,1F808:DOWN,1F808:DOWN,1F808:DOWN,1F808:A,1F904:UP,1F904:RIGHT,1F904:RIGHT,1F904:A` (one more `RIGHT` for the 4), of which
only the `11x15` file goes to the dump. Portuguese: `portuguese=1` in `settings.ini` and both `BAR_DUMP_` variables with `BAR_HOSTTEST_ROM_TEXTURES=5` give the pictures with
words (25 s; the pack in use, so that only new textures are written), and a walk through *Options* and into a race gives the `accents_*` files.
To test a pack, put `hd_textures.bin` next to the
ROM in the run folder and set `BAR_HD_DECODE=1`.

Under gdb the game's timing changes enough to hide timing bugs. To see where a stuck run is, run it
normally and attach afterwards: `gdb -p $(pgrep -x bar_hosttest) -batch -ex "thread apply all bt 12"`.

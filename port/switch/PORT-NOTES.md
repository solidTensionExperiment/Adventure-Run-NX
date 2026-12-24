# Switch port: engineering notes

How `port/switch/` is put together, why, and what has been verified. Installing and playing:
`README-SWITCH.md`. The conventions of `docs/technical/` apply here too: record the measurement and
the switch that re-derives it, keep negative results, mark inference as inference.

## Layout

| Path | |
|---|---|
| `CMakeLists.txt` | the `.nro` build, configured with devkitPro's `Switch.cmake` |
| `platform/` | the Switch platform layer (below) |
| `gliden64/` | GLideN64's source list for this build and its `Revision.h` |
| `compat/` | `dlfcn.h` and `sys/mman.h` for newlib, which has neither |
| `hosttest/` | the same code built for Linux with libnx and SDL replaced, to run it without a console |
| `icon.jpg` | hbmenu icon, 256x256 |
| `patches/gliden64-switch.patch` | the two changes GLideN64 needs (below) |
| `../../scripts/build-switch.{ps1,sh}` | fetch GLideN64 at the pinned revision, patch, configure, build, copy to `dist/` |

| `platform/` file | Job |
|---|---|
| `main_switch.cpp` | entry point: logging, ROM selection, runtime callbacks, auto-start, exit |
| `disclaimer_switch.cpp` | the start-up notice (unofficial port, no game data, A to continue), up while the game loads |
| `game_font.cpp` | the game's menu font, read from the user's ROM, for the notice and *Loading* |
| `loading_screen.cpp` | compiled into the GLideN64 library: the notice while it waits, then *Loading* and its progress bar |
| `loading_tips.cpp`, `../loading_art.png` | the picture and the tips behind *Loading* |
| `render_gliden64.cpp` | `ultramodern::renderer::RendererContext` on GLideN64's plugin API |
| `core_switch.cpp` | the mupen64plus core GLideN64 expects: in-memory config, video extension over SDL2 |
| `gliden64_glue.cpp` | compiled into the GLideN64 library: saves its shader cache on demand, and finds the end of a frame's 3D scene for the two passes below |
| `gl_batch.cpp` | the same: joins draws, drops calls that change nothing and times the driver (*Draws in batches*) |
| `hd_pack.cpp` | the same: the HD textures (*HD textures*) |
| `log_switch.cpp` | `bar.log`, written to the card by the main thread only |
| `crack_fill.cpp`, `anti_alias.cpp`, `sun_query.cpp`, `scene_pass.h` | the same: the passes over the finished 3D scene, and how much of the sun one sees |
| `input_switch.cpp` | libnx pads (Nintendo's N64 controller too) to N64 controllers, steering by tilt (the gyro of a control profile), the right stick as buttons, and the Rumble Pak's motor on the controllers' vibration |
| `port_menu.cpp`, `menu_overlay.cpp` | the port's menu, and the part of it compiled into the GLideN64 library that lays it over the picture (*The port's menu*) |
| `pak_switch.cpp` | Controller Pak store and the stubs for the PC port's input and RT64 hooks |
| `audio_switch.cpp` | SDL queued audio |
| `clocks_switch.cpp`, `clock_policy.h`, `sysclk_client.cpp` | the CPU's and the GPU's clocks through `clkrst`, when they change, and whether sys-clk sets them (*Auto Overclock*) |
| `language.h` | whether the language is Portuguese, for the port's own texts (*Portuguese*) |
| `settings_switch.cpp` | `settings.ini`; `settings_version` lets a changed default reach an existing file once (version 2: `widescreen` 0 -> 1; version 6: the picture's keys twice, `handheld.` and `docked.`) |
| `threads_switch.c`, `ultramodern_switch.cpp` | thread stacks, detach, core placement and priorities |
| `crash_switch.c` | libnx exception handler: registers and backtrace into `bar.log` |
| `mman_switch.c` | `mmap`/`munmap` over `malloc` for the runtime |

## Renderer: GLideN64 instead of RT64

RT64 draws through plume, whose backends are Vulkan, D3D12 and Metal. Switch homebrew has none of
them: devkitPro offers deko3d (a low-level NVN-like API) and OpenGL/GLES through Mesa's nouveau
driver. Running RT64 would need a new plume backend for deko3d plus RT64's shaders rebuilt for it;
that is what the earlier attempt did (history below) and it never reached the title screen.

GLideN64 is an N64 renderer built for the mupen64plus plugin API, with an OpenGL 3.3 core path, and
DK64Recomp-NX (Donkey Kong 64 through N64Recomp, https://github.com/Trinalord777/DK64Recomp-NX) runs
it on the same runtime on the Switch; `render_gliden64.cpp`, `core_switch.cpp`, `threads_switch.c`
and `gliden64/sources.cmake` are adapted from it. The runtime hands GLideN64 each graphics task the
way an emulator's RSP would: the 64-byte `OSTask` is written to DMEM at `0xFC0`, `SP_STATUS` is set,
`ProcessDList()` runs, and `UpdateScreen()` is called on every VI with the VI registers ultramodern
keeps.

`port/switch/patches/gliden64-switch.patch` changes GLideN64 `41c7ba2` in these places
(`BAR_NX_PORT` is defined only by the port's builds):

* `readerwriterqueue`'s `atomicops.h` gets the POSIX semaphore branch on `__SWITCH__`.
* `CombinerInfo` gains `saveShadersStorageIfChanged()` and `combinerCount()`. `core_switch.cpp` calls
  the save at most every 10 s, right after a buffer swap, so a session's new shaders survive the
  process being killed. Where the driver supports program binaries, that save draws GLideN64's
  progress screen and swaps buffers from inside itself; the swap hook ignores those nested swaps
  (they used to recurse until the stack overflowed, below).
* Shader storage keeps combiner keys only, written to a temporary file and moved over the old one
  (`opengl_GLInfo.cpp`, `glsl_ShaderStorage.cpp`; *Second console run*).
* `DisplayWindow::setAspectNow()` changes the aspect mode without `resizeWindow()`, which would
  destroy every framebuffer, combiner and cached texture, and re-reads the present geometry
  (`FrameBufferList::updatePresentGeometry()`); see *Widescreen races* below.
* A texture dump (`txDump`) writes only textures drawn as 2D rectangles (`Textures.cpp`), the text,
  logos and HUD a pack is for.
* Adjust mode (16:9 races, *Widescreen races* below), all in `GraphicsDrawer.cpp` and
  `glsl_CombinerProgramUniformFactoryCommon.cpp`:
  * a viewport within one pixel of the colour image's width counts as full width
    (`_needAdjustCoordinate`), because BAR's is 319 of 320;
  * `g_barHudAnchor` pins 2D rectangles in the top 33 % or bottom 40 % of the screen to the nearer
    side edge instead of centring them, and with it set an orthographic projection (the
    speedometer's needle) is pinned to the left edge.
* `BAR_DBG_RDP=1` logs every distinct fill rectangle and scissor once (`gDP.cpp`, `GraphicsDrawer.cpp`), and
  `BAR_DBG_RECT=<row>` every distinct texture rectangle over a row (*The line of dots*, below).
* `DisplayWindow::setAdjustBlend(t)` sets adjust mode with the picture `t` of the way from 4:3 to the
  full width, for the animated change between menus and race (*Widescreen races*).
* `displayLoadProgress()` calls the port's `draw_loading()` (*Loading* over a progress bar) while the stored
  combiners compile at start (*Start-up* and *The game's font in the start-up screens*, below), and
  `CombinerInfo::init()` calls it once before, for the start with nothing stored.
* `_barTexrectOrigin()` keeps the letters of a text together when the HUD goes to the screen's edges (*Texts with
  several players*, below).
* `drawTriangles()`, `drawRect()` and `drawTexturedRect()` call `barBeforeDraw()` with what they are about to
  draw (*Anti-aliasing*, below).
* The depth-fog shader (`glsl_SpecialShadersFactory.cpp`) reads the depth texture on desktop GL
  instead of `gl_LastFragDepthARM`, mixes neighbouring entries of the fog palette, and `BAR_DBG_FOG=1` logs the first fog rectangles
  (*Mount Mayhem's fog*, below).
* `FrameBufferList::setScaleChanged()` drops the depth buffers after `nativeResFactor` has changed
  between two frames, `saveBuffer()` marks viewport and scissor as changed for a new colour buffer, and
  `attachDepthBuffer()` makes a depth buffer of another scale again (*Resolution while playing*, below).
* `clearColorBuffer()` (`opengl_ContextImpl.cpp`) uses `glClear` instead of `glClearBufferfv`, which
  left the window's framebuffer unchanged on Mesa (host test). GLideN64 clears the window before each
  picture; without it the menus after a 16:9 race kept strips of the race at both sides.

`gliden64/sources.cmake` builds GLideNHQ, GLideN64's texture pack and dump library, in place of its
stub (since 0.5.7 it is never turned on: *HD textures*, below); it needs libpng, zlib and zstd (`switch-libpng`, `switch-zlib`, `switch-libzstd` from devkitPro;
`libpng-dev`, `zlib1g-dev`, `libzstd-dev` for the host test).

**When the RSP is reported done.** The Switch build reports a graphics task's RSP completion when the
game submits it, not when the graphics thread picks it up, because BAR's scheduler treats an RSP that
stays busy across a VI as a crashed display list and reuses its buffer. The measurements and the
order that was worse are in [chapter 05](../../docs/technical/05-runtime-host.md#when-a-graphics-task-is-reported-done).

GLideN64 has a BAR-specific path: `GraphicsDrawer::_setSpecialTexrect()` uppercases the ROM name and
selects `texturedRectShadowMap` when it contains `BEETLE`. The header's name is
`Beetle Adventure Rac`, so it applies. It draws Mount Mayhem's haze; until 0.5.1 it drew nothing on
desktop GL (*Mount Mayhem's fog*, below).

A command GLideN64 cannot interpret is not logged line by line (thousands of unbuffered writes to the
SD card would stall the game); `render_gliden64.cpp` counts them per graphics task and logs one
`[bar-nx] gfx task N (list 0x...): ... unknown commands` line with the first one's place in the list.
A stock F3DEX2 game only produces them when a list was overwritten while it was drawn.

What the PC port has that this build does not: everything else RT64 provides (frame interpolation
and high frame rates, ultrawide, the HUD inspector and tags, the RmlUi launcher and options menu).
Widescreen races and HUD anchoring are done differently here, in GLideN64's adjust mode (*Widescreen
races*). The game
hooks still call the `bar_rt64_*` functions: `render_gliden64.cpp` uses the racing and game-state ones
for the aspect switch below, and `pak_switch.cpp` keeps `bar_rt64_start_burst` a no-op.

**No widescreen (negative result, 2026-12-15; solved since, see *Widescreen races*: the inset was the cause).** GLideN64's *adjust 4:3* aspect mode (3) was the candidate: the
game already culls against a widened frustum on every platform (`BAR_CULL_WIDEN`, default 1.75, in
`src/main/bar_frustum.cpp`). Measured in the host test, it does not widen BAR: with the mode active
(`config.frameBufferEmulation.aspect` 3, `DisplayWindow::m_bAdjustScreen` true, adjust scale 0.75,
read with gdb) races and menus still came out 4:3 with black sides. BAR's projection is 4:3 and
GLideN64 has nothing like RT64's Expand to widen it; that would take a projection change on the game
side. The setting offered instead is `stretch=1` (aspect mode 0), which fills the screen with the
4:3 picture.

## Threads, cores and priorities

Horizon gives an application cores 0 to 2, starts every thread on core 0 and schedules strictly by
priority on each core: a busy thread of higher priority starves a lower one on the same core, there
is no time-slicing between priorities. `threads_switch.c` places ultramodern's named threads:

| Core | Threads |
|---|---|
| 0 | main thread (SDL events, input), SDL's audio thread, `SP Task Thread` (the RSP audio task), `BAR Preempt` (priority 0x2C) |
| 1 | `VI Thread`, `Timer Thread`, the `Game N` threads (only one runs at a time) |
| 2 | `Gfx Thread` (GLideN64 and all OpenGL work) |

ultramodern's priorities Low, Normal, High, VeryHigh, Critical map to Horizon 0x3C, 0x3B, 0x30, 0x2D,
0x2C (lower is more urgent). The RSP audio task runs beside the game as the real RSP does, and the
preemption timer, whose job is interrupting a busy game thread, must not share its core.

Two libnx defaults would break the runtime outright, so the link wraps `pthread_create` and
`pthread_detach`: every thread created without attributes gets a 1 MiB stack instead of libnx's
128 KiB (recompiled functions have large frames and deep call chains), and `pthread_detach`
returns success instead of `ENOSYS`, which made `std::thread::detach()` throw.

## Compiler flags that matter

* **`-fno-strict-aliasing`** on `RecompiledFuncs` and on the executable. The recompiled code
  accesses RDRAM through `MEM_W`/`MEM_H`/`MEM_B` pointer casts of one byte array; with strict
  aliasing GCC may reorder or drop those accesses. The build before 2026-12 compiled at `-O3`
  without it. *Inference:* that is the most likely cause of the memory corruption those builds
  logged, including a jump to `0x20526163` (ASCII ` Rac`, from the ROM name). Not measured on a
  console; `hosttest` has `-DBAR_HOSTTEST_STRICT_ALIASING=ON` to compare on a PC.
* `-falign-functions=16` on `RecompiledFuncs`, as DK64Recomp-NX builds it, and the C-only
  `-Wno-implicit-function-declaration -Wno-int-conversion -Wno-incompatible-pointer-types`, which
  GCC 14 and later otherwise treat as errors in N64Recomp's output. The link uses a `RESCAN` group for `RecompiledFuncs`, `librecomp` and
  `ultramodern`, which reference each other.
* `__nx_nv_transfermem_size` is 32 MiB, the value DK64Recomp-NX uses for Mesa.

## Runtime settings that differ from a plain N64Recomp port

* `SaveType::None`. BAR saves only to the Controller Pak; the SI stub in
  `src/main/os_unimpl_stubs.cpp` serves it from `mempak_p0.pak`, and players 2 to 4 identify a
  Rumble Pak.
* `MessageQueueControl::requeue_si = false`, as on PC (the PC menu frame-rate fix).
* The RDRAM block is 128 MB on the Switch (`librecomp/addresses.hpp`, 512 MB on PC) and is
  allocated with `calloc` (`librecomp/src/recomp.cpp`, `__SWITCH__` branches).
* A graphics task's RSP completion is reported at submission (`ultramodern/src/events.cpp`,
  `__SWITCH__`), see above.
* At most one VI screen update is queued for the graphics thread (`ultramodern/src/events.cpp`,
  `__SWITCH__`); see *First console run* below.
* The timer thread is joined at exit (`ultramodern/src/timer.cpp`, `join_timers()`), and the port
  ends the process itself after flushing the save, audio and log. The game threads never return, and a
  normal `exit()` would run static destructors and close libnx services while those threads and the GL
  thread are still running. Up to 0.5.2 that was a bare `svcExitProcess()`, and the system then showed
  its "closed because an error occurred" message after every − and + exit: it expects an application to
  ask to be closed (`ISelfController::Exit`). `exit_process` now goes through libnx's own way of doing
  that, the exit function its applet cleanup registers, with `__nx_applet_exit_mode = 1` so that it also
  does so for a `.nro` (read from libnx 4.12's `applet.o`; *not yet seen on the console*).

## Verified so far

**Build** (2026-12-15, devkitA64 r30 / GCC 16.1.0, libnx 4.12.0, switch-mesa 20.1.0,
switch-sdl2 2.28.5): `scripts/build-switch.ps1` completes 310 of 310 steps; the `.nro` is
14,012,622 bytes (`size` of the first build: text 12,736,928, data 1,231,904, bss 4,404,992; the
rebuild with the fixes below has the same `.nro` size, SHA-256 beginning `dcfbc0e0`). `nm` on the `.elf`
finds the wrapped thread functions, the exception handler, GLideN64's plugin entry points and every
`RecompiledFuncs` symbol except two that `--gc-sections` removes as unused (`get_rom_name`,
`func_8000E460__hwstub_orig`). All 86 compile lines of `RecompiledFuncs` and the executable carry
`-fno-strict-aliasing` (`build/switch/build.ninja`); `librecomp` and `ultramodern` keep their own
flags, as on PC.

**Host test**: see the next section.

**Build with GLideNHQ** (2026-12-19, same toolchain plus switch-libpng 1.6.48, switch-zlib 1.3.1,
switch-libzstd 1.5.7): the `.nro` is 15,020,238 bytes, SHA-256 beginning `ad93f5a3`.

**0.5.0** (2026-12-20, same toolchain): widescreen races, HUD at the edges, the start-up notice. The
`.nro` is 15,044,814 bytes, SHA-256 beginning `47f537cd`. The notice is drawn by libnx's console,
which the host test does not have (it skips it), so it is unchecked until a console runs it.

**0.5.1** (2026-12-20, same toolchain): progress bar during the start-up compile, no shader save
before GLideN64 has started, a `picture:` line when the frame turns black or lit, the animated
4:3/16:9 change, Mount Mayhem's fog. The `.nro` is 15,044,814 bytes (the same size as 0.5.0's),
SHA-256 beginning `26dc52c5`.

**0.5.2** (2026-12-21, same toolchain): the game waits for the renderer however long it takes to start
(*The black screen on every launch but the first*, below). The `.nro` is 15,044,814 bytes, SHA-256
beginning `48f5aa81`. Runs on the console (2026-12-21): the picture is there on the second launch too.

**0.5.3** (2026-12-22, same toolchain): *Freezes when a race is left or started*, *Controls* and the
clean exit, below. The `.nro` is 15,061,198 bytes, SHA-256 beginning `2465343b`. Checked in the host
test only; tilt steering with a real controller and the exit without an error message need a console.
The shared files it changes compile without `__SWITCH__` (g++ 15, the PC build's flags); the PC build
itself was not made or run.

The user ran it on the console (log of 2026-12-22): races and menus one after another, no stop.

**0.5.4** (2026-12-22, same toolchain): *Resolution while playing*, *Intro and demo in 16:9*, *The bluish
lines on the ground*, *The right stick camera* and the control changes, below. The `.nro` is 15,102,158 bytes,
SHA-256 beginning `ee7aa79e`. Checked in the host test only: the menus in three languages, the intro and
demo, the camera, resolution changes in the menus and in a paused race, and the race sequences of 0.5.3
again. The tilt with a real controller, the speed at each resolution and the cost of the crack filter
need the console. The shared files compile without `__SWITCH__` as before; the PC build was not made.

**0.5.5** (2026-12-22, same toolchain): new buttons (*Controls*), the camera's limits and quicker return
(*The right stick camera*), *Vibration*, *Anti-aliasing* and *The game's font in the start-up screens*, below.
The `.nro` is 15,126,734 bytes, SHA-256 beginning `0ce2f0f9`. Checked in the host test only: the controller
screens and the Custom list in three languages, saves of older versions, a race with every new button, the
vibration sent, the filter at 1x, 2x and 3x, and the race sequences of 0.5.3 again (six races, no stop).
What only the console can show: how the vibration feels, what the anti-aliasing costs, and the notice, which
the host test draws into a file and not through libnx. Shared files as before; the PC build was not made.

**0.5.6** (2026-12-22, same toolchain): *Landing on the wheels*, *Loading behind the notice*, *The line of dots
in the pictures*, X on the controller screen for the vibration (*Vibration*), below, and − and + held for 3 s
instead of 1.5 to quit (host run `ue`: 2.6 s does nothing, 3 s quits). The `.nro` is 15,139,022 bytes,
SHA-256 beginning `1ab0d77a`. Checked in the host test only. What only the console can show: how a landing
feels, and the change from libnx's framebuffer to OpenGL under the notice, which the host test does not have.
Shared files compile without `__SWITCH__` as before; the PC build was not made.

**0.5.7** (2026-12-22, same toolchain): *Everything that shows a track in 16:9*, *Draws in batches*, *A picture
that takes too long*, *HD textures*, *Very High* in *Resolution while playing*, below. The `.nro` is 15,192,270
bytes, SHA-256 beginning `3bff357a`. **Checked in the host test only**: whether the console stutters less, runs without
the CPU boost, or holds 30 frames/s at 4x is not known; the `perf:` and `gl:` lines of `bar.log` will tell.
Six shared files (`events.cpp`, `mesgqueue.cpp`, `threads.cpp`, `os_unimpl_stubs.cpp`, `bar_menus.cpp`,
`config.cpp`) pass a syntax check without `__SWITCH__`; the PC build was not made.

**0.5.8** (2026-12-22, same toolchain): *HD textures: letters, clamped edges, video memory*, *Loading behind the
notice*, *The page before a race*, *How far one sees*, below. The `.nro` is 15,192,270 bytes, SHA-256 beginning
`c38c03de`; `hd_textures.bin` has to be the new one. **Checked in the host test only.** Two more shared files
(`bar_controller.cpp`, `bar_frustum.cpp`) pass the syntax check without `__SWITCH__`; the PC build was not made.

**0.5.9** (2026-12-22, same toolchain): *Nintendo's N64 controller*, *The right stick as buttons*, *The port's menu*, *Texts
with several players*, *The Beetle Battle page*, *The rivals in Mount Mayhem's haze*, below. The `.nro` is 15,233,230 bytes,
SHA-256 beginning `d279c027`; `hd_textures.bin` has nine new textures (2,397) for the Battle page. **Checked in the host test
only.** What only the console can show: the N64 controller itself (its buttons and its motor), and what the more detailed
cars cost. `bar.log` has the controller's style, type and each button's bit the first time it is pressed. The shared
files pass the syntax check without `__SWITCH__`; the PC build was not made.

**0.5.7 on the console** (2026-12-22, `bar.log`, two unfinished races, handheld, overclock changed after about 2 minutes): the
user reports a much smoother game with rare hitches. The log: menus at 60 frames/s with 1 to 6 ms of drawing, races at 30 with 7.5 to 8.4 ms. What
was left: 4 to 5 HD texture uploads per frame at 2.3 to 3.8 ms each in races, 100 to 300 ms when a scene brings many at
once, and 114 ms for a shader that is not in the list (`LinkProgram`).

**Console**: two runs (2026-12-18 and 2026-12-19), see *First console run* and *Second console run*
below, and the user's reports on 0.5.0 to 0.5.2 in their own sections. The logs sent after the second run (2026-12-20,
"settings: resolution_factor=1") came from a build older than the one of 2026-12-19 evening, which logs
`resolution`, not `resolution_factor`, and a `perf:` line every 5 s: they say nothing about the
builds since.

## Host test results

`hosttest/` (2026-12-15, WSL Ubuntu 26.04, GCC 15.2, Mesa 26.0.3 llvmpipe through EGL, OpenGL 4.5
core) runs the port's own code with libnx and SDL replaced. With the scripted input in
`hosttest/README.md` it boots, validates and stores the ROM, finds the Controller Pak note, plays the
logos and intro, and goes title → menus → Single Race, Full Grid, Easy, Coventry Cove → a race from
about 94 s, at a steady 60 presents per second, with audio (22,050 Hz from the game, non-zero
samples throughout). `resolution_factor` 0 and 1 and `stretch` 0 and 1 all render; the six 130-s
runs with the final code were all mid-race at the end, and each exit through `SDL_QUIT` reached
`svcExitProcess()` cleanly.

It found four bugs, all fixed:

| Bug | Symptom in the host test | Would it hit the console? |
|---|---|---|
| Shader save recursed through GLideN64's progress screen and the swap hook | stack overflow 10 s after boot | Only where Mesa reports program-binary support (*inference:* likely not on the Switch's nouveau, which is presumably why DK64Recomp-NX, with the same hook, never hit it) |
| RSP completion reported at pick-up | unknown GBI commands, one jump to `0x00010001` | Yes, whenever GLideN64 falls a VI behind (shader compiles, scene loads) |
| `dlsym` shim replaced glibc's for the whole process | `eglInitialize` failed | No: host only (the Switch has no other `dlsym`); `hosttest/CMakeLists.txt` renames it |
| `rsp/aspMain.cpp` needs SSSE3 on x86 | compile error | No: host only, `-march=nehalem` as on PC |

What it cannot show: the Switch GPU driver, libnx, the console's CPU speed and core placement, and
GLideN64's NEON paths. Those need a console.

The strict-aliasing comparison (`-DBAR_HOSTTEST_STRICT_ALIASING=ON`) has not been run.

## First console run (2026-12-18)

The user's first run of the 2026-12-15 build, on a modded Switch in handheld mode at the default
settings, with a 70-s phone video and `bar.log`:

* It started: ROM validated, CPU clock 918 → 1785 MHz, OpenGL context, GLideN64, audio at
  48,000 Hz, Controller Pak created. Sound was right throughout.
* The Controller Pak screen, the loading messages and the N64, VW and EA logos ran normally.
* The 3D intro did not: its first shot stayed on screen from 27 s to 42 s of the video (8 s on the
  PC), the picture changed about once every 0.8 s (measured: large frame-to-frame differences in a
  crop of the screen, every 45 to 50 frames of 60), and from 43 s it flicked between the intro's
  next shot and a frame of the first one. The intro was never left; the user reported it as
  "stuck on the title screen, slow and flashing", with buttons that only sometimes worked.
* `bar.log` had lines missing and binary bytes in their place. Cause: stdout was opened on it with
  `"w"` and stderr with `"a"`, two handles with separate file positions writing over each other.
  Both now append to a file truncated first (`main_switch.cpp`).

The host test had never played the intro: its scripted input skipped it with + at 26 s. Played to
the end (`BAR_HOSTTEST_INPUT="6:0.5:A"`), it runs correctly on the PC.

**Cause: one screen update per VI, each presented with vsync.** ultramodern's VI thread queues a
screen update for the graphics thread at every VI (60 Hz, from its own timer), and the graphics
thread presents each one. On the console `SDL_GL_SwapWindow` blocks until the display refreshes,
so the graphics thread can present at most one update per refresh. As soon as presenting plus
drawing costs more than a VI (a heavy frame, shader compiles, a panel slightly slower than the
timer), the queue only grows, the game's next display list waits behind all of it, and the game
waits for that list before building the next. The host test's pbuffer never blocked, so it never
showed this. Measured with the host test made to block like vsync (`BAR_HOSTTEST_VSYNC_HZ=59.94`)
and to draw slower (`BAR_HOSTTEST_GFX_DELAY_MS=20`), intro played without skipping, 80 s each,
read from the `perf:` lines in `bar.log`:

| Screen updates | Result |
|---|---|
| one per VI (`BAR_FOLD_SCREEN_UPDATES=0`, the old behaviour) | 0.2 frames/s drawn in the first 5 s, then 0.0 for the rest of the run, at 56 presents/s (present avg 17.7 ms, longer than a VI); the picture alternated between the Controller Pak screen and black, the console's flicker |
| at most one queued (the fix) | 14 to 30 frames/s drawn; the whole intro plays, then the title |

**The fix** (`ultramodern/src/events.cpp`, `__SWITCH__`): a VI queues a screen update only when
none is pending; otherwise it just replaces the VI state that pending update will present
(counted as *folded*). The game still receives every VI message, so its timing is unchanged; only
presents are dropped when the graphics thread is busy. With vsync at 59.94 Hz and no added delay,
boot to race at `resolution_factor=0` went through the film-roll menu transitions (their
intermediate VI origins are presented) and raced at 25 to 32 frames/s drawn; with 12 ms added per
graphics task, the intro and menus still played.

**Short presses.** The game reads the controllers once per frame of its own; a tap that starts
and ends between two reads is lost, which is what "sometimes works" looks like while the game is
slow. `input_switch.cpp` now reports every press for at least 100 ms.

**The `perf:` line.** Every 5 s `bar.log` gets
`perf: <frames/s drawn>, <presents/s>, draw avg/max, present avg/max, <n> VI updates folded`.
Draw is `ProcessDList()` for one graphics task, present is `UpdateScreen()` including the swap.
Frames drawn is the game's real frame rate (the host test measured 25 to 32 in a race); many folded updates with a
long draw time means the GPU is the limit, and `resolution_factor=1` is the first thing to try.

Not yet known after this run: how fast the console draws once the backlog is gone. The second run
did not answer it either (below).

## Second console run (2026-12-19)

The user ran the 2026-12-18 build (screen-update folding) and reported, with `bar.log` and
`bar.prev.log`:

* It reached the menus and finished a race, with some stutter. `resolution_factor=1` (native
  320x240) ran better than the default `0` (960x720 in the 720p window).
* At times the picture froze for about 5 s while the game clearly went on, then came back in step.
* After closing and reopening, no picture at all, while sound played and A audibly moved through the
  menus.
* Neither log had a single stderr line: no `perf:` line in minutes of play, no GLideN64 message.
  The second pair of logs sent was byte-identical to the first, so whether the picture-less run was a
  new process or the same one resumed from the HOME menu is not known.

**The logs.** Every stderr line was lost: stdout and stderr were two `FILE`s opened on `bar.log`
with `"a"`, and only stdout's lines arrived (why the second handle failed is not known; with `"w"`
and `"a"` in the first build, both wrote and overwrote each other). `main_switch.cpp` now opens the
file once and `dup2`s it onto both descriptors. The log also gains the OpenGL version and renderer,
GLideN64's start time and number of compiled combiners, each shader storage save with its duration,
focus changes (`focus: background (HOME menu or sleep)`, `focus: in focus`), docked/handheld changes,
and the aspect mode switches below.

**A hang the host test reproduces: the game fakes an RDP completion.** BAR's scheduler
(`lib/bar-decomp/src/sched.c`, `_uvScHandleRetrace`) counts the VIs the RDP stays busy; once that is
50 more than the RSP's count (the RSP is reported done at submission here, so after about 0.83 s), it
sends the RDP-done message to itself, and `_uvScDlistRecover` does the same. GLideN64's real
completion then arrived as a second one, `_uvScHandleRDP` ran twice, and the game ended with every
thread waiting for a message: no graphics task ever again, VIs and presents going on. Found as a
side effect of measuring GLideN64 options in the host test (3x, intro played to the end, 55 s): with
`EnableFragmentDepthWrite=0`, `EnableInaccurateTextureCoordinates=1` or `EnableLegacyBlending=1`, and
earlier with an OpenGL 3.3 context (`MESA_GL_VERSION_OVERRIDE=3.3`), the intro stopped for good after
draws of 0.4 to 0.5 s queued behind others: `perf:` read 0.0 frames/s drawn at 57 presents/s, the
audio went silent, and gdb showed every game thread in `osRecvMesg`. It is timing-dependent: one run
of three hung in one batch, three of three in another, and a 4-s stall of the graphics thread
(`BAR_HOSTTEST_STALL_AT`/`_MS`) at 20 s or 35 s did not hang. Fix (`ultramodern/src/events.cpp` and
`mesgqueue.cpp`, `__SWITCH__`): the runtime counts graphics tasks whose completion is outstanding,
notes every RDP-done message a game thread sends to the RDP event queue itself while one is
outstanding, and drops that many real completions. After it, the three option sets that had hung
ran to the end in parallel, with 0, 8 and 10 fakes dropped (`perf:` line, *RDP completions the game
faked*). *Inference:* this is what a console stall of 0.83 s or more can turn into, which fits the
picture-less run with sound and input; nothing in the logs shows it happened there.

**The 5-s freeze: not identified.** A stall of the graphics thread freezes the picture while the
game goes on (it does not wait for the RSP). Candidates: shader compiles (DK64Recomp-NX measured up to
122 ms per new combiner on the console) and the shader storage save every 10 s. The save is now
logged with its duration, and the storage keeps only combiner keys on the Switch (below).

**Shader storage: keys only.** With program binaries GLideN64 rewrites every program at each save
(1.4 MB for 40 combiners in the host test), and a start would draw with binaries loaded from the card,
a path no console run is known to have used. `BAR_NX_PORT` in GLideN64's build turns program-binary
storage off (`opengl_GLInfo.cpp`, patch): the storage is the text file of combiner keys, compiled
again at each start (logged as *GLideN64 started in N ms, M combiners*), and the file is written
next to the old one and moved over it, so a close from the HOME menu mid-save keeps the previous one.
In the host test, a relaunch over a stored file starts in 229 ms with 33 combiners compiled and plays
normally; the save takes 0.2 to 1.2 ms.

**3x by default, with three GLideN64 options off.** See *Rendering at 3x* below.

## Rendering at 3x

`resolution` (settings.ini, default `3`) is GLideN64's `UseNativeResolutionFactor`: framebuffers of
960x720 for BAR's 320x240, which is the 720p screen's height and the docked output's too.
`resolution_factor` from older builds is not read; `0` keeps GLideN64's window-sized buffers, which
in the 1280x720 window are about the same size but do not allow the aspect switch below.

Two GLideN64 options are off by default because BAR does not need them and each costs the GPU or
the graphics thread every frame (`core_switch.cpp`; a `gliden64.<Option>=` line turns either back):

* (0.5.0 also had `EnableFragmentDepthWrite=0`: a shader that writes `gl_FragDepth` disables the
  GPU's early depth test. BAR does need it, for Mount Mayhem's fog, so 0.5.1 turns it back on; see
  *Mount Mayhem's fog*. Its cost on the console was never measured.)
* `EnableCopyColorToRDRAM=0`: a blit and a read-back of the colour buffer every frame, for games that
  read their framebuffer with the CPU.
* `BufferSwapMode=1`: present only when the VI origin changes. BAR shows at most 30 new frames a
  second, so mode 0 presented each frame twice, two full-screen blits and two vsync waits.

Measured in the host test at 3x, boot to race with vsync simulated at 59.94 Hz (2026-12-19, runs
`final` with the old defaults and window-sized buffers, `opt3` with the three options): the logos,
the Controller Pak screen, the menus with their film-roll transitions and the race look the same
(frames compared side by side). In the race, `perf:` read 25 to 30 frames/s drawn at 30 to 38
presents/s with the old defaults, 27 to 36 frames/s at 27 to 49 presents/s with the new ones. Draw
time moved from about 20 ms to about 4 ms per frame and present time from about 12 ms to 27 ms:
llvmpipe rasterizes when the frame is flushed, at the swap, so it shows where the work went, not how
much a GPU saves. Whether the console reaches a steady 30 at 3x is not known yet; its `perf:` lines
will say (*gfx thread N% drawing, M% presenting* near 100% in total means the graphics side is the
limit, and `resolution=2` is the next thing to try).

An earlier batch (host test, intro played at 3x without vsync simulation, graphics thread busy % =
drawing + presenting over `perf:` windows 6 to 10): defaults 58 to 85%; `EnableCopyColorToRDRAM=0`
about 10 points lower at a similar frame rate; `BufferSwapMode=1` the same as the defaults (expected
there: without vsync a present does not wait); `EnableLOD=0` noisy, not better; `resolution=1` 21 to
89% and `resolution=2` 35 to 71%, so in llvmpipe the factor is not what dominates.
`EnableInaccurateTextureCoordinates=1` and `EnableLegacyBlending=1` were tried in that batch too, but
those runs hung (the RDP watchdog above) and their numbers were discarded.

## Widescreen races (`widescreen=1`, the default since 0.5.0)

Races are 16:9 with the 3D widened (not stretched), the 2D in proportion and the HUD pinned to the
screen's side edges; the menus stay 4:3 (until 0.5.6 the track card and the "Get Ready" card did too).
`render_gliden64.cpp` switches GLideN64 to its *adjust 4:3* mode (3) while the game reports a race
(the PC port's `bar_rt64_set_hud_anchor` / `bar_rt64_set_game_state` hooks in
`src/main/os_unimpl_stubs.cpp`: state 5, the countdown or the race running, no replay, a human still
racing) and back to the menus' mode otherwise, through `DisplayWindow::setAspectNow()` (patch). Since
0.5.1 the change between the two is animated: `render_gliden64.cpp` moves the picture's width from
4:3 to 16:9 (or back) over 0.4 s with a smoothstep, measured in time rather than frames, through
`DisplayWindow::setAdjustBlend()` (patch); a change to or from `stretch=1` still jumps. Host test
`fin2` (10 frames a second): the left edge of the picture at x 147, 61, 20, 16 in four frames 0.1 s
apart, from 90.4 s, with the HUD at the edges throughout. With
`resolution` 1 or more no buffer size depends on the window, so the switch needs no `resizeWindow()`;
`bar.log` gets one `aspect: ...` line per switch. In mode 3 GLideN64 squeezes the 3D by 0.75 in the
vertex shader and presents the frame across the whole width, so it keeps its proportions and the
sides show geometry outside the game's 4:3 frustum, which `BAR_CULL_WIDEN` (1.75 by default,
`src/main/bar_frustum.cpp`) makes the game submit. 2D rectangles narrower than 90 % of the screen are
squeezed the same way about a point: the centre, or with `hud_edges=1` (default) a side edge for the
HUD (below).

Four things had to change, found in this order in the host test at 3x (frames at 1280x720):

| Run | State | Race frame |
|---|---|---|
| `ws4` | the aspect switch alone | the 3D and HUD squeezed into a narrower picture, slices of other frames at both sides: GLideN64 kept the present geometry (offset and drawing width) it computed at start for 4:3 |
| `ws5` | + present geometry re-read at the switch (`FrameBufferList::updatePresentGeometry()`) | the frame spans the width, but the race is drawn only in x 225 to 1047, black bands next to it and, at the edges, picture from an earlier frame that is never redrawn |
| `clip`, `n6` | + the inset snapped in `uvGfxClipRect` (hook 1 below) | no visible change, in 4:3 or 16:9 |
| `ms0` (4:3) | + the margin strips skipped (hook 2) | the race fills the whole 4:3 picture, x 172 to 1109, no black margin |
| `ms1` (16:9) | the same in 16:9 | the middle 4:3 is drawn, the sides still show an earlier frame |
| `ms1` again | + GLideN64 accepts a 319-wide viewport as full width | the race drawn across the whole 16:9 width (x 16 to 1265), 3D in proportion |
| `ms2` | + HUD pinned to the edges | HUD at the edges; the needle stayed behind, next to where the dial had been |
| `ms3` | + orthographic layer pinned left, no pinning while paused | needle in its dial; the pause menu whole and centred |

**The inset is drawn, not left out.** BAR draws a race inside its CRT-safe inset (x 22..297,
y 16..223 bottom-up, of 320x240; `patches/viewport_patch.c`, which the Switch build cannot link: GCC
makes `RECOMP_FUNC` strong and no `RecompiledPatches` is built). Snapping the inset where the race sets
its viewport and scissor (hook 1, `bar_clip_rect_adjust` at the top of `uvGfxClipRect`, the patch's
snap) made the race's scissor the whole screen (`BAR_DBG_RDP=1`: `sciss 0 0 320 240`) and changed
nothing on screen, because the game then paints the margin black itself, every frame, one strip at a
time with `func_uvgeom_rom_00401270(x0, y0, x1, y1)`. A gdb dprintf on that function over a 120 s run
(`geom`) saw exactly these calls and no others: 4121 each of (0,16,21,222), (296,16,319,222),
(0,0,319,15), (0,222,319,239) in the race, and 49 each of (0,0,21,239), (296,0,319,239),
(0,0,319,45), (0,192,319,239) over the intro's letterbox. Hook 2 (`bar_skip_margin_fill`) returns
from that function before it emits anything for the two side strips at any height and the top and
bottom strips at the inset's height, so the letterbox bars stay. The strips do not come from the
race's camera-channel rectangle: snapping that (`func_uvchannel_rom_00400B70`, called with exactly
the inset, run `chan2`) left them unchanged. Both hooks are Rule H2 of `scripts/fix-recompiled.sh`,
on in the Switch build and off elsewhere; `BAR_KEEP_OVERSCAN_INSET=1` turns them off.

**319 of 320.** `uvGfxClipRect` clamps the viewport's right edge to `width - 1`, so a full-screen
race viewport is 319 wide. GLideN64's `_needAdjustCoordinate()` took any viewport narrower than the
colour image and not centred for a sub-window and squeezed its scissor into the middle 4:3, so the
3D was cut at the 4:3 edges and nothing cleared the sides (`BAR_DBG_RDP`: `sciss ... 013f0000
00010140`, viewport width 0x13f, adjusted). The patch now treats a viewport within one pixel of the
width as full width.

**HUD.** `GraphicsDrawer.cpp` (patch) applies the PC port's rule (docs/technical/06, *Anchoring the
HUD*): a rectangle entirely in the top 33 % or the bottom 40 % of the screen is pinned to the nearer
side edge, x' = O + (x - O) x 0.75 with O = 0 or the width, instead of O = the centre; the race
messages between the bands stay centred. The speedometer's needle is not a rectangle but
orthographic geometry; with the HUD pinned, an orthographic projection (guOrtho: `[2][3] = 0`,
`[3][3] = 1`) gets the same left pin in the vertex shader's adjust uniforms. While the game's pause
flag is set nothing is pinned: the pause menu's lower lines sit in the bottom band and its darkened
backdrop is orthographic too, and pinning split "Options" and "Quit Game" and pulled the backdrop
left (run `ms3`, first build). Paused, the HUD and the menu sit in the middle 4:3 over the 16:9 race.
`hud_edges=0` keeps the HUD there all the time.

Not covered yet:

* **Split screen (2 to 4 players) is untested** in 16:9: its viewports and margin strips were not
  measured, and the positional HUD rule was written for one player.
* The picture does not reach the screen's edges exactly: 16 px at the left, 14 at the right and 9 at
  the bottom stay black in a 1280x720 frame (4:3 and 16:9 alike). That is where the game's VI
  registers place the picture, as on the console; cropping it is not done.
* Every check above is the host test (llvmpipe). Nothing of it has run on the console yet.

## Start-up: the black screen while the shaders compile (0.5.1)

The console logs of 0.5.0 (2026-12-20, fetched over FTP: `bar.log` and `bar.prev.log`) both read
`GLideN64 started in 13666 ms, 71 combiners compiled` (13674 ms, 72, in the earlier one): with the
pre-made keys file (below) the console compiles every stored combiner before the first frame, about
190 ms each, and GLideN64's progress screen draws its text with a font this build does not have, so
those 13.7 s were a black screen after the notice. *Inference:* the black screen reported for 0.5.0
is that wait; the logs cannot tell, because the later one ends after two `perf:` lines (about 10 s of
game) with nothing wrong in it. 0.5.1 changes four things:

* **A progress bar.** `displayLoadProgress()` (patch) draws a yellow bar that fills as the combiners
  compile. It clears rectangles with `glClear`: in the host test `glClearBufferfv`, which GLideN64's
  own `clearColorBuffer` uses, left the window's framebuffer unchanged (a pixel read back after it was
  unchanged; after `glClear` red it was red), and at that point another framebuffer object was bound.
  Host test `boot3` (the console's 71 keys): the bar at about 10 % and 45 % in frames 0.6 s and 1.4 s
  after start.
* **No shader save before GLideN64 has started.** The progress screen swaps buffers, and the swap hook
  saved the storage from inside the start: the 0.5.0 log has `shader storage saved: 52 combiners`
  before `71 combiners compiled`, so closing the game then would have lost keys, and a stale
  `GLideN64.f0c3613e.OpenGL.keys.tmp` was left on the SD card. The save now waits for the
  `GLideN64 started` line.
* **`picture:` lines.** Every 5 s the swap hook reads back the middle row of the frame about to be
  shown and logs `picture: N% of the middle row lit` when it turns black or lit (and once at start),
  so a log can now tell a black picture with the game running from no picture.
* **`driver: N program binary formats`**, logged after start: whether program binaries (compiled
  programs saved to the SD card, which would make the 13.7 s a one-time cost) are possible at all.
  The host test reports 1; the console's number will come with the next log.

  The console's answer (0.5.1 log, 2026-12-20): 0, so they are not, and the 13.7 s stays a cost of
  every start that finds the 71 keys.

## The black screen on every launch but the first (0.5.2)

Reported three times (2026-12-19, 0.5.0, 0.5.1): the picture stays black after the notice, with sound
and working buttons. The *Inference* above, that it was only the shader wait, was wrong. The 0.5.1 log
shows a black picture for the whole run, into a race: `picture: 0% of the middle row lit` once and no
`lit` line after it, at 30 to 60 frames/s drawn.

**Cause.** `main_switch.cpp` started the game once GLideN64 had presented a frame, or after 10 s,
whichever came first. The log: `recomp::start (611496151 ms)`, `starting the game (611506154 ms)`,
10.003 s later, and only then `GLideN64 started in 14330 ms`. The VI thread is created after the
renderer and seeds framebuffer `0x100000` only while the game has not started (`set_dummy_vi()`,
`ultramodern/src/events.cpp`); with the game already marked as started it never did. BAR boots with
the picture blacked and calls `osViBlack(FALSE)` in its graphics manager only if
`osViGetCurrentFramebuffer()` is `0x100000` (`uvgfxmgr_rom.c`), so the picture stayed off for good.

A first launch has no stored shaders, starts in time and shows a picture; it writes the keys, and from
about 53 of them on (at 190 ms each) every later start passes 10 s. The keys file made in advance put
the first launch over the limit as well.

**Measured** in the host test with `BAR_HOSTTEST_START_DELAY_MS=14000`, which makes the renderer's
start that slow, 52 s, picture sampled every 2 s: before the fix all 19 frames were 0 % lit with 14 to
54 frames/s drawn, and the log lines came in the console's order; after it the logos, intro and menus
show as they do without the delay.

**Fix.** The wait has no limit. A renderer that fails to start ends the process by itself
(`init_events()` throws).

## Freezes when a race is left or started (0.5.3)

Reported on 0.5.2 (2026-12-21): the first race fine, then a black frozen screen without sound on the
next race, on New Track or on leaving. The console's logs end with 0.0 frames/s drawn at 60 presents/s
and no crash report: the game had stopped, the port had not. Reproduced in the host test, where the same
moment is a crash. The two causes, the measurements and the fixes are in
[`docs/KNOWN_ISSUES.md`](../../docs/KNOWN_ISSUES.md) (*Freezes and crashes when a race is left or
started*), because they are the shared runtime's and explain three open entries of the PC port too.
Before: 3 of 15 short runs crashed, and 5 of 5 with audio tasks held back 12 ms. After: 0 of 5 with them
held back, and two 500-s runs with eight races each through New Track. With the code of 0.5.3 itself:
four races in 260 s through New Track, and the reported sequence, Coventry Cove, Quit Game, Mount
Mayhem, New Track, Mount Mayhem, without a stop.

If the game ever stops drawing for 10 s, `bar.log` now gets one `[bar] scheduler:` line with what the
game's scheduler is waiting for.

## Controls (0.5.3)

`src/main/bar_controller.cpp` keeps the game's own controller options and gives them Switch content; its
header explains the parts, [rule L](../../docs/technical/07-codegen-fixups-and-patches.md#rule-l--the-switch-builds-controls)
the hooks, and [01](../../docs/technical/01-game-and-rom.md#controller-patterns-and-the-custom-map) the
game's tables.

* **One N64 button per Switch button.** The Custom list stores N64 masks and can only tell apart what
  arrives as different N64 buttons, so R and ZR no longer share R, and the right stick no longer presses
  the C buttons. ZR is C-right and − is C-down on the N64 side; no menu of the game uses either.
* **Saves.** The pattern and the Custom map are in the Controller Pak. Trigger (1) becomes Standard on
  loading, and a Custom map equal to the N64's default becomes the new default; any other is kept, its
  N64 buttons now meaning the Switch buttons above. The number of the Wheel pattern stays 2, so a PC
  build reading the save still finds a pattern it knows.
* **The picture.** The controller is drawn from shapes into the game's 240x178 picture when it loads
  (about 40 ms on the PC), after the N64 one's area is filled in from its surroundings. The first
  version came out with combed edges: the picture's odd rows are stored with their 32-bit halves
  swapped, for texture memory.
* **Wheel** (until 1.1.3; since then the *Gyro* of every profile, *Controls, gyro and two sets of video options*) adds the controller's tilt to the left stick while driving (`steer_by_tilt` in
  `input_switch.cpp`). It follows the direction of gravity in the controller's axes with the gyro, pulled
  to the accelerometer over 0.3 s, and takes the angle of the left-right axis from level, so it does not
  drift and does not depend on how far the controller leans back. hid's axes (x right, y to the top
  edge, z out of the face, acceleration pointing down at rest) are *inferred* from how the borealis
  library converts them for PC controllers; `wheel_invert=1` is there in case the direction is wrong, and
  `bar.log` gets a `wheel:` line with the raw direction every 15 s of driving.
  In the host test (`BAR_HOSTTEST_TILT="140:3:30"`, against the left stick pushed fully right at the
  same moment) both turn the car right at the start line; 30 of 40 degrees turns it more slowly.

In 0.5.5 (the user's wishes of 2026-12-22): Y and B shift up and down, L and R are both the horn and R3
is the mirror. R3 has no N64 button left to arrive as, so it is 0x80 of the button word, which the N64's
controller never sets; the race tests `mask & buttons`, so the horn's mask is simply L | R. The Custom list
knows only its table of 13 single buttons, so five of its functions get a stand-in that knows two entries more
([rule O](../../docs/technical/07-codegen-fixups-and-patches.md#rule-o--two-more-buttons-in-the-custom-list)).
Custom maps equal to the defaults of 0.5.3 and 0.5.4 follow the new one. A PC build that opens the Custom
list with such a save finds no name for these two masks (*inference* from the code, not run).
Host runs with saves edited to hold a map: 0.5.4's default shows the new default (`lsa`), a changed one
stays and *Reset* brings the new default (`lsc`); R, L and R3 put on *Horn* and *Mirror* trade places as
described, and a race after *Accept* shows the mirror view on the button chosen (`lsb`).
In the race: with a manual gearbox Y goes N, 1, 2 and B back to N (`gr5`); the sound of `hn5` has the horn's
two tones (400 and 485 Hz) for as long as L or R is held, and not for Y; R3 shows the mirror view (`fr3`).

In 0.5.4 (the user's wishes of 2026-12-22): A is the hand brake and Y the mirror; a Custom map equal to
0.5.3's default follows. `wheel_angle` went from 40 to 25 degrees for full lock and the tilt's own dead
zone from 1.5 to 1 degree (a file of settings version 2 with exactly 40 gets the new default once). The
left stick's dead zone went from 2500 to 1700 of 32767. The controller drawn from shapes gave way to a
picture made from the user's own, `src/main/bar_pad_image.inc`, 114x81, written by
`scripts/switch-pad-image.py`; the button letters are redrawn, at that size the scaled ones were blots.

## Resolution while playing (0.5.4, Very High in 0.5.7)

*Options > Resolution* and *Pause > Options > Resolution*, after Display: Low, Medium, High, Very High for
`resolution` 1 to 4 (4 = 1280x960, shown on a 720-line screen as supersampling, *inference:* on a 1080p television
nearly pixel for pixel). In the main menu *Very High* is drawn 16 N64 pixels further left: at the column of
the others its last letter ran into the picture's edge. Seen in English and German in the host test; the French
one is a pixel wider than the German by the font's widths, and was not looked at. Since 1.1 the row is on a page of its own, in `src/main/bar_menus.cpp`
([rule M](../../docs/technical/07-codegen-fixups-and-patches.md#rule-m--the-ports-rows-and-pages-in-the-games-menus)),
drawn with the game's own font and colours. The game thread stores the wish, the graphics thread applies
it before the next `UpdateScreen()` (`resolution: Nx` in `bar.log`), the main thread writes
`settings.ini`. No restart is needed: GLideN64 already gives a colour buffer whose scale is not the
wanted one a new texture, and neither its combiners nor its texture cache depend on the scale.

Going *up* cut the picture off at old size / new size, for good (host runs `om5`, `rc5`; going down was
right). Marking the scissor as changed did not help (`om6`, the same cut). The cause is the depth buffer:
BAR sets its address before the colour buffer's, so the first one after the change was made at the size
of the *old* colour buffer, passed GLideN64's check, which compares widths in N64 pixels, and stayed;
OpenGL draws only where all attachments exist. `attachDepthBuffer()` now compares the scale too.

## Intro and demo in 16:9 (0.5.4)

`os_unimpl_stubs.cpp` reports a *wide scene* while the intro's race clips play (state 2 with
`introReplayState` set) and during the idle demo (state 3); `render_gliden64.cpp` then uses the races'
mode without the animated change, as both begin and end with a cut or a black picture, and without
pinning 2D to the edges, so the intro's words stay in the middle. The intro keeps the letterbox the game
draws: hook 2 of *Widescreen races* skips only the side strips there. The logos, the title and the menus
stay 4:3, they are 4:3 pictures.

## Everything that shows a track in 16:9 (0.5.7)

`os_unimpl_stubs.cpp` now reports the whole of state 5 from the moment the race sets itself up as a wide scene
(2, which starts with a cut): the flight over the track behind its name, *Get Ready*, the race, the camera
around the car behind the result, *Enter Your Name*, *Race Results* and *Save Game Data*. Host runs with
`BAR_HOSTTEST_POKE="98:80025DDC:4:42C80000"`, which makes the race 100 m long, so that its end is seen after 10 s:
each of those screens fills 1280x720. The *replay* after a race was not reached in a run; it is state 5 with
`introReplayState` set, which the condition covers. The menus and the records stay 4:3.

## Draws in batches (0.5.7)

On the console a race's frame took 20 to 37 ms in `ProcessDList()` at 1x, 2x and 3x alike (`bar.log` of
2026-12-22): the CPU's side of the draws, not pixels. `gl_batch.cpp` sits between GLideN64's table of OpenGL
functions and the driver. A draw is kept until something else reaches the driver, and joins the one before it if
nothing did; calls that set what is set already are dropped; texture storage of the same size is used again.
In the host test's Coventry Cove, 180 draws became 112 and 139 became 114 a frame (`gl:` lines); how much
that saves on the console is *not measured*. `BAR_NO_GL_BATCH=1` turns it off: the intro looks the same with and
without. `bar.log` also goes to the card from the main thread only (`log_switch.cpp`); before, the graphics
thread wrote there itself every 5 s.

## A picture that takes too long (0.5.7)

Two parallel host runs of the intro died at the same moment (85 s) in the game's own particle code, on the pointer
`0x00010001`: two black pixels. Three runs like them did not. With the process tied to few cores it came
back in 2 of 4, once in GLideN64 and once in the game's object code. The cause is the game's watchdog on the
RDP: after 50 VIs it takes a picture for lost, reuses its memory, and the renderer still draws there. The VI
messages now stop at 40 while a picture is unfinished. Eight runs after that, four of them with fewer cores still,
ran to the end with 52 to 1,591 VIs held and no completion faked (`held VIs` in the `perf:` line). Details in
[chapter 05](../../docs/technical/05-runtime-host.md#when-a-graphics-task-is-reported-done).

## The bluish lines on the ground (0.5.4)

The console screenshots of 2026-12-22 show thin dashed lines of sky colour across the road. They are
T-junctions between pieces of the track, the seams `docs/SEAM_FIX_PLAN.md` describes; the N64 has them too
and blurs them with its coverage anti-aliasing. `crack_fill.cpp` closes them with one pass over the
finished 3D picture: a pixel whose depth is still the cleared one, between two opposite neighbours at
most 3 pixels apart that lie in one plane of ground, gets their average. "Ground" is a depth that falls
steadily down the screen, which leaves out fences, signs and the horizon.

`BAR_CRACK_SHOW=1` paints the filled pixels magenta. Host run `ck6`, Coventry Cove, 22 s of race, a frame
every 0.25 s at 3x: two frames with about 500 filled pixels, each one a straight line across the whole
road, the same places as in the user's screenshots; the others 0 to 62, dotted lines of the same kind.
False hits: some 30 pixels between the leaves at the edge of one tree, not visible without the marking.
`BAR_NO_CRACK_FILL=1` turns the pass off. Its cost on the console is not measured; almost every pixel
ends after one depth read.

## The right stick camera (0.5.4)

`src/main/bar_camera.cpp`
([rule N](../../docs/technical/07-codegen-fixups-and-patches.md#rule-n--the-right-stick-turns-the-race-camera))
adds the right stick's turn to the orbit the game wants, before its own checks for walls and ground and
its easing. 2.8 rad/s sideways and 1.5 rad/s up and down at full stick, with a square curve; 0.8 s after
the stick is released, and only while the car moves, it goes back behind the car. Host run `rc6`: right
shows the car's left side, left its right side, down looks from above, and the view is behind the car
again about 1.5 s after each. The speeds are a guess to be tuned by feel on the console.

**0.5.5**, after the user drove with it: the view stops at 90 degrees to each side; up and down go at 0.6
rad/s within -0.12 to 0.45 rad (before 1.5 and 0.85); it goes back as soon as the stick is centred, also
standing still, covering 95 % of the way in 0.3 s (`exp(-10 t)`) before the game's own easing. Left and
right keep their speed. Host run `ra2`: car seen exactly from its side at the limit, behind it again in
the next frame, 1.6 s later.

## Vibration (0.5.5)

The game already drove a Rumble Pak on port 1 (rule I); its motor writes ended in an empty function. They
now go to the PC port's motor model, `src/main/bar_rumble.cpp`
([05](../../docs/technical/05-runtime-host.md#the-motor-model-srcmainbar_rumblecpp)), and `rumble_poll()` in
`input_switch.cpp` sends its level some 60 times a second to both sides of the player's controller: low
band 130 Hz, amplitude `0.85 * level^0.6`, a quarter of that at 260 Hz. The numbers are *chosen by reason,
not by feel*. It stops in the HOME menu, on exit, and 1.5 s after the game's last motor write. Single Joy-Cons
held sideways get nothing.

Host run `ra1` (30 s of driving into walls and fences): 63 motor starts and 3,401 stops, all starts from
the first contact on; peaks of 0.68 to 0.80 sent while scraping along a fence, nothing while driving
freely. A run without contacts (`dr3`) has 0 starts: the game itself is silent then.

**0.5.6**: X on *Options > Controller*, while the pattern is chosen, switches it on or off (`vibration` in
`settings.ini`; `rumble` keeps the strength) and a line on the screen says which. The check runs in the *chosen*
hook of [rule L](../../docs/technical/07-codegen-fixups-and-patches.md#rule-l--the-switch-builds-controls); the game
does not use C-up there. Host run `ub`: off, on, off, each saved; started with `vibration=0` (`ud`), nothing is
sent while the game's motor runs.

## Landing on the wheels (0.5.6)

The user felt nothing when the car jumped and came down on its wheels, only when it came down askew. The game
means to shake there and gets a sign wrong; the code and the numbers are in
[05](../../docs/technical/05-runtime-host.md#landing-on-the-wheels-the-games-missing-sign). `bar_landing_rumble()` in
`src/main/bar_rumble.cpp` gives a landing 0.15 to 0.44, levels 1 to 3 of the game's 7, from 2 to 12 m/s
(*chosen by reason, not by feel*); a crash is 0.4 and up. Host run `td`, Mount Mayhem, 50 s at full gas: two
landings, 15.59 and 9.56 m/s, each followed by a pulse to the controller, and no call at any other time.

## Loading behind the notice (0.5.6)

On the console the shaders take 14 to 17 s (16,910 ms for 75 in the log of 2026-12-22), and until 0.5.5 that
began after the notice. Now the notice is up first and everything else goes on: a thread of its own waits for A
or +, and `draw_loading()` draws the same picture from GLideN64's first progress message on. The thread that starts the
game waits for the first frame, as before, and then for the button.

Until 0.5.7 the first picture was on a libnx framebuffer, closed right before SDL took the window: the screen went
black for a moment, which the user saw as a blink. Since 0.5.8 the SDL window is there first (`open_window()`) and
`draw_first_picture()` (`loading_screen.cpp`) draws the notice in it with the OpenGL context the graphics thread takes over
later. Host runs `n6` and `n7` (`BAR_HOSTTEST_NOTICE_WAIT=1`, every presented picture kept): not one picture differs between the first
one and the button. The host has no HOME menu or display driver: the console has the last word.

Host run `tc` (loading made 4 s longer, A after 12 s): loaded at 4 s, the notice still up, the game starts with
the button. `uc` (A after 1 s): *Loading* and its bar for the rest.

## The picture and the tips while loading (1.1.2)

After the notice *Loading* stands on a full-screen picture with 14 tips on what the port does differently from the N64's game (`loading_tips.cpp`, English and
Portuguese, in the game's font). They change every 8 s until left or right (D-pad or left stick, the N64 controller too) is pressed, then only by hand. The first one
depends on the clock, so that it is not the same at every start. When the shaders were ready behind the notice there would be nothing to see: the picture
stays until 8 s after the notice or the last left or right, and A or + starts at once (*Press A to play*). While shaders compile, a press shows with the next one, about 190 ms.

The picture is a scene of the port itself, Coventry Cove's start at 8x with the HD textures, without the HUD: `BAR_DBG_SCENE` writes the finished 3D scene before the 2D
layer, `BAR_HOSTTEST_CAMERA="3;0.34:-0.13:5.1"` turns the game's race camera. `scripts/make-loading-art.py` only crops and grades it (light, contrast, colour). It is in the `.nro`, about 1.1 MB.

Host runs of 2026-12-23: `tA`, `tB` all tips in both languages by RIGHT; `tC` A starts at once; `tD` starts by itself after 8 s; `tE` an N64 controller's stick and LEFT; `tF`
(`BAR_HOSTTEST_TIPS_STAY_MS=27000`) the change by itself. **Not seen on a console**: how long the picture takes to unpack, and the 14 s of real loading over it.

## HD textures without their alpha (2026-12-24)

The user saw the wheels of the rainbow car as grey discs while they turn, only with the HD textures. A wheel mixes two textures, the still one and the blurred one (`G_SETCOMBINE` in its UVTX file: `(TEXEL0 - TEXEL1) * K5 + TEXEL1`,
alpha `TEXEL0`), so the blurred one's alpha is never used. In UVTX 413 it is empty over 95 % of the wheel, and `spread()` had filled the colour there with its neighbours'. The other cars' blurred wheels have an alpha that fits. The combiners of all 1,432 files were read and the
pack compared with the ROM where a colour is drawn without its alpha: 413, 359 (its outer ring), the explosion's colour frames (99 to 111, odd) and 979 were wrong. They are `OPAQUE` in `make-hd-textures.py` now. 18 of the 2,493 textures changed.
What this cannot find: a texture whose alpha is in the combiner but not in the blender.

## Spanish, and languages that stay (1.1.9)

* **Spanish** is made as Portuguese is (*Portuguese (1.1.1)*): the game is in English, and its texts, titles and painted pictures are replaced. `bar_portuguese.cpp` now has a number for the translation (0 none, 1 Portuguese,
  2 Spanish; `bar_nx_option(7)`), and `bar_portuguese_words.h` a third column. It is neutral Latin American Spanish with *tu*: *auto*, *control*, *video*. The name Beetle Battle is *Batalla Beetle*: *Batalla de Escarabajos* is 288 pixels wide in the main
  menu's font and ran into the film strip (host run `e_opt`).
* **New letters:** N and n with a tilde, and the question and exclamation marks upside down, turned from the font's own. They are on a page of their own behind the others, so that the pages with the Portuguese letters keep their
  bytes and with them their HD textures (compared with 1.1.8's by `BAR_DUMP_PICTURES`: 11 files the same, one more page for each of the four fonts). *hd_textures.bin* has no Spanish pictures and not these four letters: they are at the N64's size. A font in a save state from before
  1.1.9 does not have the two marks, and they are left out there.
* **The arenas' names** stand in the middle of their pictures; *Aeropuerto* went over the left edge and into its neighbour, so names that do are drawn smaller there (`bar_text.cpp`).
* **German and French stay.** The game keeps its language nowhere and starts in English; until 1.1.8 the port even wrote that over `game_language` when the menus opened. Now `put_language()` gives the game the saved one before its
  first frame, and again when the menus are loaded, because a save state brings the language it was made in. The speed's unit is set to kilometres at the start as choosing a language does; a Controller Pak with a game brings its own and wins.
* **Memory.** The language page's fifth row did not fit where the four were, whose addresses are in save states: `kFiveLanguages` is behind all the rest.

Host runs of 2026-12-24: `e_fr`, `e_de` start in French and German; `l_right` RIGHT through all five and back, `l_drv` a race in German after a start with it. Spanish: `tp_es` the notice and the 17 tips; `s_menu`, `t_race`, `npk_es`, `pakes` all pages up to a race with
and without a Controller Pak; `s_ctl` the controller and the gyro; `s_bat`, `t_bat` Beetle Battle's pages; `s_drive` the HUD; `t_pau`, `h_save`, `h_port` the pause, its options, saving and loading; `c_es` the cheats; `h_upd` an update. The results, the credits and the end of a championship were not looked at in
Spanish. `BAR_DBG_TEXT=1` finds no words outside their page. Not seen on a console.

## Updates from GitHub (1.1.8)

The user's wish of 2026-12-24: the game looks for a newer version by itself, asks before it downloads anything, never gets in the way and never touches a save.
`platform/updater_switch.cpp` has the look, the download and the files, `https_switch.cpp` the connection, `restart_switch.cpp` the restart, `src/main/bar_menus.cpp` the page.

* **A release** on GitHub has the tag `v<version>` and two files, `BeetleAdventureRacing.nro` and `update.txt` (version, size, SHA-256), both made by `scripts/make-update.py`. The port reads
  `releases/latest/download/update.txt`, and the `.nro` from the release with that version. GitHub answers both with redirects to `*.githubusercontent.com`; no other host is followed.
* **TLS is the console's** (libnx `ssl`), so nothing had to be linked. The authorities of GitHub's two hosts (seen on 2026-12-24: Sectigo and USERTrust, ISRG) and their likely successors are in
  `update_roots.pem` and are added to the console's own list, *inferring* that the list of an old system lacks some. The certificate's date is not checked: consoles kept away from Nintendo's servers often have a
  wrong clock. The certificate protects the way; `update.txt` comes the same way, so whoever can write to the GitHub repository can publish an update.
* **Cost.** One thread at the lowest priority on the system's core, one request. It ends by itself: 30 s without a network, 10 s to connect, 15 s without a byte, 40 s in all.
* **The files.** `.nro.new` is written, flushed, read back and compared (size, `NRO0`, SHA-256). Only then the old `.bak` goes, the program becomes `.bak` and `.new` the program. If the last move fails, the
  program is moved back. The normal exit waits for the two moves. *Left open:* a power cut between them (milliseconds) leaves only `.bak`; the README says how to go back to it.
* **The restart.** `envSetNextLoad` and a return to the loader, which maps the next program into this process with this heap. Until now the port always ended the process, because threads of the game never
  return. Now `ultramodern::end_game_threads()` ends each of them at its next wait, with `pthread_exit` and not with an exception, which could not pass the recompiled C. `threads_switch.c` lists all threads, and
  they are joined, detached ones too: libnx maps a thread's stack out of the heap until then. Before handing over, the heap is searched for pages that are still lent (`svcQueryMemory`). With a thread or a page left, or
  after 12 s, the old exit is taken and the HOME menu comes.
* **The page** opens from the main menu when it has been there for half a second. A save state cannot be put over it unnoticed: the page comes back, and only the page itself lets the game start again.

Host runs of 2026-12-24, against `hosttest/update_server.py` (names `u_*`): 28 runs. Nothing on the screen and one line in bar.log for: no network, a network that comes 3 s late (then it is found), 404, a broken, endless or halting `update.txt`, a server that accepts and stays
silent, redirects without end or to another host, the same version, an older one, a refused one, `update_check=0`. The page again for a version newer than the refused one. *The download failed*, with the program as it was and no `.new` left, for: a
download that breaks off twice, one wrong byte, a wrong length, a web page instead of the file, a full card, a card that fails while it is written, a last move that fails (that one costs the old `.bak`). A download that breaks off once is made again.
*Cancel* stops at once; one cut short by the end of the program is removed at the next start. `u_ok`: version 1 to 2 with 1 as `.bak` and the older `.bak` gone, 0 threads left, the loader called. `u_thread`, with a thread that does not end: the normal exit. In each of them the saves, the save states and `cheats.cfg` had the same MD5 afterwards.
**What looking costs the game** (`p_off1`, `p_off2` with `update_check=0`, `p_silent1`, `p_silent2` with a server that never answers, one after the other on an otherwise idle PC): less than 10 ms of processor time for the thread in all (0 ticks in
`/proc/<pid>/task/*/stat`), and the same 34 to 46 frames per second with it and without. The sound's queue ran empty for a moment in runs of both kinds (lines in bar.log: `p_off1` 2, `p_off2` 0,
`p_silent1` 0, `p_silent2` 3; llvmpipe draws on the same cores), so for the sound this measurement cannot tell a difference.

**Not tested on a console:** the `ssl` and `nifm` services, moving the files on a real card, and the restart; the host has 0 threads left at the end, but no driver that lends pages.

**Options in the menus** has Video and Graphics before Audio now, as the pause has. The game's functions know the rows by number, so `kGameRow` translates: the drawing starts with the volumes at the first row's
place, which is therefore moved for the call, and gets the rows' heights from `bar_menus_value()`.

## The tips in German and French (1.1.7)

The user rewrote some tips in English and Portuguese and wanted them in the game's other languages too (2026-12-24).

* **Texts.** `loading_tips.cpp` has four texts for each tip, and *Tips*, *Loading* and *Press A to play* in four languages. The names of menus are those the game shows in that language, *Beetle Battle* too:
  *Käfer-Kampf* and *Beetle Bang*. The notice and the port's menu are still in English for German and French.
* **Which language.** The game never saves its own: nothing but its start and the two menus writes `gGameSettings` + 0x174 (read from the recompiled code), and it starts in English. So
  `game_language` in `settings.ini` has the last one chosen (`bar_language_frame()`), and is set again when the menu opens (`bar_menus_menu_loaded()`). Portuguese goes by `portuguese` as before.
* **Letters.** Font 0 has German's and French's under codes of its own; `game_font.cpp` puts those that are needed under Latin-1. Its `#`, which should be ö, is an è in the ROM, so the ö is an o with the dots of
  the ü. The codes of the parentheses are è and é: *(very high)* would have been *èvery highé*. The start-up screens draw their own.

Host runs: `tp_en`, `tp_pt`, `tp_de`, `tp_fr` all 17 tips, none longer than two lines; `lg_1` to `lg_3` the language changed in *Options* to German, French and Portuguese, and what `settings.ini` has then; `pk_en` back to
English when the menu opens; `rt3` a race with the cars as they were. Not seen on a console.

## Why the music broke off in the menus (1.1.6)

Of 2026-12-24. The user has tried it: the sound is right.

**The sound.** With 1.1.5 the music still broke off whenever a page of the main menu opened or closed. The cause is the port's own Portuguese: `make_title()` drew the page's title
("PISTAS", "CARROS") anew every time, letters, two blurs and all, on the App thread, which gives no other thread a turn meanwhile. The recompiled functions poll for the sound
(rule F); the port's code did not. `BAR_DBG_HOLD=600` over 13 page changes, on the PC (i5-9600KF):

| | longest stretch without a turn for the sound |
|---|---|
| 1.1.5, English | 1.1 ms at a page (`bar_font_loaded`: the letters with accents, drawn anew for every font a page loads), 3.5 ms at the first |
| 1.1.5, Portuguese | 17 to 38 ms at each of the 13 pages |
| 1.1.6, both | under 1 ms at a page in the port's code; single stretches of up to 2 ms in the game's own |

1.1.5 was only ever measured in English, which is why it missed this. With the App thread 8 times slower than on this PC (`BAR_HOSTTEST_SLOW=8@26`, 13 pages, Portuguese) 1.1.5 has
23 to 31 gaps of 915 to 1,200 ms together in each of three runs, the longest wait for a chunk about 320 ms. Five runs of 1.1.6: none in three, one of 1 ms (at a moment when the 1.1.5 run beside it
was late too: this PC) and one of 5 ms; the longest wait 27 to 63 ms. *Inference*: that the console is about that
much slower, and that this is the gap the user hears. bar.log's `the queue ran empty` says so if it is not.

* The titles are drawn by a thread of their own as soon as the game starts (`Titles` in `bar_portuguese.cpp`), and kept. A page only copies its own.
* The letters with accents are kept too, by what they are made from.
* `bar_breathe()` (`bar_preempt.cpp`) is the poll for the port's own long work: the pictures with words, the controller's and the Battle page's.
* Tried and left out: polls at the bottom of every recompiled loop (2,311 of them). No difference in the same measurement.

**Round cars, tried in 1.1.6 and taken out in 1.1.7.** The cars' bodies and wheels were drawn from finer meshes, made at run time from the loaded models (PN triangles: the corners stay, each triangle
gets a curved surface). In the host test it looked right; on the console it brought new faults, which the user did not want to have mended, so all of it is gone: the meshes, GLideN64's hook in
`gSPDisplayList()` and the setting `round_cars`. What it taught about the models: a UVMD has levels of 12 bytes, parts of 0x2C and states of 0x18 with the display list at 8; in a race the player's car is not
drawn by `func_uvdobj_rom_00401240`, and from files with only the sides one can see (0x64, 0x66 and 0x67).

## Brightness, contrast, anti-aliasing levels, and the sound when a menu changes (1.1.5)

The user's wishes of 2026-12-24. Host test only; no console has seen it yet.

* **Brightness and Contrast.** `screen_filter.cpp`, on the finished picture: with both at 5 and no shader there is no pass at all. Otherwise the picture goes the shaders' way,
  through a texture and one draw. Brightness is an exponent (2^0.14 a step), contrast a blend towards or away from an S curve: black and white stay where they are, so the bars
  beside a 4:3 menu stay black. Kept twice like the other video options. A save state's picture and the port's own menu are not changed by them. The bars are the game's volume bars.
* **Nine rows** need a spacing of 2 for the shaders' warning to stay in the frame (runs `v_de`, `p_pt5`), and in the pause one more flush of the font: it keeps 49 texts, and without it
  the last names were missing.
* **Anti-aliasing** `kLevels` in `anti_alias.cpp`; medium has the numbers of before. Pixels changed in much the same picture (`aa1` to `aa3`, `BAR_AA_SHOW=1`): 19,238, 46,500 and 85,172.
  The cost on the console was not measured.
* **Defaults.** Handheld resolution 2, once also for a file of 1.1.4; 60 FPS already was the default of both modes. Runs `mg` and `mn` (a file of version 6 and one of version 5).

**The sound when a menu changes.** *This did not mend it; the cause was another one, see 1.1.6. "21 ms at a time" is wrong too: SDL's Switch driver opens at 22050 Hz and
takes 1024 frames, 46 ms.* The user heard a slight hitch in the main menu, forward and back. The amount of sound kept ready (`ultramodern/src/audio.cpp`) was meant to be
2.5 VIs, but the sum counts one channel, so it was 1.25, 21 ms. SDL takes 1024 frames of 48 kHz at a time, 21 ms too: a chunk 5 ms late could be too late. In the host test chunks
do come late just when a page changes, by up to 17 ms (`BAR_DBG_AUDIO=200`, 24 changes a run). Least sound left when a chunk arrived, two runs each side by side:
1.2 and 1.2 ms with `BAR_AUDIO_BUFFER=2.5`, 17.0 and 22.2 ms with 5, the new value on the Switch. One earlier run at 2.5 had a real gap of 3.8 ms at a page change (`gap2.5`), none at 5.
The price is 21 ms more between an event and its sound. The game's own thread was not what held the chunks up there: no stretch longer than 1.1 ms without a poll (`BAR_DBG_HOLD=300`),
and with llvmpipe on two cores no chunk was late, so on the host it was the drawing that took the cores. *Inference*: that the console's hitch is this one. bar.log now says
`the queue ran empty` when it happens, which settles it.

## Controls, gyro and two sets of video options (1.1.4)

The user's wishes of 2026-12-23. Everything below ran in the host test only; no console has seen it yet.

* **Profiles.** `bar_controller.cpp` keeps, for players 1 and 2 and each kind of controller, a profile, three Custom maps and four gyro settings, 32 numbers in
  `controls.<kind>.<player>` (`Profiles`). The game knows one Custom: the active one stands in its settings block. Lines with the 10 numbers of 1.1.3 are read and
  written anew; an old Wheel becomes Standard with the gyro on at the level nearest to `wheel_angle` (host run `mig`: 35 degrees, inverted, became level 4, inverted).
  Players 3 and 4 are no longer offered, as in the original: they play in Beetle Battles only.
* **Gyro.** `bar_gyro.h` turns degrees into the N64 stick's -80 to 80. The page is `bar_menus.cpp`'s, one for the menus and one for the pause. *Set Center* takes the
  tilt of the moment. Host runs `gl` and `gr`, tilted 20 degrees to the left and to the right with the gas held: the minimap turns opposite ways.
  The direction on the console rests on hid's axes, still *inferred*; *Direction > Inverted* is there for the case that it is wrong. It does not steer in a Beetle Battle.
* **Frame Rate.** `bar_nx_frame_rate()` sets the game's own frame divider (`D_8001F7C0`) in states 3, 5 and 6. Measured with `BAR_DBG_DT=1`,
  frames for each second that the game simulated: 29.7 driving and 29.9 paused at 30 (`f30`, `p30`). At 45 no sample of a second was above 49.6 (`f45`, `p45`), at 60 the best
  were 62.4 and 61.3 (`f60`, `p60`), but the averages (37 to 38 and 43 to 44) are this PC's, which draws with llvmpipe. That a console holds a steady 45 is *inference* from the
  pattern written: two frames of one field and one of two.
* **Two sets.** `VideoSettings video[2]`; `appletGetOperationMode()` says which holds, at the start and on the applet's hook. Run `dk` with `dock@35;undock@40.5;dock@51`:
  a change made in the dock stays there, handheld mode keeps its own, both menus name the mode and change while they are open.
* **Texts.** English has the longest titles, as the game takes a smaller font only for German and French: *Save to Controller Pak?* left its box in the original
  too. `bar_text.cpp` makes such a text smaller ([rule W](../../docs/technical/07-codegen-fixups-and-patches.md#rule-w--portuguese)). Portuguese words much wider than the
  English, German and French of the same place were shortened by a list of widths taken from the fonts (`BAR_DBG_TEXT=words`).
  A state saved in English and loaded in Portuguese has the fonts without accents, so its race shows *Opcoes*; a race started in Portuguese has them.

## Signs, a save state after a championship race, the flash (1.1.3)

**Curve signs without legs.** The game swaps a sign for its board alone while it is still well in sight. `bar_scenery_detail()`
([rule X](../../docs/technical/07-codegen-fixups-and-patches.md#rule-x--scenery-keeps-its-full-model-longer)) keeps each level 4 times as far. Host runs `p1` (`BAR_SCENERY_DETAIL=1`) and
`p4` (4), Mount Mayhem 13 to 14 s after the start: at 1 the nearest two to five of seven signs have legs, at 4 all of them. Draws per frame at the same places are within 2 % of each other
(`s1`, `s4`). **Not measured**: the cost on the console.

**The question after the save.** After a championship race the game asks about the Controller Pak (page 6 of the module `pause`); its title now says *Save to Controller Pak?*. Whatever the answer,
*Create a Save State?* follows: Yes opens the four slots, No goes on. The state is taken with that question put aside, so that one that is loaded goes on with the championship.
The Rumble Pak page behind it is gone, *Press Start* too. Host runs with `BAR_HOSTTEST_SAVE_PAGE=1` (Save State in a race's pause opens page 6 as a championship): `v2` yes, saved, *You Advanced!*; `v3` no;
`v4` loads that state and goes on to the next race. `v5` and `v6` in Portuguese, with B back to the question and a used slot. **A whole championship race was not played to its end.**

**A flash with a shader on**, when a menu scrolls to the next page. `scene_pass.h` and `screen_filter.cpp` put the texture back that was bound before, by the driver's name for it, through a function that
expects GLideN64's (the mistake of 0.6.0's overlay). A texture that was created in that very frame then got the wrong picture. They ask `gl_bound_texture()` now. `BAR_DBG_TEXTURE_NAMES=37`, shader 2, race to main menu, two pages forward:
1.1.2 has 4 pictures that differ from both neighbours (`fo6`), 1.1.3 none (`fn6`). *Inference*: that this is all of what is seen on the console.

**PVM Monitor instead of Scanlines.** 240 beam lines that widen with brightness and an aperture grille, mixed in linear light. It keeps the setting's number, `shader=1`.

## The line of dots in the pictures (0.5.6)

A horizontal line of white and coloured dots, one screen pixel high, in the VW logo, in the Coventry Cove
picture of *Track Select* and in the box with the track's name before a race. The game draws pictures as strips
of 6 rows; a piece of 64 rows ends with one of 4 rows that is still declared with 6 (`BAR_DBG_RECT=176`: `y
174.00-178.00 ... lrt 5.00 ... tex 320x6`). The N64 reads exactly one texel per pixel there. At 3x the bilinear
filter's last line blends row 3 with row 4, which was never loaded and holds what texture memory had before.

GLideN64's own `EnableTexCoordBounds` keeps a rectangle to the texels the N64 would read; `core_switch.cpp` turns
it on. Pixels of the line that differ from both neighbours, before and after: VW logo (row 530) 283 and 0,
*Track Select* (299) 64 and 0, the box (302) 63 and 0; texts and the 3D scene look the same side by side.
`gliden64.EnableTexCoordBounds=0` brings the line back. It changes no shader key.

## Anti-aliasing (0.5.5)

`anti_alias.cpp`, an FXAA-like pass of medium strength over the finished 3D scene, at every resolution. Not
multisampling: the crack fill and the fog need one depth value per pixel, and the cut-out textures (fences,
trees, the start gate) would keep their steps. Not GLideN64's own FXAA either: that filters the whole
picture as it is shown, texts included.

Both passes must run between the scene's last triangle and the first element of the 2D layer. A patch in
`GraphicsDrawer.cpp` names each draw (3D by its perspective projection, flat, fill, rectangle, rectangle
that reads depth), `gliden64_glue.cpp` waits for the first 2D draw after 3D, or the end of the list, and
limits the passes to the scissor area the scene was drawn in, so that two players' pictures are two scenes.
Orders seen (`BAR_DBG_DRAWS=1`): race `fill 3D rect`, race with fog `fill 3D depth-rect rect`, intro
`fill 3D fill`, menus `fill rect 3D rect`. In menus only pixels with depth, and their neighbours, change.

`BAR_AA_SHOW=1` paints what changes (run `ra3`: outlines of the car, fences, hills and lines; the HUD
untouched), `BAR_AA_SHOW=2` filters the left half only; side by side at 1x, 2x and 3x (`aa1` to `aa3`) the
steps on the start gate and the hills are gone on that half and the grain of the field stays. The cost is one copy of the picture and one draw,
not measured on the console; `antialias=0` turns it off.

## The game's font in the start-up screens (0.5.5)

The notice and *Loading* use the font of the menu titles, read from the user's ROM at run time (file format
in [01](../../docs/technical/01-game-and-rom.md#fonts)); the port ships none of it. `game_font.cpp` enlarges the
19-pixel letters with a cubic filter and sharpens the edge again. Without a ROM in the folder the notice
falls back to libnx's text console. *Loading* stays over the progress bar from the first moment
GLideN64 can draw until the game draws something other than a fill, which also covers the 1 to 2 s in
which the game itself is black.

## Mount Mayhem's fog (0.5.1)

Mount Mayhem's haze is the game reading its own depth buffer back as a texture through a palette
(docs/technical/06, *Depth fog*). GLideN64 has a path for exactly this, selected by the ROM name:
`texturedRectShadowMap` binds the depth texture and draws the 80 fog rectangles with a special
shader that turns depth into an N64 Z value (`ZlutTexture`) and that into a fog weight through the
game's TLUT. Measured in the host test (route: the race script with RIGHT at the track select, 71 s;
the race starts about 104 s):

| Run | Setting | Result |
|---|---|---|
| `fog2` | 0.5.0 | no haze at all: distant trees as sharp as near ones |
| `fog3`, `fog4` | `EnableCopyDepthToRDRAM=1`, `=2` | no haze either; the host's draw time per frame rose from about 45 ms to 70 to 90 ms. Negative result: the fog does not read RDRAM here |
| `fog5` | `BAR_DBG_FOG=1` | the fog path is taken for every fog rectangle (`tex 3FF880 z 3DA800 ... int 1 tlut 3`), the depth buffer exists, the program in use is linked, blending on, no GL error |
| `fog8`, `fog9` | the fog shader's alpha forced to 0.6, then also depth test off | still nothing on screen; a read-back of a whole column before and after each fog rectangle: 0 pixels changed |
| (shader dump) | | the fragment shader read `gl_LastFragDepthARM`, a GLSL ES extension, under `#version 450 core` without the `#extension` line, which only GLideN64's ES header writes. It cannot compile, so the program the special path activates is not valid, `glUseProgram` leaves the previous combiner in place, and that one draws the rectangles with alpha 0 |
| `fog10` | the shader reads the depth texture on desktop GL (patch) | the haze is there, but whole trees and cliffs stay sharp inside it |
| `fog11` / `fog12` | `EnableFragmentDepthWrite=1` / `=0`, same frames side by side | with 1 the haze is even, fading the distance into the sky's blue-grey; with 0 the blocks above. Draw time in the host the same in both |
| `fin3`, `fin4` | 0.5.1 defaults | Mount Mayhem hazy and even; Coventry Cove, its 16:9 race, HUD and pause menu unchanged |

So two things were wrong: the shader (GLideN64 uses `gl_LastFragDepthARM` whenever the driver reports
the ARM extension, and Mesa llvmpipe reports it on desktop GL; whether the console's nouveau does was
not measured), and `EnableFragmentDepthWrite=0` from 0.5.0, which 0.5.1 turns back on. *Inference:*
the console's "fog not right" report on 0.5.0 is the second one, the sharp blocks (if nouveau does not
report the extension, the shader already worked there). The haze's strength was not compared with the
real console or with the PC port.

## HD textures (0.5.7)

Every texture of the ROM at 4x, in one file, `hd_textures.bin`, in the game folder. It replaces the GLideNHQ pack of
0.5.0 to 0.5.6 (`hires_texture/`), which had 213 textures of 2D pictures, 50 MB of RGBA8 in memory and no
smaller versions for the distance.

**In the game** (`hd_pack.cpp`, `_barLoadHd()` in the patch of `Textures.cpp`): a texture is known by a hash of the texels
GLideN64 decoded. The file holds BC7 blocks with every mip level, which go to the GPU as they are: a quarter of
RGBA8. The accurate texture shaders filter by hand, 4 texel reads each time; an HD texture is read once with the
hardware's sampler (`barHd()`, `textureGrad()`: the gradients come from the coordinates before the tile's wrap),
trilinear and 4x anisotropic. A line of letters or the last strip of a picture is declared higher than what was loaded,
and the rest of texture memory changes all the time: such textures are marked *partial* and found by their real rows.
The file is read by its own thread while the shaders compile, and stays in memory (113.5 MB). Without the file, or
when there is no memory for it, the game has its own textures.

**Making it** (`scripts/make-hd-textures.py`): the 1,432 texture files (UVTX), 100 pictures (UVBT) and 13 fonts
(UVFT) of the ROM become 1,582 pictures (the letters are apart since 0.5.8) and 2,388 textures. The first come from the host test, which draws each
one with each of its palettes (`BAR_HOSTTEST_ROM_TEXTURES`), the others are read from the ROM. Real-ESRGAN
x4plus enlarges them, colour and alpha apart (about 3 to 5 minutes on an RTX 4060, 50 s for the rest).

| Tried | Result |
|---|---|
| x4plus, x4plus-anime, animevideov3 side by side | x4plus kept most of the stone, brick and wood; the other two flatten them |
| the model alone | asphalt and grass turned into a fine grid, clouds into brush strokes |
| the model where it kept the grain, the original plus its own grain at a quarter of the size where it did not (by region: lost grain over grain, 0.5 to 0.75) | roads and grass are clean, walls and rock keep the detail |
| the same measured once per texture | the road's grid stayed next to its verge |
| skies and smoke (a list of ROM numbers) at 30% model | soft clouds |
| each panel of the hills and skies alone | seams between them; now each is enlarged with its neighbours' edges, found by matching borders |
| pictures strip by strip | not tried again: whole, then cut like the game does, there is no seam to hide |

What stays as it was: the minimap (56x56, drawn anew all the time) and textures of a single colour. In a run from the logos
into a race nothing else was missed (`BAR_DUMP_TEX` with the pack in use writes what it did not find). HUD letters
keep the square cut their own texture has at its edge. **Not measured on the console**: reading time, memory, and the
cost of `textureGrad()`. The file is made from the ROM: never commit or share it.

### Letters, clamped edges, video memory (0.5.8)

**Letters.** The user saw the top of a small S bent: the model draws curves of 1 or 2 texels as it likes. The 13 fonts no
longer go through it. A letter's texels say how much of each the letter covers; `outline()` finds the smooth outline that covers
the texels the same way, and small fonts take the outline of the bigger font with the same shapes (`BIGGER`) where it fits
(`fitted()`, accepted under 0.085). Blurred shadow fonts and shaded letters are enlarged smoothly instead. Words that are textures
(`WORDS`) get the same outline, page titles (`TITLES`) an outline with a smooth glow. *TopSpeed, Acceleration, Handling* is five texels high, too little for an
outline: it is set again in font 1, letter by letter where it covers the texels best (`TYPESET`). Error over the texels: font 1 0.16 to 0.22, font 7 0.21
to 0.31. The names on the comedy club's sign are too small for either and stay with the model.

**The cross behind the VW logo.** Its texture is empty at the edges and clamped, so the edge texel is stretched over the
rest of the bonnet. The enlarged edge had a little alpha. `clear_edges()` empties the outermost texels of every mip where the original's are
empty. That alone left a stripe: a BC7 block (mode 6) has one line for colour and alpha together, and the packed 16x16 level
had an edge alpha of up to 209 of 255. Blocks with such an edge now get a single colour; the edge is at most 4 in every level.

**Kept in video memory.** GLideN64's cache keeps 1,500 entries and fills up with copies of the same texture (one per tile
setting), so HD textures were thrown away and sent again (4 to 5 per frame, above). Now `barHdTextureName()` makes one OpenGL texture
per picture and wrap mode and keeps it; the cache only points to it (`BAR_DELETE_TEXTURE` in the patch). `hd_pack_prefetch()` makes the
rest when there is time: 12 ms per frame behind the notice and *Loading*, 4 ms after a display list under 9 ms, and only when started from a title. `bar.log`
says `HD textures: all in video memory`. Host: 2,388 made in 3.0 s; texture uploads in a race 1.2 per frame at 0.08 ms, the minimap.
**Not measured on the console**: how long it takes there, and whether 114 MB more of video memory is always there.

## The page before a race (0.5.8)

After *Transmission* the game asks for Rumble Paks to be inserted, which means nothing here. The page keeps "Press A Button or Start
Button to continue." in the three languages: `bar_controls_tables()` moves those two lines up and empties the others (the table at
0x20524 of the selection module), and rule Q
([07](../../docs/technical/07-codegen-fixups-and-patches.md#rule-q--no-title-on-the-rumble-pak-page)) leaves the title out. Host run `n5`; the
other pages keep their titles. German and French were not looked at.

## How far one sees (0.5.8)

Far trees and boxes appeared in view. The PC build's draw distance now works here too: `draw_distance` in `settings.ini`, in percent, 100 to 200,
150 as on the PC. Host runs in Coventry Cove at the same place (`dd.sh`: `BAR_DRAW_DIST` 1, 1.5, 2):

| | draws per frame | picture |
|---|---|---|
| 1x | 92 to 122 | |
| 1.5x | 116 to 125 | rocks and trees that 1x does not have |
| 2x | 114 to 154 | almost nothing more |

Wicked Woods never gets more than 1.5x: beyond that the car disappears
([06](../../docs/technical/06-graphics.md)). The cost on the console is not measured.

## Nintendo's N64 controller (0.5.9)

libnx calls it *Lagon*: `HidNpadStyleTag_NpadLagon`, C buttons of their own, one motor. `padUpdate()` does not read that
style, so `read_n64()` in `input_switch.cpp` does, from the *FullKey* state, and from *SystemExt* when that is empty. Where
hid keeps this style's state is an *inference* (the other retro controllers' states are there); nobody has run it with the
controller yet, and the log lines above are there for that. (Later: the console log of 2026-12-22 shows one as player 2, style 400,
type 10000, with every button read. It did not vibrate: *The N64 controller's motor*, below.) A pad of this kind:

* starts with the game's own N64 controls and its three patterns, Trigger included, under the game's own names. What a
  player chooses for each kind of controller is kept apart (`controls.n64.<player>`, `controls.switch.<player>` in
  `settings.ini`), so changing controllers changes the controls; the Controller Pak holds whichever was used last;
* shows the game's own picture on *Options > Controller*, on its own port, and the picture changes when the controller
  does (`show_controller()` in `src/main/bar_controller.cpp`; it looks at a checksum first, the memory may hold something else by then);
* opens the port's menu with Z or ZR and Start, for want of a − button. Start waits up to 0.1 s for the other one before
  the game sees it.

The controller screen looks a button's action up in 11 masks, and a player has 9: the last two are the next player's gas and brake.
A button without an action that is one of those got the name *Pause* or *Steer* (seen with ZR and ZL once gas and brake
are on the right stick, run `od`). It is the game's own mistake; the label hook leaves such a name out.

Host runs (`BAR_HOSTTEST_PADS=N`): the four patterns' screens and the Custom list (`on`); a race with gas on A, and the menu in it (`rn`).

## The right stick as buttons (0.5.9)

In *Custom* the four directions of the right stick can be chosen like buttons (*R-Stick Up* ...). They are masks above the
N64's 16 bits (0x00100000 to 0x00800000) in the saved map; for the race `set_masks()` gives each one an N64 button that no action
has, and `input_switch.cpp` presses that. The camera stops following an axis that has a function. Host runs: all four chosen
(`od`), gas on *up* drives (`rs`). A PC build that reads such a save finds no button for them (*inference*).

## The port's options in the game's menus (1.1)

`src/main/bar_menus.cpp`, [rule M](../../docs/technical/07-codegen-fixups-and-patches.md#rule-m--the-ports-rows-and-pages-in-the-games-menus). The user's wish of 2026-12-23: no menu
laid over the game, and everything as if it had always been there. So the pages are pages of the game, moved through, drawn and closed by its own code, with its two
fonts, its colours, its shadows, its dark box behind the pause and its film strip in the menus. Only these are the port's:

* **The titles** *Load State* and *More Options* of the menus. The game has its titles as pictures, and none with these words, so they are put together from the letters of
  others: *Records*, *Controller*, *Track Select*, *Race Type*, *Main Menu* and *Options*, loaded with the page. They are English in every language.
* **The cards** of the four slots: a display list of its own at `0x807E0000`, the pictures (288x162, RGBA16) at `0x80780000`, zero in every state looked at, both written as zero into
  a save state. The first version drew the frames with the game's boxes and crashed: each takes a viewport of the frame ([01, *Option pages*](../../docs/technical/01-game-and-rom.md#option-pages)).
* **The picture** of a slot saved in the pause. The menu is already in the last frame, so while a race is driven a copy of every sixth is kept on the graphics chip (576x324) and read back
  only when the page opens. *Inference:* one blit in six frames costs little on the console; not measured.

Saving in the pause puts the page itself aside first (`bar_menus_saving`), so the state goes on in the pause menu. Packing and the SD card are the main thread's
(`game_slots.cpp`); the pause stays on the screen with *Saving...*. A race loaded while it was running waits for A with the port's own page, *Slot n loaded*.

The screen shaders were off in 1.1 and are back in 1.1.1 as a beta (*Shaders*).

Host runs of 2026-12-23: every page of the race's pause from a state of version 1.0 (`v1`, `v2` with two controllers, `v3` saving, *Are You Sure?*, an empty slot); a Battle's pause with *Options* and saving
(`w2`, a state of 0.7.0); loading from the main menu, a running race (`w1`) and a paused one (`y4`, back in its pause menu). A language or a championship written into a race's memory crashes in
its HUD, whose pictures are loaded with the race: that is the test's fault (`x1`, first try); with the HUD off a championship's pause
has no *New Track* and keeps the rest (`x4`). The pause in German and French, the latter with four controllers (`x1`, `x3`). **Not measured on a console.** The `.nro` is 15,396,864 bytes, SHA-256 beginning `c9892472`; `hd_textures.bin` and `shaders/` did not change.
A load whose first picture took more than 8 s was reported as failed although the state was in (`z6`, HD textures without the format on the PC); it no longer is.
Not made on the host: a state of 1.0 taken in the menus (its lists are
converted by the same code as the pause's).

## Auto Overclock (1.1.1)

*More Options > Auto Overclock*, on by default, handheld mode only. `clocks_switch.cpp` reads four times a second how busy the game's cores and the GPU are; `clock_policy.h`
decides, without the console, and `hosttest/clock_policy_test.cpp` plays 14 loads to it (all pass, 2026-12-23).

* Up after 3 s at 90 % or more (2 s at 98 %). Down after 45 s at 60 % or less in a race, if the next clock down would still be below 78 %. Down and up again in one
  race: it stays up until the race ends. The next race starts with the clock the last one needed.
* After a change in *More Options*: up after 1 s, down after 12 s, until nothing has moved for 15 s of a race.
* A core's load is its idle ticks (`svcGetInfo`), which can be asked for on that core only; the GPU's is `nvhost`'s `PMU_GET_GPU_LOAD`, as Status Monitor reads it. Without the GPU's
  number, a game that is slow with an idle CPU counts as the GPU's fault.
* GPU 307 to 460.8 MHz, 614.4 on Mariko: what sys-clk allows on battery. The memory is left alone.
* sys-clk goes first when it sets the CPU or the GPU for this title, by a profile or an override. sys-clk running with nothing set for it does not count. So does anybody who changes
  the clocks back three times in a minute.

**None of it has run on a console yet.** The host has emulated clocks and loads: the readings, sys-clk's answers and the heat and battery it costs are *inference* until then. `bar.log` has each change.

## Portuguese (1.1.1)

*Options > Language > Português*. `src/main/bar_portuguese.cpp`; what the game does with text is in [01, *Language and text*](../../docs/technical/01-game-and-rom.md#language-and-text),
the hooks are [rule W](../../docs/technical/07-codegen-fixups-and-patches.md#rule-w--portuguese).

* **Texts**: `bar_portuguese_words.h`, English to Portuguese, 421 entries, looked up as they are drawn. Texts the game puts together (*N. X*, *A - B*, *A: B*) are translated in parts.
  The names of tracks, and brands, stay. A text missing there shows in English.
* **Letters**: the game's fonts have no ã, õ, í, ó or ú. `bar_accents.cpp` makes 26 letters for each font from the font's own when it is loaded: the letter, and an accent made from its strokes.
* **Pictures** with words are painted again with those letters: the titles, *lap*, *Wrong Way*, *Bonus*, the car's values, the intro's words, Beetle Battle's page, *Winner* and *Loser*.
* The language is a flag of the port (`portuguese` in `settings.ini`); the game's save says English, so it stays good for the original. The speed is in km/h.
* **Not translated**: the voices, the legal lines of the first screens, the credits' names and the signs along the tracks (*Start*).
* A save state from before has the fonts without accents in it: its texts show *Opcoes* until the next screen loads its fonts (`r1`, a state of 1.0).
* The letters' memory comes from the game's heap (rule A gives it 4 MB more). `_uvMemAlloc` takes an alignment as its second argument; without it, it failed now and then
  and the headings had no accents.
* The drivers of a race's results are the cars' colours, in the same buffers as the names of the records; the page's heading tells them apart, so that a player called RED stays RED.

Host runs of 2026-12-23, looked at picture by picture: the notice, *Loading*, the Controller Pak's page, every page of *Options* with the four languages one after the other, the
controller's pages (Switch and N64) and the Custom list, a race from the main menu, its HUD, pause, options and slots, a new record and the results, Beetle Battle up to its pause, the port's
menu; menus and HUD with the HD pack too (2,493 textures, 123,965,144 bytes). **Not seen**: the end of a Battle and of a championship, *Contramão* and *Indisponível* in the game (their pictures were).
The `.nro` is 15,515,648 bytes, SHA-256 beginning `9be4b0e9`. **Not run on a console.**

## The port's menu (0.5.9)

Since 1.1: held for 2 s, *Resolution* in place of *Shaders*.


− and + held for 1 s, at any moment after the notice. It replaces quitting with − and + held for 3 s. Vibration in steps of 10 for each connected
player, anti-aliasing, the HD textures (*Not Installed* without the file) and *Close Game*, which asks once more. Everything is used at once and kept.

* **The pause** is `ultramodern::set_paused()`: the game stops getting VI interrupts and waits where it waits for each
  frame, menus and loading included. The race clock goes on where it was: 12.91 s before, 13.56 s in the first frame a second later (`rn`).
* **The picture**: the main thread draws it with the CPU in the game's font, the graphics thread blends it over the last frame just
  before the swap. Changing a setting draws the last display list's result again.
* The buttons are kept from the game while the menu is open and until all are released.

Host runs: `pm` (vibration, anti-aliasing), `bh` (HD textures off, two players), `cl` (*Close Game*: "exiting: closed from the menu", exit code 0).

## Texts with several players (0.5.9)

"GO!" and "Disqualified" came torn apart, with letters missing. Letters are single texture rectangles, and since 0.5.0 each rectangle
in the upper or lower part of the screen goes to the nearer side edge; with one player the messages are in the middle band, with two they are
not. `_barTexrectOrigin()` reads the display list ahead for the rectangles that continue the same row. A row over the middle of the
screen stays centred, any other goes to the edge as a whole. Host run `mp2`: *Get Ready*, 3, 2, 1 and *GO!* whole in both halves, the HUD at the
edges as before. *Disqualified* itself was not seen: it takes a finished race.

The same run showed three more faults of the split screen, there since 0.5.0. The map is one rectangle across both halves (y 82 to 154), so it stayed
in the middle while its dots, below 60 % of the height, went to the edge; player 1's position stayed in the middle too; and the black line between the halves
ended where 4:3 ends. `_barSeeScene()` notices a split screen (no scene of the last display list taller than 55 % of the screen): then nothing but messages
stays in the middle, and the line reaches both edges. One player's HUD is unchanged (`rn`).

## The Beetle Battle page (0.5.9)

The page that explains Beetle Battle is one 240x166 picture with the N64 controller and its labels in it, stored as 48x42 tiles.
`draw_battle()` in `src/main/bar_pad_picture.cpp` fills that part from its surroundings, draws the Switch controller at 4/5 of its size and moves the
picture's own words: *gas* to A, *brake* to B, *weapon* to R, *reverse* to ZL. Those are fixed in the game
(`func_plyr_00401484`, state 6) and do not follow the pattern. (0.6.0 has other buttons there, and other HD words: below.) For the HD textures `BAR_DUMP_PICTURES=<folder>` writes the picture as repainted, and
`make-hd-textures.py` takes it from the dump folder; the button letters and *brake* skip the model, which turned them into other signs.

## The rivals in Mount Mayhem's haze (0.5.9)

The user saw half transparent cars with broken textures in the haze. Two causes, both the game's own on a sharper picture:

| | |
|---|---|
| The model | a Beetle goes from its full model to a box without windows, wheels or lamps while still large on the screen. `bar_object_detail()` ([rule R](../../docs/technical/07-codegen-fixups-and-patches.md#rule-r--cars-keep-their-full-model-longer)) keeps each level 4 times as far; `BAR_CAR_DETAIL=1` is the game's |
| The haze | the fog's weight came in 256 steps from a palette, bands on a car's body; the shader now mixes neighbouring entries. The sky's entry is not mixed |

Host runs `fa` (detail 1) and `fb` (4), the same moment after the start: the cars at 1 are flat blocks, at 4 they have windows and wheels.
That the haze colours a distant car is the game's intention and stays. It affects every track. **Not measured**: the cost on the console.

## The picture behind the port's menu (0.6.0)

On the console the picture turned into some texture as soon as the menu's selection moved. `gl_batch.cpp` gives GLideN64 texture names of its own, and
`menu_overlay.cpp` put the bound texture back by the name OpenGL reports, the driver's: GLideN64's cache believed the frame was bound, and another
texture was. The first picture came right because nothing had been put back yet. The two sets of names are the same until storage is reused, so the
host test never showed it. `BAR_DBG_TEXTURE_NAMES=37` keeps them apart there: with it 0.5.9's code shows a wall, flames and a rock behind the menu (`bgold`)
and `gl_bound_texture()` keeps the frame (`bgnew`). `loading_screen.cpp` had the same line, twice. The upload alignment is put back as well.

## Setup Controller for four players (0.6.0)

The game's option goes from 1 to 2 and back, and everything behind it has two entries: the Custom list's indices, the last frame's stick and A, the
Controller Pak's patterns and maps. [Rule S](../../docs/technical/07-codegen-fixups-and-patches.md#rule-s--setup-controller-for-players-3-and-4) moves or
guards each of them, and `src/main/bar_controller.cpp` (*Players 3 and 4*) has the rest:

* left and right go through the ports with a controller (1, 2, 4, 1 with nothing in the third: `scb`);
* the maps of players 3 and 4 are `g_custom_more`, kept in `settings.ini` as `controls.<kind>.<player>`; the pak's format is untouched;
* the title's digit is a texture, and the game has a "1" and a "2". The "3" and the "4" are drawn into the memory of the "2", in shapes of this
  port's own with the glow the game's digits have (least squares over both, 3.3 of 255 off).

Host runs: `scc`, player 3 takes Custom, puts gas on B, accepts, and settings.ini has it; player 4 with an N64 controller, its picture and three patterns.

## Beetle Battle's buttons (0.6.0)

The game reads fixed buttons there: A gas, B brake, Z reverse, C-down hand brake, C-right horn (`func_plyr_00401484`), R weapon (`func_battle_004049C8`).
`battle_buttons()` in `input_switch.cpp` moves the Switch controllers' ones to them, only while cars are driven: state 6, not paused, and a player's byte
at `gGameSettings + 0x98` set. The race's phase cannot be used, it stays 0 there (`BAR_HUD_TRACE=1`). What is held when a battle ends, or A and B when
one begins, counts again only once let go. The N64 controller passes as it is. Host runs: gas, pause, *Continue* and gas again (`bta`), the same with the N64
controller (`btb`), Y and ZR go backwards (`hda`). **Not seen**: the weapon, which needs one picked up, and the end of a battle.

The page's words went to their new places in `draw_battle()`. In the HD pack they were enlarged without the model, and looked it. Now the picture is
dumped in parts (`battle_*`); the model gets it without words, lines and letters, the words come from the game's own picture enlarged, the button
letters from the menu font's outline, and `make-hd-textures.py` puts them together at the new size.

## The N64 controller's motor (0.6.0)

0.5.9 sent it amplitudes like the others, hid answered 0, and nothing moved. Its motor only turns or stops, like the Rumble Pak's, and hid has a command for
that, `SendVibrationValueInBool` (212, since 11.0.0; [switchbrew](https://switchbrew.org/wiki/HID_services)), which libnx 4 does not wrap: `send_motor()`. The strength
becomes the share of the time it is on, in steps of 15 ms and never less than two of them. The log has the motor's type and hid's first answer; if hid refuses,
amplitudes are sent as before. Host run `btb`: about 30 commands a second and half of the time on, in the grass. **Not verified on a console.**

## Three pointers outside the N64's memory (1.0)

A Beetle Battle's state loaded by a new process ended the game ("Failed to find function at 0xC4D00008", host run `as2`, 0.7.0); within one process it had worked (`sb2`). The recompiled `uvgfxstate`,
`uvsprt`, `uvimtx` and `uvfont` keep three pointers at the addresses their sections were linked for, 0x86402560, 0x86402568 and 0x8510578C, which are above the 8 MB that a state copies. A scan
of `RecompiledFuncs` for constant addresses found no others. They point to the modules GMGR, STAT and CBCK; `restore_linked_pointers` reads them from the game's own table of files after a load, so states made with
0.7.0 are good too. Host: table and live pointers equal in a race (`sv3`), 0.7.0's Battle and two-player states loaded by new processes (`rp1`, `rp2`).

## Screen: 16:9 or 4:3 (1.0)

`widescreen` in `settings.ini`, now also in the port's menu. 0 makes `wanted_gliden64_aspect` answer 4:3 for every scene; the wider quarters, the battle's places and the HUD at the edges all depend on that answer, so
nothing else is switched. It takes effect when the menu closes, because the picture behind it was drawn for the other width. Host: 16:9, 4:3 and back in a race (`as1`), Battle (`as2`)
and race (`as3`) with two players; intro and demo (`in43`) and a four-player Battle (`q43`) in 4:3. The lines between the players stopped short of the edges there, as in the N64's inset picture; `g_barRace43` lets them reach the edges as in 16:9. The bands above and below the demo are the game's.

## Save states (0.7.0)

How it works: [05, *Save states*](../../docs/technical/05-runtime-host.md#save-states). `state_slots.cpp` keeps four files in `states/`: a header with place, time and a 288x162 picture,
then about 8.4 MB of state packed with zlib to about 1.9 MB. The menu stays up while the game runs on to where it can be taken, and once more for six frames after a load.
Host, a race in Coventry Cove (`st1`): 33 ms until the game was quiet, 10 ms for the copy, 86 ms to pack and write, 24 ms to read, 11 ms to put back; the race clock went from 34.4 s to
the 22.3 s it was saved at. Also: saved and loaded in all six tracks (`tk0` to `tk5`), two players (`sr2`), a Battle with two (`sb2`); loaded by a new process at the
start-up logos (`ldA`) and in the main menu (`ldB`); three times in a row (`cu1`); and *New Track* after a load, which ends the moved audio thread and starts another (`cu2`). Not tried: three and four
players, championship, a state from another version. **Not measured on a console**, where packing and the card take longer.

First idea, refuted: waiting for the audio manager to wait for its next frame with the scheduler's command queue empty. It never happens: it has all but always queued the task for the next
retrace and waits for that one to be done.

`gGameSettings.currentTrack` in a race: 5 Coventry Cove, 6 Wicked Woods, 7 Mount Mayhem, 8 Sunset Sands, 9 Inferno Isle, 10 Metro Madness.

## Shaders (0.7.0)

1.0 has *HD Vivid* in place of *Retro Pixels*: contrast-adaptive sharpening (after AMD's CAS), a little local contrast, fuller colours and lighter middle tones, 13 texture reads a pixel (host `sf5`, `sf0`).
`screen_filter.cpp`: one copy of the window and one draw, after the picture of a present is complete and before the port's menu goes over it. Off by default, and then nothing is copied.
Lines and squares are those of 240 lines whatever the resolution; at 720 lines that is three pixels each. **Not measured**: the cost on the console.

**1.1.1.** Back in the menus as *Shaders - Beta*, with a warning while one is on. The user saw faults while the main menu scrolls between pages. On the host none could be made to
appear (every picture of a scroll written with `BAR_HOSTTEST_BURST`, 2026-12-23). The filter used to read the window's own buffer back after GLideN64 had drawn it; while the menu scrolls GLideN64
presents from changing buffers, and the *inference* is that the console's driver then gave a buffer that was not finished. Now GLideN64 draws its finished picture into a texture of the
port's (`bar_nx_present_target()`, in the patch) and the filter reads that. Whether this was the cause is **not verified on a console**.

## Fences and trees of the HD textures at a distance (0.7.0)

Console, 2026-12-23, Inferno Isle: "faults in the texture" of the fence on the wall, with the HD pack only. By the photograph the fence is texture 801 or 802 (pale poles, one
broken; *inference*, the spot itself was not reached on the host). `levels()` in `make-hd-textures.py` made each smaller size of a texture with holes solid enough to cover the same share, by a
factor between 0.5 and 4 on its alpha. Below 1 it made solid poles transparent: mean alpha 150, 119, 93, 156 over four sizes of texture 1081. And in the smallest sizes poles and wire
are thinner than a pixel and only a haze is left (481 from 16x8 on). The factor is now never below 1, and a texture with holes ends at half the original's size (`CUT_LEVELS`): the N64 has no smaller
sizes at all. The pack is as large as before. Host, the same state of Coventry Cove with both packs (`hb60`, `hb70`): the far part of the wooden fences on both sides, missing before, is there.

## The sun behind something (0.6.1)

The glare and the lens flares shone in the cave of Inferno Isle and through hills. The game reads 25 pixels around the sun in the depth buffer in RDRAM
(`func_glare_00400BA4`); GLideN64 keeps the depth on the GPU (`EnableCopyDepthToRDRAM=0`), so all 25 were always sky. `sun_query.cpp` counts them there
with an occlusion query over the same 12x12 pixels once the scene is drawn, and the game gets the share one to three frames later; nothing waits. The sun's
place was also computed for the inset picture, and is moved with the full one ([rule T](../../docs/technical/07-codegen-fixups-and-patches.md#rule-t--the-suns-glare)).
`BAR_DBG_SUN=1` prints place and share. Host, Inferno Isle: 0 % and 100 % within the flight before the race (`in1`). **Not measured**: the cost on the console.

## Cracks in walls (0.6.1)

"Transparent" lines in Inferno Isle, more visible with the HD textures. Host run `ih`, player towed behind a rival: upright lines of sky, one pixel wide, in the
rock beside the cave, where two pieces meet. They are the cracks of *The bluish lines on the ground*, but that filter only takes surfaces seen from above.
`wall()` in `crack_fill.cpp` closes a gap of one or two pixels between two sides of four solid pixels each, equally far away within 3 %, that goes on
as a line for 6 pixels (without this it filled holes in the leaves of Wicked Woods, run `il`); `BAR_CRACK_SHOW=1` paints
these cyan. A few pixels between
the tips of distant firs are still filled. **Not seen**: that crack itself being closed. It shows from few places, and the three later runs past the cave had none, painted or
open. A refuted idea: the HD textures' cleared edges. The 29 textures with such an edge are signs, badges, fences and animals, none is rock.

## Beetle Battle in 16:9 (0.6.1)

Two players have the whole width, three and four a 16:9 quarter each. State 6 counts as a race from the moment its cars are there (`os_unimpl_stubs.cpp`).
With quarters the view is widened about the middle of each (`barQuarterMiddle()`), not of the screen, the sky's rectangle fills its quarter, and what lies
flat keeps to its quarter's nearer side; the map and the arrows on it stay in the middle of the screen or, with three players, of the empty quarter
(`_barRectOrigin()`, `_barOrthoPlace()`). Host runs `bq2`, `bq3`, `bq4` (Airport). The other arenas were not looked at.

## The page after the championship's save (0.6.1)

"If Rumble Paks are to be used..." has a second copy in the module `pause`, drawn by `func_pause_0040423C` ([rule U](../../docs/technical/07-codegen-fixups-and-patches.md#rule-u--no-rumble-pak-page-after-a-save)).
Its three lines are emptied, *Press Start* stays (until 1.1.3, which skips the page). Checked by putting the page into the pause menu's table (`pk1`); the championship itself was not played to there.

## Is the car too fast? (0.6.1)

No. The game multiplies by the measured length of a frame, held between 0.01 and 0.1 s (`gGameSettings + 0x80`). `BAR_DBG_DT=1` prints simulated against real time: 1.00
at every rate tried. The same scripted drive at 60, 40, 30, 20 and 15 frames a second:

| | |
|---|---|
| acceleration and top speed | the same at every rate |
| hand brake straight on | the same distance |
| hand brake while steering | stops within about 15 units at every rate; two runs at the same rate differ by as much. In the middle of the skid the speed falls slightly later at high rates |

That last part is the game's own skid model at more steps than the N64's 20 to 30 a second (*inference*: no recording of an N64 was compared). Nothing was changed.

## Hitches in Inferno Isle (0.6.1)

Console log of 0.5.9: the first lap compiled 8 combiners the pre-made file did not have, 0.6 to 1.4 s each. The file now has 89 keys, the console's own. After
that the race at Very High with anti-aliasing is limited by the GPU, 40 to 58 frames a second (`Clear` waits 5 to 14 ms). Not solved: a texture upload costs 1.3 to 1.7 ms in a
race against 0.1 ms in the menus, once a frame for the minimap, two to four times without the HD textures.

## Pre-made shader cache

GLideN64 compiles one program per combiner key when a draw first uses it; the keys seen so far are in
`shaders/GLideN64.<hash>.OpenGL.keys` and are all compiled before the game runs at the next start.
A keys file that already holds every key the game uses, shipped next to the `.nro`, removes the
first-time stutters. Built on 2026-12-20 in the host test (WSL, llvmpipe), `dist/` is git-ignored and
the file is not committed: rebuild it with `scripts/merge-shader-keys.py OUT.keys IN.keys...` (version
`0x00000005` only, count checked against the lines, each key once, first-appearance order).

**Result: 71 keys** (`0x47`). Every run started with an empty `shaders/` folder and wrote its own file;
the files were merged in the order below. `own` = keys that run wrote, `before`/`after` = the merged
count around it. Runs not listed as growing added nothing.

| Run | Route (`unlock_all=1` in `cheats.cfg` except `base_race`) | own | before → after |
|---|---|---|---|
| `base_race` | boot, Single Race, Full Grid, Easy, Coventry Cove, 40 s of throttle; resolution 3 | 43 | 0 → 43 |
| `x1` | same, track select RIGHT ×1: Mount Mayhem | 45 | 43 → 48 |
| `x2` | RIGHT ×2: Inferno Isle | 43 | 48 → 51 |
| `x3` | RIGHT ×3: Sunset Sands | 42 | 51 → 53 |
| `x4` | RIGHT ×4: Metro Madness | 51 | 53 → 61 |
| `x5` | RIGHT ×5: Wicked Woods | 44 | 61 → 62 |
| `x6` | RIGHT ×6: wraps to Coventry Cove (six tracks, no bonus track in this list) | 46 | 62 → 63 |
| `intro2` | A at 6 s, then nothing for 330 s: Controller Pak screen, logos, intro film, title, main menu | 61 | 63 → 70 |
| `idle700` | same, 700 s: adds the attract demo ("Demo · Press Start", several tracks) | 62 | 70 → 71 |
| no growth | `champ2`, `champ_adv`, `champ_pro`, `champ_bonus` (Championship, the four circuits, name entry, first race; the last shows "Disqualified"), `opts2`/`opt` (Options), `battle2`/`rec` (Records), `pause2` (pause menu, "Are You Sure?"), `ta2` (Opponents screen), `fin1` and `expert`/`hard` (the "Race Over" menu, Expert and Hard rows), `ws0_cov`, `ws0_inf` (`widescreen=0`), `str1_cov` (`stretch=1`) | 26 to 45 | none |

All runs but `base_race` used resolution 1 (`resolution=1`) to keep the menu timing steady; the check
below runs at resolution 3 and finds nothing new, which is the measurement that the keys do not
depend on it. Menu routes were found by reading the frames: the track list steps with D-pad RIGHT on
the *Track Select* screen (about 69 s into the race route), and a second run on the CPU shifts every
screen by seconds, so run at most three at a time.

**Verification** (`verify1`, the 94-s race route at resolution 3, only the merged file in `shaders/`):
`GLideN64 started in 551 ms, 71 combiners compiled (shader storage and base) (keys only)`, no
`shader storage saved` line in the whole 150-s run, and the file still holds 71 keys. The same route
without the file (`base_race`): `started in 113 ms, 2 combiners compiled`, then `shader storage saved`
lines from 6 combiners upward as the screens appeared. So the host's start-up grows by about 440 ms for
71 programs (llvmpipe; host numbers only). On the console (0.5.0 logs, 2026-12-20) the same 71 take
13.7 s, about 190 ms each, shown since 0.5.1 as a progress bar (*Start-up*, above): every key added
to the file adds that much to every start. That a file made here loads on the console rests on both builds using
libstdc++ (the `f0c3613e` hash is the same) and is *inference* until a console run confirms it.

**What the 71 keys do not cover**

* Two Player and Beetle Battle: greyed out in the main menu with one controller, so split-screen was
  not reached. Any key only they need is missing.
* A race finished: every race ended in "Race Over" (the time limit) because the car cannot be steered
  from the script (`steering_assist=1`, `solo_race=1`, `super_speed=1` in `fin1` still hit a tree). The
  results screen and the replay were not reached.
* Championship beyond each circuit's first race, and which track that race is for Advanced,
  Professional and Bonus (the frames were not checked track by track). The Easy-only Single Race route
  was run; Medium was not, Hard and Expert only on Coventry Cove (no new key).
* Options sub-screens beyond the first, the Daisy-box cheat menu, the HD texture pack.
* Without `unlock_all=1`: untested here. The first attempts to pick another track (RIGHT, stick) also
  left out an A press, so they say nothing about this save.

**A negative result.** The earlier runs in `~/bar-run/` (2026-12-15 to 2026-12-20, chained on a growing
file) held 80 keys; 10 of them no run of the current binary produced. The 2026-12-15 `race` run holds 5
that `base_race`, on the same route, does not. *Inference:* they belong to the older build or its
settings (`resolution_factor`, a different `widescreen=0`), not to a scene missed now. They are left
out; a console log with `shader storage saved` lines after loading this file would show whether the
inference is right.

## History: RT64 on deko3d, v11 to v30 (abandoned)

Before 2026-12 the port tried to keep RT64 by writing a deko3d backend for plume and translating
RT64's shaders. Thirty numbered test builds got as far as RT64's first display list and deko3d's
copy validation (v21: null texture on upload; v22: a 1D TMEM texture rejected by deko3d copies;
v23: a 2D alias for copies) but never drew the title screen. Along the way RT64's shaders were
edited without a platform guard (one sampler instead of eighteen, texture arrays cut from 8192 to
16), which would have broken the PC renderer; those edits are reverted. The whole attempt, including
its working notes and a diff of every tracked file it changed, is kept outside the repository in
`switch-port-rt64-deko3d-v11-v30.zip`.

## The data folder is `adventurerunnx` (1.1.10)

The folder on the card no longer carries the game's name. `adopt_old_data_dir` (updater_switch.cpp) runs before
anything opens a file: it renames `switch/BeetleAdventureRacing`, or moves over what the new folder lacks. An update
from 1.1.8 or 1.1.9 replaces the .nro in the old folder and starts it from there, so the program moves too and the
updater gets its new path. The .nro keeps its name: released versions download it under that name.

## The installer, and the icon on the HOME menu (1.1.10)

`port/switch/installer/` builds `AdventureRunNX-Installer.nro`: one file, with the game's `.nro` in it, that a player runs once.
It asks for the ROM (a file browser on the card), then does four things: the game's `.nro` (not over a newer one), the ROM as
`bar.n64.us.z64` (the name and byte order the game keeps its own copy in), the list of shaders, the icon. The game's `.nro`
stays a release file of its own, because the updater looks for it.

**The list of shaders comes from the ROM** (`shader_list.cpp`). A key of GLideN64's storage is the 56 bits of operands of
`G_SETCOMBINE` and one byte of flags (`CombinerKey.cpp`). Measured on the USA ROM: each of the 1,432 UVTX textures has exactly
one `G_SETCOMBINE` in its display list, 101 different ones. Of the 93 keys of the console's own file (2026-12-24), 83 come from a
texture (75 drawn as triangles, 8 as rectangles) and 10 do not: 8 that the program sets by itself, and GLideN64's own two for copy and fill
mode. The file made from the ROM is byte for byte the console's. The other 21 combiners of the ROM were seen in no run that played the
game, only in the host test that draws every texture once; at 0.19 s a key they would add 4 s to every start, so they are left out.

**The icon is a title of its own** (`0541525F4E580000`), not a copy of the game: its program (`launcher/`) maps
`sdmc:/switch/adventurerunnx/BeetleAdventureRacing.nro` into its process, as the homebrew loader does, so an update of the `.nro` needs
nothing else, and the game has an application's memory. The build makes the title's two files but for the header's encryption; the
console does that with a key its security chip derives, tried first on a file of the system's own, so no key file is asked for. The
files' first signature cannot be valid: the console needs sigpatches, as for any forwarder.

What was tested, 2026-12-24:

* `check_host_test.py` (PC): the three byte orders of the ROM, a second run, every hash, size and signature of the title's files, read
  back by another implementation, and pictures of all pages in five languages.
* Ryujinx 1.1.1403: the launcher started a test build of the installer (applet type 0, 3.2 GB of heap), which copied the game and the
  ROM, wrote the same 93 keys and asked for the game as the next program; the game started and accepted the ROM. It then
  stopped in `sysclk_client.cpp`: `smUnregisterService` is broken in that emulator.
* That run found a fault: `svcUnmapProcessCodeMemory` over the whole program fails (InvalidCurrentMemory), since its parts have different
  permissions. The restart after an update would have ended in an error. Each part is unmapped by itself now.
* On a console (2026-12-24): the whole installation, with the icon (`title_install.cpp`: spl, ncm, ns), which no emulator run could reach. It worked.

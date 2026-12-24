# 05 — The runtime host

The recompiled C is only half a port. The other half is a native host that supplies everything the
N64's hardware and libultra used to: threads, timing, video, audio, input, saves. This chapter
covers what `src/main/` does and, more usefully, the places where the obvious implementation is
wrong.

## The three runtime layers

| Layer | Repo | Responsibility |
|---|---|---|
| **librecomp** | `lib/N64ModernRuntime/librecomp` | The recompiled-CPU side: RDRAM, `recomp_context`, overlay/section bookkeeping, ROM validation, save handling, `recomp::start()` |
| **ultramodern** | `lib/N64ModernRuntime/ultramodern` | libultra reimplemented on modern primitives: threads and the cooperative scheduler, message queues, the VI thread, the AI/audio chain, high-level input |
| **RT64** | `lib/rt64` | The renderer. D3D12 on Windows, Vulkan on Linux/Android, Metal on macOS. Consumes F3DEX2 display lists at HLE |
| **RecompFrontend** | `lib/RecompFrontend` | `recompui` (launcher, settings, controls, mods — built on RmlUi) + `recompinput` (SDL2 input and controller profiles) |

RecompFrontend consumes N64ModernRuntime and RT64 **by path** (`RECOMP_FRONTEND_N64MODERNRUNTIME_PATH`,
`RECOMP_FRONTEND_RT64_PATH`) rather than by CMake target, so it reuses the runtime and renderer the
port already builds instead of duplicating them.

`recomp::start()` takes a single `recomp::Configuration` struct in the pinned runtime; older
Zelda64Recomp-derived examples pass separate arguments. Verify every callback field name against
the vendored headers rather than against a tutorial.

## Boot order, and the two things that must not race

`main()` runs, in this order:

1. **Windows: raise the timer resolution to 1 ms** (`timeBeginPeriod`). This is not a nicety. The
   VI-synced scheduler and the gfx/task threads hand work off via timed waits; at the default
   ~15.6 ms resolution every wake quantises to ~15.6 ms, so one gfx round-trip costs ~2 quanta and a
   menu frame several — which capped the menus at ~10 fps. A race was unaffected (it always has gfx
   queued and never waits), which is exactly why this was misdiagnosed as jitter for a while.
2. **Windows: set DPI awareness before `SDL_Init`.** `SDL_WINDOW_ALLOW_HIGHDPI` alone is not enough:
   unless the *process* is DPI-aware, Windows hands the app a scaled desktop and misreports sizes.
   At 125 % SDL sees 1536×864 of a 1920×1080 display. **`SDL_HINT_WINDOWS_DPI_SCALING` is
   deliberately OFF** — with it on, geometry and mouse positions are reported in logical units while
   the drawable stays in physical pixels, a 1.25× disagreement between where a button draws and
   where a click lands.
3. Resolve the config directory (`%LOCALAPPDATA%\...` on Windows, `~/.config/...` on Linux, or the
   exe directory when a `portable.txt` is present; always `sdmc:/switch/BeetleAdventureRacing` in
   the Switch build, whose host lives in `port/switch/` and is described in
   `port/switch/PORT-NOTES.md`).
4. Load `graphics.json` and `input.json` and push them into the runtime — **before** `recomp::start()`,
   because the renderer reads the graphics config when it constructs the RT64 context and the first
   controller poll must see the input config.
5. Register the game with librecomp (`recomp::GameEntry`: hash, entrypoint, save type).
6. `bar_register_overlays()` ([04](04-static-recompilation.md#the-section-count-trap)).
7. Resolve the ROM: a previously validated ROM cached in the config dir > an explicit path argument >
   a native file picker.
8. Start the cooperative-preemption timer.
9. Register program identity and the primary font with recompui — **before** `recomp::start()`, which
   brings up the renderer, during which recompui builds its menus and throws if no primary font has
   been registered.
10. `recomp::start(config)` — blocks until the game exits.

### The deferred game start

The game thread blocks in `wait_for_game_started()` until `start_game()` runs. The VI thread only
seeds a dummy `OSViMode` while `!is_game_started()`, so starting before its first tick makes
`update_vi()` dereference a null mode. The auto-start path therefore waits on `g_bar_vi_ticked`
(set by the render context after its first present) on a detached thread, because `recomp::start()`
blocks the main thread.

On the Switch that wait has no time limit. It used to give up after 10 s, less than the renderer needs
to compile its stored shaders there; the game then started with no dummy mode seeded, never saw the
framebuffer address it checks before `osViBlack(FALSE)`, and the screen stayed black for the whole run
([`port/switch/PORT-NOTES.md`](../../port/switch/PORT-NOTES.md)). The PC auto-start still gives up
after 5 s.

**With RecompFrontend this auto-start must be disabled**, for two independent reasons. Correctness:
recompui's `add_start_game_or_load_rom_option()` calls `recomp::start_game()` itself once librecomp
reports a valid ROM, so the launcher owns that decision and auto-starting races it. Safety:
`g_bar_vi_ticked` is set by `src/main/rt64_render_context.cpp`, which the frontend **replaces** with
its own context — so nothing sets it, the wait falls through its full 5 s timeout, and the game
starts before the VI thread has ticked. That was a silent crash about nine seconds after launch.

## Threading and the audio starvation problem

**ultramodern has no preemption.** N64 threads run cooperatively: a thread holds the run token until
it does an OS message operation (`osRecvMesg` / `osSendMesg`) or blocks. On real hardware the audio
thread is preemptive — priority plus timer interrupts — so it always gets to run.

The consequence in a port: a long stretch of straight-line game-thread compute (a heavy
physics/AI/collision/display-list frame) never yields, the higher-priority audio manager never runs,
no new PCM is produced, and the host audio queue drains to empty. That is underrun crackle, and it
is worst exactly where the game is busiest.

### Cooperative preemption

`src/main/bar_preempt.cpp` plus `fix-recompiled.sh` rule (F):

* A dedicated host thread raises a global "should yield" flag every **2 ms** (~500 Hz). 60 Hz is far
  too coarse to keep a one-VI audio buffer fed across a multi-VI compute frame.
* A one-line poll is injected at **every recompiled-function prologue** — 3,147 sites — anchored on
  the `int c1cs = 0;` line that appears once in every function body:

```c
{ extern int bar_consume_yield(uint8_t* rdram);
  extern void yield_self_1ms(uint8_t* rdram);
  if (bar_consume_yield(rdram)) yield_self_1ms(rdram); }
```

* `bar_consume_yield` is a single relaxed atomic load on the hot path (the flag is clear ~99.99 % of
  calls). Only on the set path does it check that this is a game thread, that the game has started,
  and that the thread's priority is below 100 — so the audio manager (~110) and scheduler (127)
  never yield on their own work — then consumes the flag with one compare-exchange.

**Why not real preemption.** `SuspendThread`-style forcible preemption would resume the scheduler
while the game thread is mid-mutation of the lockless running queue, can deadlock on the CRT/heap
lock, and can tear RDRAM message-queue writes. Because a cooperative yield only ever fires at a
point the game thread *chose* — a function entry — exactly one N64 thread is ever on the token, and
single-writer-to-RDRAM determinism is preserved by construction.

**Not while interrupts are masked.** libultra protects its event queues and audio lists with
`osSetIntMask(OS_IM_NONE)` … `osSetIntMask(saved)`, and the functions between the two are recompiled
ones with a poll of their own. ultramodern now keeps the mask per game thread (`set_interrupt_mask`,
`interrupts_masked` in `threads.cpp`; `osSetIntMask` used to do nothing) and `bar_consume_yield` leaves
the flag set when the calling thread has interrupts masked, so the next poll after the section takes it.
*Measured* (host test, 2026-12-21): with every poll inside a masked section made to yield from the
start, the game crashed within a second in `func_8000DA6C` under `alAudioFrame`, walking a list that was
half linked. `BAR_PREEMPT_IN_MASKED=N`, N of 2 or more, does that from N seconds on; `=1` is the
behaviour before the fix, where only a poll that finds the flag set yields.

`BAR_NO_PREEMPT=1` disables it, which is the first thing to try when bisecting a timing regression.

### A task that outlives its memory

An `OSScTask` lives in the memory of the thread that made it. When the game unloads the audio manager,
that memory is reused while the scheduler may still hold the last audio task; see
[KNOWN_ISSUES](../KNOWN_ISSUES.md#resolved-cause-found-on-the-switch-build----freezes-and-crashes-when-a-race-is-left-or-started)
for the crash and the freeze it caused. Two things prevent it:

* `submit_rsp_task` copies the `OSTask` into its queue entry (`SpThreadTask`, `events.cpp`), as the
  console's `osSpTaskLoad` copies it to DMEM, so the task thread never reads the game's copy later;
* `bar_wait_audio_task` (`src/main/bar_state_change.cpp`, [rule K](07-codegen-fixups-and-patches.md#rule-k--wait-for-the-last-audio-task))
  makes `uvSetGameState` wait until the scheduler has completed it. `BAR_NO_STATE_WAIT=1` turns the
  wait off.

### The targeted case that came first

Rule (E) is the same idea aimed at one function. `func_uvcmidi_rom_00400940` stops the MIDI sequence
player then **spins** until it reports stopped, or 2.0 s. The player's state only advances when the
audio thread runs, and the spin never yields — so under a cooperative scheduler it burns the full
2 s timeout on *every* state transition while the host audio queue drains. A 1 ms yield injected at
the loop top fixes it.

Both rules are catalogued in [07](07-codegen-fixups-and-patches.md).

### The SI event-queue busy-spin

A second, unrelated starvation source, fixed by configuration rather than injection. BAR's SI
(controller) event queue (`main.c:311`, `D_8002F828`) has capacity **3**, and the port's low-level
`__osSiRawStartDma` posts an SI completion per call. The game does not drain them all during the
menus, so the queue fills with stale completions; with ultramodern's default `requeue_si = true`
every new completion **bounces** off the full queue in a ~15 M/sec busy-spin that starves the
cooperative scheduler and throttled the menus to ~10 fps.

SI completions are disposable — live input is re-read from PIF RAM every frame — so the port sets
`requeue_si = false` and drops the excess. `BAR_REQUEUE_SI=1` restores stock behaviour, which is
useful as a control: with it on the menu becomes choppy but *animation speed is unchanged*, which is
the signature of correctly delta-timed content.

## Save states

`src/main/bar_savestate.cpp` and `ultramodern/src/savestate.cpp`. The N64's memory alone does not make a state: each of the game's threads is a native thread, and where
it is in its code cannot be read from memory. It works because recompiled code keeps nothing in native variables across a call (registers are in a
`recomp_context`, the stack is in RDRAM), so a native thread that waits in the *same call of the same function* goes on correctly with other registers and other memory.

* **Where.** The game's thread takes and restores a state itself, at the top of its main loop (rule V in [07](07-codegen-fixups-and-patches.md)). It waits there until the
  scheduler has no task, no picture is being drawn, no message is on its way, and the other four threads are where they always end up: fault handler, scheduler
  and audio manager each in their one `osRecvMesg`, the kernel thread idling in the running queue.
* **What.** 8 MB of RDRAM; the port's own block at `0x80FFE000` (not the one below it, which `bar_menus.cpp` fills again); every thread's address and registers; which sections are loaded where (`section_addresses`, the
  function map); the counter behind `osGetCount`/`osGetTime`, the event queues, both VI states and the VI registers, the head of the running queue;
  the port's memories of the scene and the controllers.
* **A module can move.** The audio manager is relocatable and its `OSThread` is in its own data. After a load that native thread is another address: `UltraThreadContext`
  has `self`, `moved` and the queue and message of the receive it now waits in, which `wait_for_resumed` and `do_recv` pick up when it wakes. `OSThread::context` is a native
  pointer inside RDRAM and is written again.
* **Three pointers are elsewhere.** Some modules keep pointers at the address their section was linked for, above the N64's memory. They are read again from the
  game's table of files after a load (`restore_linked_pointers`); without that a Beetle Battle loaded by a new process crashed.
* **Not in it.** Controller Pak files, the renderer's caches (keyed by content), rumble. Timers: the game only sets one, at its start.
* The format has the size of `recomp_context` and the indices of the section table in it. A changed `recomp.h`, section list or `SavedRuntime` needs a new `kFormat`.

## Audio

The chain is `libultra → ultramodern` (`librecomp/src/ai.cpp` → `ultramodern/src/audio.cpp`) →
the host callback, delivering `count` interleaved-stereo `int16` samples pointing straight into
RDRAM with no swapping done upstream.

**The sample transform was established empirically, not assumed**: captured BAR menu music was
analysed offline by autocorrelation. The result is counter-intuitive and worth stating plainly —
librecomp's RDRAM word swizzle already yields **correct host-order `int16`** on a raw read, so
byteswapping produces white-noise screeching. The swizzle does deliver the pair as `[R, L]`, so the
host channel-swaps to `[L, R]`.

`BAR_AUDIO_XFORM` selects among the four combinations: `0` as-is, `1` byteswap only, `2`
channel-swap only (**default, correct**), `3` both. `BAR_AUDIO_CAPTURE=<path>` dumps the raw
untransformed stream so the transform can be verified offline **without opening an audio device** —
which is how this was settled without listening to noise.

`BAR_NO_AUDIO` disables both the device and the recompiled ucode.

**The Sound tab is applied by the port, not by the library.** recompui defines Main Volume, stores
it and reads it back, and nothing upstream ever applies it — the port is expected to, and this one
did not, so the slider was inert in every build up to this one. It is applied in `queue_samples`,
after the channel-swap transform and after the `BAR_AUDIO_DBG` peak/clip measurement, so those
diagnostics still measure what the *game* produced rather than what the player chose to hear.
`Mute When Not In Focus` is applied in the same place, from a flag `update_gfx` refreshes once a
frame (`SDL_WINDOW_INPUT_FOCUS`) — the game thread has no business asking SDL about window state.

Silence is queued as **zeroes rather than as nothing**. `get_frames_remaining` reports the depth of
the SDL queue, and both the game and this port's frame limiter pace themselves from that answer, so
a muted game that queued nothing would be told it was starving and would run away from its own
clock.

There is no separate Music Volume, and the reason is a limit rather than an omission: Main Volume is
applied to the finished buffer, which is the only place this port can reach, and music and effects
are already mixed together by the time they arrive. Separating them means reaching into the game's
own sequence players. `wave-race-64-recomp` has the option because that work was done there.

See also [04 — the RSP audio microcode](04-static-recompilation.md#the-rsp-audio-microcode) for the
2.0I-vs-2.0J jump-target problem, and
[04 — hardware-register stubs](04-static-recompilation.md#hardware-register-stubs) for why
`osAiGetLength` returning zero silently destroys audio latency.

## Input — the low-level SI/PIF path

BAR does **not** use the high-level `osContStartReadData` that ultramodern reimplements. It goes:

```
osContStartReadData()
  → __osPackReadData()          fills PIF RAM with button = 0xFFFF placeholders
  → __osSiRawStartDma(OS_WRITE)
  → osRecvMesg(SI queue)        waits for SI completion
  → __osSiRawStartDma(OS_READ)
  → parse
```

ultramodern stubs `__osSiRawStartDma`, so with a stub the game (a) deadlocks waiting for the SI
event and (b) reads the `0xFFFF` placeholders as every button held. `src/main/os_unimpl_stubs.cpp`
implements it: it posts the SI event, and on the READ DMA writes a real controller response into
PIF RAM.

PIF RAM per controller is `__OSContReadFormat`, 8 bytes:
`dummy, txsize, rxsize@2, cmd, button@4 (BE u16), stick_x@6, stick_y@7`. The top bits of `rxsize`
carry the channel-error flags (`0x04` = 4 bytes, no error).

Three defects found here, each of which produced a symptom nowhere near its cause:

* **`__osMaxControllers` (byte at `0x80032231`) is left at 0** by BAR's controller init, so
  `__osPackReadData` packs *zero* read-button commands — the PIF is just `CONT_CMD_END` and every
  read returns an empty buffer. The host writes `4` there on every `__osSiRawStartDma`, which happens
  during `osContInit`'s SI operations, before the first read-button pack. (An earlier
  `fix-recompiled.sh` rule clamped the same byte inside the generated code; it was redundant and was
  removed. The host-side write binds to a fixed data address, which is strictly better than an
  instruction-address anchor.)
* **BAR sometimes calls `__osSiRawStartDma` with a corrupt `a1`** — observed `pifram = 0x????21F0`,
  the low bits of the real PIF RAM with a garbage high half. `MEM_BU` on that faults. The handler
  only touches the buffer when `a1` is a sane KSEG0 8 MiB address, and otherwise just posts the SI
  event so the game does not deadlock.
* The SI queue depth issue described above.

## Input goes through recompinput

The SI/PIF plumbing above is *how* a button reaches the game. **What** each button is comes from
somewhere else, and in the frontend build that somewhere is `recompinput`, not this port.

This was not always so, and the intermediate state is worth recording because it looked like a
working build. The port grew its own input layer — `src/main/bar_input.cpp` plus
`src/game/input_config.cpp` — which opened SDL pads itself, kept per-port bindings, and was edited
by a Controls dialog in the old `src/ui`. When RecompFrontend replaced `src/ui`, that dialog went
away but the layer under it stayed wired up, and the result was a build in which:

* **no gamepad worked at all**, because `bar::input`'s device list was built from
  `SDL_CONTROLLERDEVICEADDED` / `REMOVED`, which now go to recompinput's pump and nowhere else;
* **every rebinding in the Controls tab did nothing**, because the tab writes `controls.json`, which
  only `recompinput::profiles` reads, while the game was resolved from `bar::input_config`'s own
  tables;
* **rumble did nothing**, for the same reason as the pads — `bar::input` had no open handle to
  rumble — and the General tab's Rumble Strength scaled nothing.

None of that is visible in a screenshot, and the keyboard kept working throughout, because SDL's
keyboard state is global and `bar::input` read it directly.

The bridge is two functions in `src/frontend/bar_frontend.cpp`, and nothing else in the port
includes a recompinput header:

| Function | What it answers |
|---|---|
| `bar::frontend::port_assigned(port)` | Whether this N64 port has anything driving it. Port 0 always does; 1–3 once a player is assigned to them — a pad, in connection order, or the keyboard through "Assign players". |
| `bar::frontend::poll_port(port, &sx, &sy)` | The port's live N64 button mask and stick, with the player's own bindings applied. |

`profiles::get_n64_input` returns the stick normalised to [-1, 1] and already deadzoned; the bridge
scales it to the N64's own ±80, which is the range the joybus bytes carry and what the rest of the
port has always used. The button mask needs no translation at all: recompinput's
`DEFINE_N64_BUTTON_INPUTS` values (`A = 0x8000`, `B = 0x4000`, `Z = 0x2000`, `START = 0x1000`, … )
are the hardware's, and identical to the `nbits` table in `src/game/input_config.cpp`.

`bar::input` is **not** retired. It still owns the Controller Pak and the per-port pak type, which
recompinput has no concept of, and it is still the whole input path in the headless build — where
there is no recompinput to ask. `#ifdef BEETLE_ENABLE_FRONTEND` picks between them in four places:
`bar_poll_keyboard`, `bar_port_connected`, `bar_port_pak` and `input_set_rumble`.

### Multiplayer: every route asks `bar_port_connected` and `bar_port_pak`

Which ports exist, and which accessory each holds, is answered in one place — `bar_port_connected`
and `bar_port_pak` in `main.cpp` — and asked by **both** routes to the game: the high-level
ultramodern callbacks, and the raw SI stub in `os_unimpl_stubs.cpp`, which is the one BAR actually
reads pads through.

That second caller is the whole of the first multiplayer bug. The SI stub used to ask `bar::input`
directly, and in the frontend build `bar::input` knows no pads, so its config said port 0 only. A
second pad was assigned to player two, `poll_port(1)` returned its buttons correctly, and the game
never asked for them: port two answered `REQUEST_STATUS` with `NO_RESPONSE`. The launcher showed two
players; the game had one. Nothing on screen distinguishes that from a player assignment problem.

In the frontend build the accessories are fixed rather than configured: **port 0 holds the Controller
Pak** (served together with a Rumble Pak on the same slot, see [One slot, both
accessories](#one-slot-both-accessories)), and **every other occupied port holds a Rumble Pak**. Only
port 0 saves. The headless build keeps `bar::input`'s per-port config.

A Rumble-Pak-only port answers the data area (`< 0x8000`) the way the real accessory does — zeros,
writes dropped — so `osPfsInitPak` finds no filesystem, the uvcont classifier falls through to the
motor probe, and no `mempak_pN.pak` is created for it.

The status query needed a second fix to reach ports 1–3. `__osPfsRequestOneChannel` sends the
short-format `REQUEST_STATUS` (`01 03 00 FF FF FF FE`) after **one `0x00` skip byte per channel**, so
port two's is `00 01 03 00 …`. The stub recognised only channel 0; port two's query fell into the
8-byte block loop, which read it as a port-0 status query and answered with port 0's pak bit, and
ports three and four were left with the `0xFF` placeholders — `CARD_ON` together with
`ADDR_CRC_ER`, which `__osPfsGetStatus` reports as `PFS_ERR_CONTRFAIL`. The stub now counts the
leading zeros to find the port. The 8-byte button/status blocks cannot be mistaken for this: their
dummy byte is `CONT_CMD_NOP` (`0xFF`).

Measured with `BAR_DBG_PAK=1`, pad as player one and keyboard as player two, one 2P race:
`short STATUS port=1 -> pak=1` (115 times), `osPfsInitPak` reads of the id blocks 1/3/4/6 on port
one returning zeros, the identify handshake (`0xFE` then `0x80`), then 70 motor-on writes to port
one. Only `mempak_p0.pak` exists afterwards. Players three and four (skip counts 2 and 3) were
verified in a 4-player battle with all ports on the keyboard; see `docs/KNOWN_ISSUES.md`.

### Player assignment, and the two local changes to RecompFrontend

RecompFrontend assigns pads to players exactly one way: the Controls tab's "Assign players" button
opens a modal and each player presses a button on the pad they want. Until someone has been through
it, `players::get_player_is_assigned(n)` is false for every *n* and `get_n64_input` reads a profile
index of −1 — so a pad that is plugged in and working drives nothing, with nothing on screen to say
that a modal in a settings tab is what stands between it and the game.

`scripts/patch-recompinput.py` adds `players::auto_assign_controllers`, which fills the player list
in connection order and assigns each player the profile belonging to its pad — exactly what
committing a manual assignment does, from a list the caller supplies rather than from button
presses. Player one also keeps the single-player keyboard profile, which `get_n64_input` merges with
the controller profile, so the keys and the pad both play without either having to be chosen. The
patch refuses to run while a manual assignment is open, so the modal still wins for anyone who wants
to choose.

`refresh_players` (`src/frontend/bar_frontend.cpp`) re-runs it whenever the set of open pads **or
any pad's controller profile index** changes, and logs every device SDL enumerates (with
`game_controller=0/1`) and each player's pad and profile. A pad without an SDL game-controller
mapping never reaches the list at all; the log says so.

**Keyboard as a player (second local change, `commit_player_assignment`).** Upstream's commit only
*set* the profile for the device a player was assigned, so whatever a player held before survived.
Two consequences, both measured in `controls.json` and in play with pad = player one, keyboard =
player two:

* Player one kept the single-player keyboard profile that `auto_assign_controllers` gave it. The
  keyboard is global state, so the keys still drove player one.
* The keyboard player was handed a per-player multiplayer keyboard profile, which upstream creates
  with every binding cleared (`keyboard_mp_player_1`: 0 bindings, against 24 in `keyboard_sp`).
  Player two existed and pressed nothing.

The commit now rebuilds every player's profile pair from scratch: the keyboard player gets the
single-player keyboard profile (the one with the defaults and the one the Controls tab edits), no
other player gets a keyboard profile, and if nobody took the keyboard player one keeps it.
`auto_assign_controllers` likewise clears every slot's pair before handing them out, so a keyboard a
dialog gave to player two does not stay there after a pad is plugged in. Only one keyboard player can
exist (`process_sdl_event` refuses a second), so the overlap the cleared multiplayer profiles guard
against cannot occur. The dialog's assignment is not persisted: each launch starts from
`auto_assign_controllers` again.

It was written as a script — `scripts/patch-recompinput.py` — because RecompFrontend was a submodule
at the time, and `git submodule update` reverted the change silently, after which the build failed to
link with nothing pointing at what was lost. The library is now committed into this repository as
ordinary source, so the change simply stays and the script has nothing left to do; it is kept as the
record of what was changed and why. This mirrors `wave-race-64-recomp`, which needed the same
function for the same reason.

## Controller Pak and Rumble Pak

BAR reads and writes its saves, and drives the Rumble Pak, over the **same** `__osSiRawStartDma`
path as button reads, via `READ_PAK` (cmd 2) and `WRITE_PAK` (cmd 3). The wire format and CRC are
ported from `lib/bar-decomp/tools/ultralib/src/io/{crc.c,contramread.c,contramwrite.c,motor.c}` —
specifically the **2.0I** (`BUILD_VERSION < VERSION_J`) branch of `__osContDataCrc`.

A pak command is a single-channel transaction: `channel` filler bytes (`0x00`) then one
`__OSContRamReadFormat` block —
`dummy, txsize, rxsize, cmd, address@4 (BE u16), data[32]@6, datacrc@0x26`.

Address decoding, by 32-byte block:

| Block | Address | Meaning | Served by |
|---|---|---|---|
| `< 0x400` | `< 0x8000` | Controller Pak data | The 32 KiB per-port save store (`mempak_pN.pak`) |
| `0x400` | `0x8000` | Bank select / identify | A per-port cell: echoes what was written, but reads `0x80` after a byte `≥ 0x80` |
| `0x600` | `0xC000` | Rumble motor on/off | Host rumble (`set_rumble`) |

A write marks the save dirty only when its bytes differ from what is stored (`mempak_write`).

### One slot, both accessories

**One port presents both accessories at once**, a deliberate deviation from hardware: the real slot
holds one accessory. The same design as Hybrid Heaven's port (its `src/si_pak.cpp` and
`docs/findings/phase-05.md`), but BAR needed three layers where Hybrid Heaven needed two, all
switched off together by `BAR_NO_RUMBLE_PAK=1`.

**Correction to earlier versions of this chapter**, which said the plain bank-select echo satisfied
both accessories. It never did: until 2026-09-17 **rumble never ran in this port**. Three traced runs
to a race (`BAR_DBG_PAK=1`) contained no identify probe and no motor write at all.

**Layer 1: the identify register.** BAR's `osMotorInit` is `func_8000EA94` (the J-style probe: select
bank `0xFE`, return `PFS_ERR_DEVICE` = `0xB` if `0xFE` reads back, then select `0x80` and require
`0x80`). A plain echo fails that probe. The cell now reads `0x80` whenever the last byte written is
`≥ 0x80`, which is how a Rumble Pak's identify register behaves. The Controller Pak's bank select
writes small numbers, which still echo, and a Transfer Pak probe (`0xFE`, then `0x84` must read back)
still fails. (N64Recomp does not replace `osMotor*` here: no recompiled function calls
`osMotor*_recomp`, so the game's own libultra runs, and `input_get_device_info`'s `Pak` value
matters only for the status bit. An intermediate attempt that reported `Pak::RumblePak` there
changed nothing and was reverted.)

**Layer 2: the game's classifier skips the probe.** The `uvcont` overlay keeps one flags byte per
port, at `0x858018B6 + port*0x18` (the `+0x16` field of a 24-byte record at `0x858018A0`). Its
readers test it with masks:

| Bit | Meaning (inferred from its readers) | Read by |
|---|---|---|
| `0x1` | Controller Pak | `func_uvcont_rom_00400D5C` (save path), `00400C90` |
| `0x2` | Rumble Pak | `004015D8`, `00401520` (motor start/stop), `00401658` (re-init) |
| `0x4` | other device | written by the classifiers |
| `0x8` | error (set when a motor access fails) | all of the above bail on it |

`func_uvcont_rom_00401760` runs `osMotorInit` **only when bit 0 is clear**, and on success *assigns*
`2`. So with a Controller Pak inserted the motor was never probed, whatever the SI answered. The
flow: the per-frame state machine (`func_uvcont_rom_004002D8`) calls `0040128C` (the `osPfsInitPak`
classifier) then `00401760` when the controller status changes, and each frame drives the motor
paths for ports with bit `0x2`. The Rumble Pak screen ("If Rumble Paks are to be used, please insert
them into the Controllers now.") only waits for A/Start. Rule I lets the probe run, and on success
writes `1 | 2` instead of `2`.

**Layer 3: `osPfsInitPak` and `osMotorInit` share one `OSPfs`.** Both are handed
`0x85801918 + port*0x68`, and `osMotorInit` assigns `pfs->status = PFS_MOTOR_INITIALIZED` (8),
erasing `PFS_INITIALIZED` (1). On hardware only one of them can succeed, so it never matters. Here,
every later Pfs call failed. Measured:

| Build | Boot menu | `pfs->status` after the probe |
|---|---|---|
| Layers 1+2 only | loops "Controller Pak detected / Create New Game" ↔ "Creating game note", 2,310 probes; the existing note is never loaded | `0x8` |
| + status repair in `00401760` | "Loading game data" appears, then the same loop, 330 probes | `0x9`, then `0x8` again |
| + status repair in `00401658` | normal: loads the save, logos, Rumble Pak screen, race | `0x9` every time |

The second repair is needed because `func_uvcont_rom_00401658` (run while bit `0x2` is set) repeats
`osPfsInitPak` then `osMotorInit` on the same struct. The `BAR_DBG_PAK` state log (flags byte,
`pfs->status`, `pfs->activebank` on every change) is what found it.

**Verified (2026-09-17, `build-cmake`, scripted runs):**

* With the existing save: loads it, reaches Coventry Cove, 120 motor starts and 8,999 stops during
  a race with collisions. The save file is byte-identical afterwards.
* With a blank pak: "Controller Pak detected" → Create New Game → "Game note successfully created"
  → logos → intro.
* `BAR_NO_RUMBLE_PAK=1`: no probe and no motor writes; loads the save and reaches the race as before.

**Playtests (2026-09-17, `build-frontend`):**

* **First:** saving and loading worked, but **no rumble was felt**. Two faults explained it:
  * **The motor writes went nowhere.** `bar_handle_pak` handed them to `bar::input::set_rumble`,
    which only the headless build reads, so in the frontend build they never reached recompinput.
  * **BAR pulses the motor.** Its 120 starts in the race trace are each a single write followed by
    stops, mostly `1000` (one on, three off), sometimes `100` or `10`, so strength is set by duty
    cycle. recompinput samples the on/off bool once per frame, which mostly lands on "off". This is
    the Body Harvest pattern (framework playbook 07, "Game pulses the motor to set strength").
  * Both are fixed by the motor model below.
* **Second, with the motor model: rumble felt.**

**Still open:**

* Saving a record after a race.
* The re-init cost. The classifier and `osPfsInitPak` now re-run repeatedly: 167 cycles in a
  ~170 s race run, 812 probes in a 70 s boot-and-intro run. Pak traffic goes from 64 writes and
  210 reads to 2,672 and 7,219 in the same race script. The writes are identical bytes (no file
  rewrite since the dirty-on-change fix), but it is extra SI work on the game thread, so check the
  intro speed. *Why* it re-runs that often is not measured.

**Controller Pak support needs two independent halves, and neither works alone** — verified by
reverting each:

1. **`input_get_device_info` must report a pak.** ultramodern sets
   `OSContStatus.status = (connected_pak != Pak::None)`, and BAR gates its *entire* pak path on that
   status — with `None` it never issues an SI pak query at all. `Pak::ControllerPak` was added to
   the ultramodern fork for this: it reports the accessory as present without `osMotorInit`
   accepting the port as a rumble device (which only accepts `RumblePak`).
2. **The SI stub must answer the query and serve the transactions**, including the **short-format**
   (`txsize, rxsize, cmd`) pak status query — the original stub understood only one of the two PIF
   command layouts and silently skipped BAR's, leaving the `0xFF` placeholders untouched.

`BAR_DBG_PAK=1` traces every pak transaction and every distinct SI frame shape in both directions.
It is what diagnosed both halves and is worth keeping.

On the Switch `bar_pak_motor` is in `port/switch/platform/input_switch.cpp`, which sends the same model's level
to the controllers' vibration ([PORT-NOTES, *Vibration*](../../port/switch/PORT-NOTES.md#vibration-055)).

### The motor model (`src/main/bar_rumble.cpp`)

Body Harvest's model with its constants unchanged, one instance per port. Every motor write, whether
from the joybus motor register or from ultramodern's `set_rumble` callback, goes through
`bar_pak_motor` (`main.cpp`) into `bar::rumble::motor`. Once per frame, `pump_events()` works out
each port's on-fraction since the last frame (the duty), low-passes it (40 ms up, 80 ms down),
multiplies by General → Rumble Strength, and sends the result to both motors of that player's own pad
(`recompinput::players::get_player(port).controller`). Values below `0x0400` become 0. A new value is
sent when it changes by `0x0800` or more, and a held level is re-sent every 100 ms with a 250 ms
duration. With Mute When Not In Focus on, alt-tabbing away stops the motor too.
`recompinput::update_rumble` is no longer called.

Measured (`BAR_RUMBLE_TRACE=1`, `build-cmake`, where the model runs for the trace only, in the same
scripted Coventry Cove race): port 0 gets 35–68 motor writes a second, mean duty per second
0.00–0.32, peak level 0.43–0.90, strength sent up to `0x91FE` at a 100 % slider. **Felt on a real pad in Daniel's playtest (2026-09-17).**

Switches: `BAR_RUMBLE_RAW=1` goes back to recompinput's on/off path. `BAR_RUMBLE_TRACE=1` logs one
line a second per active port.

### Landing on the wheels: the game's missing sign

The game asks for a shake with `func_rumble_00400050(port, strength, seconds, delay)` (`gRumbleExports` + 4). It
keeps the time left for each of 8 levels, `(int)(strength * 7)` held to 0..7, and once a frame
`func_rumble_00400138` plays the highest live level from a table of 12 steps at the module's `+0x3E0`: level 0 is
all off, level 1 is on for 2 steps of 12, level 3 for 4, level 7 for all.

`func_motion_00408FD4` handles a contact of the player's car: points 0 to 3 are the wheels, 4 to 11 the body. The
speed along the contact's normal (`+0x20`) is negative on impact. For the body the game takes its absolute value
times 0.025. For a wheel that was in the air (`+0x12A` of its record) it plays the landing sound with the
negated speed, but passes the speed itself, divided by 40, as the strength: below zero, so level 0, no pulse.
**A car that lands on its wheels never shakes, on the N64 either** (read from the code; not tried on a console of
the time). That the sign is a mistake is *inference*, from the same scale in both branches.

The Switch build replaces the strength (`bar_landing_rumble`,
[rule P](07-codegen-fixups-and-patches.md#rule-p--landing-on-the-wheels-vibrates)); the PC build keeps the game's.
`BAR_RUMBLE_TRACE=1` logs each landing there with its speed.

## Presentation and the render context

`src/main/rt64_render_context.cpp` implements the `RendererContext` ultramodern drives: `send_dl()`
per graphics task, `update_screen()` per VI interrupt.

**BAR uses RT64's `Console` presentation mode — present strictly from the VI origin, at VI time.**
This is not a preference; the main-menu film-roll transition requires it. That transition **pans the
VI origin** with `osViSwapBuffer` across a pre-rendered tall framebuffer without redrawing anything:

* `PresentEarly` presents only freshly *rendered* content, so it drops the VI-origin pan entirely
  and the transition collapses to an instant swap.
* `SkipBuffering` presents the just-rendered framebuffer, so when setup renders the destination page
  it flashes that page for one frame *before* the pan begins.
* `Console` presents exactly the VI-origin framebuffer each frame, so the roll scrolls cleanly.

The full investigation is [`../R6_FILMROLL_FINDINGS.md`](https://github.com/danielgomesvieira2000/beetle-adventure-racing-recomp/blob/main/docs/R6_FILMROLL_FINDINGS.md).

Related: **pre-game presentation depends on ultramodern alternating a dummy VI framebuffer address
each frame.** A merge resolution that kept BAR's `0x100000` base but dropped the alternation made
the launcher render once and then ignore all input — events reached recompinput and queued, but
recompui's UI loop lives in RT64's `draw_hook`, and the renderer had stopped presenting because a
constant address looks like the same frame forever. Console mode makes this especially sharp.

**MSAA and internal resolution are applied only through RT64's validated setup path.** Changing
them live is fragile and crashes: RT64's runtime `updateMultisampling()` skips the device
sample-count check that setup performs, and live render-target reallocation is brittle. The context
snapshots the values RT64 actually configured after setup (setup may have downgraded MSAA if the
device does not support the requested count) and re-asserts them on every runtime config update, so
those two settings change only across a restart. They still persist to `graphics.json` and take
effect on the next launch. Every other setting — refresh rate, aspect ratio, HUD ratio, window mode,
HDR — applies live.

### When a graphics task is reported done

ultramodern reports the RSP done when its graphics thread takes the task off its queue, before
`send_dl()`, and the RDP done after `send_dl()` returns. BAR's scheduler (decomp `src/sched.c`) has a
watchdog built on the RSP report: at a VI with an audio task waiting and the RSP still busy with
graphics, `_uvScHandleRetrace` asks the task to yield (librecomp ignores yields); if the RSP is still
busy at the next VI it calls `_uvScDlistRecover`, which posts fake RSP and RDP completions. The frame
is then released and the game rebuilds the next display list in that buffer — the same recovery path
whose `SP_STATUS` write [rule G](07-codegen-fixups-and-patches.md#rule-g--sp_status-hardware-write-guard)
guards. So any renderer that falls more than a VI behind makes the game overwrite lists it has not
drawn yet.

RT64 parses a list quickly and draws it elsewhere, so the PC build keeps the default. The Switch build
renders with GLideN64, which draws inside `send_dl()` and falls behind on shader compiles and scene
loads. Measured with `port/switch/hosttest` (2026-12-15, same scripted boot-to-race input each run):

| RSP reported done | Result |
|---|---|
| at pick-up (default) | 736 and 4,156 unknown GBI commands in two runs; one run jumped to `0x00010001` and died (a black RGBA5551 fill word — *inference:* a fill rectangle from an overwritten list landed in game data) |
| after `send_dl()` | worse: 4 of 6 runs stopped at the first scene change with every game thread waiting for a message (*inference:* on the duplicate completions the recovery adds) |
| at submission, in `submit_rsp_task()` | 0 bad lists and no stop in 7 runs; the six that ran 130 s were all mid-race at the end |

The Switch build reports it at submission (`__SWITCH__` in `ultramodern/src/events.cpp`), which is
what the real RSP looks like to the game: it finishes a list within milliseconds, and the game still
waits for the RDP, reported after `send_dl()`, before it reuses the buffer.

**The RDP has a watchdog too.** `_uvScHandleRetrace` also counts the VIs the RDP stays busy, and once
that count is 50 more than the RSP's (with the RSP reported at submission, about 0.83 s of one slow
draw), it sends the RDP-done message to its own queue; `_uvScDlistRecover` does the same. The real
completion then arrives as a second one for the same task, `_uvScHandleRDP` and `_uvScDoneGfx` run
twice, and the game can end with every thread waiting for a message while VIs go on: no graphics
task is ever submitted again. Measured with `port/switch/hosttest` at 3x with the intro played to the
end (2026-12-19): with any of three GLideN64 options that made some draws take 0.4 to 0.5 s
(`EnableFragmentDepthWrite=0`, `EnableInaccurateTextureCoordinates=1`, `EnableLegacyBlending=1`) the
intro stopped for good in one of three runs in one batch and three of three in another, with 0.0
frames/s drawn, the audio silent and every game thread in `osRecvMesg` (gdb). It is
timing-dependent: a 4-s stall of the graphics thread at 20 s or 35 s did not reproduce it.

The Switch build counts the graphics tasks whose completion is outstanding, notes every RDP-done
message a game thread sends to the RDP event queue while one is outstanding (`osSendMesg` and
`osJamMesg` in `ultramodern/src/mesgqueue.cpp`), and drops that many real completions
(`__SWITCH__` in `ultramodern/src/events.cpp`). With it, the three option sets ran to the end in
parallel, with 0, 8 and 10 faked completions dropped; `bar.log`'s `perf:` line counts them. The PC
build keeps the default: RT64 never holds a task for 50 VIs.

**Dropping the second completion is not enough.** Once the game has faked one it believes the picture is done and
reuses the display list and, at a scene change, the framebuffers' memory, while GLideN64 still reads and fills there.
Seen on 2026-12-22 as a jump through `0x00010001` (two black pixels) in the particle module, a garbage pointer
in `uvdobj` and a texture rectangle without a depth buffer in GLideN64: 2 of 4 runs of the intro with the process
tied to one to four cores (`taskset`), and two runs at once without that. The Switch build therefore sends the game
at most 40 VI messages while a graphics task is outstanding (`hold_switch_vi()` in `events.cpp`); the game then
waits, and never counts to 50. Eight runs like those four ended normally, with 52 to 1,591 VIs held and 0
completions faked. The audio waits as well in such a stall; its buffer is empty by then anyway (*inference*).

### One screen update per VI, and a renderer that presents with vsync

The VI thread queues a screen update for the graphics thread at every VI, from ultramodern's own
60 Hz timer, and the graphics thread handles them in order with the graphics tasks. That only works
if handling one costs less than a VI. On the Switch the present inside it blocks until the display
refreshes, so once drawing plus presenting exceeds a VI the queue can only grow, and every display
list waits behind it. Measured with `port/switch/hosttest` made to block like vsync at 59.94 Hz and
draw 20 ms slower per task (2026-12-19): one update per VI drew 0.0 frames/s after the first 5 s;
with at most one update queued, 14 to 30 frames/s. The first console run showed the same thing as a
3D intro at about one picture a second, flicking between two frames.

The Switch build queues an update only when none is pending and lets later VIs replace the VI state
it will present (`__SWITCH__` in `ultramodern/src/events.cpp`; `BAR_FOLD_SCREEN_UPDATES=0` in the
environment restores one per VI). The game's VI messages are unchanged. The PC build keeps one
update per VI. Details: `port/switch/PORT-NOTES.md`, *First console run*.

## The launcher, and what a port actually supplies

Almost none of the launcher is this port's. recompui owns the menu, the native file dialog, the ROM
validation messages, the settings tabs, the controller remapping and the profiles that persist
between sessions. What a port supplies is four things: which game this is, what the entries say, a
stylesheet, and the fonts.

**The stylesheet is deliberately almost empty** (`assets/ui/recomp.rcss`, 31 lines). recompui carries
its theme in code as a palette of named colours, and its elements style themselves from it — which
is why every one of these ports looks alike. A sheet that sets its own colours does not restyle those
elements, it competes with them. To restyle, call `recompui::theme::set_theme_color` from C++.

**Four typefaces are staged, and every one is asked for by name.** They come from RmlUi's sample
assets — RmlUi is already vendored inside recompui, so committing a second copy of the same binaries
would only create two things to keep in step:

| File | Why |
|---|---|
| `LatoLatin-Regular.ttf` | The primary font, passed to `register_primary_font`. Without a primary font recompui *throws* at menu-creation time. |
| `LatoLatin-Bold.ttf` | The 700-weight face. recompui's default typography presets ask for weight 700 for every heading and label. |
| `LatoLatin-Italic.ttf` | The italic face. |
| `NotoEmoji-Regular.ttf` | recompui loads this **unconditionally** as a fallback face (`ui_state.cpp`'s `font_faces[]`), alongside `promptfont/promptfont.ttf`. It is not optional: without the file, `Rml::LoadFontFace` fails on every startup. |

Family names are matched from **inside** the file: `LatoLatin-Regular.ttf` declares itself
`LatoLatin`, not `Lato`. Registering the wrong one fails silently in the worst way — every element
lays out and draws in the right place, with no text in any of them.

**The launcher background is this project's own icon.** `scripts/make-launcher-logo.py` wraps
`icons/Icon.png` into `assets/ui/icons/Logo.svg` as a base64 `<image>`; lunasvg 3.x resolves those
through `plutovg_surface_load_from_image_base64`, so the launcher resolves one asset path rather than
two. The viewBox is 680×120 for a layout reason that is worth writing down, because the SVG looks
arbitrary otherwise: `set_launcher_background_svg` lays the artwork out at 100% of the window width
with height auto, centred vertically, so the **viewBox's aspect ratio is what decides how tall the
artwork is on screen**. A wide, short box puts the icon in the band between the launcher's title
(recompui places it at 25% of the window height) and its menu (the bottom quarter). A square viewBox
would have drawn the icon across both.

Unlike `wave-race-64-recomp`, the default title is **kept**: that port's artwork spells its game's
name out, and this one is only an icon, so recompui's title label is what still names the game.

**The keyboard defaults are declared here, not left to the library.** RecompFrontend's own defaults
are a different scheme again (WASD and space). `set_default_mapping_for_keyboard` sets
`wave-race-64-recomp`'s bindings, so that the two ports play the same way from the same keyboard:
arrows for the stick, X for A, C for B, Z for the Z trigger, Enter for Start, A/S for L/R, IJKL for
the C buttons and TFGH for the D-pad.

These are **not** the keys this port's older documentation described — that scheme had B on Z, the Z
trigger on Left Shift and L/R on Q/W, and it came from the bespoke `bar::input` tables that nothing
reads any more in the frontend build. Defaults apply to a profile the first time it is created; an
existing `controls.json` keeps whatever it holds until it is reset in the Controls tab.

**First run defaults to fullscreen at the display's own size.** Resolution `Auto` and aspect ratio
`Expand` are already the library's defaults; only the window mode is not. It is set after
`finalize()` — the option map does not exist until the JSON has loaded — and only when no
`graphics.json` exists, which is what makes it a first-run default rather than an override. Both
copies are set, because recompui owns the value the menu shows and ultramodern owns the one the
renderer reads. It is suppressed when `BAR_AUTOPLAY`, `BAR_SHOTS` or `BAR_SHOT_BURST` is set: a
scripted run is watched in a window, and a fresh config directory is exactly the state those runs
start from, so without the check every scripted run on a clean profile would take over the display.

## Ending the game's threads (Switch)

On the PC a process ends with its threads wherever they are. The Switch build can also hand its process to another program (after an update, `port/switch/platform/restart_switch.cpp`), and then none may
be left. `ultramodern::end_game_threads()` (`threads.cpp`) sets a flag and wakes every thread of the game; each ends at its next `wait_for_resumed`, wait for an outside message or
`dequeue_external_messages`. It ends with `pthread_exit`, not with an exception, because the frames above it are recompiled C. `recomp::start` calls it after `ultramodern::quit()`, before it joins the
rest. Nothing of this is compiled for the PC.

## SDL event ownership

**recompinput must be the sole `SDL_PollEvent` caller.** A second loop in the host races it and each
swallows events the other needs.

It is pumped from `update_gfx`, **not** from `input_poll`. ultramodern does not call `input_poll`
until a game is running, and this port sits at the launcher with no game started — pumping only from
`input_poll` left nothing draining SDL's queue at the launcher, so the window stopped answering
Windows and went "Not Responding".

**The host therefore never receives `SDL_CONTROLLERDEVICEADDED`.** `SDL_PollEvent` removes what it
returns, so a hotplug loop of the host's own sees nothing — which is why `bar::input`, whose whole
device list was built from those two events, knows about no pad at all in the frontend build. This
was open for a while and read as "pads plugged in after launch are not seen"; it was worse than
that, because no pad was seen at any time.

It is closed by a **re-scan**, in `refresh_players()` (`src/frontend/bar_frontend.cpp`), once per
frame: `SDL_NumJoysticks` / `SDL_IsGameController` / `SDL_GameControllerOpen`, which returns the
existing handle for an already-open device rather than opening it twice. That makes the rescan cheap
and correct rather than a workaround.

## Small things that cost time

* **`SDL_ShowSimpleMessageBox` works with no window.** The release build is `/SUBSYSTEM:WINDOWS`, so
  `stderr` goes nowhere a player will look and shell redirection captures nothing. Fatal
  startup errors — missing Vulkan loader, no compatible GPU — must reach a real dialog or the player
  gets a silent black window. `BAR_DBG_UI=1` writes frontend diagnostics to `bar_ui_trace.log` for
  the same reason.
* **RT64's backend is per-platform and the SDL window flags differ.** D3D12 binds to the raw HWND and
  needs no graphics-API flag; Vulkan and Metal create their swapchain surface *through* SDL and
  require the matching window flag, without which SDL fails the surface call and RT64 then
  dereferences the null surface and segfaults. The flag is deliberately omitted on Windows.
* **Font family names are matched from inside the file.** `LatoLatin-Regular.ttf` declares itself
  `LatoLatin`, not `Lato`. Registering the wrong name fails *silently*: every element lays out and
  draws in the right place, with no text in any of them.
* **"Restart Game" restarts the process.** The recompiled game cannot be cleanly re-entered
  in-process, so the pause menu's restart relaunches the executable with the same arguments and
  quits the current instance.

# 01 — The game and the ROM

## Cartridge identity

| Property | Value |
|---|---|
| Title (header) | `Beetle Adventure Rac` |
| Cartridge code | `NNSE` (USA) |
| SHA-1 | `e5ab4d226c08d22f68a2edcc48870203e67454b8` |
| MD5 | `cf97c336479ddbf1217e4dde89d9d2d3` |
| CRC1 / CRC2 | `EDF419A8` / `BF1904CC` |
| Size / format | 16 MiB, big-endian `.z64` |
| Entry point | `0x80000400` |
| XXH3-64 (of the `.z64`) | `0x56cfec69d7951f9f` — this is the hash librecomp validates against, **not** the SHA-1 |

Developed by **Paradigm Entertainment**, published by EA (1999). The engine is Paradigm's in-house
**"UV" engine**, shared with their other N64 titles — which is why so many module names are
`uv*_rom`.

No ROM, ELF, or extracted asset may ever be committed. `.gitignore` blocks `*.z64`, `*.n64`,
`*.v64`, `/elf/*.elf` and the generated symbol TOMLs for exactly this reason.

## The entry point, confirmed two ways

`0x80000400`, established independently by:

* ROM header offset `0x8` (the standard N64 header field), and
* the splat `entry` segment vram in the decomp's linker script
  (`linker_scripts/us/beetleadventurerac.ld`, `.entry 0x80000400`).

This is what `beetle-adventure-racing-recomp.toml`'s `[input] entrypoint` is set to. Getting it
wrong does not produce a diagnosable error — the recompiler happily emits a `recomp_entrypoint`
that jumps into the wrong place.

## Memory

* **4 MiB RDRAM. No Expansion Pak.** The game's own heap sizing bakes this in: `_uvMemAllocInit`
  (`0x80002A88`) computes the heap top as `0x80400000 - gMemBlock`, and `func_80005074`
  bounds-checks pointers against the same constant.
* **No TLB-mapped code.** Everything is flat KSEG0, which removes an entire class of problem that
  makes some N64 titles hard to recompile.
* The port backs **8 MiB** of RDRAM regardless, so `[0x80400000, 0x80800000)` is unused
  Expansion-Pak space. Raising both of the constants above to `0x80800000` is the single change
  that fixes the `_uvMemAlloc` out-of-memory failure on Coventry Cove in a player race — see
  [07 — rule A](07-codegen-fixups-and-patches.md#rule-a--heap-cap).
* Relocatable modules are placed by the decomp's recomp ELF at **`0x80800000 + id × 0x100000`**.
  That window is above both the game image and the extended heap, which is why the patch linker
  script ([07](07-codegen-fixups-and-patches.md#the-patch-linker-script)) has to load patches at
  `0x8F000000` rather than anywhere near `0x80000000`.

## Hardware the port has to model

| Subsystem | What BAR uses | What the port does |
|---|---|---|
| **Graphics microcode** | Stock `gspF3DEX2_fifo` (decomp `gfx_ucode: f3dex2`). *Not* a custom Paradigm ucode. | RT64 handles F3DEX2 at HLE; nothing is recompiled |
| **Audio microcode** | Stock libultra `aspMain`, **version 2.0I** (reference RSPRecomp configs are 2.0J/L) | Recompiled by RSPRecomp into `rsp/aspMain.cpp` |
| **Audio library** | libultra `alAudioFrame` / `alSeqFileNew` / ALSndPlayer, wrapped in Paradigm's UV middleware (`uvaudiomgr_rom`, `uvcmidi_rom`) | Runs recompiled; the host supplies AI register semantics |
| **Saves** | **Controller Pak only** (`osPfs*`). No EEPROM, SRAM or Flash. | Emulated at the joybus level; 32 KiB per-port `mempak_pN.pak` |
| **Rumble** | Rumble Pak over the same joybus path | Served alongside the Controller Pak from one port |
| **Controller** | The **low-level** SI/PIF path — `osContStartReadData` → `__osPackReadData` → `__osSiRawStartDma`, not the high-level API the runtime reimplements | The host implements `__osSiRawStartDma` itself; see [05](05-runtime-host.md#input--the-low-level-sipif-path) |

The controller row is the one that surprises people. Most recomp runtimes assume a game calls
`osContStartReadData` and reimplement it natively. BAR reaches the raw SI DMA, so
`ultramodern`'s stub is reached, and if you leave it a stub the game deadlocks waiting for the
SI-complete event *and* reads the `0xFFFF` placeholder as "every button held".

## The frame clock

BAR carries its own minimum-frame-length control, `D_8001F7C0`, applied in `_uvScDoneGfx`
(`lib/bar-decomp/src/sched.c`):

```c
if (D_8001F7C4 < D_8001F7C0) { D_8002F250 = (D_8001F7C0 - D_8001F7C4) + 1; }  // defer the swap
else                         { D_8002F250 = 1; osViSwapBuffer(...); }         // swap now
```

`D_8001F7C4` counts retraces since the last frame was released. **The field is one less than the
frame length in fields** — it ships as `0`, so a frame lasts one field (60 Hz) and nothing is ever
deferred. Writing `1` gives 30 Hz; `2` gives 20 Hz. The Switch build writes it in races and battles for its *Frame Rate*: always 1 for 30, and 1 for one frame of
three for 45 (`src/main/os_unimpl_stubs.cpp`; the game's steps follow the time that passes, `BAR_DBG_DT=1`).

Two properties make this the game's own correct pacing knob, and one property makes it insufficient
on its own:

* It gates **only** the gfx completion path. `_uvScDoneAud` is separate, so audio buffer generation
  and the MIDI sequencer's tempo keep full rate. (Contrast with capping VI retrace delivery, which
  halves the audio engine along with everything else and produces half-tempo music.)
* It defers the **buffer swap**, not the simulation. The game keeps stepping logic at full rate and
  simply presents fewer frames.

That distinction is the heart of the still-open "intro runs too fast" issue: on hardware the
console's heavier RCP gave the attract sequence roughly 30 Hz, and the port completes its tasks fast
enough to give it 60. Neither the retrace divider (slows everything, wrecks audio) nor the frame
limiter (keeps audio, does not slow the simulation) is the right lever. The full investigation,
including eight refuted hypotheses that should not be re-run, is in
[`../KNOWN_ISSUES.md`](../KNOWN_ISSUES.md).

## Screen-flow state

Two globals drive the whole screen state machine: `gGameStateFlag`, and
`gGameSettings[0].gameStateFlag`. `gGameSettings` is at **`0x80025CF0`** (base-game address, plain
RDRAM, directly readable host-side), with these fields measured by instrumenting the SI poll:

| Offset | Field | Notes |
|---|---|---|
| `+0x08` | `gameStateFlag` | Writing this drives the main loop's `uvSetGameState`; `BAR_FORCESTATE` uses it |
| `+0x88` | `raceState` | Read by the game as an **s16**, i.e. the word's *high half* — values arriving host-side as `0x10000`/`0x30000` are phases 1 and 3 |
| `+0xA4` | `currentGameState` | `2` = boot attract, `5` = race (including load screens), `14` = Controller Pak prompts **and** every front-end menu |

`currentGameState == 14` covering both the pak prompts and the menus is a real trap: the state
cannot distinguish them, so headless verification of "did we reach the menu" has to be done by
screenshot, not by state. Likewise `currentGameState == 5` is not "a race" — see
[06 — HUD anchoring](06-graphics.md#anchoring-the-hud-to-a-widened-frame) for the phase table that
actually separates the loading card, the countdown and the race.

## Controller patterns and the Custom map

Options > Controller, read from the decomp's unmatched assembly and checked by rewriting the tables in
the Switch build (`src/main/bar_controller.cpp`). A race never tests buttons directly: it reads nine
masks per player, in the order **gas, brake, hand brake, shift up, shift down, horn, abort, camera,
mirror**. Pause is Start and steering the stick, both fixed; menus test A, B, Start, D-pad and stick.

| What | Where |
|---|---|
| Active masks, `u32[4][9]` | `0x8002CCB0` (`gGameSettings` + 0x6FC0) |
| Pattern per player, `s32[4]`: 0 Standard, 1 Trigger, 2 Wheel, 3 Custom | `0x8002CD40` (+ 0x7050) |
| Settings block saved to the Controller Pak, 0x400 bytes | `0x8002CD98` |
| … Custom map, `u32[2][9]`; pattern, `s8[2]` | `0x8002D01C`; `0x8002D064` |

Offsets in the `selection` module (section 167; `D_selection_00400000` + offset in the decomp):

| Offset | Content |
|---|---|
| `0x21670` | the three patterns' masks, `u32[3][9]` |
| `0x21768` | the 13 assignable buttons' masks, in the Custom list's order: L, D-pad up/left/down/right, Z, C-left, R, C-up, C-right, C-down, A, B |
| `0x2179C` | the default Custom map as indices into that list |
| `0x21C70` | the indices the Custom list shows, `s32[2][11]` |
| `0x21854`, `0x2185C` | the controller screen's stick and A in the last frame, `s32[2]` each |
| `0x20A7C` | button names, `char*[3 languages][15]`; their strings fill 644 bytes from `0x1E484` |
| `0x204D0` | pattern names, `char*[3][4]` |

Whatever has two entries here serves players 1 and 2 only, and so does *Setup Controller*; the Switch build can extend it to four
([07 — rule S](07-codegen-fixups-and-patches.md#rule-s--setup-controller-for-players-3-and-4)).

Two quirks of the original: reading the pak makes the **Custom** map active whatever the pattern is, and
choosing Custom makes its map active only once the list has been opened and accepted. Wheel is more than
a table: `func_plyr_00401484` compares the pattern with 2 and then takes gas and brake from the stick.

The screen's picture is a file, UVBT 0x1D (0x57 behind the Custom list): 240x178, RGBA5551, rows of 256
pixels, drawn with its pixel (x, y) at screen (40 + x, 209 - y), y counted from the bottom. Odd rows are
stored for texture memory, with the two 32-bit halves of every 64 bits swapped: pixel x is at x ^ 2.

The Custom list's own functions, all in `selection` and all working on indices into the 13 masks:

| Function | |
|---|---|
| `func_selection_0040F430(mask)` | index of a mask, -1 if none |
| `func_selection_0040F704` | a waiting row takes the button that goes down; the action that had it gets this row's |
| `func_selection_0040F294` | accept: indices to masks, into the active masks and the settings block |
| `func_selection_0040F4BC(port)` | reset to the default map; the pattern becomes 0 |
| `func_selection_0040FDB4` | draws the list |
| `func_selection_0041088C(mask)` | the name of the action whose mask overlaps `mask`, for the controller picture |

`0x20E38` is the selected row (`s16`), `0x20E3C` whether it waits for a button (`s32`), `0x20E40` a timer.

## Fonts

UVFT files; read from the ROM and drawn by a script, and by the Switch build's `game_font.cpp`. Offsets in the
USA `.z64`: 0 at `0x980B7A` (menu titles, 19 pixels), 1 at `0x983136` (option rows, 11), 2 at `0x984AEA` (0
blurred, for shadows), 5 at `0x988DBE` (small capitals), 6 at `0x989CEA` (Futura-like, 18), 11 at `0x98DBEE`
(9, full punctuation), 12 at `0x98E982` (7). `FORM`, size, `UVFT`, then blocks of tag, size, data; `GZIP` wraps
another tag, its size and MIO0 data.

| Block | |
|---|---|
| `STRG` | the character of each glyph |
| `BITM` | 16 bytes for each: `s16` width, row length, s, t; `u32` image; `s16` height, palette offset |
| `FRMT` | `u32` format (3, IA), `u32` size (0 = IA4, 1 = IA8: intensity in the high four bits, alpha in the low) |
| `IMAG` | one per image number; rows in order, without the swapped halves of the UVBT pictures |

A character without a glyph, such as the space, is as wide as the first one, `A`.

## Textures and pictures

Read from the ROM by `scripts/make-hd-textures.py` and `port/switch/hosttest/rom_textures.cpp`; checked by comparing
hashes of the texels with what the game loads. The names of the fields are *inferred* from their values.

**UVTX**, 1,432 files (`FORM`, size, `UVTX`; `GZIP` wraps `COMM`): `u16` bytes of texels (up to 0x1000), `u16` display
list commands, six floats, the texels, the display list that loads them, then `u16` width and height, three `u8`,
`u32` flags (the low 12 bits are the file's own number), `u16` number of a second texture. From the start of this
last block: byte 15 is 0 for a texture with palettes of its own, byte 25 is their count, and the palettes follow
at byte 26, 32 bytes each. Palette *i* is loaded as TLUT *i* + 1.

**UVBT**, 100 full pictures and titles: seven `u16`: format, bits per texel, width, row length, height, tile width, tile
height; then the tiles from the top row on, each `tile width` x `tile height` (less at the end) with its rows in order.
Odd rows of a tile have the two 32-bit halves of every 64 bits swapped, except with 32 bits per texel.

## Race distance

`gGameSettings` + 0xEC (`0x80025DDC`, float) is the length of the whole race in the unit of the cars' progress: a car
that passes it has finished. Writing 100.0 there ends a race within seconds (`BAR_HOSTTEST_POKE`); writing the lap
count (+0x48) or the cars' racing bytes (+0x98) does not.

## Option pages

The pages of the menus (`selection` module) and of the pause (`pause` module) are data, read from the
modules' relocated data and checked by adding rows and whole pages to both (`src/main/bar_menus.cpp`).

* A page is a node of 0x24 bytes: `s16` number of lists, `s16`, the node B goes back to, the list, the position of
  the first row, `s16` indices of its update, draw, enter and exit functions in the module's table, `s32` font,
  `s32` space between rows, `s32` shown. The current one is `selection` + `0x21D1C`, `pause` + `0x5E50`.

* An item is 0x14 bytes: `u16` kind (0 a page or action, 1 a value, 2 a volume bar), `u16` enabled (0
  drawn grey and skipped, 1 normal, 2 hidden), `u16` index into the module's table of actions, `u16`,
  then the name in English, German and French (`char*[3]`).
* A list is `{ s16 count, s16 alignment, s16 selected, s16, items* }`. Moving the selection and drawing
  the names works from the count (`menuslct` module, `func_menuslct_004000F8` and `0040062C`).
* The values beside the names are drawn by one function per page, which counts rows itself.
* Every filled box (`menuslct` + 0x24 of its exports, `func_menuslct_00400BCC`) takes one of the frame's few
  viewports (`func_uvgfxmgr_rom_00401BD4`, the table at `uvgfxmgr_rom` + `0x22C8`), without a check: a page with ten
  of them in a race wrote past it and the display list's address was lost (host run `u1`, 2026-12-23).
* Entries of the tables of functions that no node and no item uses, in the save states read: `selection` 3, 7, 10,
  13, 14, 15, 16, 18; `pause` 10, 18, 21. *Inference* that nothing else calls them. The Switch build uses 3, 7, 10, 13, 14, 15 and 16 of the first and all three of the second.
* The font keeps 49 texts until they are drawn (`uvfont_rom`, 0x31) and drops the rest silently; a name with its shadow is two. The pause's options with
  nine rows lost the last names until they were drawn in two parts (host run `v1`).
* The titles of the menus' pages (`func_selection_00413FC4`) are pictures, UVTX files in one of three languages.

| | Options | Pause > Options |
|---|---|---|
| Items, count | `selection` + `0x1F82C`, 10 | `pause` + `0x5698`, 7 |
| List | + `0x1F8F8` | + `0x5728` |
| Position of the first row, `s16 x, y` (y from the bottom) | + `0x1F8F4` | + `0x5724` |
| Actions, `func*[]` | + `0x20F18` | + `0x5D48` |
| Values | `func_selection_0040705C` | `func_pause_0040197C` |
| Step a `u8` between two limits with left / right | `func_selection_00401B1C` | `func_pause_00402854` |

The font has the accented letters on other ASCII codes: `)` is é, `#` ö, `$` ü, `@` ä, `]` ß, `*` ç. That is fonts 0 and 1; the others have
codes of their own (in 5 the small letters `auobdgfeiwvpc` are capitals with accents).

## Language and text

* `gOptionsLanguage`, `gGameSettings` + 0x174: 0 English, 1 German, 2 French. Every text is a table with three pointers, in the module that draws it.
* It is not saved anywhere: only the game's start (`func_80000450`, 0) and the menus write it. The Switch build puts it back itself (`put_language()`, `src/main/bar_portuguese.cpp`).
* `selection` + `0x202E4` is the page that asks for it (list `0x202D8`, items `0x20298`), `func_selection_0041ABFC` takes the answer. In *Options* it is
  row 7, `func_selection_00403E78`. Both unload the thirteen title pictures of the old language and load those of the new one, and set `gGameSettings` + 0x179, the speed's
  unit: 1, miles, for English and 0 for the others.
* **All text passes two functions** of `uvfont_rom`: `_uvFontStrWidth(font, s)` (also behind the module's `uvFontWidth(s)`) and `uvFontPrintStr(x, y, s)`, which looks each
  character up at once and keeps numbers, not the string. It prints 50 characters and writes a 0 into a longer string. The current font is at module data + `0x9EC`.
* **A font in memory** (`func_uvfontld_rom_00400050`): `{ char* characters, s32 images, u8 format, u8 size, u8* glyphs, u8* image[40] }`. A character's glyph is the
  one with its number in `characters`: 16 bytes, `s16` width, row length, x, y, then the image's address (its number in the file), `s16` height and a palette. All
  glyphs hang from the same line; capitals start in the cell's first row, except in fonts 5 and 6, which have three rows of room above. Codes from 0x80 on work.
* Thirteen fonts. Texts use 0, 1, 2 (font 0 blurred: its shadow), 5 (small headings, capitals), 6, 11 and 12.
* **Words in pictures**, one for each language: the titles; UVTX 42 *lap*, 45 *Bonus*, 46 *Wrong Way*, 1420 the car's three values, 1008 the arena's *EXIT*; UVBT 0x1A
  Beetle Battle's help, 0x3F *Loser*, 0x41 *Winner* (each with a mask in the next file), 0x58 *Not Available*. The intro's words, UVBT 0x45 to 0x50, are
  English in all three, and so is the speech.

## The race camera

`cam` module (section 26), read from its unmatched assembly and used by `src/main/bar_camera.cpp`. The
camera object is an orbit around the car: yaw `+0x150`, pitch `+0x154`, roll `+0x158`, distance `+0x15C`
wanted this frame; `+0x160` to `+0x16C` the same as shown, eased towards them by `func_cam_00402934`, which
then builds the view matrix at `+0x1A8`. `+0x2` is the player, `+0x1E8` the car (its matrix at `+0x358`,
velocity at `+0x3DC`), `+0x1EC` the chosen camera. The cameras are 0x48-byte entries at `cam` + `0x4980`:
`+0x14` distance, `+0x18` pitch, `+0x20` yaw (3.14 for the mirror views), `+0x38` 0 for the ones inside the
car, `+0x40` the next camera, `+0x44` the mirror view. Between the wanted values and the easing,
`func_cam_004022E0` pulls the camera in front of anything between it and the car and
`func_cam_0040263C` pushes it off the ground. `gGameSettings` + 0x80 is the frame's time in seconds.

## Why BAR is a good recompilation target

Worth stating explicitly, because these are the properties to check before starting a port of any
other title:

* **Stock graphics microcode.** A custom ucode means either extending the renderer's HLE or
  recompiling the ucode with RSPRecomp and running it against an LLE path. F3DEX2 is supported
  directly.
* **No TLB.** Flat KSEG0 addressing means recompiled code can index RDRAM directly.
* **One save medium, and a simple one.** A Controller Pak is 32 KiB of RAM behind a documented
  joybus protocol. Flash and EEPROM emulation would each have been more work.
* **A byte-matching decompilation already exists.** Not a prerequisite for recompilation, but it
  is the source of the symbol-rich ELF and the module layout — see [03](03-decompilation.md).

The one property that made it *hard* is the module system: ~133 relocatable overlays that stream in
and out during a race. That is the subject of [02](02-engine-and-modules.md).

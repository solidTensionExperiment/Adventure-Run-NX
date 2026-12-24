# 07 — Codegen fixups and MIPS patches

There are exactly two places a change to the game's behaviour may live, and choosing the wrong one is
the most consequential decision in this part of the codebase.

| Layer | Binds to | Rots when | Use for |
|---|---|---|---|
| **`scripts/fix-recompiled.sh`** | N64 **instruction addresses** in generated C | The decomp ELF moves | Things that cannot be expressed as a named function override, and bring-up shortcuts |
| **`patches/*.c`** (`RECOMP_PATCH` / `RECOMP_HOOK`) | **Symbol names** | Never | Everything else |

Patches are strictly better and the remaining fixup rules should migrate to them where they can. Two
cannot: rule (F) applies to *every* recompiled function body rather than a named function, and rule
(C) targets RSPRecomp's output rather than the game.

---

## Part 1 — `scripts/fix-recompiled.sh`

Run **after** `./N64Recomp beetle-adventure-racing-recomp.toml` and **before** building. It is not
optional and it is not idempotent by accident — it is idempotent by design, which is exactly why it
needs the verification described below.

### Why it verifies itself

An anchor that stops matching does not fail loudly. The rule quietly applies to nothing, the build
succeeds, and the game misbehaves in a way that **looks nothing like "a patch went missing"** — an
out-of-memory on one track, dead controllers, audio crackle.

Counting changes cannot detect this, because the rules are idempotent: a second run legitimately
changes nothing, so "changed 0 files" is not a failure signal. **Every rule therefore asserts its
sentinel is present in the tree afterwards**, which holds whether it applied this run or a previous
one. A failed assertion stops the build and names the anchor that went missing.

`FIXRECOMP_STRICT=0` downgrades failures to warnings. That is for deliberate regeneration against a
changed decomp, never for a normal build.

### Codegen fixups

These are mechanical and address-independent; they cannot rot the same way.

**`$zero` loads.** A load into `$zero` (`lw $zero, ...`) is emitted as `0 = MEM_W(...)`, which is not
valid C. Rewritten to `(void)MEM_W(...)` so the read still happens for its side effects. Applied to
`RecompiledFuncs/*.c` and, as rule (C), to `rsp/aspMain.cpp`.

**Empty reloc types.** `recomp_overlays.inl` emits some relocations with an empty `.type` field —
MIPS reloc types beyond N64Recomp's `reloc_names` table. librecomp's `RelocEntryType` only covers
0..7 and the recompiled code resolves addresses inline, so they are inert for running the base game.
Rewritten to `R_MIPS_NONE` so the table is valid C++.

**Symbol-ownership renames.** Two wrappers in `src/main/` need to own symbols the generator also
defines, so the generated definition is renamed and the wrapper takes the name every caller binds to:

* `uvDoModuleRelocs` → `uvDoModuleRelocs_orig` (the [overlay bridge](04-static-recompilation.md#the-overlay-bridge))
* `func_8000E460` → `func_8000E460__hwstub_orig` (the [hardware-register stub](04-static-recompilation.md#hardware-register-stubs))

To add another hardware stub, add its name to the `for fn in ...` list **and** write the wrapper in
`hw_stubs.cpp` in the same change; the script verifies the rename happened.

**Declarations of the hand-written helpers.** The functions listed in the TOML's `ignored_funcs`
are called by the generated C but defined by hand in C++ (`src/main/*.cpp`, librecomp's
`math_routines.cpp`, ...), so `funcs.h` never declares them. MSVC and clang only warn about the
implicit declarations; GCC (the Switch build's devkitA64) rejects them. The last rule extracts every
`extern "C" void name(uint8_t* rdram, recomp_context* ctx)` definition (and every `BAR_OS_STUB(name)`)
from those sources and appends a declaration to `funcs.h` for each that is missing. It changes
nothing for the PC build, and it verifies that every extracted name ends up declared. Measured on the
current tree: 153 names.

### The behavioural rules

#### Rule A — heap cap

`_uvMemAllocInit` (`0x80002A88`, patched at `0x80002AA4`) sizes the heap as `0x80400000 - gMemBlock`,
and `func_80005074` (patched at `0x800050B0`) bounds-checks pointers against the same top. BAR is a
4 MiB game but the recomp backs 8 MiB, so `[0x80400000, 0x80800000)` is unused Expansion-Pak space.
Both constants become `0x80800000`.

Fixes the `_uvMemAlloc` out-of-memory failure in a player race on Coventry Cove. The gfx-manager
framebuffer reserve is left alone, so this only *adds* the upper 4 MiB above the framebuffers.

#### Rule B — removed

Was: clamp `__osMaxControllers` inside `__osPackReadData` (`func_8000E6E0`, at `0x8000E718`).

It is redundant. `src/main/os_unimpl_stubs.cpp` writes `4` to that byte (`0x80032231`) on every
`__osSiRawStartDma`, which happens during `osContInit`'s SI operations — before the first read-button
pack — so the clamp never had anything left to do. Verified by removing the injected line and
rebuilding: the game still takes input and reaches a race.

**Kept here as a worked example of the right trade.** The host-side write binds to a fixed RDRAM
address that is part of the game's data layout; the rule bound to an instruction address in generated
C. One rule fewer, and a more durable binding.

#### Rule C — RSP `$zero` loads

The same codegen quirk in `rsp/aspMain.cpp`, RSPRecomp's output.

#### Rule D — attract intro skip

`func_intro_004005CC` already skips the attract on START (`0x1000`) or A (`0x8000`). The game reads
input at `0x81D00618`; a B (`0x4000`) check is injected right after so B also skips.

#### Rule E — MIDI stop-wait yield

`func_uvcmidi_rom_00400940` stops the MIDI sequence player then spins until it reports stopped, or
2.0 s. The player's state only advances when the **audio thread** runs, and this spin never yields —
so under the cooperative scheduler it burns the full timeout on **every** state transition and the
host audio queue drains. A 1 ms yield is injected at the loop top (label `L_85600984`).

#### Rule F — cooperative preemption

The general form of rule E. A poll of a host-set should-yield flag is injected at **every** function
prologue, anchored on `int c1cs = 0;` — a line emitted once in every recompiled function body,
absent from forward declarations and from `rsp/aspMain.cpp`, so the RSP task thread is never touched.
3,147 injection sites; the rule requires at least 1,000 to pass verification.

Design, rationale and the priority gate are in
[05 — Cooperative preemption](05-runtime-host.md#cooperative-preemption).

**This rule cannot become a patch**, since it applies to every function body rather than to a named
function.

#### Rule G — SP_STATUS hardware-write guard

`_uvScDlistRecover`'s display-list overflow recovery path writes `0x2902` to `SP_STATUS_REG`
(`0xA4040010`) to reset the RSP, at the store at `0x80004024`. Under RT64 HLE there is no real RSP
and the RCP register range is not backed by the RDRAM buffer, so the raw store faults whenever
recovery runs. The store is guarded:

```c
if (((uint32_t)ctx->r15 & 0xFF000000u) != 0xA4000000u) MEM_W(0X10, ctx->r15) = ctx->r14;
```

Normal RDRAM stores through the same instruction are unaffected.

#### Rule H — frustum draw distance and culling width

Calls `bar_frustum_adjust` from the top of `func_uvfmtx_rom_00401F74`, handing it the six arguments
by pointer and writing back what it changed. The argument slots are the MIPS o32 layout the function
is compiled with: `a1..a3` are left, right, top, and bottom/near/far are at `0x10`/`0x14`/`0x18` of
the caller's stack — read from the same places the body is about to load them from.

Two things make this rule notable:

* **It is anchored on the function name, not an instruction address**, so unlike the rules above it
  cannot rot when the ELF moves. If you must add a fixup rule, anchor it this way.
* **It carries a verification that the hook is live, not merely present.** An earlier version
  collapsed the multi-line injection into one line, whose leading `//` then commented out the whole
  hook. It compiled, the sentinel was present, the rule reported `ok`, and the hook did nothing. The
  rule now asserts that the declaration and the call land on **separate lines** — `bar_frustum_adjust`
  must appear at least twice, and the call form specifically at least once.

That failure mode generalises: **a sentinel that can appear inside a comment is not a verification.**

The semantics of what the hook does are in
[06 — The frustum BAR draws and culls against](06-graphics.md#the-frustum-bar-draws-and-culls-against).

#### Rule H2 — the overscan inset where the viewport patch cannot win

Two name-anchored hooks into `src/main/bar_frustum.cpp`, each with the same live-call verification as
Rule H. They exist for builds where `patches/viewport_patch.c` does not replace `uvGfxClipRect`: the
Switch build is compiled with GCC, where `RECOMP_FUNC` is a strong definition (so a patch of the same
name could only collide), and it links no `RecompiledPatches`. Both act only on a 320x240 screen, and
only where `__SWITCH__` is defined (the Switch build and its host test) unless
`BAR_SNAP_OVERSCAN_INSET=1`; `BAR_KEEP_OVERSCAN_INSET=1` turns them off on the Switch.

* `bar_clip_rect_adjust`, from the top of the recompiled `uvGfxClipRect` before the body stores its
  arguments: snaps the same four inset edges as the patch (x 22 and 297, bottom-up y 16 and 223),
  reading `a1..a3` and the stack slot at `0x10` as Rule H does. Where the patch is linked it replaces
  `uvGfxClipRect` and this hook is never reached.
* `bar_skip_margin_fill`, from the top of `func_uvgeom_rom_00401270(x0, y0, x1, y1)`, which fills a
  screen rectangle (inclusive, y bottom-up) with the current fill colour: returns before anything is
  emitted when the rectangle is one of the black strips the game paints over the inset's margin — the
  two side strips at any height, the top and bottom ones at the inset's height only, so the intro's
  letterbox bars are still drawn.

**The snap alone does nothing visible (host test, 2026-12-19/20).** It was reached with exactly the
inset (`BAR_DBG_CLIPRECT=1` logs the first 40 calls) and made the race's scissor the whole screen
(`BAR_DBG_RDP=1` in the Switch port's GLideN64 patch: `sciss 0 0 320 240`), and the race kept its
margin, because the game paints the margin black every frame. A gdb dprintf on
`func_uvgeom_rom_00401270` over a 120 s run saw only these calls: 4121 each of (0,16,21,222),
(296,16,319,222), (0,0,319,15) and (0,222,319,239) in the race, and 49 each of (0,0,21,239),
(296,0,319,239), (0,0,319,45) and (0,192,319,239) over the intro's letterbox. With both hooks the
4:3 race fills the frame, and GLideN64's 16:9 mode draws the race across the whole width
(`port/switch/PORT-NOTES.md`, *Widescreen races*). The strips are not derived from the race's
camera-channel rectangle: snapping that rectangle where it is set (`func_uvchannel_rom_00400B70`,
called with exactly the inset) left them unchanged. *Not checked:* whether the PC build, where the
patch snaps the inset but nothing skips the strips, draws them too (RT64 may hide them differently).

#### Rule I — Rumble Pak on the Controller Pak's slot

Three edits in the `uvcont` overlay, all gated at run time on `bar_rumble_pak_enabled()`
(`src/main/os_unimpl_stubs.cpp`), so `BAR_NO_RUMBLE_PAK=1` runs the unpatched game:

| Site | Original | Patched |
|---|---|---|
| `func_uvcont_rom_00401760` `0x85801794` | `beq $t9,$zero` skips the motor probe on a port whose flags byte has the Controller Pak bit (and not the error bit) | branch not taken: the probe also runs beside a Controller Pak |
| same function, `0x85801800` (emitted twice, delay slot) | `sb $t2(=2), 0x16($v1)` assigns "Rumble Pak" | on a Controller Pak port: flags = `1 \| 2`, and `pfs->status \|= PFS_INITIALIZED` |
| `func_uvcont_rom_00401658`, label `after_1` (after `jal 0x8000EA94`) | — | on a Controller Pak port: `pfs->status \|= PFS_INITIALIZED` |

Plus one diagnostic call (`bar_rumble_dbg_addrs`) that hands the port-0 record and `OSPfs` addresses
to `BAR_DBG_PAK`'s state logger. Why each edit is needed, and what was measured, is in
[05 — Controller Pak and Rumble Pak](05-runtime-host.md#controller-pak-and-rumble-pak). The two
status repairs compute the port from the overlay's own `RELOC_HI16/LO16(251, …)` expressions,
because the overlay's load address is only known to the generated code.

#### Rule K — wait for the last audio task

A call to `bar_wait_audio_task` (`src/main/bar_state_change.cpp`) in `uvSetGameState`, right after its
call to `_uvScInitClientList` (0x80000948). At that point the audio modules are unloaded and their
memory free but not reused, and the original waits there: 0.2 s by intent, 0 s in fact, because the
test is the wrong way round. At 0x8000097C the ROM has `c.lt.d $f20,$f0; bc1fl <exit>` with
`$f20` = start + 0.2 and `$f0` = now, so the loop leaves as soon as less than 0.2 s has passed.

The hook waits for the scheduler's state instead of a time: the audio task in hand (`D_8002EDF8`), the
RSP status (`0x8002F251`, `'a'` while it runs audio) and the command queue (`gScheduler` + 0x78). It
gives up after 1 s with a line in the log. Measured on the host test over some 50 changes of state that
had something to wait for: 0 to 24 ms (some of them with audio tasks held back 12 ms on purpose). Before and after: [KNOWN_ISSUES](../KNOWN_ISSUES.md#resolved-cause-found-on-the-switch-build----freezes-and-crashes-when-a-race-is-left-or-started).

#### Rule L — the Switch build's controls

Hooks into `src/main/bar_controller.cpp`, all marked `BAR PAD:` in the generated code and added in one
pass. On platforms other than the Switch the functions they call do nothing (or return the original
value), so the PC build plays as before.

| Hook | Where | Effect on the Switch |
|---|---|---|
| tables | top of `__entrypoint_func_selection_400000` | the pattern masks, the default Custom map and the button names of the freshly loaded module |
| loaded | before each return of `func_selection_00416FF4` | settings read from the Controller Pak: Trigger becomes Standard, Wheel becomes Standard with the gyro on, an unchanged Custom map becomes the new default, and the race's masks follow the pattern (the game always takes the Custom map here) |
| step | `func_selection_00410614`, label `L_83C106EC` | goes through the profiles of the player's controller: Standard and three Customs, with the N64 controller Trigger too. For the game each Custom is its pattern 3 |
| chosen | before each return of the same function | the race's masks follow the profile on screen; X switches the vibration, Y the gyro, whose page (rule M's file) opens |
| label | top of the 16 functions that draw one button's line and action | draws it for the Switch controller instead; with the N64 controller the game draws its own |
| pedals | `func_plyr_00401484`, after `0x83101864` | the stick never takes gas and brake: nobody has the Wheel pattern any more (since 1.1.4) |
| picture | `uvParseBlit`, after `_uvParseUVBT` | the controller in the pictures of the controller screen, the Custom list and the Beetle Battle page (`bar_pad_picture.cpp`) |

`step` and `pedals` are anchored on addresses or register use, the others on names. The tables hook
checks that the pattern table holds the original masks before it writes anything, and leaves the
game's own controls alone if it does not. The addresses are in
[01 — Controller patterns](01-game-and-rom.md#controller-patterns-and-the-custom-map).

#### Rule M — the port's rows and pages in the game's menus

Hooks into `src/main/bar_menus.cpp`, all marked `BAR MENUS:`; they do nothing on platforms other than the Switch.
When one of the two modules has been loaded, the lists of its main page and its options become longer copies above the
N64's memory, and new pages are added as nodes of the game's own kind
([01 — Option pages](01-game-and-rom.md#option-pages)). Their functions are C++: `add_loaded_function` puts
them in the function map at `0x80FFDF00` and up, and unused entries of the modules' tables point there. Each still calls the
function that was in its entry when the page is not one of the port's. The pause's standard update and draw and the
drawing of its options are replaced in the same way.

| Hook | Where | Effect on the Switch |
|---|---|---|
| loaded | top of `__entrypoint_func_selection_400000`, `__entrypoint_func_pause_400000` | the longer lists, the new pages, the entries of the tables |
| open | top and return of `func_selection_004078D4` | shows *Cheats*, which the function finds as item 9, at its new place |
| draw | top and return of `func_selection_0040705C` | the selected row's number as it would be without the new row, and back; the *Video* heading |
| flags | the same, label `L_83C072A8` | *Map*'s greyed-out flag, written to item 5, goes to item 6 |
| value | the same, label `L_83C074FC` (end of the loop over the values) | after *Sound*: leaves the new row without a value and moves the rows below down |

`flags` and `value` are anchored on addresses and read the loop's registers. The `loaded` hook checks each
list's count and item pointer before it changes anything. Rule Q's hook also draws the titles of the new pages.
Of the module's memory at `0x80FFC000`, the strings and the native addresses are not in save states and are made again after
a load; the lists and nodes at `0x80FFE000` are. A state of version 1.0 or before, known by the missing mark at
`0x80FFE9F8`, gets the lists of this version. `section_addresses` cannot say whether a module is in memory: it keeps the
address of one that has left, so `in_memory()` looks at the module's own list first.

#### Rule N — the right stick turns the race camera

One hook, `BAR CAMERA:`, in `func_cam_00401B2C` at `L_80D01C54`, into `src/main/bar_camera.cpp` (nothing
outside the Switch build): the camera's wanted yaw and pitch are complete there and the line-of-sight and
ground checks have not run yet ([01 — The race camera](01-game-and-rom.md#the-race-camera)).

#### Rule O — two more buttons in the Custom list

Hooks into `src/main/bar_controller.cpp`, marked `BAR CUSTOM:`; they do nothing on platforms other than the
Switch, whose default controls use R3 and "L or R". The list stores an index into 13 button masks; the
hooks add index 13 (0x80) and 14 (L | R)
([01 — Controller patterns](01-game-and-rom.md#controller-patterns-and-the-custom-map)).

| Hook | Where | Effect on the Switch |
|---|---|---|
| find | top of `func_selection_0040F430` | replaces it |
| press | top of `func_selection_0040F704` | replaces it; an action that gives up L or R from "L / R" keeps the other |
| reset | top of `func_selection_0040F4BC` | replaces it |
| accept | return of `func_selection_0040F294` | writes the masks again, from the longer table |
| draw | top and return of `func_selection_0040FDB4` | each row's index is its own number and the names are in the rows' order while it runs |

All are anchored on names.

#### Rule P — landing on the wheels vibrates

One hook, `BAR LANDING:`, in `func_motion_00408FD4` after `0x825093F0` (`mfc1 $a1, $f4`, the strength of the shake
when a wheel touches the ground), into `bar_landing_rumble` in `src/main/bar_rumble.cpp`; on platforms other than
the Switch it returns the game's value
([05 — Landing on the wheels](05-runtime-host.md#landing-on-the-wheels-the-games-missing-sign)).

#### Rule Q — no title on the Rumble Pak page

One hook, `BAR PAGE:`, at the top of `func_selection_00413FC4`, which draws the title of a menu page. `bar_page_title` in
`src/main/bar_controller.cpp` reads the page's number (`0x21CE4` in the selection module) and returns 1 on page `0xE`, the one that
asks for Rumble Paks: no title. Its text is the table at `0x20524` (five lines, then the language), which `bar_controls_tables` rewrites. On
platforms other than the Switch the hook returns 0 and the page is the game's.

#### Rule R — cars keep their full model longer

One hook in `func_uvdobj_rom_00401240`, which draws every moving object, after it has asked the model for the level of detail at the
object's distance (`func_uvmodel_rom_00400608`). `bar_object_detail` in `src/main/bar_frustum.cpp` replaces the answer with the level for a quarter of
that distance (`BAR_CAR_DETAIL`, default 4; 1 = the game's own). A model's levels are 12 bytes each, the squared distance up to which one is used
at +4, the number of parts at +8; `BAR_DBG_LOD=1` prints them. What the game does not draw at all (0xFF) stays undrawn. On platforms
other than the Switch the answer is returned as it was.

#### Rule S — Setup Controller for players 3 and 4

The game's *Setup Controller* is for two players. The hooks, marked `BAR PORTS:`, go into `src/main/bar_controller.cpp` (*Players 3 and 4*); on platforms
other than the Switch they change nothing.

| Hook | Where | What was in the way |
|---|---|---|
| tables | `func_selection_0040F294`, `0040F4BC`, `0040F64C`, `0040F704`, `0040F9EC`, `0040FDB4`, `004103CC`, `00416FF4` | `s32[2][11]` at `0x21C70` (the Custom list's indices), `s32[2]` at `0x21854` and `0x2185C` (stick and A in the last frame): the address comes from `bar_port_tables`. `00419084` uses `0x21C70` as the end of the table before it, and keeps it |
| next | `func_selection_0040705C`, `0x83C0759C` | the other player is `$v0 < 1` |
| digit | the same, `L_83C075E8` and `L_83C07650` | the number is one of two strings |
| saved | `func_selection_00410614`, `0x83C106EC` | the pak's patterns, `s8[2]` at `0x8002D064` |
| name, opened, undo, accept | top of `func_selection_0041088C`, return of `004103CC`, top of `0040F64C` and `0040F294` | the pak's maps, `u32[2][9]` at `0x8002D01C` |
| texture, title | return of `func_uvtextureld_rom_004002E8`, `L_83C14648` in `func_selection_00413FC4` | the title has a texture for "1" and one for "2" (UVTX `0x5B6`, `0x5B7`) |
| sound | top of `func_snd_00400EA0` | the page calls it with 1 - port |

Since 1.1.4 `bar_next_port` offers players 1 and 2 only, as the original does: 3 and 4 play in Beetle Battles alone, whose buttons are fixed. The hooks stay; the
choice of players is one function.

What each table is was read from the code, not from the decomp's sources: an *inference* that the host runs in the
[port's notes](../../port/switch/PORT-NOTES.md#setup-controller-for-four-players-060) agree with. The game's lists of the patterns (`gGameSettings + 0x7050`) and of the
masks a race reads (`+0x6FC0`) have four entries already.

#### Rule T — the sun's glare

Marked `BAR GLARE:`, into `src/main/bar_frustum.cpp`; the Switch build only. At the top of `func_glare_00400BA4`, which counts how many of 25 pixels around the sun
are still cleared (`>= 0xFFDD`) in the depth buffer in RDRAM and writes the share to `glare + 0xE04`: the share comes from the renderer, which does not write that
buffer. At the return of `func_glare_00400518` (`0x81C006A8`), which finds the sun's place for a picture of 276x208 at (22, 16) (`+0xE08` x, `+0xE0C` y from the
bottom, `+0xE10` in front of the camera): the place moves with the full screen.

#### Rule U — no Rumble Pak page after a save

Marked `BAR PAKS:`, at the top of `func_pause_0040423C`, into `src/main/bar_controller.cpp` (`bar_rumble_page`); the Switch build only. Points the page's three lines,
`char*[3][language]` at `pause + 0x5CFC`, at an empty string. The function draws them, then the blinking *Press Start*.
Since 1.1.3 the page is not reached any more: `src/main/bar_menus.cpp` puts its own functions in the pause module's table for it (index 40, its update, calls
`func_pause_00404160`, what *Press Start* calls; 41, its drawing, draws nothing). The rule is left as a second line of defence.

#### Rule V — save states

`bar_main_loop(rdram, ctx)` right after `L_8000079C:` in `func_80000450`, the top of the game's main loop, on every platform. The game's own thread is there
between two frames in every screen, with nothing but the loop on its native stack. `src/main/bar_savestate.cpp` takes and puts back states there
([05](05-runtime-host.md#save-states)). The hook goes after the label, where `$t0` has been loaded from either side.

#### Rule W — Portuguese

Marked `BAR WORDS:`, into `src/main/bar_portuguese.cpp` and `src/main/bar_text.cpp`; the Switch build only.

* `ctx->r5 = bar_font_text(rdram, string, font)` at the top of `_uvFontStrWidth`, and `bar_font_print(rdram, ctx)` at the top of `uvFontPrintStr`, which does the same with `$a2` and the module's current font. It gives
  the string's translation, in a buffer above the N64's memory, or the string itself. Both, so that a centred text is measured in the language it is drawn in.
* `bar_font_print` also measures the text. One that is wider than its card, or that starts inside and leaves it at the right, is printed with a smaller scale
  (`uvfont_rom` + `0x9DC`, `0x9E0`, kept with each text of the queue); `bar_font_printed(rdram)` before the function's return puts the module's scale back. The card
  comes from `bar_menus_card` in `src/main/bar_menus.cpp`: the pause's dark box and the slide of the menus; elsewhere nothing is changed.
* `bar_font_sprite(rdram, message)` at the top of `uvFontMsgGenDlist`, which draws one text of the queue. The scale alone does nothing: the module's one sprite
  (`0x980`) has the attributes `0x0001` and the sprite library scales only with `SP_SCALE` (`0x10`), which the game never sets. The hook sets it for the texts made smaller
  and clears it for the rest. First tried without: the text began at its new place at full size and was cut off (host run `s_en`, 2026-12-23).
* `bar_font_loaded(rdram, ctx)` before the return of `func_uvfontld_rom_00400050`: the font gets the letters with accents.

For the game the language stays English. A fourth column in its tables was looked at first: every text is reached through `table[language]`, in twelve modules, and a
fourth would read the next text's English.

---

#### Rule X — scenery keeps its full model longer

Marked `BAR SCENERY:`, one hook in `func_uvterra_rom_004076A8` at `0x87E07934`, which draws a track's fixed objects, after it has asked the model for the level of
detail as rule R's function does. `bar_scenery_detail` in `src/main/bar_frustum.cpp` answers with the level for a quarter of the distance (`BAR_SCENERY_DETAIL`,
default 4; 1 = the game's own). A curve sign's lower level is the board without its two legs. `BAR_DBG_LOD=1` prints the levels: most scenery in Mount Mayhem has two,
up to 75 and 200, 100 and 350 or 300 and 500 units. How far an object is drawn at all does not change. On platforms other than the Switch the answer is returned as it was.

## Part 2 — MIPS patches

Patches are C cross-compiled to MIPS that override (`RECOMP_PATCH`) or hook (`RECOMP_HOOK`) game
functions **by name**. They are recompiled in single-file mode and linked so that the same-named
function takes priority over the recompiler's output.

### The toolchain, and why it needs WSL on Windows

Patches need an LLVM built with the **MIPS backend**. The Windows LLVM used for the host build does
not have one — `llc --version` lists no MIPS target and `-target mips` fails outright with
"No available targets are compatible with triple mips". That is not a flags problem.

Ubuntu's packaged clang carries every target, so `scripts/build-patches.sh` re-enters WSL and builds
there. **`clang-18` specifically**: `BUILDING.md` pins LLVM 18.1.8 because 19.x is documented as
miscompiling MIPS, and Ubuntu ships precisely 18.1.8 as `clang-18`. Apple Clang cannot target MIPS at
all, so macOS needs Homebrew LLVM 18.x for this step.

```bash
sudo apt install -y clang-18 lld-18      # one-time, inside WSL
scripts/build-patches.sh                 # patches/*.c -> patches/patches.elf
```

Compiler flags mirror the decomp's own:

```
-target mips -mips2 -mabi=32 -O2 -G0 -mno-abicalls -mno-odd-spreg
-mno-check-zero-division -fomit-frame-pointer -ffast-math
-fno-unsafe-math-optimizations -fno-builtin-memset
```

and the include set has to mirror the decomp's too — `include` alone is not enough, because
`ultra64.h` and the libultra headers live under `include/2.0I` and `include/2.0I/PR` and the decomp's
sources include them unqualified.

### The patch linker script

```
.text 0x8F000000 : { *(.text) *(.text.*) }
```

The load address must not collide with anything the game occupies, because **patch symbols keep these
addresses when the recompiler resolves relocations**:

* `0x80000400` — the game entry point
* `0x80800000` upwards — the ~133 relocatable modules

`0x80000000`, which this script originally specified, sits 1 KiB *below* the entry point, so `.text`
grew straight into the game's own code. `0x8F000000` is still KSEG0 and clear of both.

### Reference symbols

The recompiler needs symbol metadata to resolve patch relocations against the game.
`tools/gen_reference_syms.py` derives it from the decomp's `recomp.elf` (135 executable sections /
3,253 functions, plus data symbols):

```bash
wsl -d Ubuntu -- python3 tools/gen_reference_syms.py elf/recomp.elf \
    syms/beetleadventurerac.us.syms.toml syms/beetleadventurerac.us.datasyms.toml
```

**Two shapes are easy to confuse**: executable sections use `functions = [{ name, vram, size }]`;
data sections use `symbols = [{ name, vram }]`.

Custom symbols defined by the patches themselves go in `patches/custom_syms.toml`, which is parsed by
the same reader — so symbols must be grouped into **sections**. A bare list of `[[symbol]]` entries
is rejected with "Invalid symbols array", and so is a file with **no** sections, which is why that
file is currently not referenced from `patches.toml`.

```toml
[[section]]
name    = "custom"
rom     = 0x0
vram    = 0x81000000
size    = 0x1000
symbols = [ { name = "my_custom_global", vram = 0x81000000 } ]
```

### `patches.toml`

```toml
[input]
elf_path                 = "patches/patches.elf"
output_func_path         = "RecompiledPatches"
single_file_output       = true
use_absolute_symbols     = true
func_reference_syms_file = "syms/beetleadventurerac.us.syms.toml"
data_reference_syms_files = [ "syms/beetleadventurerac.us.datasyms.toml" ]
output_binary_path       = "patches/patches.bin"   # so the recompiler can fix MIPS32 relocs itself
unpaired_lo16_warnings   = false                   # clang emits many unpaired LO16s
allow_exports            = true
strict_patch_mode        = true                    # patched symbols must exist; non-patch funcs must not be symbols
```

### The linker trap — how a patch silently fails to replace anything

**This is the single most important thing in this chapter.**

N64Recomp does **not** remove a patched function from `RecompiledFuncs`. The patch simply carries the
same C name and the **linker** has to prefer it. Under `clang-cl`, `RECOMP_FUNC` expands to a **weak**
definition for the originals and the patches alike — and with two weak definitions, the linker keeps
whichever it meets first.

The first attempt built patches into a static `PatchesLib`. **A static library only contributes
members for symbols that are still undefined when it is scanned**, and by then the `RecompiledFuncs`
object holding the original had already been pulled in for some other function. So the original won
every time. The viewport patch linked cleanly, reported no error, and changed nothing — which is how
this was found.

The fix: `RecompiledPatches/patches.c` is compiled **directly into the executable**. An object file's
definitions are seen before any archive is opened, so the patch is the first definition and wins.
`wave-race-64-recomp` does the same thing for the same reason.

CMake wires it conditionally, so a fresh clone still builds before anyone has installed a MIPS
toolchain:

```cmake
if (EXISTS ${CMAKE_SOURCE_DIR}/RecompiledPatches/patches.c)
    set(BEETLE_PATCH_SOURCE ${CMAKE_SOURCE_DIR}/RecompiledPatches/patches.c)
endif()
# ... later, after add_executable():
if (BEETLE_PATCH_SOURCE)
    target_sources(beetle-adventure-racing-recomp PRIVATE ${BEETLE_PATCH_SOURCE})
endif()
```

Note the consequence for iteration: `patches.c` is globbed at configure time, so **re-run
`cmake -S . -B <builddir>` once** after it first appears.

### Full patch build sequence

```bash
scripts/build-patches.sh                 # patches/*.c -> patches/patches.elf (in WSL)
wsl -d Ubuntu -- python3 tools/gen_reference_syms.py elf/recomp.elf \
    syms/beetleadventurerac.us.syms.toml syms/beetleadventurerac.us.datasyms.toml
./N64Recomp patches.toml                 # patches.elf -> RecompiledPatches/patches.c
cmake -S . -B build-frontend             # once, after patches.c first appears
cmake --build build-frontend -j
```

### Rules for writing a patch

From `patches/viewport_patch.c`, the first real one:

* **Avoid data symbols in relocatable modules.** The module is relocatable at runtime, so a patch
  baking absolute addresses could read or write the wrong memory. Reach state through the module's
  own exported getters instead.
* **Copy the original body verbatim and make one change.** It makes the diff reviewable and it makes
  a regression attributable.
* **Leave alone anything a caller will rewrite anyway.** The viewport patch does not write the four
  "last rectangle" globals, because the caller invokes the function that stores the same values a
  moment later.
* **Check the coordinate convention twice.** See the bottom-up Y trap in
  [06](06-graphics.md#the-overscan-inset-and-the-patch-that-removes-it).

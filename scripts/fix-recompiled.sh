#!/usr/bin/env bash
# Post-process N64Recomp output. Run AFTER `./N64Recomp beetle-adventure-racing-recomp.toml`, BEFORE building.
#
# ---------------------------------------------------------------------------------------------
# WHY THIS EXISTS, AND WHY IT VERIFIES ITSELF
#
# Two kinds of change live here:
#
#   * Codegen fixups — N64Recomp emits C that does not compile. Mechanical, address-independent.
#   * BAR runtime fixes — behavioural corrections injected into the generated C, anchored on N64
#     instruction addresses (the `// 0x........:` comments) rather than on file names, so they
#     survive re-chunking.
#
# The second kind is the dangerous kind. An anchor that stops matching does not fail: the rule
# quietly applies to nothing, the build succeeds, and the game misbehaves in a way that looks
# nothing like "a patch went missing" — an OOM on one track, dead controllers, audio crackle.
#
# So every rule now VERIFIES ITS END STATE rather than counting what it changed this run. That
# distinction matters because the rules are idempotent: a second run legitimately changes nothing,
# so "changed 0 files" cannot be the failure signal. Instead each rule asserts that its sentinel is
# present in the tree afterwards, which is true whether it applied now or on a previous run.
#
# If an assertion fails the build STOPS with the anchor that went missing. Set FIXRECOMP_STRICT=0
# to downgrade failures to warnings — only useful while deliberately regenerating against a
# changed decomp, never in a normal build.
#
# Migrating these to named RECOMP_PATCH / RECOMP_HOOK functions (which bind to symbol names, not
# addresses, and so cannot rot this way) is the real fix. It is blocked: patches are C
# cross-compiled to MIPS, and the LLVM installed here has no MIPS backend. See docs/PORT-STATUS.md.
# ---------------------------------------------------------------------------------------------
set -euo pipefail
RF="$(cd "$(dirname "$0")/.." && pwd)/RecompiledFuncs"
[ -d "$RF" ] || { echo "fix-recompiled: $RF not found (run N64Recomp first)"; exit 1; }

STRICT="${FIXRECOMP_STRICT:-1}"
FAILURES=0

# require <actual> <minimum> <rule name> <what to look for if it broke>
require() {
    local actual="$1" minimum="$2" name="$3" anchor="$4"
    if [ "$actual" -lt "$minimum" ]; then
        FAILURES=$((FAILURES+1))
        echo "fix-recompiled: *** FAILED: $name" >&2
        echo "                expected at least $minimum, found $actual" >&2
        echo "                anchor: $anchor" >&2
        echo "                The recompiled output no longer contains what this rule targets —" >&2
        echo "                most likely the decomp ELF moved. Re-find the anchor; do NOT just" >&2
        echo "                delete the rule, it is a behavioural fix the game needs." >&2
    else
        echo "fix-recompiled: ok   $name ($actual)"
    fi
}

# Count matching lines across the generated sources without tripping `set -e` on no-match.
count_in_funcs() { { grep -rhc -- "$1" "$RF"/*.c 2>/dev/null || true; } | awk '{s+=$1} END{print s+0}'; }

# ---------------------------------------------------------------------------------------------
# Codegen fixups. Mechanical; these are not address-anchored and cannot rot the same way.
# ---------------------------------------------------------------------------------------------

# A load into $zero (`lw $zero, ...`) is emitted as `0 = MEM_W(...)`, which is not valid C ($zero is
# the literal 0). Rewrite to `(void)MEM_W(...)` so the read still happens for its side effects.
sed -i -E 's/^([[:space:]]*)0 = /\1(void)/' "$RF"/*.c
zero_left=$(count_in_funcs '^[[:space:]]*0 = ')
if [ "$zero_left" -ne 0 ]; then
    FAILURES=$((FAILURES+1))
    echo "fix-recompiled: *** FAILED: \$zero-load rewrite left $zero_left line(s) unfixed" >&2
else
    echo "fix-recompiled: ok   \$zero-load rewrite (none left)"
fi

# recomp_overlays.inl emits some relocs with an empty `.type` field. These are MIPS reloc types
# beyond N64Recomp's reloc_names table; librecomp's RelocEntryType only covers 0..7 and the
# recompiled code resolves addresses inline, so they are inert for running the base game. Rewrite
# to R_MIPS_NONE so the table is valid C++.
inl="$RF/recomp_overlays.inl"
if [ -f "$inl" ]; then
    sed -i 's/\.type =[[:space:]]*}/.type = R_MIPS_NONE }/g' "$inl"
    empty_left=$({ grep -c '\.type =[[:space:]]*}' "$inl" || true; })
    [ "$empty_left" -eq 0 ] || { FAILURES=$((FAILURES+1)); echo "fix-recompiled: *** FAILED: $empty_left empty reloc .type field(s) remain" >&2; }
fi

# Overlay bridge: rename the generated uvDoModuleRelocs DEFINITION so src/main/overlay_bridge.cpp
# can own the symbol. Its wrapper registers the just-loaded relocatable module with librecomp so the
# module's recompiled functions resolve, then calls uvDoModuleRelocs_orig. Idempotent.
if grep -rlq 'RECOMP_FUNC void uvDoModuleRelocs(' "$RF"/*.c 2>/dev/null; then
    sed -i 's/RECOMP_FUNC void uvDoModuleRelocs(/RECOMP_FUNC void uvDoModuleRelocs_orig(/' "$RF"/*.c
fi
require "$(count_in_funcs 'uvDoModuleRelocs_orig')" 1 \
    "overlay bridge rename (uvDoModuleRelocs -> _orig)" "RECOMP_FUNC void uvDoModuleRelocs("

# Hardware-register stubs: libultra functions recompiled raw that poke RCP registers, which are not
# memory-mapped in the recomp. Rename each generated definition so src/main/hw_stubs.cpp can own the
# symbol. Add a name here AND a stub in hw_stubs.cpp together.
for fn in func_8000E460; do
    if grep -rlq "RECOMP_FUNC void ${fn}(" "$RF"/*.c 2>/dev/null; then
        sed -i "s/RECOMP_FUNC void ${fn}(/RECOMP_FUNC void ${fn}__hwstub_orig(/" "$RF"/*.c
    fi
    require "$(count_in_funcs "${fn}__hwstub_orig")" 1 \
        "hardware-register stub rename (${fn})" "RECOMP_FUNC void ${fn}("
done

# ---------------------------------------------------------------------------------------------
# BAR runtime correctness fixes. Address-anchored; each verifies its sentinel afterwards.
# ---------------------------------------------------------------------------------------------

# (A) Heap cap: _uvMemAllocInit (0x80002A88) sizes the heap as 0x80400000 - gMemBlock (4 MB), and
# func_80005074 bounds-checks pointers against the same top. BAR is a 4 MB game but the recomp backs
# 8 MB RDRAM, so [0x80400000,0x80800000) is unused Expansion-Pak space. Extend BOTH constants to
# 0x80800000 (fixes the player-race _uvMemAlloc OOM on Coventry Cove). The gfx-manager framebuffer
# reserve is left alone, so this only ADDS the upper 4 MB above the framebuffers.
for f in "$RF"/*.c; do
    awk '
        /\/\/ 0x80002AA4:|\/\/ 0x800050B0:/ { armed=1; print; next }
        armed && /S32\(0X8040 << 16\)/      { sub(/0X8040 << 16/, "0X8080 << 16"); armed=0; print; next }
        { armed=0; print }
    ' "$f" > "$f.tmp"
    if ! cmp -s "$f" "$f.tmp"; then mv "$f.tmp" "$f"; else rm -f "$f.tmp"; fi
done
require "$(count_in_funcs 'S32(0X8080 << 16)')" 2 \
    "heap cap 0x80400000 -> 0x80800000" "// 0x80002AA4: and // 0x800050B0: followed by S32(0X8040 << 16)"

# (B) REMOVED — was: clamp __osMaxControllers in __osPackReadData (func_8000E6E0) at 0x8000E718,
# because BAR's reimplemented osContInit leaves that byte 0, so zero read-button commands got packed
# and no input reached the game.
#
# It is redundant. src/main/os_unimpl_stubs.cpp writes 4 to that byte (0x80032231) on every
# __osSiRawStartDma, and by its own comment that happens during osContInit's SI ops — before the
# first read-button pack — so the clamp never had anything left to do. Verified by removing the
# injected line and rebuilding: the game still takes input and reaches a race.
#
# One rule fewer, and a genuine one: the host-side write binds to a fixed RDRAM address that is part
# of the game's data layout, whereas this rule was anchored to an instruction address in generated C.

# (C) RSPRecomp audio ucode (rsp/aspMain.cpp): same $zero-load codegen quirk as above.
ASP="$(cd "$(dirname "$0")/.." && pwd)/rsp/aspMain.cpp"
if [ -f "$ASP" ]; then
    sed -i -E 's/^([[:space:]]*)0 = /\1(void)/' "$ASP"
    asp_left=$({ grep -cE '^[[:space:]]*0 = ' "$ASP" || true; })
    [ "$asp_left" -eq 0 ] || { FAILURES=$((FAILURES+1)); echo "fix-recompiled: *** FAILED: $asp_left \$zero-load line(s) remain in rsp/aspMain.cpp" >&2; }
fi

# (D) Intro skip: func_intro_004005CC already skips the attract on START (0x1000) or A (0x8000). The
# game reads input at 0x81D00618; inject a B (0x4000) check right after so B also skips.
fb_fix='    { extern int bar_intro_skip(void); if (bar_intro_skip() && (ctx->r5 & 0X4000)) ctx->r24 = 0X1000; }  // BAR: B also skips the attract cinematic (game already skips on START/A)'
for f in "$RF"/*.c; do
    if grep -q '0x81D00618: andi' "$f" && ! grep -q 'B also skips the attract' "$f"; then
        awk -v fix="$fb_fix" '
            { print; if (prev ~ /0x81D00618:/ && $0 ~ /ctx->r24 = ctx->r5 & 0X1000;/) print fix; prev=$0 }
        ' "$f" > "$f.tmp" && mv "$f.tmp" "$f"
    fi
done
require "$(count_in_funcs 'B also skips the attract')" 1 \
    "attract intro-skip (B button)" "0x81D00618: andi -> ctx->r24 = ctx->r5 & 0X1000;"

# (E) Audio underrun on state transitions: func_uvcmidi_rom_00400940 stops the MIDI sequence player
# then SPINS until it reports stopped, or 2.0s. The player state only advances when the AUDIO thread
# runs, and this spin never yields, so under the cooperative scheduler it burns the full timeout on
# EVERY state transition and the host audio queue drains. Inject a 1ms yield at the loop top.
midi_fix='    { extern void yield_self_1ms(uint8_t* rdram); yield_self_1ms(rdram); }  // BAR FIX: MIDI stop-wait — pump the audio thread so the seq player actually stops (else this loop spins the full 2.0s timeout, starving audio -> underrun crackle on every state transition)'
for f in "$RF"/*.c; do
    if grep -q '^L_85600984:' "$f" && ! grep -q 'BAR FIX: MIDI stop-wait' "$f"; then
        awk -v fix="$midi_fix" '{ print; if ($0 ~ /^L_85600984:/) print fix }' "$f" > "$f.tmp" && mv "$f.tmp" "$f"
    fi
done
require "$(count_in_funcs 'BAR FIX: MIDI stop-wait')" 1 \
    "MIDI stop-wait yield" "label L_85600984 in func_uvcmidi_rom_00400940"

# (F) GENERAL cooperative preemption. ultramodern has no preemption: a heavy straight-line per-frame
# update starves the pri-110 audio manager. Inject a poll of a host-set "should-yield" flag (raised
# ~500Hz by src/main/bar_preempt.cpp) at EVERY function prologue; when set, on a game thread, yield.
# bar_consume_yield self-clears and gates to game threads, so the steady cost is one relaxed atomic
# load per call. Anchored on `int c1cs = 0;`, emitted once in every recompiled function body (absent
# from forward declares and from rsp/aspMain.cpp, so the RSP task thread is never touched).
preempt_fix='    { extern int bar_consume_yield(uint8_t* rdram); extern void yield_self_1ms(uint8_t* rdram); if (bar_consume_yield(rdram)) yield_self_1ms(rdram); }  // BAR FIX: cooperative-preempt (audio)'
for f in "$RF"/*.c; do
    if grep -q '^    int c1cs = 0;' "$f" && ! grep -q 'BAR FIX: cooperative-preempt' "$f"; then
        awk -v fix="$preempt_fix" '
            { print; if ($0 ~ /^[[:space:]]*int c1cs = 0;[[:space:]]*$/) print fix }
        ' "$f" > "$f.tmp" && mv "$f.tmp" "$f"
    fi
done
require "$(count_in_funcs 'BAR FIX: cooperative-preempt')" 1000 \
    "cooperative-preempt prologue poll" "the per-function-body line 'int c1cs = 0;'"

# (G) SP_STATUS hardware-register write in _uvScDlistRecover (store at 0x80004024). The display-list
# overflow recovery path writes 0x2902 to SP_STATUS_REG (0xA4040010) to reset the RSP. Under RT64 HLE
# there is no real RSP and the RCP register range is not backed by the rdram buffer, so the raw store
# faults whenever recovery runs. Guard it; normal RDRAM stores are unaffected.
sp_fix='    if (((uint32_t)ctx->r15 & 0xFF000000u) != 0xA4000000u) MEM_W(0X10, ctx->r15) = ctx->r14;  // BAR FIX: skip RCP-register (SP_STATUS 0xA4040010) write — RT64 HLE has no real RSP; the raw store faults'
for f in "$RF"/*.c; do
    if grep -q '0x80004024: sw' "$f" && ! grep -q 'BAR FIX: skip RCP-register' "$f"; then
        awk -v fix="$sp_fix" '
            { if ($0 ~ /^[[:space:]]*MEM_W\(0X10, ctx->r15\) = ctx->r14;[[:space:]]*$/ && prev ~ /0x80004024:/) print fix; else print; prev=$0 }
        ' "$f" > "$f.tmp" && mv "$f.tmp" "$f"
    fi
done
require "$(count_in_funcs 'BAR FIX: skip RCP-register')" 1 \
    "SP_STATUS hardware-write guard in _uvScDlistRecover" "0x80004024: sw -> MEM_W(0X10, ctx->r15) = ctx->r14;"

# (H) Draw distance, and the frustum the game culls against. func_uvfmtx_rom_00401F74 is BAR's
# glFrustum(dst, left, right, top, bottom, near, far) -- the single place a perspective projection is
# built -- and its caller stores the same six values in the camera channel, from which
# func_uvchannel_rom_00401658 derives the six culling planes. So this one function is the choke point
# for both what is drawn and what the game bothers to submit. src/main/bar_frustum.cpp explains the
# numbers and the channel guard; here we only hand it the arguments and write back what it changed.
#
# Anchored on the FUNCTION NAME rather than an instruction address, so unlike the rules above it
# cannot rot when the decomp ELF moves. The argument slots are the MIPS o32 layout this function is
# compiled with: a1..a3 are left, right and top, and bottom, near and far are at 0x10, 0x14 and 0x18
# of the caller's stack -- read them back from the same places the body is about to load them from.
#
# Every line carries its own /* */ comment marker rather than a leading // on the first line. An
# earlier version of this rule collapsed to a single line, whose leading // then commented out the
# whole hook: it compiled, the sentinel was present, the rule reported ok, and the hook did nothing.
# The verification below therefore also asserts the call and the declaration land on separate lines.
frustum_hook='    { /* BAR: draw distance + the frustum the game culls against (src/main/bar_frustum.cpp) */\n        extern void bar_frustum_adjust(uint8_t*, unsigned, unsigned*, unsigned*, unsigned*, unsigned*, unsigned*, unsigned*);\n        unsigned bar_l = (unsigned)ctx->r5, bar_r = (unsigned)ctx->r6, bar_t = (unsigned)ctx->r7;\n        unsigned bar_b = (unsigned)MEM_W(0X10, ctx->r29), bar_n = (unsigned)MEM_W(0X14, ctx->r29), bar_f = (unsigned)MEM_W(0X18, ctx->r29);\n        bar_frustum_adjust(rdram, (unsigned)ctx->r4, &bar_l, &bar_r, &bar_t, &bar_b, &bar_n, &bar_f);\n        ctx->r5 = (int32_t)bar_l; ctx->r6 = (int32_t)bar_r; ctx->r7 = (int32_t)bar_t;\n        MEM_W(0X10, ctx->r29) = (int32_t)bar_b; MEM_W(0X14, ctx->r29) = (int32_t)bar_n; MEM_W(0X18, ctx->r29) = (int32_t)bar_f;\n    }'
for f in "$RF"/*.c; do
    if grep -q 'RECOMP_FUNC void func_uvfmtx_rom_00401F74(' "$f" && ! grep -q 'bar_frustum_adjust' "$f"; then
        awk -v fix="$frustum_hook" '
            { print }
            /RECOMP_FUNC void func_uvfmtx_rom_00401F74\(/ { armed = 1; next }
            armed && /^[[:space:]]*int c1cs = 0;[[:space:]]*$/ { print fix; armed = 0 }
        ' "$f" > "$f.tmp" && mv "$f.tmp" "$f"
    fi
done
# Two separate lines must mention it: the declaration and the call. One line means the hook collapsed
# and is sitting inside a comment.
require "$(count_in_funcs 'bar_frustum_adjust')" 2 \
    "frustum hook (draw distance + culling width)" "RECOMP_FUNC void func_uvfmtx_rom_00401F74("
require "$(count_in_funcs 'bar_frustum_adjust(rdram, (unsigned)ctx->r4')" 1 \
    "frustum hook call is live (not collapsed into its comment)" "bar_frustum_adjust(rdram, ..."

# (H2) The overscan inset, where patches/viewport_patch.c cannot win. That patch replaces uvGfxClipRect
# only where RECOMP_FUNC is weak (clang); the Switch build is GCC and links no patches, so its races
# keep BAR's CRT margin, and GLideN64's 16:9 mode never draws outside it. Two hooks into
# src/main/bar_frustum.cpp, both on in the Switch build and off elsewhere (the comment there has the
# switches and the measurements):
#   * bar_clip_rect_adjust, top of uvGfxClipRect: snaps the same four edges as the patch before the
#     body stores them (where the patch is linked it replaces this function and the hook is unreached);
#   * bar_skip_margin_fill, top of func_uvgeom_rom_00401270(x0, y0, x1, y1) (fill a screen rectangle):
#     returns before anything is emitted when the fill is one of the black strips the game paints over
#     the inset's margin every frame. The snap alone left those strips in place.
# Name-anchored like (H), with the same one-statement-per-line layout and the same check that the call
# is live.
cliprect_hook='    { /* BAR: snap the CRT-safe inset to the screen edges (src/main/bar_frustum.cpp) */\n        extern void bar_clip_rect_adjust(uint8_t*, recomp_context*);\n        bar_clip_rect_adjust(rdram, ctx);\n    }'
for f in "$RF"/*.c; do
    if grep -q 'RECOMP_FUNC void uvGfxClipRect(' "$f" && ! grep -q 'bar_clip_rect_adjust' "$f"; then
        awk -v fix="$cliprect_hook" '
            { print }
            /RECOMP_FUNC void uvGfxClipRect\(/ { armed = 1; next }
            armed && /^[[:space:]]*int c1cs = 0;[[:space:]]*$/ { print fix; armed = 0 }
        ' "$f" > "$f.tmp" && mv "$f.tmp" "$f"
    fi
done
require "$(count_in_funcs 'bar_clip_rect_adjust')" 2 \
    "overscan inset hook (uvGfxClipRect)" "RECOMP_FUNC void uvGfxClipRect("
require "$(count_in_funcs 'bar_clip_rect_adjust(rdram, ctx);')" 1 \
    "overscan inset hook call is live (not collapsed into its comment)" "bar_clip_rect_adjust(rdram, ctx);"
marginfill_hook='    { /* BAR: skip the black strips painted over the CRT-safe margin (src/main/bar_frustum.cpp) */\n        extern int bar_skip_margin_fill(uint8_t*, recomp_context*);\n        if (bar_skip_margin_fill(rdram, ctx)) return;\n    }'
for f in "$RF"/*.c; do
    if grep -q 'RECOMP_FUNC void func_uvgeom_rom_00401270(' "$f" && ! grep -q 'bar_skip_margin_fill' "$f"; then
        awk -v fix="$marginfill_hook" '
            { print }
            /RECOMP_FUNC void func_uvgeom_rom_00401270\(/ { armed = 1; next }
            armed && /^[[:space:]]*int c1cs = 0;[[:space:]]*$/ { print fix; armed = 0 }
        ' "$f" > "$f.tmp" && mv "$f.tmp" "$f"
    fi
done
require "$(count_in_funcs 'bar_skip_margin_fill')" 2 \
    "overscan margin strips hook (func_uvgeom_rom_00401270)" "RECOMP_FUNC void func_uvgeom_rom_00401270("
require "$(count_in_funcs 'if (bar_skip_margin_fill(rdram, ctx)) return;')" 1 \
    "overscan margin strips hook call is live (not collapsed into its comment)" "if (bar_skip_margin_fill(rdram, ctx)) return;"

# (I) Rumble Pak on the Controller Pak's slot. The uvcont overlay keeps one accessory flags byte per
# port (0x858018B6 + port*24): bit 0 Controller Pak (the save path tests it), bit 1 Rumble Pak (motor
# start/stop test it), bit 3 error. Its classifier, func_uvcont_rom_00401760, runs osMotorInit
# (func_8000EA94) ONLY when bit 0 is clear, and a successful probe ASSIGNS 2, which would drop bit 0.
# On hardware one slot holds one accessory, so that is correct; this port serves both
# (src/main/os_unimpl_stubs.cpp, bar_handle_pak). Two edits, both gated on bar_rumble_pak_enabled()
# so BAR_NO_RUMBLE_PAK=1 is exactly the unpatched game:
#   0x85801794  beq $t9,$zero -> skip the probe for a healthy Controller Pak: no longer taken.
#   0x85801800  sb  $t2(=2),0x16($v1) on probe success: keep bit 0, i.e. (old & 1) | 2.
# The sb is emitted twice (its branch delay slot); both copies are rewritten.
# The second edit also repairs the OSPfs. The classifier hands osPfsInitPak and osMotorInit the SAME
# struct (0x85801918 + port*0x68), and osMotorInit assigns pfs->status = PFS_MOTOR_INITIALIZED (8),
# erasing PFS_INITIALIZED (1): every later Pfs call then fails, the game cannot find or create its
# note, and the boot menu loops "Controller Pak detected" / "Creating game note" (measured). So when
# the port holds a Controller Pak, bit 0 of pfs->status is put back beside the motor bit.
rumble_flag_fix='    /* BAR FIX: rumble flag keeps the Controller Pak bit (rule I) */\n    if (bar_rumble_pak_enabled() && (MEM_BU(0X16, ctx->r3) & 0X1)) { /* osMotorInit shared the Controller Pak OSPfs: restore PFS_INITIALIZED */\n        int32_t bar_rec0 = ADD32(S32(RELOC_HI16(251, 0X18A0) << 16), (int16_t)RELOC_LO16(251, 0X18A0)); /* per-port records, 0x18 each */\n        int32_t bar_pfs0 = ADD32(S32(RELOC_HI16(251, 0X1918) << 16), (int16_t)RELOC_LO16(251, 0X1918)); /* per-port OSPfs, 0x68 each */\n        int32_t bar_port = ((int32_t)ctx->r3 - bar_rec0) / 0x18; /* $v1 is this port record */\n        MEM_W(0X0, (int32_t)(bar_pfs0 + bar_port * 0x68)) = MEM_W(0X0, (int32_t)(bar_pfs0 + bar_port * 0x68)) | 0X1; /* status |= PFS_INITIALIZED */\n        MEM_B(0X16, ctx->r3) = (int8_t)(0X1 | ctx->r10); /* flags: Controller Pak + Rumble Pak */\n    } else {\n        MEM_B(0X16, ctx->r3) = ctx->r10; /* unpatched assignment */\n    }'
for f in "$RF"/*.c; do
    if grep -q '0x85801794: beq         \$t9, \$zero, L_8580182C' "$f" && ! grep -q 'BAR FIX: rumble probe' "$f"; then
        awk -v fix="$rumble_flag_fix" '
            /^RECOMP_FUNC void func_uvcont_rom_00401760\(/ { print "extern int bar_rumble_pak_enabled(void);  // BAR FIX: rumble probe on the Controller Pak slot (scripts/fix-recompiled.sh rule I)" }
            prev ~ /0x85801794: beq/ && $0 ~ /^[[:space:]]*if \(ctx->r25 == 0\) \{[[:space:]]*$/ {
                print "    if (ctx->r25 == 0 && !bar_rumble_pak_enabled()) {  // BAR FIX: rumble probe also runs beside a Controller Pak"; prev = $0; next }
            prev ~ /0x85801800: sb/ && $0 ~ /^[[:space:]]*MEM_B\(0X16, ctx->r3\) = ctx->r10;[[:space:]]*$/ {
                print fix; prev = $0; next }
            { print; prev = $0 }
        ' "$f" > "$f.tmp" && mv "$f.tmp" "$f"
    fi
done
require "$(count_in_funcs 'BAR FIX: rumble probe also runs')" 1 \
    "rumble probe beside a Controller Pak" "func_uvcont_rom_00401760: 0x85801794: beq -> if (ctx->r25 == 0) {"
require "$(count_in_funcs 'BAR FIX: rumble flag keeps')" 2 \
    "rumble flag keeps the Controller Pak bit" "func_uvcont_rom_00401760: 0x85801800: sb -> MEM_B(0X16, ctx->r3) = ctx->r10;"
# Rule (I), second site. func_uvcont_rom_00401658 runs whenever the Rumble Pak bit is set (it re-inits
# the accessory: osPfsInitPak func_8000F810, then osMotorInit, then four motor stops) on the same
# shared OSPfs ($s0), and leaves pfs->status = 8 again. BAR_DBG_PAK's state log measured it:
# status 0x9 after the classifier, then 0x8 after this function, then the boot menu re-detects the
# pak and loops. Put PFS_INITIALIZED back right after its osMotorInit returns (label after_1).
rumble_reinit_fix='    extern int bar_rumble_pak_enabled(void); /* BAR FIX: rumble re-init keeps the Controller Pak OSPfs (rule I) */
    if (bar_rumble_pak_enabled()) {\n        int32_t bar_rec0 = ADD32(S32(RELOC_HI16(251, 0X18A0) << 16), (int16_t)RELOC_LO16(251, 0X18A0)); /* per-port records, 0x18 each */\n        int32_t bar_pfs0 = ADD32(S32(RELOC_HI16(251, 0X1918) << 16), (int16_t)RELOC_LO16(251, 0X1918)); /* per-port OSPfs, 0x68 each */\n        int32_t bar_port = ((int32_t)ctx->r16 - bar_pfs0) / 0x68; /* $s0 is this port OSPfs */\n        if (MEM_BU(0X16, (int32_t)(bar_rec0 + bar_port * 0x18)) & 0X1) { /* the port holds a Controller Pak */\n            MEM_W(0X0, ctx->r16) = MEM_W(0X0, ctx->r16) | 0X1; /* reinit status |= PFS_INITIALIZED */\n        }\n    }'
for f in "$RF"/*.c; do
    if grep -q 'RECOMP_FUNC void func_uvcont_rom_00401658(' "$f" && ! grep -q 'BAR FIX: rumble re-init keeps' "$f"; then
        awk -v fix="$rumble_reinit_fix" '
            { print }
            /^RECOMP_FUNC void func_uvcont_rom_00401658\(/ { armed = 1; next }
            armed && /^[[:space:]]*after_1:[[:space:]]*$/ { print fix; armed = 0 }
        ' "$f" > "$f.tmp" && mv "$f.tmp" "$f"
    fi
done
require "$(count_in_funcs 'reinit status |= PFS_INITIALIZED')" 1 \
    "rumble re-init keeps the Controller Pak OSPfs" "func_uvcont_rom_00401658: label after_1 (after jal 0x8000EA94)"

# Rule (I) diagnostic: hand the port-0 record and OSPfs addresses to BAR_DBG_PAK's state logger.
rumble_dbg='    { extern void bar_rumble_dbg_addrs(int32_t, int32_t); /* BAR DIAG: rumble state addresses (rule I) */\n      bar_rumble_dbg_addrs(ADD32(S32(RELOC_HI16(251, 0X18A0) << 16), (int16_t)RELOC_LO16(251, 0X18A0)), ADD32(S32(RELOC_HI16(251, 0X1918) << 16), (int16_t)RELOC_LO16(251, 0X1918))); }'
for f in "$RF"/*.c; do
    if grep -q 'BAR FIX: rumble probe also runs' "$f" && ! grep -q 'BAR DIAG: rumble state addresses' "$f"; then
        awk -v fix="$rumble_dbg" '{ if ($0 ~ /BAR FIX: rumble probe also runs/) print fix; print }' "$f" > "$f.tmp" && mv "$f.tmp" "$f"
    fi
done
require "$(count_in_funcs 'bar_rumble_dbg_addrs(ADD32')" 1 \
    "rumble state diagnostic addresses" "line before 'BAR FIX: rumble probe also runs'"
require "$(count_in_funcs 'status |= PFS_INITIALIZED')" 2 \
    "rumble probe restores the Controller Pak OSPfs status (live, not inside a comment)" "rule I fix block"

# (J) Wicked Woods' haunted door: stop the slam looping forever.
#
# An ORIGINAL-HARDWARE glitch, annotated as such in the decomp itself
# (lib/bar-decomp/include/snd.h:193 -- `SLAMDOOR, // Haunted door slamming loop (infamous glitch)`).
# Crashing through the door latches a looping sound that never stops. Measured from a capture
# (BAR_AUDIO_CAPTURE): a ~31.19 ms fragment repeating at 32.06 Hz, with harmonics at 62.40 / 93.63 /
# 124.83 / 156.10 / 187.19 ms, latching at one instant and still going 290 s later. Deliberately
# diverging from the N64 here, at Daniel's request: play once, then stop.
#
# track2 (Wicked Woods) binds the voice in its entrypoint:
#
#     0x847003F4: addiu $a1, $zero, 0xBE     # SfxId 190 = SLAMDOOR
#     0x847003F8: addiu $a2, $zero, 0x1B58   # priority 7000
#     0x84700400: addiu $a3, $zero, 0x8      # <-- "type", fed to emitter->unk50(slot, 5, TYPE, ...)
#
# **8 is unique to this sound.** The generic play path passes 0x30, snd's own default is 0x18, and
# DRAGONFIRE -- the other Wicked Woods ambience, which behaves -- is bound 0x160 bytes later with
# exactly the same shape and type 0x18 (0x84700570). The one sound with an odd type is the one that
# never stops, so this matches it to its neighbour.
#
# Anchored on the instruction address; the immediate appears twice because the delay slot is emitted
# on both paths of the jalr, and both are rewritten.
for f in "$RF"/*.c; do
    awk '
        /\/\/ 0x84700400:/ { armed=1; print; next }
        armed && /ctx->r7 = ADD32\(0, 0X8\);/ {
            sub(/ADD32\(0, 0X8\);/, "ADD32(0, 0X18); /* BAR: SLAMDOOR one-shot, was type 8 */")
            armed=0; print; next
        }
        { armed=0; print }
    ' "$f" > "$f.tmp"
    if ! cmp -s "$f" "$f.tmp"; then mv "$f.tmp" "$f"; else rm -f "$f.tmp"; fi
done
require "$(count_in_funcs 'BAR: SLAMDOOR one-shot')" 2 \
    "Wicked Woods haunted-door slam plays once (type 8 -> 0x18)" "// 0x84700400: followed by ctx->r7 = ADD32(0, 0X8);"

# (K) Leaving a race freezes or crashes: the audio task that outlives its memory.
#
# uvSetGameState unloads the audio modules and then means to wait 0.2 s before it reuses their memory,
# but its test is the wrong way round (0x8000097C: c.lt.d $f20,$f0 with $f20 = start + 0.2 and $f0 = now,
# leaving the loop when it is false), so it never waits. The console's slow cartridge loads hid that;
# with this port's instant ones the scheduler completed an OSScTask that was already cleared. Wait for
# the task itself (src/main/bar_state_change.cpp has the whole story), right after the call to
# _uvScInitClientList at 0x80000948, where the audio thread is gone and nothing has been reused yet.
statewait_hook='    { /* BAR FIX: let the last audio task finish before its memory is reused (rule K) */\n        extern void bar_wait_audio_task(uint8_t*);\n        bar_wait_audio_task(rdram);\n    }'
for f in "$RF"/*.c; do
    if grep -q 'RECOMP_FUNC void uvSetGameState(' "$f" && ! grep -q 'bar_wait_audio_task' "$f"; then
        awk -v fix="$statewait_hook" '
            { print }
            /RECOMP_FUNC void uvSetGameState\(/ { infn = 1; next }
            /^;?}/ { infn = 0; armed = 0 }
            infn && /^[[:space:]]*_uvScInitClientList\(rdram, ctx\);[[:space:]]*$/ { armed = 1; next }
            armed && /^[[:space:]]*after_[0-9]+:[[:space:]]*$/ { print fix; armed = 0 }
        ' "$f" > "$f.tmp" && mv "$f.tmp" "$f"
    fi
done
require "$(count_in_funcs 'bar_wait_audio_task')" 2 \
    "state change waits for the last audio task (uvSetGameState)" "RECOMP_FUNC void uvSetGameState( ... _uvScInitClientList(rdram, ctx);"
require "$(count_in_funcs '^        bar_wait_audio_task(rdram);$')" 1 \
    "state change wait is live (not collapsed into its comment)" "bar_wait_audio_task(rdram);"

# (L) The Switch build's controls: src/main/bar_controller.cpp explains them; its hooks do nothing on
# other platforms. All in the selection (menus), plyr (driving) and uvblit (pictures) modules:
#   * tables   top of __entrypoint_func_selection_400000: button masks and names of the module
#   * loaded   before each return of func_selection_00416FF4 (settings read from the Controller Pak)
#   * step     func_selection_00410614 (pattern chooser) at L_83C106EC, where both the step right and
#              the step left have been taken: $v0 is the direction, $v1 + 0x7050 the pattern, $a1 its copy
#   * chosen   before each return of the same function
#   * label    top of the sixteen functions that each draw one button's line and action name
#   * pedals   func_plyr_00401484 after 0x83101864: lw $t8, -0x32C0($t8), the pattern compared with 2
#   * picture  uvParseBlit after its call to _uvParseUVBT, $v0 the ParsedUVBT
# One awk pass; a hook is not added twice because every one carries the "BAR PAD:" mark, which is
# looked for per file first.
pad_labels='func_selection_00411204 0x20
func_selection_00411250 0x800
func_selection_0041129C 0x200
func_selection_004112D8 0x400
func_selection_00411324 0x100
func_selection_00411370 0x2000
func_selection_004113BC 0x2
func_selection_00411408 0x10
func_selection_00411454 0x8
func_selection_004114A0 0x1
func_selection_004114DC 0x4
func_selection_00411528 0x8000
func_selection_00411574 0x4000
func_selection_004111B8 0x1000
func_selection_004115C0 0x10000
func_selection_0041162C 0x20000'
pad_functions="__entrypoint_func_selection_400000
func_selection_00416FF4
func_selection_00410614
func_plyr_00401484
uvParseBlit
$(printf '%s\n' "$pad_labels" | cut -d' ' -f1)"
pad_pattern="$(printf '%s\n' "$pad_functions" | sed 's/.*/RECOMP_FUNC void &(/')"
for f in $(grep -lF -- "$pad_pattern" "$RF"/*.c); do
    if ! grep -q 'BAR PAD:' "$f"; then
        awk -v labels="$pad_labels" '
            function hook(what, decl, code) {
                print "    { /* BAR PAD: " what " (src/main/bar_controller.cpp) */"
                print "        extern " decl ";"
                print "        " code
                print "    }"
            }
            BEGIN {
                n = split(labels, rows, "\n")
                for (i = 1; i <= n; i++) { split(rows[i], c, " "); label[c[1]] = c[2] }
            }
            /^RECOMP_FUNC void / { fn = $3; sub(/\(.*/, "", fn); parsed = 0 }
            /^    return;/ && fn == "func_selection_00416FF4" {
                hook("loaded", "void bar_controls_loaded(uint8_t*, int)", "bar_controls_loaded(rdram, (int)ctx->r2);")
            }
            /^    return;/ && fn == "func_selection_00410614" {
                hook("chosen", "void bar_pattern_chosen(uint8_t*, recomp_context*)", "bar_pattern_chosen(rdram, ctx);")
            }
            { print }
            /^    int c1cs = 0;/ && fn == "__entrypoint_func_selection_400000" {
                hook("tables", "void bar_controls_tables(uint8_t*)", "bar_controls_tables(rdram);")
            }
            /^    int c1cs = 0;/ && (fn in label) {
                hook("label", "int bar_pad_label(uint8_t*, recomp_context*, unsigned)", "if (bar_pad_label(rdram, ctx, " label[fn] ")) return;")
            }
            /^L_83C106EC:/ && fn == "func_selection_00410614" {
                hook("step", "int bar_pattern_step(uint8_t*, int, int)", "ctx->r5 = (int32_t)bar_pattern_step(rdram, (int)ctx->r5, (int)ctx->r2);")
            }
            /^    ctx->r24 = MEM_W\(ctx->r24, -0X32C0\);/ && fn == "func_plyr_00401484" {
                hook("pedals", "int bar_pedal_pattern(int, int)", "ctx->r24 = (int32_t)bar_pedal_pattern((int)ctx->r24, (int)ctx->r4);")
            }
            /^    _uvParseUVBT\(rdram, ctx\);/ && fn == "uvParseBlit" { parsed = 1 }
            parsed && /^    after_[0-9]+:/ {
                hook("picture", "void bar_picture_loaded(uint8_t*, unsigned)", "bar_picture_loaded(rdram, (unsigned)ctx->r2);")
                parsed = 0
            }
        ' "$f" > "$f.tmp" && mv "$f.tmp" "$f"
    fi
done
# A tree patched before the hook took the context (0.5.5).
for f in $(grep -lF -- 'bar_pattern_chosen(rdram);' "$RF"/*.c); do
    sed -i -e 's/void bar_pattern_chosen(uint8_t\*);/void bar_pattern_chosen(uint8_t*, recomp_context*);/' \
           -e 's/bar_pattern_chosen(rdram);/bar_pattern_chosen(rdram, ctx);/' "$f"
done
# A tree patched before the hook took the port (0.5.8).
for f in $(grep -lF -- 'bar_pedal_pattern((int)ctx->r24);' "$RF"/*.c); do
    sed -i -e 's/int bar_pedal_pattern(int);/int bar_pedal_pattern(int, int);/' \
           -e 's/bar_pedal_pattern((int)ctx->r24);/bar_pedal_pattern((int)ctx->r24, (int)ctx->r4);/' "$f"
done
pad_check() { require "$(count_in_funcs "$1")" "$2" "Switch controls: $3" "$4"; }
pad_check '^        bar_controls_tables(rdram);$' 1 "menu tables" "__entrypoint_func_selection_400000"
pad_check '^        bar_controls_loaded(rdram, (int)ctx->r2);$' 1 "settings loaded" "func_selection_00416FF4 ... return;"
pad_check '^        ctx->r5 = (int32_t)bar_pattern_step(' 1 "pattern step" "func_selection_00410614 ... L_83C106EC:"
pad_check '^        bar_pattern_chosen(rdram, ctx);$' 1 "pattern chosen" "func_selection_00410614 ... return;"
pad_check '^        if (bar_pad_label(rdram, ctx, 0x[0-9]*)) return;$' 16 "button labels" "func_selection_004111B8 .. 0041162C"
pad_check '^        ctx->r24 = (int32_t)bar_pedal_pattern(' 1 "stick is not the pedals" "0x83101864: lw \$t8, -0x32C0(\$t8)"
pad_check '^        bar_picture_loaded(rdram, (unsigned)ctx->r2);$' 1 "controller picture" "uvParseBlit ... _uvParseUVBT(rdram, ctx);"

# (M) The Switch build's own rows and pages in the game's menus: src/main/bar_menus.cpp explains them; its hooks do
# nothing on other platforms. Almost all of it is data in the two modules, put there when they have been loaded. Only the
# options page of the menus knows its rows by number. In the selection (menus) and pause modules:
#   * loaded  top of each module's entry point
#   * open    top and return of func_selection_004078D4, which shows Cheats by its row number
#   * draw    top and return of the value drawing, func_selection_0040705C
#   * flags   the same, where Map's flag has been set (L_83C072A8)
#   * value   the same, at the end of the loop over the values (L_83C074FC): the index is $s3, y is $s2 and the row
#             height is on the stack
menus_functions="__entrypoint_func_selection_400000
__entrypoint_func_pause_400000
func_selection_004078D4
func_selection_0040705C"
menus_pattern="$(printf '%s\n' "$menus_functions" | sed 's/.*/RECOMP_FUNC void &(/')"
for f in $(grep -lF -- "$menus_pattern" "$RF"/*.c); do
    if ! grep -q 'BAR MENUS:' "$f"; then
        awk '
            function hook(what, decl, code) {
                print "    { /* BAR MENUS: " what " (src/main/bar_menus.cpp) */"
                print "        extern " decl ";"
                print "        " code
                print "    }"
            }
            /^RECOMP_FUNC void / { fn = $3; sub(/\(.*/, "", fn) }
            /^    return;/ && fn == "func_selection_004078D4" {
                hook("open", "void bar_menus_open(uint8_t*, int)", "bar_menus_open(rdram, 1);")
            }
            /^    return;/ && fn == "func_selection_0040705C" {
                hook("draw", "void bar_menus_draw(uint8_t*, recomp_context*, int)", "bar_menus_draw(rdram, ctx, 1);")
            }
            { print }
            /^    int c1cs = 0;/ && fn == "__entrypoint_func_selection_400000" {
                hook("loaded", "void bar_menus_menu_loaded(uint8_t*)", "bar_menus_menu_loaded(rdram);")
            }
            /^    int c1cs = 0;/ && fn == "__entrypoint_func_pause_400000" {
                hook("loaded", "void bar_menus_pause_loaded(uint8_t*)", "bar_menus_pause_loaded(rdram);")
            }
            /^    int c1cs = 0;/ && fn == "func_selection_004078D4" {
                hook("open", "void bar_menus_open(uint8_t*, int)", "bar_menus_open(rdram, 0);")
            }
            /^    int c1cs = 0;/ && fn == "func_selection_0040705C" {
                hook("draw", "void bar_menus_draw(uint8_t*, recomp_context*, int)", "bar_menus_draw(rdram, ctx, 0);")
            }
            /^L_83C072A8:/ && fn == "func_selection_0040705C" {
                hook("flags", "void bar_menus_flags(uint8_t*)", "bar_menus_flags(rdram);")
            }
            /^L_83C074FC:/ && fn == "func_selection_0040705C" {
                hook("value", "int bar_menus_value(uint8_t*, int, int, int)", "ctx->r18 = (int32_t)bar_menus_value(rdram, (int)ctx->r19, (int)ctx->r18, MEM_H(0X82, ctx->r29));")
            }
        ' "$f" > "$f.tmp" && mv "$f.tmp" "$f"
    fi
done
menus_check() { require "$(count_in_funcs "$1")" "$2" "the port in the menus: $3" "$4"; }
menus_check '^        bar_menus_\(menu\|pause\)_loaded(rdram);$' 2 "modules loaded" "__entrypoint_func_selection_400000, __entrypoint_func_pause_400000"
menus_check '^        bar_menus_open(rdram, [01]);$' 2 "options page opened" "func_selection_004078D4"
menus_check '^        bar_menus_draw(rdram, ctx, [01]);$' 2 "value drawing" "func_selection_0040705C"
menus_check '^        bar_menus_flags(rdram);$' 1 "Map's flag" "L_83C072A8"
menus_check '^        ctx->r18 = (int32_t)bar_menus_value(' 1 "values" "L_83C074FC"

# (O) Two more buttons in the Switch build's Custom list, R3 and "L / R": src/main/bar_controller.cpp
# (custom_*) explains them; the hooks do nothing on other platforms. In the selection module:
#   * find    top of func_selection_0040F430 (mask -> index in the list's table of buttons)
#   * press   top of func_selection_0040F704 (a row takes the button pressed)
#   * reset   top of func_selection_0040F4BC (the default map)
#   * accept  before the return of func_selection_0040F294 (indices -> masks)
#   * draw    top and return of func_selection_0040FDB4 (the list on screen)
custom_functions="func_selection_0040F430
func_selection_0040F704
func_selection_0040F4BC
func_selection_0040F294
func_selection_0040FDB4"
custom_pattern="$(printf '%s\n' "$custom_functions" | sed 's/.*/RECOMP_FUNC void &(/')"
for f in $(grep -lF -- "$custom_pattern" "$RF"/*.c); do
    if ! grep -q 'BAR CUSTOM:' "$f"; then
        awk '
            function hook(what, decl, code) {
                print "    { /* BAR CUSTOM: " what " (src/main/bar_controller.cpp) */"
                print "        extern " decl ";"
                print "        " code
                print "    }"
            }
            /^RECOMP_FUNC void / { fn = $3; sub(/\(.*/, "", fn) }
            /^    return;/ && fn == "func_selection_0040F294" {
                hook("accept", "void bar_custom_accepted(uint8_t*)", "bar_custom_accepted(rdram);")
            }
            /^    return;/ && fn == "func_selection_0040FDB4" {
                hook("draw", "void bar_custom_draw(uint8_t*, int)", "bar_custom_draw(rdram, 1);")
            }
            { print }
            /^    int c1cs = 0;/ && fn == "func_selection_0040F430" {
                hook("find", "int bar_custom_find(uint8_t*, recomp_context*)", "if (bar_custom_find(rdram, ctx)) return;")
            }
            /^    int c1cs = 0;/ && fn == "func_selection_0040F704" {
                hook("press", "int bar_custom_press(uint8_t*, recomp_context*)", "if (bar_custom_press(rdram, ctx)) return;")
            }
            /^    int c1cs = 0;/ && fn == "func_selection_0040F4BC" {
                hook("reset", "int bar_custom_reset(uint8_t*, int)", "if (bar_custom_reset(rdram, (int)ctx->r4)) return;")
            }
            /^    int c1cs = 0;/ && fn == "func_selection_0040FDB4" {
                hook("draw", "void bar_custom_draw(uint8_t*, int)", "bar_custom_draw(rdram, 0);")
            }
        ' "$f" > "$f.tmp" && mv "$f.tmp" "$f"
    fi
done
custom_check() { require "$(count_in_funcs "$1")" "$2" "Custom list: $3" "$4"; }
custom_check '^        if (bar_custom_find(rdram, ctx)) return;$' 1 "mask to index" "func_selection_0040F430"
custom_check '^        if (bar_custom_press(rdram, ctx)) return;$' 1 "button pressed" "func_selection_0040F704"
custom_check '^        if (bar_custom_reset(rdram, (int)ctx->r4)) return;$' 1 "reset" "func_selection_0040F4BC"
custom_check '^        bar_custom_accepted(rdram);$' 1 "accepted" "func_selection_0040F294 ... return;"
custom_check '^        bar_custom_draw(rdram, [01]);$' 2 "drawn" "func_selection_0040FDB4"

# (N) The Switch build's right stick turns the race camera: src/main/bar_camera.cpp explains it. One hook
# in func_cam_00401B2C at L_80D01C54, where the wanted yaw, pitch and distance are complete and the
# line-of-sight checks have not run; $s0 is the camera.
for f in $(grep -lF -- 'RECOMP_FUNC void func_cam_00401B2C(' "$RF"/*.c); do
    if ! grep -q 'BAR CAMERA:' "$f"; then
        awk '
            /^RECOMP_FUNC void / { infn = /func_cam_00401B2C\(/ }
            { print }
            infn && /^L_80D01C54:/ {
                print "    { /* BAR CAMERA: right stick (src/main/bar_camera.cpp) */"
                print "        extern void bar_camera_turn(uint8_t*, unsigned);"
                print "        bar_camera_turn(rdram, (unsigned)ctx->r16);"
                print "    }"
            }
        ' "$f" > "$f.tmp" && mv "$f.tmp" "$f"
    fi
done
require "$(count_in_funcs '^        bar_camera_turn(rdram, (unsigned)ctx->r16);$')" 1 \
    "right stick turns the race camera" "func_cam_00401B2C ... L_80D01C54:"

# (P) Landing on the wheels shakes the controller: src/main/bar_rumble.cpp (bar_landing_rumble) explains
# the game's missing sign. One hook in func_motion_00408FD4 at 0x825093F0, where $a1 has just got the
# strength and $a0 is the port.
for f in $(grep -lF -- 'RECOMP_FUNC void func_motion_00408FD4(' "$RF"/*.c); do
    if ! grep -q 'BAR LANDING:' "$f"; then
        awk '
            /^RECOMP_FUNC void / { infn = /func_motion_00408FD4\(/; at = 0 }
            { print }
            infn && at && /^    ctx->r5 = \(int32_t\)ctx->f4\.u32l;/ {
                print "    { /* BAR LANDING: strength (src/main/bar_rumble.cpp) */"
                print "        extern int bar_landing_rumble(int, int);"
                print "        ctx->r5 = (int32_t)bar_landing_rumble((int)ctx->r4, (int)ctx->r5);"
                print "    }"
            }
            { at = /^    \/\/ 0x825093F0: / }
        ' "$f" > "$f.tmp" && mv "$f.tmp" "$f"
    fi
done
require "$(count_in_funcs '^        ctx->r5 = (int32_t)bar_landing_rumble((int)ctx->r4, (int)ctx->r5);$')" 1 \
    "landing on the wheels vibrates" "func_motion_00408FD4 ... 0x825093F0: mfc1 \$a1, \$f4"

# (Q) The page after the transmission asks for Rumble Paks: the Switch build shows it without its title and without that
# sentence (src/main/bar_controller.cpp, bar_page_title and kPakLines). The pages of src/main/bar_menus.cpp have titles of
# their own there (bar_menus_title). One hook, top of func_selection_00413FC4.
for f in $(grep -lF -- 'RECOMP_FUNC void func_selection_00413FC4(' "$RF"/*.c); do
    if ! grep -q 'BAR PAGE:' "$f"; then
        awk '
            /^RECOMP_FUNC void / { infn = /func_selection_00413FC4\(/ }
            { print }
            infn && /^    int c1cs = 0;/ {
                print "    { /* BAR PAGE: title (src/main/bar_controller.cpp) */"
                print "        extern int bar_page_title(uint8_t*);"
                print "        extern int bar_menus_title(uint8_t*, recomp_context*);"
                print "        if (bar_page_title(rdram) || bar_menus_title(rdram, ctx)) return;"
                print "    }"
            }
        ' "$f" > "$f.tmp" && mv "$f.tmp" "$f"
    fi
done
require "$(count_in_funcs '^        if (bar_page_title(rdram) || bar_menus_title(rdram, ctx)) return;$')" 1 \
    "no title on the Rumble Pak page" "func_selection_00413FC4 ... int c1cs = 0;"

# (R) The cars keep their full model farther away: src/main/bar_frustum.cpp (bar_object_detail). One hook in
# func_uvdobj_rom_00401240 at 0x85C01474, where $v0 is the level of detail the model gave; $s1 is the model, $f26 the
# squared distance.
for f in $(grep -lF -- 'RECOMP_FUNC void func_uvdobj_rom_00401240(' "$RF"/*.c); do
    if ! grep -q 'BAR DETAIL:' "$f"; then
        awk '
            /^RECOMP_FUNC void / { infn = /func_uvdobj_rom_00401240\(/ }
            infn && /^    \/\/ 0x85C01474: / {
                print "    { /* BAR DETAIL: level of detail (src/main/bar_frustum.cpp) */"
                print "        extern int bar_object_detail(uint8_t*, unsigned, unsigned, int);"
                print "        ctx->r2 = bar_object_detail(rdram, (unsigned)ctx->r17, (unsigned)ctx->f26.u32l, (int)ctx->r2);"
                print "    }"
            }
            { print }
        ' "$f" > "$f.tmp" && mv "$f.tmp" "$f"
    fi
done
require "$(count_in_funcs '^        ctx->r2 = bar_object_detail(rdram, (unsigned)ctx->r17, (unsigned)ctx->f26.u32l, (int)ctx->r2);$')" 1 \
    "level of detail of the cars" "func_uvdobj_rom_00401240 ... 0x85C01474: addiu \$at, \$zero, 0xFF"

# (X) The scenery keeps its full models farther away, the legs of the signs with them: src/main/bar_frustum.cpp
# (bar_scenery_detail). One hook in func_uvterra_rom_004076A8 at 0x87E07934, where $v0 is the level of detail the model gave;
# $s1 is the model, $f2 the squared distance.
for f in $(grep -lF -- 'RECOMP_FUNC void func_uvterra_rom_004076A8(' "$RF"/*.c); do
    if ! grep -q 'BAR SCENERY:' "$f"; then
        awk '
            /^RECOMP_FUNC void / { infn = /func_uvterra_rom_004076A8\(/ }
            infn && /^    \/\/ 0x87E07934: / {
                print "    { /* BAR SCENERY: level of detail (src/main/bar_frustum.cpp) */"
                print "        extern int bar_scenery_detail(uint8_t*, unsigned, unsigned, int);"
                print "        ctx->r2 = bar_scenery_detail(rdram, (unsigned)ctx->r17, (unsigned)ctx->f2.u32l, (int)ctx->r2);"
                print "    }"
            }
            { print }
        ' "$f" > "$f.tmp" && mv "$f.tmp" "$f"
    fi
done
require "$(count_in_funcs '^        ctx->r2 = bar_scenery_detail(rdram, (unsigned)ctx->r17, (unsigned)ctx->f2.u32l, (int)ctx->r2);$')" 1 \
    "level of detail of the scenery" "func_uvterra_rom_004076A8 ... 0x87E07934: addiu \$at, \$zero, 0xFF"

# (S) Setup Controller for players 3 and 4: src/main/bar_controller.cpp ("Players 3 and 4") explains it; off the Switch
# build the hooks change nothing and the tables are the game's own. In the selection module, and two outside it:
#   * tables   the Custom list's indices (+0x21C70, func_selection_0040FDB4, 004103CC, 0040F294, 0040F4BC, 0040F64C,
#              0040F704, 00416FF4) and what the stick and A did in the last frame (+0x21854, +0x2185C, func_selection_0040F9EC) are
#              for two players: their addresses come from bar_port_tables. func_selection_00419084 names +0x21C70 too,
#              as the end of the table before it: that stays
#   * next     func_selection_0040705C at 0x83C0759C, the other player: $v0 the one shown, $v1 the direction
#   * digit    the same function at L_83C075E8 and L_83C07650, $v0 the string with the player's number
#   * saved    func_selection_00410614 at 0x83C106EC (after rule L's step), $a1 goes to the pak's s8[2] at [$a0]
#   * name     top of func_selection_0041088C, which reads the pak's map for a button's action
#   * opened   before the return of func_selection_004103CC (the Custom list opens)
#   * undo     top of func_selection_0040F64C
#   * accept   top of func_selection_0040F294, which writes the pak's u32[2][9]
#   * texture  before the return of func_uvtextureld_rom_004002E8, $v0 the ParsedUVTX
#   * title    func_selection_00413FC4 at L_83C14648, where the "2" of the title is drawn
#   * sound    top of func_snd_00400EA0: the Custom list's page calls it with 1 - port, an index of a table
for f in $(grep -lF -- '0X21C70)
0X21854)
0X2185C)' "$RF"/*.c); do
    if ! grep -q 'BAR PORTS: tables' "$f"; then
        awk '
            /^RECOMP_FUNC void / { fn = $3; sub(/\(.*/, "", fn); moved = fn ~ /^func_selection_(0040F294|0040F4BC|0040F64C|0040F704|0040F9EC|0040FDB4|004103CC|00416FF4)$/ }
            moved {
                gsub(/RELOC_HI16\(167, 0X21C70\)/, "HI16(bar_port_tables[0])")
                gsub(/RELOC_LO16\(167, 0X21C70\)/, "LO16(bar_port_tables[0])")
                gsub(/RELOC_HI16\(167, 0X21854\)/, "HI16(bar_port_tables[1])")
                gsub(/RELOC_LO16\(167, 0X21854\)/, "LO16(bar_port_tables[1])")
                gsub(/RELOC_HI16\(167, 0X2185C\)/, "HI16(bar_port_tables[2])")
                gsub(/RELOC_LO16\(167, 0X2185C\)/, "LO16(bar_port_tables[2])")
            }
            moved && /^    int c1cs = 0;/ { print "    extern int32_t bar_port_tables[3];  /* BAR PORTS: tables (src/main/bar_controller.cpp) */" }
            { print }
        ' "$f" > "$f.tmp" && mv "$f.tmp" "$f"
    fi
done
port_functions="func_selection_0040705C
func_selection_00410614
func_selection_0041088C
func_selection_004103CC
func_selection_0040F64C
func_selection_0040F294
func_uvtextureld_rom_004002E8
func_selection_00413FC4
func_snd_00400EA0"
port_pattern="$(printf '%s\n' "$port_functions" | sed 's/.*/RECOMP_FUNC void &(/')"
for f in $(grep -lF -- "$port_pattern" "$RF"/*.c); do
    if ! grep -q 'BAR PORTS: [^t]\|BAR PORTS: t[ei]' "$f"; then
        awk '
            function hook(what, decl, code) {
                print "    { /* BAR PORTS: " what " (src/main/bar_controller.cpp) */"
                if (decl != "") print "        extern " decl ";"
                print "        " code
                print "    }"
            }
            /^RECOMP_FUNC void / { fn = $3; sub(/\(.*/, "", fn) }
            /^    \/\/ 0x83C0759C: / && fn == "func_selection_0040705C" {
                hook("next", "int bar_next_port(uint8_t*, int, int, int)", "ctx->r24 = (int32_t)bar_next_port(rdram, (int)ctx->r2, (int)ctx->r3, (int)ctx->r24);")
            }
            /^    \/\/ 0x83C106EC: / && fn == "func_selection_00410614" {
                hook("saved", "void bar_pattern_saved(uint8_t*, recomp_context*)", "bar_pattern_saved(rdram, ctx);")
            }
            /^    return;/ && fn == "func_selection_004103CC" {
                hook("opened", "void bar_custom_opened(uint8_t*)", "bar_custom_opened(rdram);")
            }
            /^    return;/ && fn == "func_uvtextureld_rom_004002E8" {
                hook("texture", "void bar_texture_loaded(uint8_t*, uint32_t)", "bar_texture_loaded(rdram, (uint32_t)ctx->r2);")
            }
            { print }
            /^L_83C(075E8|07650):/ && fn == "func_selection_0040705C" {
                hook("digit", "uint32_t bar_port_digit(uint8_t*, uint32_t)", "ctx->r2 = (int32_t)bar_port_digit(rdram, (uint32_t)ctx->r2);")
            }
            /^L_83C14648:/ && fn == "func_selection_00413FC4" {
                hook("title", "void bar_title_digit(uint8_t*)", "bar_title_digit(rdram);")
            }
            /^    int c1cs = 0;/ && fn == "func_selection_0040F64C" {
                hook("undo", "int bar_custom_undo(uint8_t*, int)", "if (bar_custom_undo(rdram, (int)ctx->r4)) return;")
            }
            /^    int c1cs = 0;/ && fn == "func_selection_0040F294" {
                hook("accept", "int bar_custom_accept(uint8_t*)", "if (bar_custom_accept(rdram)) return;")
            }
            /^    int c1cs = 0;/ && fn == "func_selection_0041088C" {
                hook("name", "int bar_action_name(uint8_t*, recomp_context*)", "if (bar_action_name(rdram, ctx)) return;")
            }
            /^    int c1cs = 0;/ && fn == "func_snd_00400EA0" {
                hook("sound", "", "if ((int32_t)ctx->r4 < 0) ctx->r4 = 0;")
            }
        ' "$f" > "$f.tmp" && mv "$f.tmp" "$f"
    fi
done
port_check() { require "$(count_in_funcs "$1")" "$2" "players 3 and 4: $3" "$4"; }
port_check '16(bar_port_tables\[0\])' 16 "the Custom list's indices" "RELOC_HI16(167, 0X21C70)"
port_check '16(bar_port_tables\[[12]\])' 8 "the last frame's stick and A" "RELOC_HI16(167, 0X21854), 0X2185C"
port_check '^        ctx->r24 = (int32_t)bar_next_port(' 1 "the next player" "func_selection_0040705C ... 0x83C0759C"
port_check '^        ctx->r2 = (int32_t)bar_port_digit(' 2 "the player's number" "func_selection_0040705C ... L_83C075E8, L_83C07650"
port_check '^        bar_pattern_saved(rdram, ctx);$' 1 "the pak's patterns" "func_selection_00410614 ... 0x83C106EC"
port_check '^        if (bar_action_name(rdram, ctx)) return;$' 1 "the names of the actions" "func_selection_0041088C"
port_check '^        bar_custom_opened(rdram);$' 1 "the Custom list opens" "func_selection_004103CC ... return;"
port_check '^        if (bar_custom_undo(rdram, (int)ctx->r4)) return;$' 1 "the Custom list undone" "func_selection_0040F64C"
port_check '^        if (bar_custom_accept(rdram)) return;$' 1 "the Custom list accepted" "func_selection_0040F294"
port_check '^        bar_texture_loaded(rdram, (uint32_t)ctx->r2);$' 1 "the title's digit is loaded" "func_uvtextureld_rom_004002E8 ... return;"
port_check '^        bar_title_digit(rdram);$' 1 "the title's digit is drawn" "func_selection_00413FC4 ... L_83C14648:"
port_check '^        if ((int32_t)ctx->r4 < 0) ctx->r4 = 0;$' 1 "a negative sound index" "func_snd_00400EA0"

# (T) The sun's glare: src/main/bar_frustum.cpp (bar_glare_visibility, bar_glare_position). The game looks for the sun in
# the depth buffer in RDRAM, which the Switch build's renderer does not write. One hook at the top of func_glare_00400BA4,
# which counts the pixels, one at the end of func_glare_00400518, which finds the sun's place.
for f in $(grep -lE -- 'RECOMP_FUNC void func_glare_(00400BA4|00400518)\(' "$RF"/*.c); do
    if ! grep -q 'BAR GLARE:' "$f"; then
        awk '
            /^RECOMP_FUNC void / { seen = /func_glare_00400BA4\(/; place = /func_glare_00400518\(/ }
            { print }
            seen && /^    int c1cs = 0;/ {
                print "    { /* BAR GLARE: seen (src/main/bar_frustum.cpp) */"
                print "        extern int bar_glare_visibility(uint8_t*);"
                print "        if (bar_glare_visibility(rdram)) return;"
                print "    }"
            }
            place && /^    \/\/ 0x81C006A8: / {
                print "    { /* BAR GLARE: place (src/main/bar_frustum.cpp) */"
                print "        extern void bar_glare_position(uint8_t*);"
                print "        bar_glare_position(rdram);"
                print "    }"
            }
        ' "$f" > "$f.tmp" && mv "$f.tmp" "$f"
    fi
done
require "$(count_in_funcs '^        if (bar_glare_visibility(rdram)) return;$')" 1 \
    "the sun behind something" "func_glare_00400BA4 ... int c1cs = 0;"
require "$(count_in_funcs '^        bar_glare_position(rdram);$')" 1 \
    "the sun's place on a full screen" "func_glare_00400518 ... 0x81C006A8: jr \$ra"

# (U) The championship's page after "Game data has been saved." asks for Rumble Paks too: the Switch build shows only its
# "Press Start" (src/main/bar_controller.cpp, bar_rumble_page). One hook, top of func_pause_0040423C, which draws it.
for f in $(grep -lF -- 'RECOMP_FUNC void func_pause_0040423C(' "$RF"/*.c); do
    if ! grep -q 'BAR PAKS:' "$f"; then
        awk '
            /^RECOMP_FUNC void / { infn = /func_pause_0040423C\(/ }
            { print }
            infn && /^    int c1cs = 0;/ {
                print "    { /* BAR PAKS: text (src/main/bar_controller.cpp) */"
                print "        extern void bar_rumble_page(uint8_t*);"
                print "        bar_rumble_page(rdram);"
                print "    }"
            }
        ' "$f" > "$f.tmp" && mv "$f.tmp" "$f"
    fi
done
require "$(count_in_funcs '^        bar_rumble_page(rdram);$')" 1 \
    "no Rumble Pak text after saving" "func_pause_0040423C ... int c1cs = 0;"

# (W) Portuguese (src/main/bar_portuguese.cpp): the strings that the game measures and prints pass through a dictionary, and
# the fonts it loads get the letters with accents.
#   * text     top of _uvFontStrWidth ($a0 the font, $a1 the string) and uvFontPrintStr ($a2 the string; the font is the
#              module's current one, module data 0x9EC). The second goes through src/main/bar_text.cpp, which also makes a
#              text that is too wide narrower, and before its return puts the module's scale back
#   * size     top of uvFontMsgGenDlist ($a1 a printed text): the module's sprite scales only with an attribute that the
#              game never sets
#   * letters  before the return of func_uvfontld_rom_00400050, $v0 the font
font_functions="_uvFontStrWidth
uvFontPrintStr
uvFontMsgGenDlist
func_uvfontld_rom_00400050"
font_pattern="$(printf '%s\n' "$font_functions" | sed 's/.*/RECOMP_FUNC void &(/')"
for f in $(grep -lF -- "$font_pattern" "$RF"/*.c); do
    if ! grep -q 'BAR WORDS:' "$f"; then
        awk '
            /^RECOMP_FUNC void / { fn = $3; sub(/\(.*/, "", fn) }
            /^    return;/ && fn == "func_uvfontld_rom_00400050" {
                print "    { /* BAR WORDS: letters (src/main/bar_portuguese.cpp) */"
                print "        extern void bar_font_loaded(uint8_t*, recomp_context*);"
                print "        bar_font_loaded(rdram, ctx);"
                print "    }"
            }
            /^    return;/ && fn == "uvFontPrintStr" {
                print "    { extern void bar_font_printed(uint8_t*); bar_font_printed(rdram); }  // BAR WORDS: src/main/bar_text.cpp"
            }
            { print }
            /^    int c1cs = 0;/ && fn == "uvFontMsgGenDlist" {
                print "    { extern void bar_font_sprite(uint8_t*, uint32_t); bar_font_sprite(rdram, (uint32_t)ctx->r5); }  // BAR WORDS: src/main/bar_text.cpp"
            }
            /^    int c1cs = 0;/ && (fn == "_uvFontStrWidth" || fn == "uvFontPrintStr") {
                if (fn == "_uvFontStrWidth") {
                    print "    { /* BAR WORDS: text (src/main/bar_portuguese.cpp) */"
                    print "        extern uint32_t bar_font_text(uint8_t*, uint32_t, uint32_t);"
                    print "        ctx->r5 = (int32_t)bar_font_text(rdram, (uint32_t)ctx->r5, (uint32_t)ctx->r4);"
                } else {
                    print "    { /* BAR WORDS: text (src/main/bar_text.cpp) */"
                    print "        extern void bar_font_print(uint8_t*, recomp_context*);"
                    print "        bar_font_print(rdram, ctx);"
                }
                print "    }"
            }
        ' "$f" > "$f.tmp" && mv "$f.tmp" "$f"
    fi
done
require "$(count_in_funcs '^        ctx->r5 = (int32_t)bar_font_text(rdram, (uint32_t)ctx->r5, (uint32_t)ctx->r4);$')" 1 \
    "the width of a text in Portuguese" "_uvFontStrWidth ... int c1cs = 0;"
require "$(count_in_funcs '^        bar_font_print(rdram, ctx);$')" 1 \
    "a text in Portuguese" "uvFontPrintStr ... int c1cs = 0;"
require "$(count_in_funcs 'bar_font_printed(rdram); }')" 1 \
    "the text's scale put back" "uvFontPrintStr ... return;"
require "$(count_in_funcs 'bar_font_sprite(rdram, (uint32_t)ctx->r5); }')" 1 \
    "the text's scale used" "uvFontMsgGenDlist ... int c1cs = 0;"
require "$(count_in_funcs '^        bar_font_loaded(rdram, ctx);$')" 1 \
    "the letters with accents" "func_uvfontld_rom_00400050 ... return;"

# (V) Save states (src/main/bar_savestate.cpp): the top of the game's main loop, func_80000450 at L_8000079C, is where
# the game's own thread stands between two frames in every screen. Right after the label: $t0 and the saved registers
# are loaded by then, and a state put back there brings its own.
mainloop_hook='    { extern void bar_main_loop(uint8_t*, recomp_context*); bar_main_loop(rdram, ctx); }  // BAR FIX: save states (rule V)'
for f in "$RF"/*.c; do
    if grep -q 'RECOMP_FUNC void func_80000450(' "$f" && ! grep -q 'bar_main_loop' "$f"; then
        awk -v fix="$mainloop_hook" '
            { print }
            /RECOMP_FUNC void func_80000450\(/ { infn = 1; next }
            /^;?}/ { infn = 0 }
            infn && /^L_8000079C:[[:space:]]*$/ { print fix }
        ' "$f" > "$f.tmp" && mv "$f.tmp" "$f"
    fi
done
require "$(count_in_funcs 'bar_main_loop(rdram, ctx);')" 1 \
    "save states: the top of the main loop" "RECOMP_FUNC void func_80000450( ... L_8000079C:"

# ---------------------------------------------------------------------------------------------
# Declare the hand-written runtime helpers in funcs.h. N64Recomp lists them in `ignored_funcs`, so
# the generated .c files call them but never declare them; they are defined with
# `extern "C" void name(uint8_t* rdram, recomp_context* ctx)` in the C++ sources:
#   src/main/os_unimpl_stubs.cpp   - no-op stubs for ignored OS funcs BAR reaches
#   src/main/hw_stubs.cpp          - raw RCP-register libultra funcs
#   src/main/bar_preempt.cpp       - cooperative audio-thread preemption
#   lib/N64ModernRuntime/librecomp/src/math_routines.cpp - __ll_*/__ull_* helpers
# funcs.h, which every recompiled .c includes, declares none of them. MSVC only warns about the
# implicit declarations; GCC 16 (devkitA64) rejects them. The names are extracted from the
# definition sites so this rule cannot drift from them.
BAR_REPO_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BAR_STUB_DECLS=$(cat \
        "$BAR_REPO_ROOT"/src/main/*.cpp \
        "$BAR_REPO_ROOT"/lib/N64ModernRuntime/librecomp/src/*.cpp 2>/dev/null \
    | sed -n -E 's/^extern "C" void ([A-Za-z_][A-Za-z0-9_]*)\(uint8_t *\* *rdram, *recomp_context *\* *ctx\).*/\1/p; s/^BAR_OS_STUB\(([A-Za-z_][A-Za-z0-9_]*)\).*/\1/p' \
    | sort -u)
require "$(printf '%s\n' "$BAR_STUB_DECLS" | grep -c .)" 9 \
    "hand-written runtime helper names extracted" \
    "extern \"C\" void name(uint8_t* rdram, recomp_context* ctx) in src/main/*.cpp and librecomp/src/math_routines.cpp"
for name in $BAR_STUB_DECLS; do
    if ! grep -q "^void $name(uint8_t\* rdram, recomp_context\* ctx);$" "$RF/funcs.h"; then
        echo "void $name(uint8_t* rdram, recomp_context* ctx);" >> "$RF/funcs.h"
    fi
done
bar_stub_decls=0
bar_stub_total=0
for name in $BAR_STUB_DECLS; do
    bar_stub_total=$((bar_stub_total+1))
    if grep -q "^void $name(uint8_t\* rdram, recomp_context\* ctx);$" "$RF/funcs.h"; then
        bar_stub_decls=$((bar_stub_decls+1))
    fi
done
require "$bar_stub_decls" "$bar_stub_total" \
    "hand-written runtime helpers declared in funcs.h" \
    "void __osViSwapContext_recomp(uint8_t* rdram, recomp_context* ctx);"

# ---------------------------------------------------------------------------------------------
if [ "$FAILURES" -ne 0 ]; then
    echo "" >&2
    echo "fix-recompiled: $FAILURES rule(s) failed verification." >&2
    if [ "$STRICT" != "0" ]; then
        echo "                Refusing to leave a half-patched tree — the resulting build would run" >&2
        echo "                but misbehave in ways that look nothing like a missing patch." >&2
        echo "                Set FIXRECOMP_STRICT=0 to continue anyway (regeneration only)." >&2
        exit 1
    fi
    echo "                FIXRECOMP_STRICT=0 set — continuing with a half-patched tree." >&2
fi
echo "fix-recompiled: all rules verified."

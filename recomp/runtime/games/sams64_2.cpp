// Samurai Shodown 64: Warriors Rage (MAME "sams64_2"): ROM layout and the functions N64Recomp can't
// translate (listed as "ignored" in recomp/sams64_2.toml). The engine is Samurai Shodown 64's: the same
// interrupt dispatch, TLB and cache functions, word for word, at other addresses (sams_common.h; NOTES.md,
// "Warriors Rage").
#include "sams_common.h"

extern "C" {

// Region layouts from MAME's ROM_START( sams64_2 ) (mame -listxml sams64_2).
const GameInfo g_game = {
    "sams64_2", "Samurai Shodown 64: Warriors Rage", "sams64_2",
    {{"005pr01a.81", 0x0000002}, {"005pr02a.82", 0x0000000}, {"005pr03a.83", 0x0800002}, {"005pr04a.84", 0x0800000},
     {"005pr05a.85", 0x1000002}, {"005pr06a.86", 0x1000000}, {"005pr07a.87", 0x1800002}, {"005pr08a.88", 0x1800000}},
    0x4000000,
    {{"005sc01a.97", 0x0000000}, {"005sc02a.99", 0x0000001}, {"005sc05a.98", 0x1000000}, {"005sc06a.100", 0x1000001},
     {"005sc03a.101", 0x2000000}, {"005sc04a.103", 0x2000001}, {"005sc07a.102", 0x3000000}, {"005sc08a.104", 0x3000001}},
    0x4000000,
    {{"005sp01a.105", 0x0000000}, {"005sp02a.109", 0x0000001}, {"005sp03a.113", 0x0000002}, {"005sp04a.117", 0x0000003},
     {"005sp05a.106", 0x2000000}, {"005sp06a.110", 0x2000001}, {"005sp07a.114", 0x2000002}, {"005sp08a.118", 0x2000003}},
    // textures0 (MAME lists the same four chips under four sets of names; any one set will do).
    {{"005tx01a.1", 0x0000000}, {"005tx02a.2", 0x0400000}, {"005tx03a.3", 0x0800000}, {"005tx04a.4", 0x0c00000}},
    0x1800000,
    {{"005vt01a.17", 0x0000000}, {"005vt02a.18", 0x0000002}, {"005vt03a.19", 0x0000004},
     {"005vt04a.20", 0x0c00000}, {"005vt05a.21", 0x0c00002}, {"005vt06a.22", 0x0c00004}},
    {{"005sd01a.77", 0x0000000}, {"005sd02a.78", 0x0400000}, {"005sd03a.79", 0x0800000}, {"005sd04a.80", 0x0c00000}},
    false,
    0,              // stage flag: not found yet (widescreen stays off)
    nullptr, 0,     // operator settings: not mapped yet
    // The developers' SYSTEM MENU (debug DIPs, AI, demo, task display): MAME's hng64_v.cpp has the write
    // compiled out ("press in sams64_2 attract mode for a nice debug screen").
    0x802F27C8,
};

void game_irq_dispatch(uint8_t* rdram, recomp_context* ctx) { sams_irq_dispatch(rdram, ctx); }

// The view setter isn't hooked in Warriors Rage yet.
float game_view_widen(void) { return 1.0f; }

// 80100000: the exception handler (the first function of the game's code; differs from SS64's only in the
// address of the crash path).
void func_80100000(uint8_t* rdram, recomp_context* ctx) { (void)rdram; sams_exception_entered("func_80100000", ctx); }

// 80100D3C: the crash screen (a0 = exception code?, a1 = the saved registers, a2): disables interrupts and
// shows the registers forever. Here: stop with what it would have shown.
void func_80100D3C(uint8_t* rdram, recomp_context* ctx) {
    (void)rdram;
    const gpr regs = ctx->r5;
    hw_fatal("the game's crash screen (func_80100D3C): a0=%08X a2=%08X EPC?=%08X ra=%08X", (uint32_t)ctx->r4,
             (uint32_t)ctx->r6, (uint32_t)MEM_W(0x84, regs), (uint32_t)ctx->r31);
}

// 80107A30: TLB write.
void func_80107A30(uint8_t* rdram, recomp_context* ctx) { (void)rdram; sams_tlb_write(ctx); }

// 80107AB8, 80107ADC, 80107BC4: cache mode (Config; some also invalidate lines). 80107B3C, 80107B80: write
// back / invalidate cache lines. No caches here: nothing to do.
void func_80107AB8(uint8_t* rdram, recomp_context* ctx) { (void)rdram; (void)ctx; }
void func_80107ADC(uint8_t* rdram, recomp_context* ctx) { (void)rdram; (void)ctx; }
void func_80107B3C(uint8_t* rdram, recomp_context* ctx) { (void)rdram; (void)ctx; }
void func_80107B80(uint8_t* rdram, recomp_context* ctx) { (void)rdram; (void)ctx; }
void func_80107BC4(uint8_t* rdram, recomp_context* ctx) { (void)rdram; (void)ctx; }

} // extern "C"

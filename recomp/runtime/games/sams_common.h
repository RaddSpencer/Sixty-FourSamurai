// What Samurai Shodown 64 and Warriors Rage share: the same engine, so the same interrupt dispatch and the same
// low-level functions (word for word the same code, at different addresses; NOTES.md, "Warriors Rage").
// Each game's file (sams64.cpp, sams64_2.cpp) maps its own function addresses onto these.
#pragma once
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include "../game.h"
#include "../kernel.h"
#include "../hw.h"

extern "C" recomp_func_t* get_function(int32_t vram);

// ---- practice options (game.h Practice), shared by both games' practice_frame
// A countdown frozen: small steps down (the game counting, at most max_step a frame) are put back; anything
// else (a new round or screen setting its own value, the game ending a screen early) is let through.
struct PracticeHold { int32_t held = INT32_MIN; };
static inline void practice_hold(PracticeHold& h, uint32_t addr, int32_t max_step) {
    const int32_t v = (int32_t)hw_read32(addr);
    if (v < h.held && h.held - v <= max_step) hw_write32(addr, (uint32_t)h.held);
    else h.held = v;
}
// A health bar or gauge under mode 1 (infinite: full) or 2 (recover: after `wait` frames in which the game hasn't
// changed it, it climbs by `step` a frame up to full). Returns the value to write back.
struct PracticeMeter { int32_t last = INT32_MIN; int still = 0; };
static inline int32_t practice_meter(PracticeMeter& m, int mode, int32_t v, int32_t full, int32_t step, int wait = 60) {
    if (mode == 1) { m.last = full; return full; }
    if (mode != 2) { m.last = INT32_MIN; return v; }
    m.still = v == m.last ? m.still + 1 : 0;
    if (m.still > wait && v < full) v = v + step > full ? full : v + step;
    m.last = v;
    return v;
}

// The interrupt part of the exception handler (SS64 0x80000800, Warriors Rage 0x80100000; Cause.IP2 set,
// ExcCode 0):
//   sp -= 0x90; level = [0xBF701104]; [0x80000478] = level; if level >= 0x18: level = 0xD
//   n = byte [0x80000460 + level]; byte [0x80000460 + level] = n + 1
//   [0xBF70111C] = 1 << level; [0xBF70111C] = (level >> 3) << 6        (acknowledge)
//   Status = (Status & ~0x1F) | 1                                       (EXL off, IE on)
//   call [0x80000400 + level * 4]   with a0 = n, a1 = n + 1, v0 = level * 4, v1 = 0x80000000 + level * 4
//   byte [0x80000460 + level] = n; restore Status, EPC and the registers; eret
// hw.cpp saves and restores the CPU state and doesn't nest interrupts, so Status here only matters to code
// that reads it during the handler.
static inline void sams_irq_dispatch(uint8_t* rdram, recomp_context* ctx) {
    ctx->r29 -= 0x90;
    uint32_t level = hw_read32(0xBF701104u);
    hw_write32(0x80000478u, level);
    if ((int32_t)level >= 0x18) level = 0xD;
    const uint32_t count_addr = 0x80000460u + level;
    const uint8_t n = hw_read8(count_addr);
    hw_write8(count_addr, (uint8_t)(n + 1));
    hw_write32(0xBF70111Cu, 1u << level);
    hw_write32(0xBF70111Cu, (level >> 3) << 6);
    const uint32_t status = (g_cop0_status & ~0x1Fu) | 1u;
    g_cop0_status = status;
    ctx->r1 = (gpr)(int32_t)status;
    ctx->r4 = n;
    ctx->r5 = (uint32_t)n + 1;
    ctx->r2 = level << 2;
    ctx->r3 = (gpr)(int32_t)(0x80000000u + (level << 2));
    const uint32_t handler = hw_read32(0x80000400u + (level << 2));
    recomp_func_t* f = get_function((int32_t)handler);
    if (!f) hw_fatal("interrupt level %u: no recompiled handler at %08X", level, handler);
    f(rdram, ctx);
    hw_write8(count_addr, n);
}

// The exception handler itself: interrupts never come here (hw.cpp calls game_irq_dispatch); anything else
// is a real exception, which the original hands to the game's crash screen.
static inline void sams_exception_entered(const char* name, recomp_context* ctx) {
    hw_fatal("exception handler entered directly (%s). ra=%08X sp=%08X", name, (uint32_t)ctx->r31, (uint32_t)ctx->r29);
}

// Write one TLB entry from the struct at a0 (SS64 0x800C9F90, Warriors Rage 0x80107A30):
//   +0 flags (added to both EntryLo), +4 index, +8 page mask, +0xC virtual address,
//   +0x10 / +0x14 physical addresses of the even / odd page.
//   EntryLo = ((phys >> 6) & 0x07FFFFC0) + flags. Leaves t2 = [a0+0x28], t3 = [a0+0x2C].
static inline void sams_tlb_write(recomp_context* ctx) {
    const gpr a0 = ctx->r4;
    const uint32_t index = MEM_W(0x4, a0), pagemask = MEM_W(0x8, a0), va = MEM_W(0xC, a0);
    const uint32_t phys0 = (((uint32_t)MEM_W(0x10, a0) >> 6) & 0x07FFFFC0u) << 6;
    const uint32_t phys1 = (((uint32_t)MEM_W(0x14, a0) >> 6) & 0x07FFFFC0u) << 6;
    hw_tlb_write(index, pagemask, va & 0xFFFFE000u, phys0, phys1);
    ctx->r10 = (gpr)(int32_t)(uint32_t)MEM_W(0x28, a0);
    ctx->r11 = (gpr)(int32_t)(uint32_t)MEM_W(0x2C, a0);
}

// The game's view setter (SS64 func_800C1014; a0 = left, -256; a1 = top, 224). EXPERIMENT ONLY (env
// SAMS_VIEW_WIDEN=factor): widening the left edge makes the game send the models in the widescreen margins,
// but also changes its camera framing, so it's off unless asked for (NOTES.md, "Culling in widescreen").
// video3d.cpp divides the packets' edges back by game_view_widen() while it is on.
static float s_view_widen = 1.0f;
static inline void sams_view_hook(recomp_context* ctx) {
    if ((int32_t)ctx->r4 != -256) { s_view_widen = 1.0f; return; }
    static const char* force = getenv("SAMS_VIEW_WIDEN");
    const float k = force ? (float)atof(force) : 1.0f;
    s_view_widen = k > 1.0f ? k : 1.0f;
    if (s_view_widen > 1.0f) ctx->r4 = (gpr)(int32_t)lrintf(-256.0f * s_view_widen);
}

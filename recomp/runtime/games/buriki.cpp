// Buriki One (MAME "buriki", rev. B): ROM layout, interrupt dispatch, and the game functions
// N64Recomp can't translate (ReBuriki's recomp/buriki.toml). Kept from ReBuriki for reference;
// this project builds Samurai Shodown 64 (games/sams64.cpp).
#include <cstdio>
#include "../game.h"
#include "../kernel.h"
#include "../hw.h"

extern "C" {

void func_800C2B20(uint8_t* rdram, recomp_context* ctx);   // the game's interrupt dispatcher

const GameInfo g_game = {
    "buriki", "Buriki One", "buriki",
    {{"007pr01b.81", 0x0000002}, {"007pr02b.82", 0x0000000}, {"007pr03a.83", 0x0800002}, {"007pr04a.84", 0x0800000},
     {"007pr05a.85", 0x1000002}, {"007pr06a.86", 0x1000000}},
    0x4000000,
    {{"007sc01a.97", 0x0000000}, {"007sc02a.99", 0x0000001}, {"007sc05a.98", 0x1000000}, {"007sc06a.100", 0x1000001},
     {"007sc03a.101", 0x2000000}, {"007sc04a.103", 0x2000001}, {"007sc07a.102", 0x3000000}, {"007sc08a.104", 0x3000001}},
    0x4000000,
    {{"007sp01a.105", 0x0000000}, {"007sp02a.109", 0x0000001}, {"007sp03a.113", 0x0000002}, {"007sp04a.117", 0x0000003},
     {"007sp05a.106", 0x2000000}, {"007sp06a.110", 0x2000001}, {"007sp07a.114", 0x2000002}, {"007sp08a.118", 0x2000003}},
    {{"007tx01a.1", 0x0000000}, {"007tx02a.2", 0x0400000}, {"007tx03a.3", 0x0800000}, {"007tx04a.4", 0x0c00000}},
    0x0c00000,
    {{"007vt01a.17", 0x0000000}, {"007vt02a.18", 0x0000002}, {"007vt03a.19", 0x0000004}},
    {{"007sd01a.77", 0x0000000}, {"007sd02a.78", 0x0400000}, {"007sd03a.79", 0x0800000}, {"007sd04a.80", 0x0c00000}},
    true,
    0,   // (its arena test is the perspective floor tilemap)
    nullptr, 0,   // (its operator settings are hw.cpp's k_game_options)
};

// The exception vector at 0x80000180 pushes 0x48 bytes, then 0x18 more before calling the
// dispatcher 0x800C2B20 (it reads the level at 0x1F701104 and jumps through the table at 0x80000400).
// (Buriki One's arena is 2D tilemaps; its view isn't widened.)
float game_view_widen(void) { return 1.0f; }
void game_view_hook(recomp_context* ctx) { (void)ctx; }

void game_irq_dispatch(uint8_t* rdram, recomp_context* ctx) {
    ctx->r29 -= 0x48 + 0x18;
    func_800C2B20(rdram, ctx);
}

// 800C2420: the game's fatal-exception screen. It saves every register, reads Cause/EPC,
// clears the video hardware and prints a register dump, then loops forever.
void func_800C2420(uint8_t* rdram, recomp_context* ctx) {
    (void)rdram;
    hw_fatal("the game called its crash handler (func_800C2420). ra=%08X sp=%08X",
             (uint32_t)ctx->r31, (uint32_t)ctx->r29);
}

// 800C5C90: write one TLB entry.
//   a0 = index, a1 = page mask, a2 = virtual address (EntryHi),
//   a3 = physical address of the even page, [sp+0x10] = physical address of the odd page.
void func_800C5C90(uint8_t* rdram, recomp_context* ctx) {
    (void)rdram;
    uint32_t phys1 = (uint32_t)MEM_W(0x10, ctx->r29);
    hw_tlb_write((uint32_t)ctx->r4, (uint32_t)ctx->r5, (uint32_t)ctx->r6 & 0xFFFFE000u,
                 (uint32_t)ctx->r7, phys1);
}

// 800C5D30: random number generator.
//   mfc0 t3,Count ; sw t3,0x2c40(gp) ; lhu v0,0x2c44(gp) ; lw v1,0x2c40(gp)
//   v1 = (v0 + v1) & 0xff ; v1 = lbu table[0x800DCE00 + v1] ; v0 ^= v1 ; sh v0,0x2c44(gp)
void func_800C5D30(uint8_t* rdram, recomp_context* ctx) {
    (void)rdram;
    uint32_t count = hw_cop0_count();
    ctx->r11 = (gpr)(int32_t)count;
    MEM_W(0x2C40, ctx->r28) = count;
    ctx->r2 = MEM_HU(0x2C44, ctx->r28);
    ctx->r3 = MEM_W(0x2C40, ctx->r28);
    ctx->r3 = (gpr)(int32_t)(uint32_t)(ctx->r2 + ctx->r3) & 0xFF;
    ctx->r1 = (gpr)(int32_t)(0x800E0000u + (uint32_t)ctx->r3);
    ctx->r3 = MEM_BU(-0x3200, ctx->r1);
    ctx->r2 = ctx->r2 ^ ctx->r3;
    MEM_H(0x2C44, ctx->r28) = ctx->r2;
}

} // extern "C"

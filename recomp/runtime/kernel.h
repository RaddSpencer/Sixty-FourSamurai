// Hand-written replacements for functions that use CPU control instructions.
// N64Recomp skips these (see [patches] ignored in recomp/<game>.toml), so the runtime provides them:
// the BIOS services in runtime/kernel.cpp, the game's own in runtime/games/<game>.cpp.
// tools/find_kernel_funcs.py lists which functions need this; their declarations are generated into
// kernel_game.h by tools/make_kernel_decls.py.
#ifndef SAMS_KERNEL_H
#define SAMS_KERNEL_H

#include "recomp.h"
#include "kernel_game.h"

// Hooks the recomp config inserts into game functions ([[patches.hook]] in recomp/<game>.toml), defined
// in runtime/games/<game>.cpp. A game that doesn't use one defines it empty.
#ifdef __cplusplus
extern "C" {
#endif
void game_view_hook(recomp_context* ctx);
void game_cull_hook(recomp_context* ctx);
void game_damage_hook(recomp_context* ctx);
void ss_deku_confirm_hook(recomp_context* ctx);
void ss_deku_pick_hook(recomp_context* ctx);
void ss_deku_style_hook(recomp_context* ctx);
void ss_deku_beginner_hook(recomp_context* ctx);
void ss_deku_colour_hook(recomp_context* ctx);
void ss_deku_swap_hook(recomp_context* ctx);
void ss_deku_same_hook(recomp_context* ctx);
void ss_deku_load_hook(recomp_context* ctx);
void ss_deku_init_hook(recomp_context* ctx);
void ss_deku_restore_hook(recomp_context* ctx);
void ss_deku_map_hook(recomp_context* ctx);
void ss_deku_place_hook(recomp_context* ctx);
void ss_deku_place2_hook(recomp_context* ctx);
void ss_deku_keep_hook(recomp_context* ctx);
void ss_deku_kept_hook(recomp_context* ctx);
int ss_deku_plain(uint64_t s);
void ss_deku_boxes_hook(recomp_context* ctx);
void game_anim_hook(recomp_context* ctx);
void game_attack_hook(recomp_context* ctx);
void game_mirror_hook(recomp_context* ctx);
void game_facing_hook(recomp_context* ctx);
void game_stick_hook(recomp_context* ctx);
void game_step_hook(recomp_context* ctx);
void game_step_side_hook(recomp_context* ctx);
void game_step_aim_hook(recomp_context* ctx);
void game_roll_hook(recomp_context* ctx);
void game_shot_hook(recomp_context* ctx);
void game_shot2_hook(recomp_context* ctx);
void game_shot_turn_hook(recomp_context* ctx);
void game_shot_from_hook(recomp_context* ctx);
void game_shot_side_hook(recomp_context* ctx);
void game_stick_table_hook(recomp_context* ctx);
int game_hud_hook(recomp_context* ctx);
void game_keyframe_hold(recomp_context* ctx);      // keyframes decoded (60 FPS fights: no blend with stale ones)
void game_keyframe_restore(recomp_context* ctx);   // ... and about to be decoded again (the real position back)       // 1 = skip this update of the fight display (60 FPS fights)   // a move's attack switched on / off (Warriors Rage's frame data)     // an animation was set (Warriors Rage's viewer: ROT held at 0)   // the practice options' "can't be knocked out" (games/<game>.cpp)
#ifdef __cplusplus
}
#endif

#endif

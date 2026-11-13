// Hand-written replacements for functions that use CPU control instructions.
// N64Recomp skips these (see [patches] ignored in recomp/<game>.toml), so the runtime provides them:
// the BIOS services in runtime/kernel.cpp, the game's own in runtime/games/<game>.cpp.
// tools/find_kernel_funcs.py lists which functions need this; their declarations are generated into
// kernel_game.h by tools/make_kernel_decls.py.
#ifndef SAMS_KERNEL_H
#define SAMS_KERNEL_H

#include "recomp.h"
#include "kernel_game.h"

#endif

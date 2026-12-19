/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The flash plan the host uploads to WR_PLAN (little-endian); mirrored by crates/core/src/maskrom/plan.rs. */
#ifndef PLAN_H
#define PLAN_H

#include "nand.h"
#include "proto.h"

struct base_part {
    u32 len;
    u8 sha[32];
};

/* the image to write when the main kernel is this one */
struct pair {
    struct base_part kernel;
    u32 nblocks;
    u8 image_sha[32];
};

struct plan {
    u32 magic, version, size, command;
    u32 npairs, flags, blocks_per_step, mib_per_step;
    struct base_part recovery[2];
    struct pair pair[MAX_PAIRS];
    u8 reserved[88];
    u8 self_sha[32];
};

_Static_assert(sizeof(struct plan) == PLAN_SIZE, "plan layout");
_Static_assert(__builtin_offsetof(struct plan, pair) == 104 && sizeof(struct pair) == 72, "plan.rs writes pairs from byte 104");

#endif

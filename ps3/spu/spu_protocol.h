// SPDX-FileCopyrightText: Copyright 2026 Amberlith contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// What the spu suite's PPU side (ps3/spu.c) and its SPU program (ps3/spu/amberlith_spu.c) agree
// on: the commands, the shared block's layout in main memory, its sizes, and the two functions
// whose answers both work out, so the PPU knows what each SPU must have written. C that GCC 13's
// PPU compiler and GCC 9's SPU compiler take alike.

#pragma once

#include <stdint.h>

/// The SPUs a group runs, and what each thread is told to do (its first argument). Its second is
/// the shared block's address; its third its index in the right word and, in the left, a number
/// of the command's own (how many rows, how to end). The fourth argument is not used: the SPU
/// program's start code keeps its register, $6, for itself and hands main only three.
#define SPU_THREADS 6u
#define SPU_COMMAND_DMA 1u
#define SPU_COMMAND_MAILBOX 2u
#define SPU_COMMAND_SIGNAL 3u
#define SPU_COMMAND_ATOMIC 4u
#define SPU_COMMAND_TEXELS 5u
#define SPU_COMMAND_MAILBOX_FULL 6u
#define SPU_COMMAND_OPS 7u
#define SPU_COMMAND_BRANCHES 8u
#define SPU_COMMAND_HALTS 9u
#define SPU_COMMAND_GROUP 10u
#define SPU_COMMAND_COST 11u

/// Persistent SPU cost-calibration worker sub-commands (high byte of inbound mailbox word,
/// low 24 bits hold the monotonic sequence number).
#define SPU_COST_CMD_EXIT 0u
#define SPU_COST_CMD_TINY_128B 1u
#define SPU_COST_CMD_DMA_16K 2u
#define SPU_COST_CMD_SIMD_64K 3u
#define SPU_COST_CMD_STREAM_2M 4u

#define SPU_COST_W1_WORDS 32u
#define SPU_COST_DMA_16K_BYTES 16384u
#define SPU_COST_TILE_BYTES 65536u
#define SPU_COST_TILE_FLOATS 16384u
#define SPU_COST_STREAM_TILES 32u

/// Per-SPE job and acknowledgement cache lines in the shared cost-calibration control block.
#define SPU_COST_JOBS_AT 0u
#define SPU_COST_ACKS_AT (SPU_THREADS * 128u)
#define SPU_COST_SHARED_BYTES (SPU_THREADS * 256u)

typedef struct {
    uint64_t src_ea;
    uint64_t dst_ea;
    uint32_t tile_start;
    uint32_t tile_count;
    uint32_t pad[26];
} SpuCostJob;

typedef struct {
    uint32_t seq;
    uint32_t dec_ticks;
    uint32_t status;
    uint32_t pad[29];
} SpuCostAck;

/// A thread's exit status: SPU_EXIT_DONE plus its index when it did its command
#define SPU_EXIT_DONE 0x100
#define SPU_EXIT_UNKNOWN 0x1FF

/// Each thread's words moved by DMA, the mailbox's and the signal register's words, the
/// increments each adds with getllar and putllc, and Wimsy's floor texels each works out: rows of
/// a level's side, SPU_TEXEL_ROWS a thread.
#define SPU_DMA_WORDS 4096u
#define SPU_MAILS 64u
#define SPU_SIGNALS 32u
/// The words the PPU sends thread 0's inbound mailbox, which holds four, before it reads any; and
/// how long a thread waits for one more word before it says what it read, in time base ticks (the
/// Cell's 79.8 MHz: 100 ms)
#define SPU_FULL_WORDS 5u
#define SPU_FULL_QUIET_TICKS 7980000u
#define SPU_ATOMIC_ADDS 20000u
#define SPU_TEXEL_LEVEL 2u
#define SPU_TEXEL_SIDE 256u
#define SPU_TEXEL_ROWS 32u
#define SPU_TEXEL_BYTES (SPU_TEXEL_ROWS * SPU_TEXEL_SIDE * 4u)

/// The instruction cases' rows (source/spuref.h) as the PPU hands a thread them, 48 bytes each:
/// the instruction and its immediate, two words of nought, then RA and RB. The command's number
/// is how many, SPU_OP_ROWS_MAX at most; a thread reads SPU_OP_CHUNK at a time and puts RT
/// back for each, sixteen bytes.
#define SPU_OP_ROW_BYTES 48u
#define SPU_OP_ROWS_MAX 2304u
#define SPU_OP_CHUNK 64u
/// What a thread hands back of its branches: SPUREF_BRANCH_WORDS words in a line of its own
#define SPU_BRANCH_BYTES 128u
/// How SPU_COMMAND_GROUP's threads end, the command's number: each by its own exit; thread
/// SPU_GROUP_EXITER by the group's exit with SPU_GROUP_STATUS, once the PPU's word reaches its
/// first signal notification register, while the others wait for a word nobody sends; or none,
/// all waiting so, until the PPU ends the group with SPU_GROUP_VALUE
#define SPU_GROUP_EACH_EXITS 0u
#define SPU_GROUP_ONE_ENDS_IT 1u
#define SPU_GROUP_PPU_ENDS_IT 2u
#define SPU_GROUP_EXITER 3u
#define SPU_GROUP_STATUS 0x1234
#define SPU_GROUP_VALUE 0x77

/// The shared block, each part on a 128-byte line of its own: the threads' results (four words
/// each, the first SPU_RESULT_MAGIC once written, or SPU_RESULT_PROGRESS with the step a thread
/// is at in its second word while it is at its branches or its halts), the counter the atomic
/// adds go to, the words read by DMA and those put back, the texels, the instruction rows, their
/// answers a thread after the other, and the threads' branches.
#define SPU_RESULT_MAGIC 0x53505531u
#define SPU_RESULT_PROGRESS 0x53505530u
#define SPU_RESULTS_AT 0u
#define SPU_COUNTER_AT 128u
#define SPU_DMA_IN_AT 256u
#define SPU_DMA_OUT_AT (SPU_DMA_IN_AT + SPU_THREADS * SPU_DMA_WORDS * 4u)
#define SPU_TEXELS_AT (SPU_DMA_OUT_AT + SPU_THREADS * SPU_DMA_WORDS * 4u)
#define SPU_OPS_IN_AT (SPU_TEXELS_AT + SPU_THREADS * SPU_TEXEL_BYTES)
#define SPU_OPS_OUT_AT (SPU_OPS_IN_AT + SPU_OP_ROWS_MAX * SPU_OP_ROW_BYTES)
#define SPU_BRANCHES_AT (SPU_OPS_OUT_AT + SPU_THREADS * SPU_OP_ROWS_MAX * 16u)
#define SPU_BLOCK_BYTES (SPU_BRANCHES_AT + SPU_THREADS * SPU_BRANCH_BYTES)

/// What a thread puts back for a word it read by DMA: a multiply that spreads every bit, and its
/// index, so a word put in another thread's place shows.
static inline uint32_t SpuDmaWord(uint32_t word, uint32_t index) {
    return word * 2654435761u + index;
}

/// The fold of the words a thread reads from its mailbox or its signal register, in order: an
/// order or a word lost changes it.
#define SPU_FOLD_START 0x811C9DC5u
static inline uint32_t SpuMailFold(uint32_t fold, uint32_t word) {
    return (fold ^ word) * 16777619u;
}

// SPDX-FileCopyrightText: Copyright 2026 Amberlith contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// The spu suite's SPU program (ps3/spu.c): one thread of a group of six, all this image, each told
// by its arguments what to do with the shared block in main memory (spu_protocol.h). It moves data
// with the MFC's DMA, reads the PPU's words from its inbound mailbox and its first signal
// notification register, adds to a word of main memory with getllar and putllc beside the PPU's
// lwarx and stwcx., and works out Wimsy's texels with the PPU's own code (source/wimsytexel.c).
// For the instruction cases it runs the rows the PPU hands it through spu_ops.S, each instruction
// alone in a stub, and that file's branches and halts (source/spuref.h lists them all); and it
// ends as the group case asks.
// Built by spu-gcc 9.5 (ps3.mk), whose C2x has no nullptr nor keyword alignas: C that both take.

#include <spu_intrinsics.h>
#include <spu_mfcio.h>
#include <stdalign.h>
#include <stdint.h>
#include <sys/spu_thread.h>

#include "spu_protocol.h"
#include "spuref.h"
#include "wimsyref.h"

/// The DMA tags and the MFC's largest transfer
#define TAG 1u
#define TAG_B 2u
#define DMA_MAX 16384u

/// A row as the PPU hands it over (spu_protocol.h), SPU_OP_ROW_BYTES of it, which Ops holds it
/// to (GCC 9 has no static_assert), and its instruction's stub in spu_ops.S: RA and RB in, RT
/// out. spu_op_stubs has the address of each instruction's first stub.
typedef struct {
    uint32_t op;
    uint32_t immediate;
    uint32_t nought[2];
    vec_uchar16 a;
    vec_uchar16 b;
} OpRow;
typedef vec_uchar16 (*OpStub)(vec_uchar16 a, vec_uchar16 b);
extern const uint32_t spu_op_stubs[SPUREF_OP_COUNT];

/// spu_ops.S's branches and halts
uint32_t SpuBi(uint32_t bits);
void SpuBisl(uint32_t bits, vec_uint4 out[3]);
#define X(NAME, mnemonic, FORM) uint32_t SpuTaken_##mnemonic(vec_uint4 condition);
SPUREF_BRANCHES(X)
#undef X
#define X(FORM) void SpuHalt_##FORM(vec_uint4 a, vec_uint4 b);
SPUREF_HALT_FORMS(X)
#undef X

static struct {
    union {
        struct {
            alignas(128) uint32_t words[SPU_DMA_WORDS];
            alignas(128) uint8_t texels[SPU_TEXEL_BYTES];
            alignas(128) uint32_t line[32];
            alignas(128) OpRow rows[SPU_OP_CHUNK];
            alignas(128) vec_uchar16 answers[SPU_OP_CHUNK];
            alignas(128) uint32_t branches[SPU_BRANCH_BYTES / 4u];
        } s;
        struct {
            alignas(128) vec_float4 ping[2][SPU_COST_TILE_FLOATS / 4u];
            alignas(128) uint32_t tiny[SPU_COST_W1_WORDS];
            alignas(128) SpuCostJob job;
            alignas(128) SpuCostAck ack;
        } cost;
    } u;
    alignas(16) vec_uint4 link[3];
    alignas(16) uint32_t result[4];
} g_spu;

/// Waits for the transfers under @p tag to end.
static void WaitTag(uint32_t tag) {
    mfc_write_tag_mask(1u << tag);
    (void)mfc_read_tag_status_all();
}

/// Waits for the transfers under TAG to end.
static void Wait(void) {
    WaitTag(TAG);
}

/// Starts transfers of @p size bytes from local store @p ls to main memory @p ea under @p tag.
static void PutTagAsync(void *ls, uint64_t ea, uint32_t size, uint32_t tag) {
    for (uint32_t at = 0; at < size; at += DMA_MAX) {
        const uint32_t n = size - at < DMA_MAX ? size - at : DMA_MAX;
        mfc_put((volatile uint8_t *)ls + at, ea + at, n, tag, 0, 0);
    }
}

/// Starts transfers of @p size bytes from main memory @p ea to local store @p ls under @p tag.
static void GetTagAsync(void *ls, uint64_t ea, uint32_t size, uint32_t tag) {
    for (uint32_t at = 0; at < size; at += DMA_MAX) {
        const uint32_t n = size - at < DMA_MAX ? size - at : DMA_MAX;
        mfc_get((volatile uint8_t *)ls + at, ea + at, n, tag, 0, 0);
    }
}

/// @p size bytes from local store @p ls to main memory @p ea, in transfers the MFC takes.
static void Put(void *ls, uint64_t ea, uint32_t size) {
    PutTagAsync(ls, ea, size, TAG);
    Wait();
}

static void Get(void *ls, uint64_t ea, uint32_t size) {
    GetTagAsync(ls, ea, size, TAG);
    Wait();
}

/// This thread's result: four words at its place in the block's results.
static void PutResult(uint64_t block, uint32_t index, uint32_t a, uint32_t b, uint32_t c) {
    g_spu.result[0] = SPU_RESULT_MAGIC;
    g_spu.result[1] = a;
    g_spu.result[2] = b;
    g_spu.result[3] = c;
    Put(g_spu.result, block + SPU_RESULTS_AT + index * 16u, 16u);
}

/// Where this thread is in its branches or its halts, in its place in the block's results: the
/// PPU reads it of a thread that never came back from one.
static void PutProgress(uint64_t block, uint32_t index, uint32_t step) {
    g_spu.result[0] = SPU_RESULT_PROGRESS;
    g_spu.result[1] = step;
    g_spu.result[2] = 0u;
    g_spu.result[3] = 0u;
    Put(g_spu.result, block + SPU_RESULTS_AT + index * 16u, 16u);
}

/// Each word of this thread's share of the block's words, read by DMA, changed as SpuDmaWord says,
/// and put in its place in the output.
static void Dma(uint64_t block, uint32_t index) {
    const uint64_t share = (uint64_t)index * SPU_DMA_WORDS * 4u;
    Get(g_spu.u.s.words, block + SPU_DMA_IN_AT + share, SPU_DMA_WORDS * 4u);
    for (uint32_t i = 0; i < SPU_DMA_WORDS; ++i) {
        g_spu.u.s.words[i] = SpuDmaWord(g_spu.u.s.words[i], index);
    }
    Put(g_spu.u.s.words, block + SPU_DMA_OUT_AT + share, SPU_DMA_WORDS * 4u);
    PutResult(block, index, SPU_DMA_WORDS, 0u, 0u);
}

/// SPU_MAILS words from the inbound mailbox, each waited for, folded as SpuMailFold says; how
/// many it has read is said after each, for the PPU to keep no more than four unread.
static void Mailbox(uint64_t block, uint32_t index) {
    uint32_t fold = SPU_FOLD_START;
    for (uint32_t i = 0; i < SPU_MAILS; ++i) {
        fold = SpuMailFold(fold, spu_read_in_mbox());
        PutProgress(block, index, i + 1u);
    }
    PutResult(block, index, fold, SPU_MAILS, 0u);
}

/// The words the PPU sent this thread's inbound mailbox before it read any: none read until the
/// PPU's word in the first signal notification register says go, then each word that comes within
/// SPU_FULL_QUIET_TICKS of the last, folded, and how many (only thread 0 is sent any).
static void MailboxFull(uint64_t block, uint32_t index) {
    (void)spu_read_signal1();
    uint32_t fold = SPU_FOLD_START;
    uint32_t count = 0;
    while (count < SPU_FULL_WORDS + 1u) {
        spu_write_decrementer(SPU_FULL_QUIET_TICKS);
        while (spu_stat_in_mbox() == 0u && (int32_t)spu_read_decrementer() > 0) {
        }
        if (spu_stat_in_mbox() == 0u) {
            break;
        }
        fold = SpuMailFold(fold, spu_read_in_mbox());
        ++count;
    }
    PutResult(block, index, fold, count, 0u);
}

/// SPU_SIGNALS words through the first signal notification register: each read, then said done
/// in the block's results, before the PPU writes the next.
static void Signal(uint64_t block, uint32_t index) {
    uint32_t fold = SPU_FOLD_START;
    for (uint32_t i = 0; i < SPU_SIGNALS; ++i) {
        fold = SpuMailFold(fold, spu_read_signal1());
        PutResult(block, index, fold, i + 1u, 0u);
    }
}

/// SPU_ATOMIC_ADDS increments of the block's counter, each a getllar and a putllc until the
/// putllc takes; how many putllc lost their reservation goes in the result.
static void Atomic(uint64_t block, uint32_t index) {
    const uint64_t line = block + SPU_COUNTER_AT;
    uint32_t lost = 0;
    for (uint32_t i = 0; i < SPU_ATOMIC_ADDS; ++i) {
        for (;;) {
            mfc_getllar(g_spu.u.s.line, line, 0, 0);
            (void)mfc_read_atomic_status();
            g_spu.u.s.line[0] += 1u;
            mfc_putllc(g_spu.u.s.line, line, 0, 0);
            if ((mfc_read_atomic_status() & MFC_PUTLLC_STATUS) == 0u) {
                break;
            }
            ++lost;
        }
    }
    PutResult(block, index, SPU_ATOMIC_ADDS, lost, 0u);
}

/// Wimsy's floor texels of this thread's rows, put in their place in the block's texels.
static void Texels(uint64_t block, uint32_t index) {
    const uint32_t first = index * SPU_TEXEL_ROWS;
    for (uint32_t r = 0; r < SPU_TEXEL_ROWS; ++r) {
        for (uint32_t x = 0; x < SPU_TEXEL_SIDE; ++x) {
            WimsyTexel(WIMSY_TEXTURE_FLOOR, SPU_TEXEL_LEVEL, x, first + r,
                       &g_spu.u.s.texels[(r * SPU_TEXEL_SIDE + x) * 4u]);
        }
    }
    Put(g_spu.u.s.texels, block + SPU_TEXELS_AT + (uint64_t)index * SPU_TEXEL_BYTES,
        SPU_TEXEL_BYTES);
    PutResult(block, index, SPU_TEXEL_ROWS, 0u, 0u);
}

/// @p rows rows of the block's, SPU_OP_CHUNK at a time: each through its instruction's stub, an
/// immediate form's the immediate's, and RT put back in this thread's share of the answers.
static void Ops(uint64_t block, uint32_t index, uint32_t rows) {
    if (sizeof(OpRow) != SPU_OP_ROW_BYTES) {
        spu_thread_exit(SPU_EXIT_UNKNOWN);
    }
    for (uint32_t first = 0; first < rows; first += SPU_OP_CHUNK) {
        const uint32_t n = rows - first < SPU_OP_CHUNK ? rows - first : SPU_OP_CHUNK;
        Get(g_spu.u.s.rows, block + SPU_OPS_IN_AT + (uint64_t)first * SPU_OP_ROW_BYTES,
            n * SPU_OP_ROW_BYTES);
        for (uint32_t i = 0; i < n; ++i) {
            const OpStub stub = (OpStub)(uintptr_t)(spu_op_stubs[g_spu.u.s.rows[i].op] +
                                                    g_spu.u.s.rows[i].immediate * 8u);
            g_spu.u.s.answers[i] = stub(g_spu.u.s.rows[i].a, g_spu.u.s.rows[i].b);
        }
        Put(g_spu.u.s.answers,
            block + SPU_OPS_OUT_AT + ((uint64_t)index * SPU_OP_ROWS_MAX + first) * 16u, n * 16u);
    }
    PutResult(block, index, rows, 0u, 0u);
}

/// Every bi and bisl of SPUREF_TARGET_BITS and every branch of SPUREF_BRANCHES with every
/// condition, the step said before each, and what came back, in the order source/spuref.h gives
/// the words, put in this thread's line of the block's branches.
static void Branches(uint64_t block, uint32_t index) {
    static const uint32_t BITS[SPUREF_BI_TARGETS] = {
#define X(bits) bits,
        SPUREF_TARGET_BITS(X)
#undef X
    };
    static const vec_uint4 CONDITIONS[SPUREF_CONDITION_COUNT] = {
#define X(word0, word1, word2, word3) { word0, word1, word2, word3 },
        SPUREF_CONDITIONS(X)
#undef X
    };
    typedef uint32_t (*Taken)(vec_uint4 condition);
    static const Taken TAKEN[SPUREF_BRANCH_COUNT] = {
#define X(NAME, mnemonic, FORM) SpuTaken_##mnemonic,
        SPUREF_BRANCHES(X)
#undef X
    };
    uint32_t step = 0;
    uint32_t at = 0;
    for (uint32_t i = 0; i < SPUREF_BI_TARGETS; ++i) {
        PutProgress(block, index, step++);
        g_spu.u.s.branches[at++] = SpuBi(BITS[i]);
    }
    for (uint32_t i = 0; i < SPUREF_BISL_TARGETS; ++i) {
        PutProgress(block, index, step++);
        SpuBisl(BITS[i], g_spu.link);
        for (uint32_t word = 0; word < 4u; ++word) {
            g_spu.u.s.branches[at++] = spu_extract(g_spu.link[0], word);
        }
        g_spu.u.s.branches[at++] = spu_extract(g_spu.link[1], 0);
        g_spu.u.s.branches[at++] = spu_extract(g_spu.link[2], 0);
    }
    for (uint32_t branch = 0; branch < SPUREF_BRANCH_COUNT; ++branch) {
        uint32_t taken = 0;
        for (uint32_t k = 0; k < SPUREF_CONDITION_COUNT; ++k) {
            PutProgress(block, index, step++);
            taken |= (TAKEN[branch](CONDITIONS[k]) & 1u) << k;
        }
        g_spu.u.s.branches[at++] = taken;
    }
    Put(g_spu.u.s.branches, block + SPU_BRANCHES_AT + (uint64_t)index * SPU_BRANCH_BYTES,
        SPU_BRANCH_BYTES);
    PutResult(block, index, step, 0u, 0u);
}

/// Each halt instruction of SPUREF_HALTS, none of whose conditions holds, how many it went past
/// said before each. The registers' other three words are the ones that would halt it, were they
/// read (source/spuref.h).
static void Halts(uint64_t block, uint32_t index) {
    typedef void (*Halt)(vec_uint4 a, vec_uint4 b);
    static const struct {
        Halt halt;
        uint32_t a_rest;
        uint32_t b_rest;
    } FORMS[SPUREF_HALT_FORM_COUNT] = {
        { SpuHalt_HEQ, 0x5A5A5A5Au, 0x5A5A5A5Au }, { SpuHalt_HGT, 0x7FFFFFFFu, 0u },
        { SpuHalt_HLGT, 0xFFFFFFFFu, 0u },         { SpuHalt_HEQI_M1, 0xFFFFFFFFu, 0u },
        { SpuHalt_HEQI_511, 511u, 0u },            { SpuHalt_HGTI_M1, 0x7FFFFFFFu, 0u },
        { SpuHalt_HGTI_0, 0x7FFFFFFFu, 0u },       { SpuHalt_HLGTI_M1, 0xFFFFFFFFu, 0u },
        { SpuHalt_HLGTI_1, 0xFFFFFFFFu, 0u },
    };
    static const struct {
        uint32_t form;
        uint32_t a;
        uint32_t b;
    } HALTS[SPUREF_HALT_COUNT] = {
#define X(FORM, ra, rb) { SPUREF_HALT_##FORM, ra, rb },
        SPUREF_HALTS(X)
#undef X
    };
    for (uint32_t i = 0; i < SPUREF_HALT_COUNT; ++i) {
        PutProgress(block, index, i);
        const uint32_t a_rest = FORMS[HALTS[i].form].a_rest;
        const uint32_t b_rest = FORMS[HALTS[i].form].b_rest;
        const vec_uint4 a = { HALTS[i].a, a_rest, a_rest, a_rest };
        const vec_uint4 b = { HALTS[i].b, b_rest, b_rest, b_rest };
        FORMS[HALTS[i].form].halt(a, b);
    }
    PutResult(block, index, SPUREF_HALT_COUNT, 0u, 0u);
}

/// Says it runs, then ends as @p how asks (spu_protocol.h): by its own exit, in main; by the
/// group's exit once the PPU's word comes; or never by itself, waiting for a word nobody sends.
static void Group(uint64_t block, uint32_t index, uint32_t how) {
    PutResult(block, index, how, 0u, 0u);
    if (how == SPU_GROUP_EACH_EXITS) {
        return;
    }
    if (how == SPU_GROUP_ONE_ENDS_IT && index == SPU_GROUP_EXITER) {
        (void)spu_read_signal1();
        spu_thread_group_exit(SPU_GROUP_STATUS);
    }
    for (;;) {
        (void)spu_read_signal2();
    }
}

/// 4x-unrolled 128-bit SIMD SAXPY (y = 2.0f * x + 1.5f) in place on a 64 KiB tile.
static void CostSaxpyTile(vec_float4 *buf) {
    const vec_float4 va = { 2.0f, 2.0f, 2.0f, 2.0f };
    const vec_float4 vb = { 1.5f, 1.5f, 1.5f, 1.5f };
    const uint32_t qwords = SPU_COST_TILE_FLOATS / 4u;
    for (uint32_t i = 0; i < qwords; i += 4u) {
        const vec_float4 v0 = buf[i + 0u];
        const vec_float4 v1 = buf[i + 1u];
        const vec_float4 v2 = buf[i + 2u];
        const vec_float4 v3 = buf[i + 3u];
        buf[i + 0u] = spu_madd(v0, va, vb);
        buf[i + 1u] = spu_madd(v1, va, vb);
        buf[i + 2u] = spu_madd(v2, va, vb);
        buf[i + 3u] = spu_madd(v3, va, vb);
    }
}

/// Persistent hardware cost-calibration worker (ps3/cellcost.c): loops on inbound mailbox
/// commands, times each kernel with the 79.8 MHz SPU decrementer, and acknowledges via 16-byte
/// MFC DMA to this thread's cache-line-aligned ack slot.
static void Cost(uint64_t shared_ea, uint32_t index) {
    const uint64_t job_ea = shared_ea + SPU_COST_JOBS_AT + (uint64_t)index * 128ull;
    const uint64_t ack_ea = shared_ea + SPU_COST_ACKS_AT + (uint64_t)index * 128ull;
    for (;;) {
        const uint32_t msg = spu_read_in_mbox();
        const uint32_t cmd = msg >> 24;
        const uint32_t seq = msg & 0x00FFFFFFu;
        if (cmd == SPU_COST_CMD_EXIT) {
            g_spu.u.cost.ack.seq = seq;
            g_spu.u.cost.ack.dec_ticks = 0u;
            g_spu.u.cost.ack.status = 99u;
            Put(&g_spu.u.cost.ack, ack_ea, 16u);
            return;
        }
        Get(&g_spu.u.cost.job, job_ea, 32u);
        const uint64_t src_ea = g_spu.u.cost.job.src_ea;
        const uint64_t dst_ea = g_spu.u.cost.job.dst_ea;
        const uint32_t tile_start = g_spu.u.cost.job.tile_start;
        const uint32_t tile_count = g_spu.u.cost.job.tile_count;
        uint32_t status = 1u;

        const uint32_t dec_start = 0x7FFFFFFFu;
        spu_write_decrementer(dec_start);

        if (cmd == SPU_COST_CMD_TINY_128B) {
            Get(g_spu.u.cost.tiny, src_ea, SPU_COST_W1_WORDS * 4u);
            for (uint32_t i = 0; i < SPU_COST_W1_WORDS; ++i) {
                g_spu.u.cost.tiny[i] = g_spu.u.cost.tiny[i] * 3u + 7u;
            }
            Put(g_spu.u.cost.tiny, dst_ea, SPU_COST_W1_WORDS * 4u);
        } else if (cmd == SPU_COST_CMD_DMA_16K) {
            Get(g_spu.u.cost.ping[0], src_ea, SPU_COST_DMA_16K_BYTES);
            Put(g_spu.u.cost.ping[0], dst_ea, SPU_COST_DMA_16K_BYTES);
        } else if (cmd == SPU_COST_CMD_SIMD_64K) {
            Get(g_spu.u.cost.ping[0], src_ea, SPU_COST_TILE_BYTES);
            CostSaxpyTile(g_spu.u.cost.ping[0]);
            Put(g_spu.u.cost.ping[0], dst_ea, SPU_COST_TILE_BYTES);
        } else if (cmd == SPU_COST_CMD_STREAM_2M && tile_count > 0u) {
            const uint64_t first_off = (uint64_t)tile_start * SPU_COST_TILE_BYTES;
            GetTagAsync(g_spu.u.cost.ping[0], src_ea + first_off, SPU_COST_TILE_BYTES, TAG);
            for (uint32_t t = 0; t < tile_count; ++t) {
                const uint32_t cur = t & 1u;
                const uint32_t nxt = cur ^ 1u;
                const uint32_t cur_tag = cur == 0u ? TAG : TAG_B;
                const uint32_t nxt_tag = nxt == 0u ? TAG : TAG_B;
                const uint64_t cur_off = (uint64_t)(tile_start + t) * SPU_COST_TILE_BYTES;
                if (t + 1u < tile_count) {
                    if (t >= 1u) {
                        WaitTag(nxt_tag);
                    }
                    const uint64_t nxt_off = (uint64_t)(tile_start + t + 1u) * SPU_COST_TILE_BYTES;
                    GetTagAsync(g_spu.u.cost.ping[nxt], src_ea + nxt_off, SPU_COST_TILE_BYTES,
                                nxt_tag);
                }
                WaitTag(cur_tag);
                CostSaxpyTile(g_spu.u.cost.ping[cur]);
                PutTagAsync(g_spu.u.cost.ping[cur], dst_ea + cur_off, SPU_COST_TILE_BYTES, cur_tag);
            }
            WaitTag(TAG);
            WaitTag(TAG_B);
        } else {
            status = 0xBAD00001u;
        }

        const uint32_t dec_end = spu_read_decrementer();
        g_spu.u.cost.ack.seq = seq;
        g_spu.u.cost.ack.dec_ticks = dec_start - dec_end;
        g_spu.u.cost.ack.status = status;
        Put(&g_spu.u.cost.ack, ack_ea, 16u);
    }
}

int main(uint64_t command, uint64_t block, uint64_t told) {
    // the thread's index, and the command's own number beside it (spu_protocol.h)
    const uint64_t index = told & 0xFFFFFFFFu;
    const uint64_t extra = told >> 32;
    switch ((uint32_t)command) {
    case SPU_COMMAND_DMA:
        Dma(block, (uint32_t)index);
        break;
    case SPU_COMMAND_MAILBOX:
        Mailbox(block, (uint32_t)index);
        break;
    case SPU_COMMAND_SIGNAL:
        Signal(block, (uint32_t)index);
        break;
    case SPU_COMMAND_ATOMIC:
        Atomic(block, (uint32_t)index);
        break;
    case SPU_COMMAND_TEXELS:
        Texels(block, (uint32_t)index);
        break;
    case SPU_COMMAND_MAILBOX_FULL:
        MailboxFull(block, (uint32_t)index);
        break;
    case SPU_COMMAND_OPS:
        Ops(block, (uint32_t)index, (uint32_t)extra);
        break;
    case SPU_COMMAND_BRANCHES:
        Branches(block, (uint32_t)index);
        break;
    case SPU_COMMAND_HALTS:
        Halts(block, (uint32_t)index);
        break;
    case SPU_COMMAND_GROUP:
        Group(block, (uint32_t)index, (uint32_t)extra);
        break;
    case SPU_COMMAND_COST:
        Cost(block, (uint32_t)index);
        break;
    default:
        spu_thread_exit(SPU_EXIT_UNKNOWN);
    }
    spu_thread_exit(SPU_EXIT_DONE + (int)index);
    return 0;
}

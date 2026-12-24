/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#define LIVE_ALLOCATION 0x0004c000
#ifndef __ASSEMBLER__
#include <stdint.h>
#define LIVE_MAGIC UINT64_C(0x3245474449523747)
/* Executable padding shared with patched code caves. The live-settings
 * bridge writes its bootstrap into [LIVE_BOOT_RVA, LIVE_BOOT_RVA +
 * LIVE_BOOT_RESERVED); patched code caves must lie outside that range. */
#define LIVE_IMAGE_BASE 0x00400000u
#define LIVE_BOOT_RVA 0x03f0e940u
#define LIVE_BOOT_RESERVED 0x000000c8u
/* The bootstrap maps this allocation. The bridge image occupies its start. */
#define LIVE_PROBE_LOG 0x0001b000u
#define LIVE_PROBE_LOG_SIZE 0x0000c000u
#define LIVE_PROBE_ADDR 0x00028000u
#define LIVE_PROBE_STUB 0x00028400u
/* Observation ring and sampling counters live after all legacy probe slots. */
#define LIVE_TRACE_MAGIC UINT64_C(0x3145434152543747)
#define LIVE_TRACE_HEADER 0x0002c000u
#define LIVE_TRACE_SAMPLE 0x0002c040u
#define LIVE_TRACE_RING 0x00030000u
#define LIVE_TRACE_COUNT 0x00000400u
#define LIVE_TRACE_MASK 0x000003ffu
#define LIVE_TRACE_MAX LIVE_TRACE_COUNT
#define LIVE_TRACE_CFG(site, deref, shift) ((uint64_t)(uint32_t)(site) | ((uint64_t)(uint32_t)(deref) << 8) | ((uint64_t)(uint32_t)(shift) << 16))
#define LIVE_TRACE_DEREF 0x1u
#define LIVE_ARENA_LOW 0xe400000000ULL
#define LIVE_ARENA_HIGH 0xe420000000ULL
enum
{
    LIVE_SAVE_R11,
    LIVE_SAVE_R10,
    LIVE_SAVE_R9,
    LIVE_SAVE_R8,
    LIVE_SAVE_RDI,
    LIVE_SAVE_RSI,
    LIVE_SAVE_RDX,
    LIVE_SAVE_RCX,
    LIVE_SAVE_RAX,
    LIVE_SAVE_FLAGS,
    LIVE_SAVE_PAD,
    LIVE_SAVE_RET
};
typedef struct
{
    uint64_t magic, count;
    uint32_t mask, sites, epoch, reserved;
} LiveTraceHeader;
typedef struct
{
    uint64_t seq, tsc;
    uint32_t site, epoch;
    uint64_t sym, native, rdi, rsi, ret;
} LiveTraceRecord;
_Static_assert(sizeof(LiveTraceRecord) == 64, "trace record must fill one cache line");
_Static_assert(sizeof(LiveTraceHeader) <= 64, "trace header must fit one cache line");
/* In-race HUD visibility control. The payload publishes a list of MENU widget
 * keys to hide; the bridge walks the live widget tree every frame and zeroes
 * the layout rect (node+0x238, 32 bytes) of any widget whose path or name
 * matches, restoring a cached rect when a key leaves the list. Paths are used
 * rather than addresses because the tree is rebuilt at every race start and
 * process restart. */
#define LIVE_HUD_MAX 64
#define LIVE_HUD_NAME 32
#define LIVE_HUD_PATH 96
/* Race Info Display prototype for GT7 01.710.000. */
#define LIVE_MENU_COPY_VA 0x00c96f50u
#define LIVE_MENU_ITEM_VA 0x0558f460u
#define LIVE_MENU_RELEASE_VA 0x00400970u
#define LIVE_MENU_OPTION_VA 0x055b1250u
#define LIVE_MENU_CLOSE_VA 0x01d66de4u
#define LIVE_MENU_CLOSE_STUB 0x00040000u
#define LIVE_MENU_CLOSE_STUB_SIZE 0x00000100u
#define LIVE_MENU_STOCK_ROWS 4u
#define LIVE_MENU_CONTROL 0x00040100u
#define LIVE_MENU_MAX 96u
#define LIVE_MENU_LABEL 64u
#define LIVE_MENU_EVENTS 128u
#define LIVE_MENU_DIVIDER 2u
enum
{
    MENU_CALL_IDLE,
    MENU_CALL_QUEUED,
    MENU_CALL_RUNNING,
    MENU_CALL_DONE,
    MENU_CALL_REJECTED,
    MENU_CALL_FAILED
};
typedef struct
{
    char labels[LIVE_MENU_MAX][LIVE_MENU_LABEL];
    uint8_t hidden[LIVE_MENU_MAX];
    uint8_t events[LIVE_MENU_EVENTS];
    uint32_t acknowledged, label_sequence;
} LiveMenuControl;
typedef struct
{
    uint64_t magic, base, original;
    /* context: the update context handed to the callback each frame. */
    uint64_t heartbeat, context;
    /* Runtime address of this allocation, written by the payload. */
    uint64_t allocation;
    /* HUD visibility: the payload writes hud_entries/hud_count; the bridge
     * zeroes the layout rect of matching widgets and reports hud_applied (the
     * number of distinct keys it is currently hiding) and hud_sequence (the
     * generation of the list it last applied). An entry containing '/' is a
     * widget path (the chain of named ancestors); an entry without one is a
     * bare widget name and matches every widget with that name. */
    uint32_t enabled, hud_count, hud_sequence, hud_applied;
    char hud_entries[LIVE_HUD_MAX][LIVE_HUD_PATH];
    /* One-shot UI diagnostic (engine -> payload). */
    uint32_t menu_call_state, menu_call_result, menu_call_argc, menu_toggle_sequence;
    /* menu_call_result holds MENU_CALL_ENTERED while the routine runs, so a
     * fault inside it can be told apart from a call never dispatched. */
    uint64_t menu_call_target, menu_call_receiver;
    uint64_t menu_install_option, menu_active_option, menu_active_box, menu_active_row;
    uint64_t menu_candidate;
    uint32_t menu_count, menu_active_count;
} LiveMailbox;
/* The mailbox is defined file-local in live_bridge.c. It must NOT be a global
 * symbol: the PS5 clang toolchain marks every global GLOBAL DEFAULT (ignoring
 * -fvisibility=hidden), which forces a GOT reference; GNU ld's non-PIE
 * relaxation then rewrites `add sym@GOTPCREL(%rip),%reg` into an *absolute*
 * address (the link-time VMA), which is garbage once the blob is loaded at a
 * high address. Static objects get direct PC-relative references instead. The
 * payload locates the mailbox by its offset within the blob (LIVE_MAILBOX). */
void live_frame(void *context, float delta_time);
void live_trace(void *save, uint64_t cfg, uint64_t allocation);
int live_menu_close(const uint64_t *registers, volatile LiveMailbox *mailbox);
#endif

/*
 * pocketnano.c - NanoApps RAW_SURFACE host for PocketJS MicroTS apps on the
 * iPod nano 7th generation (240 x 432 touch panel).
 *
 * The NanoApps runtime hands us the OS-composited XRGB8888 framebuffer and a
 * ~60 Hz heartbeat with the current touch point. The Rust library
 * (libpocketjs_nano7g.a, programs/nano7g) renders the app into that
 * framebuffer. This file owns memory, the clock and the menu:
 *
 *   - one OS heap block for the whole Rust heap, registered as the app's aux
 *     block so the resident frees it when the app unloads (Home, app switch),
 *     even though raw surface apps get no quit callback;
 *   - one Runtime tick per 1/30 s of wall time (the profile cadence), at
 *     most one per heartbeat; a tap shorter than a tick is still delivered;
 *   - one guarded tick at a time: a Rust panic long-jumps back here, the
 *     app shows why and stops ticking (Home still exits);
 *   - boot (Runtime::new, mount) needs ~19 KB of stack and the first layout
 *     of a big sample ~13 KB, more than the OS task stack is known to give
 *     (a game port ran ~11 KB deep), so the Rust core (boot and every
 *     frame) runs on a private 48 KB stack carved from the top of the heap
 *     block.
 *     Apps/Data/PocketJS/no_private_stack.txt on the iPod turns this off
 *     (everything then runs on the OS stack);
 *   - a library holding several apps opens with a menu; the app's menu key
 *     stops it (everything it allocated is dropped) and returns here;
 *   - volume buttons as Up/Down (direct GPIO reads, no PMU traffic), and the
 *     accelerometer sample for apps that use motion.
 *
 * No audio, no network. The only file it writes is its log,
 * /Apps/Data/PocketJS/logs/<key>.txt. Every breadcrumb goes to that file
 * and to the resident trace ring, which the resident saves as
 * /Apps/Startup/lasttrace.bin on the next normal reboot (both can be read in
 * Disk Mode). Every 10 s of a running app: PJFPS (ticks per second x10,
 * slowest tick in us) and, for motion apps, PJACCXY / PJACCZ (the raw
 * accelerometer sample); PJEND (ticks, ms) when the app returns to the menu.
 */
#include "hb_raw_surface.h"
#include "hb_sdk.h"
#include "hb_heap.h"
#include "hb_shared.h"

#ifndef POCKETNANO_TITLE
#define POCKETNANO_TITLE "PocketJS"
#endif
/* What the OS keeps after the app's block is taken. A probe on a full Home
 * screen reads about 7.0 MB free with a 4.0 MB largest block, and the resident has
 * already placed the app image (1 to 2.2 MB) by the time the app starts. */
#ifndef POCKETNANO_OS_KEEP_LARGEST
#define POCKETNANO_OS_KEEP_LARGEST (1024u << 10)
#endif
#ifndef POCKETNANO_OS_KEEP_FREE
#define POCKETNANO_OS_KEEP_FREE (2048u << 10)
#endif
/* Private stack for the Rust core (boot and every frame), carved from the
 * top of the heap block. The first full layout of a big sample goes past
 * 13 KB, more than the about 12 KB the OS gives an app task. */
#ifndef POCKETNANO_BOOT_STACK
#define POCKETNANO_BOOT_STACK (48u << 10)
#endif
#define PN_STACK_FILL 0x5354414bu   /* 'STAK' */
/* Present on the volume: run on the OS stack instead (A/B test on hardware). */
#define PN_NO_STACK_FLAG "/Apps/Data/PocketJS/no_private_stack.txt"
/* One Runtime tick per profile cadence (30 Hz). */
#define PN_PERIOD_US 33333u
#define PN_EARLY_US 3000u

#define PN_W 240
#define PN_H 432
#define PN_MAX_REGIONS 8
#define PN_MENU_TOP 72
#define PN_MENU_ROW 46
#define PN_MENU_END 432


/* PocketJS button bits (pocket-spec btn). */
#define PN_BTN_UP   0x0010u
#define PN_BTN_DOWN 0x0040u

extern uint32_t pocketnano_count(void);
extern const char *pocketnano_title(uint32_t index);
extern uint32_t pocketnano_heap_need(uint32_t index);
extern void pocketnano_start(void *heap, uint32_t length, uint32_t *framebuffer, uint32_t index, int menu);
extern int pocketnano_frame(uint32_t buttons, int x, int y, int down, const int32_t *accel,
                            uint32_t now_us, int32_t *rects);
extern void pocketnano_fingers(const int32_t *fingers, int n);
extern int pocketnano_wants_menu(void);
extern int pocketnano_motion(void);
extern uint32_t pocketnano_heap_peak(void);
extern uint32_t pocketnano_heap_used(void);
extern uint32_t pocketnano_shape_bytes(void);
extern uint32_t pocketnano_stop(void);

/* The Rust core is built with panic=abort; nothing unwinds. */
void __aeabi_unwind_cpp_pr0(void) {}
void __aeabi_unwind_cpp_pr1(void) {}
void __aeabi_unwind_cpp_pr2(void) {}

enum { PN_MENU, PN_BOOT, PN_RUN, PN_FAILED, PN_NOMEM };

static uint32_t *s_fb;
static int s_state;
static void *s_heap;
static uint32_t s_heap_len;
static void *s_jump[5];          /* __builtin_setjmp buffer */
static uint32_t s_fail_code, s_fail_line;
static int s_lean;                 /* this block is smaller than asked */
static uint32_t s_need, s_seen_largest, s_seen_free;
static char s_fail_text[256];
static uint32_t s_frames, s_trace_peak, s_slowest_us;
static uint32_t *s_stack_lo, *s_stack_hi;
static uint32_t s_stack_len = POCKETNANO_BOOT_STACK;
static int s_boot_stack;         /* 1: run the core on the private stack */
static uint32_t s_count, s_index;
static int s_menu_hit, s_wait_release;
static uint32_t s_next_us;
static int s_ticked;
static hb_spoint_t s_down_at;    /* where a touch went down since the last tick */
static int s_down_seen;
#define PN_LOG_US 10000000u      /* one PJFPS line per 10 s */
static uint32_t s_win_start, s_win_ticks, s_win_slowest, s_run_start, s_run_ticks;
static int32_t s_accel[3];
static uint32_t s_fingers_max;   /* most fingers seen at once this run (PJFING) */

static char *put_s(char *o, const char *s) { while (*s) *o++ = *s++; *o = 0; return o; }
static char *put_u(char *o, uint32_t u)
{
    char t[12];
    int n = 0;
    do { t[n++] = (char)('0' + (u % 10u)); u /= 10u; } while (u);
    while (n) *o++ = t[--n];
    *o = 0;
    return o;
}

/* ---- The log file ----
 *
 * Every breadcrumb also goes to a text file on the iPod, so the log survives
 * going straight to Disk Mode (the trace ring reaches lasttrace.bin only
 * after a normal reboot to the Home screen). The lines are held here and
 * the whole file is rewritten with hb_fs_write: after the app's first
 * frame, every 20 s while it runs, when it returns to the menu and when it
 * stops on an error screen.
 * The run before is kept as <key>-prev.txt. Lines: "ms TAG v1 v2" in
 * decimal. */
#ifndef POCKETNANO_KEY
#define POCKETNANO_KEY "pocketjs"
#endif
#define PN_LOG_ROOT "/Apps/Data/PocketJS"
#define PN_LOG_DIR PN_LOG_ROOT "/logs"
#define PN_LOG_FILE PN_LOG_DIR "/" POCKETNANO_KEY ".txt"
#define PN_LOG_PREV PN_LOG_DIR "/" POCKETNANO_KEY "-prev.txt"
#define PN_LOG_BYTES (12u << 10)
#define PN_LOG_KEEP 2048u           /* the start of a run is never dropped */
/* Routine lines (PJFPS, PJSLOW) reach the file every 30 s: each write of
 * the 12 KB file is a FAT write that stalls the frame it lands in
 * (a 5 s flush landed under an app's recurring 500 ms ticks).
 * A save, a failure, the end of a run and a memory peak go out at once. */
#define PN_FLUSH_US 30000000u
static char s_log[PN_LOG_BYTES] __attribute__((aligned(32)));
static uint32_t s_log_len, s_log_t0, s_log_flush_at, s_log_fails, s_log_write_us;
static int s_log_dirty, s_log_on, s_log_soon;

/* Ask for the log file to be written at the end of this frame. */
void pocketnano_log_soon(void) { s_log_soon = 1; }

static void log_append(const char *line, uint32_t n)
{
    uint32_t i;
    if (!s_log_on)
        return;
    if (s_log_len + n > PN_LOG_BYTES) {
        /* Full: drop the oldest lines after the first PN_LOG_KEEP bytes. */
        uint32_t cut = PN_LOG_KEEP + (PN_LOG_BYTES - PN_LOG_KEEP) / 2;
        while (cut < s_log_len && s_log[cut - 1] != '\n') cut++;
        for (i = 0; cut + i < s_log_len; i++)
            s_log[PN_LOG_KEEP + i] = s_log[cut + i];
        s_log_len = PN_LOG_KEEP + i;
        while (s_log_len > 0 && s_log[s_log_len - 1] != '\n') s_log_len--;
    }
    if (s_log_len + n > PN_LOG_BYTES)
        return;
    for (i = 0; i < n; i++)
        s_log[s_log_len++] = line[i];
    s_log_dirty = 1;
}

static char *put_u(char *o, uint32_t u);
static char *put_dec(char *o, uint32_t u) { return put_u(o, u); }

static void log_line(const char *tag, uint32_t v1, uint32_t v2)
{
    char line[64], *o = line;
    const char *t = tag;
    o = put_dec(o, (hb_time_uptime_us() - s_log_t0) / 1000u);
    *o++ = ' ';
    while (*t && o < line + 20) *o++ = *t++;
    *o++ = ' ';
    o = put_dec(o, v1);
    *o++ = ' ';
    o = put_dec(o, v2);
    *o++ = '\n';
    log_append(line, (uint32_t)(o - line));
}

/* A breadcrumb: the trace ring and the log file. */
void pocketnano_log(const char *tag, uint32_t v1, uint32_t v2)
{
    hb_trace_log(tag, v1, v2);
    log_line(tag, v1, v2);
}

/* The log file only (raw touch samples: too many for the 256-entry ring). */
static void pn_log_raw(const char *tag, uint32_t v1, uint32_t v2)
{
    log_line(tag, v1, v2);
}

static void log_flush(void)
{
    if (!s_log_on || !s_log_dirty)
        return;
    s_log_flush_at = hb_time_uptime_us();
    s_log_soon = 0;
    if (hb_fs_write(PN_LOG_FILE, s_log, s_log_len)) {
        s_log_dirty = 0;
        s_log_write_us = hb_time_uptime_us() - s_log_flush_at;
    } else if (++s_log_fails >= 3) {
        s_log_on = 0;           /* no folder, full volume: stop trying */
        hb_trace_log("PJLOGNO", s_log_fails, s_log_len);
    }
}

/* At launch: keep the last run's file as -prev, start this run's. */
static void log_open(void)
{
    static const char head[] = "# " POCKETNANO_TITLE " log: ms TAG v1 v2\n";
    uint32_t i;
    s_log_t0 = hb_time_uptime_us();
    s_log_len = 0;
    s_log_dirty = 0;
    s_log_fails = 0;
    s_log_on = 1;
    hb_fs_mkdir(PN_LOG_ROOT);
    hb_fs_mkdir(PN_LOG_DIR);
    if (hb_fs_exists(PN_LOG_FILE)) {
        /* Whole sectors only, so the read stays inside the buffer. */
        uint32_t size = hb_fs_size(PN_LOG_FILE), got;
        uint32_t max = (PN_LOG_BYTES - 512u) & ~511u;
        got = hb_fs_read(PN_LOG_FILE, s_log, max);
        if (got > size)
            got = size;
        if (got)
            hb_fs_write(PN_LOG_PREV, s_log, got);
    }
    for (i = 0; head[i]; i++) {}
    log_append(head, i);
}

static void text(int x, int y, const char *str, int scale, uint32_t fg)
{
    fg |= 0xff000000u;
    for (; *str; str++, x += 8 * scale) {
        const uint8_t *g = hb_font8x8_glyph(*str);
        int r, c;
        for (r = 0; r < 8; r++)
            for (c = 0; c < 8; c++)
                if (g[r] & (0x80 >> c))
                    hb_raw_fill_rect(x + c * scale, y + r * scale, scale, scale, fg);
    }
}

static void screen(const char *title, const char *line1, const char *line2, uint32_t bg)
{
    hb_raw_fill(bg);
    text(12, 16, POCKETNANO_TITLE, 2, 0xffffff);
    text(12, 60, title, 1, 0xffffff);
    if (line1) text(12, 80, line1, 1, 0xe2e8f0);
    if (line2) text(12, 96, line2, 1, 0xe2e8f0);
    text(12, PN_H - 24, "HOME TO EXIT", 1, 0xcbd5e1);
}

/* Run fn() with sp at top rounded down to 8 bytes (the AAPCS alignment;
 * an unaligned top broke every op with arguments), then restore the
 * caller's sp. r4 holds the old sp across the call (callee-saved). An IRQ
 * taken meanwhile pushes onto the private stack, which is ordinary RAM with
 * room to spare. */
__attribute__((naked, noinline))
static void on_stack(void (*fn)(void), void *top)
{
    __asm__ volatile(
        "push {r4, lr}\n"
        "mov r4, sp\n"
        "bic r1, r1, #7\n"
        "mov sp, r1\n"
        "blx r0\n"
        "mov sp, r4\n"
        "pop {r4, pc}\n");
}

static uint32_t stack_used(void)
{
    uint32_t *p = s_stack_lo;
    while (p < s_stack_hi && *p == PN_STACK_FILL) p++;
    return (uint32_t)((char *)s_stack_hi - (char *)p);
}

static int stack_guard_ok(void)
{
    uint32_t i;
    for (i = 0; i < 64; i++)
        if (s_stack_lo[i] != PN_STACK_FILL)
            return 0;
    return 1;
}

static void boot(void)
{
    int menu = s_count > 1;
    pocketnano_start(s_heap, s_heap_len, s_fb, s_index, menu);
}

/* Called by the Rust panic handler. Never returns into Rust. */
__attribute__((noreturn, noinline))
void pocketnano_fail(uint32_t code, uint32_t line)
{
    s_fail_code = code;
    s_fail_line = line;
    __builtin_longjmp(s_jump, 1);
}

/* A Rust panic with its message and file (OUT OF MEMORY: 1024
 * BYTES MORE (alloc.rs:573)), keeping the line for PJFAIL. */
__attribute__((noreturn, noinline))
void pocketnano_fail_msg(uint32_t code, uint32_t line, const char *t, uint32_t n)
{
    uint32_t i;
    if (n > sizeof s_fail_text - 1)
        n = sizeof s_fail_text - 1;
    for (i = 0; i < n; i++) {
        char c = t[i];
        if (c >= 'a' && c <= 'z') c = (char)(c - 32);
        s_fail_text[i] = (c < 32 || c > 126) ? ' ' : c;
    }
    s_fail_text[n] = 0;
    pocketnano_fail(code, line);
}

static void show_failure(void)
{
    char a[40], b[40], *o;
    pocketnano_log("PJFAIL", s_fail_code, s_fail_line);
    pocketnano_log("PJFAILM", pocketnano_heap_peak(), s_heap_len);
    if (s_fail_text[0]) {
        /* The message itself, as a comment line (after the app's name). */
        char line[sizeof s_fail_text + 64], *o = put_s(line, "# fail: ");
        o = put_s(o, pocketnano_title(s_index));
        o = put_s(o, ": ");
        o = put_s(o, s_fail_text);
        *o++ = '\n';
        log_append(line, (uint32_t)(o - line));
    }
    s_wait_release = 0;
    if (s_fail_code == 1) {
        o = put_s(a, "PANIC AT LINE ");
        put_u(o, s_fail_line);
    } else {
        o = put_s(a, "ERROR ");
        put_u(o, s_fail_code);
    }
    o = put_s(b, "HEAP PEAK ");
    o = put_u(o, pocketnano_heap_peak() / 1024u);
    o = put_s(o, "K OF ");
    o = put_u(o, s_heap_len / 1024u);
    put_s(o, "K");
    {
        /* Which app stopped, in its own words (MOTION LAB STOPPED). */
        char title[40], *t = title;
        const char *name = pocketnano_title(s_index);
        uint32_t k;
        for (k = 0; name && name[k] && k < 26; k++) {
            char c = name[k];
            *t++ = (c >= 'a' && c <= 'z') ? (char)(c - 32) : c;
        }
        put_s(t, " STOPPED");
        screen(title, a, b, 0x7f1d1d);
    }
    log_flush();
    if (s_fail_text[0]) {
        /* 28 columns a line, up to 18 lines (the message, then where it was thrown). */
        char line[29];
        uint32_t at = 0, row, k;
        for (row = 0; row < 18 && s_fail_text[at]; row++) {
            for (k = 0; k < 28 && s_fail_text[at]; k++) line[k] = s_fail_text[at++];
            line[k] = 0;
            text(12, 120 + (int)row * 14, line, 1, 0xfecaca);
        }
    }
}

#define PN_LEAN_CUT (640u << 10)   /* at most this much under the full block */
#define PN_LEAN_SLACK (16u << 10)  /* left in the OS block for its own use */
#define PN_LEAN_KEEP_FREE (1536u << 10)

static void drop_heap(void)
{
    if (HB_APP_AUX_BLOCK) {
        hb_os_free(HB_APP_AUX_BLOCK);
        HB_APP_AUX_BLOCK = 0;
    }
    s_heap = 0;
    s_heap_len = 0;
}

/* One OS block for app `index`: exactly the heap it needs (measured ARM peak
 * plus margin) plus the private stack. Taken only if the OS still has at
 * least POCKETNANO_OS_KEEP_LARGEST in one block and POCKETNANO_OS_KEEP_FREE
 * in all afterwards; checked after the allocation, because the block may
 * come from somewhere other than the largest one. */
static int grab_heap(uint32_t index)
{
    uint32_t want;
    /* A cached relaunch keeps the last run's block registered: free it. */
    drop_heap();
    s_stack_len = POCKETNANO_BOOT_STACK;
    want = (pocketnano_heap_need(index) + s_stack_len + 4095u) & ~4095u;
    s_need = want;
    s_seen_largest = hb_os_heap_largest();
    s_seen_free = hb_os_heap_free();
    s_lean = 0;
    if (s_seen_largest < want) {
        /* Lean mode: music or Bluetooth headphones split the OS's
         * 4 MB block (2048 KB largest on the iPod, and neither pause nor stop
         * gives it back). The heap figures carry a 256 to 512 KB margin over
         * the measured peak, so take what there is, down to PN_LEAN_CUT
         * below the full figure. The private stack keeps its size. The app
         * may still run out later: then its red screen says OUT OF MEMORY. */
        uint32_t floor_ = want > PN_LEAN_CUT ? want - PN_LEAN_CUT : want;
        uint32_t room = s_seen_largest > PN_LEAN_SLACK ? (s_seen_largest - PN_LEAN_SLACK) & ~4095u : 0;
        /* and leave the OS PN_LEAN_KEEP_FREE in all (the usual 2 MB less
         * 512 KB: with music on, its buffers are already allocated). */
        if (s_seen_free < PN_LEAN_KEEP_FREE + (64u << 10))
            return 0;
        if (room > s_seen_free - PN_LEAN_KEEP_FREE)
            room = (s_seen_free - PN_LEAN_KEEP_FREE) & ~4095u;
        if (room < floor_ || room <= s_stack_len + (256u << 10))
            return 0;
        want = room;
        s_lean = 1;
    }
    s_heap = hb_os_alloc(want);
    if (!s_heap)
        return 0;
    HB_APP_AUX_BLOCK = s_heap;
    /* Lean mode leaves the OS half the usual largest block (512 KB) and
     * 1.5 MB in all: its own allocations are small while a raw-surface app
     * runs. */
    if (hb_os_heap_largest() < (s_lean ? POCKETNANO_OS_KEEP_LARGEST / 2 : POCKETNANO_OS_KEEP_LARGEST)
        || hb_os_heap_free() < (s_lean ? PN_LEAN_KEEP_FREE : POCKETNANO_OS_KEEP_FREE)) {
        pocketnano_log("PJTIGHT", hb_os_heap_free(), hb_os_heap_largest());
        drop_heap();
        return 0;
    }
    /* The private stack is the last POCKETNANO_BOOT_STACK bytes of the
     * block; the Rust heap gets the rest.
     *
     * The OS allocator only promises 4-byte alignment. A block 4 bytes past
     * an 8-byte boundary (which one the OS hands out depends on what ran
     * since boot) gives a private stack top that is not 8-byte aligned,
     * against the AAPCS, and 8-byte values on that stack end up misaligned.
     * The top is rounded down to 16 bytes; on_stack rounds again. */
    s_heap_len = want - s_stack_len;
    s_stack_lo = (uint32_t *)((char *)s_heap + s_heap_len);
    s_stack_hi = (uint32_t *)(((uintptr_t)s_heap + want) & ~(uintptr_t)15u);
    if (s_lean)
        pocketnano_log("PJLEAN", want, s_need);
    pocketnano_log("PJHEAP", want, s_seen_largest);
    pocketnano_log("PJOS", hb_os_heap_free(), hb_os_heap_largest());
    /* The block's and the stack top's offsets past 16 bytes (4 or 12
     * on the block is the case to watch; the top is always 0). */
    pocketnano_log("PJALIGN", (uint32_t)(uintptr_t)s_heap & 15u, (uint32_t)(uintptr_t)s_stack_hi & 15u);
    return 1;
}

static void no_memory(void)
{
    char a[40], b[40], *o;
    o = put_s(a, "NEEDS ");
    o = put_u(o, s_need / 1024u);
    put_s(o, "K IN ONE BLOCK");
    o = put_s(b, "FREE ");
    o = put_u(o, s_seen_free / 1024u);
    o = put_s(o, "K, LARGEST ");
    o = put_u(o, s_seen_largest / 1024u);
    put_s(o, "K");
    pocketnano_log("PJNOMEM", s_need, s_seen_largest);
    log_flush();
    screen("NOT ENOUGH MEMORY", a, b, 0x7f1d1d);
    if (s_count > 1)
        text(12, 120, "TAP FOR THE APP LIST", 1, 0xffffff);
    if (s_seen_largest < (3072u << 10)) {
        /* The usual cause, and what helps. */
        text(12, 150, "MUSIC OR BLUETOOTH HOLDS THE", 1, 0xfecaca);
        text(12, 164, "BIG BLOCK. PAUSE DOES NOT FREE", 1, 0xfecaca);
        text(12, 178, "IT. DISCONNECT THE HEADPHONES,", 1, 0xfecaca);
        text(12, 192, "OR REBOOT WITHOUT MUSIC", 1, 0xfecaca);
        text(12, 206, "(HOME+SLEEP), THEN TRY AGAIN.", 1, 0xfecaca);
    }
}

/* Rows are 46 px while they fit; a longer list shares the screen (40 px for 9). */
static int menu_pitch(void)
{
    if (s_count * PN_MENU_ROW + PN_MENU_TOP <= PN_MENU_END)
        return PN_MENU_ROW;
    return (PN_MENU_END - PN_MENU_TOP) / (int)s_count;
}

static void draw_menu(void)
{
    uint32_t i;
    hb_raw_fill(0x0f172a);
    text(12, 16, POCKETNANO_TITLE, 2, 0xffffff);
    text(12, 44, "TAP AN APP. HOME TO EXIT", 1, 0x94a3b8);
    int pitch = menu_pitch(), h = pitch - 8;
    for (i = 0; i < s_count; i++) {
        int y = PN_MENU_TOP + (int)i * pitch;
        hb_raw_fill_rect(12, y, PN_W - 24, h, 0x1e293b);
        hb_raw_fill_rect(12, y, 4, h, 0x0ea5e9);
        const char *t = pocketnano_title(i);
        uint32_t n = 0;
        while (t[n]) n++;
        if (n * 16u <= (uint32_t)(PN_W - 40))
            text(26, y + (h - 16) / 2, t, 2, 0xf1f5f9);
        else
            text(26, y + (h - 8) / 2, t, 1, 0xf1f5f9);   /* long titles: small type */
    }
}

static int menu_row(const hb_spoint_t *t)
{
    int row, pitch = menu_pitch();
    if (t->x < 12 || t->x >= PN_W - 12 || t->y < PN_MENU_TOP)
        return -1;
    row = (t->y - PN_MENU_TOP) / pitch;
    if (row >= (int)s_count || (t->y - PN_MENU_TOP) % pitch >= pitch - 8)
        return -1;
    return row;
}

static void open_menu(void)
{
    s_state = PN_MENU;
    s_menu_hit = -1;
    s_wait_release = 1;
    draw_menu();
}

/* Take app `index`'s block and boot it. On failure the screen says why and
 * a tap goes back to the list. */
static void start_app(uint32_t index)
{
    s_index = index;
    if (!grab_heap(index)) {
        no_memory();
        s_state = PN_NOMEM;
        s_wait_release = 1;
        return;
    }
    s_fail_text[0] = 0;
    s_fail_code = s_fail_line = 0;
    screen("LOADING", pocketnano_title(index), 0, 0x0f172a);
    s_state = PN_BOOT;
    s_ticked = 0;
    s_down_seen = 0;
}

void hb_raw_init(int w, int h)
{
    s_fb = hb_raw_fb();
    s_state = PN_FAILED;
    hb_trace_init();
    log_open();
    s_fail_text[0] = 0;
    if (w != PN_W || h != PN_H) {
        screen("UNEXPECTED SCREEN SIZE", 0, 0, 0x7f1d1d);
        return;
    }
    /* A cached relaunch keeps the last run's block registered: free it. */
    drop_heap();
    s_boot_stack = !hb_fs_exists(PN_NO_STACK_FLAG);
    s_count = pocketnano_count();
    s_index = 0;
    pocketnano_log("PJOPEN", s_count, s_boot_stack);
    log_flush();
    if (s_count > 1) {
        /* The menu needs no heap: each app's block is taken when it is
         * picked and given back when it returns to the menu. */
        open_menu();
        s_wait_release = 0;
        return;
    }
    if (!grab_heap(0)) {
        no_memory();
        return;
    }
    screen("LOADING", 0, 0, 0x0f172a);
    s_state = PN_BOOT;
}

static uint32_t buttons(void)
{
    uint32_t b = 0;
    if (hb_button_pressed(HB_BTN_VOL_UP)) b |= PN_BTN_UP;
    if (hb_button_pressed(HB_BTN_VOL_DOWN)) b |= PN_BTN_DOWN;
    return b;
}

/* ---- The other fingers (multi-touch) ----
 *
 * The OS keeps one small queue per finger (8 heads, 0x18 bytes apart, the
 * SDK's hb_touch_poll_multi layout); its own touch task consumes them too,
 * so a sample can be there for one heartbeat and gone the next. On the
 * iPod a second finger showed up for a split second only. So
 * this does not trust one snapshot a frame:
 *
 *   - every queued sample is read (oldest first), not only the newest, and
 *     the newest of each queue is remembered, so a sample is used once and
 *     a stale one left behind is not taken for a new touch;
 *   - a contact (queue, OS touch id) lives until its queue says it lifted,
 *     or it has had no new sample for PN_TRACK_HOLD_US while its queue no
 *     longer shows it; all contacts end when the resident's point lifts
 *     (that point decides when a touch starts and ends);
 *   - which status means "lifted" is learned from the first queue when the
 *     resident's point lifts (the SDK headers disagree: 1, or 2), and logged
 *     once as PJTUP;
 *   - the resident's own finger is left out: the contact nearest its point
 *     (and any other within PN_TRACK_SAME px of it).
 *
 * Raw samples go to the log file as PJTRAW lines (queue, status, id, x, y;
 * at most PN_TRAW_MAX per app run) and every 10 s a PJTOUCH summary goes to
 * the trace ring, so the next hardware test shows what the panel sent. */
#define PN_TOUCH_BASE 0x089a5298u
#define PN_TOUCH_STRIDE 0x18u
#define PN_TOUCH_LISTS 8
#define PN_TRACK 8
#define PN_TRACK_HOLD_US 600000u
#define PN_TRACK_SAME 24
#define PN_TRAW_MAX 60u

typedef struct {
    uint8_t live, list, status;
    uint16_t id;
    int16_t x, y;
    uint32_t seen_us;
} pn_track_t;

static pn_track_t s_track[PN_TRACK];
static uint32_t s_q_node[PN_TOUCH_LISTS], s_q_sig[PN_TOUCH_LISTS];
/* touch-snapshot: a lifted finger's status. No longer learned: the iPod logs
 * (3 Nov, pj-touch-diag) show land 0, move 2, lift 1 on every queue, the rule
 * the launcher latch and Mario 64 use. Learning it from the first lift could
 * pick a wrong sample, and the value outlived the sub-app that learned it. */
static int s_up_status = 1;
static int s_was_down, s_lift_frames;
static uint32_t s_down_mask;     /* statuses the first queue sent during this stroke */
static uint32_t s_traw_lines;
/* Diagnostic (pj-touch-diag): why contacts ended (PJTKILL), and the raw
 * queues in the first PN_TD_MAX frames that hold a second finger (PJTQ, one
 * line per non-empty queue) with what reached the app (PJTF). */
static uint32_t s_tk_status, s_tk_ended, s_tk_hold, s_tk_mb, s_tk_lines;
static uint32_t s_td_frames;
static int s_td_this, s_td_any;
#define PN_TD_MAX 12u
/* PJTOUCH window: queues that sent samples, statuses seen, most extra
 * contacts at once, samples on queues 1 to 7, distinct ids on queue 0. */
static uint32_t s_tw_lists, s_tw_status, s_tw_extra, s_tw_samples, s_tw_ids;
static uint16_t s_tw_last_id0 = 0xffff;

static int pn_ram(uint32_t a) { return a >= 0x08000000u && a < 0x10000000u; }

static void pn_log_raw(const char *tag, uint32_t v1, uint32_t v2);

static pn_track_t *track_find(uint32_t list, uint32_t id)
{
    int i;
    for (i = 0; i < PN_TRACK; i++)
        if (s_track[i].live && s_track[i].list == list && s_track[i].id == (uint16_t)id)
            return &s_track[i];
    return 0;
}

static void track_sample(uint32_t list, uint32_t id, uint32_t status, int x, int y, uint32_t now)
{
    pn_track_t *t = track_find(list, id);
    s_tw_lists |= 1u << list;
    s_tw_status |= 1u << (status & 7);
    if (list) {
        s_tw_samples++;
    } else if ((uint16_t)id != s_tw_last_id0) {
        s_tw_last_id0 = (uint16_t)id;
        s_tw_ids++;
    }
    if ((list || !t) && s_traw_lines < PN_TRAW_MAX) {
        s_traw_lines++;
        pn_log_raw("PJTRAW", list << 24 | (status & 0xffu) << 16 | (id & 0xffffu),
                   (uint32_t)(x & 0xffff) << 16 | (uint32_t)(y & 0xffff));
    }
    if (s_up_status >= 0 && (int)status == s_up_status) {
        if (t) {
            s_tk_status += t->live;
            t->live = 0;
        }
        return;
    }
    if (!t) {
        int i;
        for (i = 0; i < PN_TRACK && s_track[i].live; i++) {}
        if (i == PN_TRACK)
            return;
        t = &s_track[i];
        t->live = 1;
        t->list = (uint8_t)list;
        t->id = (uint16_t)id;
    }
    t->status = (uint8_t)status;
    t->x = (int16_t)x;
    t->y = (int16_t)y;
    t->seen_us = now;
}

/* Read every queue: new samples update the contacts; returns the queues'
 * newest statuses (one byte each, 0xff for empty) in present[]. */
static uint8_t s_q_stream[PN_TOUCH_LISTS], s_q_ended[PN_TOUCH_LISTS];
static uint32_t s_q_last_id[PN_TOUCH_LISTS], s_q_last_xy[PN_TOUCH_LISTS];
static uint32_t s_fed_sig[PN_TOUCH_LISTS];   /* the last sample given to track_sample, per queue */
static uint32_t s_src_queue, s_src_snap;      /* second-finger samples: from a queue poll, from the snapshot */

static uint32_t pn_sig(uint32_t id, uint32_t st, int32_t x, int32_t y)
{
    return id * 2654435761u ^ st << 24 ^ (uint32_t)(x & 0xfff) << 12 ^ (uint32_t)(y & 0xfff);
}

/* touch-snapshot: the launcher copies every queue's newest sample at each touch
 * event, before the OS drains the queues, into a block right after hb_shared
 * (nanoapps/system/silver_resident_na/touch_latch.h, hb_touch_snap_t). Polling
 * the queues from a frame races that drain: in the 3 Nov logs whole Gestures
 * runs saw no queue sample at all (no PJTRAW, no second finger) while others saw
 * one every frame. Older launchers have no snapshot (magic differs): then only
 * the queue poll runs, as before. */
#define PN_SNAP_MAGIC 0x504e5354u
typedef struct {
    uint32_t magic;
    volatile uint32_t seq;
    volatile int32_t finger[PN_TOUCH_LISTS][4];   /* id, status (0xff: empty), x, y */
} pn_snap_t;
static uint32_t s_snap_seq;

static volatile pn_snap_t *pn_snap(void)
{
    volatile pn_snap_t *sp;
    if (!hb_shared)
        return 0;
    sp = (volatile pn_snap_t *)((char *)hb_shared + sizeof(hb_shared_t));
    return sp->magic == PN_SNAP_MAGIC ? sp : 0;
}

static void track_sample(uint32_t list, uint32_t id, uint32_t status, int x, int y, uint32_t now);

/* After the queue poll: feed each queue's snapshot sample once (the same
 * sample read from the queue is not fed twice), and let it count as present. */
static void read_snapshot(uint32_t now, uint8_t present_status[PN_TOUCH_LISTS],
                          uint16_t present_id[PN_TOUCH_LISTS])
{
    volatile pn_snap_t *sp = pn_snap();
    uint32_t q, seq;
    if (!sp)
        return;
    seq = sp->seq;
    if (seq == s_snap_seq)
        return;
    s_snap_seq = seq;
    for (q = 0; q < PN_TOUCH_LISTS; q++) {
        uint32_t id = (uint32_t)sp->finger[q][0], st = (uint32_t)sp->finger[q][1] & 0xffu, sig;
        int32_t x = sp->finger[q][2], y = sp->finger[q][3];
        if (st == 0xffu)
            continue;
        s_q_ended[q] = 0;
        if (present_status[q] == 0xff) {
            present_status[q] = (uint8_t)st;
            present_id[q] = (uint16_t)id;
        }
        sig = pn_sig(id, st, x, y);
        if (sig == s_fed_sig[q])
            continue;
        s_fed_sig[q] = sig;
        if (q)
            s_src_snap++;
        track_sample(q, id, st, (int16_t)x, (int16_t)y, now);
    }
}

static void read_queues(uint32_t now, int learn, uint8_t present_status[PN_TOUCH_LISTS],
                        uint16_t present_id[PN_TOUCH_LISTS])
{
    uint32_t q;
    for (q = 0; q < PN_TOUCH_LISTS; q++) {
        volatile uint32_t *head = (volatile uint32_t *)(PN_TOUCH_BASE + q * PN_TOUCH_STRIDE);
        uint32_t nodes[16], sigs[16];
        uint32_t end = head[4], node, n = 0, i, from = 0;
        present_status[q] = 0xff;
        s_q_ended[q] = 0;
        if (head[5] == 0 || !pn_ram(end)) {
            /* A streaming queue (it repeats a still finger's sample every
             * frame) that is now empty: that finger lifted, no need to
             * wait PN_TRACK_HOLD_US. A sparse queue (samples only on
             * change) never repeats, so its emptiness means nothing. */
            s_q_ended[q] = s_q_stream[q];
            continue;
        }
        node = *(volatile uint32_t *)end;
        while (node != end && pn_ram(node) && n < 16) {
            volatile int32_t *v = (volatile int32_t *)(node + 8);
            uint8_t st = *((volatile uint8_t *)(node + 8) + 4);
            nodes[n] = node;
            sigs[n] = pn_sig((uint32_t)v[0], st, v[2], v[3]);
            n++;
            node = *(volatile uint32_t *)node;
        }
        if (!n) {
            s_q_ended[q] = s_q_stream[q];
            continue;
        }
        for (i = 0; i < n; i++)
            if (nodes[i] == s_q_node[q] && sigs[i] == s_q_sig[q])
                from = i + 1;
        if (from < n && from > 0) {
            volatile int32_t *a = (volatile int32_t *)(nodes[from - 1] + 8);
            volatile int32_t *b = (volatile int32_t *)(nodes[from] + 8);
            if (a[0] == b[0] && a[2] == b[2] && a[3] == b[3])
                { if (!s_q_stream[q]) pocketnano_log("PJTSTR", q, now / 1000u); s_q_stream[q] = 1; }
        } else if (from == 0 && s_q_node[q] && nodes[0] != s_q_node[q]) {
            volatile int32_t *b = (volatile int32_t *)(nodes[n - 1] + 8);
            if ((uint32_t)b[0] == s_q_last_id[q] && (uint32_t)(b[2] << 16 | (b[3] & 0xffff)) == s_q_last_xy[q])
                { if (!s_q_stream[q]) pocketnano_log("PJTSTR", q, now / 1000u); s_q_stream[q] = 1; }   /* a fresh node with the same sample */
        }
        for (i = from; i < n; i++) {
            volatile int32_t *v = (volatile int32_t *)(nodes[i] + 8);
            uint32_t st = *((volatile uint8_t *)(nodes[i] + 8) + 4);
            if (q == 0 && !learn)
                s_down_mask |= 1u << (st & 31);
            s_fed_sig[q] = sigs[i];
            if (q)
                s_src_queue++;
            track_sample(q, (uint32_t)v[0], st, (int16_t)v[2], (int16_t)v[3], now);
        }
        s_q_node[q] = nodes[n - 1];
        s_q_sig[q] = sigs[n - 1];
        {
            volatile int32_t *v = (volatile int32_t *)(nodes[n - 1] + 8);
            s_q_last_id[q] = (uint32_t)v[0];
            s_q_last_xy[q] = (uint32_t)(v[2] << 16 | (v[3] & 0xffff));
            present_status[q] = *((volatile uint8_t *)(nodes[n - 1] + 8) + 4);
            present_id[q] = (uint16_t)v[0];
        }
    }
}

static uint8_t s_present_status[PN_TOUCH_LISTS];
static uint16_t s_present_id[PN_TOUCH_LISTS];

/* pj-touch-diag: while the resident's point is down, a frame whose queues
 * hold a second finger (a sample on queue 1..7, or two ids on queue 0) is
 * logged as PJTQ lines: v1 = frame<<24 | queue<<20 | nodes<<16 | the first
 * four statuses (4 bits each, oldest first); v2 = newest id<<24 | x<<12 | y. */
static void dump_queues(void)
{
    uint32_t q, lines[PN_TOUCH_LISTS], v2s[PN_TOUCH_LISTS], nq = 0, i;
    uint32_t id0 = 0xffffffffu;
    int two = 0;
    for (q = 0; q < PN_TOUCH_LISTS; q++) {
        volatile uint32_t *head = (volatile uint32_t *)(PN_TOUCH_BASE + q * PN_TOUCH_STRIDE);
        uint32_t end = head[4], node, last = 0, n = 0, packed = 0;
        if (head[5] == 0 || !pn_ram(end))
            continue;
        node = *(volatile uint32_t *)end;
        while (node != end && pn_ram(node) && n < 16) {
            volatile int32_t *v = (volatile int32_t *)(node + 8);
            uint32_t st = *((volatile uint8_t *)(node + 8) + 4);
            if (n < 4)
                packed |= (st & 15u) << (12 - 4 * n);
            if (q == 0) {
                if (id0 == 0xffffffffu)
                    id0 = (uint32_t)v[0];
                else if ((uint32_t)v[0] != id0)
                    two = 1;
            }
            last = node;
            n++;
            node = *(volatile uint32_t *)node;
        }
        if (!n)
            continue;
        if (q)
            two = 1;
        {
            volatile int32_t *v = (volatile int32_t *)(last + 8);
            lines[nq] = q << 20 | (n & 15u) << 16 | packed;
            v2s[nq] = ((uint32_t)v[0] & 0xffu) << 24 | ((uint32_t)v[2] & 0xfffu) << 12 | ((uint32_t)v[3] & 0xfffu);
            nq++;
        }
    }
    if (!two)
        return;
    s_td_frames++;
    s_td_this = 1;
    s_td_any = 1;
    for (i = 0; i < nq; i++)
        pn_log_raw("PJTQ", s_td_frames << 24 | lines[i], v2s[i]);
}

/* touch-snapshot: each app run starts with a clean tracker and fresh
 * diagnostic budgets (these statics outlive a run). */
static void pn_touch_reset(void)
{
    uint32_t i;
    for (i = 0; i < PN_TRACK; i++)
        s_track[i].live = 0;
    for (i = 0; i < PN_TOUCH_LISTS; i++) {
        s_q_node[i] = s_q_sig[i] = s_fed_sig[i] = 0;
        s_q_stream[i] = s_q_ended[i] = 0;
    }
    s_td_frames = 0;
    s_td_any = 0;
    s_tk_status = s_tk_ended = s_tk_hold = s_tk_mb = s_tk_lines = 0;
    s_traw_lines = 0;
    s_src_queue = s_src_snap = 0;
}

/* Every frame in every state (menu and loading too): read the queues and
 * learn the lift status from the first queue just after a lift, so the
 * first chord in an app already knows it. */
static void touch_poll(const hb_spoint_t *touch)
{
    uint32_t now = hb_time_uptime_us();
    int i;
    /* Just lifted (three frames, for a late sample): the first queue's
     * newest status, if it never came while the finger was down, names
     * "lifted". */
    if (touch->down && !s_was_down)
        s_down_mask = 0;
    if (!touch->down && s_was_down)
        s_lift_frames = 3;
    s_td_this = 0;
    if (touch->down && s_td_frames < PN_TD_MAX)
        dump_queues();
    read_queues(now, !touch->down && s_lift_frames > 0, s_present_status, s_present_id);
    read_snapshot(now, s_present_status, s_present_id);
    hb_touch_drain_all();   /* every frame, up or down, as Mario 64 does: a queue nobody pops keeps old samples in front */
    if (s_lift_frames > 0 && !touch->down)
        s_lift_frames--;
    if (!touch->down && s_was_down) {
        for (i = 0; i < PN_TRACK; i++)
            s_tk_mb += s_track[i].live;
        if (s_td_any && s_tk_lines < 20u) {
            /* a stroke with a second finger ended: why its contacts ended, and
             * the lift status learned so far (-1: not yet) */
            s_tk_lines++;
            pocketnano_log("PJTKILL", s_tk_status << 16 | (s_tk_ended & 0xffffu), s_tk_hold << 16 | (s_tk_mb & 0xffffu));
            pocketnano_log("PJTUPV", (uint32_t)s_up_status, s_down_mask);
            pocketnano_log("PJTSRC", s_src_queue, s_src_snap);
            if (s_tk_lines <= 5u)
                pocketnano_log_soon();
        }
        s_td_any = 0;
    }
    s_was_down = touch->down;
    if (!touch->down)
        for (i = 0; i < PN_TRACK; i++)
            s_track[i].live = 0;
}

static void read_fingers(const hb_spoint_t *touch)
{
    int32_t out[4 * 3];
    const uint8_t *present_status = s_present_status;
    const uint16_t *present_id = s_present_id;
    uint32_t now = hb_time_uptime_us(), slots = 0;
    int i, k = 0, nearest = -1, extra = 0;
    int32_t best = 0x7fffffff;
    if (!touch->down) {
        pocketnano_fingers(out, 0);
        return;
    }
    hb_touch_drain_all();   /* keep the queues moving, as before */
    for (i = 0; i < PN_TRACK; i++) {
        pn_track_t *t = &s_track[i];
        int32_t dx, dy, d;
        if (!t->live)
            continue;
        if (s_q_ended[t->list] && t->list != 0) {
            s_tk_ended++;
            t->live = 0;
            continue;
        }
        if (now - t->seen_us > PN_TRACK_HOLD_US
            && !(present_status[t->list] != 0xff && present_id[t->list] == t->id
                 && (int)present_status[t->list] != s_up_status)) {
            s_tk_hold++;
            t->live = 0;
            continue;
        }
        dx = t->x - touch->x;
        dy = t->y - touch->y;
        d = dx * dx + dy * dy;
        if (d < best) {
            best = d;
            nearest = i;
        }
    }
    for (i = 0; i < PN_TRACK && k < 4; i++) {
        pn_track_t *t = &s_track[i];
        int32_t dx, dy, j, dup = 0;
        if (!t->live || i == nearest)
            continue;
        dx = t->x - touch->x;
        dy = t->y - touch->y;
        if (dx * dx + dy * dy < PN_TRACK_SAME * PN_TRACK_SAME)
            continue;
        /* The same finger in two queues: keep the first. */
        for (j = 0; j < k; j++) {
            int32_t ex = out[j * 3 + 1] - t->x, ey = out[j * 3 + 2] - t->y;
            if (ex * ex + ey * ey < PN_TRACK_SAME * PN_TRACK_SAME)
                dup = 1;
        }
        if (dup)
            continue;
        out[k * 3] = i;
        out[k * 3 + 1] = t->x;
        out[k * 3 + 2] = t->y;
        slots |= 1u << i;
        k++;
    }
    extra = k;
    if ((uint32_t)extra > s_tw_extra)
        s_tw_extra = (uint32_t)extra;
    if ((uint32_t)(k + 1) > s_fingers_max) {
        s_fingers_max = (uint32_t)(k + 1);
        pocketnano_log("PJFING", (uint32_t)(k + 1), slots << 1 | 1u);
    }
    if (s_td_this) {
        int live = 0;
        for (i = 0; i < PN_TRACK; i++)
            live += s_track[i].live;
        pn_log_raw("PJTF", s_td_frames << 24 | (uint32_t)live << 8 | (uint32_t)k,
                   ((uint32_t)touch->x & 0xfffu) << 12 | ((uint32_t)touch->y & 0xfffu));
    }
    pocketnano_fingers(out, k);
}

/* Every 10 s with PJFPS, if any queue sent samples: what the panel did. */
static void touch_summary(void)
{
    if (!s_tw_lists)
        return;
    pocketnano_log("PJTOUCH", s_tw_lists | (s_tw_status & 0xffu) << 8 | (s_tw_extra & 0xffu) << 16,
                   (s_tw_samples & 0xffffu) | (s_tw_ids > 0xffffu ? 0xffffu : s_tw_ids) << 16);
    s_tw_lists = s_tw_status = s_tw_extra = s_tw_samples = s_tw_ids = 0;
}

static void opaque(const int32_t *rects, int n)
{
    int i, x, y;
    for (i = 0; i < n; i++) {
        int x0 = rects[i * 4], y0 = rects[i * 4 + 1];
        int x1 = x0 + rects[i * 4 + 2], y1 = y0 + rects[i * 4 + 3];
        if (x0 < 0) x0 = 0;
        if (y0 < 0) y0 = 0;
        if (x1 > PN_W) x1 = PN_W;
        if (y1 > PN_H) y1 = PN_H;
        for (y = y0; y < y1; y++) {
            uint32_t *row = s_fb + y * PN_W;
            for (x = x0; x < x1; x++) row[x] |= 0xff000000u;
        }
    }
}

static int s_exit_hook;

__attribute__((noinline))
static void guarded(const hb_spoint_t *touch, uint32_t now)
{
    int32_t rects[PN_MAX_REGIONS * 4];
    int32_t accel[3] = { 0, 0, 0 };
    int n;
    if (__builtin_setjmp(s_jump)) {
        s_state = PN_FAILED;
        show_failure();
        return;
    }
    if (s_state == PN_BOOT) {
        uint32_t here = (uint32_t)__builtin_frame_address(0);
        pocketnano_log("PJBOOT", s_index, here);
        boot();
        s_state = PN_RUN;
        s_trace_peak = 0;
        s_fingers_max = 1;
        pn_touch_reset();
        pocketnano_log("PJTSNAP", pn_snap() ? 1u : 0u, s_snap_seq);
        s_win_start = s_run_start = hb_time_uptime_us();
        s_win_ticks = s_win_slowest = s_run_ticks = 0;
        pocketnano_log("PJLIVE", pocketnano_heap_used(), pocketnano_heap_peak());
        if (s_boot_stack)
            pocketnano_log("PJSTK", stack_used(), s_stack_len);
        return;   /* the first frame gets its own heartbeat */
    }
    if (pocketnano_motion()) {
        hb_accel_read_raw(accel);
        s_accel[0] = accel[0];
        s_accel[1] = accel[1];
        s_accel[2] = accel[2];
    }
    read_fingers(touch);
    n = pocketnano_frame(buttons(), touch->x, touch->y, touch->down, accel, now, rects);
    opaque(rects, n);
}

static hb_spoint_t s_g_touch;
static uint32_t s_g_now;

static void guarded_entry(void) { guarded(&s_g_touch, s_g_now); }

/* Boot and frames go through here: on the private stack unless the flag
 * file turned it off. Only the shim's own frames sit on the OS stack. */
static void run_core(const hb_spoint_t *touch, uint32_t now)
{
    if (!s_boot_stack) {
        guarded(touch, now);
        return;
    }
    if (s_state == PN_BOOT) {
        uint32_t *p;
        for (p = s_stack_lo; p < s_stack_hi; p++) *p = PN_STACK_FILL;
    }
    s_g_touch = *touch;
    s_g_now = now;
    on_stack(guarded_entry, s_stack_hi);
}

static void menu_frame(const hb_spoint_t *t)
{
    if (s_wait_release) {
        if (!t->down)
            s_wait_release = 0;
        return;
    }
    if (t->down) {
        if (s_menu_hit < 0)
            s_menu_hit = menu_row(t);
        return;
    }
    if (s_menu_hit >= 0) {
        uint32_t row = (uint32_t)s_menu_hit;
        s_menu_hit = -1;
        start_app(row);
    }
}

void hb_raw_frame(const hb_spoint_t *touch)
{
    uint32_t t0, dt, peak;
    hb_spoint_t t;
    if (s_state == PN_FAILED)
        return;
    touch_poll(touch);
    if (s_state == PN_MENU) {
        menu_frame(touch);
        return;
    }
    if (s_state == PN_NOMEM) {
        /* A tap (press and release) goes back to the menu. */
        if (touch->down)
            s_wait_release = 0;
        else if (!s_wait_release) {
            open_menu();
        }
        return;
    }
    /* Remember a touch-down between ticks so a quick tap still lands. */
    if (touch->down) {
        s_down_at = *touch;
        s_down_seen = 1;
    }
    t0 = hb_time_uptime_us();
    if (s_ticked && (int32_t)(t0 - s_next_us) < -(int32_t)PN_EARLY_US)
        return;
    if (!s_ticked || (int32_t)(t0 - s_next_us) > (int32_t)PN_PERIOD_US)
        s_next_us = t0 + PN_PERIOD_US;
    else
        s_next_us += PN_PERIOD_US;
    s_ticked = 1;
    t = touch->down ? *touch : (s_down_seen ? s_down_at : *touch);
    s_down_seen = 0;
    run_core(&t, t0);
    dt = hb_time_uptime_us() - t0;
    if (s_boot_stack && s_state != PN_FAILED && !stack_guard_ok()) {
        /* The private stack reached its last 256 bytes: below is the heap,
         * so stop now, with a reason, instead of a fault later. */
        pocketnano_log("PJSTKX", stack_used(), s_stack_len);
        s_fail_code = 7;
        s_fail_line = stack_used();
        put_s(s_fail_text, "PRIVATE STACK FULL (C RECURSION)");
        s_state = PN_FAILED;
        show_failure();
        return;
    }
    s_frames++;
    if (s_state != PN_RUN)
        return;
    if (pocketnano_wants_menu()) {
        uint32_t left;
        s_exit_hook = 1;
        run_core(&t, hb_time_uptime_us());
        s_exit_hook = 0;
        if (s_state == PN_FAILED)
            return;
        if (s_boot_stack)
            pocketnano_log("PJSTK", stack_used(), s_stack_len);
        pocketnano_log("PJEND", s_run_ticks, (hb_time_uptime_us() - s_run_start) / 1000u);
        left = pocketnano_stop();
        pocketnano_log("PJFREE", left, pocketnano_heap_peak());
        log_flush();
        drop_heap();
        open_menu();
        return;
    }
    /* The log file: after the first frame (boot lines), when asked (a save,
     * a peak), else every 30 s when dirty. A slow write leaves its own line. */
    if (s_run_ticks == 0 || s_log_soon || (int32_t)(t0 - s_log_flush_at) >= (int32_t)PN_FLUSH_US) {
        log_flush();
        if (s_log_write_us > 40000u) {
            pocketnano_log("PJLOGW", s_log_write_us, s_log_len);
            s_log_write_us = 0;
        }
    }
    s_run_ticks++;
    s_win_ticks++;
    if (dt > s_win_slowest)
        s_win_slowest = dt;
    if ((int32_t)(t0 - s_win_start) >= (int32_t)PN_LOG_US) {
        uint32_t span = t0 - s_win_start;
        pocketnano_log("PJFPS", (uint32_t)(((uint64_t)s_win_ticks * 10000000u) / span), s_win_slowest);
        if (pocketnano_motion()) {
            pocketnano_log("PJACCXY", (uint32_t)s_accel[0], (uint32_t)s_accel[1]);
            pocketnano_log("PJACCZ", (uint32_t)s_accel[2], s_index);
        }
        touch_summary();
        s_win_start = t0;
        s_win_ticks = s_win_slowest = 0;
    }
    if (dt > s_slowest_us && s_frames > 2) {
        s_slowest_us = dt;
        pocketnano_log("PJSLOW", dt, s_frames);
    }
    peak = pocketnano_heap_peak();
    if (peak >= s_trace_peak + (64u << 10)) {
        s_trace_peak = peak;
        pocketnano_log("PJPEAK", peak, s_heap_len);
        s_log_soon = 1;
    }
}

/*
 * dsp061_bridge.cpp - NC3000 <-> SPCE061A glue.
 *
 * Ported from the old standalone tree's
 *   WQX_NC3K_SYS/src_nc3000/spce061_bridge.cpp
 * with the firmware image loaded from a file (the old tree compiled
 * spce061a/emu/firmware_061.c into the binary; this tree vendors only the
 * core and loads the 64 KB dump at run time).
 *
 * The NC3000's main CPU is a 6502-compatible SPDC1064 at 9.65 MHz; its voice
 * coprocessor is an SPCE061A at 49.152 MHz.  Both run in the same thread:
 * the main CPU hands the 061 `49152000 / CYCLES_SECOND` instructions per main
 * cycle, and the DAC sample clock is derived from *our* time base (not from
 * the instruction count) so the decoder cannot run ahead of the sound card.
 *
 * Layout of the link (all in this file's scope):
 *   $3A write -> n3_send()      $3A read -> n3_recv()
 *   $0E bit4  -> nc3_dsp_ready() (061 receive ring full = "busy")
 *   $3B bit5 / $3C bit4 -> is_write_ready()/is_read_ready() in iv_uart.cpp,
 *   which call back into n3_send()'s readiness and nc3_dsp_rx_ready().
 *
 * ⚠️ The 6502 waits for $3B bit5 (TxRDY) before writing each byte of the
 * protocol.  In the old tree that bit was hard-wired to 1 for the 061 path;
 * the ported-to-upstream iv_uart.cpp returned 0 because the host-serial
 * backend is compiled out, so the firmware gave up after ~12 polls and never
 * sent the 0xBB handshake.  Keep is_write_ready()/is_read_ready() wired to
 * the bridge (see the ENABLE_SERIAL_PORT #else block in iv_uart.cpp).
 */
#include "dsp061_bridge.h"

#include "comm.h"
#include "cpu.h"
#include "nc2000.h"
#include "rom.h"
#include "state.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <chrono>

extern WqxRom nc2k_rom;
extern nc2k_states_t nc2k_states;

extern "C" {
#include "spce061a.h"
#include "unsp.h"
#include "unsp_jit.h"
#include "nc3000_dsp.h"
}

/* sound.cpp owns the host-side sample queue. */
extern "C" int  dsp061_queue_len(void);
extern "C" void dsp061_flush_queue(void);

/*
 * Optional accelerator: the 061's x86-64 dynarec (dsp061/unsp_jit_x64.c).
 *
 * Once registered, `n3_run_steps()` first lets the JIT run a slice when
 * NC3_JIT=1 (the JIT calls the same per-instruction pre/post hooks as the
 * interpreter, so it is byte-for-byte equivalent); the rest of the slice
 * still goes through the interpreter.  When the JIT is unavailable (32-bit
 * XP build / non-x86-64) unsp_jit_run() always returns 0, so nothing changes.
 * Without NC3_JIT the interpreter is used, exactly as before.
 */
static const n3_jit_ops k_n3_jit_ops = {
    unsp_jit_create, unsp_jit_destroy, unsp_jit_set_hooks,
    unsp_jit_reset, unsp_jit_run, unsp_jit_run_one, unsp_jit_stats
};

/* How many 061 instructions we execute per emulated second: its crystal is
 * 49.152 MHz and the core runs one instruction per clock ⇒ 49.152 M.  The main
 * CPU runs at 9.65 MHz and hands the 061 `49152000/CYCLES_SECOND` instructions
 * per main cycle (see nc2000.cpp), so the two rates agree exactly.  The audio
 * FIQ must fire once per DAC sample, so the sample count for a slice is
 *     insns_this_slice * sample_rate / N3_INSN_PER_SEC. */
#define N3_INSN_PER_SEC 49152000u

#define N3_FW_BASE   0x8200u
#define N3_FW_END    0x10000u
#define N3_VEC_TABLE 0xFC00u
#define N3_FW_WORDS  32256u          /* 0x8200..0xFFFF */

static spce_t        g_dsp;
static nc3000_link_t g_link;
static int           g_up = 0;
static uint16_t      g_saved_speech_gain = 0;
static uint16_t      g_fw_img[N3_FW_WORDS];
static int           g_fw_loaded = 0;      /* the BIOS pulses /RESET several times at boot */
static uint64_t      g_busy_until = 0;     /* NC3_RESET_BUSY_MS: report busy after a reset */

int nc3_dsp_verbose = 0;
const char *nc3_dsp_fw_path = NULL;

int nc3_dsp_up(void) { return g_up; }

int nc3_dsp_insns_for(uint64_t main_cycles)
{
    uint64_t insns = (main_cycles * (uint64_t)N3_INSN_PER_SEC) / (uint64_t)CYCLES_SECOND;
    if (insns > 0x7FFFFFFFULL) insns = 0x7FFFFFFFULL;   /* keep catch-up slices from overflowing int */
    return (int)insns;
}

extern "C" {
extern int  unsp_hist_enabled;
void        n3_opcode_hist_dump(void);
}

/* NC3_PERF: wall-clock microseconds spent inside the 061, see nc3_dsp_stats(). */
double nc3_dsp_busy_us = 0.0;
static std::chrono::steady_clock::time_point g_dsp_t0;

namespace {
/* Accumulate in the destructor - nc3_dsp_run() has several returns, so we do
 * not have to repeat the bookkeeping at every exit. */
struct PerfTimer {
    std::chrono::steady_clock::time_point t0;
    PerfTimer() : t0(std::chrono::steady_clock::now()) {}
    ~PerfTimer() {
        nc3_dsp_busy_us += (double)std::chrono::duration_cast<std::chrono::microseconds>(
                               std::chrono::steady_clock::now() - t0).count();
    }
};
}  /* namespace */

/* fractional DAC-sample accumulator: the audio clock is derived from the main
 * CPU's time base (see nc3_dsp_run), not from the 061's instruction count. */
static double   g_dsp_sample_acc = 0.0;
static uint64_t g_dsp_fired = 0;      /* DAC samples we clocked in */
static uint32_t dsp_push_last = 0;    /* audio_head at the previous log line */

/*
 * "the host just talked to the 061" window (main-CPU cycle counter).
 *
 * Why it exists: with no audio stream armed (decode gate = 0) nc3_dsp_run()
 * caps each slice's instruction budget at 3000 (the 061 core is the most
 * expensive part of the emulator, no reason to run it flat out while idle).
 * But **command replies only happen when gate = 0** - the self-test's `BB 0B`
 * makes the 061 add up a 32-bit word sum (30k+ words) and, throttled, takes
 * ~37 ms to answer, while the host's read loop at $FB49 gives up after ~14 ms
 * and re-sends the command: replies pile up in the queue, the host's second
 * read gets a stale byte and the self-test reports "SPCE061 ERR!" even though
 * the first reply was perfectly correct.
 *
 * So: every time we really push a byte into (or pull one out of) the 061, open
 * a window in which the cap is lifted.  Keyboard-scan $3C polls do not write
 * $3A and leave the queue empty, so they are unaffected (measured: only the
 * protocol path reaches nc3_dsp_write in the $3A write PC histogram).
 */
static uint64_t g_link_active_until = 0;
#define N3_LINK_ACTIVE_MS 150

/*
 * Bookkeeping for "how expensive is the glue?" (printed by nc3_dsp_stats).
 * The bridge's own function calls are direct (no queue between the 6502 and
 * the 061 core), so the interesting number is how many 061 instructions the
 * status-line polls inject: nc3_dsp_ready() runs 24 insns per $0E read and
 * nc3_dsp_rx_ready() runs 64/512 per $3B/$3C read.
 */
static uint64_t g_calls_ready = 0, g_calls_rxready = 0, g_calls_write = 0, g_calls_read = 0;
static uint64_t g_insns_poll_ready = 0, g_insns_poll_rx = 0;
/* slice diagnostics: is the 061 throttled while it should be decoding? */
static uint64_t g_slices = 0, g_slices_gate = 0;
static uint64_t g_budget_wanted = 0, g_budget_granted = 0;

static void link_mark_active(void)
{
    g_link_active_until = nc2k_states.cycles + (uint64_t)CYCLES_MS * N3_LINK_ACTIVE_MS;
}

static int link_is_active(void)
{
    return nc2k_states.cycles < g_link_active_until;
}

/*
 * The 061 can execute a fixed number of instructions per second (crystal
 * 49.152 MHz).  The firmware's UART polling "incidentally" lets it run a few
 * extra instructions (so the busy line stays real-time), but those must be
 * **deducted from this slice's budget**, not added - otherwise the 061 runs
 * faster than the real chip and the decoder gets ahead of the DAC (measured:
 * only 637 samples per frame instead of 992, heard as "faster speech + a layer
 * of noise").  So keep books: how many instructions this slice already spent;
 * nc3_dsp_run() only tops up the difference.
 */
static int64_t g_slice_charged = 0;

static void run_charged(int n)
{
    uint64_t before = g_link.steps;
    n3_run_steps(&g_link, (uint32_t)n);
    g_slice_charged += (int64_t)(g_link.steps - before);
}

/*
 * Load the 061 firmware image.
 *
 * The 64 KB dump is addressed from 0x8200, so the first 0xFC00 bytes are the
 * image proper and the tail is unprogrammed 0xFF padding.
 *
 * Search order:
 *   1. explicit path (--dsp-fw / NC3_DSP_FW)
 *   2. roms/dsp/061.dat          (development / user supplied)
 *   3. <rom_path>.061            (next to the machine image)
 * The NAND's /sysdir/升级061.bin is handled by the NC3000 loader (todo).
 */
static int load_fw_image(void)
{
    const char *cands[3];
    int n = 0;
    static char near_rom[512];
    FILE *f = NULL;
    int found = -1;

    if (!nc3_dsp_fw_path || !*nc3_dsp_fw_path) {
        const char *env = getenv("NC3_DSP_FW");
        if (env && *env) nc3_dsp_fw_path = env;
    }
    if (nc3_dsp_fw_path && *nc3_dsp_fw_path) cands[n++] = nc3_dsp_fw_path;
    cands[n++] = "roms/dsp/061.dat";
    if (!nc2k_rom.romPath.empty()) {
        snprintf(near_rom, sizeof near_rom, "%s.061", nc2k_rom.romPath.c_str());
        cands[n++] = near_rom;
    }
    for (int i = 0; i < n; i++) {
        f = fopen(cands[i], "rb");
        if (f) { found = i; break; }
    }
    if (!f) {
        printf("[061] no firmware image (looked for %s%s%s) - NC3000 will be silent\n",
               cands[0], n > 1 ? ", roms/dsp/061.dat" : "",
               n > 2 ? ", <rom>.061" : "");
        fflush(stdout);
        return 0;
    }
    size_t got = fread(g_fw_img, 1, sizeof g_fw_img, f);
    fclose(f);
    if (got < sizeof g_fw_img) {
        printf("[061] %s is too short (%u bytes, need %u)\n",
               cands[found], (unsigned)got, (unsigned)sizeof g_fw_img);
        fflush(stdout);
        return 0;
    }
    printf("[061] firmware %s (%u bytes)\n", cands[found], (unsigned)got);
    return 1;
}

int nc3_dsp_boot(void)
{
    int i;

    if (!nc3000mode) return 0;
    if (g_dsp_t0.time_since_epoch().count() == 0)
        g_dsp_t0 = std::chrono::steady_clock::now();
    if (!g_fw_loaded && !load_fw_image()) { g_up = 0; return 0; }
    g_fw_loaded = 1;

    n3_set_jit(&k_n3_jit_ops);    /* tell nc3000_dsp.c an accelerator exists (used only with NC3_JIT=1) */

    spce_init(&g_dsp, g_fw_img, N3_FW_BASE, N3_FW_END);
    n3_jit_reset();               /* new ROM image: drop blocks translated from the old one */
    /* the dump has no vector table at 0xFFF4..0xFFFF; rebuild it from 0xFC00 */
    for (i = 0; i < 11; i++) g_dsp.cpu.vec_area[i] = g_fw_img[N3_VEC_TABLE + i - N3_FW_BASE];
    g_dsp.cpu.vec_loaded = 1;
    g_dsp.cpu.ld_sets_flags = 1;      /* MAME load semantics; the firmware relies on it */
    g_dsp.khz_on = 1;
    g_dsp.cpu.r[0] = 0x07FF;          /* SP */
    g_dsp.cpu.r[7] = g_dsp.cpu.vec_area[2];   /* vec 2 = RESET */

    g_saved_speech_gain = 0;
    n3_init(&g_link, &g_dsp, 40);
    g_link.no_hold = 1;
    /* The DAC clock is driven by our time base (see nc3_dsp_run): the
     * firmware's UART polling hands the chip far more instructions than the
     * crystal ratio, so an instruction-counted audio clock runs the decoder
     * far too fast and the resampler turns that into noise. */
    g_link.audio_off = 1;

    g_slice_charged = 0;
    g_dsp_sample_acc = 0.0;
    g_link_active_until = 0;

    /* run the 061 through its own start-up */
    n3_run_steps(&g_link, 400000);
    g_up = 1;
    if (getenv("NC3_TRACE_READY"))
        printf("[boot061] busy=%d steps=%u pc=%04X\n",
               n3_busy(&g_link), (unsigned)g_link.steps, g_dsp.cpu.r[7]);
    {
        const char *rb = getenv("NC3_RESET_BUSY_MS");
        int ms = rb ? atoi(rb) : 0;
        g_busy_until = ms > 0 ? nc2k_states.cycles + (uint64_t)CYCLES_MS * (uint64_t)ms : 0;
    }
    unsp_hist_enabled = getenv("NC3_JIT_HIST") ? 1 : 0;

    printf("[061] firmware loaded, reset entry $%04X @%llums (6502 pc=$%04X)\n", g_dsp.cpu.r[7],
           (unsigned long long)(nc2k_states.cycles / (uint64_t)CYCLES_MS),
           cpu ? (unsigned)cpu->PC : 0);
    fflush(stdout);
    return 1;
}

int nc3_dsp_ready(void)
{
    if (!g_up) return 1;
    if (g_busy_until && nc2k_states.cycles < g_busy_until) return 0;
    /*
     * The firmware waits on this line with no timeout ($FABE), so every time it
     * polls, the 061 must be moved forward a little to refresh its busy line to
     * the current state - otherwise the firmware dumps the whole sentence
     * (hundreds of bytes) in one millisecond: measured 550 bytes in <1 ms
     * overruns the 061's ring (663 samples per frame instead of 992, heard as
     * "faster + noisy").
     */
    {
        uint64_t before = g_link.steps;
        run_charged(24);
        g_insns_poll_ready += (uint64_t)(g_link.steps - before);
    }
    g_calls_ready++;
    {
        static int n = 0;
        static const bool trace_ready = getenv("NC3_TRACE_READY") != nullptr;
        if (trace_ready && n++ < 40) {
            printf("[ready] t=%llums busy=%d steps=%u\n",
                   (unsigned long long)(nc2k_states.cycles / (uint64_t)CYCLES_MS),
                   n3_busy(&g_link), (unsigned)g_link.steps);
            fflush(stdout);
        }
    }
    return !n3_busy(&g_link);
}

int nc3_dsp_rx_ready(void)
{
    if (!g_up) return 0;
    g_calls_rxready++;
    if (g_link.rx_head != g_link.rx_tail) {
        link_mark_active();          /* still receiving: keep it running, do not throttle */
        return 1;
    }
    /* the host is waiting: give the 061 a chance to answer before we report "no" */
    {
        uint64_t before = g_link.steps;
        run_charged(link_is_active() ? 512 : 64);
        g_insns_poll_rx += (uint64_t)(g_link.steps - before);
    }
    return g_link.rx_head != g_link.rx_tail;
}

uint8_t nc3_dsp_read(void)
{
    uint8_t b = 0xFF;
    if (!g_up) return 0xFF;
    g_calls_read++;
    if (n3_recv(&g_link, &b)) {
        link_mark_active();
        if (nc3_dsp_verbose >= 1)
            printf("[061>6502] %02X  @%llums\n", b,
                   (unsigned long long)(nc2k_states.cycles / (uint64_t)CYCLES_MS));
        return b;
    }
    /* keep 0x3A reads side effect free: return 0xFF if the queue is empty */
    return 0xFF;
}

int nc3_dsp_write(uint8_t byte)
{
    int ok;
    if (!g_up) return 0;
    g_calls_write++;
    if (nc3_dsp_verbose >= 1)
        printf("[6502>061] %02X  @%llums\n", byte,
               (unsigned long long)(nc2k_states.cycles / (uint64_t)CYCLES_MS));
    link_mark_active();
    {
        uint64_t before = g_link.steps;
        ok = n3_send(&g_link, byte);
        g_slice_charged += (int64_t)(g_link.steps - before);
    }
    /* let the 061 digest the byte right away (the real chip does it in its UART
     * interrupt), so the busy line tracks the ring occupancy in real time */
    run_charged(24);
    return ok;
}

/* The 283D volume handler at $C562 stores level << 12 in RAM[1].
 * The dictionary requests 11, which clips some S600 peaks inside the
 * firmware, before SDL sees the samples. Use unity gain (8) at most
 * during speech, restoring the requested level when the decoder stops.
 * Never apply these RAM offsets to another firmware revision. */
static void speech_headroom(uint32_t rate)
{
    static const char *option = getenv("NC3_SPEECH_HEADROOM");
    static const bool enabled = !option || strcmp(option, "0") != 0;
    if (!enabled || !g_link.rom_283d || g_link.rom_283d != g_dsp.cpu.rom) return;
    uint16_t &gain = g_dsp.cpu.ram[1];
    if (gain != 0x8000) g_saved_speech_gain = 0; // firmware wrote a new level
    if (g_dsp.cpu.ram[0x04ce] == 4 && rate >= 12000) {
        if (gain > 0x8000) {
            g_saved_speech_gain = gain;
            gain = 0x8000;
        }
    } else if (g_saved_speech_gain) {
        gain = g_saved_speech_gain;
        g_saved_speech_gain = 0;
    }
}

void nc3_dsp_run(int steps)
{
    if (!g_up || steps <= 0) return;

    PerfTimer _perf;                    /* NC3_PERF: wall-clock time this slice cost */
    int gate = (g_dsp.cpu.ram[0x0000] & 0x1000u) != 0;
    uint32_t r = spce_dac_sample_rate(&g_dsp);
    speech_headroom(r);
    /*
     * Is a DAC stream armed?
     *
     * The firmware's "decode gate" bit is only high while it is actively
     * decoding a buffer - measured: ~100 ms per dictionary word, while the
     * decoded word is ~540 ms of audio.  Clocking the DAC only while that bit
     * is high left the remaining ~440 ms without its TimerA FIQ: the firmware
     * stalls waiting for the DAC and the host queue underruns ("声音很卡",
     * measured 7.7 k starves/s during playback).
     *
     * The physical rule is simpler: the DAC is clocked at whatever rate the
     * firmware programmed into TimerA.  So a stream is armed while TimerA runs
     * at a stream rate (>= 12 kHz; idle is ~8 kHz), independent of the gate
     * bit.  The gate is still used for the end-of-stream flush below.
     */
    int stream = gate || (r >= 12000u && r <= 96000u);
    static int last_stream = 0;
    if (last_stream && !stream) {
        /*
         * The firmware drops TimerA back to its ~8 kHz idle rate as soon as it
         * has *decoded* the clip; most of the clip is still queued at this
         * point (measured: 14,651 of 20,000 samples per dictionary word).
         * Flushing here would cut each word down to its first ~160 ms - that
         * was the "声音很卡".  The queue is played out instead; sound.cpp keeps
         * resampling at the last stream rate until it drains.
         */
        if (nc3_dsp_verbose >= 1) {
            printf("[061] stream end @%llums (gate=%d rate=%u): %d samples left to play\n",
                   (unsigned long long)(nc2k_states.cycles / (uint64_t)CYCLES_MS),
                   gate, r, dsp061_queue_len());
            fflush(stdout);
        }
    }
    if (!last_stream && stream && nc3_dsp_verbose >= 1) {
        printf("[061] stream start @%llums (gate=%d rate=%u)\n",
               (unsigned long long)(nc2k_states.cycles / (uint64_t)CYCLES_MS), gate, r);
        fflush(stdout);
    }
    last_stream = stream;

    /*
     * `budget` = the "this slice should execute this many" figure derived from
     * the main CPU's time base, and also **the DAC tick reference** (how many
     * audio interrupts to fire below).
     * `exec` = the instructions actually handed to the 061; back-pressure can
     * shrink it.
     */
    int budget = steps;
    /* When no stream is armed the chip only has to service the UART, so cap the
     * time we spend interpreting it (the 061 core is the expensive part). */
    if (!stream && !link_is_active() && budget > 3000 && getenv("NC3_DSP_NO_CAP") == NULL)
        budget = 3000;
    g_slices++;
    if (stream) g_slices_gate++;
    int exec = budget;
    /*
     * Back-pressure: the real 061's DAC has only a tiny FIFO, so the decoder can
     * never run ahead of the DAC.  Our 061 runs freely by instruction count and
     * was measured to produce ~5% more samples than the DAC consumes; the excess
     * piles up in the host-side queue (24000 samples ≈ 0.4 s).  When quitting a
     * game the host has already sent stop (0xAA 00) but the queue keeps playing,
     * and after the stop TimerA drops from 63.8 kHz back to 8 kHz so the
     * resampling ratio changes 8:1 -> "weird sound after quitting".
     * Use the host queue level as a DAC-FIFO approximation: scale the
     * instruction budget down when the backlog exceeds the target.
     */
    {
        const int q_target = 3000;      /* ≈47 ms @64 kHz, close to the real device */
        int q = dsp061_queue_len();
        if (q > q_target) {
            exec = (int)((int64_t)budget * q_target / q);
            if (exec < 600) exec = 600; /* always leave enough to service the UART */
        }
    }
    if (stream) {
        g_budget_wanted += (uint64_t)steps;   /* main-CPU-derived budget while streaming */
        g_budget_granted += (uint64_t)exec;
    }
    int remain;
    {
        int64_t r2 = (int64_t)exec - g_slice_charged;   /* already spent in poll hooks */
        g_slice_charged = 0;
        if (r2 < 0) r2 = 0;
        remain = (int)r2;
    }
    /*
     * The DAC tick is derived from the main CPU's time base, not from "how many
     * instructions the 061 executed".  Sample count uses **budget** (main-CPU
     * time), not the actual top-up `remain`; the two together are what the real
     * chip would execute in this slice.
     */
    if (nc3_dsp_verbose >= 1) {
        static uint64_t last = 0;
        uint64_t now = nc2k_states.cycles / (uint64_t)CYCLES_MS;
        if (now - last >= 500) {
            last = now;
            printf("[061] t=%llums gate=%d rate=%u avail=%d fired=%llu dac1=%04X dac2=%04X\n",
                   (unsigned long long)now, gate, r,
                   spce_audio_avail(&g_dsp), (unsigned long long)g_dsp_fired,
                   g_dsp.dac1, g_dsp.dac2);
            printf("[061]     host queue = %d samples (~%.0f ms)\n",
                   dsp061_queue_len(), dsp061_queue_len() * 1000.0 / (double)(r ? r : 32000));
            printf("[061]     dac pushes total = %u (%.1f samples/s over this 0.5s)\n",
                   (unsigned)g_dsp.audio_head,
                   ((double)g_dsp.audio_head - (double)dsp_push_last) * 2.0);
            dsp_push_last = g_dsp.audio_head;
            printf("[061]     dac_ctrl(P_DAC_Ctrl $702A) = %04X\n", g_dsp.dac_ctrl);
            fflush(stdout);
        }
    }
    if (!stream || r < 4000 || r > 96000) {
        run_charged(remain);
        g_slice_charged = 0;
        g_dsp_sample_acc = 0.0;
        return;
    }
    g_dsp_sample_acc += (double)budget * (double)r / (double)N3_INSN_PER_SEC;
    run_charged(remain);
    g_slice_charged = 0;                /* this slice is settled */
    {
        int fire = (int)g_dsp_sample_acc;
        if (fire > 4096) fire = 4096;              /* keep up after a long stall */
        g_dsp_sample_acc -= fire;
        g_dsp_fired += (uint32_t)fire;
        while (fire-- > 0) spce_timer_fire_audio(&g_dsp);
    }
}

uint32_t nc3_dsp_sample_rate(void)
{
    uint32_t r;
    if (!g_up) return 0;
    r = spce_dac_sample_rate(&g_dsp);
    if (r < 4000 || r > 96000) r = 31958;   /* before TimerA is programmed */
    return r;
}

/* ------------------------------------------------------------------ */
static const uint8_t *g_play;
static uint32_t g_play_len, g_play_pos;   /* walk the byte stream, not 18-byte frames */
static uint32_t g_play_acc;               /* bytes still owed ×1000 */
static int      g_play_on;

int nc3_dsp_play_begin(const uint8_t *data, uint32_t len)
{
    uint32_t n;
    if (!g_up || !data || len < 18) return 0;
    n = len / 18;
    g_play = data; g_play_len = n * 18; g_play_pos = 0; g_play_acc = 0;

    if (!n3_link(&g_link)) { printf("[061] link failed\n"); return 0; }
    n3_volume(&g_link, 8);
    n3_speed(&g_link, 2);
    n3_run_steps(&g_link, 4000);
    n3_start(&g_link, 0x21);                 /* 0x99 0x21 = S600 decoder */
    n3_run_steps(&g_link, 4000);
    n3_tts_header(&g_link, 1);
    while (n3_busy(&g_link)) n3_run_steps(&g_link, 64);
    n3_tts_record(&g_link, 0, (uint8_t)(n > 255 ? 255 : n), 0);
    while (n3_busy(&g_link)) n3_run_steps(&g_link, 64);

    g_play_on = 1;
    printf("[061] playing %u frames (%u ms of audio)\n", n, n * 24);
    return 1;
}

void nc3_dsp_play_tick(void)
{
    if (!g_play_on) return;
    if (g_play_pos >= g_play_len) {
        n3_end(&g_link);
        n3_run_steps(&g_link, 20000);
        g_play_on = 0;
        printf("[061] stream finished\n");
        return;
    }
    /*
     * Real host transfer (bank 0x0B $9CAA-$9D50): `0x33` + **15-byte blocks**,
     * a short tail as `0x22 <len>`; before every block it waits for the ready
     * line (IO 0x0E bit4).  Sending 18 bytes at once with 0x22 walks past the
     * 061's 16-byte staging ring and corrupts the pointer - that is the source
     * of the "full-scale clipping noise" (see docs/... §3.8/§3.11).
     *
     * Throttling is entirely left to the ready line: the chip's DAC pulls
     * samples out at its own TimerA rate (S600 word = 36790 Hz) and only raises
     * ready when the ring is full, so we must **not** also rate-limit at
     * 6000 bps (that drains the ring periodically -> one click per frame
     * boundary = high-frequency noise).  Fill as long as ready is low, exactly
     * like the real 6502 waiting on ready.
     */
    g_play_acc += 750;                  /* only limits blocks per millisecond, prevents a hang */
    {
    int budget = 64;                    /* at most 64 blocks (960 B) per ms, enough */
    while (g_play_pos < g_play_len && budget-- > 0) {
        uint32_t left = g_play_len - g_play_pos;
        if (n3_busy(&g_link)) {
            n3_run_steps(&g_link, 32);   /* let the 061 move a little, then re-check ready */
            if (n3_busy(&g_link)) break;
        }
        if (left >= 15) {
            n3_stream2(&g_link, g_play + g_play_pos);
            g_play_pos += 15;
        } else {
            n3_stream1(&g_link, (uint16_t)left, g_play + g_play_pos);
            g_play_pos += left;
        }
    }
    g_play_acc = 0;
    }
}

int nc3_dsp_play_active(void) { return g_play_on; }

void nc3_dsp_stats(void)
{
    if (!g_up) { printf("[061] not running\n"); return; }
    printf("[061] 283D decoder wait steps skipped since reset=%llu\n",
           (unsigned long long)g_link.wait_skipped);
    printf("[061] sent=%u recvd=%u timeouts=%u rx_overrun=%u steps=%u "
           "hist=%02X %02X %02X %02X  audio_overruns=%u ring_used=%u rate=%u\n",
           g_link.sent, g_link.recvd, g_link.timeouts, g_link.rx_overrun, g_link.steps,
           g_link.hist[0], g_link.hist[1], g_link.hist[2], g_link.hist[3],
           g_dsp.audio_overruns,
           (unsigned)(g_dsp.audio_head - g_dsp.audio_tail),
           spce_dac_sample_rate(&g_dsp));
    printf("[061] dac fired=%llu (host-clocked)\n", (unsigned long long)g_dsp_fired);
    {
        /* Is the chip being starved of its instruction budget while it decodes?
         * `gate` = the firmware's decode flag, `granted/wanted` = how much of
         * the main-CPU-derived budget actually reached the 061. */
        printf("[061] slices=%llu gate=%llu (%.1f%%), while gate=1: budget wanted=%llu granted=%llu (%.1f%%)\n",
               (unsigned long long)g_slices, (unsigned long long)g_slices_gate,
               g_slices ? 100.0 * (double)g_slices_gate / (double)g_slices : 0.0,
               (unsigned long long)g_budget_wanted, (unsigned long long)g_budget_granted,
               g_budget_wanted ? 100.0 * (double)g_budget_granted / (double)g_budget_wanted : 0.0);
    }
    {
        /* "How much of the 061 time is the link glue?" - the polls run 061
         * instructions from inside the ready/rx hooks, everything else is the
         * firmware itself.  Calls are direct C calls; there is no transport. */
        uint64_t steps = g_link.steps ? g_link.steps : 1;
        printf("[061] glue: ready %llu calls/%llu insns, rx %llu calls/%llu insns, "
               "write %llu, read %llu  => poll insns %llu = %.1f%% of all 061 insns\n",
               (unsigned long long)g_calls_ready, (unsigned long long)g_insns_poll_ready,
               (unsigned long long)g_calls_rxready, (unsigned long long)g_insns_poll_rx,
               (unsigned long long)g_calls_write, (unsigned long long)g_calls_read,
               (unsigned long long)(g_insns_poll_ready + g_insns_poll_rx),
               100.0 * (double)(g_insns_poll_ready + g_insns_poll_rx) / (double)steps);
    }
    printf("[061] int_ctrl=%04X timerA_ctrl=%04X timerA_data=%04X timerB_ctrl=%04X khz_on=%u\n",
           g_dsp.int_ctrl, g_dsp.timer_a_ctrl, g_dsp.timer_a_data, g_dsp.timer_b_ctrl,
           (unsigned)g_dsp.khz_on);
    {
        /* How much wall-clock time the 061 really costs: nc3_dsp_busy_us is
         * accumulated by nc3_dsp_run(); the denominator is "since the 061 first
         * started".  Look at this line first when asking "what to optimise". */
        double wall = (double)std::chrono::duration_cast<std::chrono::microseconds>(
                          std::chrono::steady_clock::now() - g_dsp_t0).count();
        printf("[061] busy=%.3fs / wall=%.3fs = %.1f%%\n",
               nc3_dsp_busy_us / 1e6, wall / 1e6,
               wall > 0.0 ? 100.0 * nc3_dsp_busy_us / wall : 0.0);
    }
    if (g_up && unsp_hist_enabled) n3_opcode_hist_dump();
    if (getenv("NC3_JIT")) {
        uint32_t blk = 0, bytes = 0, fl = 0;
        n3_jit_stats(&blk, &bytes, &fl);
        printf("[jit] dynarec blocks=%u code=%.1f KB flushes=%u\n",
               (unsigned)blk, (double)bytes / 1024.0, (unsigned)fl);
    }
}

int nc3_dsp_audio(int16_t *out, int n)
{
    int i, got = 0;
    if (!g_up) { for (i = 0; i < n; i++) out[i] = 0; return 0; }
    for (i = 0; i < n; i++) {
        if (spce_audio_avail(&g_dsp) > 0) { spce_audio_get(&g_dsp, &out[i]); got++; }
        else out[i] = 0;
    }
    return got;
}

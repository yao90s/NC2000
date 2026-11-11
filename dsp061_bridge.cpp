/*
 * dsp061_bridge.cpp - NC3000 <-> SPCE061A glue.
 *
 * The NC3000's main CPU is a 6502-compatible SPDC1064 at 9.65 MHz; its voice
 * coprocessor is an SPCE061A at 49.152 MHz.  Both run in the same thread: the
 * main CPU hands the 061 `49152000 / CYCLES_SECOND` instructions per main
 * cycle, and the DAC sample clock is derived from *our* time base (not from
 * the instruction count), so the decoder cannot run ahead of the sound card.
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

extern WqxRom nc2k_rom;

extern "C" {
#include "spce061a.h"
#include "unsp.h"
#include "nc3000_dsp.h"
}

extern nc2k_states_t nc2k_states;

/* sound.cpp owns the host-side sample queue. */
extern "C" int  dsp061_queue_len(void);
extern "C" void dsp061_flush_queue(void);

#define N3_INSN_PER_SEC 49152000u
#define N3_FW_BASE      0x8200u
#define N3_FW_END       0x10000u
#define N3_VEC_TABLE    0xFC00u
#define N3_FW_WORDS     32256u          /* 0x8200..0xFFFF */

static spce_t        g_dsp;
static nc3000_link_t g_link;
static int           g_up = 0;
static uint16_t      g_fw_img[N3_FW_WORDS];
static int           g_fw_loaded = 0;      /* the BIOS pulses /RESET several times at boot */
static int           g_last_gate = 0;
static int           g_slice_charged = 0;
static double        g_sample_acc = 0.0;
static uint64_t      g_link_active_until = 0;
static uint64_t      g_busy_until = 0;      /* the chip is busy while it re-inits */
static uint32_t      g_tx_bytes = 0, g_rx_bytes = 0;
extern uint32_t g_3a_writes, g_3a_enabled, g_3a_reads, g_3a_bk0, g_3a_bk0rd, g_3a_bk0, g_3a_bk0rd;

const char *nc3_dsp_fw_path = NULL;

int nc3_dsp_up(void) { return g_up; }

int nc3_dsp_insns_for(uint64_t main_cycles)
{
    uint64_t insns = (main_cycles * (uint64_t)N3_INSN_PER_SEC) / (uint64_t)CYCLES_SECOND;
    if (insns > 0x7FFFFFFFULL) insns = 0x7FFFFFFFULL;
    return (int)insns;
}

static void link_mark_active(void)
{
    g_link_active_until = nc2k_states.cycles + (uint64_t)CYCLES_MS * 150;
}

static int link_is_active(void)
{
    return nc2k_states.cycles < g_link_active_until;
}

static void run_charged(int n)
{
    uint64_t before = g_link.steps;
    n3_run_steps(&g_link, (uint32_t)n);
    g_slice_charged += (int)(g_link.steps - before);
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
        if (f) break;
    }
    if (!f) {
        printf("[061] no firmware image (looked for %s%s%s) - NC3000 will be silent\n",
               cands[0], n > 1 ? ", roms/dsp/061.dat" : "",
               n > 2 ? ", <rom>.061" : "");
        return 0;
    }
    size_t got = fread(g_fw_img, 1, sizeof g_fw_img, f);
    fclose(f);
    if (got < sizeof g_fw_img) {
        printf("[061] %s is too short (%u bytes, need %u)\n",
               cands[n - 1], (unsigned)got, (unsigned)sizeof g_fw_img);
        return 0;
    }
    return 1;
}

int nc3_dsp_boot(void)
{
    int i;

    if (!nc3000mode) return 0;
    if (!g_fw_loaded && !load_fw_image()) { g_up = 0; return 0; }
    g_fw_loaded = 1;

    spce_init(&g_dsp, g_fw_img, N3_FW_BASE, N3_FW_END);
    /* the dump has no vector table at 0xFFF4..0xFFFF; rebuild it from 0xFC00 */
    for (i = 0; i < 11; i++) g_dsp.cpu.vec_area[i] = g_fw_img[N3_VEC_TABLE + i - N3_FW_BASE];
    g_dsp.cpu.vec_loaded = 1;
    g_dsp.cpu.ld_sets_flags = 1;      /* MAME load semantics; the firmware relies on it */
    g_dsp.khz_on = 1;
    g_dsp.cpu.r[0] = 0x07FF;          /* SP */
    g_dsp.cpu.r[7] = g_dsp.cpu.vec_area[2];   /* vec 2 = RESET */

    n3_init(&g_link, &g_dsp, 40);
    g_link.no_hold = 1;
    /* The DAC clock is driven by our time base (see nc3_dsp_run): the
     * firmware's UART polling hands the chip far more instructions than the
     * 5.09:1 crystal ratio, so an instruction-counted audio clock runs the
     * decoder far too fast and the resampler turns that into noise. */
    g_link.audio_off = 1;

    g_last_gate = 0;
    g_slice_charged = 0;
    g_sample_acc = 0.0;
    g_up = 1;

    n3_run_steps(&g_link, 400000);    /* run the 061 through its own start-up */
    /* Hold the "busy" line for one emulated millisecond after a reset: the real
     * chip takes a while to re-arm its DAC ring and the BIOS waits for the
     * busy -> ready transition when it probes the coprocessor. */
    g_busy_until = nc2k_states.cycles + (uint64_t)CYCLES_MS;
    printf("[061] firmware loaded, reset entry $%04X\n", g_dsp.cpu.r[7]);
    fflush(stdout);
    return 1;
}

int nc3_dsp_ready(void)
{
    if (!g_up) return 1;
    if (nc2k_states.cycles < g_busy_until) return 0;
    /* The firmware waits on this line with no timeout, so let the 061 move a
     * little on every poll - otherwise the whole packet is pushed in one
     * millisecond and the chip's receive ring overruns. */
    run_charged(24);
    return !n3_busy(&g_link);
}

uint8_t nc3_dsp_read(void)
{
    uint8_t b = 0xFF;
    if (!g_up) return 0xFF;
    if (n3_recv(&g_link, &b)) {
        g_rx_bytes++;
        link_mark_active();
        return b;
    }
    return 0xFF;
}

int nc3_dsp_write(uint8_t byte)
{
    int ok;
    if (!g_up) return 0;
    link_mark_active();
    {
        uint64_t before = g_link.steps;
        ok = n3_send(&g_link, byte);
    g_tx_bytes++;
        g_slice_charged += (int)(g_link.steps - before);
    }
    run_charged(24);              /* digest the byte now: the busy line must be live */
    return ok;
}

void nc3_dsp_run(int steps)
{
    int budget, remain, fire;
    uint32_t r;

    if (!g_up || steps <= 0) return;

    if (getenv("NC3_DBG")) {
        static uint64_t last_s = (uint64_t)-1;
        uint64_t s = nc2k_states.cycles / (uint64_t)CYCLES_SECOND;
        if (s != last_s) {
            last_s = s;
            printf("[dbg] t=%llus 6502_pc=%04X 061_pc=%04X steps=%u busy=%d "
                   "rate=%u rx_avail=%u dac=%u q=%d tx=%u rx=%u w3a=%u en=%u r3a=%u bk0=%u bk0r=%u lcd_addr=%04X lcden=%d lcdon=%d\n",
                   (unsigned long long)s, (unsigned)cpu->PC, g_dsp.cpu.r[7],
                   (unsigned)g_link.steps, n3_busy(&g_link),
                   spce_dac_sample_rate(&g_dsp),
                   (unsigned)(g_link.rx_head - g_link.rx_tail),
                   (unsigned)g_dsp.audio_head, dsp061_queue_len(), g_tx_bytes, g_rx_bytes, g_3a_writes, g_3a_enabled, g_3a_reads, g_3a_bk0, g_3a_bk0rd,
                   (unsigned)nc2k_states.lcdbuffaddr, (int)nc2k_states.lcden,
                   (int)nc2k_states.lcdon);
            fflush(stdout);
        }
    }

    int gate = (g_dsp.cpu.ram[0x0000] & 0x1000u) != 0;
    if (g_last_gate && !gate) {
        /* playback just stopped: drop the tail instead of replaying it at the
         * 8 kHz idle rate (that is the "noise after quitting a game" bug) */
        dsp061_flush_queue();
    }
    g_last_gate = gate;

    budget = steps;
    if (!gate && !link_is_active() && budget > 3000) budget = 3000;

    remain = budget - g_slice_charged;
    g_slice_charged = 0;
    if (remain < 0) remain = 0;

    r = spce_dac_sample_rate(&g_dsp);
    if (!gate || r < 4000 || r > 96000) {
        run_charged(remain);
        g_slice_charged = 0;
        g_sample_acc = 0.0;
        return;
    }
    g_sample_acc += (double)budget * (double)r / (double)N3_INSN_PER_SEC;
    run_charged(remain);
    g_slice_charged = 0;

    fire = (int)g_sample_acc;
    if (fire > 4096) fire = 4096;         /* keep up after a long stall */
    g_sample_acc -= fire;
    while (fire-- > 0) spce_timer_fire_audio(&g_dsp);

    if (getenv("NC3_DBG")) {
        static uint64_t last_s = (uint64_t)-1;
        uint64_t s = nc2k_states.cycles / (uint64_t)CYCLES_SECOND;
        if (s != last_s) {
            last_s = s;
            printf("[dbg] t=%llus 6502_pc=%04X 061_pc=%04X steps=%u busy=%d gate=%d "
                   "rate=%u rx_avail=%u lcd_addr=%04X lcden=%d lcdon=%d\n",
                   (unsigned long long)s, (unsigned)cpu->PC, g_dsp.cpu.r[7],
                   (unsigned)g_link.steps, n3_busy(&g_link), gate, r,
                   (unsigned)(g_link.rx_head - g_link.rx_tail),
                   (unsigned)nc2k_states.lcdbuffaddr, (int)nc2k_states.lcden,
                   (int)nc2k_states.lcdon);
            fflush(stdout);
        }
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

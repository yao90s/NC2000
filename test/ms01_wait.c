/* From the project root:
 * gcc -std=c99 -O2 -Idsp061 test/ms01_wait.c dsp061/nc3000_dsp.c \
 *     dsp061/spce061a.c dsp061/unsp.c -o out/ms01_wait.exe
 * out/ms01_wait.exe roms/dsp/061.dat
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "nc3000_dsp.h"

static uint16_t rom[0x7e00];
static spce_t m, initial, reference;
static nc3000_link_t link_state;
static unsigned cases;

/* Restore into the same objects so the I/O and UART context pointers match.
 * Compare the whole device, including popped stack data, IRQ state, timer
 * fractions, cycle wraparound, watchdog timestamp and the DAC queue. */
static void compare(uint32_t steps, int expect_skip)
{
    nc3000_link_t before = link_state;
    initial = m;
    link_state.fast_wait = 0;
    n3_run_steps(&link_state, steps);
    reference = m;
    nc3000_link_t expected = link_state;
    m = initial;
    link_state = before;
    n3_run_steps(&link_state, steps);
    assert((link_state.wait_skipped != 0) == expect_skip);
    assert(memcmp(&m, &reference, sizeof m) == 0);
    expected.fast_wait = link_state.fast_wait;
    expected.wait_skipped = link_state.wait_skipped;
    assert(memcmp(&link_state, &expected, sizeof expected) == 0);
    m = initial;
    link_state = before;
    ++cases;
}

static void trace(void *ctx, uint16_t addr, uint16_t value)
{
    (void)ctx; (void)addr; (void)value;
}

int main(int argc, char **argv)
{
    if (argc != 2) return 2;
    FILE *f = fopen(argv[1], "rb");
    if (!f || fread(rom, 1, sizeof rom, f) != sizeof rom) return 2;
    fclose(f);
    spce_init(&m, rom, 0x8200, 0x10000);
    n3_init(&link_state, &m, 40);
    assert(link_state.rom_283d == rom);
    link_state.audio_off = 1;
    link_state.steps = 0xfffffff0u;
    m.cpu.r[7] = 0x8232;
    m.cpu.r[0] = 0x07ff;
    m.cpu.ram[0] = 0x1010;
    m.cpu.ram[0x04ce] = 3;
    m.cpu.cicount = 0xffffff80u;
    m.cpu.enable_fiq = 1;
    m.cpu.vec_area[1] = rom[0xfc01 - 0x8200];
    m.timer_a_ctrl = 0x30;
    m.timer_a_data = m.timer_a_count = 0xfe7f;
    unsp_write(&m.cpu, 0x702a, 0x00a8);
    unsp_write(&m.cpu, 0x7016, 0x8020);
    m.timer_b_count = 0xfff0;
    m.int_ctrl = 0x2000;
    m.khz_on = 1;
    m.khz_frac = 47970;
    for (unsigned n = 0; n <= 769; ++n) {
        m.cpu.r[6] = (uint16_t)(n * 113);
        m.cpu.ram[0x763] = m.cpu.ram[0x764] = (uint16_t)(n * 47);
        compare(n, n >= 54);
    }
    /* Trigger Timer A on either side of a lap boundary. */
    for (unsigned n = 1; n <= 800; ++n) {
        m.timer_a_count = (uint16_t)(65536 - (n + 1) / 2);
        m.timer_frac = (n & 1) << 15;
        compare(n + 1, n > 54);
    }
    m.timer_a_count = 0;
    compare(100000, 1);
    m.io_trace = trace;
    compare(100, 0);
    m.io_trace = NULL;
    m.cpu.rd_trace = trace;
    compare(100, 0);
    m.cpu.rd_trace = NULL;
    m.int_ctrl |= 0x10;
    compare(100, 0);
    m.int_ctrl = 0x2000;
    link_state.tick_div = 2;
    compare(100, 0);
    link_state.tick_div = 0;
    link_state.audio_off = 0;
    compare(100, 0);
    link_state.audio_off = 1;
    unsp_hist_enabled = 1;
    compare(100, 0);
    unsp_hist_enabled = 0;
    m.cpu.ram[0x04ce] = 4;
    m.cpu.ram[0] = 0x5290;
    m.timer_a_count = m.timer_a_data = 0xfd64;
    compare(2500, 1);
    m.cpu.ram[0x04ce] = 1;
    m.cpu.ram[0] = 0x3010;
    m.timer_a_count = m.timer_a_data = 0xfcff;
    compare(4000, 1);
    m.cpu.ram[0x04ce] = 2;
    compare(100, 0);
    m.cpu.ram[0x04ce] = 3;
    m.cpu.ram[0] |= 0x100;
    compare(100, 0);
    m.cpu.ram[0] &= ~0x100;
    m.cpu.ram[0x763]++;
    compare(54, 0);
    m.cpu.ram[0x763]--;
    spce_uart_rx(&m, 0xaa);
    compare(100, 0);
    rom[0x32] ^= 1;
    n3_init(&link_state, &m, 40);
    assert(!link_state.rom_283d);
    printf("283D decoder wait: %u comparisons passed, changed ROM rejected\n", cases);
    return 0;
}

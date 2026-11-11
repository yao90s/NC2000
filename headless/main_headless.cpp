/*
 * Minimal headless harness for regression tests.
 *
 *   nc2000_headless --nc3000 --rom <path> --ms 20000 \
 *       --press 6500 5 6 --press 12000 5 1 ... --dump-061 out.wav [--dump-lcd f.bmp]
 *
 * Runs emulated time in 1 ms slices (no SDL window, no audio device), drives the
 * key matrix directly and can capture the raw SPCE061A DAC stream.
 */
#include <SDL2/SDL.h>
#include "comm.h"
#include "nc2000.h"
#include "state.h"
#include "cmd.h"
#include "sound.h"
#include "dsp061_bridge.h"
#include "mem.h"
#include "display.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <vector>

extern nc2k_states_t nc2k_states;
extern int dsp061_drain_disabled;
void SetKeyWayback(int code_y, int code_x, bool down_or_up);
void process_args(int argc, char *argv[]);

/* cmd.cpp / key_new.cpp / console.cpp reference these GUI globals */
SDL_Window *window = nullptr;
uint8_t lcd_buf[SCREEN_WIDTH * SCREEN_HEIGHT / 8 * 2];

struct PressKey { int ms; int y; int x; int hold; };

static std::vector<PressKey> g_keys;

/* ---- WAV writer ------------------------------------------------------- */
static FILE *g_wav = NULL;
static uint32_t g_wav_samples = 0;

static void wav_begin(const char *path, int rate)
{
    g_wav = fopen(path, "wb");
    if (!g_wav) { printf("cannot write %s\n", path); return; }
    uint8_t hdr[44] = {0};
    memcpy(hdr, "RIFF", 4); memcpy(hdr + 8, "WAVEfmt ", 8);
    uint32_t v = 16; memcpy(hdr + 16, &v, 4);
    uint16_t w = 1;  memcpy(hdr + 20, &w, 2);   /* PCM */
    w = 1;           memcpy(hdr + 22, &w, 2);   /* mono */
    v = (uint32_t)rate; memcpy(hdr + 24, &v, 4);
    v = (uint32_t)rate * 2; memcpy(hdr + 28, &v, 4);
    w = 2;           memcpy(hdr + 32, &w, 2);
    w = 16;          memcpy(hdr + 34, &w, 2);
    memcpy(hdr + 36, "data", 4);
    fwrite(hdr, 1, 44, g_wav);
}

static void wav_write(const int16_t *p, int n)
{
    if (!g_wav) return;
    fwrite(p, sizeof(int16_t), (size_t)n, g_wav);
    g_wav_samples += (uint32_t)n;
}

static void wav_end(void)
{
    if (!g_wav) return;
    uint32_t v = 36 + g_wav_samples * 2; fseek(g_wav, 4, SEEK_SET);  fwrite(&v, 4, 1, g_wav);
    v = g_wav_samples * 2;               fseek(g_wav, 40, SEEK_SET); fwrite(&v, 4, 1, g_wav);
    fclose(g_wav);
    g_wav = NULL;
    printf("[dump-061] wrote %u samples\n", g_wav_samples);
}

static void drain_061_to_wav(void)
{
    int16_t buf[256];
    for (;;) {
        int got = nc3_dsp_audio(buf, 256);
        if (got <= 0) break;
        wav_write(buf, got);
        if (got < 256) break;
    }
}

int main(int argc, char *argv[])
{
    int total_ms = 20000;
    const char *dump061 = NULL, *dump_lcd = NULL;
    std::vector<char *> args;
    args.push_back(argv[0]);
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--ms") && i + 1 < argc) { total_ms = atoi(argv[++i]); }
        else if (!strcmp(argv[i], "--press") && i + 3 < argc) {
            PressKey k; k.ms = atoi(argv[i + 1]); k.y = atoi(argv[i + 2]);
            k.x = atoi(argv[i + 3]); k.hold = 120;
            g_keys.push_back(k); i += 3;
        }
        else if (!strcmp(argv[i], "--dump-061") && i + 1 < argc) { dump061 = argv[++i]; }
        else if (!strcmp(argv[i], "--dump-lcd") && i + 1 < argc) { dump_lcd = argv[++i]; }
        else args.push_back(argv[i]);
    }
    process_args((int)args.size(), args.data());

    dsp061_drain_disabled = 1;
    LoadNC2k();

    if (dump061) wav_begin(dump061, 36790);

    for (int t = 0; t < total_ms; t++) {
        for (size_t i = 0; i < g_keys.size(); i++) {
            PressKey &k = g_keys[i];
            if (t == k.ms) SetKeyWayback(k.y, k.x, true);
            if (t == k.ms + k.hold) SetKeyWayback(k.y, k.x, false);
        }
        RunTimeSlice(1);
        for (size_t i = 0; i < g_keys.size(); i++) {
            PressKey &k = g_keys[i];
            if (t == k.ms + 100) printf("[key-probe] (%d,%d) -> $C7=%02X $03E3=%02X\n", k.y, k.x, Peek16(0x00C7), Peek16(0x03E3));
        }
        if (dump061) drain_061_to_wav();
    }

    wav_end();
    printf("[headless] %d ms emulated, 6502 cycles=%llu\n",
           total_ms, (unsigned long long)nc2k_states.cycles);
    if (nc3_dsp_up()) printf("[headless] 061 sample rate = %u\n", nc3_dsp_sample_rate());
    if (dump_lcd) {
        uint8_t buf[1600];
        if (CopyLcdBuffer(buf)) {
            FILE *f = fopen(dump_lcd, "wb");
            if (f) { fwrite(buf, 1, sizeof buf, f); fclose(f); printf("[dump-lcd] wrote %s\n", dump_lcd); }
        }
    }
    return 0;
}

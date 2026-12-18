/*
 * Minimal headless harness for regression tests.
 *
 *   nc2000_headless --nc3000 --rom <path> --ms 20000 [--hold 120] \
 *       --press 6500 5 6 --press 12000 5 1 ... \
 *       [--cmd-at 30000 "call1 04 10"] [--dump-ram 0x3F0 1 out.bin] \
 *       [--dsp-trace] [--dump-061 out.wav | --dump-061-raw codes.wav] [--dump-lcd f.bmp] \
 *       [--dsp-play 12000 stream.bin] [--mix-test | --mix-jitter]
 *
 * Runs emulated time in 1 ms slices (no SDL window, no audio device), drives the
 * key matrix directly. --dump-061 preserves playback duration across rate
 * changes. --dump-061-raw preserves each original SPCE061A DAC code.
 *
 * The options mirror the old standalone tree's headless harness
 * (WQX_NC3K_SYS/src_nc3000/headless/main_headless.cpp) so its regression
 * baselines can be replayed here:
 *
 *   dictionary pronunciation:
 *     --ms 20000 --hold 120 --press 6500 5 6 --press 12000 5 1 \
 *     --press 13500 5 0 --press 15000 0 5 --press 16500 5 1 \
 *     --press 17000 2 3 --press 18000 2 3 --dump-061 out\x.wav
 *     use --dump-061-raw for sample-by-sample regression comparisons
 */
#include <SDL2/SDL.h>
#include "comm.h"
#include "nc2000.h"
#include "state.h"
#include "cmd.h"
#include "sound.h"
#include "dsp061_bridge.h"
#include "dac_capture.h"
#include "mem.h"
#include "display.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <string>
#include <vector>

extern nc2k_states_t nc2k_states;
extern int dsp061_drain_disabled;
/* sound.cpp: 061 stream statistics + the virtual-sound-card consume hook */
extern unsigned dsp061_starves, dsp061_consumed, dsp061_pushed, dsp061_overruns;
extern "C" void dsp061_mix_consume(int frames);
extern "C" int dsp061_queue_len(void);
void SetKeyWayback(int code_y, int code_x, bool down_or_up);
void process_args(int argc, char *argv[]);

/* cmd.cpp / key_new.cpp / console.cpp reference these GUI globals */
SDL_Window *window = nullptr;
uint8_t lcd_buf[SCREEN_WIDTH * SCREEN_HEIGHT / 8 * 2];

struct PressKey { int ms; int y; int x; };

static std::vector<PressKey> g_keys;

/* ---- WAV writer ------------------------------------------------------- */
static FILE *g_wav = NULL;
static uint32_t g_wav_samples = 0;
static DacCapture capture;
static bool wav_error;

static void wav_sample(int16_t sample)
{
    if (wav_error) return;
    if (g_wav_samples >= (UINT32_MAX - 36) / 2 ||
        fwrite(&sample, sizeof sample, 1, g_wav) != 1) {
        wav_error = true;
        return;
    }
    ++g_wav_samples;
}

static void capture_061(int16_t sample, uint32_t rate, int fresh)
{
    capture.push(sample, rate, fresh != 0, wav_sample);
}

static void wav_begin(const char *path)
{
    g_wav = fopen(path, "wb");
    if (!g_wav) { printf("cannot write %s\n", path); return; }
    uint8_t hdr[44] = {0};
    memcpy(hdr, "RIFF", 4); memcpy(hdr + 8, "WAVEfmt ", 8);
    uint32_t v = 16; memcpy(hdr + 16, &v, 4);
    uint16_t w = 1;  memcpy(hdr + 20, &w, 2);   /* PCM */
    w = 1;           memcpy(hdr + 22, &w, 2);   /* mono */
    w = 2;           memcpy(hdr + 32, &w, 2);
    w = 16;          memcpy(hdr + 34, &w, 2);
    memcpy(hdr + 36, "data", 4);
    if (fwrite(hdr, 1, 44, g_wav) != 44) wav_error = true;
    nc3_dsp_set_capture(capture_061);
}

static void wav_end(void)
{
    if (!g_wav) return;
    nc3_dsp_set_capture(nullptr);
    const uint32_t wav_rate = capture.rate ? capture.rate : 31958;
    uint32_t v = wav_rate;             fseek(g_wav, 24, SEEK_SET); fwrite(&v, 4, 1, g_wav);
    v = wav_rate * 2;                  fseek(g_wav, 28, SEEK_SET); fwrite(&v, 4, 1, g_wav);
    v = 36 + g_wav_samples * 2;          fseek(g_wav, 4, SEEK_SET);  fwrite(&v, 4, 1, g_wav);
    v = g_wav_samples * 2;               fseek(g_wav, 40, SEEK_SET); fwrite(&v, 4, 1, g_wav);
    if (ferror(g_wav)) wav_error = true;
    if (fclose(g_wav)) wav_error = true;
    g_wav = NULL;
    if (wav_error) { fprintf(stderr, "cannot finish 061 WAV\n"); return; }
    printf("[dump-061] wrote %u samples @ %u Hz\n", g_wav_samples, wav_rate);
}

static bool bounded_number(const char *arg, unsigned limit, uint32_t &value)
{
    char *end;
    long n = strtol(arg, &end, 0);
    if (arg == end || *end || n < 0 || (unsigned long)n > limit) return false;
    value = (uint32_t)n;
    return true;
}

int main(int argc, char *argv[])
{
    int total_ms = 20000;
    int key_hold = 150;
    const char *dump061 = NULL, *dump_lcd = NULL;
    uint32_t dump_ram_start = 0, dump_ram_len = 0;
    std::string dump_ram_path;
    struct CmdEv { int ms; std::string cmd; };
    std::vector<CmdEv> cmd_events;          /* --cmd-at <ms> "<emulator cmd>" */
    int play_at_ms = -1;
    std::string play_file;
    std::vector<uint8_t> play_data;
    struct SnapEv { int ms; std::string path; };
    std::vector<SnapEv> snaps;              /* --snap-at <ms> <file>: 64 KB cpu view */
    int mix_test = 0;                       /* --mix-test: virtual 44.1 kHz consumer */
    bool mix_jitter = false;
    std::vector<char *> args;
    args.push_back(argv[0]);
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--ms") && i + 1 < argc) { total_ms = atoi(argv[++i]); }
        else if (!strcmp(argv[i], "--hold") && i + 1 < argc) { key_hold = atoi(argv[++i]); }
        else if (!strcmp(argv[i], "--press") && i + 3 < argc) {
            uint32_t y, x;
            if (!bounded_number(argv[i + 2], 7, y) || !bounded_number(argv[i + 3], 7, x)) {
                fprintf(stderr, "--press row and column must be 0..7\n");
                return 2;
            }
            g_keys.push_back({atoi(argv[i + 1]), (int)y, (int)x}); i += 3;
        }
        else if (!strcmp(argv[i], "--cmd-at") && i + 2 < argc) {
            CmdEv e; e.ms = atoi(argv[i + 1]); e.cmd = argv[i + 2];
            cmd_events.push_back(e); i += 2;
        }
        else if (!strcmp(argv[i], "--dump-ram") && i + 3 < argc) {
            if (!bounded_number(argv[i + 1], 0xffff, dump_ram_start) ||
                !bounded_number(argv[i + 2], 0x10000 - dump_ram_start, dump_ram_len)) {
                fprintf(stderr, "--dump-ram range must fit in the 64 KiB address space\n");
                return 2;
            }
            dump_ram_path = argv[i + 3];
            i += 3;
        }
        else if (!strcmp(argv[i], "--dsp-trace")) { nc3_dsp_verbose = 1; }
        else if (!strcmp(argv[i], "--mix-test")) { mix_test = 1; }
        else if (!strcmp(argv[i], "--mix-jitter")) { mix_test = 1; mix_jitter = true; }
        else if ((!strcmp(argv[i], "--dump-061") || !strcmp(argv[i], "--dump-061-raw")) && i + 1 < argc) {
            capture.raw = !strcmp(argv[i], "--dump-061-raw");
            dump061 = argv[++i];
        }
        else if (!strcmp(argv[i], "--dump-lcd") && i + 1 < argc) { dump_lcd = argv[++i]; }
        else if (!strcmp(argv[i], "--dsp-play") && i + 2 < argc) {
            play_at_ms = atoi(argv[i + 1]);
            play_file = argv[i + 2];
            i += 2;
        }
        else if (!strcmp(argv[i], "--snap-at") && i + 2 < argc) {
            SnapEv e; e.ms = atoi(argv[i + 1]); e.path = argv[i + 2];
            snaps.push_back(e); i += 2;
        }
        else args.push_back(argv[i]);
    }
    process_args((int)args.size(), args.data());

    LoadNC2k();

    if (play_at_ms >= 0) {
        FILE *f = fopen(play_file.c_str(), "rb");
        if (!f) { printf("cannot read %s\n", play_file.c_str()); return 2; }
        fseek(f, 0, SEEK_END);
        long sz = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (sz < 18 || sz % 18 || (uint64_t)sz > UINT32_MAX) {
            fclose(f);
            fprintf(stderr, "--dsp-play requires complete 18-byte frames\n");
            return 2;
        }
        play_data.resize((size_t)sz);
        if (fread(play_data.data(), 1, play_data.size(), f) != play_data.size()) {
            fclose(f);
            fprintf(stderr, "short read from %s\n", play_file.c_str());
            return 2;
        }
        fclose(f);
        printf("dsp-play: %ld bytes (%ld frames) loaded\n", sz, sz / 18);
    }

    /* Capture directly at the DAC latch so the rate belongs to this sample. */
    if (dump061) {
        dsp061_drain_disabled = 1;
        wav_begin(dump061);
        if (!g_wav) return 2;
    }
    else if (mix_test) dsp061_drain_disabled = 0;   /* virtual sound card below */
    else dsp061_drain_disabled = 1;   /* headless has no audio device at all */

    int mix_acc = 0, qmin = 1 << 30, qmax = 0;
    for (int t = 0; t < total_ms; t++) {
        for (size_t i = 0; i < g_keys.size(); i++) {
            PressKey &k = g_keys[i];
            if (t == k.ms) SetKeyWayback(k.y, k.x, true);
            if (t == (int64_t)k.ms + key_hold) SetKeyWayback(k.y, k.x, false);
        }
        RunTimeSlice(1);
        for (size_t ci = 0; ci < cmd_events.size(); ci++) {
            if (t == cmd_events[ci].ms) {
                printf("[%d ms] EMULATOR CMD: %s\n", t, cmd_events[ci].cmd.c_str());
                fflush(stdout);
                handle_cmd(cmd_events[ci].cmd);
                fflush(stdout);
            }
        }
        if (t == play_at_ms && !nc3_dsp_play_begin(play_data.data(), (uint32_t)play_data.size())) {
            fprintf(stderr, "could not start DSP playback\n");
            wav_end();
            return 2;
        }
        for (size_t si = 0; si < snaps.size(); si++) {
            if (t == snaps[si].ms) {
                FILE *f = fopen(snaps[si].path.c_str(), "wb");
                if (f) {
                    for (int b = 0; b < 8; b++) fwrite(memmap[b], 1, 0x2000, f);
                    fclose(f);
                    printf("[%d ms] mem image -> %s\n", t, snaps[si].path.c_str());
                } else printf("[%d ms] cannot write %s\n", t, snaps[si].path.c_str());
            }
        }
        if (play_at_ms >= 0 && t >= play_at_ms) nc3_dsp_play_tick();
        if (mix_test) {
            if (mix_jitter) {
                /* SDL requests whole blocks. Vary the callback phase by
                 * +/- 9 ms and run the device clock 0.1% fast. */
                const int block = 1024;
                const int jitter = (t / 137 % 2 ? 9 : -9) * 44100;
                mix_acc += 44144;
                while (mix_acc + jitter >= block * 1000) {
                    dsp061_mix_consume(block);
                    mix_acc -= block * 1000;
                }
            } else {
                mix_acc += 44100;
                int n = mix_acc / 1000; mix_acc %= 1000;
                dsp061_mix_consume(n);
            }
            int q = dsp061_queue_len();
            if (q < qmin) qmin = q;
            if (q > qmax) qmax = q;
            if (t % 1000 == 999) {
                static unsigned pu_sec = 0, co_sec = 0, st_sec = 0;
                printf("[mix] t=%5ds q=%5d push+%5u cons+%5u starv+%5u\n",
                       t / 1000 + 1, q, dsp061_pushed - pu_sec,
                       dsp061_consumed - co_sec, dsp061_starves - st_sec);
                fflush(stdout);
                pu_sec = dsp061_pushed; co_sec = dsp061_consumed; st_sec = dsp061_starves;
            }
        }
    }

    wav_end();
    printf("[headless] %d ms emulated, 6502 cycles=%llu\n",
           total_ms, (unsigned long long)nc2k_states.cycles);
    if (nc3_dsp_up()) printf("[headless] 061 sample rate = %u\n", nc3_dsp_sample_rate());
    if (mix_test)
        printf("[mix-test] produced=%u consumed=%u starves=%u overruns=%u qmin=%d qmax=%d\n",
               dsp061_pushed, dsp061_consumed, dsp061_starves, dsp061_overruns,
               qmin == (1 << 30) ? 0 : qmin, qmax);
    nc3_dsp_stats();

    if (dump_ram_len) {
        FILE *f = fopen(dump_ram_path.c_str(), "wb");
        if (!f) { printf("cannot write %s\n", dump_ram_path.c_str()); }
        else {
            for (uint32_t k = 0; k < dump_ram_len; k++) {
                uint8_t v = Peek16((uint16_t)(dump_ram_start + k));
                fwrite(&v, 1, 1, f);
            }
            fclose(f);
            printf("dumped %u bytes from $%04X to %s\n",
                   dump_ram_len, dump_ram_start, dump_ram_path.c_str());
        }
    }
    if (dump_lcd) {
        uint8_t buf[sizeof lcd_buf];
        if (CopyLcdBuffer(buf)) {
            FILE *f = fopen(dump_lcd, "wb");
            if (f) { fwrite(buf, 1, get_lcd_segment_size() * (SCREEN_HEIGHT / 8), f); fclose(f); printf("[dump-lcd] wrote %s\n", dump_lcd); }
        }
    }
    return wav_error ? 2 : 0;
}

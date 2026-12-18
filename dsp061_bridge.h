/*
 * dsp061_bridge.h - glues the vendored SPCE061A core (dsp061/) into the
 * NC2000 emulator's NC3000 model.
 *
 * The real NC3000 has a 6502 main SoC plus an SPCE061A "voice DSP" that
 * decodes S600/S200/MS01/A1600 streams and drives the speaker.  They talk
 * over the main CPU's UART at IO $3A-$3D, with two handshake lines on the
 * main CPU's port 3 ($0E bit4 = busy from the DSP) and $0E bit3 (DSP /RESET).
 *
 * This is a port of the old standalone tree's spce061_bridge.cpp
 * (WQX_NC3K_SYS/src_nc3000/spce061_bridge.cpp); the 061 core itself is
 * identical, only the firmware-image loading differs (a file here instead of
 * a compiled-in array).
 *
 * All functions are no-ops unless nc3000mode && a firmware image was loaded.
 */
#ifndef DSP061_BRIDGE_H
#define DSP061_BRIDGE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Start (or restart) the 061.  Called at cold boot and on every rising edge of
 * the /RESET line ($0E bit3).  Returns 1 if a firmware image was found. */
int nc3_dsp_boot(void);

/* 1 while the 061 is running. */
int nc3_dsp_up(void);

/* How many 061 instructions this many main-CPU cycles are worth (49.152 MHz
 * crystal vs the main clock). */
int nc3_dsp_insns_for(uint64_t main_cycles);

/* Advance the 061 by `steps` instructions (one emulated time slice). */
void nc3_dsp_run(int steps);

/* $0E bit4: 1 = the 061's receive ring is full, do not send. */
int nc3_dsp_ready(void);

/* $3B/$3C status bit: 1 = a byte has arrived from the 061.  The BIOS polls
 * this with no timeout, so every call also lets the chip run a little — that
 * is how a reply ever gets produced. */
int nc3_dsp_rx_ready(void);

/* One byte out of / into the link ($3A). */
uint8_t nc3_dsp_read(void);
int nc3_dsp_write(uint8_t byte);

/* DAC rate the firmware programmed (0 if the 061 is not running). */
uint32_t nc3_dsp_sample_rate(void);

/* Pull up to n mono samples from the 061's DAC ring; returns how many were
 * written (the rest of out[] is zeroed). */
int nc3_dsp_audio(int16_t *out, int n);

/* Headless capture replaces the ring and follows the firmware through resets.
 * fresh distinguishes a newly latched write from a held code. */
typedef void (*nc3_dsp_capture_fn)(int16_t sample, uint32_t rate, int fresh);
void nc3_dsp_set_capture(nc3_dsp_capture_fn capture);

/* Human-readable link/dac/perf summary ("[061] sent=%u recvd=%u ..."). */
void nc3_dsp_stats(void);

/* Feed a raw S600/S200 voice stream straight to the 061 (headless --dsp-play,
 * and a debugging hook).  `data` is 18-byte frames. */
int  nc3_dsp_play_begin(const uint8_t *data, uint32_t len);
void nc3_dsp_play_tick(void);          /* call once per emulated millisecond */
int  nc3_dsp_play_active(void);

/* Per-byte [6502>061] / [061>6502] trace (headless --dsp-trace). */
extern int nc3_dsp_verbose;

/* Set by the settings parser (--dsp-fw / NC3_DSP_FW); empty = auto. */
extern const char *nc3_dsp_fw_path;

#ifdef __cplusplus
}
#endif

#endif /* DSP061_BRIDGE_H */

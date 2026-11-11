/*
 * dsp061_bridge.h - glues the vendored SPCE061A core (dsp061/) into the
 * NC2000 emulator's NC3000 model.
 *
 * The real NC3000 has a 6502 main SoC plus an SPCE061A "voice DSP" that
 * decodes S600/S200/MS01/A1600 streams and drives the speaker.  They talk
 * over the main CPU's UART at IO $3A-$3D, with two handshake lines on the
 * main CPU's port 3 ($0E bit4 = busy from the DSP) and $0E bit3 (DSP /RESET).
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

/* One byte out of / into the link ($3A). */
uint8_t nc3_dsp_read(void);
int nc3_dsp_write(uint8_t byte);

/* DAC rate the firmware programmed (0 if the 061 is not running). */
uint32_t nc3_dsp_sample_rate(void);

/* Pull up to n mono samples from the 061's DAC ring; returns how many were
 * written (the rest of out[] is zeroed). */
int nc3_dsp_audio(int16_t *out, int n);

/* Set by the settings parser (--dsp-fw / NC3_DSP_FW); empty = auto. */
extern const char *nc3_dsp_fw_path;

#ifdef __cplusplus
}
#endif

#endif /* DSP061_BRIDGE_H */

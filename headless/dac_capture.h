#ifndef NC3_DAC_CAPTURE_H
#define NC3_DAC_CAPTURE_H

#include <stdint.h>

/* A WAV file has one rate. Keep the first active stream's rate and hold each
 * DAC code for its original period across rate switches. A run of held
 * samples is committed only when the firmware supplies another code: the
 * extra time spent running the harness after playback is not part of a clip. */
struct DacCapture {
    uint32_t rate = 0;
    uint32_t source = 0;
    uint32_t phase = 0;
    uint64_t pending = 0;
    int16_t held = 0;
    bool raw = false;

    template<class Emit>
    void push(int16_t sample, uint32_t hz, bool fresh, Emit emit)
    {
        /* Boot can emit a direct DAC write before Timer A is configured. */
        if (!hz) hz = source ? source : 31958;
        if (raw) {
            if (hz > rate) rate = hz;
            emit(sample);
            return;
        }
        if (!rate) rate = hz;
        if (source != hz) {
            if (source) phase = (uint32_t)((uint64_t)phase * hz / source);
            source = hz;
        }
        phase += rate;
        uint32_t copies = phase / hz;
        phase %= hz;
        if (!fresh) {
            pending += copies;
            return;
        }
        while (pending) {
            emit(held);
            --pending;
        }
        held = sample;
        while (copies--) emit(sample);
    }
};
#endif

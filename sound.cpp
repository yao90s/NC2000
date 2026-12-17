#include "comm.h"
#include "dsp/dsp.h"
#include "state.h"
#include "dsp061_bridge.h"
#include <SDL2/SDL.h>
#include <atomic>

extern nc2k_states_t nc2k_states;

static SDL_AudioDeviceID g_audio_device = 0;
static FILE *audio_dump_fp; //for dump data
/*
=============
beeper
=============
*/
struct BeeperSignal{
    long long cycle;
    int value;
};

static BeeperSignal last_beeper{};
static deque<signed short> sound_stream_beeper;
/*buffer to SDL_QueueAudio */
//static vector<signed short> beeper_buffer; 

/*filter out DC signal*/
double filter_beeper(double in){
	static double cuttmp=-8000;
	static double cutoff=2.0*3.141592654*40/BEEPER_AUDIO_HZ;
	double val=in-cuttmp;
	cuttmp+=cutoff*val;
	return val;
}
/*
double filter_dsp(double in){
	static double cuttmp=0;
	static double cutoff=2.0*3.141592654*40/DSP_AUDIO_HZ;
	double val=in-cuttmp;
	cuttmp+=cutoff*val;
	return val;
}*/
/*
==============
dsp
==============
*/

Dsp dsp; //make it non-static for dsp_test

static deque<signed short> sound_stream_dsp_wqx;
static deque<signed short> sound_stream_dsp_host;
/*
static long long last_audio_queue_check_time=0;
static long long last_audio_queue_increase_time=0;
static int target_audio_queue_size_shrink_thres=2000;
static int target_audio_queue_size=10000;
static int target_audio_queue_size_min=5000;
static int target_audio_queue_size_max=20000;
static int min_audio_queue_size_observed=int_inf;*/


void manipulate_beeper(int a){
    long long current_cycle=nc2k_states.cycles;
	//note: (BEEPER_AUDIO_HZ+20) is to make it a bit larger, so that queue will not drain because of clock mismatch
    int CYCLES_SECOND_adjusted= CYCLES_SECOND;
    /*if(fast_forward && fast_forward_limit!=0){
        CYCLES_SECOND_adjusted= CYCLES_SECOND*fast_forward_limit;
    }else if(speed_multiplier!=1.0){
        CYCLES_SECOND_adjusted= CYCLES_SECOND*speed_multiplier;
    }*/
    CYCLES_SECOND_adjusted= int(CYCLES_SECOND*speed_multiplier);
    long long samples_start=last_beeper.cycle*(BEEPER_AUDIO_HZ+20)/(CYCLES_SECOND_adjusted);
    long long samples_end=current_cycle*(BEEPER_AUDIO_HZ+20)/(CYCLES_SECOND_adjusted);
    //printf("%lld, %d  %lld %lld\n",current_cycle -last_beeper.cycle, nc1020_states.cycles, samples_start,samples_end);
    last_beeper.cycle=current_cycle;

    if (g_audio_device) SDL_LockAudioDevice(g_audio_device);
    for(int i=0;i<(samples_end-samples_start);i++){
        if(sound_stream_beeper.size() > 4096) {//avoid beeper queue too large. 4096 samples =~ 90ms
            break;
        }
        sound_stream_beeper.push_back(8000*last_beeper.value);
    }
    if (g_audio_device) SDL_UnlockAudioDevice(g_audio_device);

    last_beeper.value=a;
}

void beeper_on_io_write(int a){
    if (a!=last_beeper.value){
        long long current_cycle=nc2k_states.cycles;
        //printf("%lld %lld, %d!!!!!!!!!!!\n",current_cycle, last_beeper.cycle, a);
    }
    manipulate_beeper(a);
}

void reset_dsp(){
    dsp.reset();
}
void write_data_to_dsp(uint8_t high,uint8_t low){
    dsp.write(high,low);
}

/*
 * NC3000: the SPCE061A produces signed 16 bit samples at whatever rate its
 * firmware programmed into TimerA (~32 kHz for S200, ~36.8 kHz for the S600
 * word decoder, ~63.8 kHz for A1600/MS01 music).  They land here and are
 * resampled to the 44.1 kHz output device by audio_mix_cb.
 *
 * The queue is deliberately short (a few tens of ms): the firmware polls the
 * DSP's busy line, so the decoder never gets far ahead of the DAC.
 */
static deque<signed short> sound_stream_dsp061;
// Only the emulation thread may read the live DSP registers during playback.
static std::atomic<uint32_t> dsp061_mix_rate{0};
/* 64000 samples = 1.0 s @64 kHz; last-resort guard only (the backpressure in
 * dsp061_bridge keeps it near 3000). */
static const size_t dsp061_max_queue = 64000;

extern "C" int dsp061_queue_len(void) {
    if (g_audio_device) SDL_LockAudioDevice(g_audio_device);
    int count = (int)sound_stream_dsp061.size();
    if (g_audio_device) SDL_UnlockAudioDevice(g_audio_device);
    return count;
}

/* Playback stopped: fade the not-yet-played tail out instead of letting the
 * resampler replay it at the 8 kHz idle rate (that is the "noise after
 * quitting a game" artifact). */
extern "C" void dsp061_flush_queue(void) {
    if (g_audio_device) SDL_LockAudioDevice(g_audio_device);
    if (!sound_stream_dsp061.empty()) {
        int16_t last = sound_stream_dsp061.back();
        sound_stream_dsp061.clear();
        const int n = 96;
        for (int i = 0; i < n; i++)
            sound_stream_dsp061.push_back((int16_t)((int32_t)last * (n - i) / n));
    }
    if (g_audio_device) SDL_UnlockAudioDevice(g_audio_device);
}

/*
 * ---- SPCE061A stream statistics -------------------------------------------
 * Produced/consumed counts and, most importantly, `dsp061_starves`: the output
 * resampler needed a new input sample and the queue was empty.  A rising
 * starve count is exactly what "声音很卡" sounds like (the resampler has to
 * substitute 0).  NC3_SND_DEBUG=1 prints these once in a while.
 */
unsigned dsp061_starves = 0;
unsigned dsp061_consumed = 0;
unsigned dsp061_pushed = 0;
unsigned dsp061_overruns = 0;

int dsp061_drain_disabled = 0;   /* headless tool taps the ring itself */
static void drain_dsp061_audio(void) {
    if(dsp061_drain_disabled) return;
    dsp061_mix_rate.store(nc3_dsp_sample_rate(), std::memory_order_relaxed);
    signed short tmp[128];
    for (int guard = 0; guard < 8; guard++) {
        int got = nc3_dsp_audio(tmp, 128);
        if (got <= 0) break;
        if (g_audio_device) SDL_LockAudioDevice(g_audio_device);
        for (int i = 0; i < got; i++) {
            if (sound_stream_dsp061.size() >= dsp061_max_queue) { dsp061_overruns++; continue; }
            sound_stream_dsp061.push_back(tmp[i]);
            dsp061_pushed++;
        }
        if (g_audio_device) SDL_UnlockAudioDevice(g_audio_device);
        if (got < 128) break;
    }
}

void post_cpu_run_sound_handling(){
    manipulate_beeper(last_beeper.value);
    if (nc3000mode) drain_dsp061_audio();
}

/*
void init_audio_dump_file(){
     audio_dump_fp=fopen("./audio1.dump","wb");
	 assert(audio_dump_fp!=0);
}
void close_audio_dump_file(){
     fclose(audio_dump_fp);
}
void write_audio_dump_file(unsigned char *p, int size){
    fwrite(p,size,1,audio_dump_fp);
}*/

const int dsp_busy_len_wqx = 5000; /* unit: samples */
const int dsp_drop_len_wqx = 10000;
const int dsp_drop_len_host = 10000;


// Linear resampler state for DSP -> output
static double g_dsp_phase = 0.0;  // in [0,1)
static float  g_dsp_s0 = 0.0f;    // last DSP sample
static float  g_dsp_s1 = 0.0f;    // next DSP sample (lookahead)

static const double g_dsp_ratio = (double)DSP_AUDIO_HZ / (double)BEEPER_AUDIO_HZ;

static inline Sint16 clamp_s16(int x) {
    if (x > 32767) return 32767;
    if (x < -32768) return -32768;
    return (Sint16)x;
}

void dsp_call_back(unsigned char* p, int len) {
	if (enable_debug_dsp) {
        static int cnt = 0;
        cnt++;
        if (cnt % 1000 == 0) {
            std::printf("dsp fifo_len_wqx=%d, fifo_len_host=%d\n", (int)sound_stream_dsp_wqx.size(), (int)sound_stream_dsp_host.size());
        }
        if(sound_stream_dsp_host.size() ==0) {
            printf("audio queue drain!!! fifo_len_wqx=%d \n", (int)sound_stream_dsp_wqx.size());
        }
    }

    const Sint16* in = (const Sint16*)p;
    const int samples = len / 2;

    for (int i = 0; i < samples; ++i) {
        //if this is too small, then dic's repeat prounce will be cut off
        //if this is too large, then sound will not be stopped immediately
        //(if wqx program doesn't respect dsp busy, then this is last resort to stop queueing)
        if (sound_stream_dsp_wqx.size() >= dsp_drop_len_wqx) {
            if (enable_debug_dsp) {
                std::printf("audio queue dropping (dsp fifo = %d)\n", (int)sound_stream_dsp_wqx.size());
            }
            break;
        }
        sound_stream_dsp_wqx.push_back(in[i]);
    }
}

//this function simulates the consumption speed of wqx dsp
//so that wqx will not feel the glitch of host's sound card processing speed
void dsp_move(int len /*unit sample*/){
    if (len <= 0 || sound_stream_dsp_wqx.empty()) return;
    if (g_audio_device) SDL_LockAudioDevice(g_audio_device);
    for(int i=0;i<len;i++){
        if(sound_stream_dsp_wqx.empty()) break;
        if(sound_stream_dsp_host.size() < dsp_drop_len_host) {
            sound_stream_dsp_host.push_back(sound_stream_dsp_wqx.front());
        }else {
            //cannot break here, need to pop sound_stream_dsp_wqx
        }
        sound_stream_dsp_wqx.pop_front();
    }
    if (g_audio_device) SDL_UnlockAudioDevice(g_audio_device);
}

// this value is tricky:
// if too small sdl will pop because queue too small
// if too large, then too many queued and sound cannot be stopped immediately.
// (some wqx program respect dsp busy, some doesn't)
bool sound_busy() {
	const int fifo_len = (int)sound_stream_dsp_wqx.size();
    return fifo_len > dsp_busy_len_wqx;
}

// Single audio mixing callback: pulls beeper (44100 Hz) and DSP (8 kHz), resamples DSP, mixes, clamps.
/*
 * One output frame of the SPCE061A stream.  The ratio follows whatever the 061
 * firmware programmed into TimerA (8 kHz idle .. 63.8 kHz music); the phase
 * and the two look-ahead samples are static so the stream stays continuous
 * across callbacks.  `dsp061_starves` counts the frames where a new input
 * sample was needed but the queue was empty (the resampler then uses 0) -
 * that is the measurable form of "声音很卡".
 */
static double g_061_phase = 0.0;
static float  g_061_s0 = 0.0f, g_061_s1 = 0.0f;
/* Last stream rate the 061 used.  The firmware drops TimerA back to ~8 kHz as
 * soon as it has decoded a clip, while most of the clip is still queued; using
 * the instantaneous rate would replay that tail 4.6x too slow ("声音很卡").
 * Latch the last *stream* rate (>= 12 kHz) and keep using it until the queue
 * drains.  Never latch the idle rate - that is the trap the old tree hit. */
static double g_061_stream_ratio = 0.0;

static inline int next_061_sample(double ratio)
{
    const double stream_min = 12000.0 / (double)BEEPER_AUDIO_HZ;
    if (ratio >= stream_min) g_061_stream_ratio = ratio;
    double use = ratio;
    if (g_061_stream_ratio > use) use = g_061_stream_ratio;   /* play the tail out */
    if (use <= 0.0) return 0;
    g_061_phase += use;
    while (g_061_phase >= 1.0) {
        g_061_phase -= 1.0;
        g_061_s0 = g_061_s1;
        if (!sound_stream_dsp061.empty()) {
            g_061_s1 = (float)sound_stream_dsp061.front();
            sound_stream_dsp061.pop_front();
            dsp061_consumed++;
        } else {
            g_061_s1 = 0.0f;          /* underrun: substitute silence */
            dsp061_starves++;
        }
    }
    /* Once the tail is fully drained, forget the latched rate. */
    if (sound_stream_dsp061.empty()) g_061_stream_ratio = 0.0;
    return (int)(g_061_s0 + (g_061_s1 - g_061_s0) * (float)g_061_phase);
}

/* Headless regression hook: consume `frames` output frames at the current DAC
 * rate *without* a sound card, using exactly the mixer's resampler.  This is
 * what lets the headless harness reproduce the GUI's audio timing. */
extern "C" void dsp061_mix_consume(int frames)
{
    if (!nc3000mode) return;
    uint32_t r061 = nc3_dsp_sample_rate();
    double ratio = (r061 >= 4000 && r061 <= 96000)
                 ? (double)r061 / (double)BEEPER_AUDIO_HZ : 0.0;
    for (int i = 0; i < frames; i++) (void)next_061_sample(ratio);
}

static void audio_mix_cb(void* userdata, Uint8* stream, int len_bytes) {
    // We open the device as AUDIO_S16LSB mono
    Sint16* out = (Sint16*)stream;
    const int frames = len_bytes / (int)sizeof(Sint16);

    // Clear output
    SDL_memset(stream, 0, len_bytes);
    static int last_beeper_sample=0;
    /* NC3000's SPCE061A stream: linear resampler, ratio follows the rate the
     * 061 firmware programmed (8 kHz idle .. 63.8 kHz music). */
    double g_061_ratio = 0.0;
    if (nc3000mode) {
        uint32_t r061 = dsp061_mix_rate.load(std::memory_order_relaxed);
        if (r061 >= 4000 && r061 <= 96000)
            g_061_ratio = (double)r061 / (double)BEEPER_AUDIO_HZ;
    }
    if (nc3000mode && getenv("NC3_SND_DEBUG")) {
        /* Queue health, printed a few times a second.  starv+ > 0 = the 061 is
         * not producing fast enough (choppy audio); ovr+ > 0 = the host side
         * is dropping samples. */
        static int blk = 0, qmax = 0;
        static unsigned pushed_last = 0, cons_last = 0, starv_last = 0, ovr_last = 0;
        int q = (int)sound_stream_dsp061.size();  // SDL holds the device lock here
        if (q > qmax) qmax = q;
        if ((blk++ % 25) == 0) {
            printf("[mix] ratio=%.3f q=%d qmax=%d push+%u cons+%u starv+%u ovr+%u\n",
                   g_061_ratio, q, qmax,
                   dsp061_pushed - pushed_last, dsp061_consumed - cons_last,
                   dsp061_starves - starv_last, dsp061_overruns - ovr_last);
            fflush(stdout);
            qmax = 0;
            pushed_last = dsp061_pushed; cons_last = dsp061_consumed;
            starv_last = dsp061_starves; ovr_last = dsp061_overruns;
        }
    }

    for (int i = 0; i < frames; ++i) {
        // 1) Beeper @ output rate (44100 Hz)
        int beeper_sample = 0;
		if(enable_beeper){
			if (!sound_stream_beeper.empty()) {
				beeper_sample = sound_stream_beeper.front();
				sound_stream_beeper.pop_front();
				last_beeper_sample=beeper_sample;
			}else{
				beeper_sample=last_beeper_sample;
			}
			beeper_sample=filter_beeper(beeper_sample);
		}

        // 2) DSP resample 8000 -> 44100 using linear interpolation with phase in [0,1)
        // Advance fractional position
        double dsp_ratio_adjusted=g_dsp_ratio;
        /*if(fast_forward && fast_forward_limit!=0){
            dsp_ratio_adjusted= dsp_ratio_adjusted*fast_forward_limit;
        }else if(speed_multiplier!=1.0){
            dsp_ratio_adjusted= dsp_ratio_adjusted*speed_multiplier;
        }*/
        g_dsp_phase += dsp_ratio_adjusted;
        // When phase crosses 1.0, we step to next DSP sample(s)
        while (g_dsp_phase >= 1.0) {
            g_dsp_phase -= 1.0;
            // shift look-back/forward window
            g_dsp_s0 = g_dsp_s1;
            if (!sound_stream_dsp_host.empty()) {
                g_dsp_s1 = (float)sound_stream_dsp_host.front();
                sound_stream_dsp_host.pop_front();
            } else {
                // If no new DSP sample
                g_dsp_s1 = 0;
            }
        }
        // Interpolate between s0 and s1
        float dsp_f = g_dsp_s0 + (g_dsp_s1 - g_dsp_s0) * (float)g_dsp_phase;

        //dsp_f=filter2(dsp_f);

        // 3) SPCE061A stream (NC3000), same linear interpolation
        int d061_sample = next_061_sample(g_061_ratio);

        // 4) Mix and clamp (you can add per-stream gains here if needed)
        int mixed = (int)(beeper_sample * beeper_volume + dsp_f * speaker_volume) + d061_sample;
        out[i] = clamp_s16(mixed);
    }
}

// Initialize one device with a callback, no SDL_mixer required.
void init_audio() {
    dsp.callback = dsp_call_back;

    SDL_AudioSpec desired_spec = {};
    desired_spec.freq = (int)BEEPER_AUDIO_HZ;   // Pick beeper rate to avoid resampling it
    desired_spec.format = AUDIO_S16LSB;
    desired_spec.channels = 1;                  // mono
    desired_spec.samples = 1024;
    desired_spec.callback = audio_mix_cb;
    desired_spec.userdata = nullptr;

    // Reset DSP resampler state
    g_dsp_phase = 0.0;
    g_dsp_s0 = 0.0f;
    g_dsp_s1 = 0.0f;

    if(g_audio_device){
        //if previous audio device is not correctly shutdhown.
        //only possible for emscripten version, because variables are kept across runs
        printf("re-used audio device from last run\n");
    } else {
        g_audio_device = SDL_OpenAudioDevice(nullptr, 0, &desired_spec, nullptr, 0);
    }
    if (!g_audio_device) {
        std::printf("SDL_OpenAudioDevice failed: %s\n", SDL_GetError());
        return;
    }

    SDL_PauseAudioDevice(g_audio_device, 0);
}

// Call on shutdown
void shutdown_audio() {
    if (g_audio_device) {
        SDL_CloseAudioDevice(g_audio_device);
        g_audio_device = 0;
    }
}


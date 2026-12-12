/* Gmachine core: drum synth + Euclidean sequencer, no platform dependency.
 * Synthesized drum voices taken from zoomy-fm1 (zoomy_core.c) — samples and
 * kits intentionally omitted. Euclidean patterns via euclid.c.
 *
 * Included by app.c (fm1-base unity build) and compiled standalone by
 * tests/test_core.c on the host, where GM_CORE_LIBM selects libm instead of
 * fm1-base's fastmath.h. Float only: the FM-1 FPU is single precision.
 * No malloc, no flash access — render is safe from the audio interrupt. */
#pragma once
#include <stdint.h>

#define Z_STEPS 16
#define Z_VOICES 10
#define Z_MAX_STEPS 32

enum {
    Z_KICK = 0,
    Z_TOM1,
    Z_SNARE,
    Z_TOM2,
    Z_CLOSED_HAT,
    Z_TOM3,
    Z_OPEN_HAT,
    Z_CRASH,
    Z_EXTRA1,
    Z_RIDE,
    Z_NVOICE
};

extern const char *const Z_VOICE_NAMES[Z_NVOICE];
extern const uint8_t Z_VOICE_PAD[Z_NVOICE];
extern const uint8_t Z_DISPLAY_ORDER[Z_NVOICE];

#define Z_BPM_MIN 40
#define Z_BPM_MAX 250

void z_init(float sample_rate_hz, uint32_t seed);
void z_set_bpm(int bpm);
int z_bpm(void);
void z_set_swing(int percent);          /* 0..50, delays odd 16ths */
int z_swing(void);

void z_set_playing(int on);
int z_playing(void);
int z_current_step(void);               /* last step fired, -1 stopped */

/* pattern bits: bit s of word v = step s of voice v has a hit (16-step grid) */
const uint16_t *z_pattern(void);
void z_pattern_set(const uint16_t words[Z_NVOICE]);
void z_toggle(int voice, int step);
void z_clear(void);

/* Euclidean per-voice lane: k pulses over n steps, with rotation. */
typedef struct {
    uint8_t k;
    uint8_t n;
    uint8_t rotation;
    uint8_t euclidean;  /* 1 = from eu_pattern, 0 = manual */
} z_lane_t;

void z_lane_get(int voice, z_lane_t *out);
int  z_lane_set(int voice, const z_lane_t *cfg);
void z_lane_set_euclid(int voice, uint8_t k, uint8_t n, uint8_t rotation);
int  z_lane_step_hit(int voice, int step);

#define Z_PARAM_MAX 8
typedef struct {
    const char *name;
    int16_t min, max, def;
} z_param_def_t;
int z_param_count(int voice);
const z_param_def_t *z_param_def(int voice, int i);
int z_param_get(int voice, int i);
void z_param_set(int voice, int i, int v);
void z_params_snapshot(int16_t synth[Z_NVOICE][Z_PARAM_MAX]);
void z_params_restore(const int16_t synth[Z_NVOICE][Z_PARAM_MAX]);

void z_trigger(int voice, float velocity);
float z_render_one(void);
void z_render_samples(float *dst, int n);
void z_silence(void);

int z_voice_active(int voice);
float z_voice_env(int voice);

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

enum { Z_ENGINE_ANA = 0, Z_ENGINE_FM = 1, Z_ENGINE_BRAIDS_PITCHED = 2, Z_ENGINE_BRAIDS_DRUM = 3 };

void z_init(float sample_rate_hz, uint32_t seed);
void z_set_bpm(int bpm);
int z_bpm(void);
void z_set_swing(int percent);          /* 0..50, delays odd 16ths */
int z_swing(void);
void z_set_engine(int engine);          /* UI “current” engine mirror */
int z_engine(void);
/* Per-track engine so tracks can mix ANA + FM + Braids while playing. */
void z_voice_set_engine(int track, int engine);
int z_voice_engine(int track);

/* Per-track base MIDI note (Braids pitched / drums). 0..127. */
void z_track_set_note(int track, int note);
int z_track_note(int track);
/* Trigger with explicit MIDI note (seq step pitch). */
void z_trigger_note(int track, float velocity, int midi_note);

void z_set_playing(int on);
int z_playing(void);
int z_current_step(void);               /* track-0 (kick) display step, -1 stopped */
uint32_t z_global_tick(void);           /* free-running 16th count while playing */

/* Tracks (independent lanes). Index 0..Z_NTRACK-1.
 * Each track has its own steps, engine, synth state, and a drum *kind*
 * (Z_KICK.. recipe). Two tracks may share a kind — fully separate copies. */
#define Z_NTRACK 8

/* Pattern bits: bit s of mask = step s has a hit. n may be 1..Z_MAX_STEPS.
 * Each track loops on its own n — no shared bar length / no gaps. */
const uint32_t *z_pattern(void);
uint32_t z_lane_mask(int track);
void z_pattern_set(const uint32_t words[Z_NTRACK]);
void z_toggle(int track, int step);
void z_clear(void);

void z_track_set_kind(int track, int kind); /* drum recipe Z_KICK..; keeps params */
int  z_track_kind(int track);
void z_track_reset_sound(int track); /* reload recipe EDIT/ADSR defaults */

/* Euclidean per-track lane: k pulses over n steps, with rotation.
 * n is also the lane's loop length (independent of other lanes). */
typedef struct {
    uint8_t k;
    uint8_t n;
    uint8_t rotation;
    uint8_t euclidean;  /* 1 = from eu_pattern, 0 = manual */
    uint8_t seq_on;     /* 1 = this lane is driven by the sequencer */
} z_lane_t;

void z_lane_get(int track, z_lane_t *out);
int  z_lane_set(int track, const z_lane_t *cfg);
void z_lane_set_euclid(int track, uint8_t k, uint8_t n, uint8_t rotation);
int  z_lane_step_hit(int track, int step);
int  z_lane_current_step(int track);    /* last fired step in this lane's cycle */
/* Deprecated one-track helper: sets kind on track 0 and keeps its pattern.
 * Prefer z_track_set_kind. */
void z_lane_retarget(int from_voice, int to_voice);

#define Z_PARAM_MAX 10
typedef struct {
    const char *name;
    int16_t min, max, def;
} z_param_def_t;
int z_param_count(int track);
const z_param_def_t *z_param_def(int track, int i);
int z_param_get(int track, int i);
void z_param_set(int track, int i, int v);
void z_params_snapshot(int16_t synth[Z_NTRACK][Z_PARAM_MAX]);
void z_params_restore(const int16_t synth[Z_NTRACK][Z_PARAM_MAX]);

/* Per-voice ADSR destinations (ENV page). Amp is audible; filt/pitch stored
 * + light modulation hooks. Values 0..100 (S = sustain level). */
enum { Z_DEST_AMP = 0, Z_DEST_FILT = 1, Z_DEST_PITCH = 2, Z_NDEST = 3 };
enum { Z_ADSR_A = 0, Z_ADSR_D = 1, Z_ADSR_S = 2, Z_ADSR_R = 3, Z_NADSR = 4 };
int z_adsr_get(int track, int dest, int which);
void z_adsr_set(int track, int dest, int which, int v);
void z_adsr_snapshot(int16_t out[Z_NTRACK][Z_NDEST][Z_NADSR]);
void z_adsr_restore(const int16_t in[Z_NTRACK][Z_NDEST][Z_NADSR]);

/* Per-track FILTER page (not EDIT). which: 0=CUTOFF 1=RES 2=MODE(LP/BP/HP). */
enum { Z_FILT_CUT = 0, Z_FILT_RES = 1, Z_FILT_MODE = 2 };
enum { Z_FILT_LP = 0, Z_FILT_BP = 1, Z_FILT_HP = 2 };
int z_filt_get(int track, int which);
void z_filt_set(int track, int which, int v);
void z_filt_snapshot(int16_t cut[Z_NTRACK], int16_t res[Z_NTRACK], uint8_t mode[Z_NTRACK]);
void z_filt_restore(const int16_t cut[Z_NTRACK], const int16_t res[Z_NTRACK], const uint8_t mode[Z_NTRACK]);

void z_trigger(int track, float velocity);
/* Optional hooks around sequencer hits (parameter locks). pre runs before
 * z_trigger when the step is ON; post runs after. lock_only runs when the
 * step is OFF but the app still wants to apply trigless locks. NULL = unused. */
typedef void (*z_hit_hook_fn)(int track, int step);
void z_set_hit_hooks(z_hit_hook_fn pre, z_hit_hook_fn post);
void z_set_lock_only_hook(z_hit_hook_fn lock_only);
float z_render_one(void);
void z_render_samples(float *dst, int n);
void z_silence(void);

int z_voice_active(int track);
float z_voice_env(int track);
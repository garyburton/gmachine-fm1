/* Gmachine core: zoomy-fm1 synth drum voices + Euclidean sequencer.
 * Samples/kits intentionally omitted. See gm_core.h.
 *
 * Analogue engine = Tone.js recipes from zoomy (MembraneSynth /
 * NoiseSynth / cheap MetalSynth stand-in / ride 2-op FM).
 * FM engine = dedicated 2-op FM voice set (MetalSynth-inspired hats/
 * cymbals; FM membrane kicks/toms). */
#include "gm_core.h"
#include "euclid.h"

#ifdef GM_CORE_LIBM
#include <math.h>
#define z_sinf sinf
#define z_expf expf
#define z_exp2f exp2f
#define z_fabsf fabsf
#else
#include "fastmath.h"
#define z_sinf fm_sinf
#define z_expf fm_expf
#define z_exp2f fm_exp2f
#define z_fabsf fm_fabsf
#endif

const char *const Z_VOICE_NAMES[Z_NVOICE] = {
    "KICK", "TOM1", "SNARE", "TOM2", "CLOSED HAT",
    "TOM3", "OPEN HAT", "CRASH", "EXTRA 1", "RIDE",
};
const uint8_t Z_VOICE_PAD[Z_NVOICE] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9};
const uint8_t Z_DISPLAY_ORDER[Z_NVOICE] = {
    Z_KICK, Z_SNARE, Z_CLOSED_HAT, Z_OPEN_HAT, Z_TOM1,
    Z_TOM2, Z_TOM3, Z_CRASH, Z_RIDE, Z_EXTRA1,
};

static float z_sr = 44100.0f;
static int z_bpm_v = 120;
static int z_swing_v = 0;
static int z_engine_v = Z_ENGINE_ANA;
static int z_playing_v = 0;
static int z_step_v = -1;                 /* kick lane display step */
static float z_step_left = 0.0f;
static uint32_t z_tick_v = 0;
static uint32_t z_pat[Z_NVOICE];
static z_lane_t z_lanes[Z_NVOICE];
static int z_lane_pos[Z_NVOICE];          /* next step index in each lane */
static int z_lane_disp[Z_NVOICE];         /* last fired step (-1 idle) */
static uint32_t z_rng = 0x9E3779B9u;
static uint32_t z_noise = 0x1234567u;

static float v_phase[Z_NVOICE];
static float v_phase2[Z_NVOICE];
static float v_freq[Z_NVOICE];
static float v_env[Z_NVOICE];
static float v_level[Z_NVOICE];
static float v_vel[Z_NVOICE];           /* last trigger velocity — live LEVEL apply */
static float v_hp_x1[Z_NVOICE], v_hp_y1[Z_NVOICE];
static float v_lp_y1[Z_NVOICE];
static float r_gain[Z_NVOICE];
static float r_tau[Z_NVOICE];
static float r_f0[Z_NVOICE];
static float r_f1[Z_NVOICE];
static float r_hp[Z_NVOICE];
static float r_decay_mul, r_pitch_mul, r_bright;
static float v_coeff[Z_NVOICE];
static uint16_t v_choke[Z_NVOICE];
static float v_pmul[Z_NVOICE];
static float v_fend[Z_NVOICE];
static float v_aux[Z_NVOICE], v_aux2[Z_NVOICE];
static float v_hp_coeff[Z_NVOICE];
static float v_click_env[Z_NVOICE], v_click_gain[Z_NVOICE], v_click_coeff[Z_NVOICE];
static float z_pitch_coeff;
static float v_fm_idx[Z_NVOICE];          /* 2-op FM modulation index */
static float v_fm_ratio[Z_NVOICE];        /* modulator / carrier */

static const z_param_def_t SYNTH_PARAMS[Z_NVOICE][Z_PARAM_MAX] = {
    /* name, min, max, def, env */
    /*KICK*/   {{"LEVEL",0,150,100,0},{"PITCH",-12,12,0,0},{"DECAY",10,250,100,1},{"CLICK",0,100,0,0}},
    /*TOM1*/   {{"LEVEL",0,150,100,0},{"PITCH",-12,12,0,0},{"DECAY",10,250,100,1},{"TONE",0,100,100,0}},
    /*SNARE*/  {{"LEVEL",0,150,100,0},{"DECAY",10,250,100,1},{"PITCH",-12,12,0,0},{"SNAP",0,100,100,0},{"BODY",0,100,100,0},{"BRIGHT",0,100,60,0}},
    /*TOM2*/   {{"LEVEL",0,150,100,0},{"PITCH",-12,12,0,0},{"DECAY",10,250,100,1},{"TONE",0,100,100,0}},
    /*CHAT*/   {{"LEVEL",0,150,100,0},{"DECAY",10,250,100,1},{"BRIGHT",0,100,50,0}},
    /*TOM3*/   {{"LEVEL",0,150,100,0},{"PITCH",-12,12,0,0},{"DECAY",10,250,100,1},{"TONE",0,100,100,0}},
    /*OHAT*/   {{"LEVEL",0,150,100,0},{"DECAY",10,250,100,1},{"BRIGHT",0,100,50,0}},
    /*CRASH*/  {{"LEVEL",0,150,100,0},{"DECAY",10,250,100,1},{"BRIGHT",0,100,50,0},{"METAL",0,100,50,0}},
    /*EXTRA*/  {{"LEVEL",0,150,100,0},{"PITCH",-12,12,0,0},{"DECAY",10,250,100,1},{"WAVE",0,100,100,0}},
    /*RIDE*/   {{"LEVEL",0,150,100,0},{"DECAY",10,250,100,1},{"PING",0,100,50,0},{"STICK",0,100,50,0}},
};
static const uint8_t SYNTH_PARAM_COUNT[Z_NVOICE] = {4, 4, 6, 4, 3, 4, 3, 4, 4, 4};
static int16_t sp_synth[Z_NVOICE][Z_PARAM_MAX];

static float z_white(void)
{
    z_noise = z_noise * 1664525u + 1013904223u;
    return (float)((int32_t)(z_noise >> 9) & 0x7FFFF) * (1.0f / 262144.0f) - 1.0f;
}

static void z_init_recipes(void)
{
    static const float G[Z_NVOICE] = {
        0.55f, 0.42f, 0.42f, 0.42f, 0.28f, 0.42f, 0.28f, 0.22f, 0.30f, 0.30f,
    };
    static const float TAU[Z_NVOICE] = {
        0.11f, 0.09f, 0.045f, 0.10f, 0.018f, 0.12f, 0.09f, 0.32f, 0.04f, 0.18f,
    };
    static const float F0[Z_NVOICE] = {
        120.0f, 82.0f, 190.0f, 69.0f, 0.0f, 58.0f, 0.0f, 0.0f, 880.0f, 980.0f,
    };
    static const float F1[Z_NVOICE] = {
        47.0f, 73.4f, 180.0f, 61.7f, 0.0f, 49.0f, 0.0f, 0.0f, 880.0f, 980.0f,
    };
    static const float HP[Z_NVOICE] = {
        0.0f, 0.0f, 0.60f, 0.0f, 0.45f, 0.0f, 0.45f, 0.30f, 0.0f, 0.0f,
    };
    int i;
    for (i = 0; i < Z_NVOICE; i++) {
        r_gain[i] = G[i]; r_tau[i] = TAU[i];
        r_f0[i] = F0[i]; r_f1[i] = F1[i]; r_hp[i] = HP[i];
    }
    r_decay_mul = 1.0f; r_pitch_mul = 1.0f; r_bright = 1.0f;
}

static void z_apply_lane(int voice)
{
    uint32_t mask = 0;
    z_lane_t *L = &z_lanes[voice];
    if (voice < 0 || voice >= Z_NVOICE) return;
    if (L->euclidean) {
        uint8_t n = L->n ? L->n : 16;
        if (n > Z_MAX_STEPS) n = Z_MAX_STEPS;
        eu_pattern(&mask, n, L->k, L->rotation);
        z_pat[voice] = mask;
    }
}

void z_init(float sample_rate_hz, uint32_t seed)
{
    int v, i;
    z_sr = sample_rate_hz > 8000.0f ? sample_rate_hz : 44100.0f;
    z_rng = seed ? seed : 0xC0FFEEU;
    z_noise = z_rng ^ 0xA5A5A5A5u;
    z_bpm_v = 120; z_swing_v = 0; z_engine_v = Z_ENGINE_ANA; z_playing_v = 0;
    z_step_v = -1; z_step_left = 0.0f; z_tick_v = 0;
    z_pitch_coeff = z_expf(-1.0f / (0.03f * z_sr));
    z_init_recipes();
    for (v = 0; v < Z_NVOICE; v++) {
        z_pat[v] = 0;
        z_lanes[v].k = 0; z_lanes[v].n = 16; z_lanes[v].rotation = 0;
        z_lanes[v].euclidean = 1; z_lanes[v].seq_on = 0;
        z_lane_pos[v] = 0; z_lane_disp[v] = -1;
        v_phase[v] = v_phase2[v] = v_freq[v] = v_env[v] = v_level[v] = 0.0f;
        v_vel[v] = 0.0f;
        v_hp_x1[v] = v_hp_y1[v] = v_lp_y1[v] = 0.0f;
        v_choke[v] = 0; v_pmul[v] = 1.0f; v_fend[v] = 0.0f;
        v_aux[v] = v_aux2[v] = 0.0f; v_hp_coeff[v] = 0.0f;
        v_click_env[v] = v_click_gain[v] = v_click_coeff[v] = 0.0f;
        v_fm_idx[v] = 0.0f; v_fm_ratio[v] = 1.0f;
        v_coeff[v] = 0.0f;
        for (i = 0; i < Z_PARAM_MAX; i++)
            sp_synth[v][i] = i < SYNTH_PARAM_COUNT[v] ? SYNTH_PARAMS[v][i].def : 0;
    }
    /* v1: single sequenced track = kick E(4,16) */
    z_lane_set_euclid(Z_KICK, 4, 16, 0);
    z_lanes[Z_KICK].seq_on = 1;
}

void z_set_bpm(int bpm)
{
    if (bpm < Z_BPM_MIN) bpm = Z_BPM_MIN;
    if (bpm > Z_BPM_MAX) bpm = Z_BPM_MAX;
    z_bpm_v = bpm;
}
int z_bpm(void) { return z_bpm_v; }

void z_set_swing(int percent)
{
    if (percent < 0) percent = 0;
    if (percent > 50) percent = 50;
    z_swing_v = percent;
}
int z_swing(void) { return z_swing_v; }

void z_set_engine(int engine)
{
    z_engine_v = (engine == Z_ENGINE_FM) ? Z_ENGINE_FM : Z_ENGINE_ANA;
}
int z_engine(void) { return z_engine_v; }

void z_set_playing(int on)
{
    int v;
    if (on && !z_playing_v) {
        z_step_v = -1;
        z_step_left = 0.0f;
        z_tick_v = 0;
        for (v = 0; v < Z_NVOICE; v++) {
            z_lane_pos[v] = 0;
            z_lane_disp[v] = -1;
        }
    }
    if (!on) {
        z_step_v = -1;
        for (v = 0; v < Z_NVOICE; v++)
            z_lane_disp[v] = -1;
    }
    z_playing_v = on ? 1 : 0;
}
int z_playing(void) { return z_playing_v; }
int z_current_step(void) { return z_step_v; }
uint32_t z_global_tick(void) { return z_tick_v; }

const uint32_t *z_pattern(void) { return z_pat; }
uint32_t z_lane_mask(int voice)
{
    if (voice < 0 || voice >= Z_NVOICE) return 0;
    return z_pat[voice];
}

void z_pattern_set(const uint32_t words[Z_NVOICE])
{
    int v;
    for (v = 0; v < Z_NVOICE; v++) {
        z_pat[v] = words[v];
        z_lanes[v].euclidean = 0;
    }
}

void z_toggle(int voice, int step)
{
    uint8_t n;
    if (voice < 0 || voice >= Z_NVOICE || step < 0) return;
    n = z_lanes[voice].n ? z_lanes[voice].n : 16;
    if (step >= (int)n || step >= Z_MAX_STEPS) return;
    z_lanes[voice].euclidean = 0;
    z_pat[voice] ^= (uint32_t)(1u << step);
}

void z_clear(void)
{
    int v;
    for (v = 0; v < Z_NVOICE; v++) {
        z_pat[v] = 0;
        z_lanes[v].k = 0; z_lanes[v].euclidean = 1;
        z_lanes[v].seq_on = 0; /* caller re-arms the selected track voice */
    }
}

void z_lane_get(int voice, z_lane_t *out)
{
    if (!out || voice < 0 || voice >= Z_NVOICE) return;
    *out = z_lanes[voice];
}

int z_lane_set(int voice, const z_lane_t *cfg)
{
    if (!cfg || voice < 0 || voice >= Z_NVOICE) return -1;
    z_lanes[voice] = *cfg;
    if (z_lanes[voice].n < 1) z_lanes[voice].n = 1;
    if (z_lanes[voice].n > Z_MAX_STEPS) z_lanes[voice].n = Z_MAX_STEPS;
    if (z_lanes[voice].euclidean) z_apply_lane(voice);
    return 0;
}

void z_lane_set_euclid(int voice, uint8_t k, uint8_t n, uint8_t rotation)
{
    z_lane_t L;
    if (voice < 0 || voice >= Z_NVOICE) return;
    if (n < 1) n = 1;
    if (n > Z_MAX_STEPS) n = Z_MAX_STEPS;
    if (k > n) k = n;
    rotation = (uint8_t)(n ? (rotation % n) : 0);
    L.k = k; L.n = n; L.rotation = rotation; L.euclidean = 1;
    L.seq_on = z_lanes[voice].seq_on;
    z_lane_set(voice, &L);
    if ((int)z_lane_pos[voice] >= (int)n)
        z_lane_pos[voice] = 0;
}

int z_lane_step_hit(int voice, int step)
{
    uint8_t n;
    if (voice < 0 || voice >= Z_NVOICE || step < 0) return 0;
    n = z_lanes[voice].n ? z_lanes[voice].n : 16;
    if (step >= (int)n || step >= Z_MAX_STEPS) return 0;
    return (z_pat[voice] & (1u << step)) ? 1 : 0;
}

int z_lane_current_step(int voice)
{
    if (voice < 0 || voice >= Z_NVOICE) return -1;
    return z_lane_disp[voice];
}

void z_lane_retarget(int from_voice, int to_voice)
{
    z_lane_t L;
    int i;
    if (from_voice < 0 || from_voice >= Z_NVOICE) return;
    if (to_voice < 0 || to_voice >= Z_NVOICE) return;
    if (from_voice == to_voice) {
        for (i = 0; i < Z_NVOICE; i++)
            z_lanes[i].seq_on = (i == to_voice) ? 1 : 0;
        return;
    }
    /* Copy track pattern + euclid params onto the new voice. */
    L = z_lanes[from_voice];
    L.seq_on = 1;
    z_lanes[to_voice] = L;
    z_pat[to_voice] = z_pat[from_voice];
    if (L.euclidean)
        z_apply_lane(to_voice);
    /* Keep the playhead so the groove doesn't restart. */
    z_lane_pos[to_voice] = z_lane_pos[from_voice];
    z_lane_disp[to_voice] = z_lane_disp[from_voice];
    for (i = 0; i < Z_NVOICE; i++)
        z_lanes[i].seq_on = (i == to_voice) ? 1 : 0;
}

int z_param_count(int voice)
{
    if (voice < 0 || voice >= Z_NVOICE) return 0;
    return SYNTH_PARAM_COUNT[voice];
}

static int z_count_group(int voice, int want_env)
{
    int i, n = 0, c;
    if (voice < 0 || voice >= Z_NVOICE) return 0;
    c = SYNTH_PARAM_COUNT[voice];
    for (i = 0; i < c; i++)
        if ((SYNTH_PARAMS[voice][i].env != 0) == (want_env != 0)) n++;
    return n;
}

static int z_map_group(int voice, int slot, int want_env)
{
    int i, n = 0, c;
    if (voice < 0 || voice >= Z_NVOICE || slot < 0) return -1;
    c = SYNTH_PARAM_COUNT[voice];
    for (i = 0; i < c; i++) {
        if ((SYNTH_PARAMS[voice][i].env != 0) == (want_env != 0)) {
            if (n == slot) return i;
            n++;
        }
    }
    return -1;
}

int z_edit_param_count(int voice) { return z_count_group(voice, 0); }
int z_edit_param_index(int voice, int slot) { return z_map_group(voice, slot, 0); }
int z_env_param_count(int voice) { return z_count_group(voice, 1); }
int z_env_param_index(int voice, int slot) { return z_map_group(voice, slot, 1); }

const z_param_def_t *z_param_def(int voice, int i)
{
    if (voice < 0 || voice >= Z_NVOICE || i < 0 || i >= SYNTH_PARAM_COUNT[voice]) return 0;
    return &SYNTH_PARAMS[voice][i];
}
int z_param_get(int voice, int i)
{
    if (voice < 0 || voice >= Z_NVOICE || i < 0 || i >= SYNTH_PARAM_COUNT[voice]) return 0;
    return sp_synth[voice][i];
}
void z_param_set(int voice, int i, int v)
{
    const z_param_def_t *d;
    int di;
    if (voice < 0 || voice >= Z_NVOICE || i < 0 || i >= SYNTH_PARAM_COUNT[voice]) return;
    d = &SYNTH_PARAMS[voice][i];
    if (v < d->min) v = d->min;
    if (v > d->max) v = d->max;
    sp_synth[voice][i] = (int16_t)v;
    /* Live-apply while the voice is still sounding — no audition click. */
    if (v_env[voice] <= 0.0001f) return;
    if (i == 0) { /* LEVEL */
        v_level[voice] = v_vel[voice] * r_gain[voice] * (float)v * 0.01f;
        return;
    }
    di = (voice == Z_SNARE || voice == Z_CLOSED_HAT || voice == Z_OPEN_HAT
          || voice == Z_CRASH || voice == Z_RIDE) ? 1 : 2;
    if (i == di) { /* DECAY */
        float dmul = (float)v * 0.01f;
        if (dmul < 0.02f) dmul = 0.02f;
        v_coeff[voice] = z_expf(-1.0f / (r_tau[voice] * r_decay_mul * dmul * z_sr));
    }
}
void z_params_snapshot(int16_t synth[Z_NVOICE][Z_PARAM_MAX])
{
    int v, i;
    if (!synth) return;
    for (v = 0; v < Z_NVOICE; v++)
        for (i = 0; i < Z_PARAM_MAX; i++) synth[v][i] = sp_synth[v][i];
}
void z_params_restore(const int16_t synth[Z_NVOICE][Z_PARAM_MAX])
{
    int v, i;
    if (!synth) return;
    for (v = 0; v < Z_NVOICE; v++)
        for (i = 0; i < Z_PARAM_MAX; i++) {
            int x = synth[v][i];
            if (i < SYNTH_PARAM_COUNT[v]) {
                if (x < SYNTH_PARAMS[v][i].min) x = SYNTH_PARAMS[v][i].min;
                if (x > SYNTH_PARAMS[v][i].max) x = SYNTH_PARAMS[v][i].max;
            }
            sp_synth[v][i] = (int16_t)x;
        }
}

void z_trigger(int voice, float velocity)
{
    if (voice < 0 || voice >= Z_NVOICE) return;
    if (velocity < 0.0f) velocity = 0.0f;
    if (velocity > 1.0f) velocity = 1.0f;
    if (voice == Z_CLOSED_HAT) v_choke[Z_OPEN_HAT] = 128;
    v_choke[voice] = 0;
    v_phase[voice] = 0.0f;
    v_phase2[voice] = 0.0f;
    v_env[voice] = 1.0f;
    v_click_env[voice] = 0.0f;
    v_aux[voice] = 1.0f;
    v_aux2[voice] = 0.0f;
    v_hp_coeff[voice] = r_hp[voice] * r_bright > 1.0f ? 1.0f : r_hp[voice] * r_bright;
    {
        int di = (voice == Z_SNARE || voice == Z_CLOSED_HAT || voice == Z_OPEN_HAT
                  || voice == Z_CRASH || voice == Z_RIDE) ? 1 : 2;
        float dmul = (float)sp_synth[voice][di] * 0.01f;
        int16_t semi = 0;
        if (voice == Z_SNARE) semi = sp_synth[voice][2];
        else if (voice == Z_KICK || voice == Z_TOM1 || voice == Z_TOM2
                 || voice == Z_TOM3 || voice == Z_EXTRA1)
            semi = sp_synth[voice][1];
        if (dmul < 0.02f) dmul = 0.02f;
        v_pmul[voice] = semi ? z_exp2f((float)semi / 12.0f) : 1.0f;
        v_vel[voice] = velocity;
        v_level[voice] = velocity * r_gain[voice] * (float)sp_synth[voice][0] * 0.01f;
        v_coeff[voice] = z_expf(-1.0f / (r_tau[voice] * r_decay_mul * dmul * z_sr));
        v_freq[voice] = r_f0[voice] * r_pitch_mul * v_pmul[voice];
        {
            float g = 1.0f;
            if (voice == Z_TOM1 || voice == Z_TOM2 || voice == Z_TOM3)
                g = (float)sp_synth[voice][3] * 0.01f;
            v_fend[voice] = v_freq[voice]
                + (r_f1[voice] * r_pitch_mul * v_pmul[voice] - v_freq[voice]) * g;
        }

        if (z_engine_v == Z_ENGINE_FM) {
            /* 2-op FM recipes — distinct character from Membrane/Noise. */
            switch (voice) {
            case Z_KICK:
                v_freq[voice] = 160.0f * r_pitch_mul * v_pmul[voice];
                v_fend[voice] = 48.0f * r_pitch_mul * v_pmul[voice];
                v_fm_ratio[voice] = 0.5f;
                v_fm_idx[voice] = 4.5f;
                v_click_gain[voice] = (float)sp_synth[voice][3] * 0.006f;
                v_click_env[voice] = 1.0f;
                v_click_coeff[voice] = z_expf(-1.0f / (0.0035f * z_sr));
                break;
            case Z_TOM1:
                v_freq[voice] = 110.0f * r_pitch_mul * v_pmul[voice];
                v_fend[voice] = 78.0f * r_pitch_mul * v_pmul[voice];
                v_fm_ratio[voice] = 1.0f;
                v_fm_idx[voice] = 2.8f;
                break;
            case Z_TOM2:
                v_freq[voice] = 92.0f * r_pitch_mul * v_pmul[voice];
                v_fend[voice] = 64.0f * r_pitch_mul * v_pmul[voice];
                v_fm_ratio[voice] = 1.0f;
                v_fm_idx[voice] = 2.6f;
                break;
            case Z_TOM3:
                v_freq[voice] = 74.0f * r_pitch_mul * v_pmul[voice];
                v_fend[voice] = 52.0f * r_pitch_mul * v_pmul[voice];
                v_fm_ratio[voice] = 0.75f;
                v_fm_idx[voice] = 2.4f;
                break;
            case Z_SNARE:
                v_freq[voice] = 210.0f * r_pitch_mul * v_pmul[voice];
                v_fend[voice] = 175.0f * r_pitch_mul * v_pmul[voice];
                v_fm_ratio[voice] = 1.41f;
                v_fm_idx[voice] = 3.2f + 2.0f * (float)sp_synth[voice][3] * 0.01f;
                v_aux[voice] = 0.35f + 0.55f * (float)sp_synth[voice][5] * 0.01f; /* noise mix */
                break;
            case Z_CLOSED_HAT:
                v_freq[voice] = 420.0f;
                v_fend[voice] = 420.0f;
                v_fm_ratio[voice] = 1.483f;
                v_fm_idx[voice] = 10.0f + 8.0f * (float)sp_synth[voice][2] * 0.01f;
                break;
            case Z_OPEN_HAT:
                v_freq[voice] = 380.0f;
                v_fend[voice] = 380.0f;
                v_fm_ratio[voice] = 1.932f;
                v_fm_idx[voice] = 12.0f + 8.0f * (float)sp_synth[voice][2] * 0.01f;
                break;
            case Z_CRASH:
                v_freq[voice] = 280.0f;
                v_fend[voice] = 280.0f;
                v_fm_ratio[voice] = 2.546f;
                v_fm_idx[voice] = 16.0f + 10.0f * (float)sp_synth[voice][3] * 0.01f;
                v_aux[voice] = 1.932f; /* 2nd partial ratio */
                break;
            case Z_RIDE:
                v_freq[voice] = 980.0f * v_pmul[voice];
                v_fend[voice] = v_freq[voice];
                v_fm_ratio[voice] = 5.94f;
                v_fm_idx[voice] = 12.0f + 10.0f * (float)sp_synth[voice][2] * 0.01f;
                v_aux2[voice] = 0.35f * (float)sp_synth[voice][3] * 0.02f; /* stick noise */
                break;
            case Z_EXTRA1: /* clap: short FM chirp + noise */
                v_freq[voice] = 900.0f * v_pmul[voice];
                v_fend[voice] = 520.0f * v_pmul[voice];
                v_fm_ratio[voice] = 2.2f;
                v_fm_idx[voice] = 5.0f;
                v_aux[voice] = 0.55f + 0.4f * (float)sp_synth[voice][3] * 0.01f;
                break;
            default:
                v_fm_ratio[voice] = 1.0f;
                v_fm_idx[voice] = 2.0f;
                break;
            }
            return;
        }

        /* Analogue / Tone.js zoomy path */
        switch (voice) {
        case Z_KICK:
            v_click_gain[voice] = (float)sp_synth[voice][3] * 0.008f;
            v_click_env[voice] = 1.0f;
            v_click_coeff[voice] = z_expf(-1.0f / (0.004f * z_sr));
            break;
        case Z_SNARE:
            v_aux[voice] = 0.08f + 0.7f * (float)sp_synth[voice][5] * 0.01f;
            break;
        case Z_CLOSED_HAT: case Z_OPEN_HAT: case Z_CRASH: {
            float bm = 0.25f + 1.5f * (float)sp_synth[voice][2] * 0.01f;
            float ca = r_hp[voice] * r_bright / bm;
            v_hp_coeff[voice] = ca < 0.05f ? 0.05f : ca > 0.95f ? 0.95f : ca;
            if (voice == Z_CRASH)
                v_aux[voice] = (float)sp_synth[voice][3] * 0.02f;
            break;
        }
        case Z_RIDE:
            v_aux[voice] = (float)sp_synth[voice][2] * 0.02f;
            v_aux2[voice] = 0.35f * (float)sp_synth[voice][3] * 0.02f;
            break;
        default:
            break;
        }
    }
}

static float z_step_samples(void)
{
    return (60.0f / (float)z_bpm_v) * (z_sr * 0.25f);
}

/* Analogue engine: MembraneSynth / NoiseSynth / Metal stand-in (Tone.js). */
static float z_ana_tick(int v)
{
    float s = 0.0f;
    float env = v_env[v];
    if (env <= 0.0f) return 0.0f;
    switch (v) {
    case Z_KICK: case Z_TOM1: case Z_TOM2: case Z_TOM3: {
        v_freq[v] = v_fend[v] + (v_freq[v] - v_fend[v]) * z_pitch_coeff;
        v_phase[v] += v_freq[v] / z_sr;
        if (v_phase[v] >= 1.0f) v_phase[v] -= 1.0f;
        s = z_sinf(v_phase[v] * 6.2831853f);
        if (v == Z_KICK && v_click_env[v] > 0.0f) {
            s += z_white() * v_click_env[v] * v_click_gain[v];
            v_click_env[v] *= v_click_coeff[v];
            if (v_click_env[v] < 0.001f) v_click_env[v] = 0.0f;
        }
        break;
    }
    case Z_SNARE: {
        float x = z_white();
        float a = r_hp[v] * r_bright > 1.0f ? 1.0f : r_hp[v] * r_bright;
        float hp = a * (v_hp_y1[v] + x - v_hp_x1[v]);
        v_hp_x1[v] = x; v_hp_y1[v] = hp;
        v_lp_y1[v] += v_aux[v] * (hp - v_lp_y1[v]);
        v_phase[v] += 190.0f * v_pmul[v] / z_sr;
        if (v_phase[v] >= 1.0f) v_phase[v] -= 1.0f;
        s = v_lp_y1[v] * (1.6f * (float)sp_synth[v][3] * 0.01f)
          + 0.5f * (float)sp_synth[v][4] * 0.01f * z_sinf(v_phase[v] * 6.2831853f);
        break;
    }
    case Z_CLOSED_HAT: case Z_OPEN_HAT: case Z_CRASH: {
        float x = z_white();
        float hp = v_hp_coeff[v] * (v_hp_y1[v] + x - v_hp_x1[v]);
        v_hp_x1[v] = x; v_hp_y1[v] = hp;
        s = hp;
        if (v == Z_CRASH) {
            float sq = 0.0f;
            v_phase[v] += 3190.0f / z_sr;
            if (v_phase[v] >= 1.0f) v_phase[v] -= 1.0f;
            v_phase2[v] += 4710.0f / z_sr;
            if (v_phase2[v] >= 1.0f) v_phase2[v] -= 1.0f;
            sq += v_phase[v] < 0.5f ? 0.10f * v_aux[v] : -0.10f * v_aux[v];
            sq += v_phase2[v] < 0.5f ? 0.07f * v_aux[v] : -0.07f * v_aux[v];
            s = s * 0.85f + sq;
        }
        break;
    }
    case Z_RIDE: {
        float beta = (3.0f + 15.0f * env) * v_aux[v];
        float car = 980.0f / z_sr;
        float x = z_white();
        float hp = 0.3f * (v_hp_y1[v] + x - v_hp_x1[v]);
        v_hp_x1[v] = x; v_hp_y1[v] = hp;
        v_phase2[v] += (980.0f * 5.94f) / z_sr;
        if (v_phase2[v] >= 1.0f) v_phase2[v] -= 1.0f;
        v_phase[v] += car * (1.0f + beta * z_sinf(v_phase2[v] * 6.2831853f));
        v_phase[v] -= (float)(int32_t)v_phase[v];
        s = z_sinf(v_phase[v] * 6.2831853f) + v_aux2[v] * hp * env;
        break;
    }
    case Z_EXTRA1: {
        float w = (float)sp_synth[v][3] * 0.01f;
        float sq;
        v_phase[v] += 880.0f * v_pmul[v] / z_sr;
        if (v_phase[v] >= 1.0f) v_phase[v] -= 1.0f;
        sq = v_phase[v] < 0.5f ? 1.0f : -1.0f;
        s = sq * w + z_sinf(v_phase[v] * 6.2831853f) * (1.0f - w) * 1.1f;
        break;
    }
    default:
        break;
    }
    env *= v_coeff[v];
    if (env < 0.001f) {
        env = 0.0f;
        v_hp_x1[v] = v_hp_y1[v] = v_lp_y1[v] = 0.0f;
    }
    v_env[v] = env;
    return s * v_level[v] * env;
}

/* FM engine: 2-op FM (carrier + sin modulator). Hats/cymbals use
 * TR-808-ish inharmonic ratios from Tone MetalSynth. */
static float z_fm_tick(int v)
{
    float s = 0.0f;
    float env = v_env[v];
    float car_hz, mod, idx, x, hp;
    if (env <= 0.0f) return 0.0f;

    v_freq[v] = v_fend[v] + (v_freq[v] - v_fend[v]) * z_pitch_coeff;
    car_hz = v_freq[v] / z_sr;
    if (car_hz < 0.0f) car_hz = 0.0f;
    mod = car_hz * v_fm_ratio[v];
    idx = v_fm_idx[v] * env;
    v_phase2[v] += mod;
    if (v_phase2[v] >= 1.0f) v_phase2[v] -= (float)(int32_t)v_phase2[v];
    if (v_phase2[v] < 0.0f) v_phase2[v] += 1.0f;
    v_phase[v] += car_hz * (1.0f + idx * z_sinf(v_phase2[v] * 6.2831853f));
    v_phase[v] -= (float)(int32_t)v_phase[v];
    if (v_phase[v] < 0.0f) v_phase[v] += 1.0f;
    s = z_sinf(v_phase[v] * 6.2831853f);

    switch (v) {
    case Z_KICK:
        if (v_click_env[v] > 0.0f) {
            s += z_white() * v_click_env[v] * v_click_gain[v];
            v_click_env[v] *= v_click_coeff[v];
            if (v_click_env[v] < 0.001f) v_click_env[v] = 0.0f;
        }
        break;
    case Z_SNARE: {
        x = z_white();
        hp = 0.55f * (v_hp_y1[v] + x - v_hp_x1[v]);
        v_hp_x1[v] = x; v_hp_y1[v] = hp;
        s = s * (0.55f + 0.35f * (float)sp_synth[v][4] * 0.01f)
          + hp * v_aux[v] * (0.9f + 0.6f * (float)sp_synth[v][3] * 0.01f);
        break;
    }
    case Z_CRASH: {
        /* second inharmonic FM partial */
        float p2 = v_phase[v] * v_aux[v];
        p2 -= (float)(int32_t)p2;
        s = s * 0.7f + 0.45f * z_sinf(p2 * 6.2831853f);
        x = z_white();
        hp = 0.25f * (v_hp_y1[v] + x - v_hp_x1[v]);
        v_hp_x1[v] = x; v_hp_y1[v] = hp;
        s += hp * 0.2f * env;
        break;
    }
    case Z_RIDE: {
        x = z_white();
        hp = 0.3f * (v_hp_y1[v] + x - v_hp_x1[v]);
        v_hp_x1[v] = x; v_hp_y1[v] = hp;
        s += v_aux2[v] * hp * env;
        break;
    }
    case Z_EXTRA1: {
        x = z_white();
        hp = 0.5f * (v_hp_y1[v] + x - v_hp_x1[v]);
        v_hp_x1[v] = x; v_hp_y1[v] = hp;
        s = s * 0.45f + hp * v_aux[v];
        break;
    }
    case Z_CLOSED_HAT: case Z_OPEN_HAT:
        /* brighten with a touch of noise */
        x = z_white();
        s = s * 0.85f + x * 0.12f * env;
        break;
    default:
        break;
    }

    env *= v_coeff[v];
    if (env < 0.001f) {
        env = 0.0f;
        v_hp_x1[v] = v_hp_y1[v] = v_lp_y1[v] = 0.0f;
    }
    v_env[v] = env;
    return s * v_level[v] * env;
}

static float z_synth_tick(int v)
{
    if (z_engine_v == Z_ENGINE_FM)
        return z_fm_tick(v);
    return z_ana_tick(v);
}

static float z_voice_tick(int v)
{
    float s = z_synth_tick(v);
    if (v_choke[v]) {
        float g = (float)v_choke[v] / 128.0f;
        v_choke[v]--;
        s *= g;
        if (!v_choke[v]) v_env[v] = 0.0f;
    }
    return s;
}

float z_render_one(void)
{
    float mix = 0.0f;
    int v;
    if (z_playing_v) {
        z_step_left -= 1.0f;
        if (z_step_left <= 0.0f) {
            float dur = z_step_samples();
            if (z_swing_v) {
                float sw = dur * ((float)z_swing_v / 100.0f);
                /* swing still follows the free-running 16th parity */
                dur += (z_tick_v & 1u) ? -sw : sw;
            }
            z_step_left = dur;
            for (v = 0; v < Z_NVOICE; v++) {
                uint8_t n = z_lanes[v].n ? z_lanes[v].n : 16;
                int s;
                if (n < 1) n = 1;
                if (n > Z_MAX_STEPS) n = Z_MAX_STEPS;
                s = z_lane_pos[v] % (int)n;
                z_lane_disp[v] = s;
                if (z_lanes[v].seq_on && (z_pat[v] & (1u << s)))
                    z_trigger(v, 0.9f);
                z_lane_pos[v] = (s + 1) % (int)n;
            }
            z_step_v = z_lane_disp[Z_KICK];
            z_tick_v++;
        }
    }
    for (v = 0; v < Z_NVOICE; v++)
        mix += z_voice_tick(v);
    if (mix > 1.0f) mix = 1.0f;
    if (mix < -1.0f) mix = -1.0f;
    return mix;
}

void z_render_samples(float *dst, int n)
{
    int i;
    for (i = 0; i < n; i++) dst[i] = z_render_one();
}

void z_silence(void)
{
    int i;
    for (i = 0; i < Z_NVOICE; i++) {
        v_env[i] = 0.0f; v_choke[i] = 0;
        v_hp_x1[i] = v_hp_y1[i] = v_lp_y1[i] = 0.0f;
    }
}

int z_voice_active(int voice)
{
    if (voice < 0 || voice >= Z_NVOICE) return 0;
    return v_env[voice] > 0.0f;
}
float z_voice_env(int voice)
{
    if (voice < 0 || voice >= Z_NVOICE) return 0.0f;
    return v_env[voice];
}

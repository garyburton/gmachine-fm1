/* Gmachine core: synth drum voices + Euclidean sequencer.
 * Samples/kits intentionally omitted. See gm_core.h.
 *
 * Engines started from zoomy/Tone.js ports, then reshaped for GMACHINE:
 * Analogue = punchy membrane/noise kit; FM = aggressive 2-op set. */
#include "gm_core.h"
#include "euclid.h"

#ifdef GM_CORE_LIBM
#include <math.h>
#define z_sinf sinf
#define z_expf expf
#define z_exp2f exp2f
#define z_fabsf fabsf
#define z_logf logf
#define z_powf powf
#else
#include "fastmath.h"
#define z_sinf fm_sinf
#define z_expf fm_expf
#define z_exp2f fm_exp2f
#define z_fabsf fm_fabsf
#define z_logf fm_logf
#define z_powf fm_powf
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
static float v_svf_lp[Z_NVOICE], v_svf_bp[Z_NVOICE];
static float v_svf_f[Z_NVOICE], v_svf_q[Z_NVOICE];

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
static float z_pitch_coeff; /* toms fallback 1-pole */
static float v_p_age[Z_NVOICE];   /* samples into membrane glide */
static float v_p_dur[Z_NVOICE];   /* glide length, samples */
static float v_flog0[Z_NVOICE];  /* ln start Hz */
static float v_flog1[Z_NVOICE];  /* ln end Hz */
static float v_fm_idx[Z_NVOICE];          /* 2-op FM modulation index */
static float v_fm_ratio[Z_NVOICE];        /* modulator / carrier */
static float v_fm_fb[Z_NVOICE];           /* mild feedback */
static float v_filt_env[Z_NVOICE], v_pitch_env[Z_NVOICE];
static uint8_t v_amp_stage[Z_NVOICE], v_filt_stage[Z_NVOICE], v_pitch_stage[Z_NVOICE];
static float v_amp_coeff[Z_NVOICE], v_filt_coeff[Z_NVOICE], v_pitch_coeff_e[Z_NVOICE];
static float v_amp_target[Z_NVOICE], v_filt_target[Z_NVOICE], v_pitch_target[Z_NVOICE];
enum { ST_OFF = 0, ST_A = 1, ST_D = 2, ST_S = 3, ST_R = 4 };

/* Tone params only (EDIT). Amp envelope is ADSR via z_adsr_*.
 * defs = recipe centre: UI boots here; FM RATIO is x/32 (16=0.5, 32=1.0, 190≈5.94). */
/* Slot 0=LEVEL; 1=CUTOFF 2=RES always (EDIT page 1). Kick CUTOFF def 48 = darker. */
static const z_param_def_t SYNTH_PARAMS[Z_NVOICE][Z_PARAM_MAX] = {
    /*KICK*/   {{"LEVEL",0,150,100},{"CUTOFF",0,100,48},{"RES",0,100,22},{"PITCH",-12,12,0},{"CLICK",0,100,0},{"TONE",0,100,100},{"NOISE",0,100,0},{"DRIVE",0,100,0},{"RATIO",1,200,16},{"INDEX",0,100,50},{"COLOR",0,100,50},{"FB",0,100,0}},
    /*TOM1*/   {{"LEVEL",0,150,100},{"CUTOFF",0,100,58},{"RES",0,100,14},{"PITCH",-12,12,0},{"TONE",0,100,100},{"NOISE",0,100,0},{"DRIVE",0,100,0},{"RATIO",1,200,32},{"INDEX",0,100,45},{"COLOR",0,100,50}},
    /*SNARE*/  {{"LEVEL",0,150,100},{"CUTOFF",0,100,65},{"RES",0,100,16},{"PITCH",-12,12,0},{"SNAP",0,100,100},{"BODY",0,100,100},{"BRIGHT",0,100,60},{"NOISE",0,100,60},{"RATIO",1,200,45},{"INDEX",0,100,35},{"COLOR",0,100,55},{"DRIVE",0,100,0}},
    /*TOM2*/   {{"LEVEL",0,150,100},{"CUTOFF",0,100,56},{"RES",0,100,14},{"PITCH",-12,12,0},{"TONE",0,100,100},{"NOISE",0,100,0},{"DRIVE",0,100,0},{"RATIO",1,200,32},{"INDEX",0,100,40},{"COLOR",0,100,50}},
    /*CHAT*/   {{"LEVEL",0,150,100},{"CUTOFF",0,100,82},{"RES",0,100,10},{"BRIGHT",0,100,50},{"TONE",0,100,50},{"NOISE",0,100,0},{"RATIO",1,200,47},{"INDEX",0,100,50},{"COLOR",0,100,50},{"METAL",0,100,0}},
    /*TOM3*/   {{"LEVEL",0,150,100},{"CUTOFF",0,100,54},{"RES",0,100,14},{"PITCH",-12,12,0},{"TONE",0,100,100},{"NOISE",0,100,0},{"DRIVE",0,100,0},{"RATIO",1,200,24},{"INDEX",0,100,35},{"COLOR",0,100,50}},
    /*OHAT*/   {{"LEVEL",0,150,100},{"CUTOFF",0,100,80},{"RES",0,100,10},{"BRIGHT",0,100,50},{"TONE",0,100,50},{"NOISE",0,100,0},{"RATIO",1,200,62},{"INDEX",0,100,50},{"COLOR",0,100,50},{"METAL",0,100,0}},
    /*CRASH*/  {{"LEVEL",0,150,100},{"CUTOFF",0,100,78},{"RES",0,100,12},{"BRIGHT",0,100,50},{"METAL",0,100,50},{"NOISE",0,100,0},{"RATIO",1,200,81},{"INDEX",0,100,55},{"COLOR",0,100,50},{"DRIVE",0,100,0}},
    /*EXTRA*/  {{"LEVEL",0,150,100},{"CUTOFF",0,100,70},{"RES",0,100,12},{"PITCH",-12,12,0},{"WAVE",0,100,100},{"NOISE",0,100,70},{"RATIO",1,200,70},{"INDEX",0,100,40},{"COLOR",0,100,50},{"DRIVE",0,100,0}},
    /*RIDE*/   {{"LEVEL",0,150,100},{"CUTOFF",0,100,76},{"RES",0,100,12},{"PING",0,100,50},{"STICK",0,100,50},{"BRIGHT",0,100,40},{"RATIO",1,200,190},{"INDEX",0,100,40},{"COLOR",0,100,50},{"NOISE",0,100,0}},
};
static const uint8_t SYNTH_PARAM_COUNT[Z_NVOICE] = {12, 10, 12, 10, 10, 10, 10, 10, 10, 10};
static int16_t sp_synth[Z_NVOICE][Z_PARAM_MAX];
static int16_t sp_adsr[Z_NVOICE][Z_NDEST][Z_NADSR];

static float z_white(void)
{
    z_noise = z_noise * 1664525u + 1013904223u;
    return (float)((int32_t)(z_noise >> 9) & 0x7FFFF) * (1.0f / 262144.0f) - 1.0f;
}

/* Cheap soft clip — punch without hard digital fold. */
static float z_sat(float x, float drive)
{
    float d = 1.0f + drive * 2.5f;
    x *= d;
    if (x > 1.5f) x = 1.5f;
    if (x < -1.5f) x = -1.5f;
    return x - (x * x * x) * 0.148f;
}

/* CUTOFF/RES are always EDIT slots 1 and 2 (page 1, K2/K3). */
enum { Z_P_CUTOFF = 1, Z_P_RES = 2 };
static int z_cutoff_i(int voice) { (void)voice; return Z_P_CUTOFF; }
static int z_res_i(int voice) { (void)voice; return Z_P_RES; }

/* Chamberlin SVF low-pass. CUTOFF 0..100 → ~120 Hz .. ~12 kHz; RES raises Q. */
static void z_svf_set(int voice, int cutoff, int res)
{
    float x, fc, f, q;
    if (cutoff < 0) cutoff = 0;
    if (cutoff > 100) cutoff = 100;
    if (res < 0) res = 0;
    if (res > 100) res = 100;
    x = (float)cutoff * 0.01f;
    fc = 120.0f * z_exp2f(x * x * 6.6f); /* 120 .. ~12.3 kHz */
    if (fc > z_sr * 0.40f) fc = z_sr * 0.40f;
    f = 6.2831853f * fc / z_sr;
    if (f > 1.15f) f = 1.15f;
    /* q: damping; lower = more resonance. res0→1.65, res100→0.12 */
    q = 1.65f - 1.53f * ((float)res * 0.01f);
    if (q < 0.12f) q = 0.12f;
    v_svf_f[voice] = f;
    v_svf_q[voice] = q;
}

static float z_svf_process(int v, float in)
{
    float lp = v_svf_lp[v];
    float bp = v_svf_bp[v];
    float f = v_svf_f[v];
    float q = v_svf_q[v];
    float hp;
    lp += f * bp;
    hp = in - lp - q * bp;
    bp += f * hp;
    if (bp > 3.5f) bp = 3.5f;
    if (bp < -3.5f) bp = -3.5f;
    if (lp > 2.5f) lp = 2.5f;
    if (lp < -2.5f) lp = -2.5f;
    v_svf_lp[v] = lp;
    v_svf_bp[v] = bp;
    return lp;
}


/* Tone MembraneSynth-style: freq starts at f0, exponentialRamp to f1 over pitchDecay. */
static void z_membrane_setup(int voice, float f0, float f1, float pitch_decay_s)
{
    if (f0 < 20.0f) f0 = 20.0f;
    if (f1 < 20.0f) f1 = 20.0f;
    if (pitch_decay_s < 0.008f) pitch_decay_s = 0.008f;
    v_freq[voice] = f0;
    v_fend[voice] = f1;
    v_flog0[voice] = z_logf(f0); /* ln Hz */
    v_flog1[voice] = z_logf(f1);
    v_p_age[voice] = 0.0f;
    v_p_dur[voice] = pitch_decay_s * z_sr;
}

static float z_membrane_tick_freq(int v)
{
    float t, freq;
    if (v_p_dur[v] <= 1.0f) {
        v_freq[v] = v_fend[v];
        return v_freq[v];
    }
    if (v_p_age[v] >= v_p_dur[v]) {
        v_freq[v] = v_fend[v];
        return v_freq[v];
    }
    v_p_age[v] += 1.0f;
    t = v_p_age[v] / v_p_dur[v];
    if (t >= 1.0f) {
        v_freq[v] = v_fend[v];
        return v_freq[v];
    }
    /* ln-domain lerp → true exponential Hz ramp */
    freq = z_expf(v_flog0[v] + t * (v_flog1[v] - v_flog0[v]));
    v_freq[v] = freq;
    return freq;
}

static void z_init_recipes(void)
{
    static const float G[Z_NVOICE] = {
        0.70f, 0.45f, 0.48f, 0.44f, 0.30f, 0.44f, 0.30f, 0.24f, 0.36f, 0.32f,
    };
    static const float TAU[Z_NVOICE] = {
        0.11f, 0.09f, 0.045f, 0.10f, 0.018f, 0.12f, 0.09f, 0.32f, 0.04f, 0.18f,
    };
    /* Membrane: kick starts high (Tone-style click→thump). Toms milder. */
    static const float F0[Z_NVOICE] = {
        1400.0f, 220.0f, 190.0f, 180.0f, 0.0f, 150.0f, 0.0f, 0.0f, 920.0f, 980.0f,
    };
    static const float F1[Z_NVOICE] = {
        48.0f, 90.0f, 175.0f, 72.0f, 0.0f, 58.0f, 0.0f, 0.0f, 520.0f, 980.0f,
    };
    static const float HP[Z_NVOICE] = {
        0.0f, 0.0f, 0.62f, 0.0f, 0.52f, 0.0f, 0.48f, 0.34f, 0.0f, 0.0f,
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
        v_svf_lp[v] = v_svf_bp[v] = 0.0f;
        v_svf_f[v] = 1.0f; v_svf_q[v] = 1.2f;
        v_choke[v] = 0; v_pmul[v] = 1.0f; v_fend[v] = 0.0f;
        v_p_age[v] = v_p_dur[v] = 0.0f;
        v_flog0[v] = v_flog1[v] = 0.0f;
        v_aux[v] = v_aux2[v] = 0.0f; v_hp_coeff[v] = 0.0f;
        v_click_env[v] = v_click_gain[v] = v_click_coeff[v] = 0.0f;
        v_fm_idx[v] = 0.0f; v_fm_ratio[v] = 1.0f; v_fm_fb[v] = 0.0f;
        v_coeff[v] = 0.0f;
        v_filt_env[v] = v_pitch_env[v] = 0.0f;
        v_amp_stage[v] = v_filt_stage[v] = v_pitch_stage[v] = ST_OFF;
        v_amp_coeff[v] = v_filt_coeff[v] = v_pitch_coeff_e[v] = 0.0f;
        v_amp_target[v] = v_filt_target[v] = v_pitch_target[v] = 0.0f;
        for (i = 0; i < Z_PARAM_MAX; i++)
            sp_synth[v][i] = i < SYNTH_PARAM_COUNT[v] ? SYNTH_PARAMS[v][i].def : 0;
        /* Per-voice amp ADSR ≈ old exponential τ; filt/pitch start flat (off). */
        {
            static const int16_t AMP_ADSR[Z_NVOICE][Z_NADSR] = {
                /* A  D   S  R  — A=0 = instant attack like old env=1 start */
                {0, 48, 0, 28}, /* KICK  τ~0.11 */
                {0, 42, 0, 24}, /* TOM1  τ~0.09 */
                {0, 28, 0, 16}, /* SNARE τ~0.045 */
                {0, 45, 0, 26}, /* TOM2  τ~0.10 */
                {0, 12, 0,  8}, /* CH    τ~0.018 */
                {0, 50, 0, 30}, /* TOM3  τ~0.12 */
                {0, 42, 0, 28}, /* OH    τ~0.09 */
                {0, 72, 0, 55}, /* CRASH τ~0.32 */
                {0, 24, 0, 14}, /* EXTRA τ~0.04 */
                {0, 55, 0, 35}, /* RIDE  τ~0.18 */
            };
            int w;
            for (w = 0; w < Z_NADSR; w++)
                sp_adsr[v][Z_DEST_AMP][w] = AMP_ADSR[v][w];
            for (w = 0; w < Z_NADSR; w++) {
                sp_adsr[v][Z_DEST_FILT][w] = 0;
                sp_adsr[v][Z_DEST_PITCH][w] = 0;
            }
        }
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
    if (voice < 0 || voice >= Z_NVOICE || i < 0 || i >= SYNTH_PARAM_COUNT[voice]) return;
    d = &SYNTH_PARAMS[voice][i];
    if (v < d->min) v = d->min;
    if (v > d->max) v = d->max;
    sp_synth[voice][i] = (int16_t)v;
    if (v_env[voice] > 0.0001f && i == 0)
        v_level[voice] = v_vel[voice] * r_gain[voice] * (float)v * 0.01f;
    {
        int ci = z_cutoff_i(voice), ri = z_res_i(voice);
        if ((i == ci || i == ri) && ci >= 0)
            z_svf_set(voice, sp_synth[voice][ci], sp_synth[voice][ri]);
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

static float z_adsr_time(int which, int p)
{
    float x = (float)p * 0.01f;
    if (x < 0.0f) x = 0.0f;
    if (x > 1.0f) x = 1.0f;
    /* Drum-scaled: D=48 ≈ 110ms (old zoomy kick τ), not pad-length. */
    if (which == Z_ADSR_A) return 0.0005f + x * x * 0.12f;     /* ~0.5ms..120ms */
    if (which == Z_ADSR_D) return 0.006f + x * x * 0.45f;      /* ~6ms..456ms */
    if (which == Z_ADSR_R) return 0.006f + x * x * 0.55f;      /* ~6ms..556ms */
    return 0.05f;
}

static float z_adsr_coeff_for(int which, int p)
{
    float t = z_adsr_time(which, p);
    if (t < 0.0005f) t = 0.0005f;
    return z_expf(-1.0f / (t * z_sr));
}

int z_adsr_get(int voice, int dest, int which)
{
    if (voice < 0 || voice >= Z_NVOICE) return 0;
    if (dest < 0 || dest >= Z_NDEST || which < 0 || which >= Z_NADSR) return 0;
    return sp_adsr[voice][dest][which];
}

void z_adsr_set(int voice, int dest, int which, int v)
{
    if (voice < 0 || voice >= Z_NVOICE) return;
    if (dest < 0 || dest >= Z_NDEST || which < 0 || which >= Z_NADSR) return;
    if (v < 0) v = 0;
    if (v > 100) v = 100;
    sp_adsr[voice][dest][which] = (int16_t)v;
    /* Live reshape amp coeffs while sounding. */
    if (dest == Z_DEST_AMP && v_amp_stage[voice] != ST_OFF) {
        if (which == Z_ADSR_A && v_amp_stage[voice] == ST_A)
            v_amp_coeff[voice] = z_adsr_coeff_for(Z_ADSR_A, v);
        else if (which == Z_ADSR_D && v_amp_stage[voice] == ST_D)
            v_amp_coeff[voice] = z_adsr_coeff_for(Z_ADSR_D, v);
        else if (which == Z_ADSR_R && v_amp_stage[voice] == ST_R)
            v_amp_coeff[voice] = z_adsr_coeff_for(Z_ADSR_R, v);
        else if (which == Z_ADSR_S && v_amp_stage[voice] == ST_D)
            v_amp_target[voice] = (float)v * 0.01f;
    }
}

void z_adsr_snapshot(int16_t out[Z_NVOICE][Z_NDEST][Z_NADSR])
{
    int v, d, w;
    if (!out) return;
    for (v = 0; v < Z_NVOICE; v++)
        for (d = 0; d < Z_NDEST; d++)
            for (w = 0; w < Z_NADSR; w++)
                out[v][d][w] = sp_adsr[v][d][w];
}

void z_adsr_restore(const int16_t in[Z_NVOICE][Z_NDEST][Z_NADSR])
{
    int v, d, w;
    if (!in) return;
    for (v = 0; v < Z_NVOICE; v++)
        for (d = 0; d < Z_NDEST; d++)
            for (w = 0; w < Z_NADSR; w++) {
                int x = in[v][d][w];
                if (x < 0) x = 0;
                if (x > 100) x = 100;
                sp_adsr[v][d][w] = (int16_t)x;
            }
}

/* One-shot ADSR: A → D → (hit S) → R → off. */
static void z_adsr_start(int voice, int dest)
{
    float *env;
    uint8_t *stage;
    float *coeff;
    float *target;
    int a = sp_adsr[voice][dest][Z_ADSR_A];
    if (dest == Z_DEST_AMP) {
        env = &v_env[voice]; stage = &v_amp_stage[voice];
        coeff = &v_amp_coeff[voice]; target = &v_amp_target[voice];
    } else if (dest == Z_DEST_FILT) {
        env = &v_filt_env[voice]; stage = &v_filt_stage[voice];
        coeff = &v_filt_coeff[voice]; target = &v_filt_target[voice];
    } else {
        env = &v_pitch_env[voice]; stage = &v_pitch_stage[voice];
        coeff = &v_pitch_coeff_e[voice]; target = &v_pitch_target[voice];
    }
    *env = 0.0f;
    *target = 1.0f;
    if (a <= 0) {
        *env = 1.0f;
        *stage = ST_D;
        *target = (float)sp_adsr[voice][dest][Z_ADSR_S] * 0.01f;
        *coeff = z_adsr_coeff_for(Z_ADSR_D, sp_adsr[voice][dest][Z_ADSR_D]);
    } else {
        *stage = ST_A;
        *coeff = z_adsr_coeff_for(Z_ADSR_A, a);
    }
}

static void z_adsr_tick_one(int voice, int dest, float *env, uint8_t *stage,
                            float *coeff, float *target)
{
    float e = *env;
    if (*stage == ST_OFF) { *env = 0.0f; return; }
    if (*stage == ST_A) {
        e = *target - (*target - e) * (*coeff);
        if (e >= 0.995f) {
            e = 1.0f;
            *stage = ST_D;
            *target = (float)sp_adsr[voice][dest][Z_ADSR_S] * 0.01f;
            *coeff = z_adsr_coeff_for(Z_ADSR_D, sp_adsr[voice][dest][Z_ADSR_D]);
        }
    } else if (*stage == ST_D) {
        e = *target + (e - *target) * (*coeff);
        if (z_fabsf(e - *target) < 0.004f) {
            e = *target;
            /* one-shot: go to release immediately */
            *stage = ST_R;
            *target = 0.0f;
            *coeff = z_adsr_coeff_for(Z_ADSR_R, sp_adsr[voice][dest][Z_ADSR_R]);
        }
    } else if (*stage == ST_R) {
        e = e * (*coeff);
        if (e < 0.001f) {
            e = 0.0f;
            *stage = ST_OFF;
        }
    }
    *env = e;
}

static void z_adsr_tick_all(int v)
{
    z_adsr_tick_one(v, Z_DEST_AMP, &v_env[v], &v_amp_stage[v], &v_amp_coeff[v], &v_amp_target[v]);
    z_adsr_tick_one(v, Z_DEST_FILT, &v_filt_env[v], &v_filt_stage[v], &v_filt_coeff[v], &v_filt_target[v]);
    z_adsr_tick_one(v, Z_DEST_PITCH, &v_pitch_env[v], &v_pitch_stage[v], &v_pitch_coeff_e[v], &v_pitch_target[v]);
}

static int z_p(int voice, int i, int fallback)
{
    if (i < 0 || i >= SYNTH_PARAM_COUNT[voice]) return fallback;
    return sp_synth[voice][i];
}

static float z_ratio_of(int voice, int idx, float def)
{
    int r = z_p(voice, idx, (int)(def * 32.0f));
    float x = (float)r / 32.0f;
    if (x < 0.05f) x = 0.05f;
    return x;
}

void z_trigger(int voice, float velocity)
{
    int16_t semi = 0;
    float tone = 1.0f;
    if (voice < 0 || voice >= Z_NVOICE) return;
    if (velocity < 0.0f) velocity = 0.0f;
    if (velocity > 1.0f) velocity = 1.0f;
    if (voice == Z_CLOSED_HAT) v_choke[Z_OPEN_HAT] = 128;
    v_choke[voice] = 0;
    v_phase[voice] = 0.0f;
    v_phase2[voice] = 0.0f;
    v_click_env[voice] = 0.0f;
    v_aux[voice] = 1.0f;
    v_aux2[voice] = 0.0f;
    v_fm_fb[voice] = 0.0f;
    v_hp_coeff[voice] = r_hp[voice] * r_bright > 1.0f ? 1.0f : r_hp[voice] * r_bright;

    /* pitch offset where present */
    if (voice == Z_KICK || voice == Z_TOM1 || voice == Z_TOM2
        || voice == Z_TOM3 || voice == Z_SNARE || voice == Z_EXTRA1)
        semi = (int16_t)z_p(voice, 3, 0); /* PITCH after CUTOFF/RES */
    v_pmul[voice] = semi ? z_exp2f((float)semi / 12.0f) : 1.0f;
    v_vel[voice] = velocity;
    v_level[voice] = velocity * r_gain[voice] * (float)z_p(voice, 0, 100) * 0.01f;
    v_svf_lp[voice] = v_svf_bp[voice] = 0.0f;
    {
        int ci = z_cutoff_i(voice), ri = z_res_i(voice);
        if (ci >= 0)
            z_svf_set(voice, z_p(voice, ci, 70), z_p(voice, ri, 12));
        else
            z_svf_set(voice, 100, 0);
    }
    /* Default membrane endpoints (ANA kick/toms override with log ramp below). */
    v_freq[voice] = r_f0[voice] * r_pitch_mul * v_pmul[voice];
    v_fend[voice] = r_f1[voice] * r_pitch_mul * v_pmul[voice];
    v_p_age[voice] = v_p_dur[voice] = 0.0f;

    /* Amp always; filt/pitch only if shaped (else stay off — no colouring). */
    z_adsr_start(voice, Z_DEST_AMP);
    {
        int d, w, on;
        for (d = Z_DEST_FILT; d <= Z_DEST_PITCH; d++) {
            on = 0;
            for (w = 0; w < Z_NADSR; w++)
                if (sp_adsr[voice][d][w]) { on = 1; break; }
            if (on)
                z_adsr_start(voice, d);
            else if (d == Z_DEST_FILT) {
                v_filt_env[voice] = 0.0f; v_filt_stage[voice] = ST_OFF;
            } else {
                v_pitch_env[voice] = 0.0f; v_pitch_stage[voice] = ST_OFF;
            }
        }
    }

    if (z_engine_v == Z_ENGINE_FM) {
        switch (voice) {
        case Z_KICK: {
            int click = z_p(voice, 4, 0); /* CLICK */
            float f1 = 48.0f * r_pitch_mul * v_pmul[voice];
            float f0 = 900.0f * r_pitch_mul * v_pmul[voice];
            z_membrane_setup(voice, f0, f1, 0.05f);
            v_fm_ratio[voice] = z_ratio_of(voice, 8, 0.5f);
            v_fm_idx[voice] = 1.5f + 6.0f * (float)z_p(voice, 9, 50) * 0.01f;
            v_fm_fb[voice] = (float)z_p(voice, 11, 0) * 0.004f;
            v_aux[voice] = (float)z_p(voice, 6, 0) * 0.004f; /* NOISE */
            v_click_gain[voice] = 0.03f + (float)click * 0.008f;
            v_click_env[voice] = 1.0f;
            v_click_coeff[voice] = z_expf(-1.0f / (0.003f * z_sr));
            break;
        }
        case Z_TOM1:
            z_membrane_setup(voice, 200.0f * r_pitch_mul * v_pmul[voice],
                             90.0f * r_pitch_mul * v_pmul[voice], 0.04f);
            v_fm_ratio[voice] = z_ratio_of(voice, 7, 1.0f);
            v_fm_idx[voice] = 1.0f + 4.0f * (float)z_p(voice, 8, 45) * 0.01f;
            break;
        case Z_TOM2:
            z_membrane_setup(voice, 160.0f * r_pitch_mul * v_pmul[voice],
                             72.0f * r_pitch_mul * v_pmul[voice], 0.04f);
            v_fm_ratio[voice] = z_ratio_of(voice, 7, 1.0f);
            v_fm_idx[voice] = 1.0f + 4.0f * (float)z_p(voice, 8, 40) * 0.01f;
            break;
        case Z_TOM3:
            z_membrane_setup(voice, 130.0f * r_pitch_mul * v_pmul[voice],
                             55.0f * r_pitch_mul * v_pmul[voice], 0.045f);
            v_fm_ratio[voice] = z_ratio_of(voice, 7, 0.75f);
            v_fm_idx[voice] = 1.0f + 3.5f * (float)z_p(voice, 8, 35) * 0.01f;
            break;
        case Z_SNARE:
            v_freq[voice] = 210.0f * r_pitch_mul * v_pmul[voice];
            v_fend[voice] = 175.0f * r_pitch_mul * v_pmul[voice];
            v_fm_ratio[voice] = z_ratio_of(voice, 8, 1.41f);
            v_fm_idx[voice] = 2.0f + 4.0f * (float)z_p(voice, 9, 40) * 0.01f
                           + 2.0f * (float)z_p(voice, 4, 100) * 0.01f; /* SNAP */
            v_aux[voice] = 0.25f + 0.70f * (float)z_p(voice, 7, 60) * 0.01f; /* NOISE */
            break;
        case Z_CLOSED_HAT:
            v_freq[voice] = 420.0f;
            v_fend[voice] = 420.0f;
            v_fm_ratio[voice] = z_ratio_of(voice, 6, 1.483f);
            v_fm_idx[voice] = 6.0f + 12.0f * (float)z_p(voice, 7, 50) * 0.01f;
            break;
        case Z_OPEN_HAT:
            v_freq[voice] = 380.0f;
            v_fend[voice] = 380.0f;
            v_fm_ratio[voice] = z_ratio_of(voice, 6, 1.932f);
            v_fm_idx[voice] = 8.0f + 12.0f * (float)z_p(voice, 7, 50) * 0.01f;
            break;
        case Z_CRASH:
            v_freq[voice] = 280.0f;
            v_fend[voice] = 280.0f;
            v_fm_ratio[voice] = z_ratio_of(voice, 6, 2.546f);
            v_fm_idx[voice] = 10.0f + 14.0f * (float)z_p(voice, 7, 55) * 0.01f;
            v_aux[voice] = 1.5f + 1.5f * (float)z_p(voice, 4, 50) * 0.01f; /* METAL */
            break;
        case Z_RIDE:
            v_freq[voice] = 980.0f * v_pmul[voice];
            v_fend[voice] = v_freq[voice];
            v_fm_ratio[voice] = z_ratio_of(voice, 6, 5.94f);
            v_fm_idx[voice] = 6.0f + 14.0f * (float)z_p(voice, 7, 40) * 0.01f
                           + 6.0f * (float)z_p(voice, 3, 50) * 0.01f; /* PING */
            v_aux2[voice] = 0.35f * (float)z_p(voice, 4, 50) * 0.02f; /* STICK */
            break;
        case Z_EXTRA1:
            v_freq[voice] = 900.0f * v_pmul[voice];
            v_fend[voice] = 520.0f * v_pmul[voice];
            v_fm_ratio[voice] = z_ratio_of(voice, 6, 2.2f);
            v_fm_idx[voice] = 2.0f + 6.0f * (float)z_p(voice, 7, 40) * 0.01f;
            v_aux[voice] = 0.35f + 0.55f * (float)z_p(voice, 5, 70) * 0.01f; /* NOISE */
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
    case Z_KICK: {
        int click = z_p(voice, 4, 0); /* CLICK */
        float f1, f0, pd;
        tone = (float)z_p(voice, 5, 100) * 0.01f; /* TONE */
        if (tone < 0.2f) tone = 0.2f;
        f1 = 48.0f * r_pitch_mul * v_pmul[voice];
        f0 = f1 * z_powf((1400.0f * r_pitch_mul * v_pmul[voice]) / f1, tone);
        pd = 0.045f + 0.025f * (1.0f - tone);
        z_membrane_setup(voice, f0, f1, pd);
        v_aux[voice] = (float)z_p(voice, 6, 0) * 0.01f; /* NOISE */
        /* Always a short beater; CLICK scales it up */
        v_click_gain[voice] = 0.035f + (float)click * 0.01f;
        v_click_env[voice] = 1.0f;
        v_click_coeff[voice] = z_expf(-1.0f / (0.003f * z_sr));
        break;
    }
    case Z_TOM1: case Z_TOM2: case Z_TOM3: {
        float g = (float)z_p(voice, 4, 100) * 0.01f; /* TONE */
        float f1 = r_f1[voice] * r_pitch_mul * v_pmul[voice];
        float f0 = r_f0[voice] * r_pitch_mul * v_pmul[voice];
        if (g < 0.2f) g = 0.2f;
        f0 = f1 * z_powf(f0 / f1, g);
        z_membrane_setup(voice, f0, f1, 0.04f);
        break;
    }
    case Z_SNARE:
        v_aux[voice] = 0.10f + 0.65f * (float)z_p(voice, 7, 60) * 0.01f; /* NOISE */
        break;
    case Z_CLOSED_HAT: case Z_OPEN_HAT: case Z_CRASH: {
        float bm = 0.25f + 1.5f * (float)z_p(voice, 3, 50) * 0.01f; /* BRIGHT */
        float ca = r_hp[voice] * r_bright / bm;
        v_hp_coeff[voice] = ca < 0.05f ? 0.05f : ca > 0.95f ? 0.95f : ca;
        if (voice == Z_CRASH)
            v_aux[voice] = (float)z_p(voice, 4, 50) * 0.02f; /* METAL */
        break;
    }
    case Z_RIDE:
        v_aux[voice] = (float)z_p(voice, 3, 50) * 0.02f; /* PING */
        v_aux2[voice] = 0.35f * (float)z_p(voice, 4, 50) * 0.02f; /* STICK */
        break;
    case Z_EXTRA1:
        /* WAVE uses param 2 in tick */
        break;
    default:
        break;
    }
}

static float z_step_samples(void)
{
    return (60.0f / (float)z_bpm_v) * (z_sr * 0.25f);
}

/* Analogue engine — GMACHINE membrane/noise kit (Tone.js was the seed, not the ceiling). */
static float z_ana_tick(int v)
{
    float s = 0.0f;
    float env = v_env[v];
    float drive = 0.0f;
    if (v_amp_stage[v] == ST_OFF) return 0.0f;
    switch (v) {
    case Z_KICK: case Z_TOM1: case Z_TOM2: case Z_TOM3: {
        float freq, body;
        freq = z_membrane_tick_freq(v);
        v_phase[v] += freq / z_sr;
        if (v_phase[v] >= 1.0f) v_phase[v] -= 1.0f;
        body = z_sinf(v_phase[v] * 6.2831853f);
        if (v == Z_KICK) {
            /* Clean membrane + short beater. No long noise tail. */
            if (v_click_env[v] > 0.0f) {
                body += z_white() * v_click_env[v] * v_click_gain[v];
                /* tiny 2nd harmonic only while beater is alive */
                body += 0.12f * v_click_env[v] * z_sinf(v_phase[v] * 12.56637f);
                v_click_env[v] *= v_click_coeff[v];
                if (v_click_env[v] < 0.001f) v_click_env[v] = 0.0f;
            }
            if (v_aux[v] > 0.001f)
                body += z_white() * v_aux[v] * env * 0.2f;
            drive = (float)sp_synth[v][7] * 0.01f; /* DRIVE */
        } else {
            float nz = (float)sp_synth[v][5] * 0.01f; /* NOISE */
            if (nz > 0.001f)
                body += z_white() * nz * env * 0.1f;
            drive = (float)sp_synth[v][6] * 0.01f; /* DRIVE */
        }
        s = drive > 0.001f ? z_sat(body, drive) : body;
        break;
    }
    case Z_SNARE: {
        float x = z_white();
        float a = r_hp[v] * r_bright > 1.0f ? 1.0f : r_hp[v] * r_bright;
        float hp, snap, body, bright;
        float sn = (float)sp_synth[v][4] * 0.01f; /* SNAP */
        float bd = (float)sp_synth[v][5] * 0.01f; /* BODY */
        bright = (float)sp_synth[v][6] * 0.01f;
        hp = a * (v_hp_y1[v] + x - v_hp_x1[v]);
        v_hp_x1[v] = x; v_hp_y1[v] = hp;
        /* tighter band for wires */
        v_lp_y1[v] += (0.18f + 0.55f * v_aux[v]) * (hp - v_lp_y1[v]);
        v_phase[v] += (175.0f + 40.0f * bright) * v_pmul[v] / z_sr;
        if (v_phase[v] >= 1.0f) v_phase[v] -= 1.0f;
        body = z_sinf(v_phase[v] * 6.2831853f);
        /* transient snap from env^3 */
        snap = z_white() * sn * env * env * env * 1.8f;
        s = v_lp_y1[v] * (1.15f + 0.9f * sn)
          + body * (0.35f + 0.55f * bd)
          + snap;
        s = z_sat(s, bright * 0.35f);
        break;
    }
    case Z_CLOSED_HAT: case Z_OPEN_HAT: case Z_CRASH: {
        float x = z_white();
        float y = z_white(); /* 2nd stream — metallic grain */
        float hp = v_hp_coeff[v] * (v_hp_y1[v] + x - v_hp_x1[v]);
        float metal = (x * y); /* bipolar grit */
        v_hp_x1[v] = x; v_hp_y1[v] = hp;
        s = hp * 0.75f + metal * 0.35f * env;
        if (v == Z_CLOSED_HAT)
            s *= 1.15f; /* a bit hotter / shorter character via amp ADSR */
        if (v == Z_CRASH) {
            float sq = 0.0f;
            float m = v_aux[v];
            v_phase[v] += 2890.0f / z_sr;
            if (v_phase[v] >= 1.0f) v_phase[v] -= 1.0f;
            v_phase2[v] += 4370.0f / z_sr;
            if (v_phase2[v] >= 1.0f) v_phase2[v] -= 1.0f;
            sq += v_phase[v] < 0.5f ? 0.14f * m : -0.14f * m;
            sq += v_phase2[v] < 0.5f ? 0.10f * m : -0.10f * m;
            s = s * 0.72f + sq + metal * 0.2f;
        }
        break;
    }
    case Z_RIDE: {
        float beta = (4.0f + 14.0f * env) * (0.4f + v_aux[v]);
        float car = 980.0f / z_sr;
        float x = z_white();
        float hp = 0.28f * (v_hp_y1[v] + x - v_hp_x1[v]);
        v_hp_x1[v] = x; v_hp_y1[v] = hp;
        v_phase2[v] += (980.0f * 5.94f) / z_sr;
        if (v_phase2[v] >= 1.0f) v_phase2[v] -= 1.0f;
        v_phase[v] += car * (1.0f + beta * z_sinf(v_phase2[v] * 6.2831853f));
        v_phase[v] -= (float)(int32_t)v_phase[v];
        s = z_sinf(v_phase[v] * 6.2831853f) * (0.85f + 0.2f * env)
          + v_aux2[v] * hp * env;
        break;
    }
    case Z_EXTRA1: { /* clap: staggered noise bursts + short tone */
        float w = (float)sp_synth[v][4] * 0.01f; /* WAVE */
        float burst;
        float t = 1.0f - env; /* 0 at start → 1 at end */
        /* 3 noise pulses at t≈0, 0.08, 0.16 in env-space (cheap) */
        burst = env * env;
        if (env > 0.75f) burst += (env - 0.75f) * 4.0f;
        if (env > 0.55f && env < 0.85f) burst += 0.7f;
        if (env > 0.35f && env < 0.65f) burst += 0.5f;
        v_phase[v] += (720.0f + 200.0f * w) * v_pmul[v] / z_sr;
        if (v_phase[v] >= 1.0f) v_phase[v] -= 1.0f;
        s = z_white() * burst * (0.7f + 0.5f * (float)sp_synth[v][5] * 0.01f) /* NOISE */
          + z_sinf(v_phase[v] * 6.2831853f) * (1.0f - w) * 0.35f * env;
        (void)t;
        break;
    }
    default:
        break;
    }
    if (v_filt_env[v] > 0.001f && (v == Z_CLOSED_HAT || v == Z_OPEN_HAT
                                   || v == Z_CRASH || v == Z_SNARE)) {
        float fe = v_filt_env[v];
        float x = z_white();
        float hp = (0.25f + 0.5f * fe) * (x - v_hp_x1[v]);
        s = s * (0.85f + 0.15f * fe) + hp * 0.2f * fe;
    }
    if (v_pitch_env[v] > 0.001f && (v == Z_KICK || v == Z_TOM1 || v == Z_TOM2
                                    || v == Z_TOM3 || v == Z_EXTRA1)) {
        /* pitch dest: momentary sharp — scale frequency this sample only */
        float pe = v_pitch_env[v];
        v_phase[v] += (v_freq[v] * 0.35f * pe) / z_sr;
        if (v_phase[v] >= 1.0f) v_phase[v] -= 1.0f;
    }

    z_adsr_tick_all(v);
    env = v_env[v];
    if (env < 0.001f) {
        v_hp_x1[v] = v_hp_y1[v] = v_lp_y1[v] = 0.0f;
        v_svf_lp[v] = v_svf_bp[v] = 0.0f;
    }
    s = z_svf_process(v, s);
    return s * v_level[v] * env;
}

/* FM engine — aggressive 2-op set, clearly different from Analogue. */
static float z_fm_tick(int v)
{
    float s = 0.0f;
    float env = v_env[v];
    float car_hz, mod, idx, x, hp;
    float color;
    if (v_amp_stage[v] == ST_OFF) return 0.0f;

    if (v == Z_KICK || v == Z_TOM1 || v == Z_TOM2 || v == Z_TOM3)
        z_membrane_tick_freq(v);
    else
        v_freq[v] = v_fend[v] + (v_freq[v] - v_fend[v]) * z_pitch_coeff;
    car_hz = v_freq[v] / z_sr;
    if (car_hz < 0.0f) car_hz = 0.0f;
    mod = car_hz * v_fm_ratio[v];
    /* Index falls with env but keeps a floor so FM bite lasts into the body. */
    idx = v_fm_idx[v] * (0.25f + 0.75f * env);
    /* COLOR param (index varies) tilts modulator ratio slightly */
    {
        static const int8_t COLOR_I[Z_NVOICE] = {
            10, 9, 10, 9, 8, 9, 8, 8, 8, 8
        }; /* KICK..RIDE COLOR after CUTOFF/RES reorder */
        int ci = COLOR_I[v];
        color = (ci >= 0 && ci < SYNTH_PARAM_COUNT[v])
              ? (float)sp_synth[v][ci] * 0.01f : 0.5f;
    }
    mod *= (0.85f + 0.3f * color);

    v_phase2[v] += mod;
    if (v_phase2[v] >= 1.0f) v_phase2[v] -= (float)(int32_t)v_phase2[v];
    if (v_phase2[v] < 0.0f) v_phase2[v] += 1.0f;
    {
        float mod_sig = z_sinf(v_phase2[v] * 6.2831853f);
        if (v_fm_fb[v] > 0.0001f)
            mod_sig = z_sat(mod_sig + v_fm_fb[v] * 8.0f * mod_sig * mod_sig, 0.2f);
        v_phase[v] += car_hz * (1.0f + idx * mod_sig);
    }
    v_phase[v] -= (float)(int32_t)v_phase[v];
    if (v_phase[v] < 0.0f) v_phase[v] += 1.0f;
    s = z_sinf(v_phase[v] * 6.2831853f);

    switch (v) {
    case Z_KICK: {
        /* Sub sine under FM carrier — club kick weight */
        float sub_ph = v_phase[v] * 0.5f;
        float sub = z_sinf(sub_ph * 6.2831853f);
        s = s * 0.7f + sub * 0.45f;
        s += z_white() * env * env * (0.04f + v_click_gain[v]);
        if (v_click_env[v] > 0.0f) {
            s += z_white() * v_click_env[v] * v_click_gain[v] * 1.2f;
            v_click_env[v] *= v_click_coeff[v];
            if (v_click_env[v] < 0.001f) v_click_env[v] = 0.0f;
        }
        if (v_aux[v] > 0.001f)
            s += z_white() * v_aux[v] * env * 0.2f;
        s = z_sat(s, (float)sp_synth[v][7] * 0.01f); /* DRIVE */
        break;
    }
    case Z_TOM1: case Z_TOM2: case Z_TOM3:
        s = z_sat(s + 0.15f * env * z_sinf(v_phase[v] * 12.566f),
                  (float)sp_synth[v][6] * 0.01f);
        break;
    case Z_SNARE: {
        float sn = (float)sp_synth[v][4] * 0.01f;
        float bd = (float)sp_synth[v][5] * 0.01f;
        x = z_white();
        hp = 0.58f * (v_hp_y1[v] + x - v_hp_x1[v]);
        v_hp_x1[v] = x; v_hp_y1[v] = hp;
        s = s * (0.4f + 0.45f * bd)
          + hp * v_aux[v] * (0.85f + 0.7f * sn)
          + z_white() * sn * env * env * env * 1.4f;
        s = z_sat(s, (float)sp_synth[v][6] * 0.008f); /* BRIGHT as mild sat */
        break;
    }
    case Z_CRASH: {
        float p2 = v_phase[v] * v_aux[v];
        float p3;
        p2 -= (float)(int32_t)p2;
        p3 = v_phase[v] * (v_aux[v] * 1.37f);
        p3 -= (float)(int32_t)p3;
        s = s * 0.55f + 0.35f * z_sinf(p2 * 6.2831853f)
          + 0.25f * z_sinf(p3 * 6.2831853f);
        x = z_white();
        hp = 0.28f * (v_hp_y1[v] + x - v_hp_x1[v]);
        v_hp_x1[v] = x; v_hp_y1[v] = hp;
        s += hp * 0.28f * env + (x * z_white()) * 0.12f * env;
        break;
    }
    case Z_RIDE: {
        x = z_white();
        hp = 0.3f * (v_hp_y1[v] + x - v_hp_x1[v]);
        v_hp_x1[v] = x; v_hp_y1[v] = hp;
        s = s * (0.8f + 0.25f * env) + v_aux2[v] * hp * env;
        break;
    }
    case Z_EXTRA1: {
        float burst = env * env;
        if (env > 0.55f && env < 0.9f) burst += 0.6f;
        if (env > 0.3f && env < 0.7f) burst += 0.45f;
        x = z_white();
        hp = 0.55f * (v_hp_y1[v] + x - v_hp_x1[v]);
        v_hp_x1[v] = x; v_hp_y1[v] = hp;
        s = s * 0.3f + hp * v_aux[v] * burst;
        break;
    }
    case Z_CLOSED_HAT: case Z_OPEN_HAT: {
        /* FM carrier + ring-mod noise — more metal than ANA hats */
        x = z_white();
        s = s * 0.7f + (s * x) * 0.45f * env + x * 0.1f * env;
        break;
    }
    default:
        break;
    }

    if (v_pitch_env[v] > 0.001f)
        v_phase[v] += (v_freq[v] * 0.4f * v_pitch_env[v]) / z_sr;
    if (v_filt_env[v] > 0.001f && (v == Z_CLOSED_HAT || v == Z_OPEN_HAT
                                   || v == Z_CRASH || v == Z_SNARE || v == Z_RIDE)) {
        float fe = v_filt_env[v];
        x = z_white();
        hp = (0.2f + 0.55f * fe) * (v_hp_y1[v] + x - v_hp_x1[v]);
        v_hp_x1[v] = x; v_hp_y1[v] = hp;
        s = s * (0.75f + 0.25f * fe) + hp * 0.15f * fe;
    }

    z_adsr_tick_all(v);
    env = v_env[v];
    if (env < 0.001f) {
        v_hp_x1[v] = v_hp_y1[v] = v_lp_y1[v] = 0.0f;
        v_svf_lp[v] = v_svf_bp[v] = 0.0f;
    }
    s = z_svf_process(v, s);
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
        if (!v_choke[v]) { v_env[v] = 0.0f; v_amp_stage[v] = ST_OFF; }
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
        v_env[i] = 0.0f; v_filt_env[i] = 0.0f; v_pitch_env[i] = 0.0f;
        v_amp_stage[i] = v_filt_stage[i] = v_pitch_stage[i] = ST_OFF;
        v_choke[i] = 0;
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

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

#ifdef GM_BRAIDS
#include "mi/gm_braids.h"
#else
/* Stubs for tests/test_core (no Braids link). */
enum { GM_BRAIDS_PITCHED_N = 8, GM_BRAIDS_DRUM_N = 5, GM_BRAIDS_VOICES = 8 };
static void gm_braids_init(float s) { (void)s; }
static void gm_braids_voice_init(int v) { (void)v; }
static void gm_braids_set_pitched_shape(int v, int s) { (void)v; (void)s; }
static void gm_braids_set_drum_shape(int v, int s) { (void)v; (void)s; }
static void gm_braids_set_midi_note(int v, int n) { (void)v; (void)n; }
static void gm_braids_set_timbre_color(int v, int t, int c) { (void)v; (void)t; (void)c; }
static void gm_braids_strike(int v) { (void)v; }
static void gm_braids_render(int v, float *l, float *r, int n)
{
    int i; (void)v;
    if (l) for (i = 0; i < n; i++) l[i] = 0.0f;
    if (r) for (i = 0; i < n; i++) r[i] = 0.0f;
}
static const char *gm_braids_pitched_name(int s) { (void)s; return "CSAW"; }
static const char *gm_braids_drum_name(int s) { (void)s; return "KICK"; }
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
static uint8_t z_voice_eng[Z_NTRACK];
static uint8_t z_track_kind_v[Z_NTRACK];
static uint8_t z_track_note_v[Z_NTRACK];
static int z_kind(int track); /* fwd — Braids param tables need it early */
static int z_playing_v = 0;
static int z_step_v = -1;                 /* track-0 display step */
static float z_step_left = 0.0f;
static uint32_t z_tick_v = 0;
static uint32_t z_pat[Z_NTRACK];
static z_lane_t z_lanes[Z_NTRACK];
static int z_lane_pos[Z_NTRACK];          /* next step index in each lane */
static int z_lane_disp[Z_NTRACK];         /* last fired step (-1 idle) */
static uint32_t z_rng = 0x9E3779B9u;
static uint32_t z_noise = 0x1234567u;

static float v_phase[Z_NTRACK];
static float v_phase2[Z_NTRACK];
static float v_freq[Z_NTRACK];
static float v_env[Z_NTRACK];
static float v_level[Z_NTRACK];
static float v_vel[Z_NTRACK];           /* last trigger velocity — live LEVEL apply */
static float v_hp_x1[Z_NTRACK], v_hp_y1[Z_NTRACK];
static float v_lp_y1[Z_NTRACK];

static float r_gain[Z_NTRACK];
static float r_tau[Z_NTRACK];
static float r_f0[Z_NTRACK];
static float r_f1[Z_NTRACK];
static float r_hp[Z_NTRACK];
static float r_decay_mul, r_pitch_mul, r_bright;
static float v_coeff[Z_NTRACK];
static uint16_t v_choke[Z_NTRACK];
static float v_pmul[Z_NTRACK];
static float v_fend[Z_NTRACK];
static float v_aux[Z_NTRACK], v_aux2[Z_NTRACK];
static float v_hp_coeff[Z_NTRACK];
static float v_click_env[Z_NTRACK], v_click_gain[Z_NTRACK], v_click_coeff[Z_NTRACK];
static float z_pitch_coeff; /* toms fallback 1-pole */
static float v_p_age[Z_NTRACK];   /* samples into membrane glide */
static float v_p_dur[Z_NTRACK];   /* glide length, samples */
static float v_flog0[Z_NTRACK];  /* ln start Hz */
static float v_flog1[Z_NTRACK];  /* ln end Hz */
static float v_fm_idx[Z_NTRACK];          /* 2-op FM modulation index */
static float v_fm_ratio[Z_NTRACK];        /* modulator / carrier */
static float v_fm_fb[Z_NTRACK];           /* mild feedback */
static float v_filt_env[Z_NTRACK], v_pitch_env[Z_NTRACK];
static uint8_t v_amp_stage[Z_NTRACK], v_filt_stage[Z_NTRACK], v_pitch_stage[Z_NTRACK];
static float v_amp_coeff[Z_NTRACK], v_filt_coeff[Z_NTRACK], v_pitch_coeff_e[Z_NTRACK];
static float v_amp_target[Z_NTRACK], v_filt_target[Z_NTRACK], v_pitch_target[Z_NTRACK];
enum { ST_OFF = 0, ST_A = 1, ST_D = 2, ST_S = 3, ST_R = 4 };

/* Tone params only (EDIT). Amp envelope is ADSR via z_adsr_*.
 * defs = recipe centre: UI boots here; FM RATIO is x/32 (16=0.5, 32=1.0, 190≈5.94).
 * Filter (CUTOFF/RES/MODE) lives on the per-track FILTER page — not here. */
static const z_param_def_t SYNTH_PARAMS[Z_NVOICE][Z_PARAM_MAX] = {
    /*KICK*/   {{"LEVEL",0,150,100},{"PITCH",-12,12,0},{"CLICK",0,100,0},{"TONE",0,100,100},{"NOISE",0,100,0},{"DRIVE",0,100,0},{"RATIO",1,200,16},{"INDEX",0,100,50},{"COLOR",0,100,50},{"FB",0,100,0}},
    /*TOM1*/   {{"LEVEL",0,150,100},{"PITCH",-12,12,0},{"TONE",0,100,100},{"NOISE",0,100,0},{"DRIVE",0,100,0},{"RATIO",1,200,32},{"INDEX",0,100,45},{"COLOR",0,100,50}},
    /*SNARE*/  {{"LEVEL",0,150,100},{"PITCH",-12,12,0},{"SNAP",0,100,100},{"BODY",0,100,100},{"BRIGHT",0,100,60},{"NOISE",0,100,60},{"RATIO",1,200,45},{"INDEX",0,100,35},{"COLOR",0,100,55},{"DRIVE",0,100,0}},
    /*TOM2*/   {{"LEVEL",0,150,100},{"PITCH",-12,12,0},{"TONE",0,100,100},{"NOISE",0,100,0},{"DRIVE",0,100,0},{"RATIO",1,200,32},{"INDEX",0,100,40},{"COLOR",0,100,50}},
    /*CHAT*/   {{"LEVEL",0,150,100},{"BRIGHT",0,100,50},{"TONE",0,100,50},{"NOISE",0,100,0},{"RATIO",1,200,47},{"INDEX",0,100,50},{"COLOR",0,100,50},{"METAL",0,100,0}},
    /*TOM3*/   {{"LEVEL",0,150,100},{"PITCH",-12,12,0},{"TONE",0,100,100},{"NOISE",0,100,0},{"DRIVE",0,100,0},{"RATIO",1,200,24},{"INDEX",0,100,35},{"COLOR",0,100,50}},
    /*OHAT*/   {{"LEVEL",0,150,100},{"BRIGHT",0,100,50},{"TONE",0,100,50},{"NOISE",0,100,0},{"RATIO",1,200,62},{"INDEX",0,100,50},{"COLOR",0,100,50},{"METAL",0,100,0}},
    /*CRASH*/  {{"LEVEL",0,150,100},{"BRIGHT",0,100,50},{"METAL",0,100,50},{"NOISE",0,100,0},{"RATIO",1,200,81},{"INDEX",0,100,55},{"COLOR",0,100,50},{"DRIVE",0,100,0}},
    /*EXTRA*/  {{"LEVEL",0,150,100},{"PITCH",-12,12,0},{"WAVE",0,100,100},{"NOISE",0,100,70},{"RATIO",1,200,70},{"INDEX",0,100,40},{"COLOR",0,100,50},{"DRIVE",0,100,0}},
    /*RIDE*/   {{"LEVEL",0,150,100},{"PING",0,100,50},{"STICK",0,100,50},{"BRIGHT",0,100,40},{"RATIO",1,200,190},{"INDEX",0,100,40},{"COLOR",0,100,50},{"NOISE",0,100,0}},
};
static const uint8_t SYNTH_PARAM_COUNT[Z_NVOICE] = {10, 8, 10, 8, 8, 8, 8, 8, 8, 8};
/* Braids EDIT: one page — LEVEL + shape TIMBRE/COLOR (MI manual names, short). */
enum { Z_BRAIDS_PARAM_N = 3 };
/* Labels = MI Braids quickstart TIMBRE/COLOR meanings (short for EDIT cards). */
static const z_param_def_t BRAIDS_PITCHED_PARAMS[GM_BRAIDS_PITCHED_N][Z_BRAIDS_PARAM_N] = {
    /* CSAW */    {{"LEVEL",0,150,100},{"NOTCH",0,100,50},{"POLAR",0,100,50}},
    /* MORPH */   {{"LEVEL",0,150,100},{"SHAPE",0,100,50},{"DIST",0,100,50}},
    /* SAW SUB */ {{"LEVEL",0,150,100},{"SHAPE",0,100,50},{"SUB",0,100,50}},
    /* SAW SYNC */{{"LEVEL",0,150,100},{"RATIO",0,100,50},{"MIX",0,100,50}},
    /* FM */      {{"LEVEL",0,150,100},{"INDEX",0,100,50},{"RATIO",0,100,50}},
    /* SWARM */   {{"LEVEL",0,150,100},{"DETUNE",0,100,50},{"HPF",0,100,50}},
    /* PLUCKED */ {{"LEVEL",0,150,100},{"DECAY",0,100,50},{"POS",0,100,50}},
    /* HARMONICS*/{{"LEVEL",0,150,100},{"HARM#",0,100,50},{"PEAK",0,100,50}},
};
static const z_param_def_t BRAIDS_DRUM_PARAMS[GM_BRAIDS_DRUM_N][Z_BRAIDS_PARAM_N] = {
    /* KICK */      {{"LEVEL",0,150,100},{"DECAY",0,100,50},{"BRIGHT",0,100,50}},
    /* SNARE */     {{"LEVEL",0,150,100},{"TONE",0,100,50},{"NOISE",0,100,50}},
    /* CYMBAL */    {{"LEVEL",0,150,100},{"CUTOFF",0,100,50},{"NOISE",0,100,50}},
    /* STRUCK DRUM*/{{"LEVEL",0,150,100},{"DECAY",0,100,50},{"HARM",0,100,50}},
    /* STRUCK BELL*/{{"LEVEL",0,150,100},{"DECAY",0,100,50},{"HARM",0,100,50}},
};
static int16_t sp_synth[Z_NTRACK][Z_PARAM_MAX];
static int16_t sp_adsr[Z_NTRACK][Z_NDEST][Z_NADSR];

static int z_braids_engine(int track)
{
    int e;
    if (track < 0 || track >= Z_NTRACK) return 0;
    e = (int)z_voice_eng[track];
    return e == Z_ENGINE_BRAIDS_PITCHED || e == Z_ENGINE_BRAIDS_DRUM;
}

static const z_param_def_t *z_braids_param_row(int track, int *count_out)
{
    int eng, shape;
    if (count_out) *count_out = Z_BRAIDS_PARAM_N;
    if (track < 0 || track >= Z_NTRACK) return BRAIDS_PITCHED_PARAMS[0];
    eng = (int)z_voice_eng[track];
    shape = z_kind(track);
    if (eng == Z_ENGINE_BRAIDS_DRUM) {
        if (shape < 0 || shape >= GM_BRAIDS_DRUM_N) shape = 0;
        return BRAIDS_DRUM_PARAMS[shape];
    }
    if (shape < 0 || shape >= GM_BRAIDS_PITCHED_N) shape = 0;
    return BRAIDS_PITCHED_PARAMS[shape];
}

static void z_braids_push_tc(int track)
{
    int timbre, color;
    if (!z_braids_engine(track)) return;
    timbre = sp_synth[track][1] * 327;
    if (timbre > 32767) timbre = 32767;
    if (timbre < 0) timbre = 0;
    color = sp_synth[track][2] * 327;
    if (color > 32767) color = 32767;
    if (color < 0) color = 0;
    gm_braids_set_timbre_color(track, timbre, color);
}

static void z_load_braids_defaults(int track)
{
    const z_param_def_t *row;
    int i, n, w;
    if (track < 0 || track >= Z_NTRACK) return;
    row = z_braids_param_row(track, &n);
    for (i = 0; i < Z_PARAM_MAX; i++)
        sp_synth[track][i] = (i < n) ? row[i].def : 0;
    /* Amp ADSR: short hit for drums, slightly longer for pitched. */
    if ((int)z_voice_eng[track] == Z_ENGINE_BRAIDS_DRUM) {
        sp_adsr[track][Z_DEST_AMP][Z_ADSR_A] = 0;
        sp_adsr[track][Z_DEST_AMP][Z_ADSR_D] = 40;
        sp_adsr[track][Z_DEST_AMP][Z_ADSR_S] = 0;
        sp_adsr[track][Z_DEST_AMP][Z_ADSR_R] = 22;
    } else {
        sp_adsr[track][Z_DEST_AMP][Z_ADSR_A] = 0;
        sp_adsr[track][Z_DEST_AMP][Z_ADSR_D] = 55;
        sp_adsr[track][Z_DEST_AMP][Z_ADSR_S] = 35;
        sp_adsr[track][Z_DEST_AMP][Z_ADSR_R] = 40;
    }
    for (w = 0; w < Z_NADSR; w++) {
        sp_adsr[track][Z_DEST_FILT][w] = 0;
        sp_adsr[track][Z_DEST_PITCH][w] = 0;
    }
    z_braids_push_tc(track);
}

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

/* Per-track filter (stmlib::Svf port — MIT, Émilie Gillet / Cytomic-Simper).
 * Not part of EDIT voice recipes. CUTOFF/RES/MODE live on FILTER page. */
/* Z_FILT_* from gm_core.h */
static int16_t sp_filt_cut[Z_NTRACK];
static int16_t sp_filt_res[Z_NTRACK];
static uint8_t sp_filt_mode[Z_NTRACK];
static float v_svf_g[Z_NTRACK], v_svf_r[Z_NTRACK], v_svf_h[Z_NTRACK];
static float v_svf_s1[Z_NTRACK], v_svf_s2[Z_NTRACK];

static float z_svf_tan_dirty(float f)
{
    /* OnePole::tan<FREQUENCY_DIRTY> — optimised below ~8 kHz */
    const float a = 3.736e-01f * 31.00627668f; /* 0.3736 * pi^3 */
    if (f > 0.497f) f = 0.497f;
    if (f < 0.0f) f = 0.0f;
    return f * (3.14159265f + a * f * f);
}

static void z_svf_set_coeffs(int v, int cutoff, int res)
{
    float x, fc, f, q, g, r, h;
    if (cutoff < 0) cutoff = 0;
    if (cutoff > 100) cutoff = 100;
    if (res < 0) res = 0;
    if (res > 100) res = 100;
    x = (float)cutoff * 0.01f;
    fc = 120.0f * z_exp2f(x * x * 6.6f); /* 120 .. ~12.3 kHz */
    if (fc > z_sr * 0.40f) fc = z_sr * 0.40f;
    f = fc / z_sr;
    q = 0.5f + 19.5f * ((float)res * 0.01f); /* Q 0.5 .. 20 */
    if (q < 0.5f) q = 0.5f;
    g = z_svf_tan_dirty(f);
    r = 1.0f / q;
    h = 1.0f / (1.0f + r * g + g * g);
    v_svf_g[v] = g;
    v_svf_r[v] = r;
    v_svf_h[v] = h;
}

static void z_filt_apply_ui(int v)
{
    int cut = (int)sp_filt_cut[v];
    /* ENV FILTER dest nudges cutoff open while shaped */
    if (v_filt_env[v] > 0.001f) {
        cut += (int)(v_filt_env[v] * 40.0f);
        if (cut > 100) cut = 100;
    }
    z_svf_set_coeffs(v, cut, (int)sp_filt_res[v]);
}

static float z_svf_process(int v, float in)
{
    float g = v_svf_g[v], r = v_svf_r[v], h = v_svf_h[v];
    float s1 = v_svf_s1[v], s2 = v_svf_s2[v];
    float hp, bp, lp;
    hp = (in - r * s1 - g * s1 - s2) * h;
    bp = g * hp + s1;
    s1 = g * hp + bp;
    lp = g * bp + s2;
    s2 = g * bp + lp;
    v_svf_s1[v] = s1;
    v_svf_s2[v] = s2;
    if (sp_filt_mode[v] == Z_FILT_BP) return bp;
    if (sp_filt_mode[v] == Z_FILT_HP) return hp;
    return lp;
}

int z_filt_get(int track, int which)
{
    if (track < 0 || track >= Z_NTRACK) return 0;
    if (which == 0) return (int)sp_filt_cut[track];
    if (which == 1) return (int)sp_filt_res[track];
    return (int)sp_filt_mode[track];
}

void z_filt_set(int track, int which, int v)
{
    if (track < 0 || track >= Z_NTRACK) return;
    if (which == 0) {
        if (v < 0) v = 0;
        if (v > 100) v = 100;
        sp_filt_cut[track] = (int16_t)v;
    } else if (which == 1) {
        if (v < 0) v = 0;
        if (v > 100) v = 100;
        sp_filt_res[track] = (int16_t)v;
    } else {
        if (v < Z_FILT_LP) v = Z_FILT_LP;
        if (v > Z_FILT_HP) v = Z_FILT_HP;
        sp_filt_mode[track] = (uint8_t)v;
    }
    z_svf_set_coeffs(track, (int)sp_filt_cut[track], (int)sp_filt_res[track]);
}

void z_filt_snapshot(int16_t cut[Z_NTRACK], int16_t res[Z_NTRACK], uint8_t mode[Z_NTRACK])
{
    int t;
    for (t = 0; t < Z_NTRACK; t++) {
        cut[t] = sp_filt_cut[t];
        res[t] = sp_filt_res[t];
        mode[t] = sp_filt_mode[t];
    }
}

void z_filt_restore(const int16_t cut[Z_NTRACK], const int16_t res[Z_NTRACK], const uint8_t mode[Z_NTRACK])
{
    int t;
    for (t = 0; t < Z_NTRACK; t++) {
        sp_filt_cut[t] = cut[t];
        sp_filt_res[t] = res[t];
        sp_filt_mode[t] = mode[t] <= Z_FILT_HP ? mode[t] : Z_FILT_LP;
        z_svf_set_coeffs(t, (int)sp_filt_cut[t], (int)sp_filt_res[t]);
    }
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


static int z_kind(int track)
{
    int k;
    if (track < 0 || track >= Z_NTRACK) return Z_KICK;
    k = (int)z_track_kind_v[track];
    if (k < 0 || k >= Z_NVOICE) return Z_KICK;
    return k;
}

static void z_apply_recipe_gain(int track)
{
    static const float G[Z_NVOICE] = {
        0.70f, 0.45f, 0.48f, 0.44f, 0.30f, 0.44f, 0.30f, 0.24f, 0.36f, 0.32f,
    };
    static const float TAU[Z_NVOICE] = {
        0.11f, 0.09f, 0.045f, 0.10f, 0.018f, 0.12f, 0.09f, 0.32f, 0.04f, 0.18f,
    };
    static const float F0[Z_NVOICE] = {
        1400.0f, 220.0f, 190.0f, 180.0f, 0.0f, 150.0f, 0.0f, 0.0f, 920.0f, 980.0f,
    };
    static const float F1[Z_NVOICE] = {
        48.0f, 90.0f, 175.0f, 72.0f, 0.0f, 58.0f, 0.0f, 0.0f, 520.0f, 980.0f,
    };
    static const float HP[Z_NVOICE] = {
        0.0f, 0.0f, 0.62f, 0.0f, 0.52f, 0.0f, 0.48f, 0.34f, 0.0f, 0.0f,
    };
    int k = z_kind(track);
    r_gain[track] = G[k]; r_tau[track] = TAU[k];
    r_f0[track] = F0[k]; r_f1[track] = F1[k]; r_hp[track] = HP[k];
}

static void z_init_recipes(void)
{
    int i;
    for (i = 0; i < Z_NTRACK; i++)
        z_apply_recipe_gain(i);
    r_decay_mul = 1.0f; r_pitch_mul = 1.0f; r_bright = 1.0f;
}

static void z_apply_lane(int track)
{
    uint32_t mask = 0;
    z_lane_t *L = &z_lanes[track];
    if (track < 0 || track >= Z_NTRACK) return;
    if (L->euclidean) {
        uint8_t n = L->n ? L->n : 16;
        if (n > Z_MAX_STEPS) n = Z_MAX_STEPS;
        eu_pattern(&mask, n, L->k, L->rotation);
        z_pat[track] = mask;
    }
}

static const int16_t AMP_ADSR_KIND[Z_NVOICE][Z_NADSR] = {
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

static void z_load_kind_defaults(int track, int kind)
{
    int i, w;
    if (track < 0 || track >= Z_NTRACK) return;
    if (kind < 0 || kind >= Z_NVOICE) kind = Z_KICK;
    z_track_kind_v[track] = (uint8_t)kind;
    z_apply_recipe_gain(track);
    for (i = 0; i < Z_PARAM_MAX; i++)
        sp_synth[track][i] = i < SYNTH_PARAM_COUNT[kind] ? SYNTH_PARAMS[kind][i].def : 0;
    for (w = 0; w < Z_NADSR; w++)
        sp_adsr[track][Z_DEST_AMP][w] = AMP_ADSR_KIND[kind][w];
    for (w = 0; w < Z_NADSR; w++) {
        sp_adsr[track][Z_DEST_FILT][w] = 0;
        sp_adsr[track][Z_DEST_PITCH][w] = 0;
    }
}

void z_track_set_kind(int track, int kind)
{
    if (track < 0 || track >= Z_NTRACK) return;
    if (kind < 0 || kind >= Z_NVOICE) kind = Z_KICK;
    z_track_kind_v[track] = (uint8_t)kind;
    z_apply_recipe_gain(track);
}

void z_track_reset_sound(int track)
{
    if (track < 0 || track >= Z_NTRACK) return;
    if (z_braids_engine(track))
        z_load_braids_defaults(track);
    else
        z_load_kind_defaults(track, z_kind(track));
}

int z_track_kind(int track)
{
    return z_kind(track);
}

void z_init(float sample_rate, uint32_t seed)
{
    int v;
    z_sr = sample_rate > 1.0f ? sample_rate : 44100.0f;
    z_rng = seed ? seed : 0xC0FFEEU;
    z_noise = z_rng ^ 0xA5A5A5A5u;
    z_bpm_v = 120; z_swing_v = 0; z_engine_v = Z_ENGINE_ANA; z_playing_v = 0;
    {
        int ve;
        for (ve = 0; ve < Z_NTRACK; ve++) {
            z_voice_eng[ve] = Z_ENGINE_ANA;
            z_track_kind_v[ve] = Z_KICK;
            z_track_note_v[ve] = 48;
        }
    }
    z_step_v = -1; z_step_left = 0.0f; z_tick_v = 0;
    z_pitch_coeff = z_expf(-1.0f / (0.03f * z_sr));
    z_init_recipes();
    gm_braids_init(z_sr);
    for (v = 0; v < Z_NTRACK; v++) {
        gm_braids_voice_init(v);
        z_pat[v] = 0;
        z_lanes[v].k = 0; z_lanes[v].n = 16; z_lanes[v].rotation = 0;
        z_lanes[v].euclidean = 1; z_lanes[v].seq_on = 0;
        z_lane_pos[v] = 0; z_lane_disp[v] = -1;
        v_phase[v] = v_phase2[v] = v_freq[v] = v_env[v] = v_level[v] = 0.0f;
        v_vel[v] = 0.0f;
        v_hp_x1[v] = v_hp_y1[v] = v_lp_y1[v] = 0.0f;
        v_svf_s1[v] = v_svf_s2[v] = 0.0f;
        sp_filt_cut[v] = 100; /* open */
        sp_filt_res[v] = 0;
        sp_filt_mode[v] = Z_FILT_LP;
        z_svf_set_coeffs(v, 100, 0);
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
        z_load_kind_defaults(v, Z_KICK);
    }
    /* Boot: track 0 = kick E(4,16) armed */
    z_lane_set_euclid(0, 4, 16, 0);
    z_lanes[0].seq_on = 1;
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
    if (engine == Z_ENGINE_FM) z_engine_v = Z_ENGINE_FM;
    else if (engine == Z_ENGINE_BRAIDS_PITCHED) z_engine_v = Z_ENGINE_BRAIDS_PITCHED;
    else if (engine == Z_ENGINE_BRAIDS_DRUM) z_engine_v = Z_ENGINE_BRAIDS_DRUM;
    else z_engine_v = Z_ENGINE_ANA;
}
int z_engine(void) { return z_engine_v; }

void z_voice_set_engine(int track, int engine)
{
    uint8_t e = Z_ENGINE_ANA;
    uint8_t prev;
    if (track < 0 || track >= Z_NTRACK) return;
    prev = z_voice_eng[track];
    if (engine == Z_ENGINE_FM) e = Z_ENGINE_FM;
    else if (engine == Z_ENGINE_BRAIDS_PITCHED) e = Z_ENGINE_BRAIDS_PITCHED;
    else if (engine == Z_ENGINE_BRAIDS_DRUM) e = Z_ENGINE_BRAIDS_DRUM;
    z_voice_eng[track] = e;
    if (e != prev) {
        if (e == Z_ENGINE_BRAIDS_PITCHED || e == Z_ENGINE_BRAIDS_DRUM)
            z_load_braids_defaults(track);
        else
            z_load_kind_defaults(track, z_kind(track));
    }
}
int z_voice_engine(int track)
{
    if (track < 0 || track >= Z_NTRACK) return Z_ENGINE_ANA;
    return (int)z_voice_eng[track];
}

void z_track_set_note(int track, int note)
{
    if (track < 0 || track >= Z_NTRACK) return;
    if (note < 0) note = 0;
    if (note > 127) note = 127;
    z_track_note_v[track] = (uint8_t)note;
}
int z_track_note(int track)
{
    if (track < 0 || track >= Z_NTRACK) return 48;
    return (int)z_track_note_v[track];
}

void z_set_playing(int on)
{
    int v;
    if (on && !z_playing_v) {
        z_step_v = -1;
        z_step_left = 0.0f;
        z_tick_v = 0;
        for (v = 0; v < Z_NTRACK; v++) {
            z_lane_pos[v] = 0;
            z_lane_disp[v] = -1;
        }
    }
    if (!on) {
        z_step_v = -1;
        for (v = 0; v < Z_NTRACK; v++)
            z_lane_disp[v] = -1;
    }
    z_playing_v = on ? 1 : 0;
}
int z_playing(void) { return z_playing_v; }
int z_current_step(void) { return z_step_v; }
uint32_t z_global_tick(void) { return z_tick_v; }

const uint32_t *z_pattern(void) { return z_pat; }
uint32_t z_lane_mask(int track)
{
    if (track < 0 || track >= Z_NTRACK) return 0;
    return z_pat[track];
}

void z_pattern_set(const uint32_t words[Z_NTRACK])
{
    int v;
    for (v = 0; v < Z_NTRACK; v++) {
        z_pat[v] = words[v];
        z_lanes[v].euclidean = 0;
    }
}

void z_toggle(int track, int step)
{
    uint8_t n;
    if (track < 0 || track >= Z_NTRACK || step < 0) return;
    n = z_lanes[track].n ? z_lanes[track].n : 16;
    if (step >= (int)n || step >= Z_MAX_STEPS) return;
    z_lanes[track].euclidean = 0;
    z_pat[track] ^= (uint32_t)(1u << step);
}

void z_clear(void)
{
    int v;
    for (v = 0; v < Z_NTRACK; v++) {
        z_pat[v] = 0;
        z_lanes[v].k = 0; z_lanes[v].euclidean = 1;
        z_lanes[v].seq_on = 0; /* caller re-arms active tracks */
    }
}

void z_lane_get(int track, z_lane_t *out)
{
    if (!out || track < 0 || track >= Z_NTRACK) return;
    *out = z_lanes[track];
}

int z_lane_set(int track, const z_lane_t *cfg)
{
    if (!cfg || track < 0 || track >= Z_NTRACK) return -1;
    z_lanes[track] = *cfg;
    if (z_lanes[track].n < 1) z_lanes[track].n = 1;
    if (z_lanes[track].n > Z_MAX_STEPS) z_lanes[track].n = Z_MAX_STEPS;
    if (z_lanes[track].euclidean) z_apply_lane(track);
    return 0;
}

void z_lane_set_euclid(int track, uint8_t k, uint8_t n, uint8_t rotation)
{
    z_lane_t L;
    if (track < 0 || track >= Z_NTRACK) return;
    if (n < 1) n = 1;
    if (n > Z_MAX_STEPS) n = Z_MAX_STEPS;
    if (k > n) k = n;
    rotation = (uint8_t)(n ? (rotation % n) : 0);
    L.k = k; L.n = n; L.rotation = rotation; L.euclidean = 1;
    L.seq_on = z_lanes[track].seq_on;
    z_lane_set(track, &L);
    if ((int)z_lane_pos[track] >= (int)n)
        z_lane_pos[track] = 0;
}

int z_lane_step_hit(int track, int step)
{
    uint8_t n;
    if (track < 0 || track >= Z_NTRACK || step < 0) return 0;
    n = z_lanes[track].n ? z_lanes[track].n : 16;
    if (step >= (int)n || step >= Z_MAX_STEPS) return 0;
    return (z_pat[track] & (1u << step)) ? 1 : 0;
}

int z_lane_current_step(int track)
{
    if (track < 0 || track >= Z_NTRACK) return -1;
    return z_lane_disp[track];
}

void z_lane_retarget(int from_voice, int to_voice)
{
    /* Legacy: change track 0's drum kind, keep its independent pattern. */
    (void)from_voice;
    if (to_voice < 0 || to_voice >= Z_NVOICE) return;
    z_track_set_kind(0, to_voice);
    z_lanes[0].seq_on = 1;
}

int z_param_count(int track)
{
    int kind, n;
    if (track < 0 || track >= Z_NTRACK) return 0;
    if (z_braids_engine(track)) {
        z_braids_param_row(track, &n);
        return n;
    }
    kind = z_kind(track);
    return SYNTH_PARAM_COUNT[kind];
}

const z_param_def_t *z_param_def(int track, int i)
{
    int kind, n;
    const z_param_def_t *row;
    if (track < 0 || track >= Z_NTRACK) return 0;
    if (z_braids_engine(track)) {
        row = z_braids_param_row(track, &n);
        if (i < 0 || i >= n) return 0;
        return &row[i];
    }
    kind = z_kind(track);
    if (i < 0 || i >= SYNTH_PARAM_COUNT[kind]) return 0;
    return &SYNTH_PARAMS[kind][i];
}
int z_param_get(int track, int i)
{
    int kind, n;
    if (track < 0 || track >= Z_NTRACK) return 0;
    if (z_braids_engine(track)) {
        z_braids_param_row(track, &n);
        if (i < 0 || i >= n) return 0;
        return sp_synth[track][i];
    }
    kind = z_kind(track);
    if (i < 0 || i >= SYNTH_PARAM_COUNT[kind]) return 0;
    return sp_synth[track][i];
}
void z_param_set(int track, int i, int v)
{
    const z_param_def_t *d;
    int kind, n;
    if (track < 0 || track >= Z_NTRACK) return;
    if (z_braids_engine(track)) {
        const z_param_def_t *row = z_braids_param_row(track, &n);
        if (i < 0 || i >= n) return;
        d = &row[i];
        if (v < d->min) v = d->min;
        if (v > d->max) v = d->max;
        sp_synth[track][i] = (int16_t)v;
        if (v_env[track] > 0.0001f && i == 0)
            v_level[track] = v_vel[track] * (float)v * 0.01f;
        if (i == 1 || i == 2)
            z_braids_push_tc(track);
        return;
    }
    kind = z_kind(track);
    if (i < 0 || i >= SYNTH_PARAM_COUNT[kind]) return;
    d = &SYNTH_PARAMS[kind][i];
    if (v < d->min) v = d->min;
    if (v > d->max) v = d->max;
    sp_synth[track][i] = (int16_t)v;
    if (v_env[track] > 0.0001f && i == 0)
        v_level[track] = v_vel[track] * r_gain[track] * (float)v * 0.01f;
}

void z_params_snapshot(int16_t synth[Z_NTRACK][Z_PARAM_MAX])
{
    int v, i;
    if (!synth) return;
    for (v = 0; v < Z_NTRACK; v++)
        for (i = 0; i < Z_PARAM_MAX; i++) synth[v][i] = sp_synth[v][i];
}
void z_params_restore(const int16_t synth[Z_NTRACK][Z_PARAM_MAX])
{
    int v, i;
    if (!synth) return;
    for (v = 0; v < Z_NTRACK; v++) {
        if (z_braids_engine(v)) {
            int n;
            const z_param_def_t *row = z_braids_param_row(v, &n);
            for (i = 0; i < Z_PARAM_MAX; i++) {
                int x = synth[v][i];
                if (i < n) {
                    if (x < row[i].min) x = row[i].min;
                    if (x > row[i].max) x = row[i].max;
                }
                sp_synth[v][i] = (int16_t)x;
            }
            z_braids_push_tc(v);
            continue;
        }
        {
            int kind = z_kind(v);
            for (i = 0; i < Z_PARAM_MAX; i++) {
                int x = synth[v][i];
                if (i < SYNTH_PARAM_COUNT[kind]) {
                    if (x < SYNTH_PARAMS[kind][i].min) x = SYNTH_PARAMS[kind][i].min;
                    if (x > SYNTH_PARAMS[kind][i].max) x = SYNTH_PARAMS[kind][i].max;
                }
                sp_synth[v][i] = (int16_t)x;
            }
        }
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

int z_adsr_get(int track, int dest, int which)
{
    if (track < 0 || track >= Z_NTRACK) return 0;
    if (dest < 0 || dest >= Z_NDEST || which < 0 || which >= Z_NADSR) return 0;
    return sp_adsr[track][dest][which];
}

void z_adsr_set(int track, int dest, int which, int v)
{
    if (track < 0 || track >= Z_NTRACK) return;
    if (dest < 0 || dest >= Z_NDEST || which < 0 || which >= Z_NADSR) return;
    if (v < 0) v = 0;
    if (v > 100) v = 100;
    sp_adsr[track][dest][which] = (int16_t)v;
    /* Live reshape amp coeffs while sounding. */
    if (dest == Z_DEST_AMP && v_amp_stage[track] != ST_OFF) {
        if (which == Z_ADSR_A && v_amp_stage[track] == ST_A)
            v_amp_coeff[track] = z_adsr_coeff_for(Z_ADSR_A, v);
        else if (which == Z_ADSR_D && v_amp_stage[track] == ST_D)
            v_amp_coeff[track] = z_adsr_coeff_for(Z_ADSR_D, v);
        else if (which == Z_ADSR_R && v_amp_stage[track] == ST_R)
            v_amp_coeff[track] = z_adsr_coeff_for(Z_ADSR_R, v);
        else if (which == Z_ADSR_S && v_amp_stage[track] == ST_D)
            v_amp_target[track] = (float)v * 0.01f;
    }
}

void z_adsr_snapshot(int16_t out[Z_NTRACK][Z_NDEST][Z_NADSR])
{
    int v, d, w;
    if (!out) return;
    for (v = 0; v < Z_NTRACK; v++)
        for (d = 0; d < Z_NDEST; d++)
            for (w = 0; w < Z_NADSR; w++)
                out[v][d][w] = sp_adsr[v][d][w];
}

void z_adsr_restore(const int16_t in[Z_NTRACK][Z_NDEST][Z_NADSR])
{
    int v, d, w;
    if (!in) return;
    for (v = 0; v < Z_NTRACK; v++)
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

static int z_p(int track, int i, int fallback)
{
    int kind = z_kind(track);
    if (i < 0 || i >= SYNTH_PARAM_COUNT[kind]) return fallback;
    return sp_synth[track][i];
}

static float z_ratio_of(int voice, int idx, float def)
{
    int r = z_p(voice, idx, (int)(def * 32.0f));
    float x = (float)r / 32.0f;
    if (x < 0.05f) x = 0.05f;
    return x;
}

static float z_braids_buf[Z_NTRACK][32];
static int z_braids_pos[Z_NTRACK];
static int z_braids_avail[Z_NTRACK];

static void z_braids_flush(int v)
{
    if (v < 0 || v >= Z_NTRACK) return;
    z_braids_avail[v] = 0;
    z_braids_pos[v] = 0;
}

static float z_braids_tick(int v)
{
    float L[32], R[32];
    float s;
    int i;
    if (z_braids_avail[v] <= 0) {
        for (i = 0; i < 32; i++) L[i] = R[i] = 0.0f;
        gm_braids_render(v, L, R, 32);
        for (i = 0; i < 32; i++) z_braids_buf[v][i] = L[i];
        z_braids_pos[v] = 0;
        z_braids_avail[v] = 32;
    }
    s = z_braids_buf[v][z_braids_pos[v]++];
    z_braids_avail[v]--;
    z_adsr_tick_all(v);
    return s * v_level[v] * v_env[v];
}

void z_trigger_note(int voice, float velocity, int midi_note)
{
    int eng, kind, shape, timbre, color;
    if (voice < 0 || voice >= Z_NTRACK) return;
    if (midi_note < 0) midi_note = 0;
    if (midi_note > 127) midi_note = 127;
    z_track_note_v[voice] = (uint8_t)midi_note;
    eng = (int)z_voice_eng[voice];
    if (eng != Z_ENGINE_BRAIDS_PITCHED && eng != Z_ENGINE_BRAIDS_DRUM) {
        z_trigger(voice, velocity);
        return;
    }
    if (velocity < 0.0f) velocity = 0.0f;
    if (velocity > 1.0f) velocity = 1.0f;
    kind = z_kind(voice);
    if (eng == Z_ENGINE_BRAIDS_PITCHED) {
        shape = kind;
        if (shape < 0) shape = 0;
        if (shape >= GM_BRAIDS_PITCHED_N) shape = shape % GM_BRAIDS_PITCHED_N;
        gm_braids_set_pitched_shape(voice, shape);
    } else {
        shape = kind;
        if (shape < 0) shape = 0;
        if (shape >= GM_BRAIDS_DRUM_N) shape = shape % GM_BRAIDS_DRUM_N;
        gm_braids_set_drum_shape(voice, shape);
    }
    timbre = z_p(voice, 1, 50) * 327; /* Braids TIMBRE slot */
    if (timbre > 32767) timbre = 32767;
    color = z_p(voice, 2, 50) * 327;  /* Braids COLOR slot */
    if (color > 32767) color = 32767;
    gm_braids_set_midi_note(voice, midi_note);
    gm_braids_set_timbre_color(voice, timbre, color);
    gm_braids_strike(voice);
    v_vel[voice] = velocity;
    v_level[voice] = velocity * (float)z_p(voice, 0, 100) * 0.01f;
    z_adsr_start(voice, Z_DEST_AMP);
    z_braids_flush(voice);
}

void z_trigger(int voice, float velocity)
{
    int16_t semi = 0;
    float tone = 1.0f;
    int kind;
    int t;
    int eng;
    if (voice < 0 || voice >= Z_NTRACK) return;
    eng = (int)z_voice_eng[voice];
    if (eng == Z_ENGINE_BRAIDS_PITCHED || eng == Z_ENGINE_BRAIDS_DRUM) {
        z_trigger_note(voice, velocity, (int)z_track_note_v[voice]);
        return;
    }
    kind = z_kind(voice);
    if (velocity < 0.0f) velocity = 0.0f;
    if (velocity > 1.0f) velocity = 1.0f;
    if (kind == Z_CLOSED_HAT) {
        for (t = 0; t < Z_NTRACK; t++)
            if (z_kind(t) == Z_OPEN_HAT) v_choke[t] = 128;
    }
    v_choke[voice] = 0;
    v_phase[voice] = 0.0f;
    v_phase2[voice] = 0.0f;
    v_click_env[voice] = 0.0f;
    v_aux[voice] = 1.0f;
    v_aux2[voice] = 0.0f;
    v_fm_fb[voice] = 0.0f;
    v_hp_coeff[voice] = r_hp[voice] * r_bright > 1.0f ? 1.0f : r_hp[voice] * r_bright;

    /* pitch offset where present */
    if (kind == Z_KICK || kind == Z_TOM1 || kind == Z_TOM2
        || kind == Z_TOM3 || kind == Z_SNARE || kind == Z_EXTRA1)
        semi = (int16_t)z_p(voice, 1, 0); /* PITCH (EDIT slot 1 after filter detach) */
    v_pmul[voice] = semi ? z_exp2f((float)semi / 12.0f) : 1.0f;
    v_vel[voice] = velocity;
    v_level[voice] = velocity * r_gain[voice] * (float)z_p(voice, 0, 100) * 0.01f;
    v_svf_s1[voice] = v_svf_s2[voice] = 0.0f;
    z_filt_apply_ui(voice);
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

    if (z_voice_eng[voice] == (uint8_t)Z_ENGINE_FM) {
        switch (kind) {
        case Z_KICK: {
            int click = z_p(voice, 2, 0); /* CLICK */
            float f1 = 48.0f * r_pitch_mul * v_pmul[voice];
            float f0 = 900.0f * r_pitch_mul * v_pmul[voice];
            z_membrane_setup(voice, f0, f1, 0.05f);
            v_fm_ratio[voice] = z_ratio_of(voice, 6, 0.5f);
            v_fm_idx[voice] = 1.5f + 6.0f * (float)z_p(voice, 7, 50) * 0.01f;
            v_fm_fb[voice] = (float)z_p(voice, 9, 0) * 0.004f;
            v_aux[voice] = (float)z_p(voice, 4, 0) * 0.004f; /* NOISE */
            v_click_gain[voice] = 0.03f + (float)click * 0.008f;
            v_click_env[voice] = 1.0f;
            v_click_coeff[voice] = z_expf(-1.0f / (0.003f * z_sr));
            break;
        }
        case Z_TOM1:
            z_membrane_setup(voice, 200.0f * r_pitch_mul * v_pmul[voice],
                             90.0f * r_pitch_mul * v_pmul[voice], 0.04f);
            v_fm_ratio[voice] = z_ratio_of(voice, 5, 1.0f);
            v_fm_idx[voice] = 1.0f + 4.0f * (float)z_p(voice, 6, 45) * 0.01f;
            break;
        case Z_TOM2:
            z_membrane_setup(voice, 160.0f * r_pitch_mul * v_pmul[voice],
                             72.0f * r_pitch_mul * v_pmul[voice], 0.04f);
            v_fm_ratio[voice] = z_ratio_of(voice, 5, 1.0f);
            v_fm_idx[voice] = 1.0f + 4.0f * (float)z_p(voice, 6, 40) * 0.01f;
            break;
        case Z_TOM3:
            z_membrane_setup(voice, 130.0f * r_pitch_mul * v_pmul[voice],
                             55.0f * r_pitch_mul * v_pmul[voice], 0.045f);
            v_fm_ratio[voice] = z_ratio_of(voice, 5, 0.75f);
            v_fm_idx[voice] = 1.0f + 3.5f * (float)z_p(voice, 6, 35) * 0.01f;
            break;
        case Z_SNARE:
            v_freq[voice] = 210.0f * r_pitch_mul * v_pmul[voice];
            v_fend[voice] = 175.0f * r_pitch_mul * v_pmul[voice];
            v_fm_ratio[voice] = z_ratio_of(voice, 6, 1.41f);
            v_fm_idx[voice] = 2.0f + 4.0f * (float)z_p(voice, 7, 40) * 0.01f
                           + 2.0f * (float)z_p(voice, 2, 100) * 0.01f; /* SNAP */
            v_aux[voice] = 0.25f + 0.70f * (float)z_p(voice, 5, 60) * 0.01f; /* NOISE */
            break;
        case Z_CLOSED_HAT:
            v_freq[voice] = 420.0f;
            v_fend[voice] = 420.0f;
            v_fm_ratio[voice] = z_ratio_of(voice, 4, 1.483f);
            v_fm_idx[voice] = 6.0f + 12.0f * (float)z_p(voice, 5, 50) * 0.01f;
            break;
        case Z_OPEN_HAT:
            v_freq[voice] = 380.0f;
            v_fend[voice] = 380.0f;
            v_fm_ratio[voice] = z_ratio_of(voice, 4, 1.932f);
            v_fm_idx[voice] = 8.0f + 12.0f * (float)z_p(voice, 5, 50) * 0.01f;
            break;
        case Z_CRASH:
            v_freq[voice] = 280.0f;
            v_fend[voice] = 280.0f;
            v_fm_ratio[voice] = z_ratio_of(voice, 4, 2.546f);
            v_fm_idx[voice] = 10.0f + 14.0f * (float)z_p(voice, 5, 55) * 0.01f;
            v_aux[voice] = 1.5f + 1.5f * (float)z_p(voice, 2, 50) * 0.01f; /* METAL */
            break;
        case Z_RIDE:
            v_freq[voice] = 980.0f * v_pmul[voice];
            v_fend[voice] = v_freq[voice];
            v_fm_ratio[voice] = z_ratio_of(voice, 4, 5.94f);
            v_fm_idx[voice] = 6.0f + 14.0f * (float)z_p(voice, 5, 40) * 0.01f
                           + 6.0f * (float)z_p(voice, 1, 50) * 0.01f; /* PING */
            v_aux2[voice] = 0.35f * (float)z_p(voice, 2, 50) * 0.02f; /* STICK */
            break;
        case Z_EXTRA1:
            v_freq[voice] = 900.0f * v_pmul[voice];
            v_fend[voice] = 520.0f * v_pmul[voice];
            v_fm_ratio[voice] = z_ratio_of(voice, 4, 2.2f);
            v_fm_idx[voice] = 2.0f + 6.0f * (float)z_p(voice, 5, 40) * 0.01f;
            v_aux[voice] = 0.35f + 0.55f * (float)z_p(voice, 3, 70) * 0.01f; /* NOISE */
            break;
        default:
            v_fm_ratio[voice] = 1.0f;
            v_fm_idx[voice] = 2.0f;
            break;
        }
        return;
    }

    /* Analogue / Tone.js zoomy path — branch on drum kind, not track index. */
    switch (kind) {
    case Z_KICK: {
        int click = z_p(voice, 2, 0); /* CLICK */
        float f1, f0, pd;
        tone = (float)z_p(voice, 3, 100) * 0.01f; /* TONE */
        if (tone < 0.2f) tone = 0.2f;
        f1 = 48.0f * r_pitch_mul * v_pmul[voice];
        f0 = f1 * z_powf((1400.0f * r_pitch_mul * v_pmul[voice]) / f1, tone);
        pd = 0.045f + 0.025f * (1.0f - tone);
        z_membrane_setup(voice, f0, f1, pd);
        v_aux[voice] = (float)z_p(voice, 4, 0) * 0.01f; /* NOISE */
        /* Always a short beater; CLICK scales it up */
        v_click_gain[voice] = 0.035f + (float)click * 0.01f;
        v_click_env[voice] = 1.0f;
        v_click_coeff[voice] = z_expf(-1.0f / (0.003f * z_sr));
        break;
    }
    case Z_TOM1: case Z_TOM2: case Z_TOM3: {
        float g = (float)z_p(voice, 2, 100) * 0.01f; /* TONE */
        float f1 = r_f1[voice] * r_pitch_mul * v_pmul[voice];
        float f0 = r_f0[voice] * r_pitch_mul * v_pmul[voice];
        if (g < 0.2f) g = 0.2f;
        f0 = f1 * z_powf(f0 / f1, g);
        z_membrane_setup(voice, f0, f1, 0.04f);
        break;
    }
    case Z_SNARE:
        v_aux[voice] = 0.10f + 0.65f * (float)z_p(voice, 5, 60) * 0.01f; /* NOISE */
        break;
    case Z_CLOSED_HAT: case Z_OPEN_HAT: case Z_CRASH: {
        float bm = 0.25f + 1.5f * (float)z_p(voice, 1, 50) * 0.01f; /* BRIGHT */
        float ca = r_hp[voice] * r_bright / bm;
        v_hp_coeff[voice] = ca < 0.05f ? 0.05f : ca > 0.95f ? 0.95f : ca;
        if (kind == Z_CRASH)
            v_aux[voice] = (float)z_p(voice, 2, 50) * 0.02f; /* METAL */
        break;
    }
    case Z_RIDE:
        v_aux[voice] = (float)z_p(voice, 1, 50) * 0.02f; /* PING */
        v_aux2[voice] = 0.35f * (float)z_p(voice, 2, 50) * 0.02f; /* STICK */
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
    int kind = z_kind(v);
    if (v_amp_stage[v] == ST_OFF) return 0.0f;
    switch (kind) {
    case Z_KICK: case Z_TOM1: case Z_TOM2: case Z_TOM3: {
        float freq, body;
        freq = z_membrane_tick_freq(v);
        v_phase[v] += freq / z_sr;
        if (v_phase[v] >= 1.0f) v_phase[v] -= 1.0f;
        body = z_sinf(v_phase[v] * 6.2831853f);
        if (kind == Z_KICK) {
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
            drive = (float)sp_synth[v][5] * 0.01f; /* DRIVE */
        } else {
            float nz = (float)sp_synth[v][3] * 0.01f; /* NOISE */
            if (nz > 0.001f)
                body += z_white() * nz * env * 0.1f;
            drive = (float)sp_synth[v][4] * 0.01f; /* DRIVE */
        }
        s = drive > 0.001f ? z_sat(body, drive) : body;
        break;
    }
    case Z_SNARE: {
        float x = z_white();
        float a = r_hp[v] * r_bright > 1.0f ? 1.0f : r_hp[v] * r_bright;
        float hp, snap, body, bright;
        float sn = (float)sp_synth[v][2] * 0.01f; /* SNAP */
        float bd = (float)sp_synth[v][3] * 0.01f; /* BODY */
        bright = (float)sp_synth[v][4] * 0.01f;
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
        if (kind == Z_CLOSED_HAT)
            s *= 1.15f; /* a bit hotter / shorter character via amp ADSR */
        if (kind == Z_CRASH) {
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
        float w = (float)sp_synth[v][2] * 0.01f; /* WAVE */
        float burst;
        float t = 1.0f - env; /* 0 at start → 1 at end */
        /* 3 noise pulses at t≈0, 0.08, 0.16 in env-space (cheap) */
        burst = env * env;
        if (env > 0.75f) burst += (env - 0.75f) * 4.0f;
        if (env > 0.55f && env < 0.85f) burst += 0.7f;
        if (env > 0.35f && env < 0.65f) burst += 0.5f;
        v_phase[v] += (720.0f + 200.0f * w) * v_pmul[v] / z_sr;
        if (v_phase[v] >= 1.0f) v_phase[v] -= 1.0f;
        s = z_white() * burst * (0.7f + 0.5f * (float)sp_synth[v][3] * 0.01f) /* NOISE */
          + z_sinf(v_phase[v] * 6.2831853f) * (1.0f - w) * 0.35f * env;
        (void)t;
        break;
    }
    default:
        break;
    }
    if (v_filt_env[v] > 0.001f && (kind == Z_CLOSED_HAT || kind == Z_OPEN_HAT
                                   || kind == Z_CRASH || kind == Z_SNARE)) {
        float fe = v_filt_env[v];
        float x = z_white();
        float hp = (0.25f + 0.5f * fe) * (x - v_hp_x1[v]);
        s = s * (0.85f + 0.15f * fe) + hp * 0.2f * fe;
    }
    if (v_pitch_env[v] > 0.001f && (kind == Z_KICK || kind == Z_TOM1 || kind == Z_TOM2
                                    || kind == Z_TOM3 || kind == Z_EXTRA1)) {
        /* pitch dest: momentary sharp — scale frequency this sample only */
        float pe = v_pitch_env[v];
        v_phase[v] += (v_freq[v] * 0.35f * pe) / z_sr;
        if (v_phase[v] >= 1.0f) v_phase[v] -= 1.0f;
    }

    z_adsr_tick_all(v);
    env = v_env[v];
    if (env < 0.001f) {
        v_hp_x1[v] = v_hp_y1[v] = v_lp_y1[v] = 0.0f;
        v_svf_s1[v] = v_svf_s2[v] = 0.0f;
    }
    return s * v_level[v] * env;
}

/* FM engine — aggressive 2-op set, clearly different from Analogue. */
static float z_fm_tick(int v)
{
    float s = 0.0f;
    float env = v_env[v];
    float car_hz, mod, idx, x, hp;
    float color;
    int kind = z_kind(v);
    if (v_amp_stage[v] == ST_OFF) return 0.0f;

    if (kind == Z_KICK || kind == Z_TOM1 || kind == Z_TOM2 || kind == Z_TOM3)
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
            8, 7, 8, 7, 6, 7, 6, 6, 6, 6
        }; /* KICK..RIDE COLOR after filter detach */
        int ci = COLOR_I[kind];
        color = (ci >= 0 && ci < SYNTH_PARAM_COUNT[kind])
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

    switch (kind) {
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
        s = z_sat(s, (float)sp_synth[v][5] * 0.01f); /* DRIVE */
        break;
    }
    case Z_TOM1: case Z_TOM2: case Z_TOM3:
        s = z_sat(s + 0.15f * env * z_sinf(v_phase[v] * 12.566f),
                  (float)sp_synth[v][4] * 0.01f);
        break;
    case Z_SNARE: {
        float sn = (float)sp_synth[v][2] * 0.01f;
        float bd = (float)sp_synth[v][3] * 0.01f;
        x = z_white();
        hp = 0.58f * (v_hp_y1[v] + x - v_hp_x1[v]);
        v_hp_x1[v] = x; v_hp_y1[v] = hp;
        s = s * (0.4f + 0.45f * bd)
          + hp * v_aux[v] * (0.85f + 0.7f * sn)
          + z_white() * sn * env * env * env * 1.4f;
        s = z_sat(s, (float)sp_synth[v][4] * 0.008f); /* BRIGHT as mild sat */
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
    if (v_filt_env[v] > 0.001f && (kind == Z_CLOSED_HAT || kind == Z_OPEN_HAT
                                   || kind == Z_CRASH || kind == Z_SNARE || kind == Z_RIDE)) {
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
        v_svf_s1[v] = v_svf_s2[v] = 0.0f;
    }
    return s * v_level[v] * env;
}

static float z_synth_tick(int v)
{
    int eng = (int)z_voice_eng[v];
    if (eng == Z_ENGINE_BRAIDS_PITCHED || eng == Z_ENGINE_BRAIDS_DRUM)
        return z_braids_tick(v);
    if (eng == Z_ENGINE_FM)
        return z_fm_tick(v);
    return z_ana_tick(v);
}

static float z_voice_tick(int v)
{
    float s = z_synth_tick(v);
    /* Track filter (stmlib Svf) — engine-agnostic, after voice DSP. */
    z_filt_apply_ui(v);
    s = z_svf_process(v, s);
    if (v_choke[v]) {
        float g = (float)v_choke[v] / 128.0f;
        v_choke[v]--;
        s *= g;
        if (!v_choke[v]) { v_env[v] = 0.0f; v_amp_stage[v] = ST_OFF; }
    }
    return s;
}

static z_hit_hook_fn z_hit_pre;
static z_hit_hook_fn z_hit_post;
static z_hit_hook_fn z_lock_only;

void z_set_hit_hooks(z_hit_hook_fn pre, z_hit_hook_fn post)
{
    z_hit_pre = pre;
    z_hit_post = post;
}

void z_set_lock_only_hook(z_hit_hook_fn lock_only)
{
    z_lock_only = lock_only;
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
            for (v = 0; v < Z_NTRACK; v++) {
                uint8_t n = z_lanes[v].n ? z_lanes[v].n : 16;
                int s;
                if (n < 1) n = 1;
                if (n > Z_MAX_STEPS) n = Z_MAX_STEPS;
                s = z_lane_pos[v] % (int)n;
                z_lane_disp[v] = s;
                if (z_lanes[v].seq_on) {
                    if (z_pat[v] & (1u << s)) {
                        if (z_hit_pre) z_hit_pre(v, s);
                        {
                            int eng = (int)z_voice_eng[v];
                            if (eng == Z_ENGINE_BRAIDS_PITCHED || eng == Z_ENGINE_BRAIDS_DRUM)
                                z_trigger_note(v, 0.9f, (int)z_track_note_v[v]);
                            else
                                z_trigger(v, 0.9f);
                        }
                        if (z_hit_post) z_hit_post(v, s);
                    } else if (z_lock_only) {
                        z_lock_only(v, s);
                    }
                }
                z_lane_pos[v] = (s + 1) % (int)n;
            }
            z_step_v = z_lane_disp[0];
            z_tick_v++;
        }
    }
    for (v = 0; v < Z_NTRACK; v++)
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
    for (i = 0; i < Z_NTRACK; i++) {
        v_env[i] = 0.0f; v_filt_env[i] = 0.0f; v_pitch_env[i] = 0.0f;
        v_amp_stage[i] = v_filt_stage[i] = v_pitch_stage[i] = ST_OFF;
        v_choke[i] = 0;
        v_hp_x1[i] = v_hp_y1[i] = v_lp_y1[i] = 0.0f;
    }
}

int z_voice_active(int track)
{
    if (track < 0 || track >= Z_NTRACK) return 0;
    return v_env[track] > 0.0f;
}
float z_voice_env(int track)
{
    if (track < 0 || track >= Z_NTRACK) return 0.0f;
    return v_env[track];
}
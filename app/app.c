/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Gary Burton */
/* Gmachine: Euclidean drum + Braids synth on fm1-base.
 * PLAY run/stop · SELECT BPM (or EDIT/ENV page) · SEQ Euclidean geometry
 * PRESET = ANA / FM / Braids pitched / Braids drums
 * ENV = ADSR shape (K1-4=A/D/S/R, SELECT=amp/filter/pitch)
 * LFO = sticky LFO stubs · SEL = FILTER (CUTOFF/RES/MODE) · EDIT = tone/FM / Braids
 * Black keys 1..8 = track select · ALGO = kind/shape on current track
 * P-locks: hold white step + EDIT/ENV/LFO/FILT K1–K4; hold+GLO clears
 * TRIG long-press ON: K1 = step pitch (MIDI) for Braids */
#define GM_BRAIDS 1
#include "fastmath.h"
#include "gm_core.c"
#include "euclid.c"
#include "touch.h"

#define SET_MAGIC 0x474D3046u /* GM0F — per-track FILTER page (stmlib Svf) */
enum {
    ENGINE_ANA = 0,
    ENGINE_FM = 1,
    ENGINE_BRAIDS_P = 2,
    ENGINE_BRAIDS_D = 3,
    PRESET_N = 4
};
#define Z_MAX_TRACKS 8
#define PLOCK_SLOTS 3  /* fits under PLAT_STORE_MAX (~3840); sizeof ~3580+notes */
enum {
    PL_NONE = 0,
    PL_PARAM = 1,   /* id = synth param index */
    PL_ADSR = 2,    /* id = dest * Z_NADSR + which */
    PL_LFO_R = 3,
    PL_LFO_D = 4,
    PL_FILT = 5     /* id = Z_FILT_CUT/RES/MODE */
};
typedef struct {
    uint8_t kind;
    uint8_t id;
    int16_t val;
} plock_t;
typedef struct {
    uint32_t magic;
    int16_t bpm;
    int8_t swing;
    int8_t voice;           /* mirror: track_voice[cur_track] */
    uint8_t mode;           /* LIVE or SEQ */
    uint8_t engine;         /* mirror: track_engine[cur_track] */
    uint8_t n_tracks;       /* 1..Z_MAX_TRACKS */
    uint8_t cur_track;      /* 0..n_tracks-1 */
    int8_t track_voice[Z_MAX_TRACKS];
    uint8_t track_engine[Z_MAX_TRACKS];
    uint32_t pat[Z_MAX_TRACKS];
    uint8_t k[Z_MAX_TRACKS], n[Z_MAX_TRACKS], rot[Z_MAX_TRACKS], euc[Z_MAX_TRACKS];
    int16_t params[Z_MAX_TRACKS][Z_PARAM_MAX];
    int16_t lfo_rate[Z_MAX_TRACKS];   /* 1..100 — stub until LFO DSP */
    int16_t lfo_depth[Z_MAX_TRACKS];  /* 0..100 */
    int16_t adsr[Z_MAX_TRACKS][Z_NDEST][Z_NADSR];
    plock_t plock[Z_MAX_TRACKS][Z_MAX_STEPS][PLOCK_SLOTS];
    int8_t step_note[Z_MAX_TRACKS][Z_MAX_STEPS]; /* MIDI 0..127; Braids TRIG pitch */
    uint8_t filt_cut[Z_MAX_TRACKS];
    uint8_t filt_res[Z_MAX_TRACKS];
    uint8_t filt_mode[Z_MAX_TRACKS];
} settings_t;

static settings_t set;
static uint8_t set_dirty;

enum { MODE_LIVE = 0, MODE_SEQ = 1 };
enum { PANEL_MAIN = 0, PANEL_EDIT = 1, PANEL_ENV = 2, PANEL_LFO = 3, PANEL_TRIG = 4, PANEL_FILT = 5 };

/* Lighter cyan for labels/chrome — still past the RGB565 near-white trap of #B8E8F8. */
#define UI_INK   RGB(165, 243, 252)  /* #A5F3FC */
#define UI_PLAY  RGB(186, 250, 255)  /* brighter playhead */
#define UI_PINK  RGB(250, 178, 235)  /* #FAB2EB accent */
#define UI_MUTED RGB(100, 120, 130)
#define UI_BG    RGB(10, 10, 10)
#define UI_CARD  RGB(18, 28, 34)

static struct {
    uint32_t keys, btn;
    uint8_t vel[NKEYS];
    int32_t last_key;
    uint8_t redraw;
    uint8_t step_page;      /* 0 = steps 0–15, 1 = 16–31 (manual when stopped) */
    uint8_t panel;          /* PANEL_* sticky overlay */
    uint8_t param_page;     /* EDIT pages of 4; SELECT encoder */
    uint8_t env_dest;       /* Z_DEST_* on ENV page; SELECT encoder */
    uint8_t spoke_phase;    /* 0 retracted, 1 growing, 2 extended, 3 retracting */
    uint32_t spoke_t0;      /* plat_ms at phase start */
    int8_t trig_step;       /* step index while PANEL_TRIG; -1 none */
    int8_t hold_key;        /* white-key long-press candidate; -1 none */
    uint8_t hold_fired;     /* 0=none 1=TRIG opened 2=p-lock used (skip TRIG) */
    uint32_t hold_t0;
    char msg[2][24];
    uint32_t msg_until;
} ui;

#define TRIG_HOLD_MS 450u
#define HOLD_TRIG  1u
#define HOLD_PLOCK 2u

/* P-lock apply scratch (audio thread / render path). */
static int16_t pl_snap_params[Z_PARAM_MAX];
static int16_t pl_snap_adsr[Z_NDEST][Z_NADSR];
static int16_t pl_snap_lfo_r, pl_snap_lfo_d;
static int16_t pl_snap_filt_cut, pl_snap_filt_res;
static uint8_t pl_snap_filt_mode;
static uint8_t pl_snap_mask; /* bit0=params bit1=adsr bit2=lfo bit3=filt */

static int step_page_now(void);

#define SPOKE_ANIM_MS 450u
#define POLY_ANIM_MS  300u
#define POLY_MAX      32
/* Full-screen Euclidean geometry (240×240). Dot radius ≤5 → keep R≤114. */
#define EU_CX 120
#define EU_CY 120
#define EU_R  110

/* Hit-polygon morph: angles on the ring for from→to (k/n/rot changes). */
static float poly_from_a[POLY_MAX], poly_to_a[POLY_MAX];
static uint8_t poly_from_n, poly_to_n;
static uint8_t poly_anim;          /* 1 while morphing */
static uint32_t poly_t0;
static uint8_t poly_have;          /* 0 until first geometry drawn */
static uint8_t poly_last_n;
static uint8_t poly_last_rot;
static uint32_t poly_last_mask;
static uint8_t poly_last_track;

static float poly_smoothstep(float t)
{
    if (t <= 0.0f) return 0.0f;
    if (t >= 1.0f) return 1.0f;
    return t * t * (3.0f - 2.0f * t);
}

static float poly_lerp_ang(float a, float b, float t)
{
    float d = b - a;
    while (d > 3.1415927f) d -= 6.2831853f;
    while (d < -3.1415927f) d += 6.2831853f;
    return a + d * t;
}

static int poly_collect(int n, uint32_t mask, float *out_a)
{
    int i, c = 0;
    if (n < 1) return 0;
    for (i = 0; i < n && c < POLY_MAX; i++) {
        if (mask & (1u << i)) {
            out_a[c] = ((float)i / (float)n) * 6.2831853f - 1.5707963f;
            c++;
        }
    }
    return c;
}

/* Capture currently displayed angles (mid-morph or settled to[]). */
static void poly_capture_current(float *dst, uint8_t *dn)
{
    float t;
    int i, m, fi, ti;
    uint32_t dt;
    if (!poly_anim) {
        for (i = 0; i < (int)poly_to_n && i < POLY_MAX; i++)
            dst[i] = poly_to_a[i];
        *dn = poly_to_n;
        return;
    }
    dt = plat_ms() - poly_t0;
    t = poly_smoothstep((float)dt / (float)POLY_ANIM_MS);
    m = (int)poly_from_n > (int)poly_to_n ? (int)poly_from_n : (int)poly_to_n;
    if (m < 1) { *dn = 0; return; }
    if (m > POLY_MAX) m = POLY_MAX;
    for (i = 0; i < m; i++) {
        fi = poly_from_n ? (i * (int)poly_from_n) / m : 0;
        ti = poly_to_n ? (i * (int)poly_to_n) / m : 0;
        if (poly_from_n == 0)
            dst[i] = poly_to_a[ti];
        else if (poly_to_n == 0)
            dst[i] = poly_from_a[fi];
        else
            dst[i] = poly_lerp_ang(poly_from_a[fi], poly_to_a[ti], t);
    }
    *dn = (uint8_t)m;
}

static void poly_begin_morph(int n, uint32_t mask, int rot, int track)
{
    float nxt[POLY_MAX];
    int cn;
    uint8_t capt_n = 0;
    float capt[POLY_MAX];
    int i;
    rot %= (n > 0 ? n : 1);
    if (rot < 0) rot += n;
    cn = poly_collect(n, mask, nxt);
    if (poly_have
        && poly_last_track == (uint8_t)track
        && poly_last_n == (uint8_t)n
        && poly_last_rot == (uint8_t)rot
        && poly_last_mask == mask)
        return; /* unchanged */
    if (poly_have && poly_last_track == (uint8_t)track) {
        poly_capture_current(capt, &capt_n);
        poly_from_n = capt_n;
        for (i = 0; i < (int)capt_n; i++)
            poly_from_a[i] = capt[i];
        poly_to_n = (uint8_t)cn;
        for (i = 0; i < cn; i++)
            poly_to_a[i] = nxt[i];
        poly_anim = 1;
        poly_t0 = plat_ms();
    } else {
        /* first draw or track switch: snap */
        poly_from_n = poly_to_n = (uint8_t)cn;
        for (i = 0; i < cn; i++)
            poly_from_a[i] = poly_to_a[i] = nxt[i];
        poly_anim = 0;
        poly_have = 1;
    }
    poly_last_n = (uint8_t)n;
    poly_last_rot = (uint8_t)rot;
    poly_last_mask = mask;
    poly_last_track = (uint8_t)track;
}

static float poly_progress(void)
{
    uint32_t dt;
    if (!poly_anim) return 1.0f;
    dt = plat_ms() - poly_t0;
    if (dt >= POLY_ANIM_MS) {
        poly_anim = 0;
        poly_from_n = poly_to_n;
        {
            int i;
            for (i = 0; i < (int)poly_to_n; i++)
                poly_from_a[i] = poly_to_a[i];
        }
        return 1.0f;
    }
    return poly_smoothstep((float)dt / (float)POLY_ANIM_MS);
}

static int poly_animating(void)
{
    return poly_anim != 0;
}

static void draw_poly_morphed(uint16_t col)
{
    float t = poly_progress();
    int i, m, fi, ti;
    int32_t x0, y0, x1, y1, xf, yf;
    float a, r;
    if (poly_from_n == 0 && poly_to_n == 0) return;
    m = (int)poly_from_n > (int)poly_to_n ? (int)poly_from_n : (int)poly_to_n;
    if (m < 1) return;
    if (m > POLY_MAX) m = POLY_MAX;
    /* radius eases when appearing/disappearing */
    if (poly_from_n == 0)
        r = (float)EU_R * t;
    else if (poly_to_n == 0)
        r = (float)EU_R * (1.0f - t);
    else
        r = (float)EU_R;
    for (i = 0; i < m; i++) {
        fi = poly_from_n ? (i * (int)poly_from_n) / m : 0;
        ti = poly_to_n ? (i * (int)poly_to_n) / m : 0;
        if (poly_from_n == 0)
            a = poly_to_a[ti];
        else if (poly_to_n == 0)
            a = poly_from_a[fi];
        else
            a = poly_lerp_ang(poly_from_a[fi], poly_to_a[ti], t);
        x1 = (int32_t)((float)EU_CX + r * fm_cosf(a) + 0.5f);
        y1 = (int32_t)((float)EU_CY + r * fm_sinf(a) + 0.5f);
        if (i == 0) {
            xf = x1; yf = y1;
        } else {
            cv_line(x0, y0, x1, y1, col);
        }
        x0 = x1; y0 = y1;
    }
    if (m >= 2)
        cv_line(x0, y0, xf, yf, col);
}

/* 0 = hidden at centre … 1 = fully attached to home step. */
static float spoke_progress(void)
{
    uint32_t dt;
    float t;
    if (ui.spoke_phase == 0) return 0.0f;
    if (ui.spoke_phase == 2) return 1.0f;
    dt = plat_ms() - ui.spoke_t0;
    if (dt >= SPOKE_ANIM_MS) {
        if (ui.spoke_phase == 1) {
            ui.spoke_phase = 2;
            return 1.0f;
        }
        ui.spoke_phase = 0;
        return 0.0f;
    }
    t = (float)dt / (float)SPOKE_ANIM_MS;
    t = t * t * (3.0f - 2.0f * t); /* smoothstep */
    return (ui.spoke_phase == 1) ? t : (1.0f - t);
}

static int spoke_animating(void)
{
    return ui.spoke_phase == 1 || ui.spoke_phase == 3;
}

static void spoke_on_play(int playing)
{
    float p = spoke_progress();
    /* Continuity: if mid-anim, start from current length. */
    if (playing) {
        ui.spoke_phase = 1;
        if (p > 0.001f && p < 0.999f)
            ui.spoke_t0 = plat_ms() - (uint32_t)(p * (float)SPOKE_ANIM_MS);
        else
            ui.spoke_t0 = plat_ms();
    } else {
        ui.spoke_phase = 3;
        if (p > 0.001f && p < 0.999f)
            ui.spoke_t0 = plat_ms() - (uint32_t)((1.0f - p) * (float)SPOKE_ANIM_MS);
        else
            ui.spoke_t0 = plat_ms();
    }
    ui.redraw = 1;
}

static float gain_now;
static volatile uint16_t pend_mask;
static volatile uint8_t pend_vel[Z_MAX_TRACKS];

static void mark_dirty(void);
static void settings_capture(void);
/* app_say / int_text provided below; declare for track helpers */
void app_say(const char *a, const char *b);
static void int_text(int32_t v, char *b);

static void queue_pend(int track, float vel)
{
    int v = (int)(vel * 127.0f + 0.5f);
    if (track < 0 || track >= Z_MAX_TRACKS) return;
    if (v < 1) v = 1;
    if (v > 127) v = 127;
    pend_vel[track] = (uint8_t)v;
    pend_mask |= (uint16_t)(1u << track);
}

/* Track-1 voice: black keys left→right follow Z_DISPLAY_ORDER (10 voices). */
static int cur_track(void)
{
    int t = (int)set.cur_track;
    if (set.n_tracks < 1) set.n_tracks = 1;
    if (set.n_tracks > Z_MAX_TRACKS) set.n_tracks = Z_MAX_TRACKS;
    if (t < 0) t = 0;
    if (t >= (int)set.n_tracks) t = (int)set.n_tracks - 1;
    set.cur_track = (uint8_t)t;
    return t;
}

/* Core ops use track index; drum *kind* is set.track_voice[track]. */
static int cur_voice(void)
{
    return cur_track();
}

static int black_index(int key)
{
    static const uint8_t BK[11] = PLAT_BLACK_KEYS;
    int i;
    for (i = 0; i < 11; i++)
        if ((int)BK[i] == key) return i;
    return -1;
}

/* White-key bank index 0..15, or -1. */
static int white_index(int key)
{
    static const uint8_t WK[16] = PLAT_WHITE_KEYS;
    int i;
    for (i = 0; i < 16; i++)
        if ((int)WK[i] == key) return i;
    return -1;
}

/* Map a white key to the current page's step, or -1 if out of lane length. */
static int white_to_step(int key)
{
    int wi = white_index(key);
    int v, n, s;
    if (wi < 0) return -1;
    v = cur_voice();
    n = set.n[v] ? set.n[v] : 16;
    s = step_page_now() * 16 + wi;
    if (s < 0 || s >= n) return -1;
    return s;
}

static int plock_hold_step(void)
{
    int s;
    if (ui.hold_key < 0 || set.mode != MODE_SEQ) return -1;
    s = white_to_step((int)ui.hold_key);
    if (s < 0) return -1;
    return s; /* ON or OFF — Elektron-style lock on empty steps too */
}

static int plock_count_step(int tr, int step)
{
    int i, c = 0;
    if (tr < 0 || tr >= Z_MAX_TRACKS || step < 0 || step >= Z_MAX_STEPS) return 0;
    for (i = 0; i < PLOCK_SLOTS; i++)
        if (set.plock[tr][step][i].kind != PL_NONE) c++;
    return c;
}

static int plock_count_track(int tr)
{
    int s, c = 0;
    for (s = 0; s < Z_MAX_STEPS; s++)
        c += plock_count_step(tr, s);
    return c;
}

static void plock_clear_step(int tr, int step)
{
    int i;
    if (tr < 0 || tr >= Z_MAX_TRACKS || step < 0 || step >= Z_MAX_STEPS) return;
    for (i = 0; i < PLOCK_SLOTS; i++) {
        set.plock[tr][step][i].kind = PL_NONE;
        set.plock[tr][step][i].id = 0;
        set.plock[tr][step][i].val = 0;
    }
    mark_dirty();
}

static void plock_upsert(int tr, int step, uint8_t kind, uint8_t id, int16_t val)
{
    plock_t *slots;
    int i, empty = -1;
    if (tr < 0 || tr >= Z_MAX_TRACKS || step < 0 || step >= Z_MAX_STEPS) return;
    if (kind == PL_NONE) return;
    slots = set.plock[tr][step];
    for (i = 0; i < PLOCK_SLOTS; i++) {
        if (slots[i].kind == kind && slots[i].id == id) {
            slots[i].val = val;
            mark_dirty();
            return;
        }
        if (slots[i].kind == PL_NONE && empty < 0) empty = i;
    }
    if (empty < 0) empty = 0;
    slots[empty].kind = kind;
    slots[empty].id = id;
    slots[empty].val = val;
    mark_dirty();
}

static void plock_preview_restore(int tr)
{
    int i, d, w;
    if (tr < 0 || tr >= Z_MAX_TRACKS) return;
    for (i = 0; i < z_param_count(tr); i++)
        z_param_set(tr, i, set.params[tr][i]);
    for (d = 0; d < Z_NDEST; d++)
        for (w = 0; w < Z_NADSR; w++)
            z_adsr_set(tr, d, w, set.adsr[tr][d][w]);
}

static void plock_pre_hit(int track, int step)
{
    plock_t *slots;
    int i, d, w, need_p = 0, need_a = 0, need_l = 0, need_f = 0;
    pl_snap_mask = 0;
    if (track < 0 || track >= Z_MAX_TRACKS || step < 0 || step >= Z_MAX_STEPS) return;
    /* Per-step pitch for Braids (and base note mirror for other engines). */
    {
        int n = (int)set.step_note[track][step];
        if (n < 0 || n > 127) n = 48;
        z_track_set_note(track, n);
    }
    slots = set.plock[track][step];
    for (i = 0; i < PLOCK_SLOTS; i++) {
        if (slots[i].kind == PL_PARAM) need_p = 1;
        else if (slots[i].kind == PL_ADSR) need_a = 1;
        else if (slots[i].kind == PL_LFO_R || slots[i].kind == PL_LFO_D) need_l = 1;
        else if (slots[i].kind == PL_FILT) need_f = 1;
    }
    if (!need_p && !need_a && !need_l && !need_f) return;
    if (need_p) {
        for (i = 0; i < Z_PARAM_MAX; i++)
            pl_snap_params[i] = (int16_t)z_param_get(track, i);
        pl_snap_mask |= 1u;
    }
    if (need_a) {
        for (d = 0; d < Z_NDEST; d++)
            for (w = 0; w < Z_NADSR; w++)
                pl_snap_adsr[d][w] = (int16_t)z_adsr_get(track, d, w);
        pl_snap_mask |= 2u;
    }
    if (need_l) {
        pl_snap_lfo_r = set.lfo_rate[track];
        pl_snap_lfo_d = set.lfo_depth[track];
        pl_snap_mask |= 4u;
    }
    if (need_f) {
        pl_snap_filt_cut = (int16_t)z_filt_get(track, Z_FILT_CUT);
        pl_snap_filt_res = (int16_t)z_filt_get(track, Z_FILT_RES);
        pl_snap_filt_mode = (uint8_t)z_filt_get(track, Z_FILT_MODE);
        pl_snap_mask |= 8u;
    }
    for (i = 0; i < PLOCK_SLOTS; i++) {
        uint8_t knd = slots[i].kind;
        uint8_t id = slots[i].id;
        int16_t val = slots[i].val;
        if (knd == PL_PARAM && id < (uint8_t)z_param_count(track))
            z_param_set(track, (int)id, val);
        else if (knd == PL_ADSR) {
            int dest = (int)id / Z_NADSR, which = (int)id % Z_NADSR;
            if (dest >= 0 && dest < Z_NDEST)
                z_adsr_set(track, dest, which, val);
        } else if (knd == PL_LFO_R)
            set.lfo_rate[track] = val;
        else if (knd == PL_LFO_D)
            set.lfo_depth[track] = val;
        else if (knd == PL_FILT)
            z_filt_set(track, (int)id, val);
    }
}

static void plock_post_hit(int track, int step)
{
    int i, d, w;
    (void)step;
    if (track < 0 || track >= Z_MAX_TRACKS || !pl_snap_mask) return;
    if (pl_snap_mask & 1u) {
        for (i = 0; i < z_param_count(track); i++)
            z_param_set(track, i, pl_snap_params[i]);
    }
    if (pl_snap_mask & 2u) {
        for (d = 0; d < Z_NDEST; d++)
            for (w = 0; w < Z_NADSR; w++)
                z_adsr_set(track, d, w, pl_snap_adsr[d][w]);
    }
    if (pl_snap_mask & 4u) {
        set.lfo_rate[track] = pl_snap_lfo_r;
        set.lfo_depth[track] = pl_snap_lfo_d;
    }
    if (pl_snap_mask & 8u) {
        z_filt_set(track, Z_FILT_CUT, pl_snap_filt_cut);
        z_filt_set(track, Z_FILT_RES, pl_snap_filt_res);
        z_filt_set(track, Z_FILT_MODE, pl_snap_filt_mode);
    }
    pl_snap_mask = 0;
}

/* Trigless lock: OFF step with locks — bake into track base (Elektron lock trig). */
static void plock_lock_only(int track, int step)
{
    plock_t *slots;
    int i;
    if (track < 0 || track >= Z_MAX_TRACKS || step < 0 || step >= Z_MAX_STEPS) return;
    if (!plock_count_step(track, step)) return;
    slots = set.plock[track][step];
    for (i = 0; i < PLOCK_SLOTS; i++) {
        uint8_t knd = slots[i].kind;
        uint8_t id = slots[i].id;
        int16_t val = slots[i].val;
        if (knd == PL_PARAM && id < (uint8_t)z_param_count(track)) {
            z_param_set(track, (int)id, val);
            set.params[track][id] = val;
        } else if (knd == PL_ADSR) {
            int dest = (int)id / Z_NADSR, which = (int)id % Z_NADSR;
            if (dest >= 0 && dest < Z_NDEST) {
                z_adsr_set(track, dest, which, val);
                set.adsr[track][dest][which] = val;
            }
        } else if (knd == PL_LFO_R) {
            set.lfo_rate[track] = val;
        } else if (knd == PL_LFO_D) {
            set.lfo_depth[track] = val;
        } else if (knd == PL_FILT) {
            z_filt_set(track, (int)id, val);
            if (id == Z_FILT_CUT) set.filt_cut[track] = (uint8_t)val;
            else if (id == Z_FILT_RES) set.filt_res[track] = (uint8_t)val;
            else set.filt_mode[track] = (uint8_t)val;
        }
    }
}

static const char *voice_say_eng(int eng, int v)
{
    static const char *shortn[Z_NVOICE] = {
        "KICK", "TOM L", "SNARE", "TOM M", "CH",
        "TOM H", "OH", "CRASH", "CLAP", "RIDE"
    };
    if (eng == ENGINE_BRAIDS_P)
        return gm_braids_pitched_name(v);
    if (eng == ENGINE_BRAIDS_D)
        return gm_braids_drum_name(v);
    if (v < 0 || v >= Z_NVOICE) return "?";
    return shortn[v];
}

static const char *voice_say(int v)
{
    return voice_say_eng((int)set.engine, v);
}

static const char *eng_short(int eng)
{
    if (eng == ENGINE_FM) return "FM";
    if (eng == ENGINE_BRAIDS_P) return "BR";
    if (eng == ENGINE_BRAIDS_D) return "BD";
    return "ANA";
}

static int map_engine(int p)
{
    if (p == ENGINE_FM) return Z_ENGINE_FM;
    if (p == ENGINE_BRAIDS_P) return Z_ENGINE_BRAIDS_PITCHED;
    if (p == ENGINE_BRAIDS_D) return Z_ENGINE_BRAIDS_DRUM;
    return Z_ENGINE_ANA;
}

static const char *preset_say(int p)
{
    if (p == ENGINE_FM) return "DRUMS FM";
    if (p == ENGINE_BRAIDS_P) return "BRAIDS";
    if (p == ENGINE_BRAIDS_D) return "BR DRUMS";
    return "DRUMS ANA";
}

static void apply_preset(int p)
{
    int n = PRESET_N;
    int t;
    if (n < 1) n = 1;
    p = ((p % n) + n) % n;
    t = cur_track();
    set.track_engine[t] = (uint8_t)p;
    set.engine = (uint8_t)p;
    z_set_engine(map_engine(p));
    z_voice_set_engine(t, map_engine(p));
    /* Reset kind into legal range for the preset. */
    if (p == ENGINE_BRAIDS_P) {
        if (set.track_voice[t] < 0 || set.track_voice[t] >= GM_BRAIDS_PITCHED_N)
            set.track_voice[t] = 0;
        set.voice = set.track_voice[t];
        z_track_set_kind(t, set.voice);
    } else if (p == ENGINE_BRAIDS_D) {
        if (set.track_voice[t] < 0 || set.track_voice[t] >= GM_BRAIDS_DRUM_N)
            set.track_voice[t] = 0;
        set.voice = set.track_voice[t];
        z_track_set_kind(t, set.voice);
    }
    mark_dirty();
    app_say(preset_say(p), "");
}

static void set_panel(uint8_t p)
{
    ui.panel = p;
    ui.param_page = 0;
    ui.redraw = 1;
}

static void sync_cur_from_track(void)
{
    int t = cur_track();
    int kind = set.track_voice[t];
    int eng = set.track_engine[t];
    int kmax = Z_NVOICE;
    if (eng >= PRESET_N) eng = ENGINE_ANA;
    if (eng == ENGINE_BRAIDS_P) kmax = GM_BRAIDS_PITCHED_N;
    else if (eng == ENGINE_BRAIDS_D) kmax = GM_BRAIDS_DRUM_N;
    if (kind < 0 || kind >= kmax) kind = 0;
    set.track_voice[t] = (int8_t)kind;
    set.voice = (int8_t)kind;
    set.track_engine[t] = (uint8_t)eng;
    set.engine = (uint8_t)eng;
    z_set_engine(map_engine(eng));
    z_voice_set_engine(t, map_engine(eng));
    if (z_track_kind(t) != kind)
        z_track_set_kind(t, kind);
}

static void arm_tracks(void)
{
    int t;
    z_lane_t L;
    sync_cur_from_track();
    for (t = 0; t < Z_MAX_TRACKS; t++) {
        z_lane_get(t, &L);
        L.seq_on = (t < (int)set.n_tracks) ? 1 : 0;
        z_lane_set(t, &L);
        if (t < (int)set.n_tracks) {
            int kind = set.track_voice[t];
            int eng = set.track_engine[t];
            if (kind < 0 || kind >= Z_NVOICE) kind = Z_KICK;
            if (eng >= PRESET_N) eng = ENGINE_ANA;
            if (eng == ENGINE_BRAIDS_P && kind >= GM_BRAIDS_PITCHED_N) kind = 0;
            if (eng == ENGINE_BRAIDS_D && kind >= GM_BRAIDS_DRUM_N) kind = 0;
            if (z_track_kind(t) != kind)
                z_track_set_kind(t, kind);
            z_voice_set_engine(t, map_engine(eng));
        }
    }
}

static void select_track(int t)
{
    char a[8];
    if (set.n_tracks < 1) set.n_tracks = 1;
    if (t < 0) t = (int)set.n_tracks - 1;
    if (t >= (int)set.n_tracks) t = 0;
    set.cur_track = (uint8_t)t;
    arm_tracks();
    settings_capture();
    mark_dirty();
    ui.param_page = 0;
    ui.redraw = 1;
    int_text((int32_t)set.cur_track + 1, a);
    app_say("TRACK", a);
}

/* Grow lane count so black-key track N is valid (silent adds). */
static void ensure_tracks(int n)
{
    while ((int)set.n_tracks < n && (int)set.n_tracks < Z_MAX_TRACKS) {
        int t = (int)set.n_tracks;
        int kind = (int)Z_DISPLAY_ORDER[t % Z_NVOICE];
        set.track_voice[t] = (int8_t)kind;
        set.track_engine[t] = ENGINE_ANA;
        set.k[t] = 0;
        set.n[t] = 16;
        set.rot[t] = 0;
        set.euc[t] = 1;
        set.pat[t] = 0;
        z_track_set_kind(t, kind);
        z_track_reset_sound(t);
        z_voice_set_engine(t, Z_ENGINE_ANA);
        z_lane_set_euclid(t, 0, 16, 0);
        {
            z_lane_t L;
            z_lane_get(t, &L);
            L.seq_on = 1;
            z_lane_set(t, &L);
        }
        set.n_tracks++;
    }
}

/* Black key L→R: select track 0..7 (expands n_tracks if needed). */
static void select_track_key(int bi)
{
    if (bi < 0 || bi >= Z_MAX_TRACKS) return;
    ensure_tracks(bi + 1);
    select_track(bi);
}

/* Set this track's drum/Braids kind. Patterns stay on the track. */
static void select_voice(int kind)
{
    int t = cur_track();
    int eng = (int)set.track_engine[t];
    int kmax = Z_NVOICE;
    if (eng == ENGINE_BRAIDS_P) kmax = GM_BRAIDS_PITCHED_N;
    else if (eng == ENGINE_BRAIDS_D) kmax = GM_BRAIDS_DRUM_N;
    if (kind < 0 || kind >= kmax) return;
    set.track_voice[t] = (int8_t)kind;
    set.voice = (int8_t)kind;
    z_track_set_kind(t, kind);
    if (eng == ENGINE_ANA || eng == ENGINE_FM)
        z_track_reset_sound(t);
    z_voice_set_engine(t, map_engine(eng));
    arm_tracks();
    settings_capture();
    mark_dirty();
    ui.param_page = 0;
    app_say(preset_say(eng), voice_say(kind));
}

/* ALGO: step kind/shape on the current track. */
static void nudge_voice(int delta)
{
    int di = 0, i, kind = (int)set.voice;
    int eng = (int)set.engine;
    int kmax = Z_NVOICE;
    if (delta == 0) return;
    if (eng == ENGINE_BRAIDS_P) kmax = GM_BRAIDS_PITCHED_N;
    else if (eng == ENGINE_BRAIDS_D) kmax = GM_BRAIDS_DRUM_N;
    if (eng == ENGINE_BRAIDS_P || eng == ENGINE_BRAIDS_D) {
        di = kind + delta;
        while (di < 0) di += kmax;
        di %= kmax;
        select_voice(di);
        return;
    }
    for (i = 0; i < Z_NVOICE; i++) {
        if ((int)Z_DISPLAY_ORDER[i] == kind) {
            di = i;
            break;
        }
    }
    di += delta;
    while (di < 0) di += Z_NVOICE;
    di %= Z_NVOICE;
    select_voice((int)Z_DISPLAY_ORDER[di]);
}

static void tracks_add(void)
{
    int t;
    char buf[8];
    int kind;
    if (set.n_tracks >= Z_MAX_TRACKS) {
        app_say("TRACKS", "MAX");
        return;
    }
    t = (int)set.n_tracks;
    kind = (int)Z_DISPLAY_ORDER[t % Z_NVOICE];
    set.track_voice[t] = (int8_t)kind;
    set.track_engine[t] = ENGINE_ANA;
    set.k[t] = 0;
    set.n[t] = 16;
    set.rot[t] = 0;
    set.euc[t] = 1;
    set.pat[t] = 0;
    z_track_set_kind(t, kind);
    z_track_reset_sound(t);
    z_voice_set_engine(t, Z_ENGINE_ANA);
    z_lane_set_euclid(t, 0, 16, 0);
    {
        z_lane_t L;
        z_lane_get(t, &L);
        L.seq_on = 1;
        z_lane_set(t, &L);
    }
    set.n_tracks++;
    set.cur_track = (uint8_t)t;
    arm_tracks();
    settings_capture();
    mark_dirty();
    int_text((int32_t)set.n_tracks, buf);
    app_say("TRACKS", buf);
}

static void tracks_remove(void)
{
    char buf[8];
    int last;
    if (set.n_tracks <= 1) {
        app_say("TRACKS", "1");
        return;
    }
    last = (int)set.n_tracks - 1;
    {
        z_lane_t L;
        z_lane_get(last, &L);
        L.seq_on = 0;
        z_lane_set(last, &L);
    }
    set.n_tracks--;
    if (set.cur_track >= set.n_tracks)
        set.cur_track = (uint8_t)(set.n_tracks - 1);
    arm_tracks();
    settings_capture();
    mark_dirty();
    int_text((int32_t)set.n_tracks, buf);
    app_say("TRACKS", buf);
}

static void text_cat(char *d, const char *s)
{
    while (*d) d++;
    while (*s) *d++ = *s++;
    *d = 0;
}

static void int_text(int32_t v, char *b)
{
    char t[12];
    int n = 0;
    uint32_t u = (uint32_t)(v < 0 ? -v : v);
    do
        t[n++] = (char)('0' + u % 10u);
    while ((u /= 10u) && n < 11);
    if (v < 0)
        *b++ = '-';
    while (n)
        *b++ = t[--n];
    *b = 0;
}

void app_say(const char *a, const char *b)
{
    uint32_t i;
    char t[48];
    for (i = 0; i < 23u && a && a[i]; i++)
        ui.msg[0][i] = a[i];
    ui.msg[0][i] = 0;
    for (i = 0; i < 23u && b && b[i]; i++)
        ui.msg[1][i] = b[i];
    ui.msg[1][i] = 0;
    ui.msg_until = plat_ms() + 1300u;
    ui.redraw = 1;
    if (ann_on()) {
        t[0] = 0;
        text_cat(t, ui.msg[0]);
        if (ui.msg[1][0]) {
            text_cat(t, " ");
            text_cat(t, ui.msg[1]);
        }
        ann_say(t, 0, ANN_NOW);
    }
}

static void settings_capture(void)
{
    int v, i;
    int skip_sound = (ui.hold_key >= 0 && ui.hold_fired == HOLD_PLOCK);
    for (v = 0; v < Z_MAX_TRACKS; v++) {
        z_lane_t L;
        z_lane_get(v, &L);
        set.k[v] = L.k; set.n[v] = L.n; set.rot[v] = L.rotation; set.euc[v] = L.euclidean;
        set.pat[v] = z_pattern()[v];
        if (!skip_sound) {
            for (i = 0; i < Z_PARAM_MAX; i++)
                set.params[v][i] = (int16_t)z_param_get(v, i);
        }
    }
    if (!skip_sound) {
        int16_t fc[Z_MAX_TRACKS], fr[Z_MAX_TRACKS];
        uint8_t fm[Z_MAX_TRACKS];
        int t;
        z_adsr_snapshot(set.adsr);
        z_filt_snapshot(fc, fr, fm);
        for (t = 0; t < Z_MAX_TRACKS; t++) {
            set.filt_cut[t] = (uint8_t)fc[t];
            set.filt_res[t] = (uint8_t)fr[t];
            set.filt_mode[t] = fm[t];
        }
    }
    set.bpm = (int16_t)z_bpm();
    set.swing = (int8_t)z_swing();
    /* track_voice / track_engine / mode / plock are UI state — leave them */
}

static void settings_defaults(void)
{
    int v, i, t;
    set.magic = SET_MAGIC;
    set.bpm = 120; set.swing = 0; set.voice = Z_KICK; set.mode = MODE_SEQ;
    set.engine = ENGINE_ANA;
    set.n_tracks = 4;          /* tracks 1–4; UI shows 1-based */
    set.cur_track = 0;         /* current = track 1 */
    for (t = 0; t < Z_MAX_TRACKS; t++) {
        set.track_voice[t] = (int8_t)Z_DISPLAY_ORDER[t % Z_NVOICE];
        set.track_engine[t] = ENGINE_ANA;
    }
    set.track_voice[0] = Z_KICK;
    for (v = 0; v < Z_MAX_TRACKS; v++) {
        z_lane_t L;
        z_track_set_kind(v, set.track_voice[v]);
        z_lane_get(v, &L);
        set.k[v] = L.k; set.n[v] = L.n; set.rot[v] = L.rotation; set.euc[v] = L.euclidean;
        set.pat[v] = z_pattern()[v];
        for (i = 0; i < Z_PARAM_MAX; i++)
            set.params[v][i] = (int16_t)z_param_get(v, i);
        set.lfo_rate[v] = 50;
        set.lfo_depth[v] = 0;
        set.filt_cut[v] = 100;
        set.filt_res[v] = 0;
        set.filt_mode[v] = Z_FILT_LP;
        z_filt_set(v, Z_FILT_CUT, 100);
        z_filt_set(v, Z_FILT_RES, 0);
        z_filt_set(v, Z_FILT_MODE, Z_FILT_LP);
        {
            int s, j;
            for (s = 0; s < Z_MAX_STEPS; s++) {
                set.step_note[v][s] = 48; /* C3 default */
                for (j = 0; j < PLOCK_SLOTS; j++) {
                    set.plock[v][s][j].kind = PL_NONE;
                    set.plock[v][s][j].id = 0;
                    set.plock[v][s][j].val = 0;
                }
            }
        }
    }
    /* Track 1 keeps core boot Kick E(4,16). Tracks 2–4 empty sequences. */
    for (v = 1; v < 4; v++) {
        set.k[v] = 0;
        set.n[v] = 16;
        set.rot[v] = 0;
        set.euc[v] = 1;
        set.pat[v] = 0;
        z_lane_set_euclid(v, 0, 16, 0);
    }
    z_adsr_snapshot(set.adsr);
}

static void settings_apply(void)
{
    int v, i;
    uint32_t words[Z_MAX_TRACKS];
    z_set_bpm(set.bpm);
    z_set_swing(set.swing);
    if (set.n_tracks < 1 || set.n_tracks > Z_MAX_TRACKS) set.n_tracks = 1;
    if (set.cur_track >= set.n_tracks) set.cur_track = 0;
    if (set.engine >= PRESET_N) set.engine = ENGINE_ANA;
    if (set.voice < 0) set.voice = 0;
    for (v = 0; v < Z_MAX_TRACKS; v++) {
        int kind = set.track_voice[v];
        int eng = set.track_engine[v];
        int kmax = Z_NVOICE;
        int s;
        if (eng >= PRESET_N) eng = ENGINE_ANA;
        if (eng == ENGINE_BRAIDS_P) kmax = GM_BRAIDS_PITCHED_N;
        else if (eng == ENGINE_BRAIDS_D) kmax = GM_BRAIDS_DRUM_N;
        if (kind < 0 || kind >= kmax) kind = 0;
        set.track_voice[v] = (int8_t)kind;
        set.track_engine[v] = (uint8_t)eng;
        z_track_set_kind(v, kind);
        z_voice_set_engine(v, map_engine(eng));
        words[v] = set.pat[v];
        for (s = 0; s < Z_MAX_STEPS; s++) {
            int n = (int)set.step_note[v][s];
            if (n < 0 || n > 127) set.step_note[v][s] = 48;
        }
        z_track_set_note(v, (int)set.step_note[v][0]);
    }
    sync_cur_from_track();
    z_pattern_set(words);
    for (v = 0; v < Z_MAX_TRACKS; v++) {
        if (set.euc[v])
            z_lane_set_euclid(v, set.k[v], set.n[v], set.rot[v]);
        for (i = 0; i < z_param_count(v); i++)
            z_param_set(v, i, set.params[v][i]);
    }
    z_adsr_restore(set.adsr);
    {
        int16_t fc[Z_MAX_TRACKS], fr[Z_MAX_TRACKS];
        int t;
        for (t = 0; t < Z_MAX_TRACKS; t++) {
            fc[t] = set.filt_cut[t];
            fr[t] = set.filt_res[t];
        }
        z_filt_restore(fc, fr, set.filt_mode);
    }
    arm_tracks();
}

static void settings_load(void)
{
    settings_t tmp;
    int v;
    if (plat_store_load(OBJ_SETTINGS, &tmp, sizeof tmp) == (int)sizeof tmp
        && tmp.magic == SET_MAGIC
        && tmp.bpm >= Z_BPM_MIN && tmp.bpm <= Z_BPM_MAX
        && tmp.swing >= 0 && tmp.swing <= 50
        && tmp.mode <= MODE_SEQ) {
        set = tmp;
        if (set.voice < 0 || set.voice >= Z_NVOICE) set.voice = Z_KICK;
        if (set.engine >= PRESET_N) set.engine = ENGINE_ANA;
        for (v = 0; v < Z_MAX_TRACKS; v++) {
            if (set.lfo_rate[v] < 1 || set.lfo_rate[v] > 100) set.lfo_rate[v] = 50;
            if (set.lfo_depth[v] < 0 || set.lfo_depth[v] > 100) set.lfo_depth[v] = 0;
        }
    } else {
        settings_defaults();
    }
    settings_apply();
    set_dirty = 0;
}

static void settings_save(void)
{
    settings_capture();
    set.magic = SET_MAGIC;
    if (plat_store_save(OBJ_SETTINGS, &set, sizeof set) == 0) {
        set_dirty = 0;
        app_say("SAVED", "");
    } else {
        app_say("SAVE", "FAILED");
    }
}

int app_file_busy(void) { return z_playing(); }
void app_file_changed(uint32_t obj)
{
    if (obj == OBJ_SETTINGS) {
        settings_load();
        ui.redraw = 1;
    }
}

static void midi_in(void)
{
    uint32_t pkt;
    int port;
    while (plat_midi_in(&pkt, &port)) {
        uint32_t st = (pkt >> 8) & 0xFFu, d1 = (pkt >> 16) & 0x7Fu, d2 = pkt >> 24;
        (void)d1;
        if ((st & 0xF0u) == 0x90u && d2)
            queue_pend(cur_voice(), (float)d2 / 127.0f);
    }
}

void app_render(int32_t *lr, uint32_t n, uint32_t master_q12)
{
    uint32_t i;
    float gain = (float)master_q12 / 4096.0f * 8300000.0f;
    uint16_t mask;
    midi_in();
    mask = pend_mask;
    pend_mask = 0;
    for (i = 0; i < (uint32_t)Z_MAX_TRACKS; i++) {
        if (mask & (1u << i))
            z_trigger((int)i, (float)pend_vel[i] / 127.0f);
    }
    for (i = 0; i < n; i++) {
        float s;
        gain_now += (gain - gain_now) * 0.004f;
        s = z_render_one() * gain_now;
        lr[2 * i] = (int32_t)s;
        lr[2 * i + 1] = (int32_t)s;
    }
}

void app_panic(void)
{
    pend_mask = 0;
    z_set_playing(0);
    z_silence();
}

void app_init(void)
{
    gain_now = 0.0f;
    pend_mask = 0;
    ui.keys = ui.btn = 0;
    ui.redraw = 1;
    ui.last_key = 0;
    ui.trig_step = -1;
    ui.hold_key = -1;
    ui.hold_fired = 0;
#ifdef PLAT_HOST
    z_init(44100.0f, 0x5EEDu);
#else
    z_init(44117.65f, 0x5EEDu);
#endif
    settings_load();
    z_set_hit_hooks(plock_pre_hit, plock_post_hit);
    z_set_lock_only_hook(plock_lock_only);
}

void app_ui_init(void) { ui.redraw = 1; }

static void mark_dirty(void) { set_dirty = 1; ui.redraw = 1; }

static int clampi(int x, int lo, int hi)
{
    if (x < lo) return lo;
    if (x > hi) return hi;
    return x;
}

static void eu_pos(int i, int n, int32_t *x, int32_t *y)
{
    float a = ((float)i / (float)n) * 6.2831853f - 1.5707963f;
    *x = (int32_t)((float)EU_CX + (float)EU_R * fm_cosf(a) + 0.5f);
    *y = (int32_t)((float)EU_CY + (float)EU_R * fm_sinf(a) + 0.5f);
}

static void draw_dot(int32_t x, int32_t y, int r, uint16_t c)
{
    int32_t dy;
    for (dy = -r; dy <= r; dy++) {
        int32_t dx, w;
        int rr = r * r - dy * dy;
        if (rr < 0) continue;
        /* rough half-width */
        w = 0;
        while (w * w < rr) w++;
        for (dx = -w; dx <= w; dx++)
            cv_pset(x + dx, y + dy, c);
    }
}

static void draw_thick_line(int32_t x0, int32_t y0, int32_t x1, int32_t y1, uint16_t c, int half)
{
    int i;
    /* offset perpendicular to the dominant axis */
    if ((x1 - x0) * (x1 - x0) >= (y1 - y0) * (y1 - y0)) {
        for (i = -half; i <= half; i++)
            cv_line(x0, y0 + i, x1, y1 + i, c);
    } else {
        for (i = -half; i <= half; i++)
            cv_line(x0 + i, y0, x1 + i, y1, c);
    }
}

static void draw_euclid_geometry(int n, uint32_t mask, int cur, int rot)
{
    int i, home_i;
    int32_t x0, y0, xs, ys;
    /* Pink hits; cyan home follows the pattern's first step as K3 rotates. */
    uint16_t ring = RGB(50, 45, 55), hit = UI_PINK, idle = RGB(70, 65, 75);
    uint16_t play = UI_PLAY, poly = UI_PINK;
    uint16_t home = UI_INK;
    float a0, ca, sa, px, py;

    if (n < 1) n = 1;
    /* eu_pattern: out[s] = pat[(s+rot)%n] → pat[0] lands at (n-rot)%n */
    rot %= n;
    if (rot < 0) rot += n;
    home_i = (n - rot) % n;
    a0 = ((float)home_i / (float)n) * 6.2831853f - 1.5707963f;
    ca = fm_cosf(a0);
    sa = fm_sinf(a0);
    px = -sa; /* unit perpendicular */
    py = ca;

    /* faint ring */
    for (i = 0; i < 128; i++) {
        float a = (float)i / 128.0f * 6.2831853f;
        cv_pset((int32_t)((float)EU_CX + (float)EU_R * fm_cosf(a) + 0.5f),
                (int32_t)((float)EU_CY + (float)EU_R * fm_sinf(a) + 0.5f), ring);
    }

    /* Spoke grows from centre → home on PLAY; retracts on STOP.
     * Cyan home outline stays visible when stopped so rotation stays readable. */
    eu_pos(home_i, n, &xs, &ys);
    {
        float prog = spoke_progress();
        int attached = (prog > 0.88f);
        int32_t xe = (int32_t)((float)EU_CX + ((float)xs - (float)EU_CX) * prog + 0.5f);
        int32_t ye = (int32_t)((float)EU_CY + ((float)ys - (float)EU_CY) * prog + 0.5f);

        draw_dot(EU_CX, EU_CY, 3, home);
        if (prog > 0.02f)
            draw_thick_line(EU_CX, EU_CY, xe, ye, home, 1);

        /* always: cyan outline target at home step (no digit label) */
        draw_dot(xs, ys, 10, home);
        draw_dot(xs, ys, 8, UI_BG);

        if (attached) {
            int32_t ax = (int32_t)((float)EU_CX + ((float)EU_R + 11.0f) * ca + 0.5f);
            int32_t ay = (int32_t)((float)EU_CY + ((float)EU_R + 11.0f) * sa + 0.5f);
            int32_t bx = (int32_t)((float)EU_CX + ((float)EU_R - 1.0f) * ca + 9.0f * px + 0.5f);
            int32_t by = (int32_t)((float)EU_CY + ((float)EU_R - 1.0f) * sa + 9.0f * py + 0.5f);
            int32_t cx = (int32_t)((float)EU_CX + ((float)EU_R - 1.0f) * ca - 9.0f * px + 0.5f);
            int32_t cy = (int32_t)((float)EU_CY + ((float)EU_R - 1.0f) * sa - 9.0f * py + 0.5f);
            int t;
            for (t = 0; t <= 8; t++) {
                float u = (float)t / 8.0f;
                int32_t lx = (int32_t)((float)bx + u * (float)(cx - bx) + 0.5f);
                int32_t ly = (int32_t)((float)by + u * (float)(cy - by) + 0.5f);
                cv_line(ax, ay, lx, ly, UI_PINK);
            }
            cv_line(ax, ay, bx, by, home);
            cv_line(ax, ay, cx, cy, home);
            cv_line(bx, by, cx, cy, home);
        }

        /* polygon through active hits — morphs on k/n/rot change */
        poly_begin_morph(n, mask, rot, cur_voice());
        draw_poly_morphed(poly);

        for (i = 0; i < n; i++) {
            int on = (mask & (1u << i)) != 0;
            int is_cur = (cur == i);
            int is_start = (i == home_i);
            int rad;
            uint16_t col;
            eu_pos(i, n, &x0, &y0);
            if (is_start)
                rad = (is_cur || attached) ? 7 : 6;
            else if (is_cur)
                rad = 5;
            else if (on)
                rad = 4;
            else
                rad = 3;
            if (is_cur)
                col = play;
            else if (is_start)
                col = on ? UI_PINK : RGB(80, 130, 140);
            else if (on)
                col = hit;
            else
                col = idle;
            /* hollow cyan ring for home is drawn above; fill the step here */
            draw_dot(x0, y0, is_start ? rad - 1 : rad, col);
        }
    }
}

static void draw_param_grid(int v, const char *title)
{
    char t[32];
    int cnt = z_param_count(v);
    int pages = (cnt + 3) / 4;
    int j;
    uint32_t now = plat_ms();
    static const char *const KLAB[4] = { "K1", "K2", "K3", "K4" };

    if (pages < 1) pages = 1;
    if ((int)ui.param_page >= pages) ui.param_page = (uint8_t)(pages - 1);

    cv_begin(240, 240, UI_BG);
    cv_text(8, 6, &FONT_B, title, UI_INK);
    {
        char hdr[28] = "";
        text_cat(hdr, preset_say(set.engine));
        text_cat(hdr, " ");
        int_text((int32_t)ui.param_page + 1, t);
        text_cat(hdr, t);
        text_cat(hdr, "/");
        int_text(pages, t);
        text_cat(hdr, t);
        cv_text(234 - text_w(&FONT_XS, hdr), 10, &FONT_XS, hdr, UI_MUTED);
    }
    if (now < ui.msg_until && ui.msg[0][0]) {
        int32_t x = cv_text(8, 26, &FONT_XS, ui.msg[0], UI_INK);
        if (ui.msg[1][0])
            cv_text(x + 6, 26, &FONT_XS, ui.msg[1], UI_PINK);
    }
    for (j = 0; j < 4; j++) {
        int slot = (int)ui.param_page * 4 + j;
        int idx = (slot < cnt) ? slot : -1;
        int32_t x = 6 + (j % 2) * 116;
        int32_t y = 44 + (j / 2) * 90;
        cv_rect(x, y, 112, 82, UI_INK);
        cv_rect(x + 1, y + 1, 110, 80, UI_CARD);
        cv_text(x + 6, y + 62, &FONT_XS, KLAB[j], UI_MUTED);
        if (idx >= 0) {
            const z_param_def_t *d = z_param_def(v, idx);
            int val = z_param_get(v, idx);
            int span = d->max - d->min;
            int32_t bw = span > 0 ? (int32_t)(100 * (val - d->min) / span) : 0;
            if (bw < 0) bw = 0;
            if (bw > 100) bw = 100;
            cv_text(x + 6, y + 6, &FONT_XS, d->name, UI_INK);
            int_text(val, t);
            cv_text(x + 106 - text_w(&FONT_B, t), y + 4, &FONT_B, t, UI_INK);
            cv_rect(x + 6, y + 28, 100, 8, RGB(40, 44, 50));
            if (bw > 0)
                cv_rect(x + 6, y + 28, bw, 8, UI_PINK);
        } else {
            cv_text(x + 6, y + 6, &FONT_XS, "—", UI_MUTED);
        }
    }
    cv_blit(0, 0);
}

static void draw_lfo(void)
{
    char t[32];
    int v = cur_voice();
    int j;
    int vals[2];
    static const char *const NAMES[2] = { "RATE", "DEPTH" };
    static const char *const KLAB[4] = { "K1", "K2", "K3", "K4" };
    uint32_t now = plat_ms();

    vals[0] = set.lfo_rate[v];
    vals[1] = set.lfo_depth[v];

    cv_begin(240, 240, UI_BG);
    cv_text(8, 6, &FONT_B, "LFO", UI_INK);
    cv_text(234 - text_w(&FONT_XS, voice_say(set.voice)), 10, &FONT_XS, voice_say(set.voice), UI_MUTED);
    if (now < ui.msg_until && ui.msg[0][0]) {
        int32_t x = cv_text(8, 26, &FONT_XS, ui.msg[0], UI_INK);
        if (ui.msg[1][0])
            cv_text(x + 6, 26, &FONT_XS, ui.msg[1], UI_PINK);
    }
    for (j = 0; j < 4; j++) {
        int32_t x = 6 + (j % 2) * 116;
        int32_t y = 44 + (j / 2) * 90;
        cv_rect(x, y, 112, 82, UI_INK);
        cv_rect(x + 1, y + 1, 110, 80, UI_CARD);
        cv_text(x + 6, y + 62, &FONT_XS, KLAB[j], UI_MUTED);
        if (j < 2) {
            int val = vals[j];
            int32_t bw = (int32_t)val;
            if (bw < 0) bw = 0;
            if (bw > 100) bw = 100;
            cv_text(x + 6, y + 6, &FONT_XS, NAMES[j], UI_MUTED);
            int_text(val, t);
            cv_text(x + 106 - text_w(&FONT_B, t), y + 4, &FONT_B, t, UI_INK);
            cv_rect(x + 6, y + 28, 100, 8, RGB(40, 44, 50));
            if (bw > 0)
                cv_rect(x + 6, y + 28, bw, 8, UI_PINK);
        } else {
            cv_text(x + 6, y + 6, &FONT_XS, "—", UI_MUTED);
        }
    }
    cv_blit(0, 0);
}


static const char *filt_mode_say(int m)
{
    if (m == Z_FILT_BP) return "BP";
    if (m == Z_FILT_HP) return "HP";
    return "LP";
}

static void draw_filt(void)
{
    char t[32];
    int v = cur_voice();
    int j;
    int cut = z_filt_get(v, Z_FILT_CUT);
    int res = z_filt_get(v, Z_FILT_RES);
    int mode = z_filt_get(v, Z_FILT_MODE);
    static const char *const NAMES[3] = { "CUTOFF", "RES", "MODE" };
    static const char *const KLAB[4] = { "K1", "K2", "K3", "K4" };
    uint32_t now = plat_ms();

    cv_begin(240, 240, UI_BG);
    cv_text(8, 6, &FONT_B, "FILTER", UI_INK);
    cv_text(234 - text_w(&FONT_XS, voice_say(set.voice)), 10, &FONT_XS, voice_say(set.voice), UI_MUTED);
    if (now < ui.msg_until && ui.msg[0][0]) {
        int32_t x = cv_text(8, 26, &FONT_XS, ui.msg[0], UI_INK);
        if (ui.msg[1][0])
            cv_text(x + 6, 26, &FONT_XS, ui.msg[1], UI_PINK);
    }
    for (j = 0; j < 4; j++) {
        int32_t x = 6 + (j % 2) * 116;
        int32_t y = 44 + (j / 2) * 90;
        cv_rect(x, y, 112, 82, UI_INK);
        cv_rect(x + 1, y + 1, 110, 80, UI_CARD);
        cv_text(x + 6, y + 62, &FONT_XS, KLAB[j], UI_MUTED);
        if (j < 3) {
            cv_text(x + 6, y + 6, &FONT_XS, NAMES[j], UI_INK);
            if (j == 2) {
                cv_text(x + 6, y + 30, &FONT_B, filt_mode_say(mode), UI_PINK);
            } else {
                int val = (j == 0) ? cut : res;
                int32_t bw = (int32_t)val;
                if (bw < 0) bw = 0;
                if (bw > 100) bw = 100;
                int_text(val, t);
                cv_text(x + 106 - text_w(&FONT_B, t), y + 4, &FONT_B, t, UI_INK);
                cv_rect(x + 6, y + 28, 100, 8, RGB(40, 44, 50));
                if (bw > 0)
                    cv_rect(x + 6, y + 28, bw, 8, UI_PINK);
            }
        } else {
            cv_text(x + 6, y + 6, &FONT_XS, "—", UI_MUTED);
        }
    }
    cv_blit(0, 0);
}

/* Empty per-hit dialog (nudge / probability / … later). Long-press a lit white key. */
static void draw_trig(void)
{
    char t[32], num[12];
    int j, tcur = cur_voice(), step = (int)ui.trig_step;
    int note = 48;
    static const char *const ROWS[4] = { "PITCH", "NUDGE", "PROB", "..." };
    static const char *const KLAB[4] = { "K1", "K2", "K3", "K4" };
    uint32_t now = plat_ms();

    if (step < 0 || step >= Z_MAX_STEPS) step = 0;
    note = (int)set.step_note[tcur][step];
    if (note < 0 || note > 127) note = 48;

    cv_begin(240, 240, UI_BG);
    cv_text(8, 6, &FONT_B, "TRIG", UI_INK);
    int_text((int32_t)step + 1, num);
    t[0] = 0;
    text_cat(t, "STEP ");
    text_cat(t, num);
    cv_text(234 - text_w(&FONT_XS, t), 10, &FONT_XS, t, UI_PINK);
    cv_text(8, 26, &FONT_XS, voice_say(set.voice), UI_MUTED);
    if (now < ui.msg_until && ui.msg[0][0]) {
        int32_t x = cv_text(8, 42, &FONT_XS, ui.msg[0], UI_INK);
        if (ui.msg[1][0])
            cv_text(x + 6, 42, &FONT_XS, ui.msg[1], UI_PINK);
    }
    for (j = 0; j < 4; j++) {
        int32_t x = 6 + (j % 2) * 116;
        int32_t y = 56 + (j / 2) * 86;
        cv_rect(x, y, 112, 78, UI_INK);
        cv_rect(x + 1, y + 1, 110, 76, UI_CARD);
        cv_text(x + 6, y + 8, &FONT_XS, ROWS[j], UI_INK);
        cv_text(x + 6, y + 58, &FONT_XS, KLAB[j], UI_MUTED);
        if (j == 0) {
            int_text((int32_t)note, num);
            cv_text(x + 6, y + 30, &FONT_B, num, UI_PINK);
        } else {
            cv_text(x + 6, y + 30, &FONT_XS, "—", UI_MUTED);
        }
    }
    cv_blit(0, 0);
}

static void draw_edit(void)
{
    char title[24] = "";
    text_cat(title, voice_say(set.voice));
    draw_param_grid(cur_voice(), title);
}

static const char *dest_say(int d)
{
    if (d == Z_DEST_FILT) return "FILTER";
    if (d == Z_DEST_PITCH) return "PITCH";
    return "AMP";
}

static void draw_line_pts(int32_t x0, int32_t y0, int32_t x1, int32_t y1, uint16_t c)
{
    int32_t dx = x1 - x0, dy = y1 - y0;
    int32_t adx = dx < 0 ? -dx : dx, ady = dy < 0 ? -dy : dy;
    int32_t n = adx > ady ? adx : ady;
    int32_t i;
    if (n < 1) { draw_dot(x0, y0, 1, c); return; }
    for (i = 0; i <= n; i++) {
        int32_t x = x0 + dx * i / n;
        int32_t y = y0 + dy * i / n;
        draw_dot(x, y, 1, c);
    }
}

static void draw_adsr_shape(int a, int d, int s, int r, int32_t x0, int32_t y0, int32_t w, int32_t h)
{
    int aw, dw, rw, sw;
    int32_t yb = y0 + h - 1;
    int32_t yt = y0;
    int32_t ys;
    int32_t xA, xD, xS, xR;
    aw = 8 + (a * (w * 28 / 100)) / 100;
    dw = 8 + (d * (w * 28 / 100)) / 100;
    rw = 8 + (r * (w * 28 / 100)) / 100;
    sw = w - aw - dw - rw;
    if (sw < 10) {
        int shrink = 10 - sw;
        if (aw > shrink + 6) { aw -= shrink; shrink = 0; }
        else { shrink -= (aw - 6); aw = 6; }
        if (shrink && dw > shrink + 6) { dw -= shrink; shrink = 0; }
        else if (shrink) { shrink -= (dw - 6); dw = 6; }
        if (shrink && rw > shrink + 6) { rw -= shrink; shrink = 0; }
        else if (shrink) { rw = 6; }
        sw = w - aw - dw - rw;
        if (sw < 6) sw = 6;
    }
    ys = yb - (s * (h - 1)) / 100;
    xA = x0; xD = x0 + aw; xS = xD + dw; xR = xS + sw;
    /* baseline */
    cv_rect(x0, yb, w, 1, RGB(40, 44, 50));
    draw_line_pts(xA, yb, xD, yt, UI_PINK);
    draw_line_pts(xD, yt, xS, ys, UI_PINK);
    draw_line_pts(xS, ys, xR, ys, UI_INK);
    draw_line_pts(xR, ys, x0 + w - 1, yb, UI_PINK);
    draw_dot(xD, yt, 2, UI_INK);
    draw_dot(xS, ys, 2, UI_INK);
}

static void draw_env(void)
{
    char t[32];
    int v = cur_voice();
    int dest = (int)ui.env_dest;
    int a, d, s, r;
    int j;
    uint32_t now = plat_ms();
    static const char *const KLAB[4] = { "A", "D", "S", "R" };
    static const char *const KNOB[4] = { "K1", "K2", "K3", "K4" };

    if (dest < 0 || dest >= Z_NDEST) dest = Z_DEST_AMP;
    a = z_adsr_get(v, dest, Z_ADSR_A);
    d = z_adsr_get(v, dest, Z_ADSR_D);
    s = z_adsr_get(v, dest, Z_ADSR_S);
    r = z_adsr_get(v, dest, Z_ADSR_R);

    cv_begin(240, 240, UI_BG);
    cv_text(8, 6, &FONT_B, "ENV", UI_INK);
    {
        char hdr[28] = "";
        text_cat(hdr, voice_say(set.voice));
        text_cat(hdr, " ");
        text_cat(hdr, dest_say(dest));
        cv_text(234 - text_w(&FONT_XS, hdr), 10, &FONT_XS, hdr, UI_MUTED);
    }
    if (now < ui.msg_until && ui.msg[0][0]) {
        int32_t x = cv_text(8, 26, &FONT_XS, ui.msg[0], UI_INK);
        if (ui.msg[1][0])
            cv_text(x + 6, 26, &FONT_XS, ui.msg[1], UI_PINK);
    }
    cv_rect(8, 40, 224, 100, UI_INK);
    cv_rect(9, 41, 222, 98, UI_CARD);
    draw_adsr_shape(a, d, s, r, 16, 48, 208, 82);

    for (j = 0; j < 4; j++) {
        int val = (j == 0) ? a : (j == 1) ? d : (j == 2) ? s : r;
        int32_t x = 6 + j * 58;
        int32_t y = 152;
        int32_t bw = val;
        if (bw < 0) bw = 0;
        if (bw > 100) bw = 100;
        cv_rect(x, y, 56, 78, UI_INK);
        cv_rect(x + 1, y + 1, 54, 76, UI_CARD);
        cv_text(x + 4, y + 4, &FONT_XS, KLAB[j], UI_MUTED);
        cv_text(x + 4, y + 58, &FONT_XS, KNOB[j], UI_MUTED);
        int_text(val, t);
        cv_text(x + 52 - text_w(&FONT_B, t), y + 4, &FONT_B, t, UI_INK);
        cv_rect(x + 4, y + 28, 48, 6, RGB(40, 44, 50));
        if (bw > 0)
            cv_rect(x + 4, y + 28, bw * 48 / 100, 6, UI_PINK);
    }
    cv_blit(0, 0);
}

static void draw(void)
{
    char t[32];
    int v = cur_voice(), step = z_lane_current_step(v);
    int n = set.n[v] ? set.n[v] : 16;
    uint32_t now = plat_ms();
    uint32_t mask = z_lane_mask(v);
    uint16_t bg = UI_BG, ink = UI_INK;
    uint16_t accent = UI_PINK, muted = UI_MUTED;

    if (ui.panel == PANEL_EDIT) {
        draw_edit();
        return;
    }
    if (ui.panel == PANEL_ENV) {
        draw_env();
        return;
    }
    if (ui.panel == PANEL_LFO) {
        draw_lfo();
        return;
    }
    if (ui.panel == PANEL_FILT) {
        draw_filt();
        return;
    }
    if (ui.panel == PANEL_TRIG) {
        draw_trig();
        return;
    }

    if (set.mode == MODE_SEQ) {
        /* Full-screen geometry; track # top-right, length bottom-right. */
        int32_t lx;
        cv_begin(240, 240, bg);
        draw_euclid_geometry(n, mask, z_playing() ? step : -1, (int)set.rot[v]);
        int_text((int32_t)set.cur_track + 1, t);
        cv_text((t[1] == 0) ? 228 : 220, 4, &FONT_B, t, ink);
        int_text(n, t);
        /* right-align length roughly: 1 digit → x≈228, 2 → x≈220 */
        lx = (t[1] == 0) ? 228 : 220;
        cv_text(lx, 222, &FONT_B, t, accent);
        if (now < ui.msg_until) {
            int32_t x = cv_text(8, 6, &FONT_XS, ui.msg[0], ink);
            if (ui.msg[1][0])
                cv_text(x + 6, 6, &FONT_XS, ui.msg[1], accent);
        }
        cv_blit(0, 0);
        return;
    }

    cv_begin(240, 40, bg);
    if (now < ui.msg_until) {
        int32_t x = cv_text(8, 8, &FONT_B, ui.msg[0], ink);
        cv_text(x + 8, 8, &FONT_B, ui.msg[1], accent);
    } else {
        cv_text(8, 8, &FONT_B, APP_NAME, ink);
        if (set_dirty) cv_text(200, 8, &FONT_B, "*", RGB(255, 100, 80));
    }
    int_text(z_bpm(), t);
    cv_text(8, 24, &FONT_XS, t, accent);
    cv_text(40, 24, &FONT_XS, "BPM", muted);
    cv_text(80, 24, &FONT_XS, "LIVE", ink);
    cv_blit(0, 0);

    cv_begin(240, 200, bg);
    {
        char line[40] = "TRACKS ";
        int tix, y;
        int_text((int32_t)set.n_tracks, t); text_cat(line, t);
        text_cat(line, "/");
        int_text((int32_t)Z_MAX_TRACKS, t); text_cat(line, t);
        cv_text(8, 6, &FONT_B, line, ink);
        cv_text(8, 26, &FONT_XS, "OCT+/- count  ALGO select", muted);
        y = 48;
        for (tix = 0; tix < (int)set.n_tracks && tix < Z_MAX_TRACKS; tix++) {
            int tv = set.track_voice[tix];
            int eng = set.track_engine[tix];
            char row[40];
            uint16_t col = (tix == (int)set.cur_track) ? accent : muted;
            row[0] = 0;
            if (tix == (int)set.cur_track) text_cat(row, "> ");
            else text_cat(row, "  ");
            int_text((int32_t)tix + 1, t); text_cat(row, t);
            text_cat(row, " ");
            text_cat(row, voice_say_eng(eng, tv));
            text_cat(row, " ");
            text_cat(row, eng_short(eng));
            cv_text(8, y, &FONT_XS, row, col);
            y += 16;
            if (y > 180) break;
        }
    }
    cv_blit(0, 40);
}

/* Step-button bank: 16 white keys. n>16 uses page 2 (steps 16..n-1).
 * Playing → auto-follow playhead page. Stopped → ui.step_page (OCT± / ALGO). */
static int step_page_now(void)
{
    int v = cur_voice();
    int n = set.n[v] ? set.n[v] : 16;
    int step;
    if (n <= 16)
        return 0;
    if (z_playing()) {
        step = z_lane_current_step(v);
        if (step >= 16)
            return 1;
        if (step >= 0)
            return 0;
    }
    return ui.step_page ? 1 : 0;
}

static void euclid_led_keys(uint32_t *bright, uint32_t *dim)
{
    static const uint8_t WK[16] = PLAT_WHITE_KEYS;
    int v = cur_voice(), i, n, step, page, base;
    uint32_t mask, b = 0, d = 0;
    n = set.n[v] ? set.n[v] : 16;
    mask = z_lane_mask(v);
    step = z_lane_current_step(v);
    page = step_page_now();
    base = page * 16;
    /* Every in-range step on this page lights: hits bright, empties dim.
     * Sparse Euclid (e.g. E(4,20)) often has zero hits on page 2 — without
     * dim slots the bank looks dead. */
    for (i = 0; i < 16; i++) {
        int s = base + i;
        if (s >= n) continue;
        if (mask & (1u << s))
            b |= 1u << WK[i];
        else
            d |= 1u << WK[i];
    }
    if (z_playing() && step >= base && step < base + 16 && step < n)
        b |= 1u << WK[step - base];
    if (bright) *bright = b;
    if (dim) *dim = d;
}

/* Manual page clamp when n shrinks; call after length edits. */
static void step_page_clamp(void)
{
    int v = cur_voice();
    int n = set.n[v] ? set.n[v] : 16;
    if (n <= 16)
        ui.step_page = 0;
    else if (ui.step_page > 1)
        ui.step_page = 1;
}

static void apply_track_euclid(void)
{
    int v = cur_voice();
    z_lane_set_euclid(v, set.k[v], set.n[v], set.rot[v]);
    arm_tracks();
    settings_capture();
}

static void input(void)
{
    uint32_t keys, btn = plat_buttons(), k;
    int32_t e;
    int v = cur_voice();

    touch_poll();
    keys = touch_keys();
    for (k = 0; k < NKEYS; k++) {
        uint32_t bit = 1u << k;
        if ((keys & bit) && !(ui.keys & bit)) {
            uint32_t vel = touch_vel(k);
            int bi = black_index((int)k);
            int wi = white_index((int)k);
            ui.vel[k] = (uint8_t)vel;
            ui.last_key = (int32_t)k;
            if (bi >= 0 && bi < Z_MAX_TRACKS) {
                /* Black keys L→R: track 1..8 (expands count if needed). */
                select_track_key(bi);
                v = cur_voice();
                if (!z_playing())
                    queue_pend(v, (float)vel / 127.0f);
            } else if (bi >= 0) {
                /* Extra black keys beyond 8 tracks: ignore. */
            } else {
                queue_pend(v, (float)vel / 127.0f);
                /* SEQ: arm hold on any in-range white step (ON or OFF) for p-locks;
                 * TRIG long-press still requires ON (see below). */
                if (wi >= 0 && set.mode == MODE_SEQ && ui.panel != PANEL_TRIG) {
                    int s = white_to_step((int)k);
                    if (s >= 0) {
                        ui.hold_key = (int8_t)k;
                        ui.hold_t0 = plat_ms();
                        ui.hold_fired = 0;
                    } else {
                        ui.hold_key = -1;
                    }
                }
            }
            ui.redraw = 1;
        }
    }
    /* Release / long-press TRIG (skip if p-lock used this hold). */
    if (ui.hold_key >= 0) {
        uint32_t hbit = 1u << (uint32_t)ui.hold_key;
        if (!(keys & hbit)) {
            if (ui.hold_fired == HOLD_PLOCK)
                plock_preview_restore(cur_voice());
            ui.hold_key = -1;
            ui.hold_fired = 0;
        } else if (!ui.hold_fired
                   && set.mode == MODE_SEQ
                   && ui.panel == PANEL_MAIN
                   && (plat_ms() - ui.hold_t0) >= TRIG_HOLD_MS) {
            int s = white_to_step((int)ui.hold_key);
            uint32_t mask = z_lane_mask(v);
            if (s >= 0 && (mask & (1u << s))) {
                ui.trig_step = (int8_t)s;
                set_panel(PANEL_TRIG);
                app_say("TRIG", "STEP");
            }
            ui.hold_fired = HOLD_TRIG;
        }
    }

    for (k = 0; k < NB; k++) {
        uint32_t bit = 1u << k;
        if (!(btn & bit) || (ui.btn & bit)) continue;
        switch ((int)k) {
        case B_PLAY: {
            int on = !z_playing();
            z_set_playing(on);
            spoke_on_play(on);
            app_say(on ? "PLAYING" : "STOPPED", "");
            break;
        }
        case B_SEQ:
            if (ui.panel == PANEL_TRIG) {
                set_panel(PANEL_MAIN);
                ui.trig_step = -1;
                app_say("SEQ", voice_say(set.voice));
                break;
            }
            set_panel(PANEL_MAIN);
            set.mode = set.mode == MODE_LIVE ? MODE_SEQ : MODE_LIVE;
            mark_dirty();
            app_say(set.mode == MODE_SEQ ? "SEQ" : "LIVE", voice_say(set.voice));
            break;
        case B_SEL:
            if (ui.panel == PANEL_FILT) {
                set_panel(PANEL_MAIN);
                app_say(set.mode == MODE_SEQ ? "SEQ" : "LIVE", voice_say(set.voice));
            } else {
                set_panel(PANEL_FILT);
                app_say("FILTER", voice_say(set.voice));
            }
            break;
        case B_ENV:
            if (ui.panel == PANEL_ENV) {
                set_panel(PANEL_MAIN);
                app_say(set.mode == MODE_SEQ ? "SEQ" : "LIVE", voice_say(set.voice));
            } else {
                set_panel(PANEL_ENV);
                app_say("ENV", voice_say(set.voice));
            }
            break;
        case B_LFO:
            if (ui.panel == PANEL_LFO) {
                set_panel(PANEL_MAIN);
                app_say(set.mode == MODE_SEQ ? "SEQ" : "LIVE", voice_say(set.voice));
            } else {
                set_panel(PANEL_LFO);
                app_say("LFO", voice_say(set.voice));
            }
            break;
        case B_GLO: {
            int pls = plock_hold_step();
            if (pls >= 0) {
                plock_clear_step(cur_voice(), pls);
                ui.hold_fired = HOLD_PLOCK;
                app_say("UNLOCK", "");
            }
            /* Else reserved — pattern clear still disabled. */
            break;
        }
        case B_EDIT:
            if (ui.panel == PANEL_EDIT) {
                set_panel(PANEL_MAIN);
                app_say(set.mode == MODE_SEQ ? "SEQ" : "LIVE", voice_say(set.voice));
            } else {
                set_panel(PANEL_EDIT);
                app_say("EDIT", voice_say(set.voice));
            }
            break;
        case B_OCTDN:
            if (set.mode == MODE_LIVE && ui.panel == PANEL_MAIN) {
                tracks_remove();
            } else if (set.mode == MODE_SEQ && !z_playing()) {
                int n = set.n[v] ? set.n[v] : 16;
                if (n > 16) {
                    ui.step_page = 0;
                    app_say("PAGE", "1");
                    ui.redraw = 1;
                }
            }
            break;
        case B_OCTUP:
            if (set.mode == MODE_LIVE && ui.panel == PANEL_MAIN) {
                tracks_add();
            } else if (set.mode == MODE_SEQ && !z_playing()) {
                int n = set.n[v] ? set.n[v] : 16;
                if (n > 16) {
                    ui.step_page = 1;
                    app_say("PAGE", "2");
                    ui.redraw = 1;
                }
            }
            break;
        case B_SAVE:
            settings_save();
            break;
        default:
            break;
        }
    }

    for (k = 0; k < NE; k++) {
        if ((e = plat_enc((int)k)) == 0) continue;
        ui.redraw = 1;
        v = cur_voice();
        /* PRESET always selects engine preset (works from any panel). */
        if ((int)k == EN_PRESET) {
            apply_preset((int)set.engine + (int)e);
            continue;
        }
        if (ui.panel == PANEL_ENV) {
            if ((int)k == EN_SELECT) {
                int d = ((int)ui.env_dest + (int)e) % Z_NDEST;
                if (d < 0) d += Z_NDEST;
                ui.env_dest = (uint8_t)d;
                app_say(dest_say(d), "");
            } else if ((int)k >= EN_K1 && (int)k <= EN_K4) {
                int which = (int)k - EN_K1;
                int pls = plock_hold_step();
                int cur = z_adsr_get(v, (int)ui.env_dest, which);
                int nv = clampi(cur + (int)e, 0, 100);
                if (nv != cur) {
                    if (pls >= 0) {
                        plock_upsert(v, pls, PL_ADSR,
                                     (uint8_t)((int)ui.env_dest * Z_NADSR + which),
                                     (int16_t)nv);
                        z_adsr_set(v, (int)ui.env_dest, which, nv); /* preview */
                        ui.hold_fired = HOLD_PLOCK;
                        {
                            static const char *const NM[4] = { "ATK", "DCY", "SUS", "REL" };
                            app_say("LOCK", NM[which]);
                        }
                    } else {
                        z_adsr_set(v, (int)ui.env_dest, which, nv);
                        settings_capture();
                        mark_dirty();
                        if (!z_playing())
                            queue_pend(v, 0.9f);
                        if (!z_playing()) {
                            static const char *const NM[4] = { "ATK", "DCY", "SUS", "REL" };
                            app_say(NM[which], "");
                        }
                    }
                }
            }
            continue;
        }
        if (ui.panel == PANEL_EDIT) {
            int cnt = z_param_count(v);
            if ((int)k == EN_SELECT) {
                int pages = (cnt + 3) / 4;
                int pg;
                if (pages < 1) pages = 1;
                pg = (int)ui.param_page + (int)e;
                ui.param_page = (uint8_t)(((pg % pages) + pages) % pages);
                {
                    char t[8];
                    int_text((int32_t)ui.param_page + 1, t);
                    app_say("PAGE", t);
                }
            } else if ((int)k >= EN_K1 && (int)k <= EN_K4) {
                int idx = (int)ui.param_page * 4 + ((int)k - EN_K1);
                int pls = plock_hold_step();
                if (idx >= 0 && idx < cnt) {
                    const z_param_def_t *d = z_param_def(v, idx);
                    int step = (d->max - d->min > 60) ? 2 : 1;
                    int nv = clampi(z_param_get(v, idx) + (int)e * step, d->min, d->max);
                    if (nv != z_param_get(v, idx)) {
                        if (pls >= 0) {
                            plock_upsert(v, pls, PL_PARAM, (uint8_t)idx, (int16_t)nv);
                            z_param_set(v, idx, nv); /* preview */
                            ui.hold_fired = HOLD_PLOCK;
                            app_say("LOCK", d->name);
                            if (!z_playing())
                                queue_pend(v, 0.9f);
                        } else {
                            z_param_set(v, idx, nv);
                            settings_capture();
                            mark_dirty();
                            if (!z_playing())
                                queue_pend(v, 0.9f);
                            if (!z_playing())
                                app_say(d->name, "");
                        }
                    }
                }
            }
            continue;
        }
        if (ui.panel == PANEL_LFO) {
            int pls = plock_hold_step();
            if ((int)k == EN_K1) {
                int base = (int)set.lfo_rate[v];
                int nv;
                if (pls >= 0) {
                    int i;
                    for (i = 0; i < PLOCK_SLOTS; i++)
                        if (set.plock[v][pls][i].kind == PL_LFO_R)
                            base = set.plock[v][pls][i].val;
                }
                nv = clampi(base + (int)e, 1, 100);
                if (nv != base) {
                    if (pls >= 0) {
                        plock_upsert(v, pls, PL_LFO_R, 0, (int16_t)nv);
                        set.lfo_rate[v] = (int16_t)nv;
                        ui.hold_fired = HOLD_PLOCK;
                        app_say("LOCK", "RATE");
                    } else {
                        set.lfo_rate[v] = (int16_t)nv;
                        mark_dirty();
                        if (!z_playing()) app_say("RATE", "");
                    }
                }
            } else if ((int)k == EN_K2) {
                int base = (int)set.lfo_depth[v];
                int nv;
                if (pls >= 0) {
                    int i;
                    for (i = 0; i < PLOCK_SLOTS; i++)
                        if (set.plock[v][pls][i].kind == PL_LFO_D)
                            base = set.plock[v][pls][i].val;
                }
                nv = clampi(base + (int)e, 0, 100);
                if (nv != base) {
                    if (pls >= 0) {
                        plock_upsert(v, pls, PL_LFO_D, 0, (int16_t)nv);
                        set.lfo_depth[v] = (int16_t)nv;
                        ui.hold_fired = HOLD_PLOCK;
                        app_say("LOCK", "DEPTH");
                    } else {
                        set.lfo_depth[v] = (int16_t)nv;
                        mark_dirty();
                        if (!z_playing()) app_say("DEPTH", "");
                    }
                }
            }
            continue;
        }
        if (ui.panel == PANEL_FILT) {
            int pls = plock_hold_step();
            int which = -1;
            if ((int)k == EN_K1) which = Z_FILT_CUT;
            else if ((int)k == EN_K2) which = Z_FILT_RES;
            else if ((int)k == EN_K3) which = Z_FILT_MODE;
            if (which >= 0) {
                int base = z_filt_get(v, which);
                int nv, mx = (which == Z_FILT_MODE) ? Z_FILT_HP : 100;
                if (pls >= 0) {
                    int i;
                    for (i = 0; i < PLOCK_SLOTS; i++)
                        if (set.plock[v][pls][i].kind == PL_FILT && set.plock[v][pls][i].id == (uint8_t)which)
                            base = set.plock[v][pls][i].val;
                }
                nv = clampi(base + (int)e, 0, mx);
                if (nv != base) {
                    static const char *const FN[3] = { "CUTOFF", "RES", "MODE" };
                    if (pls >= 0) {
                        plock_upsert(v, pls, PL_FILT, (uint8_t)which, (int16_t)nv);
                        z_filt_set(v, which, nv);
                        ui.hold_fired = HOLD_PLOCK;
                        app_say("LOCK", FN[which]);
                    } else {
                        z_filt_set(v, which, nv);
                        set.filt_cut[v] = (uint8_t)z_filt_get(v, Z_FILT_CUT);
                        set.filt_res[v] = (uint8_t)z_filt_get(v, Z_FILT_RES);
                        set.filt_mode[v] = (uint8_t)z_filt_get(v, Z_FILT_MODE);
                        mark_dirty();
                        if (!z_playing()) app_say(FN[which], "");
                    }
                }
            }
            continue;
        }
        if (ui.panel == PANEL_TRIG) {
            int step = (int)ui.trig_step;
            if (step < 0 || step >= Z_MAX_STEPS) step = 0;
            if ((int)k == EN_K1) {
                int cur = (int)set.step_note[v][step];
                int nv = clampi(cur + (int)e, 0, 127);
                if (nv != cur) {
                    char nbuf[8];
                    set.step_note[v][step] = (int8_t)nv;
                    z_track_set_note(v, nv);
                    mark_dirty();
                    int_text((int32_t)nv, nbuf);
                    app_say("PITCH", nbuf);
                    if (!z_playing())
                        queue_pend(v, 0.9f);
                }
            }
            /* K2 NUDGE / K3 PROB stubs — reserved. */
            continue;
        }
        switch ((int)k) {
        case EN_SELECT: {
            int bpm = clampi(z_bpm() + (int)e, Z_BPM_MIN, Z_BPM_MAX);
            z_set_bpm(bpm); set.bpm = (int16_t)bpm; mark_dirty();
            break;
        }
        case EN_ALGO:
            /* Drum voice/kind on the current track (display order). */
            nudge_voice((int)e);
            v = cur_voice();
            if (!z_playing())
                queue_pend(v, 1.0f);
            break;
        case EN_K1: {
            int n = set.n[v] ? set.n[v] : 16;
            int kk = clampi((int)set.k[v] + (int)e, 0, n);
            set.k[v] = (uint8_t)kk;
            apply_track_euclid();
            mark_dirty();
            break;
        }
        case EN_K2: {
            int nn = clampi((int)set.n[v] + (int)e, 1, Z_MAX_STEPS);
            if ((int)set.k[v] > nn) set.k[v] = (uint8_t)nn;
            if ((int)set.rot[v] >= nn) set.rot[v] = (uint8_t)(nn - 1);
            set.n[v] = (uint8_t)nn;
            apply_track_euclid();
            step_page_clamp();
            mark_dirty();
            break;
        }
        case EN_K3: {
            /* Clockwise knob → clockwise pattern (negate encoder delta). */
            int nn = set.n[v] ? set.n[v] : 16;
            int r = ((int)set.rot[v] - (int)e) % nn;
            if (r < 0) r += nn;
            set.rot[v] = (uint8_t)r;
            apply_track_euclid();
            mark_dirty();
            break;
        }
        case EN_K4: {
            int sw = clampi(z_swing() + (int)e, 0, 50);
            z_set_swing(sw); set.swing = (int8_t)sw; mark_dirty();
            break;
        }
        default:
            break;
        }
    }

    if (keys != ui.keys || btn != ui.btn) ui.redraw = 1;
    ui.keys = keys;
    ui.btn = btn;
    plat_glow(1);
    {
        static const uint8_t BK[11] = PLAT_BLACK_KEYS;
        uint32_t bled = btn | (set_dirty ? 1u << B_SAVE : 0u);
        uint32_t hit = 0, empty = 0, kled, dkeys, vled = 0;
        int vi;
        if (ui.panel == PANEL_ENV)
            bled |= 1u << B_ENV;
        else if (ui.panel == PANEL_LFO)
            bled |= 1u << B_LFO;
        else if (ui.panel == PANEL_FILT)
            bled |= 1u << B_SEL;
        if (ui.panel == PANEL_EDIT)
            bled |= 1u << B_EDIT;
        if (set.mode == MODE_LIVE && ui.panel == PANEL_MAIN) {
            if (set.n_tracks > 1) bled |= 1u << B_OCTDN;
            if (set.n_tracks < Z_MAX_TRACKS) bled |= 1u << B_OCTUP;
        } else if (set.mode == MODE_SEQ && (set.n[cur_voice()] ? set.n[cur_voice()] : 16) > 16) {
            if (step_page_now() == 1)
                bled |= 1u << B_OCTUP;
            else
                bled |= 1u << B_OCTDN;
        }
        vi = (int)set.cur_track; /* sticky LED = selected track, not drum kind */
        if (vi >= 0 && vi < Z_MAX_TRACKS)
            vled = 1u << BK[vi];
        if (set.mode == MODE_SEQ)
            euclid_led_keys(&hit, &empty);
        kled = keys | hit | vled;
        dkeys = empty & ~kled;
        {
            uint32_t play = 1u << B_PLAY;
            uint32_t b = (bled & ~play) | (bled & play ? LED_PLAY_GREEN : 0u);
            uint32_t db = ((1u << NB) - 1u) & ~bled;
            db = (db & ~play) | (db & play ? LED_PLAY_GREEN : 0u);
            plat_lights(b, kled, db, dkeys, 2);
        }
    }
}

void app_frame(void)
{
    input();
    /* Redraw while playing (playhead), spoke grow/retract, or poly morph. */
    if (ui.redraw || z_playing() || spoke_animating() || poly_animating()) {
        draw();
        ui.redraw = 0;
    }
}

void app_input_only(void) { input(); }

int app_expect(const char *what, int *got)
{
    int v = cur_voice();
    if (!what || !got) return 0;
    if (!strcmp(what, "bpm")) { *got = z_bpm(); return 1; }
    if (!strcmp(what, "voice")) { *got = set.voice; return 1; }
    if (!strcmp(what, "engine")) { *got = set.engine; return 1; }
    if (!strcmp(what, "ntracks")) { *got = set.n_tracks; return 1; }
    if (!strcmp(what, "track")) { *got = set.cur_track; return 1; }
    if (!strcmp(what, "playing")) { *got = z_playing(); return 1; }
    if (!strcmp(what, "dirty")) { *got = set_dirty; return 1; }
    if (!strcmp(what, "mode")) { *got = set.mode; return 1; }
    if (!strcmp(what, "k")) { *got = set.k[v]; return 1; }
    if (!strcmp(what, "n")) { *got = set.n[v]; return 1; }
    if (!strcmp(what, "rot")) { *got = set.rot[v]; return 1; }
    if (!strcmp(what, "step")) { *got = z_lane_current_step(v); return 1; }
    if (!strcmp(what, "page")) { *got = step_page_now(); return 1; }
    if (!strcmp(what, "edit")) { *got = (ui.panel == PANEL_EDIT); return 1; }
    if (!strcmp(what, "panel")) { *got = ui.panel; return 1; }
    if (!strcmp(what, "trig")) { *got = (ui.panel == PANEL_TRIG); return 1; }
    if (!strcmp(what, "plocks")) { *got = plock_count_track(v); return 1; }
    if (!strcmp(what, "plock0")) { *got = plock_count_step(v, 0); return 1; }
    if (!strcmp(what, "tstep")) { *got = (int)ui.trig_step; return 1; }
    if (!strcmp(what, "note")) {
        int s = (int)ui.trig_step;
        if (s < 0 || s >= Z_MAX_STEPS) s = 0;
        *got = (int)set.step_note[v][s];
        return 1;
    }
    if (!strcmp(what, "ppage")) { *got = ui.param_page; return 1; }
    if (!strcmp(what, "pcnt")) { *got = z_param_count(v); return 1; }
    if (!strcmp(what, "fcut")) { *got = z_filt_get(v, Z_FILT_CUT); return 1; }
    if (!strcmp(what, "fres")) { *got = z_filt_get(v, Z_FILT_RES); return 1; }
    if (!strcmp(what, "fmode")) { *got = z_filt_get(v, Z_FILT_MODE); return 1; }
    if (!strcmp(what, "edest")) { *got = ui.env_dest; return 1; }
    if (!strcmp(what, "atk")) { *got = z_adsr_get(v, (int)ui.env_dest, Z_ADSR_A); return 1; }
    if (!strcmp(what, "dcy")) { *got = z_adsr_get(v, (int)ui.env_dest, Z_ADSR_D); return 1; }
    if (!strcmp(what, "sus")) { *got = z_adsr_get(v, (int)ui.env_dest, Z_ADSR_S); return 1; }
    if (!strcmp(what, "rel")) { *got = z_adsr_get(v, (int)ui.env_dest, Z_ADSR_R); return 1; }
    if (!strcmp(what, "lrate")) { *got = set.lfo_rate[v]; return 1; }
    if (!strcmp(what, "ldepth")) { *got = set.lfo_depth[v]; return 1; }
    if (!strcmp(what, "p0")) {
        int idx = (int)ui.param_page * 4;
        *got = (idx < z_param_count(v)) ? z_param_get(v, idx) : 0;
        return 1;
    }
    return 0;
}
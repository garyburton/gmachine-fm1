/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Gary Burton */
/* Gmachine: Euclidean drum machine on fm1-base.
 * PLAY run/stop · SELECT BPM (or EDIT param page) · SEQ Euclidean geometry
 * ENV = Analogue · LFO = FM · EDIT = sound params (K1–K4, SELECT pages)
 * Black keys = drum voice · whites = step bank / audition
 * SEQ: K1=k · K2=n · K3=rot · K4=swing · PRESET unused for steps */
#include "fastmath.h"
#include "gm_core.c"
#include "euclid.c"
#include "touch.h"

#define SET_MAGIC 0x474D3033u /* GM03 — engine + black-key voice select */
enum { ENGINE_ANA = 0, ENGINE_FM = 1 };
typedef struct {
    uint32_t magic;
    int16_t bpm;
    int8_t swing;
    int8_t voice;           /* Z_* drum voice for track 1 */
    uint8_t mode;           /* LIVE or SEQ */
    uint8_t engine;         /* ENGINE_ANA or ENGINE_FM */
    uint32_t pat[Z_NVOICE];
    uint8_t k[Z_NVOICE], n[Z_NVOICE], rot[Z_NVOICE], euc[Z_NVOICE];
    int16_t params[Z_NVOICE][Z_PARAM_MAX];
} settings_t;

static settings_t set;
static uint8_t set_dirty;

enum { MODE_LIVE = 0, MODE_SEQ = 1 };

/* Strong cyan from Claude UI ref (same shot as pink #FAB2EB).
 * Pale #B8E8F8 collapses to near-white in RGB565 — use saturated cyan. */
#define UI_INK   RGB(103, 232, 249)  /* #67E8F9 */
#define UI_PLAY  RGB(165, 243, 252)  /* lighter cyan playhead */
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
    uint8_t editing;        /* 1 = sound-edit screen for cur_voice */
    uint8_t param_page;     /* 4 params per page; SELECT encoder */
    char msg[2][24];
    uint32_t msg_until;
} ui;

static float gain_now;
static volatile uint16_t pend_mask;
static volatile uint8_t pend_vel[Z_NVOICE];

static void mark_dirty(void);
static void settings_capture(void);
/* app_say is provided below; declare for select_voice */
void app_say(const char *a, const char *b);

static void queue_pend(int voice, float vel)
{
    int v = (int)(vel * 127.0f + 0.5f);
    if (voice < 0 || voice >= Z_NVOICE) return;
    if (v < 1) v = 1;
    if (v > 127) v = 127;
    pend_vel[voice] = (uint8_t)v;
    pend_mask |= (uint16_t)(1u << voice);
}

/* Track-1 voice: black keys left→right follow Z_DISPLAY_ORDER (10 voices). */
static int cur_voice(void)
{
    int v = set.voice;
    if (v < 0 || v >= Z_NVOICE) return Z_KICK;
    return v;
}

static int black_index(int key)
{
    static const uint8_t BK[11] = PLAT_BLACK_KEYS;
    int i;
    for (i = 0; i < 11; i++)
        if ((int)BK[i] == key) return i;
    return -1;
}

static const char *voice_say(int v)
{
    static const char *shortn[Z_NVOICE] = {
        "KICK", "TOM L", "SNARE", "TOM M", "CH",
        "TOM H", "OH", "CRASH", "CLAP", "RIDE"
    };
    if (v < 0 || v >= Z_NVOICE) return "?";
    return shortn[v];
}

static void arm_seq_voice(int v)
{
    int i;
    z_lane_t L;
    if (v < 0 || v >= Z_NVOICE) v = Z_KICK;
    for (i = 0; i < Z_NVOICE; i++) {
        z_lane_get(i, &L);
        L.seq_on = (i == v) ? 1 : 0;
        z_lane_set(i, &L);
    }
    set.voice = (int8_t)v;
}

/* Black key: assign this sound to track 1. Pattern + playhead follow. */
static void select_voice(int v)
{
    int old;
    if (v < 0 || v >= Z_NVOICE) return;
    old = cur_voice();
    if (v != old) {
        settings_capture(); /* sync set.pat/k/n from core before move */
        z_lane_retarget(old, v);
        set.k[v] = set.k[old];
        set.n[v] = set.n[old];
        set.rot[v] = set.rot[old];
        set.euc[v] = set.euc[old];
        set.pat[v] = set.pat[old];
        set.voice = (int8_t)v;
    } else {
        arm_seq_voice(v);
    }
    settings_capture();
    mark_dirty();
    ui.param_page = 0;
    app_say(set.engine == ENGINE_FM ? "FM" : "ANA", voice_say(v));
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
    for (v = 0; v < Z_NVOICE; v++) {
        z_lane_t L;
        z_lane_get(v, &L);
        set.k[v] = L.k; set.n[v] = L.n; set.rot[v] = L.rotation; set.euc[v] = L.euclidean;
        set.pat[v] = z_pattern()[v];
        for (i = 0; i < Z_PARAM_MAX; i++)
            set.params[v][i] = (int16_t)z_param_get(v, i);
    }
    set.bpm = (int16_t)z_bpm();
    set.swing = (int8_t)z_swing();
    /* voice + engine are UI state — leave them */
}

static void settings_defaults(void)
{
    int v, i;
    set.magic = SET_MAGIC;
    set.bpm = 120; set.swing = 0; set.voice = Z_KICK; set.mode = MODE_SEQ;
    set.engine = ENGINE_ANA;
    for (v = 0; v < Z_NVOICE; v++) {
        z_lane_t L;
        z_lane_get(v, &L);
        set.k[v] = L.k; set.n[v] = L.n; set.rot[v] = L.rotation; set.euc[v] = L.euclidean;
        set.pat[v] = z_pattern()[v];
        for (i = 0; i < Z_PARAM_MAX; i++)
            set.params[v][i] = (int16_t)z_param_get(v, i);
    }
}

static void settings_apply(void)
{
    int v, i;
    uint32_t words[Z_NVOICE];
    z_set_bpm(set.bpm);
    z_set_swing(set.swing);
    if (set.voice < 0 || set.voice >= Z_NVOICE) set.voice = Z_KICK;
    if (set.engine > ENGINE_FM) set.engine = ENGINE_ANA;
    z_set_engine(set.engine);
    for (v = 0; v < Z_NVOICE; v++) words[v] = set.pat[v];
    z_pattern_set(words);
    for (v = 0; v < Z_NVOICE; v++) {
        if (set.euc[v])
            z_lane_set_euclid(v, set.k[v], set.n[v], set.rot[v]);
        for (i = 0; i < z_param_count(v); i++)
            z_param_set(v, i, set.params[v][i]);
    }
    arm_seq_voice(set.voice);
}

static void settings_load(void)
{
    settings_t tmp;
    if (plat_store_load(OBJ_SETTINGS, &tmp, sizeof tmp) == (int)sizeof tmp
        && tmp.magic == SET_MAGIC
        && tmp.bpm >= Z_BPM_MIN && tmp.bpm <= Z_BPM_MAX
        && tmp.swing >= 0 && tmp.swing <= 50
        && tmp.mode <= MODE_SEQ) {
        set = tmp;
        if (set.voice < 0 || set.voice >= Z_NVOICE) set.voice = Z_KICK;
        if (set.engine > ENGINE_FM) set.engine = ENGINE_ANA;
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
    for (i = 0; i < (uint32_t)Z_NVOICE; i++) {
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
#ifdef PLAT_HOST
    z_init(44100.0f, 0x5EEDu);
#else
    z_init(44117.65f, 0x5EEDu);
#endif
    settings_load();
}

void app_ui_init(void) { ui.redraw = 1; }

static void mark_dirty(void) { set_dirty = 1; ui.redraw = 1; }

static int clampi(int x, int lo, int hi)
{
    if (x < lo) return lo;
    if (x > hi) return hi;
    return x;
}

/* Full-screen Euclidean geometry (240×240). Dot radius ≤5 → keep R≤114. */
#define EU_CX 120
#define EU_CY 120
#define EU_R  110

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

static void draw_euclid_geometry(int n, uint32_t mask, int cur)
{
    int i, prev = -1, first = -1;
    int32_t x0, y0, x1, y1;
    /* Pink accent #FAB2EB; playhead / chrome use light blue #B8E8F8. */
    uint16_t ring = RGB(50, 45, 55), hit = UI_PINK, idle = RGB(70, 65, 75);
    uint16_t play = UI_PLAY, poly = UI_PINK;
    uint16_t startc = RGB(255, 150, 220);

    /* faint ring */
    for (i = 0; i < 128; i++) {
        float a = (float)i / 128.0f * 6.2831853f;
        cv_pset((int32_t)((float)EU_CX + (float)EU_R * fm_cosf(a) + 0.5f),
                (int32_t)((float)EU_CY + (float)EU_R * fm_sinf(a) + 0.5f), ring);
    }

    /* polygon through active hits (circle order) */
    for (i = 0; i < n; i++) {
        if (!(mask & (1u << i))) continue;
        eu_pos(i, n, &x1, &y1);
        if (prev >= 0) {
            eu_pos(prev, n, &x0, &y0);
            cv_line(x0, y0, x1, y1, poly);
        } else {
            first = i;
        }
        prev = i;
    }
    if (first >= 0 && prev >= 0 && first != prev) {
        eu_pos(prev, n, &x0, &y0);
        eu_pos(first, n, &x1, &y1);
        cv_line(x0, y0, x1, y1, poly);
    }

    for (i = 0; i < n; i++) {
        int on = (mask & (1u << i)) != 0;
        int is_cur = (cur == i);
        int is_start = (i == 0);
        int rad;
        uint16_t col;
        eu_pos(i, n, &x0, &y0);
        if (is_start)
            rad = is_cur ? 7 : 6;           /* step 0 larger = track start */
        else if (is_cur)
            rad = 5;
        else if (on)
            rad = 4;
        else
            rad = 3;
        if (is_cur)
            col = play;
        else if (is_start)
            col = on ? startc : RGB(120, 90, 110);
        else if (on)
            col = hit;
        else
            col = idle;
        draw_dot(x0, y0, rad, col);
    }
}

static void draw_edit(void)
{
    char t[32];
    int v = cur_voice();
    int cnt = z_param_count(v);
    int pages = (cnt + 3) / 4;
    int j;
    uint32_t now = plat_ms();
    static const char *const KLAB[4] = { "K1", "K2", "K3", "K4" };

    if (pages < 1) pages = 1;
    if ((int)ui.param_page >= pages) ui.param_page = (uint8_t)(pages - 1);

    cv_begin(240, 240, UI_BG);
    cv_text(8, 6, &FONT_B, voice_say(v), UI_INK);
    {
        char hdr[28] = "";
        text_cat(hdr, set.engine == ENGINE_FM ? "FM " : "ANA ");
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
        int idx = (int)ui.param_page * 4 + j;
        int32_t x = 6 + (j % 2) * 116;
        int32_t y = 44 + (j / 2) * 90;
        cv_rect(x, y, 112, 82, UI_INK);
        cv_rect(x + 1, y + 1, 110, 80, UI_CARD);
        cv_text(x + 6, y + 62, &FONT_XS, KLAB[j], UI_MUTED);
        if (idx < cnt) {
            const z_param_def_t *d = z_param_def(v, idx);
            int val = z_param_get(v, idx);
            int span = d->max - d->min;
            int32_t bw = span > 0 ? (int32_t)(100 * (val - d->min) / span) : 0;
            if (bw < 0) bw = 0;
            if (bw > 100) bw = 100;
            cv_text(x + 6, y + 6, &FONT_XS, d->name, UI_MUTED);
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

static void draw(void)
{
    char t[32];
    int v = cur_voice(), step = z_lane_current_step(v);
    int n = set.n[v] ? set.n[v] : 16;
    uint32_t now = plat_ms();
    uint32_t mask = z_lane_mask(v);
    uint16_t bg = UI_BG, ink = UI_INK;
    uint16_t accent = UI_PINK, muted = UI_MUTED;

    if (ui.editing) {
        draw_edit();
        return;
    }

    if (set.mode == MODE_SEQ) {
        /* Full-screen geometry; track # top-right, length bottom-right. */
        int32_t lx;
        cv_begin(240, 240, bg);
        draw_euclid_geometry(n, mask, z_playing() ? step : -1);
        cv_text(224, 4, &FONT_B, "1", ink);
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
    cv_text(8, 8, &FONT_B, "LIVE", ink);
    cv_text(8, 32, &FONT_XS, set.engine == ENGINE_FM ? "Engine FM" : "Engine ANA", muted);
    cv_text(8, 48, &FONT_XS, voice_say(v), accent);
    cv_text(8, 64, &FONT_XS, "Black=voice  EDIT=params", muted);
    {
        char line[40] = "E(";
        int_text(set.k[v], t); text_cat(line, t); text_cat(line, ",");
        int_text(n, t); text_cat(line, t); text_cat(line, ") rot ");
        int_text(set.rot[v], t); text_cat(line, t);
        cv_text(8, 96, &FONT_B, line, accent);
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
    arm_seq_voice(v);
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
            ui.vel[k] = (uint8_t)vel;
            ui.last_key = (int32_t)k;
            if (bi >= 0 && bi < Z_NVOICE) {
                /* While playing: silent retarget only — no pad audition. */
                select_voice(Z_DISPLAY_ORDER[bi]);
                v = cur_voice();
                if (!z_playing())
                    queue_pend(v, (float)vel / 127.0f);
            } else {
                queue_pend(v, (float)vel / 127.0f);
            }
            ui.redraw = 1;
        }
    }

    for (k = 0; k < NB; k++) {
        uint32_t bit = 1u << k;
        if (!(btn & bit) || (ui.btn & bit)) continue;
        switch ((int)k) {
        case B_PLAY: {
            int on = !z_playing();
            z_set_playing(on);
            app_say(on ? "PLAYING" : "STOPPED", "");
            break;
        }
        case B_SEQ:
            ui.editing = 0;
            set.mode = set.mode == MODE_LIVE ? MODE_SEQ : MODE_LIVE;
            mark_dirty();
            app_say(set.mode == MODE_SEQ ? "SEQ" : "LIVE", voice_say(cur_voice()));
            break;
        case B_ENV:
            set.engine = ENGINE_ANA;
            z_set_engine(ENGINE_ANA);
            mark_dirty();
            app_say("ANA", voice_say(cur_voice()));
            break;
        case B_LFO:
            set.engine = ENGINE_FM;
            z_set_engine(ENGINE_FM);
            mark_dirty();
            app_say("FM", voice_say(cur_voice()));
            break;
        case B_GLO:
            z_clear();
            z_lane_set_euclid(v, 0, set.n[v] ? set.n[v] : 16, 0);
            arm_seq_voice(v);
            settings_capture();
            mark_dirty();
            app_say("CLEAR", voice_say(v));
            break;
        case B_EDIT:
            ui.editing = ui.editing ? 0u : 1u;
            if (ui.editing) {
                int pages = (z_param_count(cur_voice()) + 3) / 4;
                if (pages < 1) pages = 1;
                if ((int)ui.param_page >= pages)
                    ui.param_page = (uint8_t)(pages - 1);
                app_say("EDIT", voice_say(cur_voice()));
            } else {
                app_say(set.mode == MODE_SEQ ? "SEQ" : "LIVE", voice_say(cur_voice()));
            }
            ui.redraw = 1;
            break;
        case B_OCTDN:
            if (set.mode == MODE_SEQ && !z_playing()) {
                int n = set.n[v] ? set.n[v] : 16;
                if (n > 16) {
                    ui.step_page = 0;
                    app_say("PAGE", "1");
                    ui.redraw = 1;
                }
            }
            break;
        case B_OCTUP:
            if (set.mode == MODE_SEQ && !z_playing()) {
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
        if (ui.editing) {
            if ((int)k == EN_SELECT) {
                int pages = (z_param_count(v) + 3) / 4;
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
                int slot = (int)k - EN_K1; /* 0..3 */
                int idx = (int)ui.param_page * 4 + slot;
                if (idx >= 0 && idx < z_param_count(v)) {
                    const z_param_def_t *d = z_param_def(v, idx);
                    int step = (d->max - d->min > 60) ? 2 : 1;
                    int nv = clampi(z_param_get(v, idx) + (int)e * step, d->min, d->max);
                    if (nv != z_param_get(v, idx)) {
                        z_param_set(v, idx, nv);
                        settings_capture();
                        mark_dirty();
                        /* Audition only when stopped; while playing just reshape. */
                        if (!z_playing())
                            queue_pend(v, 0.9f);
                        else
                            ui.redraw = 1;
                        if (!z_playing())
                            app_say(d->name, "");
                    }
                }
            }
            /* PRESET / ALGO ignored while editing */
            continue;
        }
        switch ((int)k) {
        case EN_SELECT: {
            int bpm = clampi(z_bpm() + (int)e, Z_BPM_MIN, Z_BPM_MAX);
            z_set_bpm(bpm); set.bpm = (int16_t)bpm; mark_dirty();
            break;
        }
        case EN_ALGO:
            app_say("TRACK", "1");
            break;
        case EN_PRESET:
            /* No longer drives Euclid steps — reserved. */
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
            int nn = set.n[v] ? set.n[v] : 16;
            int r = ((int)set.rot[v] + (int)e) % nn;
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
        int vi, bi;
        if (set.engine == ENGINE_FM)
            bled |= 1u << B_LFO;
        else
            bled |= 1u << B_ENV;
        if (ui.editing)
            bled |= 1u << B_EDIT;
        if (set.mode == MODE_SEQ && (set.n[cur_voice()] ? set.n[cur_voice()] : 16) > 16) {
            if (step_page_now() == 1)
                bled |= 1u << B_OCTUP;
            else
                bled |= 1u << B_OCTDN;
        }
        vi = cur_voice();
        for (bi = 0; bi < Z_NVOICE; bi++) {
            if (Z_DISPLAY_ORDER[bi] == (uint8_t)vi) {
                vled = 1u << BK[bi];
                break;
            }
        }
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
    if (ui.redraw || z_playing()) {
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
    if (!strcmp(what, "playing")) { *got = z_playing(); return 1; }
    if (!strcmp(what, "dirty")) { *got = set_dirty; return 1; }
    if (!strcmp(what, "mode")) { *got = set.mode; return 1; }
    if (!strcmp(what, "k")) { *got = set.k[v]; return 1; }
    if (!strcmp(what, "n")) { *got = set.n[v]; return 1; }
    if (!strcmp(what, "rot")) { *got = set.rot[v]; return 1; }
    if (!strcmp(what, "step")) { *got = z_lane_current_step(v); return 1; }
    if (!strcmp(what, "page")) { *got = step_page_now(); return 1; }
    if (!strcmp(what, "edit")) { *got = ui.editing; return 1; }
    if (!strcmp(what, "ppage")) { *got = ui.param_page; return 1; }
    if (!strcmp(what, "p0")) {
        int idx = (int)ui.param_page * 4;
        *got = (idx < z_param_count(v)) ? z_param_get(v, idx) : 0;
        return 1;
    }
    return 0;
}

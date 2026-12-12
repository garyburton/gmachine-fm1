/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Gary Burton */
/* Gmachine: Euclidean drum machine on fm1-base.
 * PLAY run/stop · SELECT BPM · ALGO voice · PRESET/K1 k · K2 n · K3 rot · K4 swing
 * SEQ LIVE↔GRID · EDIT re-roll Euclid · GLO clear · SAVE store · keys pads/steps */
#include "fastmath.h"
#include "gm_core.c"
#include "euclid.c"
#include "touch.h"

#define SET_MAGIC 0x474D3031u /* GM01 */
typedef struct {
    uint32_t magic;
    int16_t bpm;
    int8_t swing;
    int8_t voice;
    uint8_t mode;
    uint8_t rsv;
    uint16_t pat[Z_NVOICE];
    uint8_t k[Z_NVOICE], n[Z_NVOICE], rot[Z_NVOICE], euc[Z_NVOICE];
    int16_t params[Z_NVOICE][Z_PARAM_MAX];
} settings_t;

static settings_t set;
static uint8_t set_dirty;

enum { MODE_LIVE = 0, MODE_GRID = 1 };

static struct {
    uint32_t keys, btn;
    uint8_t vel[NKEYS];
    int32_t last_key;
    uint8_t redraw;
    char msg[2][24];
    uint32_t msg_until;
} ui;

static float gain_now;
static volatile uint16_t pend_mask;
static volatile uint8_t pend_vel[Z_NVOICE];

static void queue_pend(int voice, float vel)
{
    int v = (int)(vel * 127.0f + 0.5f);
    if (v < 1) v = 1;
    if (v > 127) v = 127;
    pend_vel[voice] = (uint8_t)v;
    pend_mask |= (uint16_t)(1u << voice);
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
}

static void settings_defaults(void)
{
    int v, i;
    set.magic = SET_MAGIC;
    set.bpm = 120; set.swing = 0; set.voice = 0; set.mode = MODE_LIVE;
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
    uint16_t words[Z_NVOICE];
    z_set_bpm(set.bpm);
    z_set_swing(set.swing);
    for (v = 0; v < Z_NVOICE; v++) words[v] = set.pat[v];
    z_pattern_set(words);
    for (v = 0; v < Z_NVOICE; v++) {
        if (set.euc[v])
            z_lane_set_euclid(v, set.k[v], set.n[v], set.rot[v]);
        for (i = 0; i < z_param_count(v); i++)
            z_param_set(v, i, set.params[v][i]);
    }
}

static void settings_load(void)
{
    settings_t tmp;
    if (plat_store_load(OBJ_SETTINGS, &tmp, sizeof tmp) == (int)sizeof tmp
        && tmp.magic == SET_MAGIC
        && tmp.bpm >= Z_BPM_MIN && tmp.bpm <= Z_BPM_MAX
        && tmp.swing >= 0 && tmp.swing <= 50
        && tmp.voice >= 0 && tmp.voice < Z_NVOICE
        && tmp.mode <= MODE_GRID) {
        set = tmp;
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
    set.voice = set.voice; /* already in set from UI */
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
        if ((st & 0xF0u) == 0x90u && d2) {
            int voice = -1;
            switch (d1) {
            case 36: voice = Z_KICK; break;
            case 38: case 40: voice = Z_SNARE; break;
            case 42: voice = Z_CLOSED_HAT; break;
            case 46: voice = Z_OPEN_HAT; break;
            case 45: voice = Z_TOM2; break;
            case 48: voice = Z_TOM1; break;
            case 50: voice = Z_TOM3; break;
            case 49: voice = Z_CRASH; break;
            case 51: voice = Z_RIDE; break;
            case 39: voice = Z_EXTRA1; break;
            default: break;
            }
            if (voice >= 0) queue_pend(voice, (float)d2 / 127.0f);
        }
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
    if (mask) {
        int v;
        for (v = 0; v < Z_NVOICE; v++)
            if (mask & (uint16_t)(1u << v))
                z_trigger(v, (float)pend_vel[v] / 127.0f);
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

static void draw(void)
{
    char t[32];
    int v = set.voice, s, step = z_current_step();
    uint32_t now = plat_ms();
    const uint16_t *pat = z_pattern();
    uint16_t bg = RGB(20, 24, 28), ink = RGB(220, 230, 220);
    uint16_t accent = RGB(255, 200, 80), hi = RGB(60, 200, 140);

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
    cv_text(40, 24, &FONT_XS, "BPM", RGB(140, 150, 160));
    cv_blit(0, 0);

    cv_begin(240, 200, bg);
    cv_text(8, 4, &FONT_B, Z_VOICE_NAMES[v], ink);
    cv_text(140, 6, &FONT_XS, set.mode == MODE_GRID ? "GRID" : "LIVE",
            RGB(180, 220, 255));
    if (z_playing()) {
        char st[12] = "STEP ";
        int_text(step + 1, t);
        text_cat(st, t);
        cv_text(140, 22, &FONT_XS, st, RGB(80, 255, 120));
    } else {
        cv_text(140, 22, &FONT_XS, "STOP", RGB(120, 120, 120));
    }
    {
        char line[40] = "E(";
        int_text(set.k[v], t); text_cat(line, t); text_cat(line, ",");
        int_text(set.n[v], t); text_cat(line, t); text_cat(line, ") rot ");
        int_text(set.rot[v], t); text_cat(line, t); text_cat(line, " sw ");
        int_text(z_swing(), t); text_cat(line, t);
        cv_text(8, 22, &FONT_XS, line, RGB(160, 200, 160));
    }
    for (s = 0; s < Z_STEPS; s++) {
        int on = (pat[v] & (uint16_t)(1u << s)) != 0;
        int cur = z_playing() && step == s;
        uint16_t col = cur ? RGB(255, 255, 100) : on ? hi : RGB(40, 48, 56);
        int32_t x = 8 + (s % 8) * 28;
        int32_t y = 48 + (s / 8) * 28;
        cv_rect(x, y, 24, 24, col);
    }
    cv_text(8, 120, &FONT_XS, "PLAY SEL=bpm ALGO=voice", RGB(140, 150, 160));
    cv_text(8, 136, &FONT_XS, "K1=k K2=n K3=rot K4=sw", RGB(140, 150, 160));
    cv_text(8, 152, &FONT_XS, "SEQ LIVE/GRID  EDIT euclid", RGB(140, 150, 160));
    cv_blit(0, 40);
}

static int clampi(int x, int lo, int hi)
{
    if (x < lo) return lo;
    if (x > hi) return hi;
    return x;
}

static void input(void)
{
    static const uint8_t WK[16] = PLAT_WHITE_KEYS;
    uint32_t keys, btn = plat_buttons(), k;
    int32_t e;

    touch_poll();
    keys = touch_keys();
    for (k = 0; k < NKEYS; k++) {
        uint32_t bit = 1u << k;
        if ((keys & bit) && !(ui.keys & bit)) {
            uint32_t vel = touch_vel(k);
            ui.vel[k] = (uint8_t)vel;
            ui.last_key = (int32_t)k;
            if (set.mode == MODE_GRID) {
                int s;
                for (s = 0; s < 16; s++) {
                    if (WK[s] == k) {
                        z_toggle(set.voice, s);
                        settings_capture();
                        mark_dirty();
                        break;
                    }
                }
            } else if (k < (uint32_t)Z_NVOICE) {
                queue_pend((int)k, (float)vel / 127.0f);
                set.voice = (int8_t)k;
                ui.redraw = 1;
            }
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
            set.mode = set.mode == MODE_LIVE ? MODE_GRID : MODE_LIVE;
            mark_dirty();
            app_say(set.mode == MODE_GRID ? "GRID" : "LIVE", "");
            break;
        case B_GLO:
            z_clear();
            settings_capture();
            mark_dirty();
            app_say("CLEAR", "");
            break;
        case B_EDIT: {
            int vv = set.voice;
            uint8_t kk = (uint8_t)(1 + (vv * 3 + z_bpm()) % 8);
            z_lane_set_euclid(vv, kk, 16, (uint8_t)((vv * 2) % 16));
            settings_capture();
            mark_dirty();
            app_say("EUCLID", Z_VOICE_NAMES[vv]);
            break;
        }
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
        switch ((int)k) {
        case EN_SELECT: {
            int bpm = clampi(z_bpm() + (int)e, Z_BPM_MIN, Z_BPM_MAX);
            z_set_bpm(bpm); set.bpm = (int16_t)bpm; mark_dirty();
            break;
        }
        case EN_ALGO: {
            int nv = set.voice + (int)e;
            nv = ((nv % Z_NVOICE) + Z_NVOICE) % Z_NVOICE;
            set.voice = (int8_t)nv; mark_dirty();
            break;
        }
        case EN_PRESET:
        case EN_K1: {
            int vv = set.voice;
            int kk = clampi((int)set.k[vv] + (int)e, 0, (int)set.n[vv]);
            z_lane_set_euclid(vv, (uint8_t)kk, set.n[vv], set.rot[vv]);
            settings_capture(); mark_dirty();
            break;
        }
        case EN_K2: {
            int vv = set.voice;
            int n = clampi((int)set.n[vv] + (int)e, 1, Z_STEPS);
            if ((int)set.k[vv] > n) set.k[vv] = (uint8_t)n;
            z_lane_set_euclid(vv, set.k[vv], (uint8_t)n, set.rot[vv]);
            settings_capture(); mark_dirty();
            break;
        }
        case EN_K3: {
            int vv = set.voice;
            int n = set.n[vv] ? set.n[vv] : 16;
            int r = ((int)set.rot[vv] + (int)e) % n;
            if (r < 0) r += n;
            z_lane_set_euclid(vv, set.k[vv], set.n[vv], (uint8_t)r);
            settings_capture(); mark_dirty();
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
    plat_leds(btn | (set_dirty ? 1u << B_SAVE : 0u), keys);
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
    if (!what || !got) return 0;
    if (!strcmp(what, "bpm")) { *got = z_bpm(); return 1; }
    if (!strcmp(what, "voice")) { *got = set.voice; return 1; }
    if (!strcmp(what, "playing")) { *got = z_playing(); return 1; }
    if (!strcmp(what, "dirty")) { *got = set_dirty; return 1; }
    if (!strcmp(what, "mode")) { *got = set.mode; return 1; }
    return 0;
}

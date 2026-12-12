/* Host unit tests for gmachine core (Euclidean + kick track sequencer). */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "euclid.h"
#include "gm_core.h"

static int fails;

static void expect(int cond, const char *msg)
{
    if (!cond) {
        printf("FAIL: %s\n", msg);
        fails++;
    }
}

static void test_euclid_golden(void)
{
    static const struct { int k, n; const char *s; } G[] = {
        {1,4,"1000"},{2,4,"1010"},{3,8,"10010010"},{4,16,"1000100010001000"},
        {5,16,"1001001001001000"},{3,16,"1000010000100000"},{7,16,"1001010100101010"},
        {2,5,"10100"},{3,5,"10101"},{4,5,"10111"},{5,8,"10110110"},{6,8,"10111011"},
        {7,8,"10111111"},{1,8,"10000000"},{8,8,"11111111"},{9,16,"1011010101101010"},
        {11,16,"1011011011011011"},{13,16,"1011110111101111"},{2,3,"101"},
        {1,16,"1000000000000000"},{16,16,"1111111111111111"},{0,8,"00000000"},
    };
    size_t i;
    for (i = 0; i < sizeof G / sizeof G[0]; i++) {
        uint32_t mask = 0xFFFFFFFFu;
        char buf[40];
        int s, n = G[i].n;
        expect(eu_pattern(&mask, (uint8_t)n, (uint8_t)G[i].k, 0) == 0, "eu_pattern ok");
        for (s = 0; s < n; s++)
            buf[s] = (mask & (1u << s)) ? '1' : '0';
        buf[n] = 0;
        if (strcmp(buf, G[i].s) != 0) {
            printf("FAIL: E(%d,%d) got %s want %s\n", G[i].k, G[i].n, buf, G[i].s);
            fails++;
        }
    }
}

static void test_rotation(void)
{
    uint32_t base = 0, rot = 0;
    eu_pattern(&base, 16, 4, 0);
    eu_pattern(&rot, 16, 4, 4);
    {
        uint32_t expect_m = 0;
        int s;
        for (s = 0; s < 16; s++)
            if (base & (1u << ((s + 4) % 16)))
                expect_m |= 1u << s;
        expect(rot == expect_m, "rotation left-4 of E(4,16)");
    }
}

static void test_lanes_and_render(void)
{
    float peak = 0.0f;
    int i;
    z_init(44100.0f, 1u);
    expect(z_lane_step_hit(Z_KICK, 0) == 1, "kick hits step 0");
    expect(z_lane_step_hit(Z_KICK, 4) == 1, "kick hits step 4");
    expect(z_lane_step_hit(Z_KICK, 1) == 0, "kick misses step 1");
    expect(z_lane_step_hit(Z_SNARE, 0) == 0, "snare not sequenced by default");

    z_trigger(Z_KICK, 1.0f);
    for (i = 0; i < 2205; i++) {
        float s = z_render_one();
        float a = s < 0 ? -s : s;
        if (a > peak) peak = a;
    }
    expect(peak > 0.05f, "kick peak > 0.05 within 50ms");

    /* FM engine kick should also speak */
    {
        float fm_peak = 0.0f;
        z_silence();
        z_set_engine(Z_ENGINE_FM);
        expect(z_engine() == Z_ENGINE_FM, "engine FM");
        z_trigger(Z_KICK, 1.0f);
        for (i = 0; i < 2205; i++) {
            float s = z_render_one();
            float a = s < 0 ? -s : s;
            if (a > fm_peak) fm_peak = a;
        }
        expect(fm_peak > 0.05f, "FM kick peak > 0.05");
        z_set_engine(Z_ENGINE_ANA);
    }

    z_silence();
    for (i = 0; i < 88200; i++) {
        float s = z_render_one();
        expect(isfinite(s), "finite after silence");
        if (!isfinite(s)) break;
    }
    expect(z_voice_env(Z_KICK) < 1e-3f, "kick env decayed");
}

static void test_sequencer(void)
{
    int i, hits = 0;
    float step = 44100.0f * 60.0f / 120.0f / 4.0f;
    z_init(44100.0f, 2u);
    z_set_bpm(120);
    z_set_playing(1);
    for (i = 0; i < (int)(step * 7.0f + 100.0f); i++)
        z_render_one();
    expect(z_current_step() == 7, "after 8 fires current_step==7");
    z_set_playing(0);
    expect(z_current_step() == -1, "stop clears step");

    z_init(44100.0f, 3u);
    z_set_bpm(120);
    z_set_playing(1);
    for (i = 0; i < (int)(step * 15.0f + 100.0f); i++) {
        int prev = z_current_step();
        z_render_one();
        if (z_current_step() != prev && z_current_step() >= 0) {
            if (z_lane_step_hit(Z_KICK, z_current_step()))
                hits++;
        }
    }
    expect(hits == 4, "E(4,16) fires 4 kicks per 16 ticks");
}

static void test_independent_length(void)
{
    /* E(2,5)=10100 — over 10 free-running 16ths: hits on ticks 0,2,5,7 → 4 */
    int i, hits = 0;
    float step = 44100.0f * 60.0f / 120.0f / 4.0f;
    z_init(44100.0f, 4u);
    z_lane_set_euclid(Z_KICK, 2, 5, 0);
    {
        z_lane_t L;
        z_lane_get(Z_KICK, &L);
        L.seq_on = 1;
        z_lane_set(Z_KICK, &L);
    }
    expect(z_lane_step_hit(Z_KICK, 0) == 1, "E(2,5) step0");
    expect(z_lane_step_hit(Z_KICK, 1) == 0, "E(2,5) step1");
    expect(z_lane_step_hit(Z_KICK, 2) == 1, "E(2,5) step2");
    z_set_bpm(120);
    z_set_playing(1);
    for (i = 0; i < (int)(step * 9.0f + 100.0f); i++) {
        int prev = z_lane_current_step(Z_KICK);
        z_render_one();
        if (z_lane_current_step(Z_KICK) != prev && z_lane_current_step(Z_KICK) >= 0) {
            if (z_lane_step_hit(Z_KICK, z_lane_current_step(Z_KICK)))
                hits++;
        }
    }
    expect(hits == 4, "E(2,5) fires 4 kicks over 10 ticks (independent loop)");
    expect(z_global_tick() == 10, "global tick advanced 10");
}

static void test_retarget_keeps_pattern(void)
{
    z_lane_t L;
    z_init(44100.0f, 5u);
    z_lane_set_euclid(0, 4, 16, 0);
    z_lane_get(0, &L);
    L.seq_on = 1;
    z_lane_set(0, &L);
    expect(z_lane_step_hit(0, 0) == 1, "track0 has hit 0");
    expect(z_track_kind(0) == Z_KICK, "track0 starts kick");
    z_lane_retarget(Z_KICK, Z_SNARE); /* sets track0 kind=snare, keeps pattern */
    expect(z_track_kind(0) == Z_SNARE, "track0 kind snare");
    expect(z_lane_step_hit(0, 0) == 1, "pattern kept hit 0");
    expect(z_lane_step_hit(0, 4) == 1, "pattern kept hit 4");
    z_lane_get(0, &L);
    expect(L.seq_on == 1, "track0 still armed");
}


static void test_two_tracks_same_kind(void)
{
    z_lane_t L;
    z_init(44100.0f, 6u);
    z_track_set_kind(0, Z_KICK);
    z_track_set_kind(1, Z_KICK);
    z_lane_set_euclid(0, 4, 16, 0);
    z_lane_set_euclid(1, 2, 8, 0);
    z_lane_get(0, &L); L.seq_on = 1; z_lane_set(0, &L);
    z_lane_get(1, &L); L.seq_on = 1; z_lane_set(1, &L);
    expect(z_track_kind(0) == Z_KICK && z_track_kind(1) == Z_KICK, "both kick kind");
    expect(z_lane_step_hit(0, 0) == 1, "t0 hit");
    expect(z_lane_step_hit(1, 0) == 1, "t1 hit");
    expect(z_lane_step_hit(1, 4) == 1, "t1 E(2,8) step4");
}

/* ANA kick setup must key off kind, not track index — else only track0 thumps. */
static void test_dual_kick_body(void)
{
    float e0 = 0.0f, e1 = 0.0f;
    int i;
    z_init(44100.0f, 7u);
    z_track_set_kind(0, Z_KICK);
    z_track_set_kind(1, Z_KICK);
    z_track_reset_sound(0);
    z_track_reset_sound(1);
    z_silence();
    z_trigger(0, 0.9f);
    for (i = 0; i < 2000; i++) {
        float s = z_render_one();
        e0 += s * s;
    }
    z_silence();
    z_trigger(1, 0.9f);
    for (i = 0; i < 2000; i++) {
        float s = z_render_one();
        e1 += s * s;
    }
    expect(e0 > 5.0f, "track0 kick has body energy");
    expect(e1 > 5.0f, "track1 kick has body energy");
    expect(e1 > e0 * 0.4f && e1 < e0 * 2.5f, "dual kick energy similar");
}

static void test_determinism(void)
{
    float a[256], b[256];
    int i;
    z_init(44100.0f, 99u);
    z_trigger(Z_KICK, 0.8f);
    for (i = 0; i < 256; i++) a[i] = z_render_one();
    z_init(44100.0f, 99u);
    z_trigger(Z_KICK, 0.8f);
    for (i = 0; i < 256; i++) b[i] = z_render_one();
    for (i = 0; i < 256; i++)
        expect(a[i] == b[i], "deterministic kick render");
}

int main(void)
{
    fails = 0;
    test_euclid_golden();
    test_rotation();
    test_lanes_and_render();
    test_sequencer();
    test_independent_length();
    test_retarget_keeps_pattern();
    test_two_tracks_same_kind();
    test_dual_kick_body();
    test_determinism();
    if (fails) {
        printf("%d FAIL(S)\n", fails);
        return 1;
    }
    printf("PASS\n");
    return 0;
}
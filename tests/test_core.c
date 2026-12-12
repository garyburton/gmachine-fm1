/* Host unit tests for gmachine core (Euclidean + zoomy synth voices). */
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
    /* left-rotate by 4: bit s of rot = bit (s+4)%16 of base */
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
    expect(z_lane_step_hit(Z_SNARE, 4) == 1, "snare hits step 4 (rot 4)");
    expect(z_lane_step_hit(Z_CLOSED_HAT, 0) == 1, "chat hits step 0");
    expect(z_lane_step_hit(Z_CLOSED_HAT, 1) == 0, "chat misses step 1 for E(8,16)");

    z_trigger(Z_KICK, 1.0f);
    for (i = 0; i < 2205; i++) { /* 50 ms */
        float s = z_render_one();
        float a = s < 0 ? -s : s;
        if (a > peak) peak = a;
    }
    expect(peak > 0.05f, "kick peak > 0.05 within 50ms");

    z_silence();
    for (i = 0; i < 88200; i++) { /* 2 s */
        float s = z_render_one();
        expect(isfinite(s), "finite after silence");
        if (!isfinite(s)) break;
    }
    expect(z_voice_env(Z_KICK) < 1e-3f, "kick env decayed");
}

static void test_sequencer(void)
{
    int i, hits = 0;
    float step = 44100.0f * 60.0f / 120.0f / 4.0f; /* 5512.5 */
    /* First sample fires step 0 immediately; after N more step periods we
     * are on step N. Render just under 8 periods after the first fire. */
    z_init(44100.0f, 2u);
    z_set_bpm(120);
    z_set_playing(1);
    for (i = 0; i < (int)(step * 7.0f + 100.0f); i++)
        z_render_one();
    expect(z_current_step() == 7, "after 8 fires current_step==7");
    z_set_playing(0);
    expect(z_current_step() == -1, "stop clears step");

    /* count kick hits over exactly one bar (16 step fires: 0..15) */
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
    expect(hits == 4, "E(4,16) fires 4 kicks per bar");
}

static void test_determinism(void)
{
    float a[1024], b[1024];
    z_init(44100.0f, 42u);
    z_set_playing(1);
    z_render_samples(a, 1024);
    z_init(44100.0f, 42u);
    z_set_playing(1);
    z_render_samples(b, 1024);
    expect(memcmp(a, b, sizeof a) == 0, "identical seed → identical audio");
}

int main(void)
{
    fails = 0;
    test_euclid_golden();
    test_rotation();
    test_lanes_and_render();
    test_sequencer();
    test_determinism();
    if (fails) {
        printf("%d FAIL(s)\n", fails);
        return 1;
    }
    printf("PASS\n");
    return 0;
}

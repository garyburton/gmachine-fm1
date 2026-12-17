/* Spike 001: render GMACHINE Braids subset (pitched + drums) to WAV.
 * Links md-one's MIT Braids adapter + regenerated 44.1k tables.
 * Throwaway — do not ship into app/ until VALIDATED. */
#include "fm1_braids.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>

#define SR 44100u
#define BLOCK 256u

struct ShapeName { const char *name; braids::MacroOscillatorShape shape; int needs_strike; };

static const ShapeName kShapes[] = {
    /* pitched subset */
    { "csaw",        braids::MACRO_OSC_SHAPE_CSAW, 0 },
    { "morph",       braids::MACRO_OSC_SHAPE_MORPH, 0 },
    { "saw_sub",     braids::MACRO_OSC_SHAPE_SAW_SUB, 0 },
    { "saw_sync",    braids::MACRO_OSC_SHAPE_SAW_SYNC, 0 },
    { "fm",          braids::MACRO_OSC_SHAPE_FM, 0 },
    { "saw_swarm",   braids::MACRO_OSC_SHAPE_SAW_SWARM, 0 },
    { "plucked",     braids::MACRO_OSC_SHAPE_PLUCKED, 1 },
    { "harmonics",   braids::MACRO_OSC_SHAPE_HARMONICS, 0 },
    /* braids drums */
    { "kick",        braids::MACRO_OSC_SHAPE_KICK, 1 },
    { "snare",       braids::MACRO_OSC_SHAPE_SNARE, 1 },
    { "cymbal",      braids::MACRO_OSC_SHAPE_CYMBAL, 1 },
    { "struck_drum", braids::MACRO_OSC_SHAPE_STRUCK_DRUM, 1 },
    { "struck_bell", braids::MACRO_OSC_SHAPE_STRUCK_BELL, 1 },
};
static const int kCount = (int)(sizeof kShapes / sizeof *kShapes);

static void write_wav(const char *path, const int16_t *s, uint32_t n)
{
    FILE *f = fopen(path, "wb");
    if (!f) { perror(path); exit(1); }
    uint32_t data_bytes = n * 2u;
    uint32_t riff = 36u + data_bytes;
    fwrite("RIFF", 1, 4, f);
    fwrite(&riff, 4, 1, f);
    fwrite("WAVEfmt ", 1, 8, f);
    uint32_t fmt = 16; uint16_t af = 1, ch = 1, bps = 16;
    uint32_t sr = SR, br = SR * 2u; uint16_t ba = 2;
    fwrite(&fmt, 4, 1, f); fwrite(&af, 2, 1, f); fwrite(&ch, 2, 1, f);
    fwrite(&sr, 4, 1, f); fwrite(&br, 4, 1, f); fwrite(&ba, 2, 1, f);
    fwrite(&bps, 2, 1, f);
    fwrite("data", 1, 4, f); fwrite(&data_bytes, 4, 1, f);
    fwrite(s, 2, n, f);
    fclose(f);
}

int main(int argc, char **argv)
{
    const char *outdir = "out";
    if (argc > 1) outdir = argv[1];
    char path[512];
    int ok = 0, fail = 0;

    for (int i = 0; i < kCount; i++) {
        const ShapeName *sel = &kShapes[i];
        uint32_t frames = SR * (sel->needs_strike ? 1u : 2u);
        int16_t *buf = (int16_t *)malloc(frames * sizeof(int16_t));
        if (!buf) return 1;

        fm1::BraidsVoice v;
        v.Init();
        v.set_shape(sel->shape);
        v.set_pitch(fm1::pitch_from_midi(sel->needs_strike ? 36 : 48));
        v.set_parameters(20000, 16384);
        if (sel->needs_strike) v.Strike();

        for (uint32_t done = 0; done < frames; ) {
            uint32_t n = frames - done;
            if (n > BLOCK) n = BLOCK;
            /* re-strike drums once at start only — already struck */
            v.Render(buf + done, n);
            done += n;
        }

        int peak = 0;
        double sum = 0;
        for (uint32_t j = 0; j < frames; j++) {
            int a = buf[j] < 0 ? -buf[j] : buf[j];
            if (a > peak) peak = a;
            sum += (double)buf[j] * (double)buf[j];
        }
        double rms = sqrt(sum / (double)frames);
        snprintf(path, sizeof path, "%s/%s.wav", outdir, sel->name);
        write_wav(path, buf, frames);
        int pass = peak > 800;
        printf("%-12s peak=%5d rms=%8.1f %s\n", sel->name, peak, rms, pass ? "OK" : "FAIL");
        if (pass) ok++; else fail++;
        free(buf);
    }
    printf("RESULT ok=%d fail=%d\n", ok, fail);
    return fail ? 1 : 0;
}

/* SCINTILLA: volume di ogni kit (RMS e picco, dB) con un giro di 2 battute sulle 8 voci, e WAV di prova.
 * argv: [wav DIR] */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "ikeda.h"
#include "fastmath.h"
float br_sintab[2049];
#define BLK 32
#define STEP 5512u                       /* una sedicesima a 120 BPM */
static const char *GIRO[8] = {           /* 16 passi: x colpo, X accento */
    "X...x...X...x...", "....X.......X...", "..x....x..x....x", "....x.......x..x",
    "......x.......x.", "x.x.x.x.x.x.x.x.", "..X.......X.....", "X..............."};
static void wav_head(FILE *f, unsigned n)
{
    unsigned b = n * 4u, h[11] = {0x46464952u, 36u + b, 0x45564157u, 0x20746d66u, 16u, 0x00020001u, 44100u, 176400u,
                                  0x00100004u, 0x61746164u, b};
    fwrite(h, 4, 11, f);
}
int main(int argc, char **argv)
{
    static ikeda_engine_t ik;
    const char *dir = argc > 2 ? argv[2] : 0;
    static const char *NOME[IK_NKIT] = {"glitch", "808", "909", "indust", "pulse", "cr78", "dub", "8bit", "mutant",
                                        "flare", "acid", "fuzz", "legni", "tribale"};
    for (int i = 0; i <= 2048; i++) br_sintab[i] = fm_sinf(6.2831853f * (float)i / 2048.0f);
    for (unsigned kit = 0; kit < IK_NKIT; kit++) {
        unsigned n = 32u * STEP, s;
        double e = 0.0; float pk = 0.0f;
        FILE *f = 0;
        static short pcm[64];
        if (dir) { char p[512]; snprintf(p, sizeof p, "%s/kit-%02u-%s.wav", dir, kit, NOME[kit]); f = fopen(p, "wb"); wav_head(f, n); }
        ikeda_init(&ik); ik.on = 1; ik.kit = (uint8_t)kit; ik.level = 0.8f; ik.rev_send = 0.0f;
        for (s = 0; s < n; s += BLK) {
            float l[BLK], r[BLK];
            if (s % STEP == 0) {
                unsigned st = (s / STEP) % 16u;
                for (unsigned v = 0; v < 8; v++)
                    if (GIRO[v][st] != '.') ikeda_trigger_voice(&ik, (uint8_t)v, GIRO[v][st] == 'X', STEP);
            }
            memset(l, 0, sizeof l); memset(r, 0, sizeof r);
            ikeda_render(&ik, l, r, 0, 0, BLK);
            for (unsigned i = 0; i < BLK; i++) {
                float a = fabsf(l[i]) > fabsf(r[i]) ? fabsf(l[i]) : fabsf(r[i]);
                e += 0.5 * (l[i] * l[i] + r[i] * r[i]); if (a > pk) pk = a;
                pcm[2 * i] = (short)(l[i] * 32767.0f); pcm[2 * i + 1] = (short)(r[i] * 32767.0f);
            }
            if (f) fwrite(pcm, 4, BLK, f);
        }
        if (f) fclose(f);
        printf("kit %2u %-7s RMS %6.1f dB  picco %6.1f dB\n", kit, NOME[kit], 10.0 * log10(e / n), 20.0 * log10(pk));
    }
    return 0;
}

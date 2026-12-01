/* SCINTILLA: volume (RMS, dB) di ogni preset di LEAD e di AURA su una frase di 8 note, a secco; e WAV di prova.
 * argv: lead|aura [wav DIR] */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "dsp.h"
#include "lead.h"
#include "glint.h"
#include "tabelle.h"
float br_pk = 1.0f, br_tk = 1.0f;
#define BLK 32
#define STEP 5376                        /* una sedicesima a 123 BPM */
static const int FRASE[16] = {45, 45, 57, 0, 45, 48, 45, 55, 45, 0, 52, 45, 57, 45, 50, 48};
static const char ACC[17] = "A...xA..A.x.A.x.";
static void wav(const char *fn, const float *l, const float *r, int n)
{
    FILE *f = fopen(fn, "wb");
    unsigned b = (unsigned)n * 4u, h[11] = {0x46464952u, 36u + b, 0x45564157u, 0x20746d66u, 16u, 0x00020001u, 44100u,
                                            176400u, 0x00100004u, 0x61746164u, b};
    fwrite(h, 4, 11, f);
    for (int i = 0; i < n; i++) {
        short x = (short)(fmaxf(-1, fminf(1, l[i] * 2.0f)) * 32767), y = (short)(fmaxf(-1, fminf(1, r[i] * 2.0f)) * 32767);
        fwrite(&x, 2, 1, f); fwrite(&y, 2, 1, f);
    }
    fclose(f);
}
static float u7(int x) { return (float)x / 127.0f; }
static void lead_of(const uint8_t *v, lead_params_t *p, int dry)
{
    memset(p, 0, sizeof *p);
    p->whistle = v[0] > 127; p->wave = v[0] > 127 ? 1.0f : u7(v[0]); p->cutoff = u7(v[1]); p->resonance = u7(v[2]);
    p->poly = v[3] != 0; p->detune = u7(v[4]); p->breath = u7(v[5]); p->drive = u7(v[6]); p->glide = u7(v[7]);
    p->fenv = u7(v[8]); p->vibrato = u7(v[9]); p->octave = v[10] - 2; p->attack = u7(v[11]); p->decay = u7(v[12]);
    p->sustain = u7(v[13]); p->release = u7(v[14]); p->dtime_s = 0.366f; p->dfb = u7(v[16]);
    p->dmix = dry ? 0.0f : u7(v[17]); p->space = 0.0f; p->fattack = u7(v[19]); p->fdecay = u7(v[20]);
    p->fsustain = u7(v[21]); p->frelease = u7(v[22]); p->level = 100.0f / 127.0f * 1.27f;
}
static void aura_of(const uint8_t *v, glint_params_t *p, int dry)
{
    memset(p, 0, sizeof *p);
    p->ratio = GLINT_RATIO[v[0] % 13u]; p->bright = u7(v[1]); p->decay = u7(v[2]); p->level = u7(v[3]);
    p->octave = v[4]; p->space = 0.0f; p->release = u7(v[6]); p->attack = u7(v[7]); p->ping = u7(v[8]);
    p->sustain = u7(v[9]); p->delay_s = 0.366f; p->delay_fb = 0.4f; p->delay_mix = dry ? 0.0f : 0.25f; p->delay_pp = 1;
}
/* la frase: 2 giri, nota tenuta 3/4 del passo, slide sugli x per il LEAD (legato) */
static double frase(int aura, const uint8_t *v, int dry, float **pl, float **pr, int *pn)
{
    int n = STEP * 32 + 44100, held = -1;
    float *l = calloc(n, 4), *r = calloc(n, 4), rl[BLK], rr[BLK];
    lead_params_t lp; glint_params_t gp;
    double e = 0;
    if (aura) { aura_of(v, &gp, dry); glint_init(); } else { lead_of(v, &lp, dry); lead_init(); }
    for (int i = 0; i < n; i += BLK) {
        int s = i / STEP, t = i % STEP;
        if (s < 32) {
            int note = FRASE[s % 16], acc = ACC[s % 16] == 'A', sl = ACC[s % 16] == 'x';
            if (t == 0 && note) {
                if (aura) { if (held >= 0) glint_off(held, &gp); glint_on(note + 12, acc ? 1.0f : 0.7f, &gp); }
                else lead_on(note, acc ? 1.0f : 0.7f, sl && held >= 0);
                held = note + (aura ? 12 : 0);
            }
            if (t == STEP * 3 / 4 / BLK * BLK && held >= 0 && !(ACC[(s + 1) % 16] == 'x' && FRASE[(s + 1) % 16])) {
                if (aura) glint_off(held, &gp); else lead_off();
                held = -1;
            }
        } else if (held >= 0) { if (aura) glint_off(held, &gp); else lead_off(); held = -1; }
        memset(rl, 0, sizeof rl); memset(rr, 0, sizeof rr);
        if (aura) { glint_render(l + i, r + i, rl, rr, BLK, &gp); glint_delay(l + i, r + i, rl, rr, BLK, &gp); }
        else lead_render(l + i, r + i, rl, rr, BLK, &lp, 0);
    }
    for (int i = 0; i < STEP * 32; i++) e += 0.5 * (l[i] * l[i] + r[i] * r[i]);
    if (pl) { *pl = l; *pr = r; *pn = n; } else { free(l); free(r); }
    return 10.0 * log10(e / (STEP * 32) + 1e-20);
}
int main(int argc, char **argv)
{
    int aura = argc > 1 && !strcmp(argv[1], "aura"), np = aura ? (int)NGPRESET : (int)NLPRESET;
    const char *dir = argc > 3 && !strcmp(argv[2], "wav") ? argv[3] : 0;
    for (int k = 0; k < np; k++) {
        const uint8_t *v = aura ? GLINT_PRESET[k] : LEAD_PRESET[k];
        const char *nm = aura ? GLINT_NAME[k] : LEAD_PRESET_NAME[k];
        if (dir && (getenv("TUTTI") || k >= np - 3)) {
            float *l, *r; int n; char fn[512];
            frase(aura, v, 0, &l, &r, &n);
            snprintf(fn, sizeof fn, "%s/%s-%s.wav", dir, aura ? "aura" : "lead", nm);
            for (char *c = fn + strlen(dir); *c; c++) if (*c == ' ') *c = '-';
            wav(fn, l, r, n); free(l); free(r);
        }
        printf("%-12s %6.1f dB\n", nm, frase(aura, v, 1, 0, 0, 0));
    }
    return 0;
}

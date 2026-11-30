/* Il basso di SCINTILLA: livello di ogni modello ai valori di partenza (contro il SAW), costo, e una linea acida in WAV. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "dsp.h"
#include "bass.h"
float br_pk = 1.0f, br_tk = 1.0f;
#define BLK 256
static bass_params_t defp(int m)
{
    bass_params_t p = {0};
    p.model = m; p.drive = 20 / 127.f; p.filter = 80 / 127.f; p.resonance = 20 / 127.f; p.glide = 20 / 127.f;
    p.level = 90 / 127.f; p.attack = 30 / 127.f; p.release = 50 / 127.f; p.decay = 64 / 127.f; p.sustain = 1.0f;
    p.octave = 0;
    return p;
}
static double rms_model(int m)
{
    static float l[44100 * 2], r[44100 * 2];
    bass_params_t p = defp(m);
    double e = 0;
    memset(l, 0, sizeof l); memset(r, 0, sizeof r);
    bass_init();
    bass_on(36, 0.8f, &p);
    for (int i = 0; i < 44100 * 2; i += BLK) bass_render(l + i, r + i, BLK, &p);
    for (int i = 22050; i < 44100 * 2; i++) e += l[i] * l[i];
    bass_off();
    for (int i = 0; i < 40; i++) { float t[BLK] = {0}, u[BLK] = {0}; bass_render(t, u, BLK, &p); }
    return 10 * log10(e / (44100 * 2 - 22050));
}
static void wav(const char *fn, const float *l, const float *r, int n)
{
    FILE *f = fopen(fn, "wb");
    int32_t v; int16_t s;
    fwrite("RIFF", 1, 4, f); v = 36 + n * 4; fwrite(&v, 4, 1, f); fwrite("WAVEfmt ", 1, 8, f);
    v = 16; fwrite(&v, 4, 1, f); s = 1; fwrite(&s, 2, 1, f); s = 2; fwrite(&s, 2, 1, f); v = 44100; fwrite(&v, 4, 1, f);
    v = 44100 * 4; fwrite(&v, 4, 1, f); s = 4; fwrite(&s, 2, 1, f); s = 16; fwrite(&s, 2, 1, f);
    fwrite("data", 1, 4, f); v = n * 4; fwrite(&v, 4, 1, f);
    for (int i = 0; i < n; i++) {
        float a = l[i] * 2.0f, b = r[i] * 2.0f;
        int16_t x = (int16_t)(fmaxf(-1, fminf(1, a)) * 32767), y = (int16_t)(fmaxf(-1, fminf(1, b)) * 32767);
        fwrite(&x, 2, 1, f); fwrite(&y, 2, 1, f);
    }
    fclose(f);
}
/* una linea a sedicesimi, 124 BPM: nota, accento (A), legato (S), pausa (0) */
static const int LINE[16] = {36, 36, 48, 0, 36, 39, 36, 46, 36, 0, 43, 36, 48, 36, 41, 39};
static const char ACC[17] = "A..-.A..A.-.A.S.";
static void line(const char *fn, int m, float flt, float res, float drv, float punch, int bars, int sweep)
{
    int step = (int)(44100 * 60.0 / 124 / 4 / BLK) * BLK, n = step * 16 * bars;
    float *l = calloc(n, 4), *r = calloc(n, 4);
    bass_params_t p = defp(m);
    p.filter = flt; p.resonance = res; p.drive = drv; p.punch = punch; p.decay = 0.35f; p.sustain = 0.25f;
    p.release = 0.05f; p.attack = 0.0f; p.glide = 0.12f; p.level = 0.9f;
    bass_init();
    for (int s = 0, i = 0; s < 16 * bars; s++) {
        int k = s % 16, note = LINE[k];
        if (sweep) p.filter = flt + 0.35f * sinf((float)s / (16 * bars) * 3.14159f);
        if (note) {
            int legato = ACC[k] == 'S';
            if (!legato) bass_off();
            bass_on(note, ACC[k] == 'A' ? 1.0f : 100 / 127.f, &p);
            bass_press(ACC[k] == 'A' ? 1.0f : 0.0f);
        } else bass_off();
        for (int j = 0; j < step; j += BLK, i += BLK) {
            if (j == step / 2 && note && ACC[(k + 1) % 16] != 'S') bass_off();
            bass_render(l + i, r + i, BLK, &p);
        }
    }
    wav(fn, l, r, n);
    free(l); free(r);
}
int main(int c, char **v)
{
    if (c > 2 && !strcmp(v[1], "costo")) {
        int m = atoi(v[2]), sec = atoi(v[3]);
        bass_params_t p = defp(m);
        float l[BLK], r[BLK];
        p.resonance = 0.7f;
        bass_init(); bass_on(36, 1.0f, &p);
        for (int i = 0; i < sec * 44100; i += BLK) { memset(l, 0, sizeof l); bass_render(l, r, BLK, &p); }
        printf("%g\n", l[0]);
        return 0;
    }
    if (c > 1 && !strcmp(v[1], "livelli")) {
        double ref = rms_model(3);
        for (int m = 0; m < BASS_NMODEL; m++) printf("modello %d: %.2f dB rispetto al SAW\n", m, rms_model(m) - ref);
        return 0;
    }
    if (c > 2 && !strcmp(v[1], "wav")) {
        char fn[512];
        snprintf(fn, sizeof fn, "%s/01-acid.wav", v[2]); line(fn, 8, 0.25f, 0.80f, 0.35f, 0.70f, 4, 1);
        snprintf(fn, sizeof fn, "%s/02-acid-sq.wav", v[2]); line(fn, 9, 0.25f, 0.75f, 0.45f, 0.65f, 4, 1);
        snprintf(fn, sizeof fn, "%s/03-fuzz.wav", v[2]); line(fn, 10, 0.45f, 0.30f, 0.5f, 0.3f, 4, 0);
        snprintf(fn, sizeof fn, "%s/04-acid-tirato.wav", v[2]); line(fn, 8, 0.15f, 0.98f, 0.9f, 0.9f, 4, 1);
        snprintf(fn, sizeof fn, "%s/00-saw-di-prima.wav", v[2]); line(fn, 3, 0.25f, 0.80f, 0.35f, 0.70f, 4, 1);
        return 0;
    }
    return 2;
}

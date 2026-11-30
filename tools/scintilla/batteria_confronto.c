/* La batteria nuova contro la vecchia: ogni kit, ogni voce, accento, intonazione, durata, ratchet, blocchi di misure
 * diverse. Voci senza rumore: campione per campione uguali. Voci col rumore: stesso livello nel tempo (finestre). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "ikeda.h"
#include "fastmath.h"
float br_sintab[2049];   /* (come glint_init la riempie) */
static void tab(void) { for (int i = 0; i <= 2048; i++) br_sintab[i] = fm_sinf(6.2831853f * (float)i / 2048.0f); }
static double worst_exact = 0;
void old_init(ikeda_engine_t *);
void old_trigger(ikeda_engine_t *, uint8_t, uint8_t, uint32_t);
void old_render(ikeda_engine_t *, float *, float *, float *, float *, uint32_t);
#define N (44100 * 2)
static float ol[N], or_[N], orl[N], orr[N], nl[N], nr[N], nrl[N], nrr[N];
static ikeda_engine_t A, B;
static const int SIZES[] = {256, 100, 37, 256, 1, 255, 64, 33};
static int noisy(int kit, int v)
{
    if (kit == 4) return v == 6;
    if (v >= 8) return v == 10;
    switch (kit) {
    case 0: return v == 5;
    case 1: case 2: return v == 1 || v == 3 || v == 5 || v == 6;
    case 3: return v == 3 || v == 5;
    case 5: case 6: return v == 3 || v == 5;
    case 7: return v == 1 || v == 5 || v == 6;
    case 8: return v == 1 || v == 5 || v == 6;
    default: return v == 1 || v == 3 || v == 5 || v == 6;
    }
}
/* hits: up to 4 (voice, accent, at sample) */
typedef struct { int v, acc, at; } hit_t;
static void run(int kit, const hit_t *h, int nh, int tune, int dec, int rat, int len)
{
    int i0 = 0, k = 0, b = 0;
    old_init(&A); ikeda_init(&B);
    A.kit = B.kit = (uint8_t)kit; A.level = B.level = 0.8f; A.rev_send = B.rev_send = 0.3f;
    A.ratchet = B.ratchet = (uint8_t)rat;
    for (int v = 0; v < IKEDA_NVOICES; v++) { A.v_tune[v] = B.v_tune[v] = (int8_t)tune; A.v_decay[v] = B.v_decay[v] = (uint8_t)dec; }
    memset(ol, 0, sizeof ol); memset(or_, 0, sizeof or_); memset(orl, 0, sizeof orl); memset(orr, 0, sizeof orr);
    memset(nl, 0, sizeof nl); memset(nr, 0, sizeof nr); memset(nrl, 0, sizeof nrl); memset(nrr, 0, sizeof nrr);
    while (i0 < len) {
        int n = SIZES[b++ % 8];
        if (i0 + n > len) n = len - i0;
        for (; k < nh && h[k].at < i0 + n; k++) {   /* (hits fall at block starts, as in the firmware) */
            old_trigger(&A, (uint8_t)h[k].v, (uint8_t)h[k].acc, 6000u);
            ikeda_trigger_voice(&B, (uint8_t)h[k].v, (uint8_t)h[k].acc, 6000u);
        }
        old_render(&A, ol + i0, or_ + i0, orl + i0, orr + i0, (uint32_t)n);
        ikeda_render(&B, nl + i0, nr + i0, nrl + i0, nrr + i0, (uint32_t)n);
        i0 += n;
    }
}
static double maxdiff(int len)
{
    double m = 0;
    for (int i = 0; i < len; i++) {
        double d = fabs(ol[i] - nl[i]) + fabs(or_[i] - nr[i]) + fabs(orl[i] - nrl[i]) + fabs(orr[i] - nrr[i]);
        if (d > m) m = d;
    }
    return m;
}
/* the loudest gap between the two, in dB, over 1024-sample windows louder than -50 dB; and the whole's */
static double envdiff(int len, double *whole)
{
    double w = 0, eo = 0, en = 0;
    for (int s = 0; s + 1024 <= len; s += 1024) {
        double a = 0, c = 0;
        for (int i = s; i < s + 1024; i++) { a += ol[i] * ol[i] + or_[i] * or_[i]; c += nl[i] * nl[i] + nr[i] * nr[i]; }
        eo += a; en += c;
        a = 10 * log10(a / 2048 + 1e-30); c = 10 * log10(c / 2048 + 1e-30);
        if ((a > -50 || c > -50) && fabs(a - c) > w) w = fabs(a - c);
    }
    *whole = 10 * log10((en + 1e-30) / (eo + 1e-30));
    return w;
}
int main(void)
{
    int fails = 0, exact = 0, stat = 0;
    tab();
    double worst_env = 0, worst_whole = 0;
    static const int TUNES[] = {0, 5, -7}, DECS[] = {100, 60, 180};
    for (int kit = 0; kit < 10; kit++)
        for (int v = 0; v < IKEDA_NVOICES; v++)
            for (int acc = 0; acc <= 2; acc++)
                for (int t = 0; t < 3; t++)
                    for (int dd = 0; dd < 3; dd++) {
                        int rat = acc == 2 ? 3 : 1;
                        hit_t h[3] = {{v, acc, 0}, {v, acc, 9000}, {v, acc ? 1 : 0, 9300}};   /* (a retrigger mid-ring) */
                        run(kit, h, 3, TUNES[t], DECS[dd], rat, 44100);
                        if (!noisy(kit, v)) {
                            double d = maxdiff(44100);
                            exact++;
                            if (d > worst_exact) worst_exact = d;
                            if (d > 1e-4) { fails++; if (fails < 20) printf("DIVERSA kit %d voce %d acc %d tune %d dec %d: %g\n", kit, v, acc, TUNES[t], DECS[dd], d); }
                        } else {
                            double whole, e = envdiff(44100, &whole);
                            stat++;
                            if (e > worst_env) worst_env = e;
                            if (fabs(whole) > worst_whole) worst_whole = fabs(whole);
                            if (e > 1.5 || fabs(whole) > 0.5) { fails++; if (fails < 40) printf("RUMORE kit %d voce %d acc %d: finestre %.2f dB, tutto %.2f dB\n", kit, v, acc, e, whole); }
                        }
                    }
    /* every voice of a kit at once, staggered, ratchets on: the sum's order */
    for (int kit = 0; kit < 10; kit++) {
        hit_t h[12];
        int nh = 0;
        for (int v = 0; v < IKEDA_NVOICES; v++)
            if (!noisy(kit, v)) h[nh++] = (hit_t){v, (v % 3), 300 * v};
        run(kit, h, nh, 0, 100, 4, N);
        { double d = maxdiff(N); if (d > worst_exact) worst_exact = d; }
        if (maxdiff(N) > 1e-4) { fails++; printf("INSIEME kit %d: diversa %g\n", kit, maxdiff(N)); }
        exact++;
    }
    for (int kit = 0; kit < 10; kit++) {   /* every voice, noise too: the same level in time */
        hit_t h[12];
        double whole, e;
        for (int v = 0; v < IKEDA_NVOICES; v++) h[v] = (hit_t){v, v % 2, 200 * v};
        run(kit, h, 12, 0, 100, 1, N);
        e = envdiff(N, &whole);
        printf("kit %d tutte le voci: peggior finestra %.2f dB, totale %.2f dB\n", kit, e, whole);
        if (e > 1.5 || fabs(whole) > 0.5) fails++;
    }
    printf("peggior differenza voci senza rumore: %.2g (%.0f dB)\n", worst_exact, 20 * log10(worst_exact + 1e-30));
    printf("confronti esatti %d, col rumore %d (peggior finestra %.2f dB, peggior totale %.2f dB), errori %d\n", exact, stat,
           worst_env, worst_whole, fails);
    return fails != 0;
}

/* SPDX-License-Identifier: MPL-2.0 */
/* NOCTIS DRUM: Studio-grade 8-kit Procedural Drum Engine (44.1 kHz, float32 only, no double)
 * Kits: 0=GLITCH, 1=TR-808, 2=TR-909, 3=INDUST, 4=PULSE, 5=CR-78, 6=DUB, 7=8-BIT
 * Uses true exponential amp/pitch envelopes, SVF noise shaping, dual-body snares, and 6-osc metallic hats. */
#include "ikeda.h"
#include "fastmath.h"

#define IK_SR 44100.0f
#define IK_TWO_PI 6.2831853f

/* Authentic Roland TR-808 6-oscillator metallic cymbal/hi-hat square bank (shared phase accumulators) */
static float G_m6[6];
static const float M6_INC[6] = {
    205.3f / IK_SR, 304.4f / IK_SR, 369.6f / IK_SR,
    522.7f / IK_SR, 540.0f / IK_SR, 800.0f / IK_SR
};

static inline uint32_t ik_xorshift(ikeda_engine_t *ik)
{
    uint32_t x = ik->rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    ik->rng = x;
    return x;
}

static inline float ik_frand(ikeda_engine_t *ik)
{
    return (float)(ik_xorshift(ik) & 0xFFFFu) * (1.0f / 65536.0f);
}

/* SCINTILLA: the sine from GLINT's table (glint.c's br_sintab, 2048 steps, filled by glint_init before any drum
 * sounds), read between its steps: within 1.2e-6 of fm_sinf (-118 dB), a fifth of its cost. The phase in turns, any
 * value from -8 up (FM's phases leave 0..1). */
extern float br_sintab[];
#define IK_SN 2048u
static inline float ik_sin(float ph)
{
    float t = (ph + 8.0f) * (float)IK_SN, f;
    int32_t i = (int32_t)t;
    f = t - (float)i;
    i &= (int32_t)(IK_SN - 1u);
    return br_sintab[i] + (br_sintab[i + 1] - br_sintab[i]) * f;
}

/* Lightweight 2-pole State-Variable Filter step (returns bandpass, updates lp & bp) */
static inline float ik_svf_bp(ikeda_voice_t *vc, float in, float f, float q)
{
    float hp = in - vc->lp - q * vc->bp;
    vc->bp += f * hp;
    vc->lp += f * vc->bp;
    return vc->bp;
}

static inline float ik_svf_hp(ikeda_voice_t *vc, float in, float f, float q)
{
    float hp = in - vc->lp - q * vc->bp;
    vc->bp += f * hp;
    vc->lp += f * vc->bp;
    return hp;
}

static inline float ik_softclip(float x)
{
    float ax = x < 0.0f ? -x : x;
    return x / (1.0f + ax * 0.35f);
}

void ikeda_init(ikeda_engine_t *ik)
{
    uint32_t i;
    ik->on = 0;
    ik->kit = 0;
    ik->pat_idx = 0;
    ik->step = 0;
    ik->len = 32;
    ik->prob = 92;
    ik->chaos = 10;
    ik->evolve = 15;
    ik->ratchet = 1;
    ik->mute_mask = 0u;
    /* 8 ready-to-play live Mute Groups on black keys (bit=1 means muted):
     * 0: Kick only, 1: Kick+Snare, 2: Kick+Hats/Clicks, 3: No Kick (Breakdown),
     * 4: Tops/Clicks only, 5: Toms/Perc only, 6: Core 1-6, 7: All 12 ON */
    ik->mute_grp[0] = 0x0FFEu;
    ik->mute_grp[1] = 0x0FFCu;
    ik->mute_grp[2] = 0x0F9Eu;
    ik->mute_grp[3] = 0x0001u;
    ik->mute_grp[4] = 0x0B1Fu;
    ik->mute_grp[5] = 0x04EBu;
    ik->mute_grp[6] = 0x0FC0u;
    ik->mute_grp[7] = 0x0000u;
    ik->level = 0.65f;
    ik->rev_send = 0.20f;
    ik->rng = 0x13579BDFu;
    for (i = 0; i < 6u; i++) G_m6[i] = 0.0f;
    for (i = 0; i < IKEDA_NVOICES; i++) {
        ik->v[i].active = 0;
        ik->v[i].rat_left = 0;
        ik->v[i].lp = 0.0f;
        ik->v[i].bp = 0.0f;
        ik->v_tune[i] = 0;
        ik->v_decay[i] = 100u;
    }
    ikeda_load_pattern(ik, 0);
}

void ikeda_load_pattern(ikeda_engine_t *ik, uint8_t idx)
{
    uint32_t i;
    if (idx >= IKEDA_NPATS) idx = 0;
    ik->pat_idx = idx;
    ik->len = (uint8_t)(IKEDA_PATS[idx].len == 16u ? 32u : IKEDA_PATS[idx].len);
    ik->chaos = IKEDA_PATS[idx].caos;
    ik->ratchet = 1;
    for (i = 0; i < IKEDA_NVOICES; i++) {
        if (i < IKEDA_PAT_VOICES) {
            uint64_t r = (uint64_t)IKEDA_PATS[idx].rows[i];
            ik->rows[i] = r | (r << 32);
        } else {
            ik->rows[i] = 0u;            /* Extra 4 voices (Mid Tom, High Tom, Crash, Perc / Extra Subs) ready for live/REC! */
        }
    }
}

void ikeda_evolve_once(ikeda_engine_t *ik)
{
    uint8_t v = (uint8_t)(ik_xorshift(ik) % IKEDA_NVOICES);
    uint8_t s = (uint8_t)(ik_xorshift(ik) % (ik->len ? ik->len : 32u));
    uint32_t shift = (uint32_t)s * 2u;
    uint64_t cur = (ik->rows[v] >> shift) & 3ull;
    uint64_t nxt = (cur == 0ull) ? ((ik_xorshift(ik) % 100u < 30u) ? 2ull : 1ull) : 0ull;
    ik->rows[v] = (ik->rows[v] & ~(3ull << shift)) | (nxt << shift);
}

void ikeda_generate(ikeda_engine_t *ik)
{
    uint32_t v, s;
    for (v = 0; v < IKEDA_NVOICES; v++) {
        uint64_t row = 0;
        uint32_t dens = (v == 0) ? 22u : ((v < 4) ? 14u : 17u);
        for (s = 0; s < 32u; s++) {
            if ((ik_xorshift(ik) % 100u) < dens) {
                uint64_t val = ((ik_xorshift(ik) % 100u) < 28u) ? 2ull : 1ull;
                row |= val << (s * 2u);
            }
        }
        ik->rows[v] = row;
    }
}

void ikeda_trigger_voice(ikeda_engine_t *ik, uint8_t v_idx, uint8_t accent, uint32_t step_samples)
{
    ikeda_voice_t *vc;
    float pan;
    if (v_idx >= IKEDA_NVOICES) return;
    vc = &ik->v[v_idx];
    {
        int keep_ph = vc->active && (v_idx == 0u || ((ik->kit % IK_NKIT) == 4u && (v_idx == 8u || v_idx == 9u)));
        vc->active = 1;
        vc->accent = accent;
        vc->age = 0;
        if (!keep_ph) {                  /* Continuous phase & slew on rapid sub retrigger -> ZERO click on PULSE/DUB! */
            vc->ph = 0.0f;
            vc->ph2 = 0.0f;
            vc->lp = 0.0f;
            vc->bp = 0.0f;
        }
    }
    vc->env = accent ? 1.0f : 0.78f;
    vc->amp_env = 1.0f;
    vc->p_env = 1.0f;
    vc->amp_dec = 0.9992f;
    vc->p_dec = 0.9940f;

    /* Extra 4 voices (8..11) shared across kits: 8=MID TOM / SUB2, 9=HIGH TOM / SUB3, 10=CRASH CYMBAL, 11=EXTRA PERC */
    if (v_idx >= 8u) {
        if ((ik->kit % IK_NKIT) == 4u) {     /* PULSE extra voices: 2 tuned held subs + 14kHz cut + low ping */
            if (v_idx == 8u) { vc->inc = 55.0f / IK_SR; vc->dur = accent ? 60000u : 44000u; }
            else if (v_idx == 9u) { vc->inc = 65.4f / IK_SR; vc->dur = accent ? 54000u : 40000u; }
            else if (v_idx == 10u) { vc->inc = 14000.0f / IK_SR; vc->dur = 380u; }
            else { vc->inc = 220.0f / IK_SR; vc->dur = 640u; }
        } else {                         /* Standard 12-voice expansion: Mid Tom, High Tom, Crash Cymbal, Extra Perc */
            if (v_idx == 8u) { vc->inc = 142.0f / IK_SR; vc->dur = 9500u; vc->amp_dec = 0.99945f; vc->p_dec = 0.9968f; }
            else if (v_idx == 9u) { vc->inc = 210.0f / IK_SR; vc->dur = 7500u; vc->amp_dec = 0.99930f; vc->p_dec = 0.9965f; }
            else if (v_idx == 10u) { vc->inc = 0.0f; vc->dur = 28000u; vc->amp_dec = 0.99982f; }
            else { vc->inc = 780.0f / IK_SR; vc->dur = 4800u; vc->amp_dec = 0.99900f; }
        }
    } else switch (ik->kit % IK_NKIT == 10u ? 2u : ik->kit % IK_NKIT == 11u ? 3u : ik->kit % IK_NKIT) {   /* (ACID: 909's
                                                                    * times, FUZZ: INDUST's) */
        case 0: /* GLITCH: pure fixed-pitch sub + mathematical clicks & test tones */
            switch (v_idx) {
                case 0: vc->inc = 44.0f / IK_SR; vc->dur = 26000u; vc->amp_dec = 0.99985f; break;
                case 1: vc->inc = 0.0f; vc->dur = 180u; vc->amp_dec = 0.985f; break;
                case 2: vc->inc = (accent ? 2000.0f : 1000.0f) / IK_SR; vc->dur = 1200u; vc->amp_dec = 0.9985f; break;
                case 3: vc->inc = (accent ? 12000.0f : 9000.0f) / IK_SR; vc->dur = 720u; vc->amp_dec = 0.9975f; break;
                case 4: vc->inc = (accent ? 240.0f : 120.0f) / IK_SR; vc->dur = 2400u; vc->amp_dec = 0.9990f; break;
                case 5: vc->inc = 0.0f; vc->dur = accent ? 1400u : 480u; vc->amp_dec = 0.9950f; break;
                case 6: vc->inc = (accent ? 2400.0f : 800.0f) / IK_SR; vc->dur = 1600u; vc->amp_dec = 0.9982f; break;
                default: vc->inc = (accent ? 740.0f : 512.0f) / IK_SR; vc->dur = 3200u; vc->amp_dec = 0.9988f; break;
            }
            break;
        case 1: /* TR-808: authentic analog exponential kick, dual-body snare, SVF clap, cowbell, 6-osc hats */
            switch (v_idx) {
                case 0: vc->inc = 46.0f / IK_SR; vc->dur = 28000u; vc->amp_dec = accent ? 0.99986f : 0.99978f; vc->p_dec = 0.9945f; break;
                case 1: vc->inc = 180.0f / IK_SR; vc->dur = 8500u; vc->amp_dec = 0.99935f; vc->p_dec = 0.9970f; break;
                case 2: vc->inc = 92.0f / IK_SR; vc->dur = 11000u; vc->amp_dec = 0.99955f; vc->p_dec = 0.9972f; break;
                case 3: vc->inc = 0.0f; vc->dur = 9500u; vc->amp_dec = 0.99935f; break;
                case 4: vc->inc = 540.0f / IK_SR; vc->dur = 7000u; vc->amp_dec = 0.99930f; break;
                case 5: vc->inc = 0.0f; vc->dur = 2200u; vc->amp_dec = 0.9972f; break;
                case 6: vc->inc = 0.0f; vc->dur = 14000u; vc->amp_dec = 0.99955f; break;
                default: vc->inc = 1680.0f / IK_SR; vc->dur = 1600u; vc->amp_dec = 0.9968f; break;
            }
            break;
        case 2: /* TR-909: tight techno kick, crisp dual-body snare, 6-osc bright hats & ride */
            switch (v_idx) {
                case 0: vc->inc = 52.0f / IK_SR; vc->dur = 16000u; vc->amp_dec = 0.99968f; vc->p_dec = 0.9935f; break;
                case 1: vc->inc = 205.0f / IK_SR; vc->dur = 8000u; vc->amp_dec = 0.99930f; vc->p_dec = 0.9965f; break;
                case 2: vc->inc = 115.0f / IK_SR; vc->dur = 9000u; vc->amp_dec = 0.99945f; vc->p_dec = 0.9968f; break;
                case 3: vc->inc = 0.0f; vc->dur = 8200u; vc->amp_dec = 0.99925f; break;
                case 4: vc->inc = 1320.0f / IK_SR; vc->dur = 1800u; vc->amp_dec = 0.9970f; break;
                case 5: vc->inc = 0.0f; vc->dur = 2400u; vc->amp_dec = 0.9976f; break;
                case 6: vc->inc = 0.0f; vc->dur = 16000u; vc->amp_dec = 0.99962f; break;
                default: vc->inc = 0.0f; vc->dur = 22000u; vc->amp_dec = 0.99974f; break;
            }
            break;
        case 3: /* INDUST: warm saturated kick, anvil FM, exponential laser zap, crushed noise, dark gong */
            switch (v_idx) {
                case 0: vc->inc = 48.0f / IK_SR; vc->dur = 18000u; vc->amp_dec = 0.99972f; vc->p_dec = 0.9938f; break;
                case 1: vc->inc = 340.0f / IK_SR; vc->dur = 10000u; vc->amp_dec = 0.99945f; break;
                case 2: vc->inc = 64.0f / IK_SR; vc->dur = 7500u; vc->amp_dec = 0.99930f; vc->p_dec = 0.9955f; break;
                case 3: vc->inc = 0.0f; vc->dur = 6500u; vc->amp_dec = 0.99910f; break;
                case 4: vc->inc = 480.0f / IK_SR; vc->dur = 9000u; vc->amp_dec = 0.99940f; break;
                case 5: vc->inc = 0.0f; vc->dur = 1800u; vc->amp_dec = 0.9968f; break;
                case 6: vc->inc = 1600.0f / IK_SR; vc->dur = 3600u; vc->amp_dec = 0.9985f; break;
                default: vc->inc = 260.0f / IK_SR; vc->dur = 18000u; vc->amp_dec = 0.99970f; break;
            }
            break;
        case 4: /* PULSE: v0 = Long held 42Hz sub, v1 = Snappy short 48Hz sub for fast rhythms, v2..v7 = razor-cut clicks */
            switch (v_idx) {
                case 0: vc->inc = 42.0f / IK_SR; vc->dur = accent ? 66000u : 48000u; break;
                case 1: vc->inc = 48.0f / IK_SR; vc->dur = 5200u; vc->amp_dec = 0.9986f; break;
                case 2: vc->inc = 0.0f; vc->dur = accent ? 24u : 12u; break;
                case 3: vc->inc = (accent ? 8000.0f : 4000.0f) / IK_SR; vc->dur = 320u; break;
                case 4: vc->inc = 1000.0f / IK_SR; vc->dur = accent ? 1600u : 800u; break;
                case 5: vc->inc = (accent ? 12000.0f : 9600.0f) / IK_SR; vc->dur = 400u; break;
                case 6: vc->inc = 0.0f; vc->dur = accent ? 240u : 110u; break;
                default: vc->inc = (accent ? 3200.0f : 2200.0f) / IK_SR; vc->dur = 200u; break;
            }
            break;
        case 5: /* CR-78: silky vintage analog drum machine */
            switch (v_idx) {
                case 0: vc->inc = 58.0f / IK_SR; vc->dur = 12000u; vc->amp_dec = 0.99955f; vc->p_dec = 0.9950f; break;
                case 1: vc->inc = 215.0f / IK_SR; vc->dur = 6500u; vc->amp_dec = 0.99915f; break;
                case 2: vc->inc = 165.0f / IK_SR; vc->dur = 7500u; vc->amp_dec = 0.99935f; vc->p_dec = 0.9972f; break;
                case 3: vc->inc = 0.0f; vc->dur = 5200u; vc->amp_dec = 0.99910f; break;
                case 4: vc->inc = 2480.0f / IK_SR; vc->dur = 2200u; vc->amp_dec = 0.9978f; break;
                case 5: vc->inc = 0.0f; vc->dur = 1900u; vc->amp_dec = 0.9970f; break;
                case 6: vc->inc = 0.0f; vc->dur = 10500u; vc->amp_dec = 0.99945f; break;
                default: vc->inc = 0.0f; vc->dur = 3800u; vc->amp_dec = 0.9986f; break;
            }
            break;
        case 6: /* DUB: deep 38Hz sound-system sub, resonant dub rim, spring tank */
            switch (v_idx) {
                case 0: vc->inc = 38.0f / IK_SR; vc->dur = 32000u; vc->amp_dec = 0.99988f; vc->p_dec = 0.9955f; break;
                case 1: vc->inc = 420.0f / IK_SR; vc->dur = 4800u; vc->amp_dec = 0.99900f; break;
                case 2: vc->inc = 86.0f / IK_SR; vc->dur = 14000u; vc->amp_dec = 0.99962f; vc->p_dec = 0.9975f; break;
                case 3: vc->inc = 0.0f; vc->dur = 11000u; vc->amp_dec = 0.99950f; break;
                case 4: vc->inc = 680.0f / IK_SR; vc->dur = 4200u; vc->amp_dec = 0.99890f; break;
                case 5: vc->inc = 0.0f; vc->dur = 2800u; vc->amp_dec = 0.9980f; break;
                case 6: vc->inc = 0.0f; vc->dur = 12000u; vc->amp_dec = 0.99952f; break;
                default: vc->inc = 520.0f / IK_SR; vc->dur = 16000u; vc->amp_dec = 0.99965f; break;
            }
            break;
        case 7: /* 8-BIT: clean chiptune triangle/pulse/LFSR */
            switch (v_idx) {
                case 0: vc->inc = 54.0f / IK_SR; vc->dur = 9500u; vc->amp_dec = 0.99945f; vc->p_dec = 0.9942f; break;
                case 1: vc->inc = 0.0f; vc->dur = 6200u; vc->amp_dec = 0.99910f; break;
                case 2: vc->inc = 130.0f / IK_SR; vc->dur = 7000u; vc->amp_dec = 0.99925f; vc->p_dec = 0.9965f; break;
                case 3: vc->inc = 880.0f / IK_SR; vc->dur = 3600u; vc->amp_dec = 0.9988f; break;
                case 4: vc->inc = 440.0f / IK_SR; vc->dur = 4800u; vc->amp_dec = 0.9990f; break;
                case 5: vc->inc = 0.0f; vc->dur = 1500u; vc->amp_dec = 0.9965f; break;
                case 6: vc->inc = 0.0f; vc->dur = 7500u; vc->amp_dec = 0.99935f; break;
                default: vc->inc = 1320.0f / IK_SR; vc->dur = 6000u; vc->amp_dec = 0.99920f; break;
            }
            break;
        case 8: /* UTOPIA (Channel 4): heartbeat sub, dry wood-snare, bamboo woodblock, metallic pipe, marimba, breathy hat, chime */
            switch (v_idx) {
                case 0: vc->inc = 46.0f / IK_SR; vc->dur = 22000u; vc->amp_dec = 0.99978f; vc->p_dec = 0.9945f; break;
                case 1: vc->inc = 240.0f / IK_SR; vc->dur = 5200u; vc->amp_dec = 0.99895f; vc->p_dec = 0.9940f; break;
                case 2: vc->inc = 1120.0f / IK_SR; vc->dur = 2800u; vc->amp_dec = 0.99820f; break;
                case 3: vc->inc = 740.0f / IK_SR; vc->dur = 9500u; vc->amp_dec = 0.99950f; break;
                case 4: vc->inc = 392.0f / IK_SR; vc->dur = 7500u; vc->amp_dec = 0.99935f; break;
                case 5: vc->inc = 0.0f; vc->dur = 2200u; vc->amp_dec = 0.9978f; break;
                case 6: vc->inc = 0.0f; vc->dur = 11000u; vc->amp_dec = 0.99955f; break;
                default: vc->inc = 2349.0f / IK_SR; vc->dur = 14000u; vc->amp_dec = 0.99968f; break;
            }
            break;
        case 12: /* SCINTILLA LEGNI: woods and bells for minimal patterns: a soft kick, claves, two wood blocks, a marimba
                  * bar, a shaker, a small bell, hands */
            switch (v_idx) {
                case 0: vc->inc = 55.0f / IK_SR; vc->dur = 9000u; vc->amp_dec = 0.99955f; vc->p_dec = 0.9950f; break;
                case 1: vc->inc = 2500.0f / IK_SR; vc->dur = 1800u; vc->amp_dec = 0.9972f; break;
                case 2: vc->inc = 1100.0f / IK_SR; vc->dur = 2200u; vc->amp_dec = 0.9966f; break;
                case 3: vc->inc = 700.0f / IK_SR; vc->dur = 2600u; vc->amp_dec = 0.9970f; break;
                case 4: vc->inc = 523.25f / IK_SR; vc->dur = 9000u; vc->amp_dec = 0.99915f; break;
                case 5: vc->inc = 0.0f; vc->dur = 1400u; vc->amp_dec = 0.9965f; break;
                case 6: vc->inc = 1568.0f / IK_SR; vc->dur = 16000u; vc->amp_dec = 0.99962f; break;
                default: vc->inc = 0.0f; vc->dur = 9000u; vc->amp_dec = 0.99930f; break;
            }
            break;
        case 13: /* SCINTILLA TRIBALE: a big drum, djembe slap and tone, a low tom, a shaker, a talking drum, an agogo bell,
                  * a stick */
            switch (v_idx) {
                case 0: vc->inc = 50.0f / IK_SR; vc->dur = 26000u; vc->amp_dec = 0.99975f; vc->p_dec = 0.9960f; break;
                case 1: vc->inc = 380.0f / IK_SR; vc->dur = 5000u; vc->amp_dec = 0.99900f; vc->p_dec = 0.9950f; break;
                case 2: vc->inc = 220.0f / IK_SR; vc->dur = 7000u; vc->amp_dec = 0.99935f; vc->p_dec = 0.9960f; break;
                case 3: vc->inc = 110.0f / IK_SR; vc->dur = 11000u; vc->amp_dec = 0.99950f; vc->p_dec = 0.9965f; break;
                case 4: vc->inc = 0.0f; vc->dur = 1400u; vc->amp_dec = 0.9965f; break;
                case 5: vc->inc = 160.0f / IK_SR; vc->dur = 9000u; vc->amp_dec = 0.99940f; vc->p_dec = 0.9975f; break;
                case 6: vc->inc = 900.0f / IK_SR; vc->dur = 6000u; vc->amp_dec = 0.99920f; break;
                default: vc->inc = 0.0f; vc->dur = 400u; vc->amp_dec = 0.9900f; break;
            }
            break;
        default: /* 9: BLAZE — warm French deep house / club kit (velvety 909/analog kick, soulful snare, house rim, lush clap, conga, silky hats) */
            switch (v_idx) {
                case 0: vc->inc = 52.0f / IK_SR; vc->dur = 19000u; vc->amp_dec = 0.99974f; vc->p_dec = 0.9940f; break;
                case 1: vc->inc = 195.0f / IK_SR; vc->dur = 7800u; vc->amp_dec = 0.99935f; vc->p_dec = 0.9950f; break;
                case 2: vc->inc = 920.0f / IK_SR; vc->dur = 2600u; vc->amp_dec = 0.99810f; break;
                case 3: vc->inc = 0.0f; vc->dur = 11500u; vc->amp_dec = 0.99952f; break;
                case 4: vc->inc = 148.0f / IK_SR; vc->dur = 11000u; vc->amp_dec = 0.99952f; vc->p_dec = 0.9972f; break;
                case 5: vc->inc = 0.0f; vc->dur = 2400u; vc->amp_dec = 0.9980f; break;
                case 6: vc->inc = 0.0f; vc->dur = 12500u; vc->amp_dec = 0.99958f; break;
                default: vc->inc = 0.0f; vc->dur = 16000u; vc->amp_dec = 0.99968f; break;
            }
            break;
    }

    /* Apply per-voice tuning (-12..+12 semitones) and decay scaling (25%..200%) */
    if (ik->v_tune[v_idx] != 0) {
        vc->inc *= fm_powf(2.0f, (float)ik->v_tune[v_idx] * (1.0f / 12.0f));
    }
    if (ik->v_decay[v_idx] != 100u && ik->v_decay[v_idx] >= 25u) {
        float sc = (float)ik->v_decay[v_idx] * 0.01f;
        vc->dur = (uint32_t)((float)vc->dur * sc);
        if (vc->dur < 10u) vc->dur = 10u;
        vc->amp_dec = 1.0f - (1.0f - vc->amp_dec) / sc;
        if (vc->amp_dec > 0.99995f) vc->amp_dec = 0.99995f;
        if (vc->amp_dec < 0.90f) vc->amp_dec = 0.90f;
    }

    pan = (v_idx == 0u) ? 0.5f : (0.20f + ((float)v_idx / 11.0f) * 0.60f); /* Kick dead center! */
    vc->pan_l = 1.0f - pan;
    vc->pan_r = pan;

    if (accent >= 2u && v_idx > 0u && ik->ratchet > 1u) {
        vc->rat_left = (uint8_t)(ik->ratchet - 1u);
        vc->rat_period = (uint16_t)(step_samples / (uint32_t)ik->ratchet);
        if (vc->rat_period < 220u) vc->rat_period = 220u;
        vc->rat_timer = vc->rat_period;
    } else {
        vc->rat_left = 0;
    }
}

void ikeda_on_step(ikeda_engine_t *ik, uint32_t step_samples)
{
    uint8_t v;
    if (!ik->on) return;
    if (ik->step == 0 && ik->evolve > 0 && (ik_xorshift(ik) % 100u) < ik->evolve) {
        ikeda_evolve_once(ik);
    }
    for (v = 0; v < IKEDA_NVOICES; v++) {
        uint32_t cell;
        if (ik->mute_mask & (1u << v)) continue; /* Voice muted in live performance! */
        cell = (uint32_t)((ik->rows[v] >> ((uint32_t)ik->step * 2u)) & 3ull);
        if (cell > 0u) {
            if (cell == 2u || (ik_xorshift(ik) % 100u) <= ik->prob) {
                ikeda_trigger_voice(ik, v, cell == 2u ? 1u : 0u, step_samples);
            }
        } else if (ik->chaos > 0u && (ik_xorshift(ik) % 1000u) < (uint32_t)ik->chaos) {
            ikeda_trigger_voice(ik, v, (ik_xorshift(ik) % 100u) < 35u ? 1u : 0u, step_samples);
        }
    }
    ik->step = (uint8_t)((ik->step + 1u) % (ik->len ? ik->len : 32u));
}

/* ---- SCINTILLA: the render, lighter, the same sound ----------------------------------------------------------------
 * The same formulas as before, sample for sample, in the same order of operations; the sine read from GLINT's table
 * (ik_sin, above). A voice without noise sounds as before within 6e-6 (-105 dB), a voice with noise has the same
 * level in time (tools/scintilla/prove.sh batteria checks every kit, voice, accent, tune, decay and ratchet). What
 * changed is where the choices are made: before, every sample of every voice went down the whole tree of kits and
 * voices; now each voice picks its model once per chunk of 32 samples and runs a tight loop of its own, its state in
 * registers, the 6-oscillator metal bank summed only when a voice listens to it. A third less work (2 .. 4 voices:
 * 30 .. 45 % less).
 * The noise is the same generator, drawn voice by voice instead of sample by sample: the same noise, other draws. */

enum { IM_SINE, IM_SUB, IM_FM, IM_TWO, IM_SN808, IM_SN2, IM_NOISE, IM_COWB, IM_CLAP, IM_CLICK, IM_GATE, IM_BITS,
       IM_SH, IM_NBIT, IM_TRI, IM_SQR };
enum { IF_NOATK = 1, IF_NOAMP = 2, IF_SQ = 4, IF_BP = 8, IF_METAL = 16, IF_NOISE = 32, IF_TREM = 64, IF_AMPIDX = 128 };
enum { IC_NONE, IC_POST, IC_PRE, IC_THUMP };

typedef struct {
    uint8_t m, clip, dec;                /* the model; the soft clip; the decay: 0 none, 1 the level alone, 2 both */
    uint16_t fl;                         /* IF_ */
    float g, k, a, b, c, r, f, q;        /* gain, sweep, mix a/b/c, ratio, filter f and q (or the model's own) */
    uint32_t n1, n2;                     /* the model's whole numbers (click times, bits, burst period, mask) */
} ik_md;

/* the model of voice v in kit kit: the same as the old render's tree, branch for branch */
static void ik_model(uint32_t kit, uint32_t v, ik_md *d)
{
    ik_md z = {IM_SINE, IC_NONE, 2, 0, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0, 0};
    *d = z;
    if (kit == 4u) {                     /* PULSE: no decay of its own */
        d->dec = 0;
        if (v == 0u || v == 8u || v == 9u) { d->m = IM_SUB; return; }
        if (v == 1u) { d->dec = 1; return; }
        if (v == 2u) { d->m = IM_CLICK; d->n1 = 4; d->n2 = 10; d->a = 0.95f; d->b = -0.75f; return; }
        if (v == 6u) { d->m = IM_NOISE; d->fl = IF_NOATK | IF_NOAMP | IF_NOISE; d->a = 1.0f; d->f = 0.50f; d->q = 0.70f; d->g = 0.80f; return; }
        d->fl = IF_NOATK | IF_NOAMP; d->g = 0.68f;   /* 3, 4, 5, 7, 10, 11 */
        return;
    }
    if (v >= 8u) {                       /* the extra four, every kit but PULSE */
        if (v == 8u || v == 9u) { d->g = 0.90f; d->k = 0.65f; return; }
        if (v == 10u) { d->m = IM_NOISE; d->fl = IF_METAL | IF_NOISE; d->a = 0.35f; d->b = 0.65f; d->f = 0.36f; d->q = 0.55f; d->g = 0.95f; return; }
        d->m = IM_FM; d->c = 0.35f; d->g = 0.85f; d->r = 2.13f;
        return;
    }
    switch (kit) {
    case 0:                              /* GLITCH */
        switch (v) {
        case 0: return;
        case 1: d->m = IM_CLICK; d->n1 = 5; d->n2 = 16; d->a = 0.95f; d->b = -0.45f; return;
        case 2: case 3: d->fl = IF_NOATK; d->g = 0.62f; return;
        case 4: d->m = IM_GATE; return;
        case 5: d->m = IM_NOISE; d->fl = IF_NOATK | IF_NOISE; d->a = 1.0f; d->f = 0.45f; d->q = 0.7f; return;
        case 6: d->m = IM_BITS; d->n1 = 17; d->n2 = 2; d->g = 0.55f; return;
        default: d->m = IM_FM; d->c = 0.42f; d->g = 0.72f; d->r = 2.71828f; return;
        }
    case 1: case 2: {                    /* TR-808, TR-909 */
        int n9 = kit == 2u;
        switch (v) {
        case 0: d->k = n9 ? 3.2f : 2.6f; if (n9) { d->clip = IC_POST; d->c = 1.28f; } return;
        case 1: d->m = IM_SN808; d->fl = IF_NOISE; d->f = n9 ? 0.34f : 0.26f; d->q = 0.85f; d->g = n9 ? 1.05f : 0.85f; return;
        case 2: d->g = 0.92f; d->k = 0.75f; return;
        case 3: d->m = IM_CLAP; d->fl = IF_NOISE; d->f = 0.18f; d->q = 0.55f; d->n1 = 440; d->g = 1.35f; return;
        case 4: if (!n9) { d->m = IM_COWB; d->g = 1.1f; d->r = 1.4815f; return; }
                d->m = IM_TWO; d->a = 0.7f; d->b = 0.3f; d->r = 0.38f; return;
        case 5: case 6: d->m = IM_NOISE; d->fl = IF_METAL | IF_NOISE; d->a = 0.22f; d->b = 0.78f; d->f = n9 ? 0.55f : 0.48f; d->q = 0.72f; d->g = 0.85f; return;
        default: if (!n9) { d->g = 0.85f; return; }
                 d->m = IM_NOISE; d->fl = IF_METAL | IF_BP; d->b = 1.0f; d->f = 0.42f; d->q = 0.45f; d->g = 0.95f; return;
        }
    }
    case 3:                              /* INDUST */
        switch (v) {
        case 0: d->clip = IC_PRE; d->c = 2.2f; d->k = 3.4f; return;
        case 2: d->k = 12.0f; d->fl = IF_SQ; return;
        case 3: case 5: d->m = IM_SH; d->g = 0.75f; return;
        case 6: d->m = IM_BITS; d->n1 = 23; d->n2 = 3; d->g = 0.65f; return;
        default: d->m = IM_FM; d->c = 0.80f; d->g = 0.82f; d->r = 3.17f; return;
        }
    case 5: case 6: {                    /* CR-78, DUB */
        int dub = kit == 6u;
        switch (v) {
        case 0: d->k = dub ? 1.4f : 1.8f; return;
        case 1: case 4: d->g = 0.86f; return;
        case 2: d->g = 0.86f; d->k = 0.55f; return;
        case 3: case 5: d->m = IM_NOISE; d->fl = IF_NOISE | (!dub && v == 3u ? IF_TREM : 0); d->a = 1.0f; d->f = 0.42f; d->q = 0.75f; d->g = 0.78f; return;
        default: d->m = IM_NOISE; d->fl = IF_METAL; d->b = dub ? 0.45f : 1.0f; d->c = dub ? 0.55f : 0.0f; d->f = dub ? 0.35f : 0.52f; d->q = 0.65f; d->g = 0.82f; d->r = 1.0f; return;
        }
    }
    case 7:                              /* 8-BIT */
        switch (v) {
        case 0: d->m = IM_TRI; d->g = 0.88f; d->k = 2.8f; return;
        case 1: case 5: case 6: d->m = IM_NBIT; d->n1 = v == 1u ? 7u : 3u; return;
        default: d->m = IM_SQR; d->a = v == 4u ? 0.25f : 0.5f; d->n1 = v == 3u ? 1100u : v == 7u ? 900u : 0xFFFFFFFFu;
                 d->r = v == 3u ? 1.5f : 1.333f; return;
        }
    case 8:                              /* UTOPIA */
        switch (v) {
        case 0: d->g = 1.15f; d->k = 1.8f; return;
        case 1: d->m = IM_SN2; d->fl = IF_NOISE; d->a = 0.65f; d->b = 0.65f; d->f = 0.34f; d->q = 0.55f; d->k = 0.5f; return;
        case 2: d->m = IM_FM; d->fl = IF_AMPIDX; d->c = 0.55f; d->g = 0.92f; d->r = 2.756f; return;
        case 3: d->m = IM_TWO; d->a = 0.6f; d->b = 0.4f; d->g = 0.85f; d->r = 1.618f; return;
        case 4: d->m = IM_FM; d->fl = IF_AMPIDX; d->c = 0.35f; d->g = 0.95f; d->r = 3.98f; return;
        case 5: d->m = IM_NOISE; d->fl = IF_NOISE; d->a = 1.0f; d->f = 0.45f; d->q = 0.72f; d->g = 0.78f; return;
        case 6: d->m = IM_NOISE; d->fl = IF_NOISE | IF_METAL; d->a = 0.45f; d->b = 0.55f; d->f = 0.52f; d->q = 0.72f; d->g = 0.78f; return;
        default: d->m = IM_TWO; d->a = 0.72f; d->b = 0.28f; d->g = 0.75f; d->r = 2.003f; return;
        }
    case 10:                             /* SCINTILLA ACID: 909's times, harder: the kick clipped, a brighter snare and
                                          * clap, noisier hats; the whole kit driven a little (ikeda_render) */
        switch (v) {
        case 0: d->k = 3.6f; d->clip = IC_POST; d->c = 2.0f; return;
        case 1: d->m = IM_SN808; d->fl = IF_NOISE; d->f = 0.40f; d->q = 0.70f; d->g = 1.20f; return;
        case 2: d->g = 0.92f; d->k = 0.75f; return;
        case 3: d->m = IM_CLAP; d->fl = IF_NOISE; d->f = 0.22f; d->q = 0.50f; d->n1 = 380; d->g = 1.40f; return;
        case 4: d->m = IM_TWO; d->a = 0.7f; d->b = 0.3f; d->r = 0.38f; return;
        case 5: case 6: d->m = IM_NOISE; d->fl = IF_METAL | IF_NOISE; d->a = 0.30f; d->b = 0.70f; d->f = 0.62f; d->q = 0.60f; d->g = 0.90f; return;
        default: d->m = IM_NOISE; d->fl = IF_METAL | IF_BP; d->b = 1.0f; d->f = 0.46f; d->q = 0.40f; d->g = 0.95f; return;
        }
    case 11:                             /* SCINTILLA FUZZ: INDUST's times, everything rough: the kick clipped hard, a
                                          * dropping snare, a square zap, crushed noise, 1-bit hats, the kit driven hard */
        switch (v) {
        case 0: d->clip = IC_PRE; d->c = 4.0f; d->k = 3.8f; return;
        case 1: d->m = IM_SN2; d->fl = IF_NOISE; d->a = 0.70f; d->b = 0.90f; d->f = 0.30f; d->q = 0.50f; d->k = 0.8f; return;
        case 2: d->k = 16.0f; d->fl = IF_SQ; return;
        case 3: d->m = IM_SH; d->g = 0.85f; return;
        case 4: d->m = IM_FM; d->c = 1.60f; d->g = 0.80f; d->r = 1.41f; return;
        case 5: d->m = IM_NBIT; d->n1 = 1u; return;
        case 6: d->m = IM_BITS; d->n1 = 29; d->n2 = 2; d->g = 0.60f; return;
        default: d->m = IM_FM; d->c = 1.20f; d->g = 0.80f; d->r = 3.17f; return;
        }
    case 12:                             /* SCINTILLA LEGNI */
        switch (v) {
        case 0: d->k = 1.2f; d->g = 0.95f; return;                        /* soft kick: a sine, a little sweep */
        case 1: d->g = 0.70f; return;                                     /* claves: a pure high sine, short */
        case 2: case 3: d->m = IM_FM; d->c = 0.55f; d->g = 0.80f; d->r = 2.3f; return;   /* wood blocks */
        case 4: d->m = IM_TWO; d->a = 0.8f; d->b = 0.2f; d->g = 0.85f; d->r = 4.0f; return;   /* marimba */
        case 5: d->m = IM_NOISE; d->fl = IF_NOISE; d->a = 1.0f; d->f = 0.62f; d->q = 0.70f; d->g = 0.55f; return;   /* shaker */
        case 6: d->m = IM_FM; d->c = 0.90f; d->g = 0.50f; d->r = 3.5f; return;   /* bell */
        default: d->m = IM_CLAP; d->fl = IF_NOISE; d->f = 0.20f; d->q = 0.55f; d->n1 = 420; d->g = 1.20f; return;   /* hands */
        }
    case 13:                             /* SCINTILLA TRIBALE */
        switch (v) {
        case 0: d->clip = IC_PRE; d->c = 1.6f; d->k = 1.6f; return;       /* big drum */
        case 1: d->m = IM_SN2; d->fl = IF_NOISE; d->a = 0.6f; d->b = 0.8f; d->f = 0.35f; d->q = 0.45f; d->k = 0.6f; return;   /* slap */
        case 2: d->k = 0.5f; d->g = 0.90f; return;                        /* djembe tone */
        case 3: d->k = 0.7f; d->g = 0.95f; return;                        /* low tom */
        case 4: d->m = IM_NOISE; d->fl = IF_NOISE; d->a = 1.0f; d->f = 0.62f; d->q = 0.70f; d->g = 0.55f; return;   /* shaker */
        case 5: d->k = 1.0f; d->g = 0.90f; return;                        /* talking drum */
        case 6: d->m = IM_TWO; d->a = 0.6f; d->b = 0.4f; d->g = 0.75f; d->r = 1.5f; return;   /* agogo */
        default: d->m = IM_CLICK; d->n1 = 5; d->n2 = 14; d->a = 0.9f; d->b = -0.5f; return;   /* stick */
        }
    default:                             /* 9: BLAZE */
        switch (v) {
        case 0: d->clip = IC_THUMP; d->c = 1.25f; d->k = 2.4f; return;
        case 1: d->m = IM_SN2; d->fl = IF_NOISE; d->a = 0.55f; d->b = 0.85f; d->f = 0.28f; d->q = 0.65f; d->k = 0.6f; return;
        case 2: d->m = IM_TWO; d->a = 0.75f; d->b = 0.25f; d->g = 0.90f; d->r = 0.42f; return;
        case 3: d->m = IM_CLAP; d->fl = IF_NOISE; d->f = 0.16f; d->q = 0.52f; d->n1 = 460; d->g = 1.28f; return;
        case 4: d->g = 0.95f; d->k = 0.55f; return;
        case 5: d->m = IM_NOISE; d->fl = IF_NOISE | IF_METAL; d->a = 0.60f; d->b = 0.40f; d->f = 0.54f; d->q = 0.72f; d->g = 0.82f; return;
        case 6: d->m = IM_NOISE; d->fl = IF_NOISE | IF_METAL; d->a = 0.28f; d->b = 0.72f; d->f = 0.46f; d->q = 0.72f; d->g = 0.82f; return;
        default: d->m = IM_NOISE; d->fl = IF_METAL | IF_BP; d->b = 1.0f; d->f = 0.44f; d->q = 0.48f; d->g = 0.88f; return;
        }
    }
}

static inline float ik_rnd(uint32_t *s)
{
    uint32_t x = *s;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *s = x;
    return (float)(x & 0xFFFFu) * (1.0f / 65536.0f);
}

/* One voice over samples [i, e) of the chunk, into L and R: until e or until it ends (active cleared). Its state in
 * locals; each sample as the old render made it: the end check, ATTACK's 48-sample ramp, the model, the decay, the
 * accent, the pan. */
static void ik_voice(ikeda_engine_t *ik, ikeda_voice_t *vc, const ik_md *d, const float *metal, float *L, float *R,
                     uint32_t i, uint32_t e)
{
    float ph = vc->ph, ph2 = vc->ph2, amp = vc->amp_env, pe = vc->p_env, lp = vc->lp, bp = vc->bp;
    const float inc = vc->inc, ad = vc->amp_dec, pd = vc->p_dec, env = vc->env, pl = vc->pan_l, pr = vc->pan_r;
    uint32_t age = vc->age, rng = ik->rng;
    const uint32_t dur = vc->dur, dec = d->dec;
    const float g = d->g, k = d->k, a = d->a, b = d->b, c = d->c, r = d->r, f = d->f, q = d->q;
    const int noatk = (d->fl & IF_NOATK) != 0, noamp = (d->fl & IF_NOAMP) != 0;
    uint32_t j;

#define IK_FRAME_IN                                                                                                    \
    for (j = i; j < e; j++) {                                                                                         \
        float s, atk;                                                                                                 \
        if (age >= dur || amp < 0.0008f) {                                                                            \
            vc->active = 0;                                                                                           \
            break;                                                                                                    \
        }                                                                                                             \
        atk = (age < 48u) ? ((float)age * (1.0f / 48.0f)) : 1.0f;                                                     \
        (void)atk;
#define IK_FRAME_OUT                                                                                                   \
        if (dec) {                                                                                                    \
            amp *= ad;                                                                                                \
            if (dec == 2u)                                                                                            \
                pe *= pd;                                                                                             \
        }                                                                                                             \
        s *= env;                                                                                                     \
        L[j] += s * pl;                                                                                               \
        R[j] += s * pr;                                                                                               \
        age++;                                                                                                        \
    }
#define IK_WRAP(x) if ((x) >= 1.0f) (x) -= 1.0f

    switch (d->m) {
    case IM_SINE: {
        const float am = noatk ? 1.0f : 0.0f, em = noamp ? 1.0f : 0.0f;   /* (1: that factor left out, as x * 1 is x) */
        const int sq = (d->fl & IF_SQ) != 0, clip = d->clip;
        IK_FRAME_IN
            float sw = k * pe;
            float aa = am != 0.0f ? 1.0f : atk, ee = em != 0.0f ? 1.0f : amp;
            if (clip == IC_PRE)
                s = ik_softclip(ik_sin(ph) * c) * aa * ee;
            else if (clip == IC_THUMP) {
                float thump = (age < 90u) ? ((float)(90u - age) * (0.28f / 90.0f)) : 0.0f;
                s = ik_softclip((ik_sin(ph) + thump) * c) * aa * ee;
            } else {
                s = ik_sin(ph) * aa * ee * g;
                if (clip == IC_POST)
                    s = ik_softclip(s * c);
            }
            if (sq)
                sw = sw * pe;
            ph += inc * (1.0f + sw);
            IK_WRAP(ph);
        IK_FRAME_OUT
        break;
    }
    case IM_SUB: {
        const uint32_t from = (uint32_t)((float)dur * 0.85f);   /* (lin_env under 0.14 only past here) */
        IK_FRAME_IN
            float sub_rel = 1.0f;
            if (age >= from) {
                float lin_env = 1.0f - (float)age / (float)dur;
                sub_rel = (lin_env < 0.14f) ? (lin_env * (1.0f / 0.14f)) : 1.0f;
            }
            lp += 0.025f * (sub_rel - lp);
            s = ik_sin(ph) * lp;
            ph += inc;
            IK_WRAP(ph);
        IK_FRAME_OUT
        break;
    }
    case IM_FM: {
        const int ampidx = (d->fl & IF_AMPIDX) != 0;
        const float r2 = inc * r;
        IK_FRAME_IN
            float x = ik_sin(ph2) * c;
            if (ampidx)
                x = x * amp;
            s = ik_sin(ph + x) * atk * amp * g;
            ph += inc;
            ph2 += r2;
            IK_WRAP(ph);
            IK_WRAP(ph2);
        IK_FRAME_OUT
        break;
    }
    case IM_TWO: {
        const float r2 = inc * r;
        IK_FRAME_IN
            s = (ik_sin(ph) * a + ik_sin(ph2) * b) * atk * amp * g;
            ph += inc;
            ph2 += r2;
            IK_WRAP(ph);
            IK_WRAP(ph2);
        IK_FRAME_OUT
        break;
    }
    case IM_SN808: {
        const float r2 = inc * 1.83f;
        IK_FRAME_IN
            float w = ik_rnd(&rng) * 2.0f - 1.0f, hp, body, snap;
            body = (ik_sin(ph) * 0.6f + ik_sin(ph2) * 0.4f) * pe * pe;
            hp = w - lp - q * bp;
            bp += f * hp;
            lp += f * bp;
            snap = bp * amp;
            s = (body * 0.75f + snap * g) * atk;
            ph += inc * (1.0f + 0.15f * pe);
            ph2 += r2;
            IK_WRAP(ph);
            IK_WRAP(ph2);
        IK_FRAME_OUT
        break;
    }
    case IM_SN2: {
        IK_FRAME_IN
            float w = ik_rnd(&rng) * 2.0f - 1.0f, hp, body, snap;
            body = ik_sin(ph) * a;
            hp = w - lp - q * bp;
            bp += f * hp;
            lp += f * bp;
            snap = bp * b;
            s = (body + snap) * atk * amp;
            ph += inc * (1.0f + k * pe);
            IK_WRAP(ph);
        IK_FRAME_OUT
        break;
    }
    case IM_NOISE: {
        const int nz = (d->fl & IF_NOISE) != 0, bpo = (d->fl & IF_BP) != 0, trem = (d->fl & IF_TREM) != 0;
        const float am = noatk ? 1.0f : 0.0f, em = noamp ? 1.0f : 0.0f;
        IK_FRAME_IN
            float w = nz ? ik_rnd(&rng) * 2.0f - 1.0f : 0.0f, src, hp, mod = 1.0f;
            float aa = am != 0.0f ? 1.0f : atk, ee = em != 0.0f ? 1.0f : amp;
            src = w * a + metal[j] * b;
            if (c != 0.0f)
                src = src + ik_sin(ph) * c;
            hp = src - lp - q * bp;
            bp += f * hp;
            lp += f * bp;
            if (trem)
                mod = 0.5f + 0.5f * ik_sin((float)(age & 255u) * (1.0f / 256.0f));
            s = (bpo ? bp : hp) * aa * ee * mod * g;
            if (r != 0.0f) {             /* (CR-78's and DUB's last two: their phase runs) */
                ph += inc;
                IK_WRAP(ph);
            }
        IK_FRAME_OUT
        break;
    }
    case IM_COWB: {
        const float r2 = inc * r;
        IK_FRAME_IN
            float sq = ((ph < 0.5f) ? 0.5f : -0.5f) + ((ph2 < 0.5f) ? 0.5f : -0.5f), hp;
            hp = sq - lp - 0.65f * bp;
            bp += 0.14f * hp;
            lp += 0.14f * bp;
            s = bp * atk * amp * g;
            ph += inc;
            ph2 += r2;
            IK_WRAP(ph);
            IK_WRAP(ph2);
        IK_FRAME_OUT
        break;
    }
    case IM_CLAP: {
        const uint32_t per = d->n1, burst = 3u * d->n1;
        const float iper = 1.0f / (float)per;
        uint32_t m = age % per;
        IK_FRAME_IN
            float w = ik_rnd(&rng) * 2.0f - 1.0f, hp, cenv = amp;
            hp = w - lp - q * bp;
            bp += f * hp;
            lp += f * bp;
            if (age < burst) {
                cenv = (1.0f - (float)m * iper);
                cenv *= cenv;
            }
            s = bp * cenv * g;
            if (++m == per)
                m = 0;
        IK_FRAME_OUT
        break;
    }
    case IM_CLICK: {
        const uint32_t t1 = d->n1, t2 = d->n2;
        IK_FRAME_IN
            s = (age < t1) ? a : (age < t2) ? b : 0.0f;
        IK_FRAME_OUT
        break;
    }
    case IM_GATE: {
        IK_FRAME_IN
            s = ((ph < 0.08f) ? 0.85f : 0.0f) * amp;
            ph += inc;
            IK_WRAP(ph);
        IK_FRAME_OUT
        break;
    }
    case IM_BITS: {
        const uint32_t mul = d->n1, sh = d->n2;
        IK_FRAME_IN
            uint32_t bit = ((age * mul) ^ (age >> sh)) & 3u;
            s = ((float)bit * 0.66f - 1.0f) * amp * g;
        IK_FRAME_OUT
        break;
    }
    case IM_SH: {
        IK_FRAME_IN
            float w = (age & 3u) == 0u ? (ik_rnd(&rng) * 2.0f - 1.0f) : bp;
            bp = w;
            s = w * atk * amp * g;
        IK_FRAME_OUT
        break;
    }
    case IM_NBIT: {
        const uint32_t mask = d->n1;
        IK_FRAME_IN
            if ((age & mask) == 0u) {
                (void)ik_rnd(&rng);
                bp = (rng & 1u) ? 0.72f : -0.72f;
            }
            s = bp * atk * amp;
        IK_FRAME_OUT
        break;
    }
    case IM_TRI: {
        IK_FRAME_IN
            float tri = (ph < 0.5f) ? (ph * 4.0f - 1.0f) : (3.0f - ph * 4.0f);
            s = tri * atk * amp * g;
            ph += inc * (1.0f + k * pe);
            IK_WRAP(ph);
        IK_FRAME_OUT
        break;
    }
    default: {                           /* IM_SQR */
        const uint32_t after = d->n1;
        IK_FRAME_IN
            float mult = age > after ? r : 1.0f;
            s = ((ph < a) ? 0.62f : -0.62f) * atk * amp;
            ph += inc * mult;
            IK_WRAP(ph);
        IK_FRAME_OUT
        break;
    }
    }
#undef IK_FRAME_IN
#undef IK_FRAME_OUT
#undef IK_WRAP
    vc->ph = ph;
    vc->ph2 = ph2;
    vc->amp_env = amp;
    vc->p_env = pe;
    vc->lp = lp;
    vc->bp = bp;
    vc->age = age;
    ik->rng = rng;
}

#define IK_CH 32u
#define IK_ACID_DRV 1.8f                 /* SCINTILLA: the kits ACID and FUZZ driven into the bus's clip, their level */
#define IK_FUZZ_DRV 4.0f                 /* evened with the others' (tools/scintilla/prove.sh livelli) */
#define IK_ACID_G 0.67f
#define IK_FUZZ_G 0.36f
static float L[IK_CH], R[IK_CH], metal[IK_CH];   /* a chunk: the voices' sum and the metal bank (static: the
                                                     * audio stack stays small, as FRASIL's buffers) */

void ikeda_render(ikeda_engine_t *ik, float *out_l, float *out_r, float *rev_l, float *rev_r, uint32_t nframes)
{
    uint32_t v, k, c0;
    float lvl, rsend, drv;
    uint32_t kit = ik->kit % IK_NKIT;
    if (ik->level <= 0.001f) return;
    {                                    /* noctis-bt: nessun colpo che suona: niente da calcolare (il banco metallico
                                          * avanza lo stesso, per restare in fase) */
        int any = 0;
        for (v = 0; v < IKEDA_NVOICES && !any; v++)
            any = ik->v[v].active || ik->v[v].rat_left;
        if (!any) {
            for (k = 0; k < 6u; k++) {
                float ph = G_m6[k] + M6_INC[k] * (float)nframes;
                G_m6[k] = ph - (float)(int32_t)ph;
            }
            return;
        }
    }
    lvl = ik->level * 0.38f * (kit == 10u ? IK_ACID_G : kit == 11u ? IK_FUZZ_G : 1.0f);
    drv = kit == 10u ? IK_ACID_DRV : kit == 11u ? IK_FUZZ_DRV : 1.0f;   /* (the others: x 1, as before) */
    rsend = ik->rev_send;

    for (c0 = 0; c0 < nframes; c0 += IK_CH) {
        uint32_t n = nframes - c0 < IK_CH ? nframes - c0 : IK_CH, i;
        ik_md md;
        int need = 0;
        for (v = 0; v < IKEDA_NVOICES; v++) {   /* (a model a voice, again below: a few lines a chunk, no RAM) */
            ikeda_voice_t *vc = &ik->v[v];
            if (!vc->active && vc->rat_left == 0u)
                continue;
            ik_model(kit, v, &md);
            need |= (md.fl & IF_METAL) != 0;
        }
        for (i = 0; i < n; i++) {        /* the shared metal bank, a step a sample, as before */
            float m = 0.0f;
            L[i] = R[i] = 0.0f;
            for (k = 0; k < 6u; k++) {
                G_m6[k] += M6_INC[k];
                if (G_m6[k] >= 1.0f) G_m6[k] -= 1.0f;
                if (need)
                    m += (G_m6[k] < 0.5f) ? 0.166f : -0.166f;
            }
            metal[i] = m;
        }
        for (v = 0; v < IKEDA_NVOICES; v++) {
            ikeda_voice_t *vc = &ik->v[v];
            uint32_t at = 0;
            int32_t rt;                  /* the next RATCHET's sample in this chunk (its timer as the old render ran it) */
            if (!vc->active && vc->rat_left == 0u)
                continue;
            ik_model(kit, v, &md);
            rt = vc->rat_left ? (int32_t)vc->rat_timer - 1 : (int32_t)IK_CH;
            for (;;) {
                uint32_t e = (vc->rat_left && rt < (int32_t)n) ? (uint32_t)rt : n;
                if (vc->active && at < e)
                    ik_voice(ik, vc, &md, metal, L, R, at, e);
                if (e >= n)
                    break;
                vc->rat_left--;          /* a RATCHET's hit, at the start of sample e */
                vc->active = 1;
                vc->age = 0;
                vc->amp_env = 1.0f;
                vc->p_env = 1.0f;
                at = e;
                rt = (int32_t)e + (int32_t)vc->rat_period;
            }
            if (vc->rat_left)
                vc->rat_timer = (uint16_t)(rt - (int32_t)n + 1);
        }
        for (i = 0; i < n; i++) {
            float sL = ik_softclip(L[i] * drv) * lvl, sR = ik_softclip(R[i] * drv) * lvl;
            out_l[c0 + i] += sL;
            out_r[c0 + i] += sR;
            if (rev_l && rev_r && rsend > 0.001f) {
                rev_l[c0 + i] += sL * rsend;
                rev_r[c0 + i] += sR * rsend;
            }
        }
    }
}

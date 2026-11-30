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

static inline float ik_sin(float ph)
{
    return fm_sinf(ph * IK_TWO_PI);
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
        int keep_ph = vc->active && (v_idx == 0u || ((ik->kit % 10u) == 4u && (v_idx == 8u || v_idx == 9u)));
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
        if ((ik->kit % 10u) == 4u) {     /* PULSE extra voices: 2 tuned held subs + 14kHz cut + low ping */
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
    } else switch (ik->kit % 10u) {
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

void ikeda_render(ikeda_engine_t *ik, float *out_l, float *out_r, float *rev_l, float *rev_r, uint32_t nframes)
{
    uint32_t i, v, k;
    float lvl, rsend;
    uint8_t kit = ik->kit % 10u;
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
    lvl = ik->level * 0.38f;
    rsend = ik->rev_send;

    for (i = 0; i < nframes; i++) {
        float sL = 0.0f, sR = 0.0f;
        /* Advance shared Roland 6-oscillator metallic bank once per sample */
        float metal = 0.0f;
        for (k = 0; k < 6u; k++) {
            G_m6[k] += M6_INC[k];
            if (G_m6[k] >= 1.0f) G_m6[k] -= 1.0f;
            metal += (G_m6[k] < 0.5f) ? 0.166f : -0.166f;
        }

        for (v = 0; v < IKEDA_NVOICES; v++) {
            ikeda_voice_t *vc = &ik->v[v];
            float s = 0.0f;
            float atk;
            if (!vc->active && vc->rat_left == 0u) continue;

            if (vc->rat_left > 0u) {
                if (vc->rat_timer > 0u) vc->rat_timer--;
                if (vc->rat_timer == 0u) {
                    vc->rat_left--;
                    vc->rat_timer = vc->rat_period;
                    vc->active = 1;
                    vc->age = 0;
                    vc->amp_env = 1.0f;
                    vc->p_env = 1.0f;
                }
            }
            if (!vc->active) continue;
            if (vc->age >= vc->dur || vc->amp_env < 0.0008f) {
                vc->active = 0;
                continue;
            }
            atk = (vc->age < 48u) ? ((float)vc->age * (1.0f / 48.0f)) : 1.0f;

            if (v >= 8u) { /* Voices 8..11: PULSE tuned subs & clicks OR Mid Tom / High Tom / Crash / Perc */
                if (kit == 4u) {
                    float lin_env = 1.0f - (float)vc->age / (float)vc->dur;
                    if (v == 8u || v == 9u) {
                        float sub_rel = (lin_env < 0.14f) ? (lin_env * (1.0f / 0.14f)) : 1.0f;
                        vc->lp += 0.025f * (sub_rel - vc->lp);
                        s = ik_sin(vc->ph) * vc->lp;
                    } else {
                        s = ik_sin(vc->ph) * 0.68f;
                    }
                    vc->ph += vc->inc;
                    if (vc->ph >= 1.0f) vc->ph -= 1.0f;
                } else if (v == 8u || v == 9u) { /* Mid Tom & High Tom (exponential pitch sweep) */
                    s = ik_sin(vc->ph) * atk * vc->amp_env * 0.90f;
                    vc->ph += vc->inc * (1.0f + 0.65f * vc->p_env);
                    if (vc->ph >= 1.0f) vc->ph -= 1.0f;
                } else if (v == 10u) { /* Crash Cymbal (6-osc metallic + shimmer noise through HP SVF) */
                    float w = ik_frand(ik) * 2.0f - 1.0f;
                    s = ik_svf_hp(vc, metal * 0.65f + w * 0.35f, 0.36f, 0.55f) * atk * vc->amp_env * 0.95f;
                } else { /* Extra Perc (FM bell / shaker / conga) */
                    float p = vc->ph + ik_sin(vc->ph2) * 0.35f;
                    s = ik_sin(p) * atk * vc->amp_env * 0.85f;
                    vc->ph += vc->inc;
                    vc->ph2 += vc->inc * 2.13f;
                    if (vc->ph >= 1.0f) vc->ph -= 1.0f;
                    if (vc->ph2 >= 1.0f) vc->ph2 -= 1.0f;
                }
            } else if (kit == 0u) { /* GLITCH */
                switch (v) {
                    case 0: { /* Fixed-pitch 44Hz pure sub-sine */
                        s = ik_sin(vc->ph) * atk * vc->amp_env;
                        vc->ph += vc->inc;
                        if (vc->ph >= 1.0f) vc->ph -= 1.0f;
                        break;
                    }
                    case 1:
                        s = (vc->age < 5u) ? 0.95f : (vc->age < 16u) ? -0.45f : 0.0f;
                        break;
                    case 2:
                    case 3:
                        s = ik_sin(vc->ph) * vc->amp_env * 0.62f;
                        vc->ph += vc->inc;
                        if (vc->ph >= 1.0f) vc->ph -= 1.0f;
                        break;
                    case 4:
                        s = ((vc->ph < 0.08f) ? 0.85f : 0.0f) * vc->amp_env;
                        vc->ph += vc->inc;
                        if (vc->ph >= 1.0f) vc->ph -= 1.0f;
                        break;
                    case 5: {
                        float w = ik_frand(ik) * 2.0f - 1.0f;
                        s = ik_svf_hp(vc, w, 0.45f, 0.7f) * vc->amp_env;
                        break;
                    }
                    case 6: {
                        uint32_t bit = ((vc->age * 17u) ^ (vc->age >> 2)) & 3u;
                        s = ((float)bit * 0.66f - 1.0f) * vc->amp_env * 0.55f;
                        break;
                    }
                    default: {
                        float p = vc->ph + ik_sin(vc->ph2) * 0.42f;
                        s = ik_sin(p) * atk * vc->amp_env * 0.72f;
                        vc->ph += vc->inc;
                        vc->ph2 += vc->inc * 2.71828f;
                        if (vc->ph >= 1.0f) vc->ph -= 1.0f;
                        if (vc->ph2 >= 1.0f) vc->ph2 -= 1.0f;
                        break;
                    }
                }
            } else if (kit == 1u || kit == 2u) { /* TR-808 & TR-909 */
                int is909 = (kit == 2u);
                switch (v) {
                    case 0: { /* True exponential pitch-sweep pure sine Kick */
                        float sweep = (is909 ? 3.2f : 2.6f) * vc->p_env;
                        s = ik_sin(vc->ph) * atk * vc->amp_env;
                        if (is909) s = ik_softclip(s * 1.28f);
                        vc->ph += vc->inc * (1.0f + sweep);
                        if (vc->ph >= 1.0f) vc->ph -= 1.0f;
                        break;
                    }
                    case 1: { /* Dual-body Snare (180+330Hz / 205+340Hz) + SVF bandpass noise */
                        float w = ik_frand(ik) * 2.0f - 1.0f;
                        float body = (ik_sin(vc->ph) * 0.6f + ik_sin(vc->ph2) * 0.4f) * vc->p_env * vc->p_env;
                        float snap = ik_svf_bp(vc, w, is909 ? 0.34f : 0.26f, 0.85f) * vc->amp_env;
                        s = (body * 0.75f + snap * (is909 ? 1.05f : 0.85f)) * atk;
                        vc->ph += vc->inc * (1.0f + 0.15f * vc->p_env);
                        vc->ph2 += vc->inc * 1.83f;
                        if (vc->ph >= 1.0f) vc->ph -= 1.0f;
                        if (vc->ph2 >= 1.0f) vc->ph2 -= 1.0f;
                        break;
                    }
                    case 2: { /* Exponential pitch-sweep Tom */
                        s = ik_sin(vc->ph) * atk * vc->amp_env * 0.92f;
                        vc->ph += vc->inc * (1.0f + 0.75f * vc->p_env);
                        if (vc->ph >= 1.0f) vc->ph -= 1.0f;
                        break;
                    }
                    case 3: { /* Authentic 3-burst SVF 1100Hz Handclap */
                        float w = ik_frand(ik) * 2.0f - 1.0f;
                        float bp = ik_svf_bp(vc, w, 0.18f, 0.55f);
                        float cenv = vc->amp_env;
                        if (vc->age < 1320u) {
                            uint32_t m = vc->age % 440u;
                            cenv = (1.0f - (float)m * (1.0f / 440.0f));
                            cenv *= cenv;
                        }
                        s = bp * cenv * 1.35f;
                        break;
                    }
                    case 4: { /* 808 Cowbell (540+800Hz BP squares) / 909 Rimshot */
                        if (!is909) {
                            float sq = ((vc->ph < 0.5f) ? 0.5f : -0.5f) + ((vc->ph2 < 0.5f) ? 0.5f : -0.5f);
                            s = ik_svf_bp(vc, sq, 0.14f, 0.65f) * atk * vc->amp_env * 1.1f;
                            vc->ph += vc->inc;
                            vc->ph2 += vc->inc * 1.4815f;
                            if (vc->ph >= 1.0f) vc->ph -= 1.0f;
                            if (vc->ph2 >= 1.0f) vc->ph2 -= 1.0f;
                        } else {
                            s = (ik_sin(vc->ph) * 0.7f + ik_sin(vc->ph2) * 0.3f) * atk * vc->amp_env;
                            vc->ph += vc->inc;
                            vc->ph2 += vc->inc * 0.38f;
                            if (vc->ph >= 1.0f) vc->ph -= 1.0f;
                            if (vc->ph2 >= 1.0f) vc->ph2 -= 1.0f;
                        }
                        break;
                    }
                    case 5:
                    case 6: { /* Authentic 6-osc metallic Roland Hi-Hats through HP SVF */
                        float w = ik_frand(ik) * 2.0f - 1.0f;
                        float src = metal * 0.78f + w * 0.22f;
                        s = ik_svf_hp(vc, src, is909 ? 0.55f : 0.48f, 0.72f) * atk * vc->amp_env * 0.85f;
                        break;
                    }
                    default: { /* 808 Rimshot / 909 Metallic Ride Cymbal */
                        if (!is909) {
                            s = ik_sin(vc->ph) * atk * vc->amp_env * 0.85f;
                            vc->ph += vc->inc;
                            if (vc->ph >= 1.0f) vc->ph -= 1.0f;
                        } else {
                            s = ik_svf_bp(vc, metal, 0.42f, 0.45f) * atk * vc->amp_env * 0.95f;
                        }
                        break;
                    }
                }
            } else if (kit == 3u) { /* INDUST */
                switch (v) {
                    case 0: {
                        s = ik_softclip(ik_sin(vc->ph) * 2.2f) * atk * vc->amp_env;
                        vc->ph += vc->inc * (1.0f + 3.4f * vc->p_env);
                        if (vc->ph >= 1.0f) vc->ph -= 1.0f;
                        break;
                    }
                    case 2:
                        s = ik_sin(vc->ph) * atk * vc->amp_env;
                        vc->ph += vc->inc * (1.0f + 12.0f * vc->p_env * vc->p_env);
                        if (vc->ph >= 1.0f) vc->ph -= 1.0f;
                        break;
                    case 3:
                    case 5: {
                        float w = (vc->age & 3u) == 0u ? (ik_frand(ik) * 2.0f - 1.0f) : vc->bp;
                        vc->bp = w;
                        s = w * atk * vc->amp_env * 0.75f;
                        break;
                    }
                    case 6: {
                        uint32_t bit = ((vc->age * 23u) ^ (vc->age >> 3)) & 3u;
                        s = ((float)bit * 0.66f - 1.0f) * vc->amp_env * 0.65f;
                        break;
                    }
                    default: {
                        float p = vc->ph + ik_sin(vc->ph2) * 0.80f;
                        s = ik_sin(p) * atk * vc->amp_env * 0.82f;
                        vc->ph += vc->inc;
                        vc->ph2 += vc->inc * 3.17f;
                        if (vc->ph >= 1.0f) vc->ph -= 1.0f;
                        if (vc->ph2 >= 1.0f) vc->ph2 -= 1.0f;
                        break;
                    }
                }
            } else if (kit == 4u) { /* PULSE: v0 long held pure sine, v1 fast short pure sine, v2..v7 razor-cut clicks */
                float lin_env = 1.0f - (float)vc->age / (float)vc->dur;
                switch (v) {
                    case 0: {
                        float sub_rel = (lin_env < 0.14f) ? (lin_env * (1.0f / 0.14f)) : 1.0f;
                        vc->lp += 0.025f * (sub_rel - vc->lp);
                        s = ik_sin(vc->ph) * vc->lp;
                        vc->ph += vc->inc;
                        if (vc->ph >= 1.0f) vc->ph -= 1.0f;
                        break;
                    }
                    case 1: { /* Fast short pure sine kick for rapid playing */
                        s = ik_sin(vc->ph) * atk * vc->amp_env;
                        vc->amp_env *= vc->amp_dec;
                        vc->ph += vc->inc;
                        if (vc->ph >= 1.0f) vc->ph -= 1.0f;
                        break;
                    }
                    case 2:
                        s = (vc->age < 4u) ? 0.95f : (vc->age < 10u) ? -0.75f : 0.0f;
                        break;
                    case 3:
                    case 4:
                    case 5:
                    case 7:
                        s = ik_sin(vc->ph) * 0.68f;
                        vc->ph += vc->inc;
                        if (vc->ph >= 1.0f) vc->ph -= 1.0f;
                        break;
                    default: {
                        float w = ik_frand(ik) * 2.0f - 1.0f;
                        s = ik_svf_hp(vc, w, 0.50f, 0.70f) * 0.80f;
                        break;
                    }
                }
            } else if (kit == 5u || kit == 6u) { /* CR-78 & DUB */
                int isdub = (kit == 6u);
                switch (v) {
                    case 0: {
                        s = ik_sin(vc->ph) * atk * vc->amp_env;
                        vc->ph += vc->inc * (1.0f + (isdub ? 1.4f : 1.8f) * vc->p_env);
                        if (vc->ph >= 1.0f) vc->ph -= 1.0f;
                        break;
                    }
                    case 1:
                    case 2:
                    case 4: {
                        s = ik_sin(vc->ph) * atk * vc->amp_env * 0.86f;
                        vc->ph += vc->inc * (v == 2 ? (1.0f + 0.55f * vc->p_env) : 1.0f);
                        if (vc->ph >= 1.0f) vc->ph -= 1.0f;
                        break;
                    }
                    case 3:
                    case 5: {
                        float w = ik_frand(ik) * 2.0f - 1.0f;
                        float mod = (!isdub && v == 3) ? (0.5f + 0.5f * ik_sin((float)(vc->age & 255u) * (1.0f / 256.0f))) : 1.0f;
                        s = ik_svf_hp(vc, w, 0.42f, 0.75f) * atk * vc->amp_env * mod * 0.78f;
                        break;
                    }
                    default: {
                        float src = isdub ? (ik_sin(vc->ph) * 0.55f + metal * 0.45f) : metal;
                        s = ik_svf_hp(vc, src, isdub ? 0.35f : 0.52f, 0.65f) * atk * vc->amp_env * 0.82f;
                        vc->ph += vc->inc;
                        if (vc->ph >= 1.0f) vc->ph -= 1.0f;
                        break;
                    }
                }
            } else if (kit == 7u) { /* 8-BIT */
                switch (v) {
                    case 0: {
                        float tri = (vc->ph < 0.5f) ? (vc->ph * 4.0f - 1.0f) : (3.0f - vc->ph * 4.0f);
                        s = tri * atk * vc->amp_env * 0.88f;
                        vc->ph += vc->inc * (1.0f + 2.8f * vc->p_env);
                        if (vc->ph >= 1.0f) vc->ph -= 1.0f;
                        break;
                    }
                    case 1:
                    case 5:
                    case 6: {
                        uint32_t mask = (v == 1) ? 7u : 3u;
                        if ((vc->age & mask) == 0u)
                            vc->bp = (ik_xorshift(ik) & 1u) ? 0.72f : -0.72f;
                        s = vc->bp * atk * vc->amp_env;
                        break;
                    }
                    default: {
                        float duty = (v == 4) ? 0.25f : 0.5f;
                        float mult = (v == 3 && vc->age > 1100u) ? 1.5f : (v == 7 && vc->age > 900u) ? 1.333f : 1.0f;
                        s = ((vc->ph < duty) ? 0.62f : -0.62f) * atk * vc->amp_env;
                        vc->ph += vc->inc * mult;
                        if (vc->ph >= 1.0f) vc->ph -= 1.0f;
                        break;
                    }
                }
            } else if (kit == 8u) { /* UTOPIA (Channel 4): organic-paranoia percussion */
                switch (v) {
                    case 0: { /* Heartbeat deep sub-thump */
                        s = ik_sin(vc->ph) * atk * vc->amp_env * 1.15f;
                        vc->ph += vc->inc * (1.0f + 1.8f * vc->p_env);
                        if (vc->ph >= 1.0f) vc->ph -= 1.0f;
                        break;
                    }
                    case 1: { /* Dry clinical wood-snare */
                        float w = ik_frand(ik) * 2.0f - 1.0f;
                        float body = ik_sin(vc->ph) * 0.65f;
                        float snap = ik_svf_bp(vc, w, 0.34f, 0.55f) * 0.65f;
                        s = (body + snap) * atk * vc->amp_env;
                        vc->ph += vc->inc * (1.0f + 0.5f * vc->p_env);
                        if (vc->ph >= 1.0f) vc->ph -= 1.0f;
                        break;
                    }
                    case 2: { /* Hollow bamboo / woodblock click */
                        float fm = ik_sin(vc->ph + ik_sin(vc->ph2) * 0.55f * vc->amp_env);
                        s = fm * atk * vc->amp_env * 0.92f;
                        vc->ph += vc->inc;
                        vc->ph2 += vc->inc * 2.756f;
                        if (vc->ph >= 1.0f) vc->ph -= 1.0f;
                        if (vc->ph2 >= 1.0f) vc->ph2 -= 1.0f;
                        break;
                    }
                    case 3: { /* Eerie metallic pipe clang */
                        s = (ik_sin(vc->ph) * 0.6f + ik_sin(vc->ph2) * 0.4f) * atk * vc->amp_env * 0.85f;
                        vc->ph += vc->inc;
                        vc->ph2 += vc->inc * 1.618f;
                        if (vc->ph >= 1.0f) vc->ph -= 1.0f;
                        if (vc->ph2 >= 1.0f) vc->ph2 -= 1.0f;
                        break;
                    }
                    case 4: { /* Woody FM marimba / kalimba perc */
                        s = ik_sin(vc->ph + ik_sin(vc->ph2) * 0.35f * vc->amp_env) * atk * vc->amp_env * 0.95f;
                        vc->ph += vc->inc;
                        vc->ph2 += vc->inc * 3.98f;
                        if (vc->ph >= 1.0f) vc->ph -= 1.0f;
                        if (vc->ph2 >= 1.0f) vc->ph2 -= 1.0f;
                        break;
                    }
                    case 5:
                    case 6: { /* Breathy brushed shaker / eerie shimmer hat */
                        float w = ik_frand(ik) * 2.0f - 1.0f;
                        float src = (v == 5) ? w : (w * 0.45f + metal * 0.55f);
                        s = ik_svf_hp(vc, src, v == 5 ? 0.45f : 0.52f, 0.72f) * atk * vc->amp_env * 0.78f;
                        break;
                    }
                    default: { /* Haunting glass chime / sonar ping */
                        s = (ik_sin(vc->ph) * 0.72f + ik_sin(vc->ph2) * 0.28f) * atk * vc->amp_env * 0.75f;
                        vc->ph += vc->inc;
                        vc->ph2 += vc->inc * 2.003f;
                        if (vc->ph >= 1.0f) vc->ph -= 1.0f;
                        if (vc->ph2 >= 1.0f) vc->ph2 -= 1.0f;
                        break;
                    }
                }
            } else { /* 9: BLAZE — warm French deep house / emotional club kit */
                switch (v) {
                    case 0: { /* Warm velvety club kick (round 52Hz sub + smooth punch) */
                        float body = ik_sin(vc->ph);
                        float thump = (vc->age < 90u) ? ((float)(90u - vc->age) * (0.28f / 90.0f)) : 0.0f;
                        s = ik_softclip((body + thump) * 1.25f) * atk * vc->amp_env;
                        vc->ph += vc->inc * (1.0f + 2.4f * vc->p_env);
                        if (vc->ph >= 1.0f) vc->ph -= 1.0f;
                        break;
                    }
                    case 1: { /* Soulful warm house snare */
                        float w = ik_frand(ik) * 2.0f - 1.0f;
                        float body = ik_sin(vc->ph) * 0.55f;
                        float wire = ik_svf_bp(vc, w, 0.28f, 0.65f) * 0.85f;
                        s = (body + wire) * atk * vc->amp_env;
                        vc->ph += vc->inc * (1.0f + 0.6f * vc->p_env);
                        if (vc->ph >= 1.0f) vc->ph -= 1.0f;
                        break;
                    }
                    case 2: { /* Crisp woody house rimshot */
                        s = (ik_sin(vc->ph) * 0.75f + ik_sin(vc->ph2) * 0.25f) * atk * vc->amp_env * 0.90f;
                        vc->ph += vc->inc;
                        vc->ph2 += vc->inc * 0.42f;
                        if (vc->ph >= 1.0f) vc->ph -= 1.0f;
                        if (vc->ph2 >= 1.0f) vc->ph2 -= 1.0f;
                        break;
                    }
                    case 3: { /* Lush multi-burst French house club clap */
                        float w = ik_frand(ik) * 2.0f - 1.0f;
                        float bp = ik_svf_bp(vc, w, 0.16f, 0.52f);
                        float cenv = vc->amp_env;
                        if (vc->age < 1380u) {
                            uint32_t m = vc->age % 460u;
                            cenv = (1.0f - (float)m * (1.0f / 460.0f));
                            cenv *= cenv;
                        }
                        s = bp * cenv * 1.28f;
                        break;
                    }
                    case 4: { /* Warm melodic house conga / tom */
                        s = ik_sin(vc->ph) * atk * vc->amp_env * 0.95f;
                        vc->ph += vc->inc * (1.0f + 0.55f * vc->p_env);
                        if (vc->ph >= 1.0f) vc->ph -= 1.0f;
                        break;
                    }
                    case 5:
                    case 6: { /* Silky 16th shaker / smooth off-beat open house hat */
                        float w = ik_frand(ik) * 2.0f - 1.0f;
                        float src = (v == 5) ? (w * 0.60f + metal * 0.40f) : (metal * 0.72f + w * 0.28f);
                        s = ik_svf_hp(vc, src, v == 5 ? 0.54f : 0.46f, 0.72f) * atk * vc->amp_env * 0.82f;
                        break;
                    }
                    default: { /* Bright house ride cymbal */
                        s = ik_svf_bp(vc, metal, 0.44f, 0.48f) * atk * vc->amp_env * 0.88f;
                        break;
                    }
                }
            }

            if (kit != 4u) {
                vc->amp_env *= vc->amp_dec;
                vc->p_env *= vc->p_dec;
            }
            s *= vc->env;
            sL += s * vc->pan_l;
            sR += s * vc->pan_r;
            vc->age++;
        }

        sL = ik_softclip(sL) * lvl;
        sR = ik_softclip(sR) * lvl;
        out_l[i] += sL;
        out_r[i] += sR;
        if (rev_l && rev_r && rsend > 0.001f) {
            rev_l[i] += sL * rsend;
            rev_r[i] += sR * rsend;
        }
    }
}

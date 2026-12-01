/* SPDX-License-Identifier: MPL-2.0 */
/* FRASIL-IKEDA: Procedural Ryoji Ikeda / Experimental Glitch Drum Engine (0 bytes sample RAM, single-precision float) */
#pragma once
#include <stdint.h>
#include "ikeda_patterns.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint8_t active;
    uint8_t accent;
    uint8_t rat_left;
    uint16_t rat_period;
    uint16_t rat_timer;
    uint32_t age;
    uint32_t dur;
    float ph;
    float ph2;
    float inc;
    float env;
    float amp_env;
    float amp_dec;
    float p_env;
    float p_dec;
    float lp;
    float bp;
    float pan_l;
    float pan_r;
} ikeda_voice_t;

#define IK_NKIT 14u           /* (SCINTILLA: 10 ACID, 11 FUZZ, 12 LEGNI, 13 TRIBALE after noctis's ten; a scene's kit keeps its number) */

typedef struct {
    uint8_t on;
    uint8_t kit;          /* 0 .. IK_NKIT - 1: GLITCH, 808, 909, INDUST, PULSE, CR-78, DUB, 8-BIT, MUTANT, FLARE, ACID, FUZZ, LEGNI, TRIBALE */
    uint8_t pat_idx;      /* 0..IKEDA_NPATS-1 */
    uint8_t step;         /* 0..31 */
    uint8_t len;          /* 1..32 */
    uint8_t prob;         /* 0..100 */
    uint8_t chaos;        /* 0..100 */
    uint8_t evolve;       /* 0..100 */
    uint8_t ratchet;      /* 1..8 */
    float level;          /* 0..1 */
    float rev_send;       /* 0..1 */
    int8_t v_tune[IKEDA_NVOICES];   /* per-voice tuning in semitones (-12..+12) */
    uint8_t v_decay[IKEDA_NVOICES]; /* per-voice decay % (25..200, default 100) */
    uint16_t mute_mask;             /* bit v = 1 means voice v is MUTED in sequencer */
    uint16_t mute_grp[8];           /* 8 live Mute Groups triggered by black keys on DRUM MUTE (REC + black key saves!) */
    uint64_t rows[IKEDA_NVOICES]; /* mutable live 32-step pattern copy (64 bytes RAM!) */
    ikeda_voice_t v[IKEDA_NVOICES];
    uint32_t rng;
} ikeda_engine_t;

void ikeda_init(ikeda_engine_t *ik);
void ikeda_load_pattern(ikeda_engine_t *ik, uint8_t idx);
void ikeda_generate(ikeda_engine_t *ik);
void ikeda_evolve_once(ikeda_engine_t *ik);
void ikeda_trigger_voice(ikeda_engine_t *ik, uint8_t v_idx, uint8_t accent, uint32_t step_samples);
void ikeda_on_step(ikeda_engine_t *ik, uint32_t step_samples);
void ikeda_render(ikeda_engine_t *ik, float *out_l, float *out_r, float *rev_l, float *rev_r, uint32_t nframes);

#ifdef __cplusplus
}
#endif

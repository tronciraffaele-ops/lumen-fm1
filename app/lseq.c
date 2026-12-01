/* SPDX-License-Identifier: MPL-2.0
 * noctis-bt 3.7 */
/* The LEAD's sequence: MIDI's sequencer (app/mseq.c) a second time, md_in[1], its notes on the LEAD instead of out.
 * The same steps (SC_SEQ, GLINT's bytes: SQ_REST, a note, SQ_TIE, SQ_ACC), SEQ LENGTH, RATE, GATE, CHANCE, TRANSPOSE,
 * STEP and LIVE takes, UNDO TAKE, CLEAR. SCINTILLA: and its arpeggio (larp, engine/core.c: MODE, RATE, RANGE, CHANCE,
 * LATCH these knobs, kept as they are; its notes an entry of the LEAD's keys of their own, LARP_K). Each note it plays is an entry
 * of the LEAD's keys (engine/core.c ldk) of its own, LSQ_K: no key and no MIDI note, so a key held or a note on LEAD CH
 * goes on as it was (MONO: legato over it, back to it). It plays whichever track is selected; the keys (and LEAD CH's
 * notes) write into it while the LEAD records. Kept with the scene in OBJ_LSEQ (ls_load, ls_save), under its record's
 * sum, as OBJ_MSEQ. Part of the unity build (app.c includes it after mseq.c). LS_DO: md, mseq and msq the LEAD's for
 * the statement, MIDI's again after it */

#define LSQ_K 0x7Fu                      /* (its entry's k in ldk: past the keys, under LDK_MIDI) */
_Static_assert(FRS_NKEYS < LSQ_K && LSQ_K < LDK_MIDI, "the LEAD sequence's note apart from keys and MIDI notes");
#define LS_DO(x) do { mdin_t *ls_was_ = mdi; mdi = MD_LEADI; x; mdi = ls_was_; } while (0)
#define lsq (MD_LEADI->s)
#define lsv (MD_LEADI->v)
#define lsq_steps (MD_LEADI->q)

#define LARP_K 0x7Du                     /* SCINTILLA: the LEAD's arpeggio's entry in ldk */
_Static_assert(FRS_NKEYS < LARP_K && LARP_K < LDK_MIDI && LARP_K != LSQ_K, "the LEAD arpeggio's note apart");

/* --------------------------------------------------------- the LEAD --- */
static void ls_let_go(uint32_t kk, int note);
static void ls_release(void)             /* its note let go (its entry gone, a key's still down sounding again) */
{
    int note = lsq.sounding;
    lsq.sounding = -1;
    ls_let_go(LSQ_K, note);
}
static void ls_let_go(uint32_t kk, int note)   /* entry kk's note let go (SCINTILLA: the sequence's or the arpeggio's) */
{
    uint32_t i;
    int top;
    if (note < 0)
        return;
    for (i = 0; i < ldk.n && ldk.k[i] != kk; i++)
        ;
    if (i == ldk.n)                      /* (gone already: a panic, the oldest of too many) */
        return;
    top = i + 1u == ldk.n;
    ldk_drop(i);
    ldk_clean();
    if (st.v[P_LD_MODE]) {               /* POLY: its voice, unless a key has the note */
        if (!ldk_has(note))
            frasil_lead_poly_off(note);
        return;
    }
    if (!top)
        return;
    if (ldk.n)
        frasil_lead_on(ldk.note[ldk.n - 1u], (float)ldk.vel[ldk.n - 1u] * (1.0f / 127.0f), 1);
    else
        frasil_lead_off();
}
/* SCINTILLA: the LEAD's arpeggio (engine/core.c larp's steps): its note struck, let go */
static int16_t larp_on = -1;
static void lead_arp_off(int note)
{
    (void)note;
    ls_let_go(LARP_K, larp_on);
    larp_on = -1;
}
static void lead_arp_on(int note, float v)
{
    lead_arp_off(-1);
    lead_key_down(LARP_K, note, (uint32_t)(v * 127.0f + 0.5f));
    larp_on = (int16_t)note;
}
static int lead_arps(void) { return lsv[MD_TYPE] == SQT_ARP; }
static void ls_keep_held(void)           /* LATCH off: the arpeggio keeps the keys still down */
{
    uint32_t i = 0;
    while (i < larp.n) {
        if (keys_note(K_LARP, larp.held[i]))
            i++;
        else
            arp_remove(&larp, larp.held[i]);
    }
}
static void larp_empty(void)             /* its notes gone, nothing sounding (OFF, RELEASE ALL, another scene) */
{
    larp.n = larp.pn = larp.gap = 0;
    larp.dirty = 0;
    larp.paused = 0;
    arp_stop(&larp);
}
static void ls_strike(int note, uint32_t vel)
{
    ls_release();
    lead_key_down(LSQ_K, note, vel);
    lsq.sounding = (int16_t)note;
    lsq.steps++;
}

/* ------------------------------------------------------- the knobs --- */
static int ls_on(void) { return lsv[MD_TYPE] == SQT_SEQ; }
static int ls_rec(void) { return lsv[MD_REC]; }
static void ls_type(uint32_t way)
{
    if (lsv[MD_TYPE] == SQT_ARP && way != SQT_ARP)   /* SCINTILLA: off ARP, its notes gone */
        larp_empty();
    LS_DO(md_type(way));
    larp.latch = lsv[MD_LATCH];
}
static void ls_turn(uint32_t i, int32_t d, int32_t accel_d) { LS_DO(md_turn(i, d, accel_d)); }
static void ls_view(void) { LS_DO(md_view()); }

/* ------------------------------------------------------ the takes --- */
static void ls_rec_off(void) { LS_DO(md_rec_off()); }
static void ls_stop(void) { LS_DO(md_stop()); }
static void ls_begin(int wait) { LS_DO(md_begin(wait)); }
static void ls_all_stop(void)
{
    LS_DO(md_stop());
    larp_empty();
}
static int ls_clear(void)
{
    int r;
    LS_DO(r = md_clear());
    return r;
}
static void ls_empty(void)               /* REC MODE FROM ZERO: every step a rest, UNDO TAKE keeping what the take found */
{
    memset(lsq_steps, SQ_REST, SC_SEQ);
    ls_view();
    st.dirty = 1;
}
/* REC on the LEAD: OFF, LIVE, STEP, OFF (MIDI's way); a take begun, its sequence on and playing (from the grid's next
 * step of its RATE), FROM ZERO emptied first. Its word for the header */
static void ls_rec_tap(int fresh)
{
    int was = ls_rec();
    LS_DO(md_rec_tap());
    if (ls_rec() && !was) {
        if (fresh)
            ls_empty();
        if (!lsq.run)
            ls_begin(1);
    }
}
/* a note played on the LEAD (a key, LEAD CH's): into its sequence, STEP or LIVE, as it sounds; up again, LIVE's take
 * laid down. k: the key (LSQ_K + 1 .. for LEAD CH's notes: none of the keys') */
static void ls_key_down(uint32_t k, int note, uint32_t vel)
{
    chord_t c;
    if (!ls_on() || !ls_rec())
        return;
    c.k = 1;
    c.n[0] = (int8_t)note;
    LS_DO((void)md_key_down(k, &c, vel));
}
static void ls_key_up(uint32_t k)
{
    if (lsq.tq >= 0 && lsq.tk == k)
        LS_DO(md_take_end());
}
#define LSK_MIDI 0x7Eu                   /* (the key a LEAD CH note writes as: one at a time) */
static void ls_midi_on(int note, uint32_t vel) { ls_key_down(LSK_MIDI, note, vel); }
static void ls_midi_off(int note) { (void)note; ls_key_up(LSK_MIDI); }

/* ------------------------------------------------------- the grid --- */
static void ls_pass(void)
{
    uint32_t now = plat_ms(), ticks = ARP_TICKS[lsv[MD_RATE] % 10u];
    float ms_tick = grid_ms_tick(now);
    larp.latch = lsv[MD_LATCH];          /* SCINTILLA: the LEAD's arpeggio, on the grid as MIDI's (md_pass) */
    arp_turn(&larp, lsv[MD_TYPE], lsv[MD_MODE], lsv[MD_RANGE], lsv[MD_CHANCE], (int32_t)(grid.tick / (float)ticks), now,
             (uint32_t)((float)ticks * ms_tick), ticks, ARP_SNAP_TICKS[st.v[P_ARP_SNAP] % 6u], ms_tick);
    LS_DO(md_run());
}
static void ls_at(uint32_t c) { LS_DO(md_at(c)); }
static void ls_xport(uint32_t s, int jumped)   /* MIDI's transport (md_xport's way): Start from its top, Stop, Continue */
{
    if (st.v[P_CLOCK] || st.v[P_TRANSPORT] || !ls_on())
        return;
    if (s == 0xFCu)
        ls_stop();
    else if (s == 0xFAu)
        ls_begin(2);
    else if (s == 0xFBu ? jumped || !lsq.run : jumped && lsq.run)
        ls_at(grid_song());
}

/* ------------------------------------------------------ a scene's --- */
/* OBJ_LSEQ: its magic, REC MODE's byte (ls_dev_*), 3 bytes spare, then each slot's entry: its scene record's sum, its MD_KEPT settings (padded to
 * 12; the last, LSQ_AURA, AURA's SEQ through ARP), its SC_SEQ steps. An entry whose sum is not the slot's record's: none, the defaults (no steps, SEQ OFF) */
#define LSQ_MAGIC 0x514C424Eu            /* "NBLQ" */
#define LSQ_HEAD 8u
#define LSQ_ENTRY (4u + 12u + SC_SEQ)
#define LSQ_BYTES (LSQ_HEAD + NSCENES * LSQ_ENTRY)
#define LSQ_EVO 9u                       /* (SCINTILLA: EVOLVE and CHAOS, AURA's, BASS's, the LEAD's: two bytes, the first's
                                          * bit 7 set; 2 bits each: AURA E, C, BASS E in the first, BASS C, LEAD E, C in the
                                          * second; none: all OFF) */
#define LSQ_AURA 11u                     /* (noctis-bt 3.9: the settings' last padding byte, AURA's SEQ through ARP: bit 7
                                          * set, bit 0 on, bits 1 .. 2 PER STEP - 1; 0, none: off, 2) */
_Static_assert(MD_KEPT <= LSQ_AURA, "AURA's SEQ through ARP past the LEAD's settings");
_Static_assert(MD_KEPT <= LSQ_EVO && LSQ_EVO + 2u <= LSQ_AURA, "EVOLVE and CHAOS between them (SCINTILLA)");
_Static_assert(LSQ_BYTES <= PLAT_STORE_MAX, "the LEAD's sequences, every slot's, in one object");
static int ls_read(uint8_t *b)
{
    return plat_store_load(OBJ_LSEQ, b, LSQ_BYTES) == (int)LSQ_BYTES && rd32(b) == LSQ_MAGIC;
}
static void ls_fresh(uint8_t *b)         /* none yet: every slot's none, REC MODE OVERDUB */
{
    uint32_t i;
    memset(b, 0, LSQ_BYTES);
    for (i = 0; i < 4u; i++)
        b[i] = (uint8_t)(LSQ_MAGIC >> (8u * i));
}
/* REC MODE (app.c recmode), the device's: OBJ_LSEQ's byte 4, bit 7 set and FROM ZERO in bit 0 (0, none: OVERDUB) */
static uint8_t ls_mode_saved = 0xFFu;
static void ls_dev_load(void)
{
    uint8_t b[LSQ_BYTES];
    recmode = (uint8_t)(ls_read(b) && b[4] & 0x80u ? b[4] & 1u : 0u);
    ls_mode_saved = recmode;
}
static void ls_dev_save(void)            /* kept with the settings, once nothing sounds: only if it changed */
{
    uint8_t b[LSQ_BYTES];
    if (recmode == ls_mode_saved)
        return;
    if (!ls_read(b))
        ls_fresh(b);
    b[4] = (uint8_t)(0x80u | recmode);
    if (plat_store_save(OBJ_LSEQ, b, LSQ_BYTES) == 0)
        ls_mode_saved = recmode;
}
static void ls_defaults(void)
{
    uint32_t i;
    for (i = 0; i < MD_KEPT; i++)
        lsv[i] = (uint8_t)md_def(i);
    lsv[MD_TYPE] = 0;
    memset(lsq_steps, SQ_REST, SC_SEQ);
    memset(evo_lv, 0, sizeof evo_lv);    /* (SCINTILLA: EVOLVE and CHAOS off) */
    sq_arp = 0;                          /* (noctis-bt 3.9: AURA's SEQ through ARP, off; PER STEP 2) */
    sq_arpx = 2u;
}
static void ls_load(uint32_t s)          /* slot s's (none, NEW SHARD, a factory scene: the defaults) */
{
    uint8_t b[LSQ_BYTES];
    const uint8_t *e = b + LSQ_HEAD + s * LSQ_ENTRY;
    uint32_t i;
    LS_DO(md_take_end(); md_off());
    larp_empty();
    lsq.run = 0;
    lsq.pos = -1;
    ls_defaults();
    if (s < NSCENES && (scn.used >> s & 1u) && ls_read(b) && rd32(e) == md_sum(s)) {
        for (i = 0; i < MD_KEPT; i++)
            lsv[i] = e[4u + i] > md_max(i) ? (uint8_t)md_def(i) : e[4u + i];
        if (lsv[MD_TYPE] != SQT_SEQ && lsv[MD_TYPE] != SQT_ARP)   /* (SCINTILLA: its arpeggio too) */
            lsv[MD_TYPE] = 0;
        memcpy(lsq_steps, e + 16u, SC_SEQ);
        if (e[4u + LSQ_EVO] & 0x80u) {   /* (SCINTILLA: EVOLVE and CHAOS) */
            uint32_t v = (uint32_t)e[4u + LSQ_EVO] | (uint32_t)e[4u + LSQ_EVO + 1u] << 6;
            for (i = 0; i < 6u; i++)
                evo_lv[i / 2u][i % 2u] = (uint8_t)(v >> (2u * i) & 3u);
        }
        if (e[4u + LSQ_AURA] & 0x80u) {  /* (noctis-bt 3.9: AURA's SEQ through ARP, its PER STEP) */
            sq_arp = e[4u + LSQ_AURA] & 1u;
            sq_arpx = (uint8_t)(1u + (e[4u + LSQ_AURA] >> 1 & 3u));
        }
    }
    lsv[MD_STEP] = 0;
    lsv[MD_REC] = 0;
    lsq.can_undo = 0;
    ls_view();
}
static int ls_save(uint32_t s)           /* the LEAD's sequence now into slot s's entry: 0 written */
{
    uint8_t b[LSQ_BYTES];
    uint8_t *e = b + LSQ_HEAD + s * LSQ_ENTRY;
    uint32_t sum = md_sum(s), i;
    if (s >= NSCENES)
        return -1;
    if (!ls_read(b))                     /* (none yet: every other slot's none) */
        ls_fresh(b);
    b[4] = (uint8_t)(0x80u | recmode);
    memset(e, 0, LSQ_ENTRY);
    for (i = 0; i < 4u; i++)
        e[i] = (uint8_t)(sum >> (8u * i));
    memcpy(e + 4u, lsv, MD_KEPT);
    e[4u + LSQ_AURA] = (uint8_t)(0x80u | sq_arp | (uint32_t)(sq_arpx - 1u) << 1);
    {                                    /* (SCINTILLA: EVOLVE and CHAOS) */
        uint32_t v = 0;
        for (i = 0; i < 6u; i++)
            v |= (uint32_t)(evo_lv[i / 2u][i % 2u] & 3u) << (2u * i);
        e[4u + LSQ_EVO] = (uint8_t)(0x80u | (v & 63u));
        e[4u + LSQ_EVO + 1u] = (uint8_t)(v >> 6 & 63u);
    }
    memcpy(e + 16u, lsq_steps, SC_SEQ);
    return plat_store_save(OBJ_LSEQ, b, LSQ_BYTES);
}

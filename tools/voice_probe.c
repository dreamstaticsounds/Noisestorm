/* Voice probe: the MONO switch, the COPY/PASTE buttons and the pitch shifter (the 1.0
 * round-2 controls).
 *
 * MONO is one voice with last-note priority: releasing the sounding note must FALL BACK to
 * the note still held, which re-triggers it (that re-trigger is the audible proof that the
 * stack, not the voice allocator, decided what sounds).  With MONO off the same gesture must
 * leave the other voice untouched.  Measured as the block RMS either side of the note-off:
 * a re-trigger restarts the amp envelope from 0, so the level collapses; a poly voice that
 * keeps sounding does not.
 *
 * COPY/PASTE moves a whole layer's parameters into the shared clipboard and back out under
 * the target layer's prefix, so every copied key must read back on layer 2 and nothing may
 * leak onto layer 3.
 *
 * Build with test.sh's flow, this file in host_test.c's place; exit 1 on any FAIL. */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "params.h"

typedef struct AEffect AEffect;
typedef intptr_t (*cb)(AEffect *, int32_t, int32_t, intptr_t, void *, float);
struct AEffect { int32_t magic; intptr_t (*d)(AEffect *, int32_t, int32_t, intptr_t, void *, float);
 void *p; void (*setP)(AEffect *, int32_t, float); float (*getP)(AEffect *, int32_t);
 int32_t np, npar, ni, no, flags; intptr_t r1, r2; int32_t a, b, c; float io; void *obj, *user; int32_t uid, ver;
 void (*pr)(AEffect *, float **, float **, int32_t); void *pdr; char f[56]; };
typedef struct { int32_t type, byteSize, deltaFrames, flags, noteLength, noteOffset; unsigned char m[4]; char x[4]; } ME;
typedef struct { int32_t n; intptr_t r; void *ev[2]; } EV;
extern AEffect *VSTPluginMain(cb);

static int fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL "); printf(__VA_ARGS__); printf("\n"); } } while (0)

static intptr_t host(AEffect *e, int32_t op, int32_t i, intptr_t v, void *p, float o)
{
    (void)e; (void)op; (void)i; (void)v; (void)p; (void)o;
    return 0;
}

static int pidx(const char *key)
{
    int i;
    for (i = 0; i < NPARAMS; i++) if (!strcmp(PARAMS[i].key, key)) return i;
    fprintf(stderr, "no such param: %s\n", key);
    exit(2);
}

/* The SRC option list (tools/gen_params.py SRCS): option `idx` as the host's normalized value.
 * Derived from the parameter's own option count, never a literal -- the 1.1 X/Y pad APPENDED
 * two sources, so the old "3.0f / 6.0f" now lands on a different one. */
static float src_opt(const char *key, int idx)
{
    int i;
    for (i = 0; i < NPARAMS; i++)
        if (!strcmp(PARAMS[i].key, key))
            return PARAMS[i].nopts > 1 ? (float)idx / (float)(PARAMS[i].nopts - 1) : 0.0f;
    fprintf(stderr, "no such param: %s\n", key);
    exit(2);
}

static void note(AEffect *a, int on, int key)
{
    ME m = { 1, sizeof(ME), 0, 0, 0, 0, { (unsigned char)(on ? 0x90 : 0x80), (unsigned char)key,
                                          (unsigned char)(on ? 100 : 0), 0 } };
    EV ev = { 1, 0, { &m, 0 } };
    a->d(a, 25, 0, 0, &ev, 0);
}

/* One 128-frame block's RMS, full scale 0..1 (both channels). */
static float blk_rms(AEffect *a)
{
    float L[128], R[128], *o[2] = { L, R };
    double e = 0;
    int i;
    a->pr(a, 0, o, 128);
    for (i = 0; i < 128; i++) e += (double)L[i] * L[i] + (double)R[i] * R[i];
    return (float)sqrt(e / 256.0f);
}

static void settle(AEffect *a, int blocks) { while (blocks-- > 0) blk_rms(a); }

/* mean |sample-to-sample delta| of the left channel: an octave up doubles it, which is how
 * the pitch shifter's knob is checked (the patch is a single sine-like table, so the reading
 * tracks the pitch almost exactly). */
static float blk_bright(AEffect *a, int blocks)
{
    float L[128], R[128], *o[2] = { L, R };
    double e = 0;
    float prev = 0.0f;
    int k, i;
    for (k = 0; k < blocks; k++) {
        a->pr(a, 0, o, 128);
        for (i = 0; i < 128; i++) { e += fabs((double)L[i] - prev); prev = L[i]; }
    }
    return (float)(e / (blocks * 128));
}

/* Hold 60, let it go, then hold 60 + 64 and let go of 64.  Returns the level of note 60 on
 * its own (the reference both readings are against) and the average level over the 64 blocks
 * after the release.
 *
 * Two notes of a noise table BEAT - their relative phase rotates, so a short window after a
 * release can land on a cancellation null and read far too quiet to mean anything.  So the
 * release is fast (2 ms: the other note is gone within a block) and the window skips the
 * first four blocks, leaving one note in both cases; what differs is then the envelope: a
 * MONO fallback re-triggers the held note and climbs back over its whole attack, a poly voice
 * that was never touched stays where it was.  The attack is long (439 ms) to make that climb
 * measurable.  Layers 2/3 start at MIX VOL 0, so only layer 1 is heard whatever the note does. */
static void release_top(int mono, float *solo, float *post)
{
    AEffect *a = VSTPluginMain(host);
    float sum = 0;
    int i;
    a->setP(a, pidx("mono"), mono ? 1.0f : 0.0f);
    a->setP(a, pidx("e_att"), 70.0f / 100.0f);   /* ~439 ms: a re-trigger climbs visibly slowly */
    a->setP(a, pidx("e_rel"), 0.0f);             /* ~2 ms: the released note is gone at once */

    note(a, 1, 60);
    settle(a, 200);
    for (i = 0; i < 8; i++) sum += blk_rms(a);
    *solo = sum / 8.0f;
    note(a, 0, 60);
    settle(a, 200);                              /* the release has fully died away */

    note(a, 1, 60);
    settle(a, 200);
    note(a, 1, 64);
    settle(a, 200);
    note(a, 0, 64);
    settle(a, 4);                                /* the released note is out of the picture */
    sum = 0;
    for (i = 0; i < 64; i++) sum += blk_rms(a);
    *post = sum / 64.0f;
    a->d(a, 1, 0, 0, 0, 0);
}

int main(void)
{
    float solo, post, psolo, ppost;
    AEffect *a;

    /* --- MONO: releasing the sounding note falls back to the held one, re-triggered --- */
    release_top(1, &solo, &post);
    release_top(0, &psolo, &ppost);
    printf("   levels: mono note-60 solo %.5f, after releasing 64 %.5f (%.1f%%)"
           " | poly solo %.5f, after %.5f (%.1f%%)\n",
           solo, post, 100.0f * post / (solo + 1e-12f), psolo, ppost,
           100.0f * ppost / (psolo + 1e-12f));

    CHECK(solo > 0.001f && psolo > 0.001f, "a held note reaches a level (mono %.5f, poly %.5f)",
          solo, psolo);
    CHECK(post < 0.50f * solo, "mono: releasing the top note re-triggers the held one "
          "(%.1f%% of its solo level over the next 180 ms, want < 50%%)",
          100.0f * post / (solo + 1e-12f));
    CHECK(ppost > 0.80f * psolo, "poly: releasing one note leaves the other sounding "
          "(%.1f%% of its solo level, want > 80%%)", 100.0f * ppost / (psolo + 1e-12f));

    /* --- COPY LAYER / PASTE: a whole layer, onto layer 2, with layer 3 untouched --- */
    a = VSTPluginMain(host);
    a->setP(a, pidx("fold_l"), 0.90f);
    a->setP(a, pidx("flt_cut"), 0.20f);
    a->setP(a, pidx("lfo1_rate"), 0.70f);
    a->setP(a, pidx("mxa1"), 0.95f);
    a->setP(a, pidx("mxs1"), src_opt("mxs1", 3));  /* LFO 4: an option index, not the default */
    a->setP(a, pidx("mono"), 1.0f);
    a->setP(a, pidx("e_att"), 0.40f);
    a->setP(a, pidx("copy"), 1.0f);               /* COPY LAYER on layer 1 */
    a->setP(a, pidx("copy"), 0.0f);
    /* PASTE is a per-layer key: the screen's Layer selector only picks which button is on
     * show, so the probe presses layer 2's own button (l2_paste), as the skin would. */
    a->setP(a, pidx("l2_paste"), 1.0f);           /* PASTE onto layer 2 */
    a->setP(a, pidx("l2_paste"), 0.0f);

    CHECK(fabsf(a->getP(a, pidx("l2_fold_l")) - 0.90f) < 1e-3f, "paste: l2_fold_l %.3f (want 0.900)",
          a->getP(a, pidx("l2_fold_l")));
    CHECK(fabsf(a->getP(a, pidx("l2_flt_cut")) - 0.20f) < 1e-3f, "paste: l2_flt_cut %.3f (want 0.200)",
          a->getP(a, pidx("l2_flt_cut")));
    CHECK(fabsf(a->getP(a, pidx("l2_lfo1_rate")) - 0.70f) < 1e-3f, "paste: l2_lfo1_rate %.3f (want 0.700)",
          a->getP(a, pidx("l2_lfo1_rate")));
    CHECK(fabsf(a->getP(a, pidx("l2_mxa1")) - 0.95f) < 1e-3f, "paste: l2_mxa1 %.3f (want 0.950)",
          a->getP(a, pidx("l2_mxa1")));
    CHECK(fabsf(a->getP(a, pidx("l2_mxs1")) - src_opt("l2_mxs1", 3)) < 1e-3f,
          "paste: l2_mxs1 %.3f (want %.3f = LFO 4)",
          a->getP(a, pidx("l2_mxs1")), src_opt("l2_mxs1", 3));
    CHECK(fabsf(a->getP(a, pidx("l2_mono")) - 1.0f) < 1e-3f, "paste: l2_mono %.3f (want 1)",
          a->getP(a, pidx("l2_mono")));
    CHECK(fabsf(a->getP(a, pidx("l2_e_att")) - 0.40f) < 1e-3f, "paste: l2_e_att %.3f (want 0.400)",
          a->getP(a, pidx("l2_e_att")));
    CHECK(fabsf(a->getP(a, pidx("l3_fold_l"))) < 1e-3f, "paste: l3_fold_l %.3f (want 0, untouched)",
          a->getP(a, pidx("l3_fold_l")));
    CHECK(fabsf(a->getP(a, pidx("l3_mono"))) < 1e-3f, "paste: l3_mono %.3f (want 0, untouched)",
          a->getP(a, pidx("l3_mono")));
    a->d(a, 1, 0, 0, 0, 0);

    {   /* the pitch shifter (it replaced the FM section): the knob is -24..+24 semitones, so
         * +12 must read about twice the sample-to-sample swing of -12 -- the same note an
         * octave up against an octave down.  Everything else in the chain is off by default,
         * so the difference is the shifter's alone. */
        AEffect *p = VSTPluginMain(host);
        float up, dn;
        p->setP(p, pidx("fm_mix"), 1.0f);              /* full wet (its default) */
        p->setP(p, pidx("fm"), (12.0f + 24.0f) / 48.0f);   /* +12 semitones */
        note(p, 1, 60);
        settle(p, 48);                                 /* the dry/shifted fade + a full buffer */
        up = blk_bright(p, 24);
        p->setP(p, pidx("fm"), (-12.0f + 24.0f) / 48.0f);  /* -12 semitones */
        settle(p, 48);
        dn = blk_bright(p, 24);
        note(p, 0, 60);
        settle(p, 4);
        p->d(p, 1, 0, 0, 0, 0);
        CHECK(up > 1.6f * dn, "pitch shifter: +12 st swings %.5f vs -12 st %.5f (want > 1.6x)",
              up, dn);
    }

    if (fails) printf("voice probe FAILED (%d of %d checks)\n", fails, checks);
    else printf("voice probe: all %d checks pass -- mono falls back, copy/paste moves a layer, "
                "the pitch shifter tracks\n", checks);
    return fails ? 1 : 0;
}

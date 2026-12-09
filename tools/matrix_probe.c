/* One-off functional probe for the mod matrix's expanded destinations (68: tools/gen_params.py
 * DSTS <-> src/engine.c's NDST/voice_mod).  test.sh's suite never routes a slot, so this plays a
 * note on a fresh instance per case, measures a baseline, then routes a source at full amount
 * into the destination and measures again: the patch must audibly change.  Three metrics:
 *   rms       overall level (LEVEL, EQ gain, drive, wet, ...)
 *   bright    high-frequency energy, mean |sample delta| -- the noisetable is bass-heavy, so a
 *             cutoff change is nearly invisible in the RMS but obvious here
 *   stereo    mean |L-R| (PAN, WIDTH)
 * A few display checks pin the option-index mapping (setP's normalized value -> switch index).
 * Build with test.sh's flow, this file in host_test.c's place; exit 1 on any FAIL. */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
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

#define NDST 68      /* gen_params.py's DSTS: keep in step */
enum { M_RMS, M_BRIGHT, M_STEREO, M_HF };
static int fails;
static int g_auto[640];        /* audioMasterAutomate calls per index (the layer-carry check) */
#define CHECK(c, ...) do { printf("%s ", (c) ? "ok  " : "FAIL"); printf(__VA_ARGS__); printf("\n"); if (!(c)) fails++; } while (0)

static double ti[16];          /* VstTimeInfo: [4] tempo; 120 BPM for the sync-timing check */
static intptr_t host(AEffect *e, int32_t op, int32_t i, intptr_t v, void *p, float o)
{
    (void)e; (void)v; (void)p; (void)o;
    if (op == 7) { ti[4] = 120.0; ((int32_t *)&ti[8])[5] = 1 << 10; return (intptr_t)ti; }   /* getTime: tempo valid */
    if (op == 0 && i >= 0 && i < 640) g_auto[i]++;                                            /* audioMasterAutomate */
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

static void note_on(AEffect *a)
{
    ME m = { 1, sizeof(ME), 0, 0, 0, 0, { 0x90, 60, 100, 0 } };
    EV ev = { 1, 0, { &m, 0 } };
    a->d(a, 25, 0, 0, &ev, 0);
}

static double measure(AEffect *a, int blocks, int mode)
{
    float L[128], R[128], *o[2] = { L, R };
    double e = 0;
    float pl = 0, pr = 0, pl2 = 0, pr2 = 0;
    int k, i;
    for (k = 0; k < blocks; k++) {
        a->pr(a, 0, o, 128);
        for (i = 0; i < 128; i++) {
            if (mode == M_RMS) e += (double)L[i] * L[i] + (double)R[i] * R[i];
            else if (mode == M_BRIGHT) e += fabs((double)L[i] - pl) + fabs((double)R[i] - pr);
            else if (mode == M_HF) {   /* 2nd difference ~ f^2: the harmonics a shaper adds */
                double dl = (double)L[i] - 2.0 * pl + pl2, dr = (double)R[i] - 2.0 * pr + pr2;
                e += dl * dl + dr * dr;
            }
            else e += fabs((double)L[i] - R[i]);
            pl2 = pl; pr2 = pr;
            pl = L[i];
            pr = R[i];
        }
    }
    if (mode == M_RMS) return sqrt(e / (2.0 * blocks * 128));
    if (mode == M_BRIGHT) return e / (2.0 * blocks * 128);
    if (mode == M_HF) return sqrt(e / (2.0 * blocks * 128));
    return e / (blocks * 128);
}

/* One case: fresh instance, note held, prep, baseline, then slot 1 = (source at full amount)
 * -> (this destination); the patch must move the chosen metric. */
static void case_dst(const char *name, int idx, void (*prep)(AEffect *), int mode)
{
    AEffect *a = VSTPluginMain(host);
    const char *mname = mode == M_RMS ? "rms   " : mode == M_BRIGHT ? "bright"
                        : mode == M_HF ? "harm  " : "stereo";
    /* a full-amount source swings the target by half its range (sv = src*amt*50), so the RMS
     * typically moves 2-5%; the bright/stereo metrics are sharper */
    double rel = mode == M_RMS ? 0.02 : 0.05;
    double b, t;
    a->setP(a, pidx("lfo1_depth"), 1.0f);   /* LFO 1 is slot 1's default SRC; depth 0 = no source */
    a->setP(a, pidx("lfo1_rate"), 1.0f);    /* 20 Hz: the modulation must swing both ways inside
                                             * the measure window (0.63 Hz at the default sits at
                                             * one phase, and CUTOFF clamps at 100 that way) */
    if (prep) prep(a);
    /* Sweep below the peak-ride limiter's knee (1.1.18).  The ride exists to hold the level
     * when playing loud, so at the default hot fader it averages away exactly the sustained
     * level moves this test measures -- EQ LO G measured 0.1% against the 2% bar.  The fader
     * sits AFTER the FX chain, so every pre-fader destination (drive, crush, ring, EQ, ...)
     * keeps its operating point; only the limiter's interference is taken out of the test. */
    a->setP(a, pidx("mix_vol1"), 0.2f);
    note_on(a);
    measure(a, 8, mode);                    /* settle */
    b = measure(a, 24, mode);
    a->setP(a, pidx("mxa1"), 1.0f);         /* AMT = +100 */
    a->setP(a, pidx("mxd1"), (float)idx / (NDST - 1));
    measure(a, 16, mode);                   /* let the block-mean path catch up */
    t = measure(a, 48, mode);
    CHECK(fabs(t - b) > rel * (b + 1e-9) + 1e-6, "DST %2d %-11s %s %.5f -> %.5f", idx, name, mname, b, t);
    a->d(a, 1, 0, 0, 0, 0);                 /* effClose */
}

static void prep_fold(AEffect *a) { a->setP(a, pidx("fold_l"), 1.0f); }   /* SYM only bites with fold on */

static void prep_cutoff(AEffect *a)    /* cut at 50: +-50 reaches the deep-cut region (cut_hz(0)
                                        * = 20 Hz), where it actually bites a sine-like table */
{
    a->setP(a, pidx("flt_cut"), 0.5f);
}

static void prep_env2(AEffect *a)   /* ENV 2 lifts the cutoff off the floor: fc = cut_hz(5) +
                                     * 4000*e2, and sustain at 50 with a fast decay lets e2
                                     * track the modulated level (fc swings 28 Hz..4 kHz) */
{
    a->setP(a, pidx("env2_amt"), 1.0f);
    a->setP(a, pidx("e2_sus"), 0.5f);
    a->setP(a, pidx("e2_dec"), 0.0f);
    a->setP(a, pidx("flt_cut"), 0.05f);
}

static void prep_lfo4(AEffect *a)
{
    /* ENV 1 -> L4 RATE (slot 1, the destination under test; env 1 sustains at 1, so the rate is
     * pushed +50 in steady state) plus LFO 4 -> CUTOFF (slot 2, identical in both runs): an LFO
     * destination only bites when that LFO feeds the audio path. */
    a->setP(a, pidx("mxs1"), src_opt("mxs1", 4));   /* SRC = ENV 1 */
    a->setP(a, pidx("flt_cut"), 0.5f);
    a->setP(a, pidx("lfo4_depth"), 1.0f);           /* the LFO's OUTPUT is depth-scaled: rate  */
    a->setP(a, pidx("lfo4_rate"), 0.5f);            /* changes alone leave a depth-0 LFO silent */
    a->setP(a, pidx("mxs2"), src_opt("mxs2", 3));   /* SRC 2 = LFO 4 */
    a->setP(a, pidx("mxd2"), 21.0f / (NDST - 1));   /* DST 2 = CUTOFF */
    a->setP(a, pidx("mxa2"), 1.0f);
}

static void prep_stereo(AEffect *a)   /* a stereo source: M/S widening is a no-op on a mono signal */
{
    a->setP(a, pidx("str_r"), 0.2f);               /* STR L 50 vs STR R 20 -> the sides differ */
}

static void prep_drive(AEffect *a)    /* swing across the shaper's strong region, not from off:
                                       * with the makeup (1/pre^0.35) the LEVEL stays put by
                                       * design -- what moves is the harmonic content (bright) */
{
    a->setP(a, pidx("dist_drive"), 0.5f);           /* 64: +-50 lands 14..114 */
}

/* the pitch shifter only blends once it is off 0 semitones, so PSH MIX has to be tested
 * with a shift already dialled in */
static void prep_pitch(AEffect *a)
{
    a->setP(a, pidx("fm"), (7.0f + 24.0f) / 48.0f);   /* +7 semitones (the knob is -24..24) */
}

static void prep_level(AEffect *a)    /* a quiet fader: +-50 is a large relative level change */
{
    a->setP(a, pidx("mix_vol1"), 0.2f);
}

static void prep_mvol(AEffect *a)     /* a quiet master: +-50 is a large relative level change */
{
    a->setP(a, pidx("master_vol"), 0.2f);
}

/* 1.1: X and Y (the master pad) are mod-matrix SOURCES in every layer -- SRCS appended them,
 * so `setP`'s normalized value has to land on the right option, and the engine has to scale
 * the pad's -5..+5 into the bipolar -1..1 an LFO gives.  The route is X/Y -> CUTOFF at full
 * amount with the cutoff starting mid-travel, so +5 and -5 must land in different places. */
static void case_xy(const char *key, int src_idx)
{
    AEffect *a = VSTPluginMain(host);
    int i = pidx("mxs1");
    double hi, lo;
    a->setP(a, pidx("flt_cut"), 0.5f);                 /* 50: +-50 reaches both ends */
    a->setP(a, pidx("mxa1"), 1.0f);                    /* AMT = +100 */
    a->setP(a, pidx("mxd1"), 21.0f / (NDST - 1));      /* DST = CUTOFF */
    a->setP(a, pidx("mxs1"), (float)src_idx / (float)(PARAMS[i].nopts - 1));
    note_on(a);
    a->setP(a, pidx(key), 1.0f);                       /* +5 */
    measure(a, 8, M_BRIGHT);
    hi = measure(a, 24, M_BRIGHT);
    a->setP(a, pidx(key), 0.0f);                       /* -5 */
    measure(a, 8, M_BRIGHT);
    lo = measure(a, 24, M_BRIGHT);
    CHECK(hi > lo && fabs(hi - lo) > 0.05 * (lo + 1e-9),
          "SRC %s -> CUTOFF bright %.5f at +5 vs %.5f at -5 (want the brighter one first)",
          key, hi, lo);
    a->d(a, 1, 0, 0, 0, 0);                            /* effClose */
}

static void note_off(AEffect *a)
{
    ME m = { 1, sizeof(ME), 0, 0, 0, 0, { 0x80, 60, 0, 0 } };
    EV ev = { 1, 0, { &m, 0 } };
    a->d(a, 25, 0, 0, &ev, 0);
}

/* Render `total` samples of the left channel into the static buffer, sending note-off at
 * sample `off_at` (-1: never).  SR = 44100 (src/engine.c); returns the samples written. */
static float cap[180000];
static int render_capture(AEffect *a, int total, int off_at)
{
    float L[128], R[128], *o[2] = { L, R };
    int got = 0, sent = 0;
    while (got < total) {
        if (off_at >= 0 && !sent && got >= off_at) { note_off(a); sent = 1; }
        a->pr(a, 0, o, 128);
        for (int i = 0; i < 128 && got < total; i++) cap[got++] = L[i];
    }
    return got;
}

/* The period of a slow envelope wobble: RMS in 600-sample (13.6 ms) bins, peaks above 55%
 * of the max (bins in the first 250 ms skipped: the attack is a bump too), at least 30 bins
 * apart.  -1 when too few peaks are found. */
/* The period of the level wobble, in seconds, measured on the RMS envelope.
 *
 * Peak-picking cannot do this job, and both attempts to rescue it prove why.  The LFO clamps
 * the level at the top, so the envelope's crest is a flat plateau: a local-maximum scan finds
 * 19-23 "peaks" per capture where there are 8 or 16 real cycles, all sitting at 0.984-1.000 of
 * the max.  (a) a fixed spacing guard of 30 bins = 0.408 s kept whichever plateau bump fell
 * furthest along and discarded every other real cycle, so a 0.25 s LFO measured as 0.492 s and
 * the test blamed the engine for its own ruler; (b) replacing it with a median-gap filter
 * counted the plateau bumps as the signal and measured 0.206 s for a 0.500 s LFO.
 *
 * Rising crossings of the min/max midpoint do not care how flat the crest is: they occur once
 * per cycle by construction, and averaging them over the capture cancels the jitter (spacing
 * 36.6-36.9 bins for the 0.5 s case, 18.3-18.4 for the 0.25 s case -- 0.5001 s and 0.2500 s).
 * The midpoint sits mid-slope, well clear of the plateau's noise, and a 2-bin spacing floor
 * rejects chatter if a noisy envelope ever wobbles across it twice. */
static double peaks_period(int n, int bin)
{
    int nb = n / bin, ncross = 0;
    double *e = malloc((size_t)nb * sizeof(double));
    double mx = 0, mn = 1e30, mid, first = 0, last = 0, per = -1;
    for (int b = 0; b < nb; b++) {
        double acc = 0;
        for (int i = 0; i < bin; i++) acc += (double)cap[b * bin + i] * cap[b * bin + i];
        e[b] = sqrt(acc / bin);
        if (e[b] > mx) mx = e[b];
        if (e[b] < mn) mn = e[b];
    }
    mid = (mn + mx) * 0.5;
    for (int b = (int)(0.25 * 44100.0 / bin); b < nb; b++)
        if (e[b - 1] < mid && e[b] >= mid && (!ncross || b - last > 2)) {
            if (!ncross) first = b - 1 + (mid - e[b - 1]) / (e[b] - e[b - 1]);
            last = b - 1 + (mid - e[b - 1]) / (e[b] - e[b - 1]);
            ncross++;
        }
    if (ncross >= 3) per = (last - first) / (ncross - 1) * bin / 44100.0;
    free(e);
    return per;
}

/* The delay's echo spacing: runs of bins above 12% of the max -- the dry burst starts the
 * first run, its echo (the doubler's tap cluster) the second.  -1 if no second run. */
static double echo_gap(int n, int bin)
{
    int nb = n / bin, on_prev = 0, s0 = -1, s1 = -1;
    double *e = malloc((size_t)nb * sizeof(double));
    double mx = 0, gap = -1;
    for (int b = 0; b < nb; b++) {
        double acc = 0;
        for (int i = 0; i < bin; i++) acc += (double)cap[b * bin + i] * cap[b * bin + i];
        e[b] = sqrt(acc / bin);
        if (e[b] > mx) mx = e[b];
    }
    for (int b = 0; b < nb; b++) {
        int on = e[b] > 0.12 * mx;
        if (on && !on_prev) { if (s0 < 0) s0 = b; else if (s1 < 0) { s1 = b; break; } }
        on_prev = on;
    }
    if (s0 >= 0 && s1 > s0) gap = (double)(s1 - s0) * bin / 44100.0;
    free(e);
    return gap;
}

int main(void)
{
    static const struct { const char *want; int idx; } map[] = {
        { "CUTOFF", 21 }, { "E2 SUSTAIN", 15 }, { "L4 RATE", 42 },
        { "DIST DRIVE", 45 }, { "WIDTH", 63 }, { "PAN", 65 },
        { "M VOL", 66 }, { "M PAN", 67 } };
    int k;
    /* gcc's -Wformat-overflow keeps claiming the "%.*s" arg may be null through the wrapper's
     * strncpy; buf is a fixed static array, so silence that false positive locally */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wformat-overflow"
    for (k = 0; k < 8; k++) {   /* the setP(normalized) -> switch-index mapping, via the display */
        AEffect *a = VSTPluginMain(host);
        static char buf[128];   /* the wrapper's PARAM_TEXT_MAX is 96 */
        buf[0] = 0;
        a->setP(a, pidx("mxd1"), (float)map[k].idx / (NDST - 1));
        a->d(a, 7, pidx("mxd1"), 0, buf, 0);        /* effGetParamDisplay */
        CHECK(strstr(buf, map[k].want) != NULL, "mxd1 = %d displays \"%.*s\" (want \"%s\")",
              map[k].idx, 32, buf, map[k].want);
        a->d(a, 1, 0, 0, 0, 0);
    }
#pragma GCC diagnostic pop
    /* the same mapping for the SOURCE list, whose two entries 1.1 appended (the X/Y pad) */
    {
        static const struct { const char *want; int idx; } smap[] = { { "X", 7 }, { "Y", 8 } };
        int nopts = PARAMS[pidx("mxs1")].nopts, si;
        for (si = 0; si < 2; si++) {
            AEffect *a = VSTPluginMain(host);
            static char buf[128];
            buf[0] = 0;
            a->setP(a, pidx("mxs1"), (float)smap[si].idx / (float)(nopts - 1));
            a->d(a, 7, pidx("mxs1"), 0, buf, 0);
            CHECK(smap[si].want && strstr(buf, smap[si].want) != NULL,
                  "mxs1 = %d displays \"%.*s\" (want \"%s\")",
                  smap[si].idx, 32, buf, smap[si].want ? smap[si].want : "(null)");
            a->d(a, 1, 0, 0, 0, 0);
        }
    }
    case_xy("x", 7);                                    /* the pad's X as a matrix source */
    case_xy("y", 8);                                    /* ...and its Y */
    {   /* the X/Y page's RESET button: momentary like INIT/COPY/PASTE, so it must never land
         * in a saved patch -- only the press itself zeroes the pad.  x/y are -5..+5, so 0 is
         * the normalized midpoint 0.5. */
        AEffect *a = VSTPluginMain(host);
        a->setP(a, pidx("x"), 1.0f);                    /* +5 */
        a->setP(a, pidx("y"), 1.0f);
        a->setP(a, pidx("xy_reset"), 1.0f);             /* press */
        a->setP(a, pidx("xy_reset"), 0.0f);             /* ...and release */
        CHECK(fabsf(a->getP(a, pidx("x")) - 0.5f) < 1e-3f && fabsf(a->getP(a, pidx("y")) - 0.5f) < 1e-3f,
              "xy_reset zeroes the pad: x %.3f y %.3f (want 0.500 each = 0)",
              a->getP(a, pidx("x")), a->getP(a, pidx("y")));
        a->d(a, 1, 0, 0, 0, 0);
    }
    case_dst("NOISE POS", 0, 0, M_BRIGHT);
    case_dst("CUTOFF", 21, prep_cutoff, M_BRIGHT);
    case_dst("SYM L", 5, prep_fold, M_RMS);
    case_dst("E2 SUSTAIN", 15, prep_env2, M_BRIGHT);
    case_dst("EQ LO G", 27, 0, M_RMS);
    case_dst("L4 RATE", 42, prep_lfo4, M_BRIGHT);
    case_dst("DIST DRIVE", 45, prep_drive, M_HF);
    case_dst("PSH MIX", 52, prep_pitch, M_BRIGHT);
    case_dst("P SHIFT", 51, 0, M_BRIGHT);
    case_dst("DLY WET", 62, 0, M_RMS);
    case_dst("WIDTH", 63, prep_stereo, M_STEREO);
    case_dst("LEVEL", 64, prep_level, M_RMS);
    case_dst("PAN", 65, 0, M_STEREO);
    case_dst("M VOL", 66, prep_mvol, M_RMS);
    case_dst("M PAN", 67, 0, M_STEREO);

    {   /* A closed fader is silence, whatever the matrix does (the muted-layer report): LEVEL
         * rides on top of the knob, so LFO 1 -> LEVEL at full amount used to lift a fully-closed
         * mix_vol1 back into the mix on the LFO's positive half -- and binding the pad's Y to
         * LEVEL did the same sliding a finger up the X/Y pad.  The master strip took M VOL the
         * same way.  All routes at AMT +100 with the fader (or master) at 0 must render exact
         * digital silence. */
        static const struct { const char *what; int src; float pad; int master; } routes[] = {
            { "LFO 1 -> LEVEL",  -1, 0.0f, 0 },   /* src < 0: LFO 1 */
            { "Y -> LEVEL",       8, 1.0f, 0 },   /* SRCS appended X=7/Y=8; 1.0 = pad at +5 */
            { "LFO 1 -> M VOL",  -1, 0.0f, 1 },
        };
        int r;
        for (r = 0; r < 3; r++) {
            AEffect *a = VSTPluginMain(host);
            double rms;
            if (routes[r].master)
                a->setP(a, pidx("master_vol"), 0.0f);         /* the master, all the way down */
            else
                a->setP(a, pidx("mix_vol1"), 0.0f);           /* the fader, all the way down */
            if (routes[r].src < 0) {
                a->setP(a, pidx("lfo1_depth"), 1.0f);        /* depth 0 = no source */
                a->setP(a, pidx("lfo1_rate"), 1.0f);         /* 20 Hz: every phase inside the window */
            } else {
                a->setP(a, pidx("mxs1"), src_opt("mxs1", routes[r].src));   /* SRC = Y */
                a->setP(a, pidx("y"), routes[r].pad);        /* +5 on the pad */
            }
            a->setP(a, pidx("mxa1"), 1.0f);                  /* AMT = +100 -> +50 */
            a->setP(a, pidx("mxd1"), (routes[r].master ? 66.0f : 64.0f) / (NDST - 1));
            note_on(a);
            measure(a, 8, M_RMS);                           /* settle */
            rms = measure(a, 64, M_RMS);                    /* ~0.19 s: ~4 LFO cycles */
            CHECK(rms < 1e-9, "%s = 0 + %s: rms %.9f (want exact silence)",
                  routes[r].master ? "master_vol" : "mix_vol1", routes[r].what, rms);
            a->d(a, 1, 0, 0, 0, 0);
        }
    }

    /* The tempo-sync check (the 1.0 note #11): at the 120 BPM the host reports, a 1/4 LFO
     * cycle and a 1/4 synced delay must both span 500 ms -- measured on real audio, since
     * the two paths compute their time differently (lfo_hz vs delay_time_text). */
    {
        AEffect *a = VSTPluginMain(host);
        double per;
        a->setP(a, pidx("lfo1_sync"), 1.0f);
        a->setP(a, pidx("lfo1_div"), 6.0f / 16.0f);    /* "1/4" in the bars-first DIVS order */
        a->setP(a, pidx("lfo1_depth"), 1.0f);
        a->setP(a, pidx("mxa1"), 1.0f);
        a->setP(a, pidx("mxd1"), 64.0f / (NDST - 1));  /* LEVEL: the envelope wobbles */
        note_on(a);
        per = peaks_period(render_capture(a, 176400, -1), 600);   /* 4 s */
        CHECK(per > 0 && fabs(per - 0.5) < 0.04, "sync: LFO 1/4 period %.3f s (want 0.500)", per);
        a->d(a, 1, 0, 0, 0, 0);

        a = VSTPluginMain(host);
        a->setP(a, pidx("d_sync_l"), 1.0f);
        a->setP(a, pidx("d_sync_r"), 1.0f);
        a->setP(a, pidx("d_l"), 16.0f / 127.0f);       /* knob 16 -> grid step 2 = the 1/4 slot */
        a->setP(a, pidx("d_r"), 16.0f / 127.0f);
        a->setP(a, pidx("d_mix"), 64.0f / 127.0f);
        /* A long release (rel_s(67) ~= 0.82 s) keeps a voice -- and with it the FX chain,
         * which skips entirely when the layer is silent -- alive past the 500 ms echo, while
         * the dry tail has already decayed to ~1.6% (under echo_gap's 12% threshold), so the
         * dry burst and its echo read as two separate runs. */
        a->setP(a, pidx("e_rel"), 67.0f / 100.0f);
        note_on(a);
        per = echo_gap(render_capture(a, 88200, 3 * 128), 600);   /* 8 ms burst + 2 s */
        CHECK(per > 0 && fabs(per - 0.5) < 0.04, "sync: delay 1/4 echo gap %.3f s (want 0.500)", per);
        a->d(a, 1, 0, 0, 0, 0);
    }

    {   /* SYNC used to make the Lx RATE destination a no-op: lfo_hz() takes the frequency from
         * the division and never reads the RATE knob, so a pad routed to it did nothing with
         * sync on.  It now detunes the synced rate (full amount = an octave either way), so a
         * 1/4 division with +50 of RATE must run at 2x -- 0.25 s, not 0.500 s. */
        AEffect *a = VSTPluginMain(host);
        double per;
        a->setP(a, pidx("lfo1_sync"), 1.0f);
        a->setP(a, pidx("lfo1_div"), 6.0f / 16.0f);     /* "1/4" in the bars-first DIVS order */
        a->setP(a, pidx("lfo1_depth"), 1.0f);
        a->setP(a, pidx("mxs1"), src_opt("mxs1", 4));   /* ENV 1: sustains at full level */
        a->setP(a, pidx("mxd1"), 33.0f / (NDST - 1));   /* L1 RATE, block-level */
        a->setP(a, pidx("mxa1"), 1.0f);                 /* AMT = +100 -> +50 -> x2 */
        a->setP(a, pidx("mxs2"), src_opt("mxs2", 0));   /* LFO 1, so its period is audible */
        a->setP(a, pidx("mxd2"), 64.0f / (NDST - 1));   /* LEVEL */
        a->setP(a, pidx("mxa2"), 1.0f);
        note_on(a);
        per = peaks_period(render_capture(a, 176400, -1), 600);   /* 4 s */
        CHECK(per > 0.15 && per < 0.40,
              "sync + L1 RATE detunes the synced LFO: period %.3f s (want ~0.250; 0.500 would "
              "mean the destination is still ignored)", per);
        a->d(a, 1, 0, 0, 0, 0);
    }

    {   /* The layer-page carry (the 1.0 note #14): after touching a knob and switching to
         * layer 2, the wrapper must re-report the same base key's L2 parameter, so the
         * host's selected parameter follows the page (Noisetables 2.0 behaviour). */
        AEffect *a = VSTPluginMain(host);
        float L[128], R[128], *o[2] = { L, R };
        int tgt = pidx("l2_fold_l");
        memset(g_auto, 0, sizeof g_auto);
        a->setP(a, pidx("fold_l"), 0.5f);
        a->setP(a, pidx("layer"), 0.5f);               /* -> Layer 2 */
        a->pr(a, 0, o, 128);                           /* the deferred automate rides the block */
        CHECK(g_auto[tgt] > 0, "layer carry: switching to L2 automated l2_fold_l (%d call(s))",
              g_auto[tgt]);
        a->d(a, 1, 0, 0, 0, 0);
    }

    printf(fails ? "matrix probe FAILED (%d)\n" : "matrix probe: all destinations audible\n", fails);
    return fails ? 1 : 0;
}

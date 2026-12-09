/* level_probe: measure a preset's peak on a C-E-G chord and trim its levels to -6 dBFS.
 *
 * Usage:  level_probe <chunk.bin>            (the FxBk-unwrapped classic text chunk)
 *
 * Loads the chunk into a FRESH engine instance per measurement (deterministic LFO/envelope
 * phases), plays notes 60/64/67 at velocity 100 held for 4 s, and reports the true peak over
 * both channels.  It then trims master_vol first (the global trim, linear below the soft
 * clip), then the layer faders only when the master is already at 100, re-measuring after
 * every change until the peak sits inside -6.00 +/- 0.05 dB (the 1% knob steps are 0.087 dB,
 * so half a step is the best any knob combination can do).
 *
 * Prints one line per attempt, then:
 *   RESULT <ok|too-quiet|silent> before=<dB> after=<dB> master=<v> f=<a,b,c>
 * Exit 0 when the written values land in the window, 1 otherwise.
 *
 * Build with test.sh's flow (this file in host_test.c's place).  Only the standard library. */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "params.h"

typedef struct AEffect AEffect;
typedef intptr_t (*cb)(AEffect *, int32_t, int32_t, intptr_t, void *, float);
struct AEffect { int32_t magic; intptr_t (*d)(AEffect *, int32_t, int32_t, intptr_t, void *, float);
 void *p; void (*setP)(AEffect *, int32_t, float); float (*getP)(AEffect *, int32_t);
 int32_t np, npar, ni, no, flags; intptr_t r1, r2; int32_t a, b, c; float io; void *obj, *user; int32_t uid, ver;
 void (*pr)(AEffect *, float **, float **, int32_t); void *pdr; char f[56]; };
extern AEffect *VSTPluginMain(cb);

#define SR 44100.0
#define SEC 4.0                       /* hold time: >2 default-LFO cycles */
#define WARMUP_BLOCKS 256             /* fixed LFO-phase settle before the chord; the
                                       * noisetable load itself is awaited by polling
                                       * wt_name's status (below), not by guessing */
#define TARGET_DB -6.0
#define WINDOW_DB 0.05                /* the goal; knob search may need fader +/-1 to land */
#define TARGET_DB -6.0
#define WINDOW_DB 0.05                /* the goal; knob search may need fader +/-1 to land */

static double ti[16];
static intptr_t host(AEffect *e, int32_t op, int32_t i, intptr_t v, void *p, float o)
{
    (void)e; (void)v; (void)p; (void)o;
    if (op == 7) { ti[4] = 120.0; ((int32_t *)&ti[8])[5] = 1 << 10; return (intptr_t)ti; }
    return 0;
}

static int pidx(const char *key)
{
    for (int i = 0; i < NPARAMS; i++) if (!strcmp(PARAMS[i].key, key)) return i;
    fprintf(stderr, "level_probe: no such param: %s\n", key);
    exit(2);
}

typedef struct { int32_t type, byteSize, deltaFrames, flags, noteLength, noteOffset;
                 char midiData[4]; char detune, nov, r1, r2; } ME;
typedef struct { int32_t n; intptr_t r; void *ev[4]; } EV;

/* One measurement on a fresh instance.  vols = {master, f1, f2, f3} plain values, or NULL to
 * take them from the chunk as written.  Returns the peak amplitude; *out_vols the four plain
 * values actually in effect. */
static double measure(const char *chunk, int len, const double *vols, double *out_vols)
{
    AEffect *a = VSTPluginMain(host);
    if (!a) { fprintf(stderr, "level_probe: VSTPluginMain failed\n"); exit(2); }
    a->d(a, 24, 0, len, (void *)chunk, 0);            /* effSetChunk */
    static const char *keys[4] = { "master_vol", "mix_vol1", "mix_vol2", "mix_vol3" };
    int idx[4];
    for (int i = 0; i < 4; i++) idx[i] = pidx(keys[i]);
    if (vols)
        for (int i = 0; i < 4; i++) a->setP(a, idx[i], (float)(vols[i] / 100.0));
    for (int i = 0; i < 4; i++) out_vols[i] = a->getP(a, idx[i]) * 100.0;

    /* Await the async noisetable load properly: wt_name's display reads L->status, which
     * says "loading <file>..." until the worker swaps the table in.  A warmup alone lost
     * this race during the batch run -- it renders faster than realtime and buys only
     * ~30 ms of wall time, less than a cold-cache disk read, and peaks came out up to
     * 4 dB wrong.  "not found"/"unreadable" statuses pass the poll on purpose: those
     * layers keep the default table, deterministically. */
    {
        int wt[3] = { pidx("wt_name"), pidx("l2_wt_name"), pidx("l3_wt_name") };
        for (int tries = 0; tries < 5000; tries++) {       /* up to ~5 s wall */
            int loading = 0;
            for (int j = 0; j < 3; j++) {
                char buf[128];
                buf[0] = 0;
                a->d(a, 7, wt[j], 0, buf, 0);              /* effGetParamDisplay */
                if (!strncmp(buf, "loading ", 8)) { loading = 1; break; }
            }
            if (!loading) break;
            usleep(1000);
        }
    }

    /* warmup: fixed silent blocks so the LFO phase before the chord is identical every run */
    {
        float wl[128], wr[128], *wo[2] = { wl, wr };
        for (int k = 0; k < WARMUP_BLOCKS; k++) a->pr(a, 0, wo, 128);
    }

    ME m[3];
    const int notes[3] = { 60, 64, 67 };              /* C-E-G, velocity 100, held */
    for (int j = 0; j < 3; j++) {
        memset(&m[j], 0, sizeof m[j]);
        m[j].type = 1; m[j].byteSize = (int32_t)sizeof(ME);
        m[j].midiData[0] = (char)0x90; m[j].midiData[1] = (char)notes[j]; m[j].midiData[2] = 100;
    }
    EV ev; ev.n = 3; ev.r = 0; ev.ev[0] = &m[0]; ev.ev[1] = &m[1]; ev.ev[2] = &m[2];
    a->d(a, 25, 0, 0, &ev, 0);                        /* effProcessEvents */

    float L[128], R[128], *o[2] = { L, R };
    double peak = 0.0;
    int blocks = (int)(SEC * SR / 128.0);
    for (int k = 0; k < blocks; k++) {
        a->pr(a, 0, o, 128);
        for (int i = 0; i < 128; i++) {
            double al = fabs((double)L[i]), ar = fabs((double)R[i]);
            if (al > peak) peak = al;
            if (ar > peak) peak = ar;
        }
    }
    a->d(a, 1, 0, 0, 0, 0);                           /* effClose */
    return peak;
}

static double to_db(double amp) { return amp > 1e-9 ? 20.0 * log10(amp) : -999.0; }

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: level_probe <chunk.bin> [chunk|master,f1,f2,f3 ...]\n"); return 2;
    }
    FILE *f = fopen(argv[1], "rb");
    if (!f) { perror(argv[1]); return 2; }
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    char *chunk = malloc((size_t)n);
    if (!chunk || fread(chunk, 1, (size_t)n, f) != (size_t)n) { fprintf(stderr, "read failed\n"); return 2; }
    fclose(f);

    if (argc >= 3) {                    /* one measurement per spec, all in THIS process:
                                         * "chunk" = values from the chunk, else m,f1,f2,f3 */
        for (int s = 2; s < argc; s++) {
            double v[4], out[4], peak;
            if (!strcmp(argv[s], "chunk")) {
                peak = measure(chunk, (int)n, NULL, out);
            } else {
                if (sscanf(argv[s], "%lf,%lf,%lf,%lf", &v[0], &v[1], &v[2], &v[3]) != 4) {
                    fprintf(stderr, "bad spec: %s\n", argv[s]); return 2;
                }
                peak = measure(chunk, (int)n, v, out);
            }
            printf("M%d db=%7.3f master=%.0f f=%.0f,%.0f,%.0f\n",
                   s - 2, to_db(peak), out[0], out[1], out[2], out[3]);
        }
        return 0;
    }

    const double target = pow(10.0, TARGET_DB / 20.0);
    double vols[4], before_vols[4];
    double peak = measure(chunk, (int)n, NULL, before_vols);
    /* The wrapper's settle()/norm_to_str lands fractional knobs on engine integers by its
     * own rules, so the loop must work in READBACK space: every value below is what the
     * engine actually stored, never what we asked for (asking for 44.86 stored 44, and
     * reporting 44.86 made the caller write 45 -- out of window). */
    for (int i = 0; i < 4; i++) vols[i] = lround(before_vols[i]);
    double before = peak;

    if (peak < 1e-5) {
        printf("RESULT silent before=-999.000 after=-999.000 master=%.0f f=%.0f,%.0f,%.0f\n",
               vols[0], vols[1], vols[2], vols[3]);
        return 1;
    }

    const char *status = "ok";
    for (int iter = 0; iter < 12; iter++) {
        double db = to_db(peak);
        printf("iter %2d  peak=%8.4f (%7.3f dB)  master=%.0f f=%.0f,%.0f,%.0f\n",
               iter, peak, db, vols[0], vols[1], vols[2], vols[3]);
        if (fabs(db - TARGET_DB) <= WINDOW_DB) break;

        double ratio = target / peak;
        double nm = vols[0], nf[3] = { vols[1], vols[2], vols[3] };
        double newm = nm * ratio;
        if (newm > 100.0) {                           /* master maxed: raise the audible faders */
            double rem = ratio / (100.0 / nm);
            newm = 100.0;
            for (int i = 0; i < 3; i++)
                if (nf[i] > 0.0) { nf[i] = nf[i] * rem; if (nf[i] > 100.0) nf[i] = 100.0; }
        } else {
            if (newm < 1.0) newm = 1.0;               /* 0 would gate the master */
            if (newm > 100.0) newm = 100.0;
        }
        /* Send INTEGERS: the wrapper settles fractional knobs by its own rules and stored
         * 43.90 as 43, so a fractional loop could never climb out of a hole it landed in. */
        int im = (int)lround(newm), iff[3];
        for (int i = 0; i < 3; i++) iff[i] = (int)lround(nf[i]);
        if (im == (int)nm && iff[0] == (int)vols[1] &&
            iff[1] == (int)vols[2] && iff[2] == (int)vols[3]) {
            status = nm >= 100.0 ? "too-quiet" : "stuck";   /* every knob where it was */
            break;
        }
        vols[0] = im; vols[1] = iff[0]; vols[2] = iff[1]; vols[3] = iff[2];
        peak = measure(chunk, (int)n, vols, before_vols);
        for (int i = 0; i < 4; i++) vols[i] = lround(before_vols[i]);   /* trust the engine */
    }
    double after_db = to_db(peak);
    if (fabs(after_db - TARGET_DB) > WINDOW_DB && !strcmp(status, "ok"))
        status = after_db < TARGET_DB ? "too-quiet" : "stuck";
    printf("RESULT %s before=%7.3f after=%7.3f master=%.0f f=%.0f,%.0f,%.0f\n",
           status, to_db(before), after_db, vols[0], vols[1], vols[2], vols[3]);
    return strcmp(status, "ok") ? 1 : 0;
}

/* peak_trim: measure and trim a preset's peak on the ACTUAL SDK build.
 *
 * Why this exists: the -6 dB pass was measured on the classic-wrapper harness at
 * velocity 100, with the X/Y pad at its saved position and a 4 s window.  On the device
 * the engine plays louder than that reference: v->amp = vel (velocity is LINEAR, so a
 * hard tap at 127 is +2.1 dB over vel 100), the pad can sit anywhere (patches route X
 * to PAN, Y to CUTOFF, ...), and slow modulations need a longer window to reach their
 * true peak.  Three presets measured 3-6 dB hotter on the device than the harness said.
 *
 * This harness closes that gap:
 *   - runs against the shipped binary (dlopen, the same opcodes the MPC uses),
 *   - waits out the async noisetable load before rendering,
 *   - measures the C-E-G chord at velocity 127,
 *   - takes the MAXIMUM peak over all nine X/Y pad positions (-5/0/+5 squared), so a
 *     pad excursion can never push the preset over the target,
 *   - uses a 16 s window (default) so slow LFOs reach their peak inside it.
 *
 * usage: peak_trim <plugin.so> <chunk.bin> [measure|trim] [seconds]
 *   measure  print three diagnostic peaks (vel100/saved pad, vel127/saved pad,
 *            vel127/all corners); changes nothing
 *   trim     integer-knob loop (master first, then the audible faders) against the
 *            vel127+corners reference until -6.00 +/- 0.05 dB or the knob grid runs
 *            out; prints RESULT <status> after=<db> master= f= for the caller to
 *            write back into the preset
 *
 * Exit 0 = in window (trim) or measurement completed (measure).
 */
#include <dlfcn.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "mpc_vst2_abi.h"
typedef struct AEffect AEffect;   /* the pinned SDK header only forward-declares it */
typedef struct VstMidiEvent VstMidiEvent;
typedef struct VstEvent VstEvent;

typedef AEffect* (*VSTPluginMainProc)(audioMasterCallback);

#define SR 44100.0
#define TARGET_DB (-6.0)
#define WINDOW_DB 0.05

static VstIntPtr host_cb(AEffect* e, VstInt32 opcode, VstInt32 index, VstIntPtr value,
                         void* ptr, float opt)
{
    (void)e; (void)index; (void)value; (void)ptr; (void)opt;
    if (opcode == audioMasterVersion) return 2400;
    return 0;
}

/* ---- plugin setup / teardown ------------------------------------------------ */

static AEffect* open_plugin(const char* lib)
{
    void* dl = dlopen(lib, RTLD_NOW | RTLD_LOCAL);
    if (!dl) { fprintf(stderr, "dlopen: %s\n", dlerror()); exit(2); }
    VSTPluginMainProc entry = (VSTPluginMainProc)(intptr_t)dlsym(dl, "VSTPluginMain");
    if (!entry) { fprintf(stderr, "no VSTPluginMain\n"); exit(2); }
    AEffect* fx = entry(host_cb);
    if (!fx || fx->magic != kEffectMagic) { fprintf(stderr, "bad AEffect\n"); exit(2); }
    fx->dispatcher(fx, effSetSampleRate, 0, 0, NULL, (float)SR);
    fx->dispatcher(fx, effSetBlockSize, 0, 128, NULL, 0.0f);
    fx->dispatcher(fx, effOpen, 0, 0, NULL, 0.0f);
    fx->dispatcher(fx, effMainsChanged, 0, 1, NULL, 0.0f);
    fx->dispatcher(fx, effStartProcess, 0, 0, NULL, 0.0f);
    return fx;
}

static void close_plugin(AEffect* fx)
{
    fx->dispatcher(fx, effStopProcess, 0, 0, NULL, 0.0f);
    fx->dispatcher(fx, effMainsChanged, 0, 0, NULL, 0.0f);
    fx->dispatcher(fx, effClose, 0, 0, NULL, 0.0f);
}

static int find_param(AEffect* fx, const char* name)
{
    char buf[128];
    for (VstInt32 i = 0; i < fx->numParams; ++i) {
        memset(buf, 0, sizeof buf);
        fx->dispatcher(fx, effGetParamName, i, 0, buf, 0.0f);
        if (!strncmp(buf, name, sizeof buf - 1)) return i;
    }
    fprintf(stderr, "no param named \"%s\"\n", name);
    exit(2);
}

static const char* VOLKEYS[4] = { "MASTER VOL", "MIX VOL 1", "MIX VOL 2", "MIX VOL 3" };

/* the four knob values as the engine stores them (0..100 integers) */
static void read_vols(AEffect* fx, double* vols)
{
    for (int i = 0; i < 4; ++i)
        vols[i] = lround(fx->getParameter(fx, find_param(fx, VOLKEYS[i])) * 100.0);
}

static void apply_vols(AEffect* fx, const double* vols)
{
    for (int i = 0; i < 4; ++i)
        fx->setParameter(fx, find_param(fx, VOLKEYS[i]), (float)(vols[i] / 100.0));
}

/* ---- rendering -------------------------------------------------------------- */

static void render_blocks(AEffect* fx, int blocks, double* peak)
{
    float l[128], r[128];
    float* ins[2] = { l, r };
    float* outs[2] = { l, r };
    for (int b = 0; b < blocks; ++b) {
        memset(l, 0, sizeof l); memset(r, 0, sizeof r);
        fx->processReplacing(fx, ins, outs, 128);
        for (int i = 0; i < 128; ++i) {
            double al = fabs((double)l[i]), ar = fabs((double)r[i]);
            if (al > *peak) *peak = al;
            if (ar > *peak) *peak = ar;
        }
    }
}

static void chord(AEffect* fx, int vel)
{
    VstMidiEvent m[3];
    const int notes[3] = { 60, 64, 67 };
    for (int j = 0; j < 3; ++j) {
        memset(&m[j], 0, sizeof m[j]);
        m[j].type = kVstMidiType;
        m[j].byteSize = (VstInt32)sizeof(VstMidiEvent);
        m[j].midiData[0] = (char)0x90;
        m[j].midiData[1] = (char)notes[j];
        m[j].midiData[2] = (char)vel;
    }
    struct { VstInt32 n; VstIntPtr r; VstEvent* ev[3]; } evs;
    evs.n = 3; evs.r = 0;
    evs.ev[0] = (VstEvent*)&m[0]; evs.ev[1] = (VstEvent*)&m[1]; evs.ev[2] = (VstEvent*)&m[2];
    fx->dispatcher(fx, effProcessEvents, 0, 0, &evs, 0.0f);
}

static double to_db(double a) { return a > 1e-9 ? 20.0 * log10(a) : -999.0; }

/* One peak measurement on a FRESH instance: setChunk -> wait out the async table load
 * (a wall-clock wait; rendering alone is faster than realtime and would race it) ->
 * optional knob override -> short deterministic warmup (LFO phase) -> chord -> render.
 * corners: move x/y over all nine -5/0/+5 positions before rendering and keep the max. */
static double measure(const char* lib, const uint8_t* chunk, size_t n,
                      const double* vols /* NULL = keep the chunk's knobs */,
                      int vel, int corners, double seconds)
{
    AEffect* fx = open_plugin(lib);
    fx->dispatcher(fx, effSetChunk, 0, (VstIntPtr)n, (void*)chunk, (float)n);
    usleep(500000);                                  /* the worker's file read */
    if (vols) apply_vols(fx, vols);

    float wl[128], wr[128]; float* wi[2] = { wl, wr }; float* wo[2] = { wl, wr };
    for (int b = 0; b < 64; ++b) fx->processReplacing(fx, wi, wo, 128);   /* LFO settle */

    chord(fx, vel);
    double peak = 0.0;
    int blocks = (int)(seconds * SR / 128.0);
    if (corners) {
        int xi = find_param(fx, "X"), yi = find_param(fx, "Y");
        for (int ix = 0; ix < 3; ++ix)
            for (int iy = 0; iy < 3; ++iy) {
                fx->setParameter(fx, xi, (float)ix * 0.5f);   /* -5, 0, +5 */
                fx->setParameter(fx, yi, (float)iy * 0.5f);
                render_blocks(fx, blocks, &peak);
            }
    } else {
        render_blocks(fx, blocks, &peak);
    }
    close_plugin(fx);
    return peak;
}

/* ---- the two modes ---------------------------------------------------------- */

static int do_measure(const char* lib, const uint8_t* chunk, size_t n, double seconds)
{
    printf("COND vel100/saved-pad  peak=%8.3f\n",
           to_db(measure(lib, chunk, n, NULL, 100, 0, seconds)));
    printf("COND vel127/saved-pad  peak=%8.3f\n",
           to_db(measure(lib, chunk, n, NULL, 127, 0, seconds)));
    printf("COND vel127/corners    peak=%8.3f\n",
           to_db(measure(lib, chunk, n, NULL, 127, 1, seconds)));
    return 0;
}

static int do_trim(const char* lib, const uint8_t* chunk, size_t n, double seconds)
{
    printf("COND vel100/saved-pad  peak=%8.3f\n",
           to_db(measure(lib, chunk, n, NULL, 100, 0, seconds)));
    printf("COND vel127/saved-pad  peak=%8.3f\n",
           to_db(measure(lib, chunk, n, NULL, 127, 0, seconds)));

    const double target = pow(10.0, TARGET_DB / 20.0);
    double vols[4], ref;
    {
        AEffect* fx = open_plugin(lib);
        fx->dispatcher(fx, effSetChunk, 0, (VstIntPtr)n, (void*)chunk, (float)n);
        usleep(200000);
        read_vols(fx, vols);
        close_plugin(fx);
    }

    const char* status = "ok";
    for (int iter = 0; iter < 12; ++iter) {
        ref = measure(lib, chunk, n, vols, 127, 1, seconds);
        double db = to_db(ref);
        printf("iter %2d  peak=%8.4f (%7.3f dB)  master=%.0f f=%.0f,%.0f,%.0f\n",
               iter, ref, db, vols[0], vols[1], vols[2], vols[3]);
        if (fabs(db - TARGET_DB) <= WINDOW_DB) break;

        double ratio = target / ref;
        double nm = vols[0], nf[3] = { vols[1], vols[2], vols[3] };
        double newm = nm * ratio;
        if (newm > 100.0) {                            /* master maxed: raise audible faders */
            double rem = ratio / (100.0 / nm);
            newm = 100.0;
            for (int i = 0; i < 3; ++i)
                if (nf[i] > 0.0) { nf[i] = nf[i] * rem; if (nf[i] > 100.0) nf[i] = 100.0; }
        } else {
            if (newm < 1.0) newm = 1.0;
            if (newm > 100.0) newm = 100.0;
        }
        int im = (int)lround(newm), iff[3];
        for (int i = 0; i < 3; ++i) iff[i] = (int)lround(nf[i]);
        if (im == (int)nm && iff[0] == (int)vols[1] &&
            iff[1] == (int)vols[2] && iff[2] == (int)vols[3]) {
            status = nm >= 100.0 ? "too-quiet" : "stuck";
            break;
        }
        vols[0] = im; vols[1] = iff[0]; vols[2] = iff[1]; vols[3] = iff[2];
    }

    /* The master alone often cannot land inside the window: below ~66 one integer step
     * is more than 0.10 dB, so the loop ends "stuck" one grid point away.  Search knob
     * combinations around that state (master +/-1 with the loudest audible fader +/-1,
     * and single-fader moves) measured against the same vel127+corners reference, and
     * take the first in-window candidate, else the nearest.  A fader at 0 is never
     * raised (a muted layer stays muted) and never pushed to 0 (that would mute it). */
    {
        double best_peak = ref, best[4] = { vols[0], vols[1], vols[2], vols[3] };
        int found = 0;
        if (fabs(to_db(ref) - TARGET_DB) > WINDOW_DB) {
            /* audible faders, loudest first */
            int aud[3], na = 0;
            for (int i = 0; i < 3; ++i) if (vols[1 + i] > 0) aud[na++] = i;
            for (int a = 0; a < na; ++a)
                for (int b = a + 1; b < na; ++b)
                    if (vols[1 + aud[a]] < vols[1 + aud[b]]) { int t = aud[a]; aud[a] = aud[b]; aud[b] = t; }
            int ntop = na < 2 ? na : 2;

            double cand[24][4]; int nc = 0;
            static const int dms[3] = { 0, 1, -1 }, dfs[4] = { 1, -1, 2, -2 };
            for (int di = 0; di < 3; ++di)
                for (int j = 0; j < ntop; ++j)
                    for (int fi = 0; fi < 4; ++fi) {
                        double c[4] = { vols[0] + dms[di], vols[1], vols[2], vols[3] };
                        c[1 + aud[j]] += dfs[fi];
                        if (c[0] < 1 || c[0] > 100) continue;
                        if (c[1 + aud[j]] < 1 || c[1 + aud[j]] > 100) continue;
                        int dup = 0;
                        for (int k = 0; k < nc; ++k)
                            if (!memcmp(cand[k], c, sizeof c)) { dup = 1; break; }
                        if (!dup && nc < 24) { memcpy(cand[nc], c, sizeof c); ++nc; }
                    }

            for (int k = 0; k < nc && !found; ++k) {
                double pk = measure(lib, chunk, n, cand[k], 127, 1, seconds);
                double db = to_db(pk);
                printf("combo %2d  peak=%8.4f (%7.3f dB)  master=%.0f f=%.0f,%.0f,%.0f\n",
                       k, pk, db, cand[k][0], cand[k][1], cand[k][2], cand[k][3]);
                if (fabs(db - TARGET_DB) <= WINDOW_DB) {
                    memcpy(best, cand[k], sizeof best); best_peak = pk; found = 1;
                } else if (fabs(db - TARGET_DB) < fabs(to_db(best_peak) - TARGET_DB)) {
                    memcpy(best, cand[k], sizeof best); best_peak = pk;
                }
            }
        }
        int changed = memcmp(best, vols, sizeof best) != 0;
        memcpy(vols, best, sizeof vols);
        ref = best_peak;
        double fdb = to_db(ref);
        if (fabs(fdb - TARGET_DB) <= WINDOW_DB)
            status = changed ? "combo" : "ok";
        else
            status = (vols[0] >= 100.0 && changed == 0) ? "too-quiet" : "nearest";
    }
    printf("RESULT %s after=%7.3f master=%.0f f=%.0f,%.0f,%.0f\n",
           status, to_db(ref), vols[0], vols[1], vols[2], vols[3]);
    return strcmp(status, "ok") && strcmp(status, "combo") ? 1 : 0;
}

/* Greedy local search for the presets the trim+combo pass could not land: from the
 * file's current knobs, try +/-1 on the master and on every audible fader each round,
 * move to whatever gets closest to -6.0, stop in-window or when nothing improves. */
static int do_refine(const char* lib, const uint8_t* chunk, size_t n, double seconds)
{
    const double target = pow(10.0, TARGET_DB / 20.0);
    double vols[4], peak;
    {
        AEffect* fx = open_plugin(lib);
        fx->dispatcher(fx, effSetChunk, 0, (VstIntPtr)n, (void*)chunk, (float)n);
        usleep(200000);
        read_vols(fx, vols);
        close_plugin(fx);
    }
    peak = measure(lib, chunk, n, vols, 127, 1, seconds);
    double start_db = to_db(peak);

    for (int round = 0; round < 8; ++round) {
        double db = to_db(peak);
        printf("round %d  peak=%8.4f (%7.3f dB)  master=%.0f f=%.0f,%.0f,%.0f\n",
               round, peak, db, vols[0], vols[1], vols[2], vols[3]);
        if (fabs(db - TARGET_DB) <= WINDOW_DB) break;

        double best[4], best_peak = peak; memcpy(best, vols, sizeof best);
        int best_dev = 0;
        double dev0 = fabs(db - TARGET_DB);
        /* the master */
        for (int d = -1; d <= 1; d += 2) {
            double c[4] = { vols[0] + d, vols[1], vols[2], vols[3] };
            if (c[0] < 1 || c[0] > 100) continue;
            double pk = measure(lib, chunk, n, c, 127, 1, seconds);
            double dev = fabs(to_db(pk) - TARGET_DB);
            printf("  try master=%-3.0f      -> %7.3f dB\n", c[0], to_db(pk));
            if (dev <= WINDOW_DB) { memcpy(vols, c, sizeof vols); peak = pk; best_dev = 1; break; }
            if (dev < fabs(to_db(best_peak) - TARGET_DB)) { memcpy(best, c, sizeof best); best_peak = pk; }
        }
        if (best_dev) continue;
        /* each audible fader, +/-1 (never 0: a mute; never from 0: an unmute) */
        for (int i = 0; i < 3 && !best_dev; ++i) {
            if (vols[1 + i] <= 0) continue;
            for (int d = -1; d <= 1; d += 2) {
                double c[4] = { vols[0], vols[1], vols[2], vols[3] };
                c[1 + i] += d;
                if (c[1 + i] < 1 || c[1 + i] > 100) continue;
                double pk = measure(lib, chunk, n, c, 127, 1, seconds);
                double dev = fabs(to_db(pk) - TARGET_DB);
                printf("  try f%-2d=%-3.0f        -> %7.3f dB\n", i + 1, c[1 + i], to_db(pk));
                if (dev <= WINDOW_DB) { memcpy(vols, c, sizeof vols); peak = pk; best_dev = 1; break; }
                if (dev < fabs(to_db(best_peak) - TARGET_DB)) { memcpy(best, c, sizeof best); best_peak = pk; }
            }
        }
        if (best_dev) continue;
        if (memcmp(best, vols, sizeof best) == 0) break;      /* no improvement possible */
        memcpy(vols, best, sizeof vols); peak = best_peak;
    }
    int inwin = fabs(to_db(peak) - TARGET_DB) <= WINDOW_DB;
    printf("RESULT %s before=%7.3f after=%7.3f master=%.0f f=%.0f,%.0f,%.0f\n",
           inwin ? "ok" : "nearest", start_db, to_db(peak),
           vols[0], vols[1], vols[2], vols[3]);
    return inwin ? 0 : 1;
}

/* Verify one built-in program: select it, then save the state back out -- the caller
 * compares that chunk against the preset file the program was generated from. */
static int do_program(const char* lib, int idx, const char* out_path)
{
    AEffect* fx = open_plugin(lib);
    fx->dispatcher(fx, effSetProgram, 0, idx, NULL, 0.0f);
    char name[256];
    memset(name, 0, sizeof name);
    fx->dispatcher(fx, effGetProgramName, 0, 0, name, 0.0f);
    void* ptr = NULL;
    VstIntPtr n = fx->dispatcher(fx, effGetChunk, 0, 0, &ptr, 0.0f);
    if (n <= 0 || !ptr) { fprintf(stderr, "effGetChunk failed after setProgram\n"); return 1; }
    FILE* f = fopen(out_path, "wb");
    if (!f) { perror(out_path); return 2; }
    fwrite(ptr, 1, (size_t)n, f);
    fclose(f);
    printf("PROGRAM %d name=%s bytes=%ld\n", idx, name, (long)n);
    close_plugin(fx);
    return 0;
}

int main(int argc, char** argv)
{
    if (argc < 3) {
        fprintf(stderr, "usage: %s <plugin.so> <chunk.bin|-> [measure|trim|refine] [seconds]\n"
                        "       %s <plugin.so> - program <index> <out.bin>\n",
                argv[0], argv[0]);
        return 2;
    }
    const char* lib = argv[1], *path = argv[2];
    const char* mode = argc > 3 ? argv[3] : "trim";
    double seconds = argc > 4 ? atof(argv[4]) : 16.0;

    if (!strcmp(mode, "program")) {          /* program <index> <out.bin>, no chunk needed */
        if (argc < 6) { fprintf(stderr, "usage: %s <so> - program <index> <out.bin>\n", argv[0]); return 2; }
        return do_program(lib, atoi(argv[4]), argv[5]);
    }

    FILE* f = fopen(path, "rb");
    if (!f) { perror(path); return 2; }
    fseek(f, 0, SEEK_END); long len = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t* chunk = malloc((size_t)len);
    if (!chunk || fread(chunk, 1, (size_t)len, f) != (size_t)len) {
        fprintf(stderr, "read failed\n"); return 2;
    }
    fclose(f);

    if (!strcmp(mode, "measure")) return do_measure(lib, chunk, (size_t)len, seconds);
    if (!strcmp(mode, "trim"))    return do_trim(lib, chunk, (size_t)len, seconds);
    if (!strcmp(mode, "refine"))  return do_refine(lib, chunk, (size_t)len, seconds);
    fprintf(stderr, "unknown mode %s\n", mode);
    return 2;
}

/* Chunk round-trip probe: every parameter a preset saves must come back from it.
 *
 * The 1.0 preset note ("both Noisetable position and cutoff position, and possibly other
 * parameters either aren't saving to the file or aren't being recognized when reloading")
 * was build_state() writing keys set_key() has no branch for (pos/sel/cut/res/cut2/res2/
 * chan) -- so the chunk saved fine, loaded fine, and silently dropped them.  This sets every
 * savable parameter on instance A to a non-default value, snapshots what the engine actually
 * took, hands A's chunk to a fresh instance B, and requires B to read back the same numbers.
 * Anything build_state() omits or set_key() refuses shows up as a FAIL here.
 *
 * Second half: a hand-written chunk in the PRE-1.0 key names, which restore_state()'s
 * legacy_key() must still accept (old .xpl files in the wild).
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
extern AEffect *VSTPluginMain(cb);

static int fails, checks;
/* One line per failing parameter only: this walks the whole parameter set, so a pass would
 * otherwise print several hundred "ok" lines through test.sh. */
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

/* Not part of a preset: momentary triggers (the engine's state is always 0), the stepper
 * arrows (a step_of key is never sent to the DSP), the layout's hidden "<key>__open" popup
 * flags (the wrapper keeps those itself) and the one string parameter (text, not a value). */
static int savable(int i)
{
    const param_t *p = &PARAMS[i];
    return !p->momentary && p->step_target < 0 && p->popup_of < 0 && !p->string_display;
}

/* The half-step a rounded parameter may legitimately differ by (an int param keeps the
 * engine's integer, the wrapper's own knob position may sit between two of them). */
static float tol_of(int i)
{
    const param_t *p = &PARAMS[i];
    if (p->nopts > 1) return 0.5f / (float)(p->nopts - 1) + 1e-3f;
    if (p->int_display && p->max > p->min) return 0.5f / (p->max - p->min) + 1e-3f;
    return 1e-3f;
}

/* A value that is NOT this parameter's default, in normalized 0..1. */
static float cand_of(int i, float base)
{
    (void)i;
    return base < 0.5f ? 0.75f : 0.25f;
}

int main(void)
{
    static float base[NPARAMS], want[NPARAMS];
    static char used[NPARAMS];
    AEffect *a, *b;
    void *ch = 0;
    intptr_t n;
    int i, nused = 0, nskip = 0;

    a = VSTPluginMain(host);
    if (!a) { printf("FAIL no plugin\n"); return 1; }

    for (i = 0; i < NPARAMS; i++) {              /* a fresh instance is at the defaults */
        if (!savable(i)) { nskip++; continue; }
        base[i] = a->getP(a, i);
    }
    for (i = 0; i < NPARAMS; i++) {
        if (!savable(i)) continue;
        a->setP(a, i, cand_of(i, base[i]));
    }
    for (i = 0; i < NPARAMS; i++) {              /* what the engine actually took */
        if (!savable(i)) continue;
        want[i] = a->getP(a, i);
        used[i] = fabsf(want[i] - base[i]) > tol_of(i);
        if (used[i]) nused++;
    }
    CHECK(nused > 250, "%d of %d savable parameters moved off their default (%d deliberately not saved)",
          nused, NPARAMS - nskip, nskip);

    n = a->d(a, 23, 0, 0, &ch, 0);               /* effGetChunk */
    CHECK(n > 0 && n < 8192, "chunk is %ld bytes (the wrapper's buffer is 8192; a full one means "
          "build_state() had to drop keys)", (long)n);
    if (n > 0) {
        /* A momentary trigger must never be written into the chunk: loading the patch would
         * PRESS it.  (INIT/COPY/PASTE are momentary too; xy_reset is the 1.1 one.) */
        CHECK(strstr((char *)ch, "xy_reset") == NULL,
              "the momentary xy_reset is not in the chunk");
        b = VSTPluginMain(host);
        b->d(b, 24, 0, n, ch, 0);                /* effSetChunk */
        for (i = 0; i < NPARAMS; i++) {
            float got;
            if (!savable(i) || !used[i]) continue;
            got = b->getP(b, i);
            CHECK(fabsf(got - want[i]) <= tol_of(i),
                  "chunk restores %-14s %.4f -> %.4f (want %.4f)", PARAMS[i].key,
                  want[i], got, want[i]);
        }
        b->d(b, 1, 0, 0, 0, 0);                  /* effClose */
    }
    a->d(a, 1, 0, 0, 0, 0);

    {   /* the pre-1.0 key names: an older .xpl still has to land on the same parameters */
        static const struct { const char *key; float norm; } old[] = {
            { "wt_pos", 0.55f }, { "flt_cut", 0.33f }, { "flt_res", 0.44f },
            { "flt_cut2", 0.66f }, { "flt_res2", 0.77f }, { "ch", 5.0f / 16.0f } };
        const char *legacy = "3\tlayer=0\tpos=55\tcut=33\tres=44\tcut2=66\tres2=77\tchan=5\tsel=1";
        AEffect *t = VSTPluginMain(host), *c;
        int have_files;
        t->setP(t, pidx("wt_sel"), 1.0f);         /* reaches the last file, if the folder has any */
        have_files = t->getP(t, pidx("wt_sel")) > 0.0f;
        t->d(t, 1, 0, 0, 0, 0);

        c = VSTPluginMain(host);
        c->d(c, 24, 0, (intptr_t)strlen(legacy) + 1, (void *)legacy, 0);
        for (i = 0; i < (int)(sizeof old / sizeof old[0]); i++)
            CHECK(fabsf(c->getP(c, pidx(old[i].key)) - old[i].norm) <= 1e-3f,
                  "legacy chunk %-9s -> %-9s %.4f (want %.4f)", "", old[i].key,
                  c->getP(c, pidx(old[i].key)), old[i].norm);
        if (have_files)
            CHECK(fabsf(c->getP(c, pidx("wt_sel")) - 0.01f) <= 1e-4f,
                  "legacy chunk sel       -> wt_sel   %.4f (want 0.010)", c->getP(c, pidx("wt_sel")));
        else
            printf("skip legacy sel: the noisetables folder is empty\n");
        c->d(c, 1, 0, 0, 0, 0);
    }

    if (fails) printf("preset probe FAILED (%d of %d checks)\n", fails, checks);
    else printf("preset probe: all %d checks pass -- every parameter round-trips\n", checks);
    return fails ? 1 : 0;
}

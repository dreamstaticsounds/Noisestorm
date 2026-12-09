/* sdk_patch_test: prove a converted patch loads in the Noisestormsdk plugin.
 *
 * usage: sdk_patch_test <plugin.so> <new-chunk-file> [--old <original-chunk-file>]
 *
 * The SDK framework's state is the binary "MPCP" format; Noisestorm 1.1.0's is a text
 * "3\tkey=value..." chunk.  This drives the built plugin through the same opcodes the MPC
 * uses (effGetChunk / effSetChunk) and checks:
 *
 *   1. effSetChunk(new) succeeds,
 *   2. the state the plugin saves back matches what we put in (ids and plain values),
 *   3. with --old: the ORIGINAL 1.1.0 chunk is REJECTED (returns 0) and leaves every
 *      parameter untouched -- which is the answer to "will my 1.1.0 presets work as-is?"
 *
 * Exit 0 = all checks passed.  Native build only; run it against build/native/<slug>.so.
 */
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mpc_vst2_abi.h"
typedef struct AEffect AEffect;   /* the pinned SDK's header only forward-declares it; a
                                  * redefinition to the same type is legal C11, so this
                                  * compiles against both the pinned and newer headers */

typedef AEffect* (*VSTPluginMainProc)(audioMasterCallback);

/* The MPC answers the version probe with a non-zero VST version; everything else can be 0
 * for a state-only test (no audio, no MIDI). */
static VstIntPtr host_cb(AEffect* e, VstInt32 opcode, VstInt32 index, VstIntPtr value,
                         void* ptr, float opt)
{
    (void)e; (void)index; (void)value; (void)ptr; (void)opt;
    if (opcode == audioMasterVersion) return 2400;
    return 0;
}

/* ---- the MPCP format (framework/mpc_plugin.h internalSaveState) ---- */
typedef struct { char id[300]; float plain, norm; } entry_t;

static int parse_mpcp(const uint8_t* b, size_t n, entry_t* out, int max, char* extra, size_t extra_n)
{
    if (n < 12 || memcmp(b, "MPCP", 4) != 0) return -1;
    uint32_t ver = (uint32_t)b[4] | ((uint32_t)b[5] << 8) | ((uint32_t)b[6] << 16) | ((uint32_t)b[7] << 24);
    uint32_t count = (uint32_t)b[8] | ((uint32_t)b[9] << 8) | ((uint32_t)b[10] << 16) | ((uint32_t)b[11] << 24);
    size_t pos = 12;
    int got = 0;
    if (ver != 2) fprintf(stderr, "note: MPCP version %u (expected 2)\n", ver);
    for (uint32_t i = 0; i < count; ++i)
    {
        if (pos >= n) return -2;
        uint8_t ln = b[pos++];
        if (pos + ln + 8 > n || got >= max) return -3;
        memcpy(out[got].id, b + pos, ln);
        out[got].id[ln] = 0;
        pos += ln;
        memcpy(&out[got].plain, b + pos, 4); pos += 4;
        memcpy(&out[got].norm, b + pos, 4); pos += 4;
        ++got;
    }
    if (extra && pos + 4 <= n)
    {
        uint32_t el = (uint32_t)b[pos] | ((uint32_t)b[pos + 1] << 8) | ((uint32_t)b[pos + 2] << 16)
                    | ((uint32_t)b[pos + 3] << 24);
        pos += 4;
        if (pos + el <= n)
        {
            size_t c = el < extra_n - 1 ? el : extra_n - 1;
            memcpy(extra, b + pos, c);
            extra[c] = 0;
        }
    }
    return got;
}

static uint8_t* read_file(const char* path, size_t* len)
{
    FILE* f = fopen(path, "rb");
    if (!f) { fprintf(stderr, "cannot open %s\n", path); return NULL; }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t* b = (uint8_t*)malloc((size_t)n + 1);
    if (!b || fread(b, 1, (size_t)n, f) != (size_t)n) { fclose(f); free(b); return NULL; }
    fclose(f);
    b[n] = 0;
    *len = (size_t)n;
    return b;
}

int main(int argc, char** argv)
{
    if (argc < 3) { fprintf(stderr, "usage: %s <plugin.so> <new-chunk> [--old <chunk>]\n", argv[0]); return 2; }
    const char* lib = argv[1], *chunk_path = argv[2], *old_path = NULL;
    for (int i = 3; i + 1 < argc; ++i)
        if (!strcmp(argv[i], "--old")) old_path = argv[i + 1];

    void* dl = dlopen(lib, RTLD_NOW | RTLD_LOCAL);
    if (!dl) { fprintf(stderr, "dlopen: %s\n", dlerror()); return 2; }
    VSTPluginMainProc entry = (VSTPluginMainProc)(intptr_t)dlsym(dl, "VSTPluginMain");
    if (!entry) { fprintf(stderr, "no VSTPluginMain: %s\n", dlerror()); return 2; }

    AEffect* fx = entry(host_cb);
    if (!fx) { fprintf(stderr, "VSTPluginMain returned null\n"); return 2; }
    printf("loaded: magic ok, %d params, id 0x%08x, version %d\n",
           fx->numParams, (unsigned)fx->uniqueID, fx->version);
    fx->dispatcher(fx, effOpen, 0, 0, NULL, 0.0f);

    int fails = 0;

    /* 1. the converted chunk must load */
    size_t n = 0;
    uint8_t* chunk = read_file(chunk_path, &n);
    if (!chunk) return 2;
    VstIntPtr rc = fx->dispatcher(fx, effSetChunk, 0, (VstIntPtr)n, chunk, (float)n);
    printf("%s effSetChunk(converted) -> %lld\n", rc == 1 ? "PASS" : "FAIL", (long long)rc);
    if (rc != 1) ++fails;
    free(chunk);

    /* 2. what the plugin saves back must match what we gave it */
    void* out = NULL;
    VstIntPtr got = fx->dispatcher(fx, effGetChunk, 0, 0, &out, 0.0f);
    if (got <= 0 || !out) { printf("FAIL effGetChunk -> %lld\n", (long long)got); ++fails; }
    else
    {
        entry_t saved[600];
        char extra[4096];
        extra[0] = 0;
        int nsaved = parse_mpcp((const uint8_t*)out, (size_t)got, saved, 600, extra, sizeof extra);
        size_t m = 0;
        uint8_t* want = read_file(chunk_path, &m);
        entry_t want_e[600];
        char want_extra[4096];
        want_extra[0] = 0;
        int nwant = want ? parse_mpcp(want, m, want_e, 600, want_extra, sizeof want_extra) : -1;
        int missing = 0, mismatched = 0;
        for (int i = 0; i < nwant; ++i)
        {
            int found = 0;
            for (int j = 0; j < nsaved; ++j)
                if (!strcmp(want_e[i].id, saved[j].id))
                {
                    found = 1;
                    float a = want_e[i].plain, b = saved[j].plain;
                    float tol = 1e-3f * (1.0f + (a < 0 ? -a : a));
                    if ((a - b > tol) || (b - a > tol)) { ++mismatched; printf("  value %s: wanted %g, saved %g\n", want_e[i].id, a, b); }
                    break;
                }
            if (!found) { ++missing; if (missing < 6) printf("  missing id: %s\n", want_e[i].id); }
        }
        /* The plugin saves its WHOLE parameter set (430); a patch only carries the 372 the
         * original considered savable, the rest come back as defaults.  What matters is that
         * every id we wrote is present with the right value. */
        if (nsaved >= nwant && !missing && !mismatched)
            printf("PASS state round-trip: all %d patched parameters present and unchanged "
                   "(plugin reports %d; extra state %zu bytes: %s)\n",
                   nwant, nsaved, strlen(extra), extra[0] ? extra : "none");
        else
        {
            printf("FAIL state round-trip: saved %d, wanted %d, missing %d, mismatched %d\n",
                   nsaved, nwant, missing, mismatched);
            ++fails;
        }
        free(want);
    }

    /* 3. the ORIGINAL 1.1.0 chunk must be refused, leaving parameters alone */
    if (old_path)
    {
        size_t on = 0;
        uint8_t* oldc = read_file(old_path, &on);
        if (oldc)
        {
            void* before = NULL;
            VstIntPtr nb = fx->dispatcher(fx, effGetChunk, 0, 0, &before, 0.0f);
            uint8_t* before_copy = (nb > 0 && before) ? (uint8_t*)malloc((size_t)nb) : NULL;
            if (before_copy) memcpy(before_copy, before, (size_t)nb);

            VstIntPtr orc = fx->dispatcher(fx, effSetChunk, 0, (VstIntPtr)on, oldc, (float)on);
            void* after = NULL;
            VstIntPtr na = fx->dispatcher(fx, effGetChunk, 0, 0, &after, 0.0f);
            int unchanged = before_copy && na == nb && after && !memcmp(before_copy, after, (size_t)nb);
            printf("%s original 1.1.0 chunk refused (effSetChunk -> %lld) and parameters untouched\n",
                   (orc == 0 && unchanged) ? "PASS" : "FAIL", (long long)orc);
            if (!(orc == 0 && unchanged)) ++fails;
            free(before_copy);
            free(oldc);
        }
    }

    fx->dispatcher(fx, effClose, 0, 0, NULL, 0.0f);
    dlclose(dl);
    printf("%s\n", fails == 0 ? "ALL CHECKS PASSED" : "FAILURES: see above");
    return fails == 0 ? 0 : 1;
}

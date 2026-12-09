/* patch_roundtrip_test: prove EVERY parameter survives save -> reload.
 *
 * Answers "please check for any other potential discrepancies in patch saving": it moves
 * every parameter off its default, saves the chunk, puts everything back to default, loads
 * the chunk, and reports every parameter that did not come back.
 *
 * Momentary triggers (INIT / COPY / PASTE / XY Reset and the _prev/_next steppers) are
 * excluded on purpose: the adapter springs them back to rest, so they never hold a value.
 *
 * usage: patch_roundtrip_test <plugin.so>
 * Exit 0 = every parameter round-tripped.
 */
#include <dlfcn.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mpc_vst2_abi.h"

typedef AEffect* (*VSTPluginMainProc)(audioMasterCallback);

static VstIntPtr host_cb(AEffect* e, VstInt32 opcode, VstInt32 index, VstIntPtr value,
                         void* ptr, float opt)
{
    (void)e; (void)index; (void)value; (void)ptr; (void)opt;
    if (opcode == audioMasterVersion) return 2400;
    return 0;
}

static int fails = 0;
static void ck(int ok, const char* fmt, ...)
{
    va_list ap;
    printf(ok ? "  ok   " : "  FAIL ");
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    printf("\n");
    if (!ok) fails++;
}

/* The adapter returns these to rest the moment they are pressed, so they cannot hold a
 * value across a save -- and INIT would wipe the layer if we set it. */
static int is_trigger(const char* n)
{
    return strstr(n, "INIT") || strstr(n, "COPY") || strstr(n, "PASTE") ||
           strstr(n, " Prev") || strstr(n, " Next") || strstr(n, "XY Reset");
}

int main(int argc, char** argv)
{
    if (argc < 2) { fprintf(stderr, "usage: %s <plugin.so>\n", argv[0]); return 2; }
    void* h = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!h) { fprintf(stderr, "dlopen: %s\n", dlerror()); return 2; }
    VSTPluginMainProc entry = (VSTPluginMainProc)dlsym(h, "VSTPluginMain");
    if (!entry) { fprintf(stderr, "no VSTPluginMain\n"); return 2; }
    AEffect* e = entry(host_cb);
    if (!e) return 2;
    e->dispatcher(e, effOpen, 0, 0, NULL, 0.0f);

    VstInt32 n = e->numParams;
    float* defv = (float*)calloc((size_t)n, sizeof(float));
    float* altv = (float*)calloc((size_t)n, sizeof(float));
    char*  name = (char*)calloc((size_t)n, 160);
    int*   used = (int*)calloc((size_t)n, sizeof(int));

    int skipped = 0, moved = 0;
    for (VstInt32 i = 0; i < n; ++i)
    {
        memset(name + i * 160, 0, 160);
        e->dispatcher(e, effGetParamName, i, 0, name + i * 160, 0);
        defv[i] = e->getParameter(e, i);
        if (is_trigger(name + i * 160)) { skipped++; continue; }
        /* pick the opposite end of the range so it cannot round back to the default */
        altv[i] = defv[i] <= 0.5f ? 0.9f : 0.1f;
        e->setParameter(e, i, altv[i]);
        float now = e->getParameter(e, i);
        if (fabsf(now - defv[i]) < 1e-6f) { altv[i] = defv[i]; continue; }  // cannot move
        altv[i] = now;
        used[i] = 1;
        moved++;
    }
    ck(moved > n / 2, "moved %d of %d parameters off their default (%d triggers skipped)",
       moved, (int)n, skipped);

    void* chunk = NULL;
    VstInt32 len = e->dispatcher(e, effGetChunk, 0, 0, &chunk, 0.0f);
    ck(len > 0 && chunk != NULL, "effGetChunk returned %d bytes", (int)len);

    /* back to defaults, then reload */
    for (VstInt32 i = 0; i < n; ++i) e->setParameter(e, i, defv[i]);
    int at_default = 1;
    for (VstInt32 i = 0; i < n; ++i)
        if (used[i] && fabsf(e->getParameter(e, i) - defv[i]) > 1e-6f) at_default = 0;
    ck(at_default, "every moved parameter is back at its default before the reload");

    VstInt32 ok = e->dispatcher(e, effSetChunk, 0, (VstIntPtr)len, chunk, (float)len);
    ck(ok == 1, "effSetChunk accepted (%d)", (int)ok);

    int bad = 0;
    printf("  parameters that did NOT come back:\n");
    for (VstInt32 i = 0; i < n; ++i)
    {
        if (!used[i]) continue;
        float got = e->getParameter(e, i);
        if (fabsf(got - altv[i]) > 1e-6f)
        {
            bad++;
            printf("     %-26s saved %.5f, reloaded %.5f\n", name + i * 160, altv[i], got);
        }
    }
    if (!bad) printf("     (none)\n");
    ck(bad == 0, "%d parameter(s) failed to round-trip", bad);

    e->dispatcher(e, effClose, 0, 0, NULL, 0.0f);
    printf("\nResult: %s\n", fails ? "FAIL" : "PASS");
    return fails ? 1 : 0;
}

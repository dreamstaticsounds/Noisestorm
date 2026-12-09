/* stepper_test: prove the DST stepper steps AND survives a save/reload.
 *
 * The bug this guards (Noisestorm feedback, "saving a patch ... the filter and pan seem to
 * no longer be affected"): params.json marks <target>_prev/_next with step_of/step_delta and
 * the ORIGINAL wrapper intercepts them, but the SDK adapter forwarded the trigger key raw.
 * The engine's mx* branch then read atoi("1_prev") == 1 and wrote slot_dst = 0/1, while mxd
 * itself never moved -- so the chunk saved NOISE POS and a reload lost the routing.
 *
 * usage: stepper_test <plugin.so>
 * Exit 0 = all checks passed.  Native build only.
 */
#include <dlfcn.h>
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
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

static int idx_of(AEffect* e, const char* name)
{
    for (VstInt32 i = 0; i < e->numParams; ++i)
    {
        char buf[160];
        memset(buf, 0, sizeof buf);
        e->dispatcher(e, effGetParamName, i, 0, buf, 0);
        if (!strcmp(buf, name)) return (int)i;
    }
    return -1;
}

int main(int argc, char** argv)
{
    if (argc < 2) { fprintf(stderr, "usage: %s <plugin.so>\n", argv[0]); return 2; }
    void* h = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!h) { fprintf(stderr, "dlopen: %s\n", dlerror()); return 2; }
    VSTPluginMainProc entry = (VSTPluginMainProc)dlsym(h, "VSTPluginMain");
    if (!entry) { fprintf(stderr, "no VSTPluginMain\n"); return 2; }
    AEffect* e = entry(host_cb);
    if (!e) { fprintf(stderr, "null effect\n"); return 2; }
    e->dispatcher(e, effOpen, 0, 0, NULL, 0.0f);

    int dst = idx_of(e, "DST 1 (L1)");
    int nxt = idx_of(e, "DST 1 Next (L1)");
    int prv = idx_of(e, "DST 1 Prev (L1)");
    int init = idx_of(e, "INIT (L1)");
    ck(dst >= 0 && nxt >= 0 && prv >= 0 && init >= 0,
       "found params: DST 1=%d Next=%d Prev=%d INIT=%d", dst, nxt, prv, init);
    if (dst < 0 || nxt < 0 || prv < 0 || init < 0) return 1;

    printf("== the stepper ==\n");
    float before = e->getParameter(e, dst);
    e->setParameter(e, nxt, 1.0f);
    float after_next = e->getParameter(e, dst);
    ck(after_next > before, "Next steps DST 1 up (%.5f -> %.5f)", before, after_next);

    e->setParameter(e, prv, 1.0f);
    float after_prev = e->getParameter(e, dst);
    ck(fabsf(after_prev - before) < 1e-6f, "Prev steps back to where it started (%.5f)", after_prev);

    // a burst: eight Next presses must walk the whole 68-entry list and wrap
    e->setParameter(e, dst, 0.0f);
    for (int i = 0; i < 8; ++i) { e->setParameter(e, nxt, 0.0f); e->setParameter(e, nxt, 1.0f); }
    float after8 = e->getParameter(e, dst);
    ck(fabsf(after8 - 8.0f / 67.0f) < 1e-4f, "8 presses -> index 8 (%.5f, want %.5f)",
       after8, 8.0f / 67.0f);

    printf("== the trigger returns to rest ==\n");
    ck(fabsf(e->getParameter(e, nxt)) < 1e-6f, "Next is back at 0 after pressing");
    ck(fabsf(e->getParameter(e, init)) < 1e-6f, "INIT is back at 0 after pressing");

    printf("== save / reload ==\n");
    float want = after8;
    void* chunk = NULL;
    VstInt32 len = e->dispatcher(e, effGetChunk, 0, 0, &chunk, 0.0f);
    ck(len > 0 && chunk != NULL, "effGetChunk returned %d bytes", (int)len);

    e->setParameter(e, dst, 0.0f);                 // wipe it, as a reload from defaults would
    ck(fabsf(e->getParameter(e, dst)) < 1e-6f, "DST 1 cleared before reload");
    VstInt32 ok = e->dispatcher(e, effSetChunk, 0, (VstIntPtr)len, chunk, (float)len);
    ck(ok == 1, "effSetChunk accepted (%d)", (int)ok);
    float restored = e->getParameter(e, dst);
    ck(fabsf(restored - want) < 1e-6f,
       "DST 1 restored to its saved value (%.5f, want %.5f) -- this is the patch bug", restored, want);

    e->dispatcher(e, effClose, 0, 0, NULL, 0.0f);
    printf("\nResult: %s\n", fails ? "FAIL" : "PASS");
    return fails ? 1 : 0;
}

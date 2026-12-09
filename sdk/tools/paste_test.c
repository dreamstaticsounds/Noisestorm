/* paste_test: prove COPY/PASTE moves the target layer's KNOBS, not only its sound.
 *
 * Bug (Noisestorm feedback, 2026-11): pasting a layer changed the sound and the readouts,
 * but the knobs stayed where they were.  The engine applies its clipboard inside
 * layer_paste() (engine.c), the readouts follow because formatValue() queries the engine
 * live, but the knobs are THIS plugin's parameters -- and nothing wrote them.  Same
 * engine-only gap INIT and X/Y RESET had; the adapter now reads every value back from the
 * engine after a paste and writes the ones that changed.
 *
 * usage: paste_test <plugin.so>
 * Exit 0 = every check passed.
 */
#include <dlfcn.h>
#include <math.h>
#include <stdarg.h>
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

static int find_param(AEffect* e, const char* name)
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

/* press a momentary trigger: it must return to rest by itself */
static void press(AEffect* e, int idx, const char* what)
{
    e->setParameter(e, idx, 1.0f);
    ck(e->getParameter(e, idx) < 1e-6f, "%s springs back to rest", what);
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

    const int fold1 = find_param(e, "FOLD L (L1)");
    const int att1  = find_param(e, "AMP ATTACK (L1)");
    const int cut1  = find_param(e, "CUTOFF (L1)");
    const int fold2 = find_param(e, "FOLD L (L2)");
    const int att2  = find_param(e, "AMP ATTACK (L2)");
    const int cut2  = find_param(e, "CUTOFF (L2)");
    const int fold3 = find_param(e, "FOLD L (L3)");
    const int copy1 = find_param(e, "COPY (L1)");
    const int copy2 = find_param(e, "COPY (L2)");
    const int paste2 = find_param(e, "PASTE (L2)");
    const int paste3 = find_param(e, "PASTE (L3)");
    ck(fold1 >= 0 && att1 >= 0 && cut1 >= 0 && fold2 >= 0 && att2 >= 0 && cut2 >= 0 &&
       fold3 >= 0 && copy1 >= 0 && copy2 >= 0 && paste2 >= 0 && paste3 >= 0,
       "found the params (fold1=%d att1=%d cut1=%d fold2=%d fold3=%d copy1=%d paste2=%d)",
       fold1, att1, cut1, fold2, fold3, copy1, paste2);
    if (fold1 < 0 || att1 < 0 || cut1 < 0 || fold2 < 0 || att2 < 0 || cut2 < 0 ||
        fold3 < 0 || copy1 < 0 || copy2 < 0 || paste2 < 0 || paste3 < 0) return 1;

    /* two distinct layer states: L1 non-default, L2 different and also non-default */
    e->setParameter(e, fold1, 0.77f);
    e->setParameter(e, att1, 0.33f);
    e->setParameter(e, cut1, 0.66f);
    e->setParameter(e, fold2, 0.11f);
    e->setParameter(e, att2, 0.22f);
    e->setParameter(e, cut2, 0.44f);

    printf("== paste before any copy is a no-op ==\n");
    press(e, paste2, "PASTE (L2) with an empty clipboard");
    ck(fabsf(e->getParameter(e, fold2) - 0.11f) < 1e-6f,
       "L2 unchanged with an empty clipboard (%.4f, want 0.11)", e->getParameter(e, fold2));

    printf("== copy L1, paste L2 ==\n");
    press(e, copy1, "COPY (L1)");
    press(e, paste2, "PASTE (L2)");
    ck(fabsf(e->getParameter(e, fold2) - 0.77f) < 1e-6f,
       "FOLD L (L2) knob followed the paste (%.4f, want 0.77)", e->getParameter(e, fold2));
    ck(fabsf(e->getParameter(e, att2) - 0.33f) < 1e-6f,
       "AMP ATTACK (L2) knob followed the paste (%.4f, want 0.33)", e->getParameter(e, att2));
    ck(fabsf(e->getParameter(e, cut2) - 0.66f) < 1e-6f,
       "CUTOFF (L2) knob followed the paste (%.4f, want 0.66)", e->getParameter(e, cut2));
    ck(fabsf(e->getParameter(e, fold1) - 0.77f) < 1e-6f &&
       fabsf(e->getParameter(e, cut1) - 0.66f) < 1e-6f,
       "L1 is untouched by pasting into L2 (%.4f/%.4f)",
       e->getParameter(e, fold1), e->getParameter(e, cut1));

    printf("== copy L2, paste L3 (the l3_ branches) ==\n");
    e->setParameter(e, fold3, 0.05f);
    press(e, copy2, "COPY (L2)");
    press(e, paste3, "PASTE (L3)");
    ck(fabsf(e->getParameter(e, fold3) - 0.77f) < 1e-6f,
       "FOLD L (L3) knob followed the paste (%.4f, want 0.77)", e->getParameter(e, fold3));

    e->dispatcher(e, effClose, 0, 0, NULL, 0.0f);
    printf("\nResult: %s\n", fails ? "FAIL" : "PASS");
    return fails ? 1 : 0;
}

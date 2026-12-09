/* noisetable_readout_test: does the NOISE FILE readout follow the Noisetable knob?
 *
 * Sets wt_sel (the NOISETABLE knob) and reads the readout back through effGetParamDisplay,
 * which is what the skin's readout widget shows.  Also checks wt_pos (NOISE POS) so we can
 * tell which of the two knobs the readout is expected to follow.
 *
 * usage: noisetable_readout_test <plugin.so>
 * Exit 0 = the readout tracked the Noisetable knob.
 */
#include <dlfcn.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "mpc_vst2_abi.h"

typedef AEffect* (*VSTPluginMainProc)(audioMasterCallback);

static int display_updates = 0;   /* audioMasterUpdateDisplay: the host re-reading text */

static VstIntPtr host_cb(AEffect* e, VstInt32 opcode, VstInt32 index, VstIntPtr value,
                         void* ptr, float opt)
{
    (void)e; (void)index; (void)value; (void)ptr; (void)opt;
    if (opcode == audioMasterVersion) return 2400;
    if (opcode == audioMasterUpdateDisplay) { display_updates++; return 0; }
    return 0;
}

static int fails = 0;
static void ck(int ok, const char* fmt, ...)
{
    va_list ap;
    printf(ok ? "  ok   " : "  FAIL ");
    va_start(ap, fmt); vprintf(fmt, ap); va_end(ap);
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

static void show(AEffect* e, int i, const char* what, char* out, int n)
{
    memset(out, 0, (size_t)n);
    e->dispatcher(e, effGetParamDisplay, i, 0, out, 0.0f);
    printf("       %-22s -> \"%s\"\n", what, out);
}

int main(int argc, char** argv)
{
    if (argc < 2) { fprintf(stderr, "usage: %s <plugin.so>\n", argv[0]); return 2; }
    void* h = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!h) { fprintf(stderr, "dlopen: %s\n", dlerror()); return 2; }
    VSTPluginMainProc entry = (VSTPluginMainProc)dlsym(h, "VSTPluginMain");
    if (!entry) return 2;
    AEffect* e = entry(host_cb);
    if (!e) return 2;
    e->dispatcher(e, effOpen, 0, 0, NULL, 0.0f);

    int sel  = idx_of(e, "NOISETABLE (L1)");
    int pos  = idx_of(e, "NOISE POS (L1)");
    int file = idx_of(e, "NOISE FILE (L1)");
    ck(sel >= 0 && pos >= 0 && file >= 0, "found NOISETABLE=%d NOISE POS=%d NOISE FILE=%d",
       sel, pos, file);
    if (sel < 0 || pos < 0 || file < 0) return 1;

    char d[256];
    printf("  initial state:\n");
    show(e, file, "NOISE FILE", d, 256);

    /* 1. turn the NOISETABLE knob */
    int updates_before = display_updates;
    printf("  after setting NOISETABLE (wt_sel) to index 1:\n");
    e->setParameter(e, sel, 1.0f / 67.0f);
    char s[64];
    memset(s, 0, sizeof s);
    e->dispatcher(e, effGetParamDisplay, sel, 0, s, 0.0f);
    printf("       NOISETABLE now reads      \"%s\"  (normalized %.4f)\n", s, e->getParameter(e, sel));
    show(e, file, "NOISE FILE", d, 256);
    int followed_sel = strncmp(d, "Default", 7) != 0;

    /* 2. turn the NOISE POS knob -- should NOT change the file name */
    printf("  after setting NOISE POS (wt_pos) to 50%%:\n");
    e->setParameter(e, pos, 0.5f);
    show(e, file, "NOISE FILE", d, 256);

    ck(display_updates > updates_before,
       "the host was asked to re-read display text (%d new update(s)) -- without this the "
       "readout never refreshes on device", display_updates - updates_before);
    ck(followed_sel, "the readout changed when NOISETABLE moved (it must show a file name, "
                     "not \"Default\", when a table is selected)");

    /* 3. once the worker finishes, status should carry the frame count the original showed */
    struct timespec ts = {0, 400000000L};
    nanosleep(&ts, NULL);
    printf("  after the table finishes loading:\n");
    show(e, file, "NOISE FILE", d, 256);
    ck(strstr(d, "frames") != NULL, "the readout reports the frame count (\"...N frames\")");
    ck(strstr(d, "loading") == NULL, "the readout is never left on a \"loading...\" transient");

    /* 4. a LONG file name plus the frame count must not be cut at 32 characters.
       The framework used to cap display text at 32 (kStr); the original wrapper allows 96
       via vst/vst.json PARAM_TEXT_MAX, which is why full names showed there. */
    int longest = -1, best = 0;
    for (int i = 1; i <= 30; ++i)
    {
        char nm[256];
        memset(nm, 0, sizeof nm);
        e->setParameter(e, sel, (float)i / 100.0f);
        e->dispatcher(e, effGetParamDisplay, sel, 0, nm, 0.0f);
        if (nm[0] && (int)strlen(nm) > longest) { longest = (int)strlen(nm); best = i; }
    }
    printf("  longest file name available: %d chars (index %d)\n", longest, best);
    if (best > 0)
    {
        e->setParameter(e, sel, (float)best / 100.0f);
        nanosleep(&ts, NULL);
        show(e, file, "NOISE FILE", d, 256);
        printf("       -> %d chars of text returned\n", (int)strlen(d));
        ck((int)strlen(d) > 32 || longest + 16 <= 32,
           "the readout is not capped at 32 characters (%d returned)", (int)strlen(d));
    }

    e->dispatcher(e, effClose, 0, 0, NULL, 0.0f);
    printf("\nResult: %s\n", fails ? "FAIL" : "PASS");
    return fails ? 1 : 0;
}

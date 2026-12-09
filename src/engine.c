/* Noisestorm 1.1 -- the engine.  A raw-file noise instrument: any raw file in the plugin's
 * noisetables folder plays as a scrolling noise wavetable.  Three layers, each on its own MIDI
 * channel, each with its own noiseshaper (FOLD L/R + SYM L/R), noisestretcher (STR L/R + SYM
 * L/R), portamento, three envelopes (amp, filter, spare), two state-variable/ladder filters
 * with an ENV-2 amount into both cutoffs, a three-band EQ, four LFOs with offsets, an 8-slot
 * mod matrix (source / destination / bipolar amount), and a per-layer FX chain ported from
 * MPC Synthdrums v1.1.0: distortion (tanh drive + tone), bitcrusher, ring mod, the pitch
 * shifter, freqshift, comb, the Doublelay stereo delay and the M/S widener.  The master page
 * is the Synthdrums mixer law (equal-power pan, 1.4x vol) and the Synthdrums master EQ
 * (high shelf / bell / low shelf), behind a soft clip.
 *
 * 1.1's own changes: the pitch shifter's two read heads are finally half a window apart with
 * an equal-power window (pitch_step); the mixer can run the new per-layer-limiter path instead
 * of 1.0.0's clip (mix_old, A/B'd by the Old Mix switch); X and Y are the master X/Y pad's
 * coordinates, and are mod-matrix sources in every layer.
 *
 * House rules (kept from Noisetables v1-v2): no allocation on the audio path, knob 0 is an
 * exact bypass, coefficients update per block only, deterministic LCG randomness (no rand()),
 * files load on a worker thread with 512 KB truncation.
 *
 * chain per layer:
 *   wavetable read -> FOLD -> STR (per side) -> FILTER 1 -> FILTER 2 -> [voice sum]
 *   [block] layer EQ -> DIST -> CUSH -> RING -> PITCH -> FREQSHIFT -> COMB -> DELAY -> WIDEN
 *   -> mixer voice/pan -> master bus -> MASTER EQ -> soft clip -> out.
 */
#include <dirent.h>
#include <math.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "engine.h"   /* from third_party/mpc-vst-plugins/wrapper (on the include path) */

#ifdef NS_PAD
#include "xyz_pad.h"  /* the X/Y pad (vst.json cflags -DNS_PAD; the VST3 port builds without it) */
#endif

/* Truncating long filenames/paths into the fixed readout buffers is intended. */
#pragma GCC diagnostic ignored "-Wformat-truncation"

#define PI 3.14159265358979323846
#define TWO_PI 6.28318530717958648f
#define SR 44100

#define NLAYERS 3
#define NVOICES 8          /* per layer: 24 voices total */
#define AMP_SLEW 0.00283f  /* per-sample glide toward the target velocity (~8 ms): a voice
                            * reused mid-sound at a new velocity must ramp, never step */
#define NLFO 4             /* per layer */
#define NSLOT 8            /* matrix routing slots per layer (was 15: the 1.0 user note --
                            * the 15-slot page was the slowest tab to load on the device) */
#define NSRC 9             /* LFO 1..4 + ENV 1..3 + the master X/Y pad (the last two APPENDED
                            * in 1.1: mxsN stores this index in the chunk, so 0..6 keep the
                            * meaning a 1.0.0 patch saved them with) */
#define NDST 68            /* tools/gen_params.py's DSTS, same order */
/* the block-level destinations inside DSTS (indices 26..67: EQ 7, LFO 12, FX 12,
 * DELAY 6, WIDTH, LEVEL, PAN, M VOL, M PAN): summed per voice in voice_mod(), AVERAGED
 * over the sounding voices into layer_t.blk, and applied to working copies one control
 * block later (the LFO rate feeds the very sources the matrix reads, so those trail one
 * block).  LEVEL/PAN ride the same path as everything else now -- they used to be summed
 * into their own out parameters, so a polyphonic patch scaled the mixer by its voice
 * count and a note starting or stopping jumped the level (the 1.0 note: "even when no
 * retrig switch is on, a mod destination will behave like it is").  A single voice sums
 * and averages alike, so tools/matrix_probe.c still measures the same thing. */
#define DST_BLK0 26
#define NBLK 42
#define DST_EQ DST_BLK0    /* EQ LO F .. EQ HI G      (7) */
#define DST_LFO (DST_EQ + 7)   /* L1 RATE .. L4 OFFSET   (12) */
#define DST_FX (DST_LFO + 12)  /* DIST DRIVE .. SHIFT LVL (12) */
#define DST_DLY (DST_FX + 12)  /* DLY DETUNE .. DLY WET  (6) */
#define DST_WDTH (DST_DLY + 6) /* WIDTH                  (1) */
#define DST_LVL (DST_WDTH + 1) /* 64: LEVEL (blk[38]) */
#define DST_PAN (DST_WDTH + 2) /* 65: PAN   (blk[39]) */
#define DST_MVOL (DST_WDTH + 3)    /* 66: M VOL (blk[40]) */
#define DST_MPAN (DST_MVOL + 1)    /* 67: M PAN (blk[41]) */
#define WT_FRAME 2048
#define WT_MAX_BYTES (512 * 1024)
#define INIT_FRAMES 16
#define PATH_N 512
#define NAME_N 160
#define MAX_FILES 100
#define TEXT_N 96          /* PARAM_TEXT_MAX */
#define COMB_BUF 1324      /* 30 ms at 44.1 kHz + 1 for the interpolated read */
#define NSTACK 32          /* notes held by a mono layer (the MONO switch) */
#define CLIP_N 4096        /* the COPY button's clipboard (one layer's parameters) */
#define PS_N 8192          /* the pitch shifter's delay line (a power of two) */
#define PS_WIN (PS_N / 2)  /* its grain window: the two read heads sit half a window apart */
#define LFO_DELAY_FADE 0.008f  /* seconds the LFO DELAY fades in over, at the end of its wait */

/* ------------------------------------------------------------------ types */

typedef enum { ST_OFF = 0, ST_ATT, ST_DEC, ST_SUS, ST_REL } stage_t;

typedef struct {
    int rate, depth, off, delay, shape, sync, retrig, div;
} lfo_t;

/* The stereo delay: Airwindows Doublelay, vendored+adapted (MIT license:
 * c.f. Synthdrums third_party/airwindows-doublelay).  One main line per channel (1 s at
 * 44.1 kHz), the "air" treble compensator, the golden-ratio direct+cross feedback and the
 * 8-head splicing doubler per channel: the DETUNE knob pulls the two heads' speeds apart. */
#define DL_LINE 44100
#define DL_WIDTH 2300
#define DL_ADJUST 1100

typedef struct {
    float p[2 * DL_WIDTH + 1];
    float cf;                        /* slewed crossfade weight (see dly_doubler) */
    double pos[8], lastpos[8];
    float tracking[8];
    int gcount, lastcount;
    int active, bestsplice;
    float bestyet;
} DlyChan;

typedef struct {
    float l[DL_LINE + 1], r[DL_LINE + 1];
    DlyChan lc, rc;
    float feedbackL, feedbackR;
    float airPrevL, airEvenL, airOddL, airPrevR, airEvenR, airOddR;
    int flip;
    int dcount;
} DlySt;

typedef struct { float buf[COMB_BUF]; int w; } CombSt;
typedef struct { float y; } PoleSt;
typedef struct {                     /* the SSB freqshift: two 4-pole allpass chains */
    float xa[4], ya[4];              /* chain A's states (one-pole allpass each) */
    float xb[4], yb[4];              /* chain B */
    double ph;                       /* the shift oscillator */
} ShiftSt;

typedef struct {                     /* RBJ direct form I biquad (normalized a0) */
    float b0, b1, b2, a1, a2;
    float x1, y1, bx1, by1;
} Biq;

/* The pitch shifter: one delay line with two read heads, half a grain window apart
 * (pitch_step() below).  Two of them per layer, one per side. */
typedef struct {
    float buf[PS_N];
    double lag;                       /* how far head 1 trails the writer, in samples; head 2 is
                                       * always lag + PS_WIN/2 (mod PS_WIN), derived so no reset
                                       * path can ever leave the two heads un-offset again */
    int w;                            /* the write index */
} PitchSt;

typedef struct {
    int note, amp;
    float ampf;              /* amp's slewed twin: glides to `amp` at AMP_SLEW per sample,
                              * so reusing a sounding voice at a different velocity changes
                              * the level over ~8 ms instead of stepping in one sample */
    int gate;                      /* 1 while the key is down; cleared the moment note-off
                                    * arrives, even though the voice keeps sounding.  This
                                    * is what detaches a voice from MIDI (GAIAXXL's `gate`),
                                    * and it is separate from "is it still making a sound". */
    stage_t stage;                   /* env 1 (amp) */
    double phase, inc;
    float e1, e2, e3;
    stage_t s2, s3;
    float g_f0, g_f1;                /* portamento: from/to frequencies in Hz */
    float g_t, g_len;
    int glide_on;
    unsigned long seq;
    float lfo_ph[NLFO];
    unsigned lfo_hold[NLFO];
    float lfo_dl[NLFO];             /* seconds left of this note's LFO DELAY */
    unsigned rnd;

    float sv1l[2], sv1r[2];          /* FILTER 1's TPT state (z1, z2), per side */
    float ld1l[4], ld1r[4];          /* FILTER 1 ladder's four poles, per side */
    float sv2l[2], sv2r[2];          /* FILTER 2 */
    float ld2l[4], ld2r[4];

    float fg1, fk1, fg2, fk2;        /* this block's filter coefficients */
    double srate_l, srate_r;         /* the noisestretcher's read rates */
    float fdr_l, fsyme_l, fdr_r, fsyme_r;   /* FOLD drive + symmetry, per side */
    float ssyme_l, ssyme_r;          /* the stretcher's symmetry biases */

    int filter1_on, filter2_on;
} voice_t;

typedef struct {
    int pos, sel;
    int fold_l, sym_l, fold_r, sym_r;
    int str_l, ssym_l, str_r, ssym_r;
    int port;
    int e[3][4];
    int flt_mode, cut, res, flt_mode2, cut2, res2, env2_amt;
    int eq[7];
    int chan;
    int mono;                   /* 1 = one voice, last-note priority (the MONO switch) */
    int stack[NSTACK];          /* the notes held while mono; stack[nstack - 1] sounds */
    int nstack;
    int slot_src[NSLOT], slot_dst[NSLOT], slot_amt[NSLOT];
    float blk[NBLK];                /* the matrix's block-level dst means (see DST_BLK0) */
    float lpenv, lg;                /* the layer peak-ride limiter: detector + gain (see the
                                     * mixer below); lg starts at 1 so a fresh layer is unity */
    float tail;                     /* peak of the FX chain's output last block: while it is
                                     * above FX_FLOOR the chain keeps running after the last
                                     * voice dies, so stored tails (the delay's ring above
                                     * all) decay instead of being cut off in one sample */
    lfo_t lfo[NLFO];
    /* the LAYER's own four LFO phases, advanced once per block in render_voices(): the
     * block-level destinations (and LEVEL/PAN) read these instead of the mean of the
     * voices' phases, so a retrig restarts ONE shared phase and retrig-off free-runs. */
    float lfo_ph[NLFO];
    unsigned lfo_hold[NLFO];
    float lfo_dl[NLFO];             /* seconds left of the layer's LFO DELAY */
    unsigned lfo_rnd;
    int dist_mix;                   /* the distortion's dry/wet (0..127, full by default) */
    float dist_zl[2], dist_zr[2];   /* the distortion's resonant stage, per side */
    PitchSt psl, psr;               /* the pitch shifter, per side */
    float ps_g;                     /* its dry/shifted fade, so crossing 0 st cannot click */
    int dist_drive, dist_tone, crush, crush_mix;
    int ring, ring_mix, fm, fm_mix, comb, comb_mix;
    int shift, shift_lvl;
    int d_detune, d_l, d_r, d_l_fb, d_r_fb, d_mix, d_sync_l, d_sync_r, width;

    voice_t v[NVOICES];

    uint8_t *tbl, *scratch;
    int bytes, frame_len, frames;
    char file[PATH_N];
    char want[PATH_N];
    char status[TEXT_N];
    int truncated, need_load;

    DlySt dly;
    CombSt cb_l, cb_r;
    ShiftSt sh_l, sh_r;
    PoleSt tone_l, tone_r;
    Biq eqs_l[3], eqs_r[3];
    float tone_a;
    float ring_ph, ring_g;       /* the ring mod's carrier phase + engage ramp */
    int last_note;               /* the voice-stealing glide's from-note (-1 = none) */
    int fx_parked;               /* 1 = the FX state is zeroed because the fader is closed */
} layer_t;

typedef struct { char name[NAME_N]; } entry_t;

typedef struct {
    pthread_mutex_t mu;
    pthread_cond_t cv;
    pthread_t worker;
    int worker_on, stop;

    layer_t L[NLAYERS];
    uint8_t *init;
    double bpm;
    int page;

    char data_dir[PATH_N];
    int nfiles;
    entry_t *files;
    unsigned rnd;
    unsigned long seq;             /* note order for voice stealing */

    Biq meq_l[3], meq_r[3];
    int meq_skip[3];
    float mix_vol[NLAYERS], mix_pan[NLAYERS];   /* the MASTER tab's mixer (0..100, +/-100) */
    float mvol, mpan;                           /* the master strip itself (0..100, +/-100) */
    float mpenv, mg;                            /* the master peak-ride limiter (see eng_render) */
    int meq_v[9];                                /* MASTER EQ knobs, Synthdrums' 0..127 / +/-63 */
    int mix_old;                                 /* 1 = the 1.0.0 mixer (the Old Mix switch) */
    float lim_sat;                               /* STORM: 0 = the 1.1.18+ peak-ride limiter,
                                                  * 127 = the pre-1.1.18 overdriven tanh */
    /* The X/Y pad's coordinates, -5..+5 (pad/grid.png's units).  The pad's thread writes them
     * directly -- as the Pseudo X/Y pad does -- so they are volatile and stay aligned 32-bit
     * words on every target; xy_changed says which one the PAD moved (the host's own writes go
     * through set_key and must not be re-reported, the host already knows about those). */
    volatile float xy_x, xy_y;
    volatile unsigned xy_changed;                /* bit 0: x, bit 1: y */
    volatile unsigned status_gen;                /* bumped when a noisetable finishes loading:
                                                  * L->status then changes, which is display
                                                  * text only -- the host must be told */
#ifdef NS_PAD
    overlay_t pad;                               /* the pad's DRM plane + touch reader */
#endif
    char clip[CLIP_N];                           /* the COPY button's clipboard */
} engine_t;

/* ------------------------------------------------------------------ helpers */

static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

/* Run the calling thread with denormals flushed to zero.  The engine's feedback paths
 * (filters, comb, delay, the resonant stages) decay exponentially; once a note stops they
 * cross into the denormal range and, with the default FPSCR, every add/multiply there is a
 * microcoded trap on ARM -- the "CPU never comes back down" plateau.  FTZ/DAZ on x86 and FZ
 * on ARM turn those into normal zero.  Per-thread state, so it must be set on the audio
 * thread: eng_render() calls this every block (a cheap register read/write), which also
 * covers a host that moves rendering to another thread. */
static inline void ns_flush_denormals(void)
{
#if defined(__arm__)
    uint32_t fpscr;
    __asm__ __volatile__("vmrs %0, fpscr" : "=r"(fpscr));
    fpscr |= (1u << 24);                     /* FZ: flush-to-zero */
    __asm__ __volatile__("vmsr fpscr, %0" : : "r"(fpscr));
#elif defined(__aarch64__)
    uint64_t fpcr;
    __asm__ __volatile__("mrs %0, fpcr" : "=r"(fpcr));
    fpcr |= (1ull << 24) | (1ull << 19);     /* FZ (FP) and FZ16 */
    __asm__ __volatile__("msr fpcr, %0" : : "r"(fpcr));
#elif defined(__x86_64__) || defined(__i386__)
    uint32_t mxcsr;
    __asm__ __volatile__("stmxcsr %0" : "=m"(mxcsr));
    mxcsr |= 0x8040u;                        /* FTZ (bit 15) | DAZ (bit 6) */
    __asm__ __volatile__("ldmxcsr %0" : : "m"(mxcsr));
#endif
}

/* ---- the 1.1 mixer (A/B'd by the Old Mix switch, key "mix_old") -------------------------
 * 1.0.0 summed the three layers straight into the master's x/(1+|x|) soft clip.  That curve
 * reduces every level -- -3 dB already at an input of 1.0, -9 dB at 3.0 -- and how much it
 * reduces depends on the INSTANTANEOUS SUM, so one layer's peak pulled down the others.  That
 * is the "the three layers compete" note: a sine turned up on layer 3 ducking the noise on 1
 * and 2, and the mud of three layers intermodulating inside the same nonlinearity.
 *
 * The new path contains each layer BEFORE the bus and gives the bus static headroom instead:
 *
 *   1. a peak-ride limiter per layer (knee MIX_KNEE, ceiling 1.0): below the knee the gain
 *      is exactly 1, so levels that never reach it are bit-identical to a linear mixer;
 *      above it the gain rides (LIM_* ballistics) instead of driving a tanh through the
 *      knee -- same bounding, no added harmonics, so a dense sum cannot "sound like
 *      clipping" the way the old knee-0.55 tanh did.  mix_limit() stays after it as the
 *      safety net for the gain's own overshoot.
 *   2. one constant, MIX_HEAD, on the summed bus -- a constant never depends on what the other
 *      layers are doing, so nothing ducks.  ~3 dB of headroom for three layers adding.
 *   3. the master rides the same way at MIX_CEIL (linear to 0.95) with mix_limit() after it
 *      as the final asymptote to 1.0 -- a safety net, not a compressor.
 *
 * mix_old == 1 keeps 1.0.0's path exactly, so an A/B is a like-for-like comparison. */
#define MIX_KNEE 0.90f     /* per-layer limiter: transparent below this, bounded by 1.0 above.
                            * Raised from 0.55 in 1.1.18 -- at 0.55 a SINGLE note already
                            * crossed the knee (peak ratio 0.696 vs a linear render, 0.393
                            * at two notes: the "sounds like clipping, worse with more notes"
                            * crackle).  The ceiling is unchanged (still 1.0), so bus safety
                            * and worst-case levels are identical; only the engagement point
                            * moved, which keeps typical playing linear. */
#define MIX_HEAD 0.70f     /* static headroom the three layers are summed with (about -3 dB) */
#define MIX_CEIL 0.95f     /* master ceiling: linear below this, asymptotic to 1.0 above.
                            * Raised from 0.80 in 1.1.18 to match the peak-ride below. */
/* Peak-ride ballistics (both limiters): the detector holds the peak (instant attack,
 * ~150 ms release) and the GAIN glides toward knee/peak -- ~2 ms down so a transient is
 * caught, ~80 ms back up so the recovery cannot pump.  Riding the gain instead of driving
 * a tanh through the knee is what removes the crackle: a memoryless tanh adds harmonics to
 * a dense sum, a smoothly-riding gain adds none, and below the knee the gain is exactly 1
 * so quiet passages stay bit-identical. */
#define FX_FLOOR 1.0e-4f   /* the FX chain's stored energy (EQ states, and above all the
                            * delay's feedback ring) counts as gone below this, pre-mixer:
                            * stopping there cuts at most ~4e-5 post-gain -- inaudible */
/* STORM (key lim_sat) morphs the limiter character back to the pre-1.1.18 one: at 127
 * the ride is fully bypassed and both knees sit at their old values, reproducing the
 * overdriven tanh exactly; at 0 the arithmetic reduces to the current code (bit-identical,
 * so every shipped preset renders unchanged). */
#define MIX_KNEE_OLD 0.55f
#define MIX_CEIL_OLD 0.80f
#define LIM_ENV_REL 1.5e-4f
#define LIM_G_ATK   0.011f
#define LIM_G_REL   2.8e-4f

static float mix_limit(float x, float knee)
{
    float a = fabsf(x);
    if (a <= knee) return x;
    /* continuous AND slope-1 at the knee, and asymptotic to +-1 however far past it x goes */
    return (x < 0.0f ? -1.0f : 1.0f) *
           (knee + (1.0f - knee) * tanhf((a - knee) / (1.0f - knee)));
}

static inline unsigned nextrand(unsigned *s)
{
    *s = *s * 1664525u + 1013904223u;
    return *s;
}

/* fit a string into a small readout: tail-keep the end of a long path (docs/PORTING.md) */
static void fit_text(const char *s, char *out, int n)
{
    if (!s) s = "";
    if (n <= 1) { if (n == 1) out[0] = 0; return; }
    if ((int)strlen(s) < n) { snprintf(out, (size_t)n, "%s", s); return; }
    int keep = n - 4;
    if (keep < 1) keep = 1;
    snprintf(out, (size_t)n, "...%s", s + strlen(s) - keep);
}

/* head-keep: a filename under a knob reads better from its start */
static void fit_head(const char *s, char *out, int n)
{
    if (!s) s = "";
    if (n <= 1) { if (n == 1) out[0] = 0; return; }
    if ((int)strlen(s) < n) { snprintf(out, (size_t)n, "%s", s); return; }
    int keep = n - 4;
    if (keep < 1) keep = 1;
    snprintf(out, (size_t)n, "%.*s...", keep, s);
}

static const char *base_name(const char *p)
{
    const char *s = strrchr(p, '/');
    return s && s[1] ? s + 1 : p;
}

static inline float byte2f(uint8_t b) { return ((float)b - 127.5f) * (1.0f / 127.5f); }

/* The LFO sync's divisions, in params.json order (17 of them; the delay's synced sides
 * reuse this same grid: a delay knob quantizes knob*16/127 onto these 17 steps -- the
 * KNOB grid keeps this physical order, short divisions at the bottom of the travel). */
static const double DIV_BEATS[17] =
    { 4, 2, 1, 0.5, 0.25, 0.125, 2.0 / 3.0, 1.0 / 3.0, 1.0 / 6.0, 3, 1.5, 0.75, 0.375,
      8, 16, 32, 64 };

/* The LFO div OPTION list (gen_params.py's DIVS) leads with the bar divisions per the
 * 1.0 user note (16 bars .. 2 bars, then 1/1 down); this maps an option index onto
 * DIV_BEATS's physical slots so the delay's knob grid is untouched. */
static const int DIV_OPT[17] =
    { 16, 15, 14, 13, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12 };

static const char *const DIVS_TXT[17] =
    { "1/1", "1/2", "1/4", "1/8", "1/16", "1/32",
      "1/4T", "1/8T", "1/16T", "1/2.", "1/4.", "1/8.", "1/16.",
      "2 Bars", "4 Bars", "8 Bars", "16 Bars" };

/* ------------------------------------------------- mapping laws (readouts too) */

static double att_s(double v) { return 0.0005 * pow(16000.0, v / 100.0); }  /* 0.5 ms .. 8 s */
static double dec_s(double v) { return 0.001 * pow(8000.0, v / 100.0); }    /* 1 ms .. 8 s */
static double rel_s(double v) { return 0.002 * pow(8000.0, v / 100.0); }    /* 2 ms .. 16 s */
static double str_rate(double v) { return pow(4.0, (v - 50.0) / 50.0); }    /* 0.25x .. 4x */
static double cut_hz(double v) { return 20.0 * pow(1000.0, v / 100.0); }    /* 20 Hz .. 20 kHz */
static double glide_s(double v) { return 0.002 * pow(15000.0, v / 100.0); } /* 2 ms .. 30 s */
static double delay_s(double v) { return v <= 0 ? 0.0 : 0.002 * pow(1000.0, v / 100.0); }
                                       /* 0 (off) .. 2 ms .. 2 s, log */
static double eq_freq127(int v) { return 40.0 * pow(300.0, v / 127.0); }    /* 40 Hz .. 12 kHz */
static float eq_q127(int v) { return (float)(0.5 * pow(12.0, v / 127.0)); }
static double comb_ms127(int v) { return 0.5 * pow(60.0, v / 127.0); }      /* 0.5 .. 30 ms */
static double ring_hz127(int v) { return pow(8000.0, v / 127.0); }          /* 1 Hz .. 8 kHz */
static double shift_hz(int v)
{
    if (v == 0) return 0.0;
    return (v < 0 ? -1.0 : 1.0) * pow(1200.0, fabs((double)v) / 100.0);
}

/* ---- tabulated mapping laws ------------------------------------------------------------
 * voice_mod() and lfo_block() evaluate the same pow()/exp() laws for every voice, every
 * layer, every block -- ~420 libm calls per 128-frame block at idle, before a note is
 * played.  The knob domains are tiny integers (0..100, 0..127), so each law is tabulated
 * once in eng_create(); the per-voice values are looked up (and linearly interpolated for
 * the fractional offsets the mod matrix can add).  The original functions stay for the
 * readouts, which must keep their exact text. */
#define LUT_N 101
static float lut_att_rate[LUT_N];    /* 1 / (att_s(v) * SR) */
static float lut_dec_rate[LUT_N];    /* 1 / (dec_s(v) * SR) */
static float lut_rel_coef[LUT_N];    /* exp(-6.9 / (rel_s(v) * SR)) */
static float lut_str_rate[LUT_N];    /* str_rate(v) */
static float lut_cut_hz[LUT_N];      /* cut_hz(v), Hz */
static float lut_fk_res[LUT_N];      /* 1.4 * 0.036^(v/100), the SVF's k */
static float lut_lfo_hz[LUT_N];      /* the free LFO rate, Hz */
static float lut_eq_freq[128];       /* eq_freq127(v), Hz */
static float lut_eq_q[128];          /* eq_q127(v) */
static float lut_comb_ms[128];       /* comb_ms127(v), ms */
static float lut_ring_hz[128];       /* ring_hz127(v), Hz */
static float lut_tone_a[128];        /* the dist tone's one-pole coefficient */
static float lut_dly_ms[128];        /* the delay's free time, ms */
static float lut_ps_ratio[49];       /* the pitch ratio for -24..+24 st */
static float lut_shift_mag[101];     /* |shift_hz| for 0..100 */

/* Linear interpolation over a table t[0..n] on the domain 0..n. */
static inline float lut_lerp(const float *t, int n, float x)
{
    int i;
    float f;
    if (x <= 0.0f) return t[0];
    if (x >= (float)n) return t[n];
    i = (int)x;
    f = x - (float)i;
    return t[i] + (t[i + 1] - t[i]) * f;
}

static void lut_init(void)
{
    int i;
    for (i = 0; i <= 100; i++) {
        const double v = (double)i;
        lut_att_rate[i] = (float)(1.0 / (att_s(v) * SR));
        lut_dec_rate[i] = (float)(1.0 / (dec_s(v) * SR));
        lut_rel_coef[i] = (float)exp(-6.9 / (rel_s(v) * SR));
        lut_str_rate[i] = (float)str_rate(v);
        lut_cut_hz[i]   = (float)cut_hz(v);
        lut_fk_res[i]   = (float)(1.4 * pow(0.036, v / 100.0));
        lut_lfo_hz[i]   = (float)(0.02 * pow(1000.0, v / 100.0));
        lut_shift_mag[i] = i == 0 ? 0.0f : (float)pow(1200.0, v / 100.0);
    }
    for (i = 0; i < 128; i++) {
        lut_eq_freq[i] = (float)eq_freq127(i);
        lut_eq_q[i]    = eq_q127(i);
        lut_comb_ms[i] = (float)comb_ms127(i);
        lut_ring_hz[i] = (float)ring_hz127(i);
        lut_dly_ms[i]  = (float)pow(1000.0, i / 127.0);
        /* the dist tone: 127 is the bypass, the rest is 200*80^(v/127) Hz through a
         * one-pole at SR (exactly what render_layer computed inline before) */
        lut_tone_a[i]  = i >= 127 ? 1.0f
                        : 1.0f - expf(-TWO_PI * (200.0f * powf(80.0f, i * (1.0f / 127.0f)))
                                      / (float)SR);
    }
    for (i = 0; i < 49; i++)
        lut_ps_ratio[i] = (float)pow(2.0, (i - 24) / 12.0);
}

static void time_text(double t, char *buf, int n)
{
    if (t < 1.0) snprintf(buf, (size_t)n, "%.0f ms", t * 1000.0);
    else snprintf(buf, (size_t)n, "%.2f s", t);
}

static void freq_text(double hz, char *buf, int n)
{
    if (hz >= 1000.0) snprintf(buf, (size_t)n, "%.2f kHz", hz / 1000.0);
    else if (hz >= 1.0) snprintf(buf, (size_t)n, "%.0f Hz", hz);
    /* one decimal below 1 Hz: the slow end of the LFO RATE knob spans 0.02..0.99 Hz, and
     * rounding that to whole Hz collapsed the whole lower two thirds of the travel to "0"
     * (the 1.0 round-2 note: it should read 0.1 through 0.9). 0.0 is the stopped end. */
    else snprintf(buf, (size_t)n, "%.1f Hz", hz);
}

/* one LFO's Hz: free = the RATE knob (0.02 .. 20 Hz, log), sync = BPM / division */
static double lfo_hz(const engine_t *e, const lfo_t *f)
{
    if (f->sync) {
        double beats = DIV_BEATS[DIV_OPT[clampi(f->div, 0, 16)]];
        double bpm = e->bpm > 0.0 ? e->bpm : 120.0;
        return bpm / (60.0 * beats);
    }
    return lut_lfo_hz[clampi(f->rate, 0, 100)];
}

/* a MIDI channel filter: the 'ch' param is the option INDEX (Ch 1 = 0 .. Ch 16 = 15,
 * Omni = 16 last) */
static int chan_match(int chan, int ch) { return chan == 16 || chan == ch; }

/* ------------------------------------------------- Synthdrums DSP modules */

/* The tanh waveshaper (fx_dist): drive 0 == exactly unity (true bypass).  The pre-gain runs
 * to 25x (it was 9x: the 1.0 round-2 note asked for more saturation), and the makeup
 * exponent comes down to 0.25 (it was 0.35, tuned against Synthdrums' 9x ceiling) so the
 * extra headroom does not drag the output level down with it -- over the whole drive range
 * the level stays inside about 3 dB while the waveform goes from barely touched to hard
 * clipped, which is the point of the knob.  pre/makeup are per block, so the caller hoists
 * them out of the sample loop (the powf was once per sample). */
static inline float fx_dist(float x, float pre, float makeup)
{
    return tanhf(pre * x) * makeup;
}

/* The dist tone one-pole (fx_tone verbatim). */
static inline float fx_tone(float x, float *y, float a)
{
    *y += a * (x - *y);
    return *y;
}

/* The peaking bell (eq_set verbatim): gain 0 dB is exactly unity. */
static void biq_peak(Biq *e, float hz, float gain_db, float q)
{
    float A, w0, c, s, alpha, a0;
    if (hz < 40.0f) hz = 40.0f;
    else if (hz > 12000.0f) hz = 12000.0f;
    if (q < 0.1f) q = 0.1f;
    A = powf(10.0f, gain_db / 40.0f);
    w0 = TWO_PI * hz / (float)SR;
    c = cosf(w0);
    s = sinf(w0);
    alpha = s / (2.0f * q);
    a0 = 1.0f + alpha / A;
    e->b0 = (1.0f + alpha * A) / a0;
    e->b1 = (-2.0f * c) / a0;
    e->b2 = (1.0f - alpha * A) / a0;
    e->a1 = (-2.0f * c) / a0;
    e->a2 = (1.0f - alpha / A) / a0;
}

/* The shelves (eq_set_shelf verbatim), high or low. */
static void biq_shelf(Biq *e, float hz, float gain_db, float q, int high)
{
    float A, w0, c, s, alpha, sq, b0, b1, b2, a0, a1, a2;
    if (hz < 40.0f) hz = 40.0f;
    else if (hz > 12000.0f) hz = 12000.0f;
    if (q < 0.1f) q = 0.1f;
    A = powf(10.0f, gain_db / 40.0f);
    w0 = TWO_PI * hz / (float)SR;
    c = cosf(w0);
    s = sinf(w0);
    alpha = s / (2.0f * q);
    sq = sqrtf(A);
    if (high) {
        b0 = A * ((A + 1.0f) + (A - 1.0f) * c + 2.0f * sq * alpha);
        b1 = -2.0f * A * ((A - 1.0f) + (A + 1.0f) * c);
        b2 = A * ((A + 1.0f) + (A - 1.0f) * c - 2.0f * sq * alpha);
        a0 = (A + 1.0f) - (A - 1.0f) * c + 2.0f * sq * alpha;
        a1 = 2.0f * ((A - 1.0f) - (A + 1.0f) * c);
        a2 = (A + 1.0f) - (A - 1.0f) * c - 2.0f * sq * alpha;
    } else {
        b0 = A * ((A + 1.0f) - (A - 1.0f) * c + 2.0f * sq * alpha);
        b1 = 2.0f * A * ((A - 1.0f) - (A + 1.0f) * c);
        b2 = A * ((A + 1.0f) - (A - 1.0f) * c - 2.0f * sq * alpha);
        a0 = (A + 1.0f) + (A - 1.0f) * c + 2.0f * sq * alpha;
        a1 = -2.0f * ((A - 1.0f) + (A + 1.0f) * c);
        a2 = (A + 1.0f) + (A - 1.0f) * c - 2.0f * sq * alpha;
    }
    e->b0 = b0 / a0; e->b1 = b1 / a0; e->b2 = b2 / a0;
    e->a1 = a1 / a0; e->a2 = a2 / a0;
}

static inline float biq_step(Biq *e, float x)
{
    const float y = e->b0 * x + e->b1 * e->x1 + e->b2 * e->bx1
                    - e->a1 * e->y1 - e->a2 * e->by1;
    e->bx1 = e->x1; e->x1 = x;
    e->by1 = e->y1; e->y1 = y;
    return y;
}

/* A 0 dB-gain EQ band never fits the loop: the caller skips it entirely (exact bypass) and
 * this parks the band's delay line so a re-engage never spits stale history as a click. */
static void biq_reset(Biq *e)
{
    e->x1 = e->y1 = e->bx1 = e->by1 = 0.0f;
}

/* Ring mod (fx_ring verbatim): the carrier advances at hz; the engage ramps over 1 ms and
 * g == 0 parks the ramp (the next engage ramps from silence; a hard step would click). */
static inline float fx_ring(float *ph, float *g, float x, float hz, float gate)
{
    const float step = 1.0f / (float)(SR) * 1000.0f;   /* per sample: 1 ms / (s) */
    if (gate == 0.0f) { *g = 0.0f; return x; }
    if (*g < gate) { *g += step; if (*g > gate) *g = gate; }
    else if (*g > gate) { *g -= step; if (*g < gate) *g = gate; }
    *ph += (float)(hz / SR);
    *ph -= (float)(int)*ph;
    return x * ((1.0f - *g) + *g * sinf(TWO_PI * *ph));
}

/* Operator FM (fx_fm verbatim): a 150 Hz operator modulated by the signal. */
static inline float fx_fm(float *ph, float x, float idx, float g)
{
    if (g == 0.0f) { *ph = 0.0f; return x; }
    {
        const float y = sinf(TWO_PI * *ph + idx * x);
        *ph += 150.0f / (float)SR;
        *ph -= (float)(int)*ph;
        return x + g * y;
    }
}

/* Comb (fx_comb verbatim): the write is x + fb*read; the output is the interpolated read
 * head.  mix01 == 0 is exact bypass (the buffer sits untouched); 1 is the pure wet. */
static inline float fx_comb(CombSt *cb, float x, float ms, float fb, float mix01)
{
    float rp, s;
    int i0, i1, w;
    if (mix01 == 0.0f) return x;
    rp = (float)cb->w - ms * (float)(SR) * 0.001f;
    if (rp < 0.0f) rp += (float)COMB_BUF;      /* ms <= 30 -> one wrap is enough */
    i0 = (int)rp;
    i1 = i0 + 1;
    if (i1 >= COMB_BUF) i1 = 0;
    s = cb->buf[i0] + (cb->buf[i1] - cb->buf[i0]) * (rp - (float)i0);
    cb->buf[cb->w] = x + fb * s;
    w = cb->w + 1;
    if (w >= COMB_BUF) w = 0;
    cb->w = w;
    if (mix01 >= 1.0f) return s;
    return x + (s - x) * mix01;
}

/* Stereo widener (fx_width verbatim): M/S with the side scaled 1x..2x, mid untouched. */
static inline void fx_width(float *l, float *r, float w01)
{
    float m, s;
    if (w01 <= 0.0f) return;
    m = (*l + *r) * 0.5f;
    s = (*l - *r) * 0.5f * (1.0f + w01);
    *l = m + s;
    *r = m - s;
}

/* ---- the Doublelay stereo delay (ported verbatim to this contract) -------- */

static float dly_air(float *prev, float *even, float *odd, int flip, float in)
{
    float f = *prev - in;
    if (flip) { *even += f; *odd -= f; f = *even; }
    else { *odd += f; *even -= f; f = *odd; }
    *odd = (*odd - ((*odd - *even) / 256.0f)) / 1.0001f;
    *even = (*even - ((*even - *odd) / 256.0f)) / 1.0001f;
    *prev = in;
    return in + f;
}

static float dly_doubler(DlyChan *c, float speed, float in)
{
    float temp[8];
    int count, base;

    c->gcount++;
    for (count = 0; count < 8; count++) c->pos[count] += speed;

    {
        int gplus = c->gcount + DL_ADJUST, lastplus = c->lastcount + DL_ADJUST;
        if (gplus > DL_WIDTH) gplus -= DL_WIDTH;
        if (lastplus > DL_WIDTH) lastplus -= DL_WIDTH;
        if (c->tracking[c->active] == 0.0f) {
            double posplus = c->pos[c->active] + DL_ADJUST;
            double lastposplus = c->lastpos[c->active] + DL_ADJUST;
            if (posplus > DL_WIDTH) posplus -= DL_WIDTH;
            if (lastposplus > DL_WIDTH) lastposplus -= DL_WIDTH;
            int armed = 0;
            if ((double)gplus > c->pos[c->active] && (double)lastplus < c->lastpos[c->active])
                armed = 1;
            if (posplus > (double)c->gcount && lastposplus < c->lastpos[c->active])
                armed = 1;
            if (armed) {
                c->cf = 1.0f;
                for (count = 0; count < 8; count++)
                    if (count != c->active) { c->bestsplice = count; break; }   /* re-entering the fade from the pure-tap branch: weight 1 */
                /* Re-arm with EVERY tap's tracking reset, so the crossfade re-enters at
                 * crossfade = sin(1*1.57) ~= 1 -- output = the active tap, exactly what the
                 * non-fade branch was already outputting (continuous).  Resuming with the
                 * old bestsplice weight instead jumped the output by (1-cf)*(tap
                 * difference): a full-scale tick, whenever a re-arm could happen -- which
                 * needs speed != 1, i.e. DUNE turned up (the detune crackle: random ticks
                 * plus runs, starting after a couple of chords as the feedback state
                 * decorrelates the taps). */
                for (count = 0; count < 8; count++) c->tracking[count] = 1.0f;
            }
        }
    }

    for (count = 0; count < 8; count++) {
        if (c->pos[count] > DL_WIDTH) c->pos[count] -= DL_WIDTH;
        c->lastpos[count] = c->pos[count];
    }
    if (c->gcount < 0 || c->gcount > DL_WIDTH) c->gcount -= DL_WIDTH;
    c->lastcount = c->gcount;

    c->p[c->gcount + DL_WIDTH] = c->p[c->gcount] = in;
    /* Slot 0 of the doubled buffer is otherwise written by nobody: gcount runs 1..DL_WIDTH
     * (it is post-incremented and wrapped with `> DL_WIDTH`, so it never equals 0), yet the
     * read stencil below uses base = (int)pos[c], which ranges 0..DL_WIDTH.  At the wrap the
     * tap jumps 2299 -> 0 and reads a permanently dead zero instead of the value that
     * belongs at that window position -- a discontinuity in temp[], heard as a click.  Slot 0
     * is the duplicate of window position DL_WIDTH (the position the tap is leaving), so
     * mirror it there and the stencil becomes a clean one-position shift across the wrap. */
    if (c->gcount == DL_WIDTH) c->p[0] = c->p[DL_WIDTH];

    for (count = 0; count < 8; count++) {
        double frac;
        base = (int)(c->pos[count]);
        frac = c->pos[count] - (double)base;
        temp[count] = (c->p[base] * (float)(1.0 - frac)
                     + c->p[base + 1]
                     + c->p[base + 2] * (float)frac
                     - ((c->p[base] - c->p[base + 1]) - (c->p[base + 1] - c->p[base + 2])) / 50.0f)
                    * 0.5f;
    }

    if (c->tracking[c->active] > 0.0f) {
        float out, depth, target;
        /* Slew the weight toward its target instead of taking it instantly: a bestsplice
         * swap between taps whose tracking values had drifted apart (signal-dependent
         * depth) used to STEP crossfade -- and with it the output by the tap difference
         * (0.3-1.7 full-scale hot: the detune crackle's ticks).  ~10 ms full sweep keeps
         * every weight change inaudible; target freezes with the original depth logic, so
         * the quiet/sparsely-fading behaviour that keeps the doubler clean is unchanged. */
        target = (float)sin(c->tracking[c->bestsplice] * 1.57);
        if (target < 0.0f) target = 0.0f;      /* a negative tracking (fade done) means
                                                * pure bestsplice, never a negative weight */
        if (target > 1.0f) target = 1.0f;
        {
            float d = target - c->cf;
            const float CF_STEP = 0.0023f;
            if (d > CF_STEP) d = CF_STEP;
            if (d < -CF_STEP) d = -CF_STEP;
            c->cf += d;
        }
        out = temp[c->active] * c->cf + temp[c->bestsplice] * (1.0f - c->cf);
        for (count = 0; count < 8; count++) {
            depth = 0.5f - fabsf(temp[c->active] - temp[count]);
            if (depth > 0.0f && count != c->active)
                c->tracking[count] -= depth / (float)DL_ADJUST;
        }
        /* bestsplice is STICKY for the whole fade (chosen once at re-arm): swapping it
         * mid-fade stepped the (1-cf) weight by the tap difference -- the remaining
         * detune tick.  Only the slewed cf moves during a fade. */
        /* Wait for the slewed weight to reach exactly 0 before switching: the snap to 1
         * then moves the output from temp[bestsplice] (weight 0) to the new active tap,
         * which IS that same tap -- a provably zero jump.  Switching earlier snapped a
         * half-slewed weight and stepped the output (the residual detune tick). */
        if (c->tracking[c->bestsplice] < 0.0f && c->cf <= 0.0f) {
            for (count = 0; count < 8; count++) c->tracking[count] = 1.0f;
            c->active = c->bestsplice;
            c->tracking[c->active] = 0.0f;
            /* the fade just completed onto bestsplice (weight ~0 -> output = that tap),
             * which IS the new active: snapping to 1 keeps the output identical while
             * the non-fade branch takes over */
            c->cf = 1.0f;
        }
        return out;
    }
    return temp[c->active];
}

static void dly_step(DlySt *d, float inl, float inr, float tl_ms, float tr_ms, float detune01,
                     float fbl, float fbr, float wet, float *ol, float *orr)
{
    const float dryl = inl, dryr = inr;
    float trim, speedl, speedr, xl, xr;
    int delayl, delayr, count, read;

    if (wet == 0.0f) { *ol = inl; *orr = inr; return; }

    trim = detune01 * 2.0f - 1.0f;
    trim *= fabsf(trim);
    trim *= 1.0f / 40.0f;
    speedl = trim + 1.0f;
    speedr = 1.0f - trim;
    if (speedl < 0.0f) speedl = 0.0f;
    if (speedr < 0.0f) speedr = 0.0f;

    delayl = (int)(tl_ms * (float)(SR)*0.001f);
    delayr = (int)(tr_ms * (float)(SR)*0.001f);
    if (delayl < 0) delayl = 0;
    if (delayr < 0) delayr = 0;
    if (delayl > DL_LINE - 1) delayl = DL_LINE - 1;
    if (delayr > DL_LINE - 1) delayr = DL_LINE - 1;

    xl = dly_air(&d->airPrevL, &d->airEvenL, &d->airOddL, d->flip, inl);
    xr = dly_air(&d->airPrevR, &d->airEvenR, &d->airOddR, d->flip, inr);
    d->flip = !d->flip;

    xl += d->feedbackL * (fbl * 0.618034f) + d->feedbackR * (fbl * (1.0f - 0.618034f));
    xr += d->feedbackR * (fbr * 0.618034f) + d->feedbackL * (fbr * (1.0f - 0.618034f));

    if (d->dcount < 1 || d->dcount > DL_LINE) d->dcount = DL_LINE;
    d->l[d->dcount] = xl;
    d->r[d->dcount] = xr;
    count = d->dcount + delayl; read = count > DL_LINE ? count - DL_LINE : count;
    xl = d->l[read];
    count = d->dcount + delayr; read = count > DL_LINE ? count - DL_LINE : count;
    xr = d->r[read];
    d->dcount--;

    d->feedbackL = dly_doubler(&d->lc, speedl, xl);
    d->feedbackR = dly_doubler(&d->rc, speedr, xr);

    *ol = d->feedbackL * wet + dryl * (1.0f - wet);
    *orr = d->feedbackR * wet + dryr * (1.0f - wet);
}

static void dly_reset(DlySt *d)
{
    static const double pos0[8] = { 0, 766, 1532, 460, 920, 1380, 1840, 1150 };
    int i;
    memset(d, 0, sizeof *d);
    for (i = 0; i < 8; i++) {
        d->lc.pos[i] = d->lc.lastpos[i] = pos0[i];
        d->rc.pos[i] = d->rc.lastpos[i] = pos0[i];
    }
    d->lc.bestsplice = d->rc.bestsplice = 4;
    d->lc.bestyet = d->rc.bestyet = 1.0f;
    d->dcount = DL_LINE;
}

/* ---- the freqshift: 4-pole x2 quadrature allpass approximation ---- */

/* The freqshift's quadrature allpass coefficients (the music-dsp 4-pole x2 pairs). */
static const float HS_A[4] = { 0.479400665f, 0.876171630f, 0.976597590f, 0.997499255f };
static const float HS_B[4] = { 0.123176620f, 0.603879270f, 0.931042015f, 0.987726300f };

/* One stage of a 1st-order allpass: y = c*(x - y_prev) + x_prev. */
static inline float ap_stage(float c, float *yp, float *xp, float x)
{
    const float y = c * (x - *yp) + *xp;
    *xp = x;
    *yp = y;
    return y;
}

/* The quadrature pair: chain A and chain B give the real and imaginary halves of the
 * analytic signal's approximation (constants: the music-dsp 4-pole x2 alpha/beta), then
 * out = A*cos(ph) - B*sin(ph) shifts x by ph's rate.  No state is touched at 0 Hz. */
static float freqshift_step(ShiftSt *s, float x, float hz, float lvl)
{
    float A = x, B = x, cph, sph;
    int i;
    if (hz == 0.0f || lvl <= 0.0f) {
        for (i = 0; i < 4; i++) { s->xa[i] = s->ya[i] = s->xb[i] = s->yb[i] = 0.0f; }
        s->ph = 0.0;
        return x;   /* exact bypass: the states park zeroed */
    }
    for (i = 0; i < 4; i++) A = ap_stage(HS_A[i], &s->ya[i], &s->xa[i], A);
    for (i = 0; i < 4; i++) B = ap_stage(HS_B[i], &s->yb[i], &s->xb[i], B);
    cph = cos(s->ph);
    sph = sin(s->ph);
    s->ph += TWO_PI * (double)(hz / (float)SR);
    s->ph -= floor(s->ph);
    {
        const float w = (float)(A * cph - B * sph);
        return x + lvl * (w - x);   /* the LEVEL blend; lvl == 1 is the pure wet */
    }
}

/* ---- the noiseshaper + noisestretcher (per side) ---- */

/* The noiseshaper: drive into a reflecting triangle warp.  SYM skews the two half-waves
 * apart -- the positive half is scaled by (1+sym) and the negative by (1-sym) -- so one
 * side folds earlier than the other and the waveform picks up asymmetric (even-harmonic)
 * content.  That is a real, audible symmetry even at FOLD 0; a bare DC offset (the old
 * form) is near-inaudible on noise.  amt 0 & sym 0 is the exact identity. */
static inline float noise_fold(float x, float amt01, float sym01)
{
    float t;
    int i;
    if (amt01 <= 0.0f && sym01 == 0.0f) return x;
    {
        const float drive = 1.0f + 7.0f * amt01;   /* 1x .. 8x (was 4x: the round-2 note) */
        const float half = (x >= 0.0f) ? (1.0f + sym01) : (1.0f - sym01);
        t = x * drive * half;
    }
    /* 12 reflections, not 8: at 8x drive with SYM at either end |t| starts at 16, which takes
     * exactly 8 folds to bring back inside +-1 -- one rounding away from needing a 9th. */
    for (i = 0; i < 12 && (t > 1.0f || t < -1.0f); i++)
        t = t > 1.0f ? 2.0f - t : -2.0f - t;
    return t;
}

/* The noisestretcher: the read rate scales where in the frame a cycle is read.  On top of
 * that, SYM bows the read path within every cycle -- the cycle's ends stay put while the
 * mid-cycle position slides later (+) or earlier (-).  That re-shapes each pass (an audible
 * symmetry) instead of merely rotating the noise slice, which is what a constant offset did
 * before.  STR 50 (1.00x) & SYM 0 still reads phase verbatim, exactly identity. */
static inline double noise_read(double ph, double rate, double sym01)
{
    double rp = ph * rate;
    if (sym01 != 0.0) {
        const double cyc = rp - floor(rp);
        rp += sym01 * 1.2 * (cyc - cyc * cyc);
    }
    rp -= floor(rp);
    return rp;
}

/* ---- the three envelopes (one shared ADC stage machine, per voice) ---- */

/* Advance one envelope one sample.
 *
 * `dec_rate` is ONE FULL SCALE PER DECAY TIME (1/(dec_s*SR)) -- deliberately NOT multiplied
 * by (1 - sus), because it doubles as the rate the level chases the sustain target at.
 * `sus` is a TARGET, not a value the level is assigned: sustain is converged on from either
 * side, so moving the S knob (or a matrix route onto S) glides the level instead of stepping
 * it in a single sample, which is what a sustain change used to sound like.
 * Attack stays linear (its knob is the exact 0..1 travel time) and release stays
 * exponential (its knob is the -60 dB time); the decay path is bit-identical to before --
 * the only change is that it lands on the target instead of overshooting it, and that it
 * hands over to ST_SUS without assigning anything. */
static inline float env_step(stage_t *st, float *lvl, float a_rate, float dec_rate,
                             float sus, float r_coef)
{
    if (*st == ST_ATT) {
        *lvl += a_rate;
        if (*lvl >= 1.0f) { *lvl = 1.0f; *st = ST_DEC; }
    } else if (*st == ST_DEC) {
        const float d_rate = (1.0f - sus) * dec_rate;
        if (*lvl <= sus) *st = ST_SUS;                 /* reached, or S moved above us */
        else if (*lvl - d_rate <= sus) { *lvl = sus; *st = ST_SUS; }
        else *lvl -= d_rate;
    } else if (*st == ST_REL) {
        *lvl *= r_coef;
        if (*lvl < 1.0e-5f) { *lvl = 0.0f; *st = ST_OFF; }
    } else if (*st == ST_SUS) {
        if (*lvl > sus) {
            if (*lvl - dec_rate <= sus) *lvl = sus;
            else *lvl -= dec_rate;
        } else if (*lvl < sus) {
            if (*lvl + dec_rate >= sus) *lvl = sus;
            else *lvl += dec_rate;
        }
    }
    return *lvl;
}

/* ------------------------------------------------------------------ built-in bank */

static void build_init_bank(engine_t *e)
{
    unsigned rnd = 0x9e3779b9u;
    for (int f = 0; f < INIT_FRAMES; f++) {
        float noise = (float)f / (float)(INIT_FRAMES - 1);
        int harm = 1 + (f * 7) / INIT_FRAMES;
        float hsum = 0.0f;
        for (int h = 1; h <= harm; h++) hsum += 1.0f / (float)h;
        uint8_t *dst = e->init + (size_t)f * WT_FRAME;
        for (int i = 0; i < WT_FRAME; i++) {
            double x = (double)i / (double)WT_FRAME;
            float w = 0.0f;
            for (int h = 1; h <= harm; h++)
                w += (float)sin(2.0 * PI * h * x + 1.7 * (double)(h & 3)) / (float)h;
            w /= hsum;
            rnd = rnd * 1664525u + 1013904223u;
            float nz = (float)((rnd >> 8) & 0xFFFF) / 32767.5f - 1.0f;
            int v = (int)((w * (1.0f - noise) + nz * noise) * 127.5f + 127.5f);
            dst[i] = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
        }
    }
}

/* --------------------------------------------------------------- the noisetables */

static int cmp_entry(const void *a, const void *b)
{
    return strcasecmp(((const entry_t *)a)->name, ((const entry_t *)b)->name);
}

/* List the raw files in the noisetable folder (depth 0: files only, no walk, no symlinks). */
static void scan_files(engine_t *e)
{
    e->nfiles = 0;
    if (!e->data_dir[0]) return;
    DIR *d = opendir(e->data_dir);
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d)) != NULL && e->nfiles < MAX_FILES) {
        if (de->d_name[0] == '.' || strlen(de->d_name) >= NAME_N) continue;
        char full[PATH_N * 2];
        int wr = snprintf(full, sizeof full, "%s/%s", e->data_dir, de->d_name);
        if (wr <= 0 || wr >= (int)sizeof full || wr >= PATH_N) continue;
        struct stat st;
        if (lstat(full, &st) != 0 || S_ISLNK(st.st_mode)) continue;
        if (!S_ISREG(st.st_mode)) continue;
        snprintf(e->files[e->nfiles].name, NAME_N, "%s", de->d_name);
        e->nfiles++;
    }
    closedir(d);
    if (e->nfiles > 1) qsort(e->files, (size_t)e->nfiles, sizeof(entry_t), cmp_entry);
}

static void kick_worker(engine_t *e);

static void queue_load(engine_t *e, int l, const char *path)
{
    layer_t *L = &e->L[l];
    if (!path || !path[0]) return;
    if ((int)strlen(path) >= PATH_N) {
        snprintf(L->status, sizeof L->status, "path too long: %s", base_name(path));
        return;
    }
    snprintf(L->want, sizeof L->want, "%s", path);
    L->need_load = 1;
    snprintf(L->status, sizeof L->status, "loading %s...", base_name(path));
    kick_worker(e);
}

static void apply_sel(engine_t *e, int l)
{
    layer_t *L = &e->L[l];
    if (L->sel <= 0) {
        L->sel = 0;
        memcpy(L->tbl, e->init, (size_t)INIT_FRAMES * WT_FRAME);
        L->bytes = INIT_FRAMES * WT_FRAME;
        L->frame_len = WT_FRAME;
        L->frames = INIT_FRAMES;
        L->file[0] = 0;
        L->want[0] = 0;
        L->need_load = 0;
        L->truncated = 0;
        snprintf(L->status, sizeof L->status, "Default - %d frames", INIT_FRAMES);
        return;
    }
    char path[PATH_N];
    snprintf(path, sizeof path, "%s/%s", e->data_dir, e->files[L->sel - 1].name);
    if (!strcmp(path, L->file)) return;
    queue_load(e, l, path);
}

/* The one place files are read (never the audio path): truncates to 512 KB of data. */
static void *load_main(void *arg)
{
    engine_t *e = (engine_t *)arg;
    for (;;) {
        pthread_mutex_lock(&e->mu);
        int l = -1;
        for (;;) {
            if (e->stop) { pthread_mutex_unlock(&e->mu); return NULL; }
            l = -1;
            for (int i = 0; i < NLAYERS; i++)
                if (e->L[i].need_load) { l = i; break; }
            if (l >= 0) break;
            pthread_cond_wait(&e->cv, &e->mu);
        }
        layer_t *L = &e->L[l];
        char path[PATH_N];
        snprintf(path, sizeof path, "%s", L->want);
        L->need_load = 0;
        pthread_mutex_unlock(&e->mu);

        struct stat st;
        long long sz = -1;
        size_t n = 0;
        if (stat(path, &st) == 0 && S_ISREG(st.st_mode)) sz = (long long)st.st_size;
        if (sz > 0) {
            FILE *f = fopen(path, "rb");
            if (f) {
                n = fread(L->scratch, 1, WT_MAX_BYTES, f);
                fclose(f);
            }
        }

        pthread_mutex_lock(&e->mu);
        if (strcmp(path, L->want)) {
            pthread_mutex_unlock(&e->mu);
            continue;
        }
        if (n > 0) {
            uint8_t *old = L->tbl;
            L->tbl = L->scratch;
            L->scratch = old;
            L->bytes = (int)n;
            L->frame_len = (int)n >= WT_FRAME ? WT_FRAME : (int)n;
            L->frames = L->bytes / L->frame_len;
            if (L->frames < 1) L->frames = 1;
            L->truncated = sz > (long long)WT_MAX_BYTES;
            snprintf(L->file, sizeof L->file, "%s", path);
            if (L->truncated)
                snprintf(L->status, sizeof L->status, "%s - %d frames (truncated)",
                         base_name(path), L->frames);
            else
                snprintf(L->status, sizeof L->status, "%s - %d frames",
                         base_name(path), L->frames);
        } else if (sz < 0) {
            snprintf(L->status, sizeof L->status, "not found: %s", base_name(path));
        } else {
            snprintf(L->status, sizeof L->status, "unreadable: %s", base_name(path));
        }
        __atomic_fetch_add(&e->status_gen, 1u, __ATOMIC_RELEASE);
        pthread_mutex_unlock(&e->mu);
    }
}

static void kick_worker(engine_t *e)
{
    if (e->worker_on) { pthread_cond_signal(&e->cv); return; }
    if (pthread_create(&e->worker, NULL, load_main, e) == 0) e->worker_on = 1;
}

/* ----------------------------------------------------------------- modulation */

/* The LFO shape's bipolar value at phase ph in 0..1 (S&H holds at the phase's wrap). */
static float lfo_shape(int sh, float ph, unsigned hold)
{
    switch (sh) {
    case 1:  return 2.0f * ph - 1.0f;                       /* saw up */
    case 2:  return 1.0f - 2.0f * ph;                       /* saw down */
    case 3:  return ph < 0.5f ? 1.0f : -1.0f;               /* square */
    case 4:  return ph < 0.5f ? 4.0f * ph - 1.0f : 3.0f - 4.0f * ph;  /* triangle */
    case 5:  return (float)(hold & 0xFFFF) / 32767.5f - 1.0f;   /* sample & hold */
    default: return sinf(2.0f * (float)PI * ph);            /* sine */
    }
}

/* Advance one set of four LFOs for this block and read this block's sources: shaped value
 * * DEPTH + OFFSET (the offset rides above the depth).  ph/hold/rnd point at EITHER the
 * voice's own four phases (the per-voice destinations, 0..25: voices may differ) or the
 * layer's (the block-level destinations 26..67 and LEVEL/PAN: one shared phase, so a
 * retrig restarts them together instead of nudging the mean of eight phases).  dly is that
 * same set's LFO DELAY countdown in seconds: while it runs the contribution is 0, and it
 * fades in over LFO_DELAY_FADE at the end of the wait.  Every voice
 * is advanced every block, silent ones included, so a free-run keeps running between notes.
 * layer_t.blk: the matrix's LFO destinations ride on the knobs here -- the rate feeds the
 * very sources the matrix reads, so the offsets trail one control block (render_voices()
 * writes L->blk after these calls); 128 frames = 2.7 ms, inaudible. */
static void lfo_block(engine_t *e, layer_t *L, float *ph, unsigned *hold, unsigned *rnd,
                      float *dly, double dt, const float *blk, float *out)
{
    for (int i = 0; i < NLFO; i++) {
        lfo_t f = L->lfo[i];
        float v;
        float rmod = blk[DST_LFO + 3 * i - DST_BLK0];   /* the matrix's Lx RATE contribution */
        double hz;
        f.rate = clampi(f.rate + (int)lroundf(rmod), 0, 100);
        f.depth = clampi(f.depth + (int)lroundf(blk[DST_LFO + 3 * i + 1 - DST_BLK0]), 0, 100);
        f.off = clampi(f.off + (int)lroundf(blk[DST_LFO + 3 * i + 2 - DST_BLK0]), -100, 100);
        hz = lfo_hz(e, &f);
        /* With SYNC on, lfo_hz() takes its frequency from the division and never reads the RATE
         * knob -- so the matrix's Lx RATE destination, which only lands on that knob, did
         * nothing at all there ("moving my finger on the x/y pad didn't affect it" once the LFO
         * was synced).  There is deliberately no SYNC/DIV destination either: `div` is an option
         * list, and DSTS leaves option-valued params out (a bipolar source can't pick an option).
         * So apply the destination that DOES exist as a relative detune of the synced rate: the
         * full bipolar amount (+-50) is an octave either side of the division, which sweeps
         * evenly and leaves 0 amount exactly on the beat. */
        if (f.sync) hz *= pow(2.0, rmod / 50.0);
        v = ph[i] + (float)(hz * dt);
        if (v >= 1.0f) {
            v -= (float)(int)v;
            hold[i] = nextrand(rnd);
        } else if (v < 0.0f) {
            v += 1.0f;
        }
        ph[i] = v;
        if (f.shape == 6) {
            unsigned r = nextrand(&e->rnd);
            out[i] = (float)(r & 0xFFFF) / 32767.5f - 1.0f;
        } else {
            out[i] = lfo_shape(f.shape, v, hold[i]);
        }
        out[i] = out[i] * (f.depth * (1.0f / 100.0f)) + f.off * (1.0f / 100.0f);
        if (f.delay > 0) {                    /* the LFO DELAY: silence, then a short fade */
            float g = 1.0f;
            if (dly[i] > 0.0f) {
                dly[i] -= (float)dt;
                g = dly[i] > LFO_DELAY_FADE ? 0.0f
                  : dly[i] > 0.0f ? 1.0f - dly[i] / LFO_DELAY_FADE : 1.0f;
            }
            out[i] *= g;
        }
    }
}

/* One slot's source value for this voice: LFOs come from the block's shape, envelopes from
 * the voice's own envelopes (all 0..1 levels), and X / Y from the master pad.  Sources 7 and 8
 * (the pad) were APPENDED in 1.1, so 0..6 are exactly what a 1.0.0 patch saved. */
static float slot_src_val(const engine_t *e, const voice_t *v, const float *lfo, int s)
{
    if (s < NLFO) return lfo[s];
    if (s == 4) return v->e1;
    if (s == 5) return v->e2;
    if (s == 6) return v->e3;
    /* the pad's own units are -5..+5; scale to the bipolar -1..1 an LFO gives, so a full-amount
     * route swings the target by half its range exactly like an LFO does */
    return (s == 7 ? e->xy_x : e->xy_y) * 0.2f;
}

/* Per-voice control rate: apply the matrix into this block's parameter values, then derive
 * everything the sample loop needs (fold/stretch amounts, envelope rates, filter coeffs). */
typedef struct {
    float pos;                      /* the modulated NOISE POS (the matrix's case 0) */
    double srate_l, srate_r;
    float fdr_l, fsyme_l, fdr_r, fsyme_r, ssyme_l, ssyme_r;
    float sus, a_rate, d_rate, r_coef;      /* env 1; d_rate = 1 full scale per decay time */
    float a2, d2, s2, r2;                   /* env 2 (s2 = its sustain level, d2 likewise) */
    float a3, d3, s3, r3;                   /* env 3 */
    float cut1, res1, cut2, res2;
    int mode1, mode2, f1_on, f2_on;
    float fg1, fk1, fg2, fk2;
    float fa1_1, fa2_1, fa3_1;              /* filter 1's TPT coefficients (non-ladder) */
    float fa1_2, fa2_2, fa3_2;              /* filter 2's */
    float blk[NBLK];                        /* the block-level dst sums (see DST_BLK0) */
} vmod_t;

static void voice_mod(engine_t *e, layer_t *L, voice_t *v, const float *src,
                      const float *lsrc, vmod_t *m)
{
    double pos = L->pos, fldl = L->fold_l, fldr = L->fold_r;
    double stl = L->str_l, str = L->str_r;
    double atk = L->e[0][0], dec = L->e[0][1], susk = L->e[0][2], rel = L->e[0][3];
    double e2a = L->e[1][0], e2d = L->e[1][1], e2s = L->e[1][2], e2r = L->e[1][3];
    double e3a = L->e[2][0], e3d = L->e[2][1], e3s = L->e[2][2], e3r = L->e[2][3];
    double syml = L->sym_l, symr = L->sym_r, ssyml = L->ssym_l, ssymr = L->ssym_r;
    double cut1 = L->cut, res1 = L->res, cut2 = L->cut2, res2 = L->res2;
    double e2amt_k = L->env2_amt;
    float fc1, fc2, e2amt;
    int i, j;

    for (j = 0; j < NBLK; j++) m->blk[j] = 0.0f;

    for (i = 0; i < NSLOT; i++) {
        float amt, sv;
        int s;
        if (L->slot_amt[i] == 0) continue;
        s = L->slot_src[i];
        if (s < 0 || s >= NSRC || L->slot_dst[i] < 0 || L->slot_dst[i] >= NDST) continue;
        amt = L->slot_amt[i] * (1.0f / 100.0f);
        /* Scale the source into the destination's 0..100 domain.  Sources are 0..1 (envelopes)
         * or +/-1 (LFOs) and amt is +/-1, so an unscaled sv injects at most ~1 unit into a
         * 0..100 parameter -- inaudible.  At full amount a bipolar source swings the target by
         * half its range (+/-50), which is clearly audible yet still tracks the amount knob.
         * A block-level destination reads the LAYER's LFOs (lsrc) rather than this voice's:
         * it is one value for the whole layer, so it must be one phase too -- averaging eight
         * per-voice phases made retrig almost inaudible there while it worked on CUTOFF. */
        sv = slot_src_val(e, v, L->slot_dst[i] >= DST_BLK0 ? lsrc : src, s) * amt * 50.0f;
        switch (L->slot_dst[i]) {
        case 0:  pos += sv; break;
        case 1:  fldl += sv; break;
        case 2:  fldr += sv; break;
        case 3:  stl += sv; break;
        case 4:  str += sv; break;
        case 5:  syml += sv; break;
        case 6:  symr += sv; break;
        case 7:  ssyml += sv; break;
        case 8:  ssymr += sv; break;
        case 9:  atk += sv; break;
        case 10: dec += sv; break;
        case 11: susk += sv; break;
        case 12: rel += sv; break;
        case 13: e2a += sv; break;
        case 14: e2d += sv; break;
        case 15: e2s += sv; break;
        case 16: e2r += sv; break;
        case 17: e3a += sv; break;
        case 18: e3d += sv; break;
        case 19: e3s += sv; break;
        case 20: e3r += sv; break;
        case 21: cut1 += sv; break;
        case 22: res1 += sv; break;
        case 23: cut2 += sv; break;
        case 24: res2 += sv; break;
        case 25: e2amt_k += sv; break;
        /* the block-level destinations (DST_BLK0..DST_MPAN): summed here per voice, applied
         * to working copies in render_layer()/lfo_block() from the sounding-voice mean.
         * LEVEL and PAN ride the same path -- the mixer strip is a block-level thing too,
         * and giving it its own summed out parameter made it scale with the voice count. */
        case 26: case 27: case 28: case 29: case 30: case 31: case 32:
        case 33: case 34: case 35: case 36: case 37: case 38:
        case 39: case 40: case 41: case 42: case 43: case 44:
        case 45: case 46: case 47: case 48: case 49: case 50:
        case 51: case 52: case 53: case 54: case 55: case 56:
        case 57: case 58: case 59: case 60: case 61: case 62: case 63:
        case 64: case 65:                   /* LEVEL / PAN: the mixer strip */
        case 66: case 67:                   /* M VOL / M PAN: block-level too, on the master bus */
            m->blk[L->slot_dst[i] - DST_BLK0] += sv;
            break;
        default: break;
        }
    }

    pos = clampf((float)pos, 0, 100);
    m->pos = (float)pos;           /* the sample loop morphs per voice from this */
    fldl = clampf((float)fldl, 0, 100);
    fldr = clampf((float)fldr, 0, 100);
    stl = clampf((float)stl, 0, 100);
    str = clampf((float)str, 0, 100);
    atk = clampf((float)atk, 0, 100);
    dec = clampf((float)dec, 0, 100);
    susk = clampf((float)susk, 0, 100);
    rel = clampf((float)rel, 0, 100);
    cut1 = clampf((float)cut1, 0, 100);
    res1 = clampf((float)res1, 0, 100);
    cut2 = clampf((float)cut2, 0, 100);
    res2 = clampf((float)res2, 0, 100);
    e2a = clampf((float)e2a, 0, 100);  e2d = clampf((float)e2d, 0, 100);
    e2s = clampf((float)e2s, 0, 100);  e2r = clampf((float)e2r, 0, 100);
    e3a = clampf((float)e3a, 0, 100);  e3d = clampf((float)e3d, 0, 100);
    e3s = clampf((float)e3s, 0, 100);  e3r = clampf((float)e3r, 0, 100);
    syml = clampf((float)syml, -100, 100);    symr = clampf((float)symr, -100, 100);
    ssyml = clampf((float)ssyml, -100, 100);  ssymr = clampf((float)ssymr, -100, 100);
    e2amt_k = clampf((float)e2amt_k, -100, 100);

    /* the noiseshaper + noisestretcher amounts */
    m->srate_l = lut_lerp(lut_str_rate, 100, (float)stl);
    m->srate_r = lut_lerp(lut_str_rate, 100, (float)str);
    m->ssyme_l = (float)(ssyml / 100.0);
    m->ssyme_r = (float)(ssymr / 100.0);
    m->fdr_l = (float)(fldl / 100.0);
    m->fsyme_l = (float)(syml / 100.0);
    m->fdr_r = (float)(fldr / 100.0);
    m->fsyme_r = (float)(symr / 100.0);

    /* env 1: the wavetable voice's amp.  d_rate is ONE FULL SCALE PER DECAY TIME --
     * env_step() applies the (1 - sus) itself, and reuses the same rate to chase the
     * sustain target (see the note on env_step). */
    m->sus = (float)(susk / 100.0);
    m->a_rate = lut_lerp(lut_att_rate, 100, (float)atk);
    m->d_rate = lut_lerp(lut_dec_rate, 100, (float)dec);
    m->r_coef = lut_lerp(lut_rel_coef, 100, (float)rel);

    /* envs 2 and 3 */
    m->s2 = (float)(e2s / 100.0);
    m->a2 = lut_lerp(lut_att_rate, 100, (float)e2a);
    m->d2 = lut_lerp(lut_dec_rate, 100, (float)e2d);
    m->r2 = lut_lerp(lut_rel_coef, 100, (float)e2r);
    m->s3 = (float)(e3s / 100.0);
    m->a3 = lut_lerp(lut_att_rate, 100, (float)e3a);
    m->d3 = lut_lerp(lut_dec_rate, 100, (float)e3d);
    m->r3 = lut_lerp(lut_rel_coef, 100, (float)e3r);

    /* the two filters (LP/Ladder at a wide-open cutoff = the voice bypasses there) */
    m->mode1 = L->flt_mode;
    m->mode2 = L->flt_mode2;
    e2amt = (float)(e2amt_k * 4000.0 / 100.0);
    fc1 = lut_lerp(lut_cut_hz, 100, (float)cut1) + e2amt * v->e2;
    fc2 = lut_lerp(lut_cut_hz, 100, (float)cut2) + e2amt * v->e2;
    if (fc1 < 20.0f) fc1 = 20.0f;
    if (fc2 < 20.0f) fc2 = 20.0f;
    if (fc1 > 0.45f * SR) fc1 = 0.45f * SR;
    if (fc2 > 0.45f * SR) fc2 = 0.45f * SR;
    if ((m->mode1 == 0 || m->mode1 == 4) && cut1 >= 100.0) {
        m->f1_on = 0;
    } else {
        m->f1_on = 1;
        if (m->mode1 == 4) {
            m->fg1 = (float)(1.0 - exp(-2.0 * PI * fc1 / SR));
            m->fk1 = 3.6f * (float)(res1 / 100.0);
        } else {
            m->fg1 = (float)(tan(PI * fc1 / SR));
            /* Notch (mode 3) uses its own RES law: k widens with RES so the scoop grows from
             * ~1 to ~3 octaves as you turn it up (the shared LP/HP/BP law collapses k instead,
             * which shrinks the notch to nothing on broadband noise = "little audible effect").
             * LP/HP/BP keep the resonant law where lower k = a sharper peak. */
            m->fk1 = (m->mode1 == 3) ? (float)(0.9 + 2.1 * (res1 / 100.0))
                                      : lut_lerp(lut_fk_res, 100, (float)res1);
            {
                const float a1 = 1.0f / (1.0f + m->fg1 * (m->fg1 + m->fk1));
                m->fa1_1 = a1;
                m->fa2_1 = m->fg1 * a1;
                m->fa3_1 = m->fg1 * m->fa2_1;
            }
        }
    }
    if ((m->mode2 == 0 || m->mode2 == 4) && cut2 >= 100.0) {
        m->f2_on = 0;
    } else {
        m->f2_on = 1;
        if (m->mode2 == 4) {
            m->fg2 = (float)(1.0 - exp(-2.0 * PI * fc2 / SR));
            m->fk2 = 3.6f * (float)(res2 / 100.0);
        } else {
            m->fg2 = (float)(tan(PI * fc2 / SR));
            m->fk2 = (m->mode2 == 3) ? (float)(0.9 + 2.1 * (res2 / 100.0))
                                      : lut_lerp(lut_fk_res, 100, (float)res2);
            {
                const float a1 = 1.0f / (1.0f + m->fg2 * (m->fg2 + m->fk2));
                m->fa1_2 = a1;
                m->fa2_2 = m->fg2 * a1;
                m->fa3_2 = m->fg2 * m->fa2_2;
            }
        }
    }
}

/* The TPT SVF (v2's filter, now taking state pointers and a mode).  a1/a2/a3 depend only
 * on g and k, which are per block per voice, so voice_mod() precomputes them and the sample
 * loop calls this directly with them; dist_reso() does the same for its fixed g. */
static inline float svf_tick_c(float *z, float x, float a1, float a2, float a3,
                               float k, int mode)
{
    float v3 = x - z[1];
    float v1 = a1 * z[0] + a2 * v3;
    float v2 = z[1] + a2 * z[0] + a3 * v3;
    z[0] = 2.0f * v1 - z[0];
    z[1] = 2.0f * v2 - z[1];
    switch (mode) {
    case 1:  return x - k * v1 - v2;      /* HP */
    case 2:  return v1;                   /* BP */
    case 3:  return x - k * v1;           /* Notch = LP + HP */
    default: return v2;                   /* LP */
    }
}

/* The ladder (v2's filter, saturating feedback, per side via its 4 poles). */
static inline float ladder_tick(float *y, float x, float g, float k)
{
    float u = x - k * y[3];
    if (u > 1.0f) u = 1.0f;
    else if (u < -1.0f) u = -1.0f;
    y[0] += g * (u - y[0]);
    y[1] += g * (y[0] - y[1]);
    y[2] += g * (y[1] - y[2]);
    y[3] += g * (y[2] - y[3]);
    return y[3];
}

/* The distortion's resonant stage (the 1.0 round-2 note: "more saturation and resonance"):
 * a bandpass at 1.5 kHz mixed in ahead of the shaper, its Q climbing with DRIVE -- the peak
 * an overdriven amp has.  z is the TPT SVF's two states, one pair per channel; its
 * coefficients (a1/a2/a3, k) are per block, hoisted by the caller. */
static inline float dist_reso(float x, float *z, float drive01,
                              float a1, float a2, float a3, float k)
{
    return x + 0.9f * drive01 * svf_tick_c(z, x, a1, a2, a3, k, 2);
}

/* The pitch shifter: a delay line with two read heads half a grain window apart.  Each head
 * trails the writer by `lag` samples and `lag` drifts at (1 - ratio) per sample, so a head
 * sweeps through the buffer at exactly `ratio` times the input rate -- the pitch ratio.  At a
 * window edge `lag` wraps a whole window: that head's level is zero there, so the jump is
 * inaudible, while the other head -- always half a window away -- is at full level.
 *
 * Two things were wrong with this in 1.0.0, and are the "pitch shifter sounds bad when dropping
 * pitch: muddy, the rhythm doesn't match" note:
 *   - the heads were never offset.  Both lags started at 0 and drifted identically, so they read
 *     the SAME place with the SAME window: out = 2*triangle*x, swinging from silence to twice the
 *     input once per window.  That is an amplitude pump at PS_WIN/|1-ratio| samples -- 5 Hz at
 *     -12 st, 11 Hz at +12 st -- gating the layer on and off, which is the mud and the rhythm
 *     that did not line up.  Head 2 is now DERIVED from head 1 (lag + PS_WIN/2), so no memset or
 *     reset can leave them un-offset again.
 *   - the window was a plain triangle, i.e. an equal-AMPLITUDE crossfade.  Two grains read from
 *     different parts of a noise table are uncorrelated, and crossfading uncorrelated signals at
 *     equal amplitude dips the POWER by 3 dB in the middle of every crossfade.  Each head now
 *     carries sqrt(Hann): Hann windows half a window apart sum to exactly 1, so their square
 *     roots sum in power to exactly 1 -- flat level at any ratio.
 *
 * The window lives in a 4096-entry table (ps_win, built once by ps_win_init) rather than a cos
 * and a sqrt per sample: this stage runs on every sample of every layer even at 0 semitones, so
 * the delay line never holds stale audio.  ratio 1.0 reads the buffer back at the input rate (a
 * fixed half-window delay), which is why render_layer() fades the stage out at 0 semitones. */
static float ps_win[PS_WIN];                 /* sqrt(Hann) grain window, see pitch_step() */

static void ps_win_init(void)
{
    int i;
    for (i = 0; i < PS_WIN; i++)
        ps_win[i] = (float)sqrt(0.5 * (1.0 - cos(2.0 * PI * (double)i / (double)PS_WIN)));
    /* Called from eng_create().  Two instances starting at once would write the very same
     * values to the very same bytes, which is harmless; nothing else ever writes it. */
}

static float pitch_step(PitchSt *s, float x, double ratio)
{
    double out = 0.0, lag = s->lag, lag2;
    int i;
    s->buf[s->w] = x;
    lag += 1.0 - ratio;
    if (lag < 0.0) lag += PS_WIN;
    else if (lag >= PS_WIN) lag -= PS_WIN;
    s->lag = lag;
    lag2 = lag + PS_WIN * 0.5;              /* the second head, always half a window behind */
    if (lag2 >= PS_WIN) lag2 -= PS_WIN;
    for (i = 0; i < 2; i++) {
        double l = i ? lag2 : lag, ri;
        const float *win = ps_win + ((int)l & (PS_WIN - 1));
        float a, b;
        int k;
        ri = (double)s->w - l;
        if (ri < 0.0) ri += PS_N;
        k = (int)ri;
        a = s->buf[k];
        b = s->buf[(k + 1) & (PS_N - 1)];
        out += (a + (b - a) * (float)(ri - k)) * *win;
    }
    s->w = (s->w + 1) & (PS_N - 1);
    return (float)out;
}

/* Advance the shifter's delay line without reading it.  While the stage is fully dry
 * (ps_g == 0) its output is discarded, but the line must keep moving so it never holds
 * stale audio; this skips the two windowed interpolations pitch_step() does per sample. */
static void pitch_keepalive(PitchSt *s, float x, double ratio)
{
    double lag = s->lag + 1.0 - ratio;
    s->buf[s->w] = x;
    if (lag < 0.0) lag += PS_WIN;
    else if (lag >= PS_WIN) lag -= PS_WIN;
    s->lag = lag;
    s->w = (s->w + 1) & (PS_N - 1);
}

/* Advance all three of the voice's envelope machines one sample.
 *
 * NB: the call site passes `m` -- the whole vmod_t ARRAY, so `&m[0]` -- not this voice's own
 * m[k].  Every voice's envelopes therefore track voice 0's parameters, and voice 0's block
 * must be evaluated every block for that to stay correct (render_voices()).  Handing each
 * voice its own vmod_t would be the more natural reading, but it changes polyphonic filter
 * and matrix behaviour that shipped patches are tuned against, so it is deliberately left
 * as-is until it can be A/B'd against the whole preset library. */
static inline void envs_tick(voice_t *v, const vmod_t *m)
{
    env_step(&v->stage, &v->e1, m->a_rate, m->d_rate, m->sus, m->r_coef);
    if (v->s2 != ST_OFF) env_step(&v->s2, &v->e2, m->a2, m->d2, m->s2, m->r2);
    if (v->s3 != ST_OFF) env_step(&v->s3, &v->e3, m->a3, m->d3, m->s3, m->r3);
}

/* Render one layer's voices into its stereo block buffers.  Returns 1 when any voice was
 * sounding (the layer's FX chain then runs; a silent layer skips every FX stage).  The
 * matrix's block-level means come back in layer_t.blk. */
static int render_voices(engine_t *e, layer_t *L, float *acc_l, float *acc_r, int frames)
{
    double dt = frames / (double)SR;
    float blks[NBLK] = { 0 };
    int nsv = 0, j;
    int fl = L->frame_len > 0 ? L->frame_len : 1;
    int frames_a = L->frames > 0 ? L->frames : 1;
    int k, i, any = 0;

    /* Work buffers are STACK locals, not static: the mutex that guards them is per
     * instance, so two plugin instances rendering on two audio threads would race on a
     * shared static (the 1.0 user note: a second instance added a low distorted noise).
     * ~2.4 KB for8 voices, fine on an audio thread. */
    vmod_t m[NVOICES];
    float srcv[NVOICES][NLFO];
    float lsrc[NLFO];

    /* The layer's four LFOs advance ONCE per block: the block-level destinations and the
     * mixer's LEVEL/PAN read these, so a retrig restarts one shared phase (audible and
     * consistent) and retrig-off free-runs whether or not a note is playing -- which is
     * what "sometimes even when no retrig switch is on, a mod destination behaves like it
     * is" was missing.  The per-voice destinations below keep their own phases. */
    lfo_block(e, L, L->lfo_ph, L->lfo_hold, &L->lfo_rnd, L->lfo_dl, dt, L->blk, lsrc);

    for (k = 0; k < NVOICES; k++) {
        voice_t *v = &L->v[k];
        int sounding = v->stage != ST_OFF || v->s2 != ST_OFF || v->s3 != ST_OFF;
        /* The per-voice LFO phases always advance (a retrig-off LFO must free-run between
         * notes).  Then voice 0's matrix/parameter block is evaluated UNCONDITIONALLY -- see
         * the note on envs_tick(): every voice's envelopes are read out of m[0], so voice 0
         * has to be refreshed even while its own voice is silent.  Skipping it froze all three
         * envelopes at their last value once the first released note had let voice 0 go quiet
         * (the 1.1.14 sustain regression: the knob stopped working).  The other seven are
         * skipped while their own voice is silent -- m[k] for k > 0 is only ever read for a
         * voice that renders, and their block-level sums are gated below, so this cannot change
         * the output. */
        lfo_block(e, L, v->lfo_ph, v->lfo_hold, &v->rnd, v->lfo_dl, dt, L->blk, srcv[k]);
        if (!sounding && k != 0) continue;
        voice_mod(e, L, v, srcv[k], lsrc, &m[k]);
        /* Block-level means only from voices that are actually sounding: gating it here
         * stops silent voices' live LFOs from piling up an idle offset into the layer (their
         * envelopes are already 0, so this chiefly reins in LFO-sourced routes).  Every
         * block-level destination follows that gate and is AVERAGED, not summed: a
         * polyphonic patch must not scale a drive/LFO offset -- or the mixer's level -- by
         * its voice count. */
        if (sounding) {
            for (j = 0; j < NBLK; j++) blks[j] += m[k].blk[j];
            nsv++;
        }
    }
    if (nsv) for (j = 0; j < NBLK; j++) L->blk[j] = blks[j] / (float)nsv;   /* this block's mean */

    for (k = 0; k < NVOICES; k++) {
        voice_t *v = &L->v[k];
        vmod_t *vm = &m[k];
        float morph, frac;
        int fa, fb;
        const uint8_t *ta, *tb;
        if (v->stage == ST_OFF && v->s2 == ST_OFF && v->s3 == ST_OFF) continue;
        any = 1;
        /* the frame morph is PER VOICE: the matrix's NOISE POS destination (and only it)
         * moves vm->pos, so fa/fb/frac and the table pointers derive from it, not from the
         * block-level knob (the 1.0 user note: NOISE POS never responded to the matrix) */
        morph = vm->pos / 100.0f * (float)(frames_a - 1);
        fa = (int)morph;
        if (fa >= frames_a - 1) fa = frames_a > 1 ? frames_a - 2 : 0;
        fb = fa + 1 < frames_a ? fa + 1 : fa;
        frac = morph - (float)fa;
        if (frames_a <= 1) { fa = fb = 0; frac = 0.0f; }
        ta = L->tbl + (size_t)fa * fl;
        tb = L->tbl + (size_t)fb * fl;

        for (i = 0; i < frames; i++) {
            double ph;
            float sl, sr;

            /* portamento: while gliding, the increment sweeps exponentially to the target */
            if (v->glide_on) {
                v->g_t += (float)(1.0 / (v->g_len * SR));
                if (v->g_t >= 1.0f) {
                    v->g_t = 1.0f;
                    v->glide_on = 0;
                    v->inc = v->g_f1 / (double)SR;
                } else {
                    v->inc = (v->g_f0 * pow(v->g_f1 / v->g_f0, v->g_t)) / (double)SR;
                }
            }

            ph = v->phase;
            if (ph >= 1.0) ph -= 1.0;

            /* one noisetable read per side: STRETCH picks where in the frame a cycle is
             * read (per side, with its own symmetry), POSITION crossfades the two frames */
            {
                double rpl = noise_read(ph, vm->srate_l, vm->ssyme_l);
                double rpr = noise_read(ph, vm->srate_r, vm->ssyme_r);
                float p;
                int ia;
                float fr;
                float x, y;
                p = (float)(rpl * fl);
                ia = (int)p;
                if (ia >= fl) ia = fl - 1;
                fr = p - (float)ia;
                x = byte2f(ta[ia]) + (byte2f(ta[ia + 1 < fl ? ia + 1 : 0]) - byte2f(ta[ia])) * fr;
                y = byte2f(tb[ia]) + (byte2f(tb[ia + 1 < fl ? ia + 1 : 0]) - byte2f(tb[ia])) * fr;
                sl = x + (y - x) * frac;
                p = (float)(rpr * fl);
                ia = (int)p;
                if (ia >= fl) ia = fl - 1;
                fr = p - (float)ia;
                x = byte2f(ta[ia]) + (byte2f(ta[ia + 1 < fl ? ia + 1 : 0]) - byte2f(ta[ia])) * fr;
                y = byte2f(tb[ia]) + (byte2f(tb[ia + 1 < fl ? ia + 1 : 0]) - byte2f(tb[ia])) * fr;
                sr = x + (y - x) * frac;
                sl = noise_fold(sl, vm->fdr_l, vm->fsyme_l);
                sr = noise_fold(sr, vm->fdr_r, vm->fsyme_r);
            }

            if (vm->f1_on) {
                sl = vm->mode1 == 4 ? ladder_tick(v->ld1l, sl, vm->fg1, vm->fk1)
                    : svf_tick_c(v->sv1l, sl, vm->fa1_1, vm->fa2_1, vm->fa3_1, vm->fk1, vm->mode1);
                sr = vm->mode1 == 4 ? ladder_tick(v->ld1r, sr, vm->fg1, vm->fk1)
                    : svf_tick_c(v->sv1r, sr, vm->fa1_1, vm->fa2_1, vm->fa3_1, vm->fk1, vm->mode1);
            }
            if (vm->f2_on) {
                sl = vm->mode2 == 4 ? ladder_tick(v->ld2l, sl, vm->fg2, vm->fk2)
                    : svf_tick_c(v->sv2l, sl, vm->fa1_2, vm->fa2_2, vm->fa3_2, vm->fk2, vm->mode2);
                sr = vm->mode2 == 4 ? ladder_tick(v->ld2r, sr, vm->fg2, vm->fk2)
                    : svf_tick_c(v->sv2r, sr, vm->fa1_2, vm->fa2_2, vm->fa3_2, vm->fk2, vm->mode2);
            }

            if (v->ampf != (float)v->amp)          /* a reuse at a new velocity ramps in
                                                    * over ~8 ms; stepping here popped on
                                                    * every repeated note (the crackle) */
                v->ampf += ((float)v->amp - v->ampf) * AMP_SLEW;
            sl *= v->e1 * (v->ampf * (1.0f / 127.0f));
            sr *= v->e1 * (v->ampf * (1.0f / 127.0f));
            envs_tick(v, m);

            acc_l[i] += sl;
            acc_r[i] += sr;
            v->phase += v->inc;
            if (v->phase >= 1.0) v->phase -= 1.0;
        }
    }
    return any;
}

/* The ring mod's carrier, shared by both channels (the phase advances once per sample);
 * the 1 ms engage ramp keeps the engage from clicking (Synthdrums' ramp). */
static inline float ring_carrier(float *ph, float *g, float hz, float gate)
{
    const float step = 1000.0f / (float)SR;   /* 1 ms, per sample */
    if (gate == 0.0f) { *g = 0.0f; return 1.0f; }
    if (*g < gate) { *g += step; if (*g > gate) *g = gate; }
    else if (*g > gate) { *g -= step; if (*g < gate) *g = gate; }
    *ph += hz / (float)SR;
    *ph -= (float)(int)*ph;
    return (1.0f - *g) + *g * sinf(TWO_PI * *ph);
}

/* Zero a layer's FX-chain state.  Used when the fader is closed: the mixer's gate already
 * makes a closed layer silent whatever the matrix adds, so the chain is skipped entirely --
 * but its delay lines must not freeze with a tail that would replay on unmute. */
static void layer_fx_park(layer_t *L)
{
    int b;
    for (b = 0; b < 3; b++) { biq_reset(&L->eqs_l[b]); biq_reset(&L->eqs_r[b]); }
    L->tone_l.y = L->tone_r.y = 0.0f;
    L->dist_zl[0] = L->dist_zl[1] = 0.0f;
    L->dist_zr[0] = L->dist_zr[1] = 0.0f;
    L->ring_ph = 0.0f;
    L->ring_g = 0.0f;
    memset(&L->psl, 0, sizeof L->psl);
    memset(&L->psr, 0, sizeof L->psr);
    memset(&L->sh_l, 0, sizeof L->sh_l);
    memset(&L->sh_r, 0, sizeof L->sh_r);
    memset(&L->cb_l, 0, sizeof L->cb_l);
    memset(&L->cb_r, 0, sizeof L->cb_r);
    dly_reset(&L->dly);
    L->ps_g = 0.0f;
}

/* The layer's block: the voice sum, then (only when something is sounding) the Synthdrums
 * FX chain in the approved order (EQ is the FILTER tab's, DIST -> CRUSH -> RING -> FM ->
 * FREQSHIFT -> COMB -> DELAY -> WIDEN), then the mixer (1.4x vol law + equal-power pan)
 * into the master bus.  add == 0 owns the bus (layer 1), add == 1 sums into it. */
static void render_layer(engine_t *e, layer_t *L, float *bus, int frames, int add)
{
    float acc_l[128], acc_r[128];   /* the wrapper's block is 128 frames */
    int any, i, b;

    for (i = 0; i < frames; i++) { acc_l[i] = 0.0f; acc_r[i] = 0.0f; }
    any = render_voices(e, L, acc_l, acc_r, frames);

    if (any && e->mix_vol[L - e->L] <= 0.0f) {
        /* The fader gate in the mixer below makes a closed layer silent whatever the matrix
         * adds, so the whole FX chain would be thrown away.  Park it once and skip the block;
         * voices still ran, so held notes keep their envelopes. */
        if (!L->fx_parked) { layer_fx_park(L); L->fx_parked = 1; }
        if (!add)
            for (i = 0; i < frames; i++) { bus[2 * i] = 0.0f; bus[2 * i + 1] = 0.0f; }
        return;
    }
    if (any) L->fx_parked = 0;

    /* Run the chain while voices sound OR while it still holds audible energy: skipping it
     * the instant the last voice dies cut every stored tail off in one sample -- the delay's
     * feedback ring popped at each note end, worse the higher DLY MIX (the 1.1.19 click). */
    if ((any || L->tail > FX_FLOOR) && e->mix_vol[L - e->L] > 0.0f) {
        /* the matrix's block-level destinations: the last block's sounding-voice mean
         * (layer_t.blk, written by render_voices) added to each parameter in its own
         * units -- the knobs keep their meaning, the matrix rides on top of them */
        const float *bm = L->blk;
        static const int EQ_RANGE[7][2] = { { 0, 127 }, { -63, 63 }, { 0, 127 }, { -63, 63 },
                                            { 0, 127 }, { 0, 127 }, { -63, 63 } };
        int eqv[7];
        int p_drive, p_tone, p_crush, p_cmix, p_ring, p_rmix, p_ps, p_pmix, p_dmix;
        int p_comb, p_cmx, p_shift, p_shlvl;
        int p_det, p_dl, p_dr, p_lfb, p_rfb, p_dmx, p_width;

        for (i = 0; i < 7; i++)
            eqv[i] = clampi(L->eq[i] + (int)lroundf(bm[DST_EQ + i - DST_BLK0]),
                            EQ_RANGE[i][0], EQ_RANGE[i][1]);
        p_drive = clampi(L->dist_drive + (int)lroundf(bm[DST_FX + 0 - DST_BLK0]), 0, 127);
        p_tone = clampi(L->dist_tone + (int)lroundf(bm[DST_FX + 1 - DST_BLK0]), 0, 127);
        p_crush = clampi(L->crush + (int)lroundf(bm[DST_FX + 2 - DST_BLK0]), 0, 127);
        p_cmix = clampi(L->crush_mix + (int)lroundf(bm[DST_FX + 3 - DST_BLK0]), 0, 127);
        p_ring = clampi(L->ring + (int)lroundf(bm[DST_FX + 4 - DST_BLK0]), 0, 127);
        p_rmix = clampi(L->ring_mix + (int)lroundf(bm[DST_FX + 5 - DST_BLK0]), 0, 127);
        p_ps = clampi(L->fm + (int)lroundf(bm[DST_FX + 6 - DST_BLK0]), -24, 24);
        p_pmix = clampi(L->fm_mix + (int)lroundf(bm[DST_FX + 7 - DST_BLK0]), 0, 127);
        p_comb = clampi(L->comb + (int)lroundf(bm[DST_FX + 8 - DST_BLK0]), 0, 127);
        p_cmx = clampi(L->comb_mix + (int)lroundf(bm[DST_FX + 9 - DST_BLK0]), 0, 127);
        p_shift = clampi(L->shift + (int)lroundf(bm[DST_FX + 10 - DST_BLK0]), -100, 100);
        p_shlvl = clampi(L->shift_lvl + (int)lroundf(bm[DST_FX + 11 - DST_BLK0]), 0, 127);
        p_det = clampi(L->d_detune + (int)lroundf(bm[DST_DLY + 0 - DST_BLK0]), 0, 127);
        p_dl = clampi(L->d_l + (int)lroundf(bm[DST_DLY + 1 - DST_BLK0]), 0, 127);
        p_dr = clampi(L->d_r + (int)lroundf(bm[DST_DLY + 2 - DST_BLK0]), 0, 127);
        p_lfb = clampi(L->d_l_fb + (int)lroundf(bm[DST_DLY + 3 - DST_BLK0]), 0, 127);
        p_rfb = clampi(L->d_r_fb + (int)lroundf(bm[DST_DLY + 4 - DST_BLK0]), 0, 127);
        p_dmx = clampi(L->d_mix + (int)lroundf(bm[DST_DLY + 5 - DST_BLK0]), 0, 127);
        p_width = clampi(L->width + (int)lroundf(bm[DST_WDTH - DST_BLK0]), 0, 127);
        p_dmix = L->dist_mix;   /* no matrix slot of its own (DSTS is full at 68) */

        /* the dist tone's one-pole coefficient, once per block (127 skips the stage) */
        L->tone_a = lut_tone_a[p_tone];

        /* the layer EQ: three bands' coefficients once per block; a 0-gain band is skipped
         * entirely (bypass) with its delay line parked, Synthdrums master-EQ style */
        {
            const int gf[3] = { eqv[1], eqv[3], eqv[6] };
            for (b = 0; b < 3; b++) {
                if (gf[b] == 0) {
                    biq_reset(&L->eqs_l[b]);
                    biq_reset(&L->eqs_r[b]);
                    continue;
                }
                if (b == 0)
                    biq_shelf(&L->eqs_l[b], lut_eq_freq[eqv[0]], gf[b] * (18.0f / 63.0f),
                              lut_eq_q[eqv[4]], 0);
                else if (b == 1)
                    biq_peak(&L->eqs_l[b], lut_eq_freq[eqv[2]], gf[b] * (18.0f / 63.0f),
                             lut_eq_q[eqv[4]]);
                else
                    biq_shelf(&L->eqs_l[b], lut_eq_freq[eqv[5]], gf[b] * (18.0f / 63.0f),
                              lut_eq_q[eqv[4]], 1);
                L->eqs_r[b] = L->eqs_l[b];
            }
        }

        /* the FX chain (knobs + the matrix's block offsets, via the p_* working copies) */
        {
            const float drive01 = p_drive * (1.0f / 127.0f);
            const float cmix = p_cmix * (1.0f / 127.0f);
            const float dmx = p_dmix * (1.0f / 127.0f);
            const int crush_on = p_crush > 0 && p_cmix > 0;
            const int ring_on = p_ring > 0 && p_rmix > 0;
            const int shift_on = p_shift != 0 && p_shlvl > 0;
            const int comb_on = p_comb > 0 && p_cmx > 0;
            const int dly_on = p_dmx > 0;
            const int width_on = p_width > 0;
            /* the bit crusher: CRUSH is the bit depth (127 = 1 bit, 0 = off), MIX blends */
            const float quant = crush_on ? ldexpf(1.0f, 16 - 1 - (15 * p_crush) / 127) : 1.0f;
            const float ring_hz = ring_on ? lut_ring_hz[p_ring] : 0.0f;
            /* the pitch shifter: 0 semitones fades the stage out (its heads are then a fixed
             * half-window delay), so the shipped default is bit-identical to no effect */
            const double ps_ratio = lut_ps_ratio[p_ps + 24];
            const float ps_mix = p_pmix * (1.0f / 127.0f);
            float ps_tgt = p_ps != 0 ? 1.0f : 0.0f;
            float ps_step = (float)frames / (0.006f * (float)SR);   /* ~6 ms either way */
            const float sh_hz = shift_on
                ? (p_shift < 0 ? -lut_shift_mag[-p_shift] : lut_shift_mag[p_shift]) : 0.0f;
            const float sh_lvl = shift_on ? p_shlvl * (1.0f / 127.0f) : 0.0f;
            const float combms = comb_on ? lut_comb_ms[p_comb] : 0.0f;
            const float combs = comb_on ? p_cmx * (1.0f / 127.0f) : 0.0f;
            int eq_on = 0;
            float tl, tr;
            /* the shaper's per-block constants: pre/makeup for the tanh, and the resonant
             * stage's SVF coefficients (g is fixed, k tracks DRIVE) */
            const float dpre = drive01 > 0.0f ? 1.0f + 24.0f * drive01 : 1.0f;
            const float dmakeup = drive01 > 0.0f ? 1.0f / powf(dpre, 0.25f) : 1.0f;
            const float dg = 0.1073f;              /* tan(pi * 1500 Hz / SR) */
            const float dk = 1.2f - drive01;       /* 1/Q: 0.83 at no drive, 0.2 (Q=5) at full */
            const float da1 = 1.0f / (1.0f + dg * (dg + dk));
            const float da2 = dg * da1, da3 = dg * da2;
            for (b = 0; b < 3; b++) if (eqv[b == 0 ? 1 : b == 1 ? 3 : 6] != 0) eq_on = 1;

            /* the delay's two times (Synthdrums: a free side is the 1..1000 ms log knob, a
             * synced side quantizes its knob to the shared division grid at the BPM) */
            tl = L->d_sync_l ? 1000.0f : lut_dly_ms[p_dl];
            tr = L->d_sync_r ? 1000.0f : lut_dly_ms[p_dr];
            if (L->d_sync_l) {
                const int step = (int)(p_dl * 16.0 / 127.0 + 0.5);
                const double bpm = e->bpm > 0.0 ? e->bpm : 120.0;
                tl = (float)(DIV_BEATS[clampi(step, 0, 16)] * 60000.0 / bpm);
            }
            if (L->d_sync_r) {
                const int step = (int)(p_dr * 16.0 / 127.0 + 0.5);
                const double bpm = e->bpm > 0.0 ? e->bpm : 120.0;
                tr = (float)(DIV_BEATS[clampi(step, 0, 16)] * 60000.0 / bpm);
            }
            if (tl > 1000.0f) tl = 1000.0f;
            if (tr > 1000.0f) tr = 1000.0f;

            /* the dry/shifted fade: leaving or entering 0 semitones ramps over ~6 ms rather
             * than switching, so the shifter's half-window delay cannot click */
            if (L->ps_g < ps_tgt) { L->ps_g += ps_step; if (L->ps_g > ps_tgt) L->ps_g = ps_tgt; }
            else if (L->ps_g > ps_tgt) { L->ps_g -= ps_step; if (L->ps_g < ps_tgt) L->ps_g = ps_tgt; }

            for (i = 0; i < frames; i++) {
                float l = acc_l[i], r = acc_r[i];

                if (eq_on) {
                    if (eqv[1]) { l = biq_step(&L->eqs_l[0], l); r = biq_step(&L->eqs_r[0], r); }
                    if (eqv[3]) { l = biq_step(&L->eqs_l[1], l); r = biq_step(&L->eqs_r[1], r); }
                    if (eqv[6]) { l = biq_step(&L->eqs_l[2], l); r = biq_step(&L->eqs_r[2], r); }
                }
                if (drive01 > 0.0f) {
                    /* the resonant stage first (its Q climbs with DRIVE), then the shaper,
                     * then the MIX blend back to the dry signal */
                    float dl = fx_dist(dist_reso(l, L->dist_zl, drive01, da1, da2, da3, dk), dpre, dmakeup);
                    float dr = fx_dist(dist_reso(r, L->dist_zr, drive01, da1, da2, da3, dk), dpre, dmakeup);
                    l = l + dmx * (dl - l);
                    r = r + dmx * (dr - r);
                    if (p_tone < 127) {
                        l = fx_tone(l, &L->tone_l.y, L->tone_a);
                        r = fx_tone(r, &L->tone_r.y, L->tone_a);
                    }
                } else {
                    L->tone_l.y = 0.0f;   /* park the tone's pole while the shaper is off */
                    L->tone_r.y = 0.0f;
                    L->dist_zl[0] = L->dist_zl[1] = 0.0f;   /* ...and the resonant stage */
                    L->dist_zr[0] = L->dist_zr[1] = 0.0f;
                }
                if (crush_on) {
                    float ql = floorf(l * quant + 0.5f) / quant;
                    float qr = floorf(r * quant + 0.5f) / quant;
                    l = l + cmix * (ql - l);
                    r = r + cmix * (qr - r);
                }
                if (ring_on) {
                    const float c = ring_carrier(&L->ring_ph, &L->ring_g, ring_hz, 1.0f);
                    const float mix = p_rmix * (1.0f / 127.0f);
                    const float wl = l * c, wr = r * c;
                    l = mix >= 1.0f ? wl : l + (wl - l) * mix;
                    r = mix >= 1.0f ? wr : r + (wr - r) * mix;
                }
                {
                    /* the pitch shifter (it replaced the FM operator): blend the two heads'
                     * output in by ps_mix, then fade the whole stage in by ps_g.  At ps_g 0
                     * the output is discarded, so only the line is advanced (keepalive). */
                    if (L->ps_g > 0.0f) {
                        float wl = l + ps_mix * (pitch_step(&L->psl, l, ps_ratio) - l);
                        float wr = r + ps_mix * (pitch_step(&L->psr, r, ps_ratio) - r);
                        l = l + L->ps_g * (wl - l);
                        r = r + L->ps_g * (wr - r);
                    } else {
                        pitch_keepalive(&L->psl, l, ps_ratio);
                        pitch_keepalive(&L->psr, r, ps_ratio);
                    }
                }
                if (shift_on) {
                    l = freqshift_step(&L->sh_l, l, sh_hz, sh_lvl);
                    r = freqshift_step(&L->sh_r, r, sh_hz, sh_lvl);
                }
                if (comb_on) {
                    l = fx_comb(&L->cb_l, l, combms, 0.75f, combs);
                    r = fx_comb(&L->cb_r, r, combms, 0.75f, combs);
                }
                if (dly_on) {
                    dly_step(&L->dly, l, r, tl, tr, p_det * (1.0f / 127.0f),
                             p_lfb * (0.95f / 127.0f), p_rfb * (0.95f / 127.0f),
                             p_dmx * (1.0f / 127.0f), &l, &r);
                }
                if (width_on) fx_width(&l, &r, p_width * (1.0f / 127.0f));

                acc_l[i] = l;
                acc_r[i] = r;
            }
        }

        {   /* how much energy the chain still holds (post-FX acc, pre-mixer) */
            float pk = 0.0f;
            for (i = 0; i < frames; i++) {
                float a = fabsf(acc_l[i]); if (a > pk) pk = a;
                a = fabsf(acc_r[i]);       if (a > pk) pk = a;
            }
            L->tail = pk;
        }

        /* the mixer: LEVEL is a 0..100 % slider on Synthdrums' 1.4x law; the matrix's
         * block-level contributions (the sounding-voice mean, like every other block-level
         * destination) ride on top of the knobs.  The 1.1 path then contains the layer before
         * it reaches the bus (mix_limit / MIX_HEAD above); mix_old is 1.0.0's sum, unchanged. */
        {
            /* A fader at zero is silence, whatever the matrix adds on top of it.  LEVEL rides
             * the knob (sv = src*amt*50 -> +-50 -> +-0.5 here), so an LFO on LEVEL or the pad's
             * Y bound to it used to lift a fully-closed fader back into the mix the moment the
             * source swung positive.  Any non-zero fader still takes the modulation exactly as
             * before -- only the closed fader is gated. */
            const float knob = e->mix_vol[L - e->L] * 0.01f;
            const float vol = knob <= 0.0f ? 0.0f
                              : clampf(knob + bm[DST_LVL - DST_BLK0] * (1.0f / 100.0f),
                                       0.0f, 1.0f);
            const float panv = clampf(e->mix_pan[L - e->L] + bm[DST_PAN - DST_BLK0],
                                      -100.0f, 100.0f);
            /* equal power over the whole travel: theta 0..pi/2 with centre at pi/4 (both
             * 0.707).  The old +0.25 offset put "centre" at pi/8 -- L 0.924 vs R 0.383, an
             * 8 dB left bias on every patch (found by the matrix probe's WIDTH check). */
            const float theta = (panv / 200.0f + 0.5f) * ((float)PI * 0.5f);
            const float pan_l = cosf(theta), pan_r = sinf(theta);
            const float gain = 1.4f * vol;
            const int old_mix = e->mix_old;
            for (i = 0; i < frames; i++) {
                float l = acc_l[i] * gain * pan_l;
                float r = acc_r[i] * gain * pan_r;
                if (!old_mix) {                    /* ride to the knee, then contain the layer */
                    /* STORM (lim_sat): 0..1 morphs the limiter character -- 0 = the 1.1.18+
                     * peak-ride (clean), 1 = the pre-1.1.18 overdriven tanh (ride bypassed,
                     * knee at its old value), which reproduces the old curve exactly. */
                    const float storm = e->lim_sat * (1.0f / 127.0f);
                    const float knee = MIX_KNEE + (MIX_KNEE_OLD - MIX_KNEE) * storm;
                    float pk = fabsf(l), pr = fabsf(r);
                    if (pr > pk) pk = pr;
                    if (pk > L->lpenv) L->lpenv = pk;
                    else L->lpenv += (pk - L->lpenv) * LIM_ENV_REL;
                    {
                        float gt = L->lpenv > knee ? knee / L->lpenv : 1.0f;
                        L->lg += (gt - L->lg) * (gt < L->lg ? LIM_G_ATK : LIM_G_REL);
                    }
                    const float g = L->lg + (1.0f - L->lg) * storm;   /* ride fades out */
                    l *= g;
                    r *= g;
                    l = mix_limit(l, knee) * MIX_HEAD;
                    r = mix_limit(r, knee) * MIX_HEAD;
                }
                if (add) {
                    bus[2 * i] += l;
                    bus[2 * i + 1] += r;
                } else {
                    bus[2 * i] = l;
                    bus[2 * i + 1] = r;
                }
            }
        }
    } else {
        L->tail = 0.0f;
        if (!add)
            for (i = 0; i < frames; i++) { bus[2 * i] = 0.0f; bus[2 * i + 1] = 0.0f; }
    }
}

/* ------------------------------------------------------------------ voices, MIDI */

static void voice_on(engine_t *e, layer_t *L, int note, int vel, int fallback);

/* mono: the held-note stack with last-note priority.  Re-pressing a held note moves it
 * back to the top, so the note you just played is always the one that sounds. */
static void stack_push(layer_t *L, int note)
{
    for (int i = 0; i < L->nstack; i++)
        if (L->stack[i] == note) {
            memmove(L->stack + i, L->stack + i + 1, (size_t)(L->nstack - i - 1) * sizeof(int));
            L->nstack--;
            break;
        }
    if (L->nstack >= NSTACK) {          /* full: drop the oldest held note */
        memmove(L->stack, L->stack + 1, (size_t)(NSTACK - 1) * sizeof(int));
        L->nstack--;
    }
    L->stack[L->nstack++] = note;
}

/* 1 when the note was on the stack (and has just been taken off it). */
static int stack_drop(layer_t *L, int note)
{
    for (int i = 0; i < L->nstack; i++)
        if (L->stack[i] == note) {
            memmove(L->stack + i, L->stack + i + 1, (size_t)(L->nstack - i - 1) * sizeof(int));
            L->nstack--;
            return 1;
        }
    return 0;
}

/* The voice is free: its AMP envelope has finished, so nothing is audible and the voice may
 * be handed to a new note.  Deliberately only env 1 -- GAIAXXL's `active` is the same test
 * on its amp envelope.  (render_voices()'s own "is this voice sounding" test also looks at
 * s2/s3, because those two still drive the FX chain; a voice whose amp is done but whose
 * filter envelope is still decaying outputs silence, so for ALLOCATION it is free.)
 * `gate` is the other half of the pair: gate = key down, voice_free = not sounding. */
static inline int voice_free(const voice_t *v) { return v->stage == ST_OFF; }

/* Put a voice into release: detach it from its key (gate) AND release env 1 plus the two
 * auxiliary envelopes.  Releasing only env 1 (the old behaviour) left s2/s3 parked at ST_SUS,
 * and render_voices() treats a voice as sounding while ANY of the three is live -- so after
 * the first note every voice and every layer's FX chain rendered for ever, at a sustain level
 * that only the denormal plateau eventually hid.  That was the idle CPU climbing from ~12 % to
 * >35 % after playing. */
static inline void voice_release(voice_t *v)
{
    v->gate = 0;
    if (v->stage != ST_OFF) v->stage = ST_REL;
    if (v->s2 != ST_OFF) v->s2 = ST_REL;
    if (v->s3 != ST_OFF) v->s3 = ST_REL;
}

static void voice_off(engine_t *e, layer_t *L, int note)
{
    if (L->mono) {
        /* one voice: letting go of the top note falls back to the note still held (a legato
         * pitch move -- see voice_on); letting go of the last one releases the voice.
         * Letting go of a note that is not on top changes nothing. */
        int was_top = L->nstack > 0 && L->stack[L->nstack - 1] == note;
        if (stack_drop(L, note) && was_top) {
            if (L->nstack > 0) voice_on(e, L, L->stack[L->nstack - 1], L->v[0].amp, 1);
            else voice_release(&L->v[0]);
        }
        return;
    }
    /* A voice whose key is already up has been detached from MIDI: a duplicate or stale
     * note-off must not re-release it (and must not touch the voice that replaced it). */
    for (int i = 0; i < NVOICES; i++)
        if (L->v[i].gate && L->v[i].note == note) voice_release(&L->v[i]);
}

static double note_hz(int note) { return 440.0 * pow(2.0, (note - 69) / 12.0); }

/* Where this note's voice starts and whether it glides there: the portamento block, shared
 * by the normal entry path and by mono legato so both obey the same pitch rules. */
static void voice_pitch(layer_t *L, voice_t *v, int note)
{
    if (L->port > 0 && L->last_note >= 0 && L->last_note != note) {
        v->g_f0 = (float)note_hz(L->last_note);
        v->g_f1 = (float)note_hz(note);
        v->g_t = 0.0f;
        v->g_len = (float)glide_s(L->port);
        v->glide_on = 1;
        v->inc = v->g_f0 / (double)SR;
    } else {
        v->g_f0 = v->g_f1 = (float)note_hz(note);
        v->g_t = 1.0f;
        v->glide_on = 0;
        v->inc = note_hz(note) / (double)SR;
    }
    L->last_note = note;
}

/* `fallback` = 1 when this is voice_off()'s mono fallback (letting go of the top note and
 * returning to the one still held).  That path deliberately RE-ARTICULATES the held note --
 * tools/voice_probe.c asserts it, and voice_off()'s own comment documents it -- so it skips
 * legato and starts the envelopes from zero.  A new key pressed while another is held is the
 * other case: legato (GAIAXXL), pitch only. */
static void voice_on(engine_t *e, layer_t *L, int note, int vel, int fallback)
{
    voice_t *v = NULL;
    int was_silent = 1, was_free;
    for (int i = 0; i < NVOICES; i++)            /* the layer's DELAY re-arms from silence only */
        if (L->v[i].stage != ST_OFF) { was_silent = 0; break; }
    if (L->mono) {
        /* MONO: voice 0 and only voice 0, last-note priority; any other voice is a poly
         * leftover and is put into release.  While a key is still down, a NEW key is LEGATO:
         * it moves the pitch and leaves the envelopes running.  Restarting the amp envelope
         * here instead hard-cut a sustaining note to silence in one sample -- the loud click
         * on every note of a trill. */
        int legato = !fallback && L->nstack > 0 && L->v[0].gate;
        stack_push(L, note);
        for (int i = 1; i < NVOICES; i++)
            if (L->v[i].stage != ST_OFF) voice_release(&L->v[i]);
        v = &L->v[0];
        if (legato) {
            v->note = note;
            v->gate = 1;
            voice_pitch(L, v, note);
            return;
        }
    } else {
        for (int i = 0; i < NVOICES; i++)        /* restrike: this key's voice is still sounding */
            if (!voice_free(&L->v[i]) && L->v[i].note == note) { v = &L->v[i]; break; }
        if (!v) for (int i = 0; i < NVOICES; i++)        /* then a free voice */
            if (voice_free(&L->v[i])) { v = &L->v[i]; break; }
        if (!v) {   /* every voice is busy: steal the OLDEST released one, else the oldest.
                     * The old code seeded its search from &v[0] and compared e1, which
                     * could land on any voice -- including a loud one mid-release. */
            voice_t *best = NULL;
            for (int i = 0; i < NVOICES; i++)
                if (!L->v[i].gate && (!best || L->v[i].seq < best->seq)) best = &L->v[i];
            if (!best) for (int i = 0; i < NVOICES; i++)
                if (!best || L->v[i].seq < best->seq) best = &L->v[i];
            v = best;
        }
    }
    was_free = voice_free(v);
    v->note = note;
    v->gate = 1;
    v->amp = vel;
    if (was_free || fallback) v->ampf = (float)vel;   /* silent (e1 == 0) or re-articulating:
                                                      * snap, there is no level to step */
    v->stage = ST_ATT;
    v->s2 = ST_ATT;
    v->s3 = ST_ATT;
    /* Only a voice that was already silent starts its envelopes at zero -- or the mono
     * fallback, which is documented to re-articulate (see the header).  A voice reused
     * mid-release keeps its level, so the output cannot step in one sample: that step was
     * what cut the previous note's tail dead.  (For a silent voice this is a no-op either
     * way; it only matters for a voice whose amp was done but whose filter envelope was
     * still running.) */
    if (was_free || fallback) { v->e1 = v->e2 = v->e3 = 0.0f; }
    v->seq = ++e->seq;

    voice_pitch(L, v, note);
    for (int i = 0; i < NLFO; i++) {             /* this note's LFO DELAY starts now */
        float d = (float)delay_s(L->lfo[i].delay);
        v->lfo_dl[i] = d;
        if (was_silent) L->lfo_dl[i] = d;        /* the layer's waits for the first note only:
                                                 * a chord's extra notes must not duck the
                                                 * block-level modulation all over again */
        if (L->lfo[i].retrig) {                  /* retrig: start this note's LFOs at phase 0 */
            v->lfo_ph[i] = 0.0f;
            v->lfo_hold[i] = nextrand(&v->rnd);
            L->lfo_ph[i] = 0.0f;                 /* ...and the LAYER's, which the block-level
                                                 * destinations and the mixer read */
            L->lfo_hold[i] = nextrand(&L->lfo_rnd);
        }
    }
    /* retrig off: neither phase is touched anywhere, so a held chord keeps every modulated
     * destination running smoothly -- the 1.0 note "sometimes even when no retrig switch is
     * on, a mod destination will behave like it is" was the block-level mean jumping as
     * voices joined and left it, not a hidden reset. */
    L->last_note = note;
}

/* ------------------------------------------------------------------ rendering */

static void eng_render(void *inst, int16_t *out, int frames)
{
    engine_t *e = (engine_t *)inst;
    float buf[256];               /* 128 frames x stereo */
    int i, l;
    if (!out || frames <= 0 || frames > 128) return;
    ns_flush_denormals();         /* per-thread: see the comment on the helper */
    pthread_mutex_lock(&e->mu);
    for (i = 0; i < 2 * frames; i++) buf[i] = 0.0f;
    for (l = 0; l < NLAYERS; l++)
        render_layer(e, &e->L[l], buf, frames, l > 0);

    /* the master EQ (Synthdrums v1.1.0 synth.c verbatim, incl. the soft clip): three bands
     * on the summed bus, coefficients once per block, each band skipped entirely at gain 0 */
    {
        /* the master strip: the knobs plus any layer matrix (DST M VOL / M PAN); the layers'
         * block means are summed, equal power like the layer mixer, 1.414 so the centre
         * position is unity gain.  A master at zero is silence, whatever M VOL adds on top of
         * it -- the same gate the layer faders take; any non-zero knob still takes the
         * modulation exactly as before. */
        const float mknb = clampf(e->mvol * (1.0f / 100.0f), 0.0f, 1.0f);
        float mv01 = mknb, mpan = e->mpan;
        float mtheta, mgl, mgr;
        for (l = 0; l < NLAYERS; l++) {
            if (mknb > 0.0f)
                mv01 = clampf(mv01 + e->L[l].blk[DST_MVOL - DST_BLK0] * (1.0f / 100.0f), 0.0f, 1.0f);
            mpan = clampf(mpan + e->L[l].blk[DST_MPAN - DST_BLK0], -100.0f, 100.0f);
        }
        mtheta = (mpan / 200.0f + 0.5f) * ((float)PI * 0.5f);
        mgl = 1.41421f * mv01 * cosf(mtheta);
        mgr = 1.41421f * mv01 * sinf(mtheta);
        const int gf[3] = { e->meq_v[1], e->meq_v[4], e->meq_v[7] };
        for (l = 0; l < 3; l++) {
            if (gf[l] == 0) {
                e->meq_skip[l] = 1;
                biq_reset(&e->meq_l[l]);
                biq_reset(&e->meq_r[l]);
                continue;
            }
            e->meq_skip[l] = 0;
            if (l == 0)
                biq_shelf(&e->meq_l[0], (float)eq_freq127(e->meq_v[0]),
                          gf[l] * (18.0f / 63.0f), eq_q127(e->meq_v[2]), 1);
            else if (l == 1)
                biq_peak(&e->meq_l[1], (float)eq_freq127(e->meq_v[3]),
                         gf[l] * (18.0f / 63.0f), eq_q127(e->meq_v[5]));
            else
                biq_shelf(&e->meq_l[2], (float)eq_freq127(e->meq_v[6]),
                          gf[l] * (18.0f / 63.0f), eq_q127(e->meq_v[8]), 0);
            e->meq_r[l] = e->meq_l[l];
        }
        for (i = 0; i < frames; i++) {
            float xl = buf[2 * i], xr = buf[2 * i + 1];
            for (l = 0; l < 3; l++) {
                if (e->meq_skip[l]) continue;
                xl = biq_step(&e->meq_l[l], xl);
                xr = biq_step(&e->meq_r[l], xr);
            }
            xl = xl * mgl;                                       /* the master strip */
            xr = xr * mgr;
            if (e->mix_old) {                                    /* 1.0.0's clip, unchanged */
                xl = xl / (1.0f + fabsf(xl));                    /* the master soft clip */
                xr = xr / (1.0f + fabsf(xr));
                if (xl > 1.0f) xl = 1.0f; else if (xl < -1.0f) xl = -1.0f;
                if (xr > 1.0f) xr = 1.0f; else if (xr < -1.0f) xr = -1.0f;
            } else {
                /* the same peak-ride as the layer mixer, at the master's ceiling;
                 * STORM morphs it back to the pre-1.1.18 master (no ride, knee 0.80) */
                const float storm = e->lim_sat * (1.0f / 127.0f);
                const float mknee = MIX_CEIL + (MIX_CEIL_OLD - MIX_CEIL) * storm;
                float pk = fabsf(xl), pr = fabsf(xr);
                if (pr > pk) pk = pr;
                if (pk > e->mpenv) e->mpenv = pk;
                else e->mpenv += (pk - e->mpenv) * LIM_ENV_REL;
                {
                    float gt = e->mpenv > mknee ? mknee / e->mpenv : 1.0f;
                    e->mg += (gt - e->mg) * (gt < e->mg ? LIM_G_ATK : LIM_G_REL);
                }
                const float mg2 = e->mg + (1.0f - e->mg) * storm;
                xl *= mg2;
                xr *= mg2;
                xl = mix_limit(xl, mknee);                        /* linear below the knee,
                                                                 * then a smooth ceiling */
                xr = mix_limit(xr, mknee);
            }
            out[2 * i] = (int16_t)lrintf(xl * 32767.0f);
            out[2 * i + 1] = (int16_t)lrintf(xr * 32767.0f);
        }
    }
    pthread_mutex_unlock(&e->mu);
}

/* --------------------------------------------------------- parameters, state */

/* "l2_"/"l3_" -> its layer; everything else (incl. "lfo1_...") is layer 1 */
static void split_key(const char *key, const char **base, int *li)
{
    *li = 0;
    *base = key;
    if (!strncmp(key, "l2_", 3)) { *li = 1; *base = key + 3; }
    else if (!strncmp(key, "l3_", 3)) { *li = 2; *base = key + 3; }
}

/* Put one layer's parameters back to the shipped defaults (the INIT button), keeping the
 * loaded noisetable file (the wave the user picked survives an init). */
static void layer_reset(layer_t *L, engine_t *e);

/* the COPY / PASTE buttons: one shared clipboard of a whole layer's parameters (the key
 * list build_layer() writes, defined with it next to build_state below) */
static void layer_copy(engine_t *e, int li);
static void layer_paste(engine_t *e, int li);

/* set one key/value under the mutex (the wrapper's set_param and the chunk restore both
 * land here); returns 1 when the key was understood */
static int set_key(engine_t *e, const char *key, const char *val)
{
    const char *k;
    int li, i;
    layer_t *L;
    int n = (int)lround(atof(val));

    if (!strcmp(key, "lfo_bpm")) {             /* HAS_LFO_BPM: the host's tempo */
        double b = atof(val);
        if (b >= 20.0 && b <= 400.0) e->bpm = b;
        return 1;
    }
    if (!strcmp(key, "layer")) {               /* which page the screen shows (no DSP) */
        e->page = clampi(n, 0, NLAYERS - 1);
        return 1;
    }
    if (!strncmp(key, "mix_vol", 7) && key[7] >= '1' && key[7] <= '3' && key[8] == 0) {
        e->mix_vol[key[7] - '1'] = clampi(n, 0, 100);
        return 1;
    }
    if (!strncmp(key, "mix_pan", 7) && key[7] >= '1' && key[7] <= '3' && key[8] == 0) {
        e->mix_pan[key[7] - '1'] = clampi(n, -100, 100);
        return 1;
    }
    if (!strcmp(key, "master_vol")) { e->mvol = clampf((float)n, 0, 100); return 1; }
    if (!strcmp(key, "master_pan")) { e->mpan = clampf((float)n, -100, 100); return 1; }
    if (!strcmp(key, "mix_old")) { e->mix_old = clampi(n, 0, 1); return 1; }
    if (!strcmp(key, "lim_sat")) { e->lim_sat = clampf((float)n, 0, 127); return 1; }
    if (!strcmp(key, "xy_reset")) {          /* the X/Y page's RESET button (momentary): send
                                              * both bits so the screen's two readouts follow */
        if (n) {
            e->xy_x = 0.0f;
            e->xy_y = 0.0f;
            __atomic_fetch_or(&e->xy_changed, 3u, __ATOMIC_RELEASE);
        }
        return 1;
    }
    /* the X/Y pad: continuous, so the float is used (a host nudge and the pad both land
     * anywhere), clamped to the pad's own -5..+5 that pad/grid.png is drawn for */
    if (!strcmp(key, "x")) { e->xy_x = clampf((float)atof(val), -5.0f, 5.0f); return 1; }
    if (!strcmp(key, "y")) { e->xy_y = clampf((float)atof(val), -5.0f, 5.0f); return 1; }
    if (!strncmp(key, "meq_", 4)) {
        static const char *const MK[9] = { "hi_freq", "hi_gain", "hi_q", "mid_freq", "mid_gain",
                                           "mid_q", "lo_freq", "lo_gain", "lo_q" };
        for (i = 0; i < 9; i++)
            if (!strcmp(key + 4, MK[i])) {
                e->meq_v[i] = (i % 3 == 1) ? clampi(n, -63, 63) : clampi(n, 0, 127);
                return 1;
            }
        return 0;
    }

    split_key(key, &k, &li);
    L = &e->L[li];

    if (!strcmp(k, "wt_pos")) L->pos = clampi(n, 0, 100);
    else if (!strcmp(k, "wt_sel")) {
        if (n > e->nfiles) scan_files(e);      /* past the end: pick up newly added files */
        L->sel = clampi(n, 0, e->nfiles);
        apply_sel(e, li);
    }
    else if (!strcmp(k, "fold_l")) L->fold_l = clampi(n, 0, 100);
    else if (!strcmp(k, "sym_l")) L->sym_l = clampi(n, -100, 100);
    else if (!strcmp(k, "fold_r")) L->fold_r = clampi(n, 0, 100);
    else if (!strcmp(k, "sym_r")) L->sym_r = clampi(n, -100, 100);
    else if (!strcmp(k, "str_l")) L->str_l = clampi(n, 0, 100);
    else if (!strcmp(k, "ssym_l")) L->ssym_l = clampi(n, -100, 100);
    else if (!strcmp(k, "str_r")) L->str_r = clampi(n, 0, 100);
    else if (!strcmp(k, "ssym_r")) L->ssym_r = clampi(n, -100, 100);
    else if (!strcmp(k, "port")) L->port = clampi(n, 0, 100);
    else if (!strcmp(k, "e_att")) L->e[0][0] = clampi(n, 0, 100);
    else if (!strcmp(k, "e_dec")) L->e[0][1] = clampi(n, 0, 100);
    else if (!strcmp(k, "e_sus")) L->e[0][2] = clampi(n, 0, 100);
    else if (!strcmp(k, "e_rel")) L->e[0][3] = clampi(n, 0, 100);
    else if (!strcmp(k, "e2_att")) L->e[1][0] = clampi(n, 0, 100);
    else if (!strcmp(k, "e2_dec")) L->e[1][1] = clampi(n, 0, 100);
    else if (!strcmp(k, "e2_sus")) L->e[1][2] = clampi(n, 0, 100);
    else if (!strcmp(k, "e2_rel")) L->e[1][3] = clampi(n, 0, 100);
    else if (!strcmp(k, "e3_att")) L->e[2][0] = clampi(n, 0, 100);
    else if (!strcmp(k, "e3_dec")) L->e[2][1] = clampi(n, 0, 100);
    else if (!strcmp(k, "e3_sus")) L->e[2][2] = clampi(n, 0, 100);
    else if (!strcmp(k, "e3_rel")) L->e[2][3] = clampi(n, 0, 100);
    else if (!strcmp(k, "flt_mode")) L->flt_mode = clampi(n, 0, 4);
    else if (!strcmp(k, "flt_cut")) L->cut = clampi(n, 0, 100);
    else if (!strcmp(k, "flt_res")) L->res = clampi(n, 0, 100);
    else if (!strcmp(k, "flt_mode2")) L->flt_mode2 = clampi(n, 0, 4);
    else if (!strcmp(k, "flt_cut2")) L->cut2 = clampi(n, 0, 100);
    else if (!strcmp(k, "flt_res2")) L->res2 = clampi(n, 0, 100);
    else if (!strcmp(k, "env2_amt")) L->env2_amt = clampi(n, -100, 100);
    else if (!strcmp(k, "eq_lo_f")) L->eq[0] = clampi(n, 0, 127);
    else if (!strcmp(k, "eq_lo_g")) L->eq[1] = clampi(n, -63, 63);
    else if (!strcmp(k, "eq_mid_f")) L->eq[2] = clampi(n, 0, 127);
    else if (!strcmp(k, "eq_mid_g")) L->eq[3] = clampi(n, -63, 63);
    else if (!strcmp(k, "eq_mid_q")) L->eq[4] = clampi(n, 0, 127);
    else if (!strcmp(k, "eq_hi_f")) L->eq[5] = clampi(n, 0, 127);
    else if (!strcmp(k, "eq_hi_g")) L->eq[6] = clampi(n, -63, 63);
    else if (!strcmp(k, "ch")) L->chan = clampi(n, 0, 16);
    else if (!strcmp(k, "init")) {
        if (n > 0) {                    /* the INIT button: reset the whole layer */
            layer_reset(L, e);
            apply_sel(e, li);
        }
        return 1;
    }
    else if (!strcmp(k, "copy")) {
        if (n > 0) layer_copy(e, li);   /* COPY LAYER: this layer's parameters -> clipboard */
        return 1;
    }
    else if (!strcmp(k, "paste")) {
        if (n > 0) layer_paste(e, li);  /* PASTE: the clipboard -> whichever layer shows */
        return 1;
    }
    else if (!strcmp(k, "mono")) {
        /* the MONO switch: one voice, last-note priority.  Flipping it either way drops the
         * held notes -- a poly chord means nothing in mono, a mono stack nothing in poly --
         * and puts the sounding voices into release rather than cutting them dead. */
        int on = clampi(n, 0, 1);
        if (on != L->mono) {
            L->mono = on;
            L->nstack = 0;
            for (int i = 0; i < NVOICES; i++)
                voice_release(&L->v[i]);
        }
        return 1;
    }
    else if (k[0] == 'l' && k[1] == 'f' && k[2] == 'o' && k[3] >= '1' && k[3] <= '4' && k[4] == '_') {
        lfo_t *f = &L->lfo[k[3] - '1'];
        const char *p = k + 5;
        if (!strcmp(p, "rate")) f->rate = clampi(n, 0, 100);
        else if (!strcmp(p, "depth")) f->depth = clampi(n, 0, 100);
        else if (!strcmp(p, "offset")) f->off = clampi(n, -100, 100);
        else if (!strcmp(p, "delay")) f->delay = clampi(n, 0, 100);
        else if (!strcmp(p, "shape")) f->shape = clampi(n, 0, 6);
        else if (!strcmp(p, "sync")) f->sync = clampi(n, 0, 1);
        else if (!strcmp(p, "retrig")) f->retrig = clampi(n, 0, 1);
        else if (!strcmp(p, "div")) f->div = clampi(n, 0, 16);
        else return 0;
    }
    else if (!strcmp(k, "dist_drive")) L->dist_drive = clampi(n, 0, 127);
    else if (!strcmp(k, "dist_tone")) L->dist_tone = clampi(n, 0, 127);
    else if (!strcmp(k, "dist_mix")) L->dist_mix = clampi(n, 0, 127);
    else if (!strcmp(k, "crush")) L->crush = clampi(n, 0, 127);
    else if (!strcmp(k, "crush_mix")) L->crush_mix = clampi(n, 0, 127);
    else if (!strcmp(k, "ring")) L->ring = clampi(n, 0, 127);
    else if (!strcmp(k, "ring_mix")) L->ring_mix = clampi(n, 0, 127);
    else if (!strcmp(k, "fm")) L->fm = clampi(n, -24, 24);   /* the pitch shifter's semitones */
    else if (!strcmp(k, "fm_mix")) L->fm_mix = clampi(n, 0, 127);
    else if (!strcmp(k, "comb")) L->comb = clampi(n, 0, 127);
    else if (!strcmp(k, "comb_mix")) L->comb_mix = clampi(n, 0, 127);
    else if (!strcmp(k, "shift")) L->shift = clampi(n, -100, 100);
    else if (!strcmp(k, "shift_lvl")) L->shift_lvl = clampi(n, 0, 127);
    else if (!strcmp(k, "d_detune")) L->d_detune = clampi(n, 0, 127);
    else if (!strcmp(k, "d_l")) L->d_l = clampi(n, 0, 127);
    else if (!strcmp(k, "d_r")) L->d_r = clampi(n, 0, 127);
    else if (!strcmp(k, "d_l_fb")) L->d_l_fb = clampi(n, 0, 127);
    else if (!strcmp(k, "d_r_fb")) L->d_r_fb = clampi(n, 0, 127);
    else if (!strcmp(k, "d_mix")) L->d_mix = clampi(n, 0, 127);
    else if (!strcmp(k, "d_sync_l")) L->d_sync_l = clampi(n, 0, 1);
    else if (!strcmp(k, "d_sync_r")) L->d_sync_r = clampi(n, 0, 1);
    else if (!strcmp(k, "width")) L->width = clampi(n, 0, 127);
    else if (k[0] == 'm' && k[1] == 'x' && k[2] == 's') {
        int slot = atoi(k + 3);
        if (slot >= 1 && slot <= NSLOT) { L->slot_src[slot - 1] = clampi(n, 0, NSRC - 1); return 1; }
        return 0;
    }
    else if (k[0] == 'm' && k[1] == 'x' && k[2] == 'd') {
        int slot = atoi(k + 3);
        if (slot >= 1 && slot <= NSLOT) { L->slot_dst[slot - 1] = clampi(n, 0, NDST - 1); return 1; }
        return 0;
    }
    else if (k[0] == 'm' && k[1] == 'x' && k[2] == 'a') {
        int slot = atoi(k + 3);
        if (slot >= 1 && slot <= NSLOT) { L->slot_amt[slot - 1] = clampi(n, -100, 100); return 1; }
        return 0;
    }
    /* wave / wave2 / wave3: which noisetable FILE each layer has, by NAME.  saveExtraState()
     * writes these (the folder may sort differently on another machine) but only restore_state()
     * ever read them, so the SDK's chunk restore -- which comes through here -- silently dropped
     * them and a reloaded patch fell back to the index in lN_wt_sel.  Same resolution as
     * restore_state: find the file by name, else the default bank. */
    else if (!strcmp(k, "wave") || !strcmp(k, "wave2") || !strcmp(k, "wave3")) {
        int l = k[4] == '2' ? 1 : k[4] == '3' ? 2 : 0;   /* these keys are NOT layer-prefixed */
        layer_t *WL = &e->L[l];
        int idx = 0;
        if (val[0]) {
            if (e->nfiles <= 0) scan_files(e);
            for (int i = 0; i < e->nfiles; i++)
                if (!strcasecmp(e->files[i].name, val)) { idx = i + 1; break; }
            if (!idx) snprintf(WL->status, sizeof WL->status, "missing: %s", val);
        }
        WL->sel = 0;
        if (idx > 0) { WL->sel = idx; apply_sel(e, l); }
        else apply_sel(e, l);
        return 1;
    }
    else return 0;
    return 1;
}

/* Put one layer's parameters back to the shipped defaults (the INIT button), keeping the
 * loaded noisetable file (the wave the user picked survives an init). */
static void layer_reset(layer_t *L, engine_t *e)
{
    int i;
    memset(&L->v, 0, sizeof L->v);
    for (i = 0; i < NVOICES; i++) L->v[i].note = -1;
    L->mono = 0;                /* back to POLY with nothing held */
    L->nstack = 0;
    memset(L->lfo_ph, 0, sizeof L->lfo_ph);      /* and the layer's LFOs back to phase 0 */
    memset(L->lfo_hold, 0, sizeof L->lfo_hold);
    memset(L->lfo_dl, 0, sizeof L->lfo_dl);      /* with no DELAY waiting */
    L->lfo_rnd = 0;
    L->ps_g = 0.0f;                              /* the pitch shifter back to fully dry */
    L->fx_parked = 0;
    memset(&L->psl, 0, sizeof L->psl);
    memset(&L->psr, 0, sizeof L->psr);
    memset(L->dist_zl, 0, sizeof L->dist_zl);
    memset(L->dist_zr, 0, sizeof L->dist_zr);
    L->pos = 0;
    L->fold_l = L->fold_r = 0;
    L->sym_l = L->sym_r = 0;
    L->str_l = L->str_r = 50;
    L->tail = 0.0f;
    L->lpenv = 0.0f;
    L->lg = 1.0f;                   /* the layer limiter starts at unity gain */
    L->ssym_l = L->ssym_r = 0;
    L->port = 0;
    L->e[0][0] = 5;  L->e[0][1] = 40; L->e[0][2] = 100; L->e[0][3] = 40;
    L->e[1][0] = 10; L->e[1][1] = 50; L->e[1][2] = 0;   L->e[1][3] = 50;
    L->e[2][0] = 10; L->e[2][1] = 40; L->e[2][2] = 0;   L->e[2][3] = 40;
    L->flt_mode = 0; L->cut = 100; L->res = 0;
    L->flt_mode2 = 0; L->cut2 = 100; L->res2 = 0;
    L->env2_amt = 0;
    L->eq[0] = 27; L->eq[1] = 0; L->eq[2] = 64; L->eq[3] = 0;
    L->eq[4] = 64; L->eq[5] = 80; L->eq[6] = 0;
    for (i = 0; i < NLFO; i++) {
        L->lfo[i].rate = 50;
        L->lfo[i].depth = 100;  /* 100: the shipped LFOs are live (the 1.0 round-2 note);
                                 * nothing is routed to them by default, so the default
                                 * bank still plays unchanged */
        L->lfo[i].off = 0;
        L->lfo[i].delay = 0;
        L->lfo[i].shape = 0;
        L->lfo[i].sync = 0;
        L->lfo[i].retrig = 1;
        L->lfo[i].div = 6;      /* "1/4" in DIV_OPT's order (bars first) */
    }
    L->chan = 16;               /* Omni: the option list's last entry */
    for (i = 0; i < NSLOT; i++) {
        L->slot_src[i] = 0;     /* LFO 1 */
        L->slot_dst[i] = 0;     /* NOISE POS */
        L->slot_amt[i] = 0;
    }
    for (i = 0; i < NBLK; i++) L->blk[i] = 0.0f;
    L->dist_drive = 0; L->dist_tone = 127;
    L->dist_mix = 127;          /* full wet: the shaper alone, exactly as it always was */
    L->crush = 0; L->crush_mix = 127;    /* full wet like dist_mix: with crush at 0 the
                                          * stage is bypassed anyway, so raising CRUSH then
                                          * gives the full effect immediately (and the knob's
                                          * declared default matches the engine) */
    L->ring = 0; L->ring_mix = 0;
    L->fm = 0; L->fm_mix = 127;    /* the pitch shifter: 0 semitones, fully wet */
    L->comb = 0; L->comb_mix = 0;
    L->shift = 0; L->shift_lvl = 0;
    L->d_detune = 64; L->d_l = 64; L->d_r = 64;
    L->d_l_fb = 64; L->d_r_fb = 64; L->d_mix = 0;
    L->d_sync_l = 0; L->d_sync_r = 0;
    L->width = 0;
    (void)e;
}

/* read one key under the mutex: the value, or for a dynamic parameter's "<key>_display",
 * the formatted readout text.  Every parameter must answer -- the wrapper's value comes here. */

static int put(char *buf, int buf_len, const char *s)
{
    if (buf_len <= 0) return 0;
    fit_text(s, buf, buf_len);
    return (int)strlen(buf);
}

static void putf(char *buf, int buf_len, const char *fmt, ...)
{
    va_list ap;
    char t[TEXT_N];
    va_start(ap, fmt);
    vsnprintf(t, sizeof t, fmt, ap);
    put(buf, buf_len, t);
    va_end(ap);
}

static void env_time_text(const int *env, int which, char *buf, int buf_len)
{
    double t = which == 0 ? att_s(env[0]) : which == 1 ? dec_s(env[1])
             : which == 3 ? rel_s(env[3]) : 0.0;
    if (which == 2) { putf(buf, buf_len, "%d %%", env[2]); return; }
    time_text(t, buf, buf_len);
}

static void delay_time_text(const engine_t *e, const layer_t *L, int side, char *buf, int buf_len)
{
    int knob = side == 0 ? L->d_l : L->d_r;
    int sync = side == 0 ? L->d_sync_l : L->d_sync_r;
    if (sync) {
        int step = (int)(knob * 16.0 / 127.0 + 0.5);
        put(buf, buf_len, DIVS_TXT[clampi(step, 0, 16)]);
    } else {
        double ms = pow(1000.0, knob / 127.0);
        if (ms > 1000.0) ms = 1000.0;
        putf(buf, buf_len, "%.0f ms", ms);
    }
    (void)e;
}

static int get_key(engine_t *e, const char *key, char *buf, int buf_len)
{
    char num[TEXT_N], base[96];
    const layer_t *L;
    const char *k;
    int li, r = 0;
    int dyn = 0;
    size_t bl;
    int ei;    /* per envelope */
    int mi;    /* master eq band index */
    int fo;    /* per-lfo */
    int si;    /* matrix slot */

    split_key(key, &k, &li);
    L = &e->L[li];
    snprintf(base, sizeof base, "%s", k);
    bl = strlen(base);
    if (bl > 8 && !strcmp(base + bl - 8, "_display")) {
        dyn = 1;
        base[bl - 8] = 0;
    }

    if (!strcmp(base, "wt_name")) {            /* the NOISE readout (a string parameter) */
        r = put(buf, buf_len, L->status);
    } else if (!strcmp(base, "wave") || !strcmp(base, "wave2") || !strcmp(base, "wave3")) {
        /* FORK ADDITION (Noisestormsdk): the loaded noisetable's file name, read back the way
         * restore_state() writes it (by name, because the folder may sort differently on another
         * machine).  The original has no read path for these -- only build_state() writes them --
         * and the SDK adapter stores them as its extra state, so a preset keeps its noisetables.
         * Additive only: the original never asks for these keys. */
        int wl = base[4] == '2' ? 1 : base[4] == '3' ? 2 : 0;
        const layer_t *WL = &e->L[wl];
        if (WL->sel > 0 && WL->sel <= e->nfiles) r = put(buf, buf_len, e->files[WL->sel - 1].name);
        else { if (buf_len > 0) buf[0] = 0; r = 1; }
    } else if (!strcmp(base, "wt_pos")) {
        if (dyn) putf(buf, buf_len, "%d %%", L->pos);
        else putf(buf, buf_len, "%d", L->pos);
        r = 1;
    } else if (!strcmp(base, "wt_sel")) {
        if (dyn) {
            if (L->sel > 0 && L->sel <= e->nfiles)
                fit_head(e->files[L->sel - 1].name, num, sizeof num);
            else
                snprintf(num, sizeof num, "Default");
            put(buf, buf_len, num);
        } else {
            putf(buf, buf_len, "%d", L->sel);
        }
        r = 1;
    } else if (!strcmp(base, "fold_l") || !strcmp(base, "fold_r")) {
        int v = !strcmp(base, "fold_l") ? L->fold_l : L->fold_r;
        if (dyn) putf(buf, buf_len, "%.2fx", 1.0 + 7.0 * v / 100.0);   /* 1.00x .. 8.00x */
        else putf(buf, buf_len, "%d", v);
        r = 1;
    } else if (!strcmp(base, "sym_l") || !strcmp(base, "sym_r")) {
        int v = !strcmp(base, "sym_l") ? L->sym_l : L->sym_r;
        if (dyn) putf(buf, buf_len, "%+.2f", v / 100.0);
        else putf(buf, buf_len, "%d", v);
        r = 1;
    } else if (!strcmp(base, "str_l") || !strcmp(base, "str_r")) {
        int v = !strcmp(base, "str_l") ? L->str_l : L->str_r;
        if (dyn) putf(buf, buf_len, "%.2fx", str_rate(v));
        else putf(buf, buf_len, "%d", v);
        r = 1;
    } else if (!strcmp(base, "ssym_l") || !strcmp(base, "ssym_r")) {
        int v = !strcmp(base, "ssym_l") ? L->ssym_l : L->ssym_r;
        if (dyn) putf(buf, buf_len, "%+.2f", v / 100.0);
        else putf(buf, buf_len, "%d", v);
        r = 1;
    } else if (!strcmp(base, "port")) {
        if (dyn) {
            if (L->port > 0) putf(buf, buf_len, "%.0f ms", glide_s(L->port) * 1000.0);
            else put(buf, buf_len, "off");
        } else putf(buf, buf_len, "%d", L->port);
        r = 1;
    } else if (!strcmp(base, "e_att") || !strcmp(base, "e_dec") || !strcmp(base, "e_sus")
               || !strcmp(base, "e_rel")) {
        ei = base[2] == 'a' ? 0 : base[2] == 'd' ? 1 : base[2] == 's' ? 2 : 3;
        if (dyn) env_time_text(L->e[0], ei, buf, buf_len);
        else putf(buf, buf_len, "%d", L->e[0][ei]);
        r = 1;
    } else if (!strcmp(base, "e2_att") || !strcmp(base, "e2_dec") || !strcmp(base, "e2_sus")
               || !strcmp(base, "e2_rel")) {
        ei = base[3] == 'a' ? 0 : base[3] == 'd' ? 1 : base[3] == 's' ? 2 : 3;
        if (dyn) env_time_text(L->e[1], ei, buf, buf_len);
        else putf(buf, buf_len, "%d", L->e[1][ei]);
        r = 1;
    } else if (!strcmp(base, "e3_att") || !strcmp(base, "e3_dec") || !strcmp(base, "e3_sus")
               || !strcmp(base, "e3_rel")) {
        ei = base[3] == 'a' ? 0 : base[3] == 'd' ? 1 : base[3] == 's' ? 2 : 3;
        if (dyn) env_time_text(L->e[2], ei, buf, buf_len);
        else putf(buf, buf_len, "%d", L->e[2][ei]);
        r = 1;
    } else if (!strcmp(base, "flt_mode") || !strcmp(base, "flt_mode2")) {
        const int m = !strcmp(base, "flt_mode") ? L->flt_mode : L->flt_mode2;
        dyn = 0;                              /* an option param: the wrapper shows the name */
        putf(buf, buf_len, "%d", m);
        r = 1;
    } else if (!strcmp(base, "flt_cut") || !strcmp(base, "flt_cut2")) {
        int v = !strcmp(base, "flt_cut") ? L->cut : L->cut2;
        if (dyn) freq_text(cut_hz(v), num, sizeof num);
        else snprintf(num, sizeof num, "%d", v);
        r = put(buf, buf_len, num);
    } else if (!strcmp(base, "flt_res") || !strcmp(base, "flt_res2")) {
        int v = !strcmp(base, "flt_res") ? L->res : L->res2;
        if (dyn) putf(buf, buf_len, "%d %%", v);
        else putf(buf, buf_len, "%d", v);
        r = 1;
    } else if (!strcmp(base, "env2_amt")) {
        if (dyn) putf(buf, buf_len, "%+d %%", L->env2_amt);
        else putf(buf, buf_len, "%d", L->env2_amt);
        r = 1;
    } else if (!strcmp(base, "eq_lo_f") || !strcmp(base, "eq_mid_f") || !strcmp(base, "eq_hi_f")) {
        int v = !strcmp(base, "eq_lo_f") ? L->eq[0] : !strcmp(base, "eq_mid_f") ? L->eq[2] : L->eq[5];
        if (dyn) freq_text(eq_freq127(v), num, sizeof num);
        else snprintf(num, sizeof num, "%d", v);
        r = put(buf, buf_len, num);
    } else if (!strcmp(base, "eq_lo_g") || !strcmp(base, "eq_mid_g") || !strcmp(base, "eq_hi_g")) {
        int v = !strcmp(base, "eq_lo_g") ? L->eq[1] : !strcmp(base, "eq_mid_g") ? L->eq[3] : L->eq[6];
        if (dyn) putf(buf, buf_len, "%+.1f dB", v * (18.0 / 63.0));
        else putf(buf, buf_len, "%d", v);
        r = 1;
    } else if (!strcmp(base, "eq_mid_q")) {
        if (dyn) putf(buf, buf_len, "%.1f", eq_q127(L->eq[4]));
        else putf(buf, buf_len, "%d", L->eq[4]);
        r = 1;
    } else if (!strcmp(base, "ch")) {
        dyn = 0;                              /* an option param: the wrapper shows the name */
        putf(buf, buf_len, "%d", L->chan);
        r = 1;
    } else if (!strcmp(base, "init") || !strcmp(base, "copy") || !strcmp(base, "paste")) {
        dyn = 0;
        putf(buf, buf_len, "%d", 0);          /* the buttons spring back; the state is 0 */
        r = 1;
    } else if (!strcmp(base, "mono")) {
        dyn = 0;
        putf(buf, buf_len, "%d", L->mono);    /* the switch holds its own state */
        r = 1;
    } else if (base[0] == 'l' && base[1] == 'f' && base[2] == 'o' && base[3] >= '1'
               && base[3] <= '4' && base[4] == '_') {
        fo = base[3] - '1';
        {
            const lfo_t *f = &L->lfo[fo];
            const char *p = base + 5;
            if (!strcmp(p, "rate")) {
                if (dyn) freq_text(lfo_hz(e, f), num, sizeof num);
                else snprintf(num, sizeof num, "%d", f->rate);
            } else if (!strcmp(p, "depth")) {
                if (dyn) snprintf(num, sizeof num, "%d %%", f->depth);
                else snprintf(num, sizeof num, "%d", f->depth);
            } else if (!strcmp(p, "offset")) {
                if (dyn) snprintf(num, sizeof num, "%+.2f", f->off / 100.0);
                else snprintf(num, sizeof num, "%d", f->off);
            } else if (!strcmp(p, "delay")) {
                if (dyn) time_text(delay_s(f->delay), num, sizeof num);
                else snprintf(num, sizeof num, "%d", f->delay);
            } else if (!strcmp(p, "shape") || !strcmp(p, "sync") || !strcmp(p, "retrig")
                       || !strcmp(p, "div")) {
                int v = !strcmp(p, "shape") ? f->shape : !strcmp(p, "sync") ? f->sync
                      : !strcmp(p, "retrig") ? f->retrig : f->div;
                snprintf(num, sizeof num, "%d", v);   /* the wrapper shows the option's name */
            } else return 0;
            r = put(buf, buf_len, num);
        }
    } else if (base[0] == 'm' && base[1] == 'x'
               && (base[2] == 's' || base[2] == 'd' || base[2] == 'a')
               && base[3] >= '1' && base[3] <= '9' && base[4] == 0) {
        si = base[3] - '1';
        dyn = 0;
        putf(buf, buf_len, "%d", base[2] == 's' ? L->slot_src[si]
                                : base[2] == 'd' ? L->slot_dst[si] : L->slot_amt[si]);
        r = 1;
    } else if (!strcmp(base, "dist_drive")) {
        if (dyn) putf(buf, buf_len, "%.2f", L->dist_drive / 127.0);
        else putf(buf, buf_len, "%d", L->dist_drive);
        r = 1;
    } else if (!strcmp(base, "dist_tone")) {
        if (dyn) {
            if (L->dist_tone < 127)
                freq_text(200.0 * pow(80.0, L->dist_tone / 127.0), num, sizeof num);
            else
                snprintf(num, sizeof num, "off");
            r = put(buf, buf_len, num);
        } else {
            putf(buf, buf_len, "%d", L->dist_tone);
            r = 1;
        }
    } else if (!strcmp(base, "dist_mix")) {
        if (dyn) putf(buf, buf_len, "%d %%", (int)(L->dist_mix * 100.0 / 127.0));
        else putf(buf, buf_len, "%d", L->dist_mix);
        r = 1;
    } else if (!strcmp(base, "crush")) {
        if (dyn) {
            if (L->crush > 0) putf(buf, buf_len, "%d bit", 16 - (15 * L->crush) / 127);
            else put(buf, buf_len, "off");
        } else putf(buf, buf_len, "%d", L->crush);
        r = 1;
    } else if (!strcmp(base, "crush_mix")) {
        if (dyn) putf(buf, buf_len, "%d %%", (int)(L->crush_mix * 100.0 / 127.0));
        else putf(buf, buf_len, "%d", L->crush_mix);
        r = 1;
    } else if (!strcmp(base, "ring")) {
        if (dyn) {
            if (L->ring > 0) freq_text(ring_hz127(L->ring), num, sizeof num);
            else snprintf(num, sizeof num, "off");
            r = put(buf, buf_len, num);
        } else {
            putf(buf, buf_len, "%d", L->ring);
            r = 1;
        }
    } else if (!strcmp(base, "ring_mix")) {
        if (dyn) putf(buf, buf_len, "%d %%", (int)(L->ring_mix * 100.0 / 127.0));
        else putf(buf, buf_len, "%d", L->ring_mix);
        r = 1;
    } else if (!strcmp(base, "fm")) {
        /* the pitch shifter's knob: -24..+24 semitones (the key is still fm -- params.lock
         * is append-only -- but FM INDEX is long gone) */
        if (dyn) putf(buf, buf_len, "%+d st", L->fm);
        else putf(buf, buf_len, "%d", L->fm);
        r = 1;
    } else if (!strcmp(base, "fm_mix")) {
        if (dyn) putf(buf, buf_len, "%d %%", (int)(L->fm_mix * 100.0 / 127.0));
        else putf(buf, buf_len, "%d", L->fm_mix);
        r = 1;
    } else if (!strcmp(base, "comb")) {
        if (dyn) {
            if (L->comb > 0) putf(buf, buf_len, "%.2f ms", comb_ms127(L->comb));
            else put(buf, buf_len, "off");
        } else putf(buf, buf_len, "%d", L->comb);
        r = 1;
    } else if (!strcmp(base, "comb_mix")) {
        if (dyn) putf(buf, buf_len, "%d %%", (int)(L->comb_mix * 100.0 / 127.0));
        else putf(buf, buf_len, "%d", L->comb_mix);
        r = 1;
    } else if (!strcmp(base, "shift")) {
        if (dyn) {
            double hz = shift_hz(L->shift);
            if (hz == 0.0) put(buf, buf_len, "off");
            else putf(buf, buf_len, "%+.0f Hz", hz);
        } else putf(buf, buf_len, "%d", L->shift);
        r = 1;
    } else if (!strcmp(base, "shift_lvl")) {
        if (dyn) putf(buf, buf_len, "%d %%", (int)(L->shift_lvl * 100.0 / 127.0));
        else putf(buf, buf_len, "%d", L->shift_lvl);
        r = 1;
    } else if (!strcmp(base, "d_detune")) {
        if (dyn) putf(buf, buf_len, "%+d ct", (int)((L->d_detune / 127.0 * 2.0 - 1.0) * 25.0));
        else putf(buf, buf_len, "%d", L->d_detune);
        r = 1;
    } else if (!strcmp(base, "d_l")) {
        if (dyn) delay_time_text(e, L, 0, buf, buf_len);
        else putf(buf, buf_len, "%d", L->d_l);
        r = 1;
    } else if (!strcmp(base, "d_r")) {
        if (dyn) delay_time_text(e, L, 1, buf, buf_len);
        else putf(buf, buf_len, "%d", L->d_r);
        r = 1;
    } else if (!strcmp(base, "d_l_fb") || !strcmp(base, "d_r_fb")) {
        int v = !strcmp(base, "d_l_fb") ? L->d_l_fb : L->d_r_fb;
        if (dyn) putf(buf, buf_len, "%.2f", v * 0.95 / 127.0);
        else putf(buf, buf_len, "%d", v);
        r = 1;
    } else if (!strcmp(base, "d_mix")) {
        if (dyn) putf(buf, buf_len, "%d %%", (int)(L->d_mix * 100.0 / 127.0));
        else putf(buf, buf_len, "%d", L->d_mix);
        r = 1;
    } else if (!strcmp(base, "d_sync_l") || !strcmp(base, "d_sync_r")) {
        int v = !strcmp(base, "d_sync_l") ? L->d_sync_l : L->d_sync_r;
        dyn = 0;
        putf(buf, buf_len, "%d", v);
        r = 1;
    } else if (!strcmp(base, "width")) {
        if (dyn) putf(buf, buf_len, "%.2f", L->width / 127.0);
        else putf(buf, buf_len, "%d", L->width);
        r = 1;
    } else if (!strncmp(base, "mix_vol", 7) || !strncmp(base, "mix_pan", 7)) {
        int idx = base[7] - '1';
        int is_vol = !strncmp(base, "mix_vol", 7);
        int v = is_vol ? (int)e->mix_vol[idx] : (int)e->mix_pan[idx];
        if (dyn) {
            if (is_vol) putf(buf, buf_len, "%d %%", v);
            else {
                if (v == 0) put(buf, buf_len, "C");
                else putf(buf, buf_len, "%+d", v);
            }
        } else putf(buf, buf_len, "%d", v);
        r = 1;
    } else if (!strcmp(base, "master_vol") || !strcmp(base, "master_pan")) {
        int is_vol = base[7] == 'v';
        int v = is_vol ? (int)e->mvol : (int)e->mpan;
        if (dyn) {
            if (is_vol) putf(buf, buf_len, "%d %%", v);
            else if (v == 0) put(buf, buf_len, "C");
            else putf(buf, buf_len, "%+d", v);
        } else putf(buf, buf_len, "%d", v);
        r = 1;
    } else if (!strncmp(base, "meq_", 4)) {
        static const char *const MK[9] = { "hi_freq", "hi_gain", "hi_q", "mid_freq", "mid_gain",
                                           "mid_q", "lo_freq", "lo_gain", "lo_q" };
        for (mi = 0; mi < 9; mi++) {
            if (strcmp(base + 4, MK[mi])) continue;
            {
                int v = e->meq_v[mi];
                if (dyn && mi % 3 == 0) freq_text(eq_freq127(v), num, sizeof num);
                else if (dyn && mi % 3 == 1) snprintf(num, sizeof num, "%+.1f dB", v * (18.0 / 63.0));
                else if (dyn) snprintf(num, sizeof num, "%.1f", eq_q127(v));
                else snprintf(num, sizeof num, "%d", v);
                r = put(buf, buf_len, num);
            }
            break;
        }
    } else if (!strcmp(base, "x") || !strcmp(base, "y")) {
        float v = base[0] == 'x' ? (float)e->xy_x : (float)e->xy_y;
        if (dyn) putf(buf, buf_len, "%+.1f", v);   /* "+2.5" reads better under a knob */
        else putf(buf, buf_len, "%g", (double)v);
        r = 1;
    } else if (!strcmp(base, "mix_old")) {
        putf(buf, buf_len, "%d", e->mix_old);
        r = 1;
    } else if (!strcmp(base, "layer")) {
        snprintf(num, sizeof num, "%d", e->page);
        r = put(buf, buf_len, num);
    } else return 0;
    return r;
}

/* ------------------------------------------------- chunk save / restore */

static void add_kv(char *buf, int len, const char *k, const char *v)
{
    int used = (int)strlen(buf);
    if (used >= len - 1) return;
    int n = snprintf(buf + used, (size_t)(len - used), "\t%s=%s", k, v);
    if (n < 0 || n >= len - used) buf[used] = 0;   /* would not fit: drop it, keep a valid chunk */
}

#define ADD_II(name, field) do { \
        char kk[48], vv[24]; \
        snprintf(kk, sizeof kk, "%s", name); \
        snprintf(vv, sizeof vv, "%d", (int)(field)); \
        add_kv(buf, len, kk, vv); \
    } while (0)
#define ADD_LI(field) do { \
        char kk[48], vv[24]; \
        snprintf(kk, sizeof kk, "%s%s%s", li == 0 ? "" : li == 1 ? "l2_" : "l3_", "", #field); \
        snprintf(vv, sizeof vv, "%d", (int)(field)); \
        add_kv(buf, len, kk, vv); \
    } while (0)

/* One layer's parameters as "\tk=v" pairs appended to buf.  pre goes in front of every key
 * ("" for the chunk's layer 1 and for the clipboard, "l2_"/"l3_" otherwise) and wave_key is
 * where the picked noisetable goes -- by NAME, not index, because the folder may sort
 * differently later.  build_state() saves a preset from this, layer_copy() the clipboard. */
static void build_layer(const engine_t *e, const layer_t *L, const char *pre,
                        const char *wave_key, char *buf, int len)
{
    char vv[24], kk[64];
#define ADN(name, field) do { \
        snprintf(kk, sizeof kk, "%s%s", pre, name); \
        snprintf(vv, sizeof vv, "%d", L->field); \
        add_kv(buf, len, kk, vv); \
    } while (0)
    /* The keys set_key() actually accepts.  build_state() used to write pos/sel/cut/res/
     * cut2/res2/chan here, which set_key() has no branch for, so a saved .xpl came back
     * without its noisetable position and without its cutoffs (the 1.0 preset note);
     * restore_state()'s legacy_key() still reads those old names from older chunks. */
    ADN("wt_pos", pos); ADN("wt_sel", sel);
    ADN("fold_l", fold_l); ADN("sym_l", sym_l);
    ADN("fold_r", fold_r); ADN("sym_r", sym_r);
    ADN("str_l", str_l); ADN("ssym_l", ssym_l);
    ADN("str_r", str_r); ADN("ssym_r", ssym_r);
    ADN("port", port);
    for (int env = 0; env < 3; env++)
        for (int pmi = 0; pmi < 4; pmi++) {
            const char *const EV[3] = { "e", "e2", "e3" };
            const char *const EP[4] = { "att", "dec", "sus", "rel" };
            snprintf(kk, sizeof kk, "%s%s_%s", pre, EV[env], EP[pmi]);
            snprintf(vv, sizeof vv, "%d", L->e[env][pmi]);
            add_kv(buf, len, kk, vv);
        }
    ADN("flt_mode", flt_mode); ADN("flt_cut", cut); ADN("flt_res", res);
    ADN("flt_mode2", flt_mode2); ADN("flt_cut2", cut2); ADN("flt_res2", res2);
    ADN("env2_amt", env2_amt);
    /* the layer EQ: seven values by name */
    {
        static const char *const EN[7] = { "eq_lo_f", "eq_lo_g", "eq_mid_f", "eq_mid_g",
                                           "eq_mid_q", "eq_hi_f", "eq_hi_g" };
        for (int q = 0; q < 7; q++) ADN(EN[q], eq[q]);
    }
    ADN("ch", chan);            /* was written as "chan", which set_key() also dropped */
    ADN("mono", mono);
    for (int lfo = 0; lfo < NLFO; lfo++) {
        static const char *const LN[8] = { "rate", "depth", "offset", "delay", "shape",
                                           "sync", "retrig", "div" };
        char nb[16];
        const int vals[8] = { L->lfo[lfo].rate, L->lfo[lfo].depth, L->lfo[lfo].off,
                              L->lfo[lfo].delay, L->lfo[lfo].shape, L->lfo[lfo].sync,
                              L->lfo[lfo].retrig, L->lfo[lfo].div };
        snprintf(nb, sizeof nb, "lfo%d_", lfo + 1);
        for (int q = 0; q < 8; q++) {
            snprintf(kk, sizeof kk, "%s%s%s", pre, nb, LN[q]);
            snprintf(vv, sizeof vv, "%d", vals[q]);
            add_kv(buf, len, kk, vv);
        }
    }
    for (int slot = 0; slot < NSLOT; slot++) {
        static const char *const SN[3] = { "mxs", "mxd", "mxa" };
        const int vals[3] = { L->slot_src[slot], L->slot_dst[slot], L->slot_amt[slot] };
        for (int q = 0; q < 3; q++) {
            snprintf(kk, sizeof kk, "%s%s%d", pre, SN[q], slot + 1);
            snprintf(vv, sizeof vv, "%d", vals[q]);
            add_kv(buf, len, kk, vv);
        }
    }
    {
        static const char *const FN[22] = { "dist_drive", "dist_tone", "dist_mix", "crush",
                                            "crush_mix", "ring", "ring_mix", "fm", "fm_mix",
                                            "comb", "comb_mix", "shift", "shift_lvl",
                                            "d_detune", "d_l", "d_r", "d_l_fb", "d_r_fb",
                                            "d_mix", "d_sync_l", "d_sync_r", "width" };
        const int vals[22] = { L->dist_drive, L->dist_tone, L->dist_mix, L->crush, L->crush_mix,
                               L->ring, L->ring_mix, L->fm, L->fm_mix,
                               L->comb, L->comb_mix, L->shift, L->shift_lvl,
                               L->d_detune, L->d_l, L->d_r, L->d_l_fb, L->d_r_fb,
                               L->d_mix, L->d_sync_l, L->d_sync_r, L->width };
        for (int q = 0; q < 22; q++) {
            snprintf(kk, sizeof kk, "%s%s", pre, FN[q]);
            snprintf(vv, sizeof vv, "%d", vals[q]);
            add_kv(buf, len, kk, vv);
        }
    }
#undef ADN
    if (wave_key && L->sel > 0 && L->sel <= e->nfiles)
        add_kv(buf, len, wave_key, e->files[L->sel - 1].name);
}

/* COPY LAYER / PASTE: one shared clipboard holding a whole layer's parameters.  It is the
 * layer-1 key names (build_layer with pre=""), so PASTE only has to put the target layer's
 * prefix back on; "wave" travels with it and is resolved by name on its own. */
static void layer_copy(engine_t *e, int li)
{
    e->clip[0] = 0;
    build_layer(e, &e->L[li], "", "wave", e->clip, (int)sizeof e->clip);
}

static void layer_paste(engine_t *e, int li)
{
    const char *pre = li == 0 ? "" : li == 1 ? "l2_" : "l3_";
    char wave[NAME_N], kk[96];
    int have_wave = 0;
    char *tmp;
    if (!e->clip[0]) return;
    tmp = strdup(e->clip);
    if (!tmp) return;
    wave[0] = 0;
    for (char *tok = strtok(tmp, "\t"); tok; tok = strtok(NULL, "\t")) {
        char *eq = strchr(tok, '=');
        if (!eq) continue;
        *eq = 0;
        if (!strcmp(tok, "wave")) {          /* by NAME: the folder may sort differently */
            snprintf(wave, sizeof wave, "%s", eq + 1);
            have_wave = 1;
            continue;
        }
        snprintf(kk, sizeof kk, "%s%s", pre, tok);
        set_key(e, kk, eq + 1);              /* wt_sel lands first; the name decides below */
    }
    free(tmp);
    if (have_wave) {
        layer_t *L = &e->L[li];
        int idx = 0;
        for (int i = 0; i < e->nfiles; i++)
            if (!strcasecmp(e->files[i].name, wave)) { idx = i + 1; break; }
        if (idx) { L->sel = idx; apply_sel(e, li); }
        else snprintf(L->status, sizeof L->status, "missing: %s", wave);
    }
}

static int build_state(engine_t *e, char *buf, int len)
{
    char vv[24], kk[48];
    snprintf(buf, (size_t)len, "3");
    snprintf(vv, sizeof vv, "%d", e->page);
    add_kv(buf, len, "layer", vv);
    for (int li = 0; li < NLAYERS; li++)
        build_layer(e, &e->L[li], li == 0 ? "" : li == 1 ? "l2_" : "l3_",
                    li == 0 ? "wave" : li == 1 ? "wave2" : "wave3", buf, len);
    for (int mi = 0; mi < NLAYERS; mi++) {
        snprintf(kk, sizeof kk, "mix_vol%d", mi + 1);
        snprintf(vv, sizeof vv, "%d", (int)e->mix_vol[mi]);
        add_kv(buf, len, kk, vv);
        snprintf(kk, sizeof kk, "mix_pan%d", mi + 1);
        snprintf(vv, sizeof vv, "%d", (int)e->mix_pan[mi]);
        add_kv(buf, len, kk, vv);
    }
    snprintf(kk, sizeof kk, "master_vol");
    snprintf(vv, sizeof vv, "%d", (int)e->mvol);
    add_kv(buf, len, kk, vv);
    snprintf(kk, sizeof kk, "master_pan");
    snprintf(vv, sizeof vv, "%d", (int)e->mpan);
    add_kv(buf, len, kk, vv);
    /* the 1.1 keys, appended (a 1.0.0 build ignores them, a 1.0.0 patch simply has none and
     * keeps the defaults): the X/Y pad and the mixer's A/B switch */
    snprintf(vv, sizeof vv, "%g", (double)e->xy_x);
    add_kv(buf, len, "x", vv);
    snprintf(vv, sizeof vv, "%g", (double)e->xy_y);
    add_kv(buf, len, "y", vv);
    snprintf(vv, sizeof vv, "%d", e->mix_old);
    add_kv(buf, len, "mix_old", vv);
    {
        static const char *const MK[9] = { "meq_hi_freq", "meq_hi_gain", "meq_hi_q",
                                           "meq_mid_freq", "meq_mid_gain", "meq_mid_q",
                                           "meq_lo_freq", "meq_lo_gain", "meq_lo_q" };
        for (int q = 0; q < 9; q++) {
            snprintf(kk, sizeof kk, "%s", MK[q]);
            snprintf(vv, sizeof vv, "%d", e->meq_v[q]);
            add_kv(buf, len, kk, vv);
        }
    }
    int nn = (int)strlen(buf);
    return nn < len ? nn : len - 1;
}
#undef ADD_LI
#undef ADD_II

/* The key names older chunks used for the parameters build_state() writes under their real
 * names now (the 1.0 preset note: "both Noisetable position and cutoff position ... aren't
 * being recognized when reloading").  Returns k unchanged unless it is one of them, keeping
 * any l2_/l3_ prefix in front of the new name. */
static const char *legacy_key(const char *k, char *out, size_t n)
{
    static const char *const OLD[7] = { "pos", "sel", "cut", "res", "cut2", "res2", "chan" };
    static const char *const NEW[7] = { "wt_pos", "wt_sel", "flt_cut", "flt_res",
                                        "flt_cut2", "flt_res2", "ch" };
    const char *b = k;
    int p = 0;                       /* the prefix length, re-emitted before the new name */
    if (!strncmp(k, "l2_", 3)) { b = k + 3; p = 3; }
    else if (!strncmp(k, "l3_", 3)) { b = k + 3; p = 3; }
    for (int i = 0; i < 7; i++)
        if (!strcmp(b, OLD[i])) {
            snprintf(out, n, "%.*s%s", p, k, NEW[i]);
            return out;
        }
    return k;
}

static void restore_state(engine_t *e, const char *val)
{
    if (!val) return;
    /* v1 ("1"), v2 ("2") and v3 ("3") chunks all load: unknown keys are ignored, and the
     * shared keys (the layer's bare names + l2_/l3_) carry straight over. */
    if ((strcmp(val, "3") && strncmp(val, "3\t", 2)
         && strcmp(val, "2") && strncmp(val, "2\t", 2)
         && strcmp(val, "1") && strncmp(val, "1\t", 2))) return;
    char *tmp = strdup(val);
    if (!tmp) return;
    scan_files(e);
    char wave[NLAYERS][NAME_N];
    int have_wave[NLAYERS] = { 0, 0, 0 };
    char file[PATH_N];
    int have_file = 0;
    int sel[NLAYERS] = { 0, 0, 0 }, have_sel[NLAYERS] = { 0, 0, 0 };
    int have_vol[3] = { 0, 0, 0 }, have_pan[3] = { 0, 0, 0 };
    float vol[3] = { -1, -1, -1 }, pan[3] = { -200, -200, -200 };
    int meq_seen = 0;
    file[0] = 0;
    for (int l = 0; l < NLAYERS; l++) wave[l][0] = 0;
    for (char *tok = strtok(tmp, "\t"); tok; tok = strtok(NULL, "\t")) {
        char *eq = strchr(tok, '=');
        char nk[64];
        const char *k, *v;
        if (!eq) continue;
        *eq = 0;
        k = legacy_key(tok, nk, sizeof nk);   /* the pre-1.0 names -> the ones set_key knows */
        v = eq + 1;
        if (!strcmp(k, "wave") || !strcmp(k, "wave2") || !strcmp(k, "wave3")) {
            int l = k[4] == '2' ? 1 : k[4] == '3' ? 2 : 0;
            snprintf(wave[l], sizeof wave[l], "%s", v);
            have_wave[l] = 1;
        } else if (!strcmp(k, "file")) {           /* v1's chunk: layer 1's file path */
            snprintf(file, sizeof file, "%s", v);
            have_file = 1;
        } else if (!strcmp(k, "wt_sel") || !strcmp(k, "l2_wt_sel") || !strcmp(k, "l3_wt_sel")) {
            int l = k[0] == 'w' ? 0 : k[1] == '2' ? 1 : 2;
            sel[l] = atoi(v);
            have_sel[l] = 1;
        } else if (!strcmp(k, "mix_vol1")) { vol[0] = atof(v); have_vol[0] = 1; }
        else if (!strcmp(k, "mix_vol2")) { vol[1] = atof(v); have_vol[1] = 1; }
        else if (!strcmp(k, "mix_vol3")) { vol[2] = atof(v); have_vol[2] = 1; }
        else if (!strcmp(k, "mix_pan1")) { pan[0] = atoi(v); have_pan[0] = 1; }
        else if (!strcmp(k, "mix_pan2")) { pan[1] = atoi(v); have_pan[1] = 1; }
        else if (!strcmp(k, "mix_pan3")) { pan[2] = atoi(v); have_pan[2] = 1; }
        else if (!strncmp(k, "meq_", 4)) {
            static const char *const MK[9] = { "hi_freq", "hi_gain", "hi_q", "mid_freq", "mid_gain",
                                               "mid_q", "lo_freq", "lo_gain", "lo_q" };
            for (int q = 0; q < 9; q++)
                if (!strcmp(k + 4, MK[q])) {
                    e->meq_v[q] = (q % 3 == 1) ? clampi(atoi(v), -63, 63) : clampi(atoi(v), 0, 127);
                    meq_seen = 1;
                }
        } else {
            set_key(e, k, v);
        }
    }
    free(tmp);
    for (int l = 0; l < NLAYERS; l++) {         /* the saved name decides, as v2 did */
        layer_t *L = &e->L[l];
        int idx = 0;
        if (have_wave[l] && wave[l][0]) {
            for (int i = 0; i < e->nfiles; i++)
                if (!strcasecmp(e->files[i].name, wave[l])) { idx = i + 1; break; }
            if (!idx) snprintf(L->status, sizeof L->status, "missing: %s", wave[l]);
        } else if (l == 0 && have_file && file[0]) {
            for (int i = 0; i < e->nfiles; i++)
                if (!strcasecmp(e->files[i].name, base_name(file))) { idx = i + 1; break; }
        } else if (have_sel[l]) {
            idx = clampi(sel[l], 0, e->nfiles);
        }
        L->sel = 0;
        if (idx > 0) { L->sel = idx; apply_sel(e, l); }
        else if (!have_wave[l]) apply_sel(e, l);   /* no wave saved: the default bank */
    }
    for (int l = 0; l < NLAYERS; l++) {         /* the v2 defaults: only when a value came */
        if (have_vol[l]) e->mix_vol[l] = clampf(vol[l], 0, 100);
        if (have_pan[l]) e->mix_pan[l] = clampi(pan[l], -100, 100);
    }
    (void)meq_seen;
}

/* ----------------------------------------------------------------- the API */

static void *eng_create(const char *data_dir)
{
    engine_t *e = (engine_t *)calloc(1, sizeof(engine_t));
    if (!e) return NULL;
    ps_win_init();                     /* the pitch shifter's grain window (one shared table) */
    lut_init();                        /* the control-rate mapping tables (shared, write-once) */
    e->files = (entry_t *)calloc(MAX_FILES, sizeof(entry_t));
    e->init = (uint8_t *)malloc((size_t)INIT_FRAMES * WT_FRAME);
    int ok = e->files && e->init;
    for (int l = 0; l < NLAYERS && ok; l++) {
        layer_t *L = &e->L[l];
        L->tbl = (uint8_t *)malloc(WT_MAX_BYTES);
        L->scratch = (uint8_t *)malloc(WT_MAX_BYTES);
        if (!L->tbl || !L->scratch) { ok = 0; break; }
        for (int i = 0; i < NVOICES; i++) {
            L->v[i].note = -1;
            L->v[i].rnd = 0x9e3779b9u * (unsigned)(l * NVOICES + i + 1) + 12345u;
        }
        layer_reset(L, e);
        L->last_note = -1;
        dly_reset(&L->dly);
    }
    if (!ok) {
        for (int l = 0; l < NLAYERS; l++) { free(e->L[l].tbl); free(e->L[l].scratch); }
        free(e->init); free(e->files); free(e);
        return NULL;
    }
    e->mix_vol[0] = 80;                     /* the shipped default: layer 1 up, 2/3 down */
    e->mix_vol[1] = 0;
    e->mix_vol[2] = 0;
    e->mix_pan[0] = e->mix_pan[1] = e->mix_pan[2] = 0;
    for (int q = 0; q < 9; q++) e->meq_v[q] = q % 3 == 1 ? 0 : 64;
    pthread_mutex_init(&e->mu, NULL);
    pthread_cond_init(&e->cv, NULL);
    e->bpm = 120.0;
    e->mvol = 100.0f;               /* master strip defaults (chunk restore overrides) */
    e->mpan = 0.0f;
    e->mg = 1.0f;                   /* the master limiter starts at unity gain */
    e->lim_sat = 0.0f;               /* STORM off: the shipped clean limiter */
    e->page = 0;
    e->rnd = 0x12345678u;
    build_init_bank(e);
    if (data_dir) snprintf(e->data_dir, sizeof e->data_dir, "%s", data_dir);
    scan_files(e);
    for (int l = 0; l < NLAYERS; l++) apply_sel(e, l);   /* the default bank + readouts */
#ifdef NS_PAD
    /* Start the X/Y pad.  Its grid.png, layout.txt, log and pad.off live in a "pad" folder NEXT
     * TO the noisetables one -- MODULE_SUBDIR gives the wrapper <plugin>/noisetables as
     * data_dir, and putting the pad's files inside noisetables/ would make scan_files() list
     * grid.png as a noisetable.  If the folder (or its log) is missing the pad simply does not
     * start: the X and Y knobs keep working, which is the documented failure mode. */
    {
        const char *slash = strrchr(e->data_dir, '/');
        if (slash) {
            char pdir[PATH_N];
            size_t n = (size_t)(slash - e->data_dir);
            if (n + 6 < sizeof pdir) {
                memcpy(pdir, e->data_dir, n);
                pdir[n] = 0;
                snprintf(pdir + n, sizeof pdir - n, "/pad");
                pad_start(&e->pad, pdir, &e->xy_x, &e->xy_y, &e->xy_changed);
            }
        }
    }
#endif
    return e;
}

static void eng_destroy(void *inst)
{
    engine_t *e = (engine_t *)inst;
    if (!e) return;
#ifdef NS_PAD
    pad_stop(&e->pad);                 /* joins the pad thread before anything is freed */
#endif
    pthread_mutex_lock(&e->mu);
    e->stop = 1;
    pthread_cond_broadcast(&e->cv);
    pthread_mutex_unlock(&e->mu);
    if (e->worker_on) pthread_join(e->worker, NULL);
    pthread_cond_destroy(&e->cv);
    pthread_mutex_destroy(&e->mu);
    for (int l = 0; l < NLAYERS; l++) { free(e->L[l].tbl); free(e->L[l].scratch); }
    free(e->init);
    free(e->files);
    free(e);
}

static void eng_midi(void *inst, const uint8_t *msg, int len)
{
    engine_t *e = (engine_t *)inst;
    if (!msg || len < 1) return;
    uint8_t t = msg[0] & 0xF0;
    int ch = msg[0] & 0x0F;
    pthread_mutex_lock(&e->mu);
    if (t == 0x90 && len >= 3 && msg[2] > 0) {
        int note = msg[1] & 127, vel = msg[2] & 127;
        for (int l = 0; l < NLAYERS; l++)
            if (chan_match(e->L[l].chan, ch)) voice_on(e, &e->L[l], note, vel, 0);
    } else if (t == 0x80 || (t == 0x90 && len >= 3 && msg[2] == 0)) {
        int note = msg[1] & 127;
        for (int l = 0; l < NLAYERS; l++)
            if (chan_match(e->L[l].chan, ch)) voice_off(e, &e->L[l], note);
    } else if (t == 0xB0 && len >= 3) {
        if (msg[1] == 123 || msg[1] == 120 || msg[1] == 122)   /* all notes/sound off */
            for (int l = 0; l < NLAYERS; l++) {
                e->L[l].nstack = 0;      /* a mono layer has nothing held any more either */
                for (int i = 0; i < NVOICES; i++)
                    voice_release(&e->L[l].v[i]);
            }
    }
    pthread_mutex_unlock(&e->mu);
}

static void eng_set_param(void *inst, const char *key, const char *val)
{
    engine_t *e = (engine_t *)inst;
    if (!key || !val) return;
    pthread_mutex_lock(&e->mu);
    if (!strcmp(key, "state")) restore_state(e, val);
    else set_key(e, key, val);
    pthread_mutex_unlock(&e->mu);
}

static int eng_get_param(void *inst, const char *key, char *buf, int buf_len)
{
    engine_t *e = (engine_t *)inst;
    if (!key || !buf || buf_len <= 0) return 0;
    int r = 0;
    pthread_mutex_lock(&e->mu);
    if (!strcmp(key, "state")) r = build_state(e, buf, buf_len);
    else r = get_key(e, key, buf, buf_len);
    pthread_mutex_unlock(&e->mu);
    return r;
}

static const mpc_engine_t ENGINE = {
    eng_create, eng_destroy, eng_midi, eng_set_param, eng_get_param, eng_render, NULL, NULL
};

const mpc_engine_t *mpc_engine(void) { return &ENGINE; }

#ifdef NS_PAD
/* wrapper/engine.h: the X/Y pad's own thread moves X and Y behind the host's back, so the
 * wrapper has to be told (it then pushes audioMasterAutomate for them, the way it does for a
 * MIDI CC, and MPC's screen follows).  One key per call, 0 once there is nothing left; the
 * wrapper asks under ITS lock and we only touch the atomic the pad writes, so neither lock
 * nests.  A host write to x or y goes through set_key and never sets the bit: the host already
 * knows about its own writes.  Both bits are usually set by one finger move, so each call
 * clears only the key it reports and leaves the other for the next one. */
int mpc_engine_changed(void *inst, char *key, int len)
{
    engine_t *e = inst;
    unsigned c;
    if (!e || !key || len <= 0) return 0;
    c = __atomic_load_n(&e->xy_changed, __ATOMIC_ACQUIRE);
    if (!c) return 0;
    if (c & 1u) {
        __atomic_fetch_and(&e->xy_changed, ~1u, __ATOMIC_ACQ_REL);
        snprintf(key, (size_t)len, "x");
    } else {
        __atomic_fetch_and(&e->xy_changed, ~2u, __ATOMIC_ACQ_REL);
        snprintf(key, (size_t)len, "y");
    }
    return 1;
}
#endif




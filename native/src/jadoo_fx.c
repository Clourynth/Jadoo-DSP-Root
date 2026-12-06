/*
 * JadOO DSP native effect library (engine v2: pre gain, post gain, Mobile Bass)
 *
 * A legacy-API (effect_handle_t, HIDL effect HAL) audio effect library that is
 * attached to the global output mix (session 0), the same way the JamesDSP
 * module does. It is a re-implementation of the matching JadOO features that
 * the app builds from Android's DynamicsProcessing; the signal order mirrors
 * that chain: pre gain -> Mobile Bass (compressed 90-300 Hz band plus the
 * PostEQ shelf) -> post gain -> output safety.
 *
 * The structure follows the effect-library skeleton published by James34602
 * (JamesDSPManager/Tutorials, Apache-2.0). The AOSP effect API definitions are
 * in third_party/essential.h (Apache-2.0, same source).
 *
 * Parameters (effect_param_t, psize = 4, int32 parameter id):
 *   0x0002  bypass            int32   0 or 1        get/set
 *   0x0010  pre gain, dB      float   [-12, +12]    get/set
 *   0x0011  post gain, dB     float   [-12, +12]    get/set
 *   0x0020  mobile bass on    int32   0 or 1        get/set
 *   0x0021  mobile bass amt   float   [0, 1]        get/set
 *   0x0100  engine version    int32                 get
 *   0x0101  sample rate       int32                 get
 *   0x0102  channel count     int32                 get
 *   0x0103  audio format      int32                 get
 *   0x0104  process calls     int32 (wraps)         get
 *   0x0105  safety clip hits  int32 (wraps)         get
 */
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <math.h>
#include <stdatomic.h>

#include "essential.h"

#define JADOO_ENGINE_VERSION 2
#define JADOO_GAIN_MIN_DB (-12.0f)
#define JADOO_GAIN_MAX_DB (12.0f)
#define JADOO_MAX_MB_CH 8      /* channels that get Mobile Bass; others only gain */
#define JADOO_CHUNK_SAMPLES 2048 /* samples (frames * channels) converted at a time */
#define JADOO_MAX_CH 32

/* ramp lengths, milliseconds */
#define JADOO_GAIN_RAMP_MS 10
#define JADOO_MB_MIX_RAMP_MS 30
#define JADOO_MB_AMT_RAMP_MS 10

/* Mobile Bass, taken from the DynamicsProcessing plan in DspEngine.kt:
 *   band 90-300 Hz, threshold -16 dB, knee 8 dB, attack 60 ms, release 180 ms,
 *   ratio 1.1 + 0.2 * amount, makeup 6 dB * amount,
 *   PostEQ lift on the same band 2.5 dB * amount. */
#define JADOO_MB_LOW_HZ 90.0
#define JADOO_MB_HIGH_HZ 300.0
#define JADOO_MB_THRESHOLD_DB (-16.0f)
#define JADOO_MB_KNEE_DB 8.0f
#define JADOO_MB_ATTACK_MS 60.0f
#define JADOO_MB_RELEASE_MS 180.0f
#define JADOO_MB_MAKEUP_DB 6.0f
#define JADOO_MB_SHELF_DB 2.5f

/* output safety: identity below this level, smooth rounding up to full scale */
#define JADOO_CLIP_START 0.95f

enum
{
    JADOO_PARAM_BYPASS = 0x0002,
    JADOO_PARAM_PRE_GAIN = 0x0010,
    JADOO_PARAM_POST_GAIN = 0x0011,
    JADOO_PARAM_MB_ENABLE = 0x0020,
    JADOO_PARAM_MB_AMOUNT = 0x0021,
    JADOO_PARAM_VERSION = 0x0100,
    JADOO_PARAM_SAMPLE_RATE = 0x0101,
    JADOO_PARAM_CHANNELS = 0x0102,
    JADOO_PARAM_FORMAT = 0x0103,
    JADOO_PARAM_PROCESS_CALLS = 0x0104,
    JADOO_PARAM_CLIP_HITS = 0x0105
};

/* Logging is never done from process(). Host tests compile it out. */
#ifdef JADOO_HOST_TEST
#define LOGI(...) ((void)0)
#define LOGE(...) ((void)0)
#else
int __android_log_print(int prio, const char *tag, const char *fmt, ...);
#define JADOO_TAG "JadOO-fx"
#define LOGI(...) __android_log_print(4, JADOO_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(6, JADOO_TAG, __VA_ARGS__)
#endif

/* ---------------------------------------------------------------- UUIDs -- */
/* type : 74e90d92-cfc0-4297-802e-07ee6d7630d0 */
/* impl : 54f28b42-a800-4422-acde-1a718d016591 */
#define JADOO_TYPE_UUID { 0x74e90d92, 0xcfc0, 0x4297, 0x802e, { 0x07, 0xee, 0x6d, 0x76, 0x30, 0xd0 } }
#define JADOO_IMPL_UUID { 0x54f28b42, 0xa800, 0x4422, 0xacde, { 0x1a, 0x71, 0x8d, 0x01, 0x65, 0x91 } }

static const effect_descriptor_t jadoo_descriptor =
{
    JADOO_TYPE_UUID,
    JADOO_IMPL_UUID,
    EFFECT_CONTROL_API_VERSION,
    EFFECT_FLAG_TYPE_INSERT | EFFECT_FLAG_INSERT_FIRST,
    30,
    1,
    "JadOO DSP",
    "JadOO"
};

static int uuid_equals(const effect_uuid_t *a, const effect_uuid_t *b)
{
    return a->timeLow == b->timeLow && a->timeMid == b->timeMid &&
           a->timeHiAndVersion == b->timeHiAndVersion && a->clockSeq == b->clockSeq &&
           memcmp(a->node, b->node, sizeof(a->node)) == 0;
}

/* ------------------------------------------------------------ DSP bits --- */
typedef struct
{
    float cur, target, step;
    uint32_t left;
} ramp_t;

typedef struct
{
    double b0, b1, b2, a1, a2;
} biquad_c;

typedef struct
{
    double z1, z2;
} biquad_s;

/* Three-way Linkwitz-Riley split at 90 and 300 Hz. The low band is passed
 * through an all-pass at 300 Hz so that low + mid + high sums back to a flat
 * response (with unity band gains, only the phase moves). */
enum { MB_LO = 0, MB_REST = 2, MB_MID = 4, MB_HIGH = 6, MB_LOAP_LP = 8, MB_LOAP_HP = 10, MB_STATES = 12 };

typedef struct
{
    biquad_s st[MB_STATES]; /* two LR4 sections each: lo, rest, mid, high, low all-pass LP/HP */
    float lvl;              /* smoothed mid-band level, dBFS */
} mb_channel_t;

/* --------------------------------------------------------------- state --- */
typedef struct
{
    const struct effect_interface_s *itfe; /* must stay the first member */
    atomic_int enabled;
    atomic_uint preBits;   /* requested pre gain, dB, as float bits  */
    atomic_uint postBits;  /* requested post gain, dB                */
    atomic_int mbEnable;
    atomic_uint mbAmtBits; /* requested Mobile Bass amount 0..1      */
    atomic_int bypass;

    int configured;
    effect_config_t config;
    uint32_t sampleRate;
    uint32_t channelCount;
    uint8_t format;
    uint8_t accessMode;

    /* everything below is touched only from process()/command() under the
     * framework's per-effect lock */
    ramp_t pre, post, mbMix, mbAmt;
    int mbRunning;
    float mbRatioK;     /* 1/ratio - 1                         */
    float mbStaticLin;  /* makeup + PostEQ lift, linear        */
    float mbAtk, mbRel; /* one-pole coefficients               */
    biquad_c lp1, hp1, lp2, hp2; /* 90 Hz low/high-pass, 300 Hz low/high-pass */
    mb_channel_t mb[JADOO_MAX_MB_CH];

    uint32_t processCalls;
    uint32_t clipHits;
} jadoo_t;

static float bits_to_float(unsigned int b)
{
    float f;
    memcpy(&f, &b, sizeof f);
    return f;
}

static unsigned int float_to_bits(float f)
{
    unsigned int b;
    memcpy(&b, &f, sizeof b);
    return b;
}

static float db_to_linear(float db)
{
    return exp2f(db * 0.16609640474436813f); /* log2(10) / 20 */
}

static float clampf(float v, float lo, float hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

/* log2 for x > 0, polynomial on the mantissa; error well below 0.001 dB in the
 * way it is used here. No libm dependency. */
static inline float fast_log2(float x)
{
    uint32_t i;
    float m;
    memcpy(&i, &x, sizeof i);
    const float e = (float)((int)((i >> 23) & 255u) - 127);
    i = (i & 0x007FFFFFu) | 0x3F800000u;
    memcpy(&m, &i, sizeof m);
    return e + (-1.7417939f + (2.8212026f + (-1.4699568f + (0.44717955f - 0.056570851f * m) * m) * m) * m);
}

static void taylor_sincos(double x, double *s, double *c)
{
    const double x2 = x * x;
    *s = x * (1 - x2 / 6 * (1 - x2 / 20 * (1 - x2 / 42 * (1 - x2 / 72 * (1 - x2 / 110)))));
    *c = 1 - x2 / 2 * (1 - x2 / 12 * (1 - x2 / 30 * (1 - x2 / 56 * (1 - x2 / 90 * (1 - x2 / 132)))));
}

/* 2nd order Butterworth section (Q = 1/sqrt 2); two of them make an LR4 */
static biquad_c design_butter2(double fc, double fs, int highpass)
{
    double maxfc = fs * 0.2; /* the Taylor series is accurate up to about 1.3 rad */
    if (fc > maxfc)
        fc = maxfc;
    double s, c;
    taylor_sincos(6.283185307179586 * fc / fs, &s, &c);
    const double alpha = s / (2.0 * 0.7071067811865476);
    const double a0 = 1.0 + alpha;
    biquad_c q;
    if (highpass)
    {
        q.b0 = (1.0 + c) / 2.0 / a0;
        q.b1 = -(1.0 + c) / a0;
        q.b2 = q.b0;
    }
    else
    {
        q.b0 = (1.0 - c) / 2.0 / a0;
        q.b1 = (1.0 - c) / a0;
        q.b2 = q.b0;
    }
    q.a1 = -2.0 * c / a0;
    q.a2 = (1.0 - alpha) / a0;
    return q;
}

static inline double biquad_run(const biquad_c *q, biquad_s *s, double x)
{
    const double y = q->b0 * x + s->z1;
    s->z1 = q->b1 * x - q->a1 * y + s->z2;
    s->z2 = q->b2 * x - q->a2 * y;
    return y;
}

static void ramp_snap(ramp_t *r, float v)
{
    r->cur = r->target = v;
    r->step = 0.0f;
    r->left = 0;
}

static void ramp_retarget(ramp_t *r, float target, uint32_t n)
{
    if (target == r->target)
        return;
    if (n < 1)
        n = 1;
    r->target = target;
    r->left = n;
    r->step = (target - r->cur) / (float)n;
}

static inline float ramp_next(ramp_t *r)
{
    if (r->left)
    {
        r->cur += r->step;
        if (--r->left == 0)
            r->cur = r->target;
    }
    return r->cur;
}

static int ramp_settled_at(const ramp_t *r, float v)
{
    return r->left == 0 && r->cur == v && r->target == v;
}

static uint32_t ms_to_samples(const jadoo_t *e, uint32_t ms)
{
    uint32_t n = (uint32_t)((uint64_t)e->sampleRate * ms / 1000u);
    return n < 1 ? 1 : n;
}

static void mb_reset_filters(jadoo_t *e)
{
    memset(e->mb, 0, sizeof e->mb);
    for (int c = 0; c < JADOO_MAX_MB_CH; c++)
        e->mb[c].lvl = -120.0f;
}

/* amount (0..1) -> compressor ratio and the static band lift */
static void mb_set_amount(jadoo_t *e, float amt)
{
    const float ratio = 1.1f + 0.2f * amt;
    e->mbRatioK = 1.0f / ratio - 1.0f;
    e->mbStaticLin = db_to_linear((JADOO_MB_MAKEUP_DB + JADOO_MB_SHELF_DB) * amt);
}

static void mb_design(jadoo_t *e)
{
    const double fs = (double)(e->sampleRate ? e->sampleRate : 48000);
    e->lp1 = design_butter2(JADOO_MB_LOW_HZ, fs, 0);
    e->hp1 = design_butter2(JADOO_MB_LOW_HZ, fs, 1);
    e->lp2 = design_butter2(JADOO_MB_HIGH_HZ, fs, 0);
    e->hp2 = design_butter2(JADOO_MB_HIGH_HZ, fs, 1);
    e->mbAtk = exp2f(-1.4426950408889634f / (JADOO_MB_ATTACK_MS * 0.001f * (float)fs));
    e->mbRel = exp2f(-1.4426950408889634f / (JADOO_MB_RELEASE_MS * 0.001f * (float)fs));
}

static float requested_pre_linear(jadoo_t *e)
{
    if (atomic_load_explicit(&e->bypass, memory_order_relaxed))
        return 1.0f;
    return db_to_linear(bits_to_float(atomic_load_explicit(&e->preBits, memory_order_relaxed)));
}

static float requested_post_linear(jadoo_t *e)
{
    if (atomic_load_explicit(&e->bypass, memory_order_relaxed))
        return 1.0f;
    return db_to_linear(bits_to_float(atomic_load_explicit(&e->postBits, memory_order_relaxed)));
}

static float requested_mb_mix(jadoo_t *e)
{
    if (atomic_load_explicit(&e->bypass, memory_order_relaxed))
        return 0.0f;
    return atomic_load_explicit(&e->mbEnable, memory_order_relaxed) ? 1.0f : 0.0f;
}

static float requested_mb_amount(jadoo_t *e)
{
    return clampf(bits_to_float(atomic_load_explicit(&e->mbAmtBits, memory_order_relaxed)), 0.0f, 1.0f);
}

/* Jump every smoothed value to what is currently requested (init, reset,
 * reconfigure): nothing glides from stale state. */
static void snap_all(jadoo_t *e)
{
    ramp_snap(&e->pre, requested_pre_linear(e));
    ramp_snap(&e->post, requested_post_linear(e));
    ramp_snap(&e->mbMix, requested_mb_mix(e));
    ramp_snap(&e->mbAmt, requested_mb_amount(e));
    mb_set_amount(e, e->mbAmt.cur);
    mb_reset_filters(e);
    e->mbRunning = e->mbMix.target > 0.0f;
}

static void reset_state(jadoo_t *e)
{
    atomic_store_explicit(&e->preBits, float_to_bits(0.0f), memory_order_relaxed);
    atomic_store_explicit(&e->postBits, float_to_bits(0.0f), memory_order_relaxed);
    atomic_store_explicit(&e->mbEnable, 0, memory_order_relaxed);
    atomic_store_explicit(&e->mbAmtBits, float_to_bits(0.5f), memory_order_relaxed);
    atomic_store_explicit(&e->bypass, 0, memory_order_relaxed);
    mb_design(e);
    snap_all(e);
}

/* Called once per process() call: retarget the ramps if a request changed. */
static void update_requests(jadoo_t *e)
{
    ramp_retarget(&e->pre, requested_pre_linear(e), ms_to_samples(e, JADOO_GAIN_RAMP_MS));
    ramp_retarget(&e->post, requested_post_linear(e), ms_to_samples(e, JADOO_GAIN_RAMP_MS));
    const float mixT = requested_mb_mix(e);
    if (mixT > 0.0f && !e->mbRunning)
    {
        /* starting from silence: clean filters and the final amount, then fade in */
        mb_reset_filters(e);
        ramp_snap(&e->mbAmt, requested_mb_amount(e));
        mb_set_amount(e, e->mbAmt.cur);
        e->mbRunning = 1;
    }
    ramp_retarget(&e->mbMix, mixT, ms_to_samples(e, JADOO_MB_MIX_RAMP_MS));
    ramp_retarget(&e->mbAmt, requested_mb_amount(e), ms_to_samples(e, JADOO_MB_AMT_RAMP_MS));
}

/* ------------------------------------------------------------- process --- */
/* Smooth ceiling: identity up to JADOO_CLIP_START, then a rational curve that
 * reaches full scale only asymptotically. Continuous with slope 1 at the joint. */
static inline float soft_ceiling(float x, uint32_t *hits)
{
    const float a = x < 0.0f ? -x : x;
    if (a <= JADOO_CLIP_START)
        return x;
    (*hits)++;
    const float span = 1.0f - JADOO_CLIP_START;
    const float d = (a - JADOO_CLIP_START) / span;
    const float y = JADOO_CLIP_START + span * (d / (1.0f + d));
    return x < 0.0f ? -y : y;
}

static void process_core(jadoo_t *e, float *buf, size_t frames)
{
    const uint32_t ch = e->channelCount;
    const uint32_t mbCh = ch < JADOO_MAX_MB_CH ? ch : JADOO_MAX_MB_CH;
    uint32_t hits = 0;

    for (size_t f = 0; f < frames; f++)
    {
        const float pre = ramp_next(&e->pre);
        const float post = ramp_next(&e->post);
        float mix = 0.0f;
        if (e->mbRunning)
        {
            mix = ramp_next(&e->mbMix);
            if (e->mbAmt.left)
            {
                mb_set_amount(e, ramp_next(&e->mbAmt));
            }
        }
        float *fr = buf + f * ch;
        for (uint32_t c = 0; c < ch; c++)
        {
            float x = fr[c] * pre;
            if (e->mbRunning && c < mbCh)
            {
                mb_channel_t *m = &e->mb[c];
                const double xd = (double)x;
                double lo = biquad_run(&e->lp1, &m->st[MB_LO], xd);
                lo = biquad_run(&e->lp1, &m->st[MB_LO + 1], lo);
                double rest = biquad_run(&e->hp1, &m->st[MB_REST], xd);
                rest = biquad_run(&e->hp1, &m->st[MB_REST + 1], rest);
                double mid = biquad_run(&e->lp2, &m->st[MB_MID], rest);
                mid = biquad_run(&e->lp2, &m->st[MB_MID + 1], mid);
                double high = biquad_run(&e->hp2, &m->st[MB_HIGH], rest);
                high = biquad_run(&e->hp2, &m->st[MB_HIGH + 1], high);
                double la = biquad_run(&e->lp2, &m->st[MB_LOAP_LP], lo);
                la = biquad_run(&e->lp2, &m->st[MB_LOAP_LP + 1], la);
                double lb = biquad_run(&e->hp2, &m->st[MB_LOAP_HP], lo);
                lb = biquad_run(&e->hp2, &m->st[MB_LOAP_HP + 1], lb);
                const float mf = (float)mid;
                /* level detector in dB, attack/release smoothing */
                const float a = (mf < 0.0f ? -mf : mf) + 1e-9f;
                const float lvl = 6.0205999f * fast_log2(a);
                const float k = lvl > m->lvl ? e->mbAtk : e->mbRel;
                m->lvl = k * m->lvl + (1.0f - k) * lvl;
                /* soft-knee gain computer (ratio >= 1.1: reduction only) */
                const float over = m->lvl - JADOO_MB_THRESHOLD_DB;
                float gr;
                if (2.0f * over < -JADOO_MB_KNEE_DB)
                    gr = 0.0f;
                else if (2.0f * over > JADOO_MB_KNEE_DB)
                    gr = e->mbRatioK * over;
                else
                {
                    const float t = over + 0.5f * JADOO_MB_KNEE_DB;
                    gr = e->mbRatioK * t * t / (2.0f * JADOO_MB_KNEE_DB);
                }
                const float g = db_to_linear(gr) * e->mbStaticLin;
                /* recombine with the gain on the mid band alone, then blend with
                 * the untouched input by mix: the processed path is a phase-shifted
                 * (all-pass) copy of the input, so switching to it must be a
                 * crossfade, never a jump. mix 0 is the exact input. */
                const float proc = (float)(la + lb + high) + g * mf;
                x += mix * (proc - x);
            }
            x *= post;
            fr[c] = soft_ceiling(x, &hits);
        }
    }
    e->clipHits += hits;

    if (e->mbRunning)
    {
        /* keep decaying filter tails out of the denormal range */
        for (uint32_t c = 0; c < mbCh; c++)
        {
            biquad_s *s = e->mb[c].st;
            for (int i = 0; i < MB_STATES; i++)
            {
                if (s[i].z1 < 1e-30 && s[i].z1 > -1e-30)
                    s[i].z1 = 0.0;
                if (s[i].z2 < 1e-30 && s[i].z2 > -1e-30)
                    s[i].z2 = 0.0;
            }
        }
        if (e->mbMix.left == 0 && e->mbMix.cur == 0.0f && e->mbMix.target == 0.0f)
            e->mbRunning = 0;
    }
}

static int chain_is_identity(const jadoo_t *e)
{
    return !e->mbRunning && ramp_settled_at(&e->pre, 1.0f) && ramp_settled_at(&e->post, 1.0f);
}

static inline int16_t sat16(float x)
{
    x += x >= 0.0f ? 0.5f : -0.5f;
    if (x > 32767.0f)
        return 32767;
    if (x < -32768.0f)
        return -32768;
    return (int16_t)x;
}

static inline int32_t sat32(double x)
{
    x += x >= 0.0 ? 0.5 : -0.5;
    if (x >= 2147483647.0)
        return INT32_MAX;
    if (x <= -2147483648.0)
        return INT32_MIN;
    return (int32_t)x;
}

static inline int32_t sat24(float x)
{
    x += x >= 0.0f ? 0.5f : -0.5f;
    if (x > 8388607.0f)
        return 8388607;
    if (x < -8388608.0f)
        return -8388608;
    return (int32_t)x;
}

static inline int32_t load24(const uint8_t *p)
{
    int32_t v = (int32_t)((uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16));
    if (v & 0x800000)
        v -= 0x1000000; /* sign extend without shifting a negative value */
    return v;
}

static inline void store24(uint8_t *p, int32_t v)
{
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
    p[2] = (uint8_t)((v >> 16) & 0xFF);
}

/* Everything works on normalized floats (1.0 = full scale). 8.24 is Q8.23 as
 * in the Android mixer: 1.0 = 1 << 23, the top bits are headroom. */
static void load_chunk(const jadoo_t *e, const void *in, float *tmp, size_t first, size_t n)
{
    const size_t ch = e->channelCount, cnt = n * ch, off = first * ch;
    switch (e->format)
    {
    case AUDIO_FORMAT_PCM_16_BIT:
    {
        const int16_t *s = (const int16_t *)in + off;
        for (size_t i = 0; i < cnt; i++)
            tmp[i] = (float)s[i] * (1.0f / 32768.0f);
        break;
    }
    case AUDIO_FORMAT_PCM_FLOAT:
    {
        const float *s = (const float *)in + off;
        for (size_t i = 0; i < cnt; i++)
            tmp[i] = s[i];
        break;
    }
    case AUDIO_FORMAT_PCM_32_BIT:
    {
        const int32_t *s = (const int32_t *)in + off;
        for (size_t i = 0; i < cnt; i++)
            tmp[i] = (float)((double)s[i] * (1.0 / 2147483648.0));
        break;
    }
    case AUDIO_FORMAT_PCM_8_24_BIT:
    {
        const int32_t *s = (const int32_t *)in + off;
        for (size_t i = 0; i < cnt; i++)
            tmp[i] = (float)s[i] * (1.0f / 8388608.0f);
        break;
    }
    default: /* packed 24 */
    {
        const uint8_t *s = (const uint8_t *)in + off * 3;
        for (size_t i = 0; i < cnt; i++)
            tmp[i] = (float)load24(s + i * 3) * (1.0f / 8388608.0f);
        break;
    }
    }
}

static void store_chunk(const jadoo_t *e, void *out, const float *tmp, size_t first, size_t n, int acc)
{
    const size_t ch = e->channelCount, cnt = n * ch, off = first * ch;
    switch (e->format)
    {
    case AUDIO_FORMAT_PCM_16_BIT:
    {
        int16_t *d = (int16_t *)out + off;
        for (size_t i = 0; i < cnt; i++)
            d[i] = sat16(tmp[i] * 32768.0f + (acc ? (float)d[i] : 0.0f));
        break;
    }
    case AUDIO_FORMAT_PCM_FLOAT:
    {
        float *d = (float *)out + off;
        for (size_t i = 0; i < cnt; i++)
            d[i] = acc ? d[i] + tmp[i] : tmp[i];
        break;
    }
    case AUDIO_FORMAT_PCM_32_BIT:
    {
        int32_t *d = (int32_t *)out + off;
        for (size_t i = 0; i < cnt; i++)
            d[i] = sat32((double)tmp[i] * 2147483648.0 + (acc ? (double)d[i] : 0.0));
        break;
    }
    case AUDIO_FORMAT_PCM_8_24_BIT:
    {
        int32_t *d = (int32_t *)out + off;
        for (size_t i = 0; i < cnt; i++)
            d[i] = sat32((double)tmp[i] * 8388608.0 + (acc ? (double)d[i] : 0.0));
        break;
    }
    default:
    {
        uint8_t *d = (uint8_t *)out + off * 3;
        for (size_t i = 0; i < cnt; i++)
            store24(d + i * 3, sat24(tmp[i] * 8388608.0f + (acc ? (float)load24(d + i * 3) : 0.0f)));
        break;
    }
    }
}

static int32_t fx_process(effect_handle_t self, audio_buffer_t *in, audio_buffer_t *out)
{
    jadoo_t *e = (jadoo_t *)self;
    if (e == NULL || in == NULL || out == NULL || in->raw == NULL || out->raw == NULL)
        return -EINVAL;
    if (!e->configured)
        return -EINVAL;

    const size_t frames = in->frameCount < out->frameCount ? in->frameCount : out->frameCount;
    const int acc = e->accessMode == EFFECT_BUFFER_ACCESS_ACCUMULATE;
    const size_t frameBytes = (e->format == AUDIO_FORMAT_PCM_16_BIT) ? 2u * e->channelCount
                              : (e->format == AUDIO_FORMAT_PCM_24_BIT_PACKED) ? 3u * e->channelCount
                                                                              : 4u * e->channelCount;

    update_requests(e);
    e->processCalls++;

    if (chain_is_identity(e) && !acc)
    {
        /* nothing to do: bit-exact passthrough */
        if (in->raw != out->raw)
            memcpy(out->raw, in->raw, frames * frameBytes);
    }
    else
    {
        float tmp[JADOO_CHUNK_SAMPLES];
        const size_t maxFrames = JADOO_CHUNK_SAMPLES / e->channelCount;
        for (size_t first = 0; first < frames; first += maxFrames)
        {
            size_t n = frames - first;
            if (n > maxFrames)
                n = maxFrames;
            load_chunk(e, in->raw, tmp, first, n);
            process_core(e, tmp, n);
            store_chunk(e, out->raw, tmp, first, n, acc);
        }
    }
    /* After DISABLE the framework keeps calling until we answer -ENODATA, so
     * the last buffer is still processed above. */
    return atomic_load_explicit(&e->enabled, memory_order_relaxed) ? 0 : -ENODATA;
}

/* ------------------------------------------------------------- command --- */
static int reply_ok(uint32_t *replySize, void *pReplyData, uint32_t need)
{
    return replySize != NULL && pReplyData != NULL && *replySize >= need;
}

static void reply_status(uint32_t *replySize, void *pReplyData, int32_t status)
{
    if (reply_ok(replySize, pReplyData, sizeof(int32_t)))
    {
        *(int32_t *)pReplyData = status;
        *replySize = sizeof(int32_t);
    }
}

static uint32_t count_channels(uint32_t mask)
{
    /* works for position masks and index masks; bits 30..31 are the
     * representation tag, not channels */
    return (uint32_t)__builtin_popcount(mask & 0x3FFFFFFFu);
}

static int format_supported(uint8_t fmt)
{
    return fmt == AUDIO_FORMAT_PCM_16_BIT || fmt == AUDIO_FORMAT_PCM_FLOAT ||
           fmt == AUDIO_FORMAT_PCM_32_BIT || fmt == AUDIO_FORMAT_PCM_8_24_BIT ||
           fmt == AUDIO_FORMAT_PCM_24_BIT_PACKED;
}

static int32_t do_set_config(jadoo_t *e, const effect_config_t *cfg)
{
    const buffer_config_t *in = &cfg->inputCfg;
    const buffer_config_t *out = &cfg->outputCfg;

    /* This effect does not convert anything: input and output must match. */
    if (in->samplingRate != out->samplingRate || in->samplingRate == 0)
        return -EINVAL;
    if (in->format != out->format || !format_supported(in->format))
        return -EINVAL;
    uint32_t ch = count_channels(in->channels);
    if (ch == 0 || ch != count_channels(out->channels) || ch > JADOO_MAX_CH)
        return -EINVAL;
    if (out->accessMode != EFFECT_BUFFER_ACCESS_WRITE &&
        out->accessMode != EFFECT_BUFFER_ACCESS_ACCUMULATE)
        return -EINVAL;

    e->config = *cfg;
    e->sampleRate = in->samplingRate;
    e->channelCount = ch;
    e->format = in->format;
    e->accessMode = out->accessMode;
    e->configured = 1;
    mb_design(e); /* sample rate may have changed: redo filters, restart cleanly */
    snap_all(e);
    LOGI("config: %u Hz, %u ch, fmt %u, acc %u", e->sampleRate, e->channelCount,
         (unsigned)e->format, (unsigned)e->accessMode);
    return 0;
}

static uint32_t padded(uint32_t n)
{
    return (n + 3u) & ~3u;
}

static int32_t do_set_param(jadoo_t *e, uint32_t cmdSize, const effect_param_t *p)
{
    if (cmdSize < sizeof(effect_param_t) || p->psize != sizeof(int32_t))
        return -EINVAL;
    const uint64_t need = (uint64_t)sizeof(effect_param_t) + padded(p->psize) + p->vsize;
    if ((uint64_t)cmdSize < need)
        return -EINVAL;

    int32_t id;
    memcpy(&id, p->data, sizeof id);
    const char *val = p->data + padded(p->psize);

    switch (id)
    {
    case JADOO_PARAM_PRE_GAIN:
    case JADOO_PARAM_POST_GAIN:
    {
        float db;
        if (p->vsize != sizeof db)
            return -EINVAL;
        memcpy(&db, val, sizeof db);
        if (db != db) /* NaN */
            return -EINVAL;
        db = clampf(db, JADOO_GAIN_MIN_DB, JADOO_GAIN_MAX_DB);
        atomic_store_explicit(id == JADOO_PARAM_PRE_GAIN ? &e->preBits : &e->postBits,
                              float_to_bits(db), memory_order_relaxed);
        return 0;
    }
    case JADOO_PARAM_MB_ENABLE:
    {
        int32_t b;
        if (p->vsize != sizeof b)
            return -EINVAL;
        memcpy(&b, val, sizeof b);
        atomic_store_explicit(&e->mbEnable, b != 0, memory_order_relaxed);
        return 0;
    }
    case JADOO_PARAM_MB_AMOUNT:
    {
        float a;
        if (p->vsize != sizeof a)
            return -EINVAL;
        memcpy(&a, val, sizeof a);
        if (a != a)
            return -EINVAL;
        atomic_store_explicit(&e->mbAmtBits, float_to_bits(clampf(a, 0.0f, 1.0f)), memory_order_relaxed);
        return 0;
    }
    case JADOO_PARAM_BYPASS:
    {
        int32_t b;
        if (p->vsize != sizeof b)
            return -EINVAL;
        memcpy(&b, val, sizeof b);
        atomic_store_explicit(&e->bypass, b != 0, memory_order_relaxed);
        return 0;
    }
    default:
        return -EINVAL;
    }
}

static int32_t do_get_param(jadoo_t *e, uint32_t cmdSize, const effect_param_t *p,
                            uint32_t *replySize, effect_param_t *r)
{
    if (cmdSize < sizeof(effect_param_t) + sizeof(int32_t) || p->psize != sizeof(int32_t))
        return -EINVAL;
    if (replySize == NULL || r == NULL || *replySize < sizeof(effect_param_t) + 2 * sizeof(int32_t))
        return -EINVAL;

    int32_t id;
    memcpy(&id, p->data, sizeof id);

    union { float f; int32_t i; } v;
    switch (id)
    {
    case JADOO_PARAM_PRE_GAIN:
        v.f = bits_to_float(atomic_load_explicit(&e->preBits, memory_order_relaxed));
        break;
    case JADOO_PARAM_POST_GAIN:
        v.f = bits_to_float(atomic_load_explicit(&e->postBits, memory_order_relaxed));
        break;
    case JADOO_PARAM_MB_ENABLE:
        v.i = atomic_load_explicit(&e->mbEnable, memory_order_relaxed);
        break;
    case JADOO_PARAM_MB_AMOUNT:
        v.f = bits_to_float(atomic_load_explicit(&e->mbAmtBits, memory_order_relaxed));
        break;
    case JADOO_PARAM_CLIP_HITS:
        v.i = (int32_t)e->clipHits;
        break;
    case JADOO_PARAM_BYPASS:
        v.i = atomic_load_explicit(&e->bypass, memory_order_relaxed);
        break;
    case JADOO_PARAM_VERSION:
        v.i = JADOO_ENGINE_VERSION;
        break;
    case JADOO_PARAM_SAMPLE_RATE:
        v.i = (int32_t)e->sampleRate;
        break;
    case JADOO_PARAM_CHANNELS:
        v.i = (int32_t)e->channelCount;
        break;
    case JADOO_PARAM_FORMAT:
        v.i = (int32_t)e->format;
        break;
    case JADOO_PARAM_PROCESS_CALLS:
        v.i = (int32_t)e->processCalls;
        break;
    default:
        return -EINVAL;
    }
    if (r != p)
    {
        r->psize = p->psize;
        memcpy(r->data, p->data, sizeof(int32_t));
    }
    r->vsize = sizeof v;
    memcpy(r->data + padded(r->psize), &v, sizeof v);
    r->status = 0;
    *replySize = (uint32_t)(sizeof(effect_param_t) + padded(r->psize) + r->vsize);
    return 0;
}

static int32_t fx_command(effect_handle_t self, uint32_t cmdCode, uint32_t cmdSize, void *pCmdData,
                          uint32_t *replySize, void *pReplyData)
{
    jadoo_t *e = (jadoo_t *)self;
    if (e == NULL)
        return -EINVAL;

    switch (cmdCode)
    {
    case EFFECT_CMD_INIT:
        reset_state(e);
        reply_status(replySize, pReplyData, 0);
        return 0;

    case EFFECT_CMD_SET_CONFIG:
        if (pCmdData == NULL || cmdSize != sizeof(effect_config_t) ||
            !reply_ok(replySize, pReplyData, sizeof(int32_t)))
            return -EINVAL;
        reply_status(replySize, pReplyData, do_set_config(e, (const effect_config_t *)pCmdData));
        return 0;

    case EFFECT_CMD_GET_CONFIG:
        if (!e->configured || !reply_ok(replySize, pReplyData, sizeof(effect_config_t)))
            return -EINVAL;
        memcpy(pReplyData, &e->config, sizeof(effect_config_t));
        *replySize = sizeof(effect_config_t);
        return 0;

    case EFFECT_CMD_RESET:
        snap_all(e);
        reply_status(replySize, pReplyData, 0);
        return 0;

    case EFFECT_CMD_ENABLE:
        atomic_store_explicit(&e->enabled, 1, memory_order_relaxed);
        reply_status(replySize, pReplyData, 0);
        return 0;

    case EFFECT_CMD_DISABLE:
        atomic_store_explicit(&e->enabled, 0, memory_order_relaxed);
        reply_status(replySize, pReplyData, 0);
        return 0;

    case EFFECT_CMD_SET_PARAM:
        if (pCmdData == NULL || !reply_ok(replySize, pReplyData, sizeof(int32_t)))
            return -EINVAL;
        reply_status(replySize, pReplyData, do_set_param(e, cmdSize, (const effect_param_t *)pCmdData));
        return 0;

    case EFFECT_CMD_GET_PARAM:
    {
        if (pCmdData == NULL || pReplyData == NULL || cmdSize < sizeof(effect_param_t))
            return -EINVAL;
        int32_t st = do_get_param(e, cmdSize, (const effect_param_t *)pCmdData, replySize,
                                  (effect_param_t *)pReplyData);
        if (st != 0)
        {
            /* parameter errors travel in the reply, not in the return value */
            if (replySize != NULL && *replySize >= sizeof(effect_param_t))
            {
                effect_param_t *r = (effect_param_t *)pReplyData;
                r->status = st;
                r->psize = 0;
                r->vsize = 0;
                *replySize = sizeof(effect_param_t);
                return 0;
            }
            return -EINVAL;
        }
        return 0;
    }

    /* commands this effect has nothing to do for; the framework only sends
     * them when the descriptor flags ask for them, so they are harmless */
    case EFFECT_CMD_SET_PARAM_DEFERRED:
    case EFFECT_CMD_SET_PARAM_COMMIT:
    case EFFECT_CMD_SET_DEVICE:
    case EFFECT_CMD_SET_VOLUME:
    case EFFECT_CMD_SET_AUDIO_MODE:
    case EFFECT_CMD_SET_INPUT_DEVICE:
    case EFFECT_CMD_SET_AUDIO_SOURCE:
    case EFFECT_CMD_OFFLOAD:
        reply_status(replySize, pReplyData, 0);
        return 0;

    default:
        return -EINVAL;
    }
}

static int32_t fx_get_descriptor(effect_handle_t self, effect_descriptor_t *pDescriptor)
{
    (void)self;
    if (pDescriptor == NULL)
        return -EINVAL;
    *pDescriptor = jadoo_descriptor;
    return 0;
}

static const struct effect_interface_s jadoo_interface =
{
    fx_process,
    fx_command,
    fx_get_descriptor,
    NULL
};

/* ------------------------------------------------------------- library --- */
static int32_t lib_create(const effect_uuid_t *uuid, int32_t sessionId, int32_t ioId,
                          effect_handle_t *pEffect)
{
    if (uuid == NULL || pEffect == NULL)
        return -EINVAL;
    if (!uuid_equals(uuid, &jadoo_descriptor.uuid))
        return -ENOENT;
    jadoo_t *e = (jadoo_t *)calloc(1, sizeof(jadoo_t));
    if (e == NULL)
        return -ENOMEM;
    e->itfe = &jadoo_interface;
    reset_state(e);
    *pEffect = (effect_handle_t)e;
    LOGI("create: session %d, io %d", (int)sessionId, (int)ioId);
    return 0;
}

static int32_t lib_release(effect_handle_t handle)
{
    if (handle == NULL)
        return -EINVAL;
    LOGI("release");
    free(handle);
    return 0;
}

static int32_t lib_get_descriptor(const effect_uuid_t *uuid, effect_descriptor_t *pDescriptor)
{
    if (uuid == NULL || pDescriptor == NULL)
        return -EINVAL;
    if (!uuid_equals(uuid, &jadoo_descriptor.uuid))
        return -ENOENT;
    *pDescriptor = jadoo_descriptor;
    return 0;
}

__attribute__((visibility("default"))) audio_effect_library_t AUDIO_EFFECT_LIBRARY_INFO_SYM =
{
    .tag = AUDIO_EFFECT_LIBRARY_TAG,
    .version = EFFECT_LIBRARY_API_VERSION,
    .name = "JadOO DSP native engine",
    .implementor = "JadOO",
    .create_effect = lib_create,
    .release_effect = lib_release,
    .get_descriptor = lib_get_descriptor,
};

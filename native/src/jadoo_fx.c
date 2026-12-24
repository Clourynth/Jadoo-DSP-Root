/*
 * JadOO DSP native effect library (engine v4: pre gain, 15-band EQ, Mobile Bass,
 * limiter, post gain)
 *
 * A legacy-API (effect_handle_t, HIDL effect HAL) audio effect library that is
 * attached to the global output mix (session 0), the same way the JamesDSP
 * module does.
 *
 * The signal path is a port of Android's DynamicsProcessing frequency-domain
 * engine (AOSP frameworks/av media/libeffects/dynamicsproc/dsp/DPFrequency.cpp,
 * Apache-2.0), restricted to the stages the matching JadOO features use, with
 * the same numbers the app feeds DynamicsProcessing in DspEngine.kt:
 *
 *   per channel, STFT with a sqrt(flat-top Hann) window, hop = block / 2,
 *   block = smallest power of two >= 42 ms
 *     PreEQ     15 EQ bands (graphic EQ + parametric EQ response, summed by the
 *               app) plus the input gain (pre gain) on every bin
 *     MBC       Mobile Bass bands (90 Hz / 300 Hz / 20 kHz), energy detector,
 *               block-rate attack/release, soft-knee compressor
 *     PostEQ    Mobile Bass lift on the 90..300 Hz bins
 *     limiter   energy detector after the stages above, block-rate attack/
 *               release, linked across channels (minimum), applied together
 *               with the limiter's post gain (post gain) in the last stage
 *
 * Nothing else is added: no gain ramps, no output clipper.
 *
 * The structure follows the effect-library skeleton published by James34602
 * (JamesDSPManager/Tutorials, Apache-2.0). The AOSP effect API definitions are
 * in third_party/essential.h (Apache-2.0, same source).
 *
 * Parameters (effect_param_t, psize = 4, int32 parameter id):
 *   0x0002  bypass            int32   0 chain, 1 bypass, 2 psychoacoustic bass only (no latency)  get/set
 *   0x0010  pre gain, dB      float   [-12, +12]    get/set
 *   0x0011  post gain, dB     float   [-12, +12]    get/set
 *   0x0012  limiter threshold float   dBFS          get/set
 *   0x0013  limiter shape     3 floats: attack ms, release ms, ratio   get/set
 *   0x0030  EQ gains, dB      30 floats: 15 left then 15 right [-15, +15]  set
 *   0x0040  MBC band count    int32   0..32 (0 = MBC off)        set
 *   0x0041  MBC band          11 floats: index, then cutoff Hz, attack ms, release ms, ratio,
 *                             threshold dB, knee dB, noise gate dB, expander ratio, pre dB, post dB  set
 *   0x0042  PostEQ            9 floats: enabled, then 4 x (cutoff Hz, gain dB)  set
 *   0x0050  frame duration    float ms (2..100, default 42): block = smallest pow2 >= ms  set/get
 *   0x0060  psychoacoustic bass  14 floats: enabled, floor Hz, ceil Hz, final high-pass Hz, amount,
 *                             2nd-harmonic drive, 3rd-harmonic drive, blend, limiter ceiling (0 = off), dry high-pass Hz (0 = off),
 *                             leveler target dB, leveler max boost dB (0 = off)  set
 *                             (experimental: NLD bass enhancer after "bankstown", see
 *                             experimental/nldbass; no added latency, keeps the original bass)
 *   0x0061  psychoacoustic bass, right channel  14 floats: split (0 = right follows 0x0060, stereo only), then the
 *                             same 13 fields as 0x0060 after 'enabled'; with split the 0x0060 table drives the left channel  set
 *   0x0100  engine version    int32                 get
 *   0x0101  sample rate       int32                 get
 *   0x0102  channel count     int32                 get
 *   0x0103  audio format      int32                 get
 *   0x0104  process calls     int32 (wraps)         get
 *   0x0105  reserved (0)      int32                 get
 *   0x0106  block size        int32                 get
 */
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <math.h>
#include <stdatomic.h>

#include "essential.h"
#include "../experimental/nldbass/nldbass.h"
#include "../experimental/jeq/jeq.h"

#define JADOO_ENGINE_VERSION 16

static atomic_int g_live; /* diagnostic build: live instances in this process */
#define JADOO_GAIN_MIN_DB (-12.0f)
#define JADOO_GAIN_MAX_DB (12.0f)
#define JADOO_CHUNK_SAMPLES 16384 /* samples (frames * channels) converted at a time */
#define JADOO_MAX_CH 32

/* DPFrequency constants */
#define JADOO_FRAME_MS 42.0f       /* default preferred frame duration (what the app asks of DP) */
#define JADOO_FRAME_MS_MIN 2.0f
#define JADOO_FRAME_MS_MAX 100.0f
#define JADOO_MIN_BLOCK 8
#define JADOO_MAX_BLOCK 16384
#define JADOO_MIN_ENVELOPE 1e-6f

/* PreEQ band grid (EqBands.cutoffFrequencies) */
#define JADOO_EQ_BANDS 15
static const float jadoo_eq_cutoff[JADOO_EQ_BANDS] = {
    31.6f, 50.2f, 79.4f, 126.5f, 200.0f, 316.2f, 502.0f, 794.0f,
    1265.0f, 2000.0f, 3162.0f, 5020.0f, 7937.0f, 12649.0f, 20000.0f
};
#define JADOO_EQ_MIN_DB (-15.0f)
#define JADOO_EQ_MAX_DB (15.0f)

/* The limiter DspEngine builds for the plain case (neither Pure HDR nor Tube
 * Warmth): attack 12 ms, release 90 ms, ratio 10:1, threshold -0.3 dBFS plus the
 * headroom offset the app computes. */
#define JADOO_LIM_ATTACK_MS 12.0f
#define JADOO_LIM_RELEASE_MS 90.0f
#define JADOO_LIM_RATIO 10.0f
#define JADOO_EQ_CH 2 /* DynamicsProcessing is built with two channels: left, right */
#define JADOO_LIM_DEFAULT_THRESHOLD_DB (-0.3f)

/* The MBC band table and the PostEQ come from the app (DspEngine.planMbc and the
 * PostEQ configurators), so every feature that uses them is a table, not code. */
#define JADOO_MBC_MAX 32
#define JADOO_MBC_FIELDS 10 /* cutoff, attack, release, ratio, threshold, knee, gate, expander, pre, post */
#define JADOO_POST_EQ_BANDS 4

enum
{
    JADOO_PARAM_BYPASS = 0x0002,
    JADOO_PARAM_PRE_GAIN = 0x0010,
    JADOO_PARAM_POST_GAIN = 0x0011,
    JADOO_PARAM_LIM_THRESHOLD = 0x0012,
    JADOO_PARAM_LIM_SHAPE = 0x0013,
    JADOO_PARAM_EQ_GAINS = 0x0030,
    JADOO_PARAM_MBC_COUNT = 0x0040,
    JADOO_PARAM_MBC_BAND = 0x0041,
    JADOO_PARAM_POST_EQ = 0x0042,
    JADOO_PARAM_FRAME_MS = 0x0050, /* preferred frame duration, ms (float) */
    JADOO_PARAM_PSY_BASS = 0x0060, /* psychoacoustic bass table (13 floats) */
    JADOO_PARAM_PSY_BASS_R = 0x0061, /* psychoacoustic bass, right channel table (split flag + 13 floats) */
    JADOO_PARAM_JEQ = 0x0070, /* zero-latency 15-band equalizer + limiters (JEQ_FIELDS floats) */
    JADOO_PARAM_VERSION = 0x0100,
    JADOO_PARAM_SAMPLE_RATE = 0x0101,
    JADOO_PARAM_CHANNELS = 0x0102,
    JADOO_PARAM_FORMAT = 0x0103,
    JADOO_PARAM_PROCESS_CALLS = 0x0104,
    JADOO_PARAM_RESERVED = 0x0105,
    JADOO_PARAM_BLOCK = 0x0106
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

/* Deviation (labelled): the flag says INSERT_LAST. With INSERT_FIRST the position in the session-0 chain follows the
 * order in which the effects were created, and when the app started before the Dolby service this effect ended up
 * BEFORE the Dolby effect, which then reprocessed the output (distortion until the effect was recreated). INSERT_LAST
 * keeps it behind the effects that ask for the first positions, whatever the start order. (JamesDSP uses INSERT_FIRST.) */
static const effect_descriptor_t jadoo_descriptor =
{
    JADOO_TYPE_UUID,
    JADOO_IMPL_UUID,
    EFFECT_CONTROL_API_VERSION,
    EFFECT_FLAG_TYPE_INSERT | EFFECT_FLAG_INSERT_LAST,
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
/* One MBC band as DynamicsProcessing.MbcBand holds it. */
typedef struct
{
    float cutoffHz;
    float attackMs, releaseMs;
    float ratio, threshold, knee, noiseGate, expander;
    float preGainDb, postGainDb;
    float thetaAtt, thetaRel; /* block-rate smoothing coefficients */
    float preLin;
    int binStart, binStop;
} mbc_band_t;

/* Per channel STFT state. */
typedef struct
{
    float *in;    /* N: previous hop followed by the hop being collected */
    float *ring;  /* 4N: finished output samples, DP's cBOutput circular buffer */
    uint32_t rd, wr, cnt; /* ring read / write index and fill */
    float *tail;  /* H: overlap-add tail of the last block               */
    float *sre, *sim; /* H + 1: spectrum between the first and the last stages */
    uint32_t fill;
    float env[JADOO_MBC_MAX]; /* MBC envelope state per band */
    float limEnv;              /* limiter envelope state */
    float limFactor;           /* limiter gain of this block, before linking */
} stft_ch_t;

/* --------------------------------------------------------------- state --- */
#define JADOO_PSY_FIELDS 13

typedef struct
{
    const struct effect_interface_s *itfe; /* must stay the first member */
    atomic_int enabled;
    atomic_uint preBits;   /* requested pre gain, dB, as float bits  */
    atomic_uint postBits;  /* requested post gain, dB                */
    atomic_uint limThrBits; /* limiter threshold, dBFS               */
    atomic_uint eqBits[JADOO_EQ_CH][JADOO_EQ_BANDS]; /* EQ band gains, dB, float bits */
    atomic_uint limAtkBits, limRelBits, limRatioBits;
    atomic_int mbcCount;                                /* requested MBC band count */
    atomic_uint mbcReq[JADOO_MBC_MAX][JADOO_MBC_FIELDS]; /* requested bands, float bits */
    atomic_int postOn;                                  /* requested PostEQ enable   */
    atomic_uint postReq[JADOO_POST_EQ_BANDS][2];        /* cutoff, gain float bits   */
    atomic_int bypass;
    atomic_uint frameMsBits; /* requested frame duration, ms, float bits */
    atomic_uint jeqReq[JEQ_FIELDS];       /* zero-latency equalizer table (float bits), field 0 = enabled */
    atomic_int psyOn;                     /* psychoacoustic bass requested */
    atomic_int psySplit;                  /* nonzero: the right channel has its own table (psyReqR); stereo only */
    atomic_uint psyReqR[JADOO_PSY_FIELDS]; /* same fields as psyReq, for the right channel */
    atomic_uint psyReq[JADOO_PSY_FIELDS]; /* floor, ceil, final hp, amount, 2nd drive, 3rd drive, blend, limiter ceiling, dry high-pass Hz, leveler target dB, leveler max boost dB, dynamic headroom on, dynamic margin dB (float bits) */
    uint32_t curBlock;       /* block size currently configured for */

    int configured;
    effect_config_t config;
    uint32_t sampleRate;
    uint32_t channelCount;
    uint8_t format;
    uint8_t accessMode;

    /* everything below is touched only from process()/command() under the
     * framework's per-effect lock */
    uint32_t block, hop; /* N and N / 2 */
    float windowRms;
    float *mem;          /* one allocation, carved up below */
    float *win;          /* N sqrt(flat-top Hann)               */
    float *cosT, *sinT;  /* N / 2 twiddles                      */
    float *re, *im;      /* N scratch spectrum                  */
    float *preFac[JADOO_EQ_CH]; /* N / 2 PreEQ factors per channel  */
    int preUnityCh[JADOO_EQ_CH];
    float *postFac;      /* N / 2 PostEQ factors                */
    uint16_t *rev;       /* bit reversal                        */
    stft_ch_t ch[JADOO_MAX_CH];
    float *chMem;        /* per channel buffers                 */

    mbc_band_t band[JADOO_MBC_MAX];
    int nBands;
    int eqStart[JADOO_EQ_BANDS], eqStop[JADOO_EQ_BANDS];
    float limTheta[2];   /* attack, release */
    float limAtkMs, limRelMs;

    /* last applied parameters */
    int pValid;
    unsigned cPre, cPost, cThr;
    int cMbcCount, cPostOn;
    unsigned cMbc[JADOO_MBC_MAX][JADOO_MBC_FIELDS];
    unsigned cPostEq[JADOO_POST_EQ_BANDS][2];
    unsigned cEq[JADOO_EQ_CH][JADOO_EQ_BANDS];
    unsigned cAtk, cRel, cRatio;
    float limThr, limRatio;
    int mbOn;
    int postEqOn;
    float outGain;
    int diagLogged; /* diagnostic build: first process call after ENABLE was logged */
    int lastMode;  /* bypass mode of the previous process call: 0 chain, 1 bypass, 2 psychoacoustic bass only */

    uint32_t processCalls;

    /* psychoacoustic bass (created and freed on the audio thread, like the STFT buffers) */
    nldbass_t *psy;          /* all channels share one parameter set (linked) */
    nldbass_t *psyL, *psyR;  /* split: one mono instance per channel of a stereo stream */
    unsigned cPsy[JADOO_PSY_FIELDS], cPsyR[JADOO_PSY_FIELDS];
    int cPsySplit;
    int psyFailed;           /* creation failed: do not retry until the request changes */

    /* zero-latency equalizer (created, designed and freed on the audio thread, like the psychoacoustic bass) */
    jeq_t *jeq;
    unsigned cJeq[JEQ_FIELDS];
    int jeqFailed;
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

/* log2 for x > 0 without libm: exponent from the float bits, mantissa folded
 * into [sqrt(2)/2, sqrt(2)) and ln(m) = 2 atanh((m - 1) / (m + 1)) as a short
 * series (error about 1e-7). */
static inline float fast_log2(float x)
{
    uint32_t i;
    float m;
    memcpy(&i, &x, sizeof i);
    int e = (int)((i >> 23) & 255u) - 127;
    i = (i & 0x007FFFFFu) | 0x3F800000u;
    memcpy(&m, &i, sizeof m);
    if (m > 1.41421356f)
    {
        m *= 0.5f;
        e += 1;
    }
    const double z = ((double)m - 1.0) / ((double)m + 1.0);
    const double z2 = z * z;
    const double ln = 2.0 * z * (1.0 + z2 * (1.0 / 3.0 + z2 * (1.0 / 5.0 + z2 * (1.0 / 7.0 + z2 * (1.0 / 9.0 + z2 * (1.0 / 11.0))))));
    return (float)((double)e + ln * 1.4426950408889634);
}

static float linear_to_db(float x)
{
    return 6.0205999132796239f * fast_log2(x);
}

/* sqrt without libm: bit-trick start, Newton refinement */
static double my_sqrt(double x)
{
    if (!(x > 0.0))
        return 0.0;
    uint64_t i;
    memcpy(&i, &x, sizeof i);
    i = 0x1FF7A3BEA91D9B1BULL + (i >> 1);
    double y;
    memcpy(&y, &i, sizeof y);
    for (int k = 0; k < 5; k++)
        y = 0.5 * (y + x / y);
    return y;
}

static void taylor_sincos(double x, double *s, double *c)
{
    const double x2 = x * x;
    *s = x * (1 - x2 / 6 * (1 - x2 / 20 * (1 - x2 / 42 * (1 - x2 / 72 * (1 - x2 / 110)))));
    *c = 1 - x2 / 2 * (1 - x2 / 12 * (1 - x2 / 30 * (1 - x2 / 56 * (1 - x2 / 90 * (1 - x2 / 132)))));
}

/* sine and cosine for 0 <= x < 2 pi, folded into the first octant */
static void sincos_full(double x, double *s, double *c)
{
    const double hp = 1.5707963267948966;
    int q = (int)(x / hp);
    double r = x - (double)q * hp;
    double sr, cr;
    if (r > hp * 0.5)
    {
        taylor_sincos(hp - r, &cr, &sr);
    }
    else
    {
        taylor_sincos(r, &sr, &cr);
    }
    switch (q & 3)
    {
    case 0: *s = sr; *c = cr; break;
    case 1: *s = cr; *c = -sr; break;
    case 2: *s = -sr; *c = -cr; break;
    default: *s = -cr; *c = sr; break;
    }
}

/* ----------------------------------------------------------------- FFT --- */
/* In-place radix-2 FFT, forward (e^-i). */
static void fft(const jadoo_t *e, float *re, float *im)
{
    const uint32_t n = e->block;
    for (uint32_t i = 0; i < n; i++)
    {
        const uint32_t j = e->rev[i];
        if (j > i)
        {
            float t = re[i]; re[i] = re[j]; re[j] = t;
            t = im[i]; im[i] = im[j]; im[j] = t;
        }
    }
    for (uint32_t len = 2; len <= n; len <<= 1)
    {
        const uint32_t half = len >> 1, step = n >> __builtin_ctz(len);
        for (uint32_t i = 0; i < n; i += len)
        {
            for (uint32_t k = 0; k < half; k++)
            {
                const float wr = e->cosT[k * step], wi = -e->sinT[k * step];
                const uint32_t a = i + k, b = a + half;
                const float tr = re[b] * wr - im[b] * wi;
                const float ti = re[b] * wi + im[b] * wr;
                re[b] = re[a] - tr;
                im[b] = im[a] - ti;
                re[a] += tr;
                im[a] += ti;
            }
        }
    }
}

/* ------------------------------------------------------- DP configuration - */
/* DPFrequency: bin range of a band from its upper cutoff */
static int bin_stop(const jadoo_t *e, float fc)
{
    int b = (int)(0.5f + fc * (float)e->block / (float)e->sampleRate);
    return b;
}

static uint32_t dp_block_size(uint32_t fs, float frameMs)
{
    uint32_t desired = (uint32_t)(frameMs * (float)fs / 1000.0f);
    uint32_t b = JADOO_MIN_BLOCK;
    while (b < desired && b < JADOO_MAX_BLOCK)
        b <<= 1;
    return b;
}

static size_t chan_stride(const jadoo_t *e)
{
    return (size_t)e->block + 4u * (size_t)e->block + (size_t)e->hop + 2u * ((size_t)e->hop + 1u);
}

static void stft_free(jadoo_t *e)
{
    free(e->mem);
    free(e->chMem);
    free(e->rev);
    e->mem = NULL;
    e->chMem = NULL;
    e->rev = NULL;
    e->block = e->hop = 0;
    e->configured = 0;
}

static void stft_clear(jadoo_t *e)
{
    if (e->chMem != NULL)
        memset(e->chMem, 0, (size_t)e->channelCount * chan_stride(e) * sizeof(float));
    for (uint32_t c = 0; c < e->channelCount; c++)
    {
        e->ch[c].fill = 0;
        e->ch[c].rd = e->ch[c].wr = e->ch[c].cnt = 0;
        e->ch[c].limEnv = 0.0f;
        e->ch[c].limFactor = 1.0f;
        for (int b = 0; b < JADOO_MBC_MAX; b++)
            e->ch[c].env[b] = 0.0f;
    }
}

static void init_bands(jadoo_t *e)
{
    int prevStop = -1;
    for (int b = 0; b < JADOO_EQ_BANDS; b++)
    {
        e->eqStop[b] = bin_stop(e, jadoo_eq_cutoff[b]);
        e->eqStart[b] = prevStop + 1;
        prevStop = e->eqStop[b];
    }
}

static int stft_configure(jadoo_t *e)
{
    stft_free(e);
    e->block = dp_block_size(e->sampleRate, bits_to_float(atomic_load_explicit(&e->frameMsBits, memory_order_relaxed)));
    e->hop = e->block / 2;
    const uint32_t n = e->block, h = e->hop;

    e->mem = (float *)calloc(1, ((size_t)n * 3 + (size_t)n + (size_t)h * 3) * sizeof(float));
    e->chMem = (float *)calloc((size_t)e->channelCount, chan_stride(e) * sizeof(float));
    e->rev = (uint16_t *)calloc(n, sizeof(uint16_t));
    if (e->mem == NULL || e->chMem == NULL || e->rev == NULL)
    {
        stft_free(e);
        return -ENOMEM;
    }
    float *p = e->mem;
    e->win = p; p += n;
    e->re = p; p += n;
    e->im = p; p += n;
    e->cosT = p; p += h;
    e->sinT = p; p += h;
    e->preFac[0] = p; p += h;
    e->preFac[1] = p; p += h;
    e->postFac = p; p += h;

    /* bit reversal */
    uint32_t bits = 0;
    while ((1u << bits) < n)
        bits++;
    for (uint32_t i = 0; i < n; i++)
    {
        uint32_t r = 0;
        for (uint32_t b = 0; b < bits; b++)
            if (i & (1u << b))
                r |= 1u << (bits - 1 - b);
        e->rev[i] = (uint16_t)r;
    }
    /* twiddles and window */
    for (uint32_t k = 0; k < h; k++)
    {
        double s, c;
        sincos_full(6.283185307179586476925 * (double)k / (double)n, &s, &c);
        e->cosT[k] = (float)c;
        e->sinT[k] = (float)s;
    }
    /* RDSP_WINDOW_HANNING_FLAT_TOP with overlap = N / 2 (fill_window in RDsp.h): both
     * ramps use 0.5 * (1 - cos(2 pi k / (2 * overlap - 1))) with k = i, i.e. a
     * symmetric Hann (N - 1 in the denominator), no flat part. The analysis and
     * synthesis window is its square root; windowRms is taken from that
     * square-rooted window, as DPFrequency::configure does. */
    double sq = 0.0;
    for (uint32_t i = 0; i < n; i++)
    {
        double s, c;
        sincos_full(6.283185307179586476925 * (double)i / (double)(n - 1), &s, &c);
        const double w = 0.5 * (1.0 - c);
        e->win[i] = (float)my_sqrt(w);
        sq += (double)e->win[i] * (double)e->win[i];
    }
    double rms = my_sqrt(sq / (double)n);
    e->windowRms = (float)(rms > JADOO_MIN_ENVELOPE ? rms : JADOO_MIN_ENVELOPE);

    for (uint32_t c = 0; c < e->channelCount; c++)
    {
        float *q = e->chMem + (size_t)c * chan_stride(e);
        e->ch[c].in = q;
        e->ch[c].ring = q + n;
        e->ch[c].tail = q + 5u * n;
        e->ch[c].sre = q + 5u * n + h;
        e->ch[c].sim = q + 5u * n + 2u * h + 1u;
    }
    init_bands(e);
    stft_clear(e);
    e->pValid = 0;
    e->configured = 1;
    return 0;
}

/* Rebuild the factor vectors from the requested parameters. Called at the
 * start of every process() call; does nothing unless a request changed. */
static void psy_free(jadoo_t *e)
{
    nldbass_destroy(e->psy);
    nldbass_destroy(e->psyL);
    nldbass_destroy(e->psyR);
    e->psy = NULL;
    e->psyL = NULL;
    e->psyR = NULL;
    e->psyFailed = 0;
}

static void psy_fill_params(const atomic_uint *req, nldbass_params_t *p)
{
    float v[JADOO_PSY_FIELDS];
    for (int i = 0; i < JADOO_PSY_FIELDS; i++)
        v[i] = bits_to_float(atomic_load_explicit(&req[i], memory_order_relaxed));
    p->floor_hz = v[0];
    p->ceil_hz = v[1];
    p->final_hp = v[2];
    p->amount = v[3];
    p->sat_second = v[4];
    p->sat_third = v[5];
    p->blend = v[6];
    p->ceiling = v[7];
    p->dry_hp_hz = v[8];
    p->lv_target_db = v[9];
    p->lv_max_db = v[10];
    p->dyn_on = v[11];
    p->dyn_margin_db = v[12];
}

/* Brings the psychoacoustic bass in line with the request (up to NLDBASS_MAX_CH channels). With a split request
 * on a stereo stream each channel gets its own mono instance (own parameters, leveler and peak measurement);
 * otherwise one instance covers all channels exactly as before. */
static void psy_refresh(jadoo_t *e)
{
    const int want = atomic_load_explicit(&e->psyOn, memory_order_relaxed) != 0 &&
                     e->channelCount >= 1 && e->channelCount <= NLDBASS_MAX_CH;
    if (!want)
    {
        if (e->psy != NULL || e->psyL != NULL || e->psyFailed)
            psy_free(e);
        return;
    }
    const int split = atomic_load_explicit(&e->psySplit, memory_order_relaxed) != 0 && e->channelCount == 2;
    if ((e->psy != NULL || e->psyL != NULL) && split != e->cPsySplit)
        psy_free(e);
    unsigned now[JADOO_PSY_FIELDS], nowR[JADOO_PSY_FIELDS];
    int changed = 0;
    for (int i = 0; i < JADOO_PSY_FIELDS; i++)
    {
        now[i] = atomic_load_explicit(&e->psyReq[i], memory_order_relaxed);
        nowR[i] = atomic_load_explicit(&e->psyReqR[i], memory_order_relaxed);
        if (now[i] != e->cPsy[i] || (split && nowR[i] != e->cPsyR[i]))
            changed = 1;
    }
    nldbass_params_t p;
    const int have = split ? (e->psyL != NULL && e->psyR != NULL) : (e->psy != NULL);
    if (!have)
    {
        if (e->psyFailed && !changed)
            return;
        psy_free(e);
        if (split)
        {
            e->psyL = nldbass_create(e->sampleRate, 1);
            e->psyR = nldbass_create(e->sampleRate, 1);
        }
        else
            e->psy = nldbass_create(e->sampleRate, (int)e->channelCount);
        for (int i = 0; i < JADOO_PSY_FIELDS; i++)
        {
            e->cPsy[i] = now[i];
            e->cPsyR[i] = nowR[i];
        }
        e->cPsySplit = split;
        if ((split && (e->psyL == NULL || e->psyR == NULL)) || (!split && e->psy == NULL))
        {
            psy_free(e);
            e->psyFailed = 1;
            return;
        }
        e->psyFailed = 0;
        psy_fill_params(e->psyReq, &p);
        nldbass_set_params(split ? e->psyL : e->psy, &p);
        if (split)
        {
            psy_fill_params(e->psyReqR, &p);
            nldbass_set_params(e->psyR, &p);
        }
        return;
    }
    if (changed)
    {
        psy_fill_params(e->psyReq, &p);
        nldbass_set_params(split ? e->psyL : e->psy, &p);
        if (split)
        {
            psy_fill_params(e->psyReqR, &p);
            nldbass_set_params(e->psyR, &p);
        }
        for (int i = 0; i < JADOO_PSY_FIELDS; i++)
        {
            e->cPsy[i] = now[i];
            e->cPsyR[i] = nowR[i];
        }
    }
}

/* tmp holds n interleaved frames. */
static void psy_apply(jadoo_t *e, float *tmp, size_t n)
{
    if (e->psyL != NULL && e->psyR != NULL)
    {
        nldbass_process_stride(e->psyL, tmp, tmp, (unsigned)n, 2);
        nldbass_process_stride(e->psyR, tmp + 1, tmp + 1, (unsigned)n, 2);
    }
    else if (e->psy != NULL)
        nldbass_process(e->psy, tmp, tmp, (unsigned)n);
}

static void jeq_free(jadoo_t *e)
{
    jeq_destroy(e->jeq);
    e->jeq = NULL;
    e->jeqFailed = 0;
}

/* Brings the zero-latency equalizer in line with the request: the filters are designed here, once per change. */
static void jeq_refresh(jadoo_t *e)
{
    const unsigned on = atomic_load_explicit(&e->jeqReq[0], memory_order_relaxed);
    const int want = bits_to_float(on) != 0.0f && (e->channelCount == 1 || e->channelCount == 2);
    if (!want)
    {
        if (e->jeq != NULL || e->jeqFailed)
            jeq_free(e);
        return;
    }
    unsigned now[JEQ_FIELDS];
    float t[JEQ_FIELDS];
    int changed = 0;
    for (int i = 0; i < JEQ_FIELDS; i++)
    {
        now[i] = atomic_load_explicit(&e->jeqReq[i], memory_order_relaxed);
        t[i] = bits_to_float(now[i]);
        if (now[i] != e->cJeq[i])
            changed = 1;
    }
    if (e->jeq == NULL)
    {
        if (e->jeqFailed && !changed)
            return;
        e->jeq = jeq_create(e->sampleRate);
        if (e->jeq == NULL)
        {
            e->jeqFailed = 1;
            for (int i = 0; i < JEQ_FIELDS; i++)
                e->cJeq[i] = now[i];
            return;
        }
        e->jeqFailed = 0;
        changed = 1;
    }
    if (changed)
    {
        jeq_set_params(e->jeq, t);
        for (int i = 0; i < JEQ_FIELDS; i++)
            e->cJeq[i] = now[i];
    }
}

static void jeq_apply(jadoo_t *e, float *tmp, size_t n)
{
    if (e->jeq != NULL)
        jeq_process(e->jeq, tmp, (unsigned)n, (int)e->channelCount);
}

static void jeq_apply_output(jadoo_t *e, float *tmp, size_t n)
{
    if (e->jeq != NULL)
        jeq_output(e->jeq, tmp, (unsigned)n, (int)e->channelCount);
}

static void refresh_params(jadoo_t *e)
{
    const unsigned pre = atomic_load_explicit(&e->preBits, memory_order_relaxed);
    const unsigned post = atomic_load_explicit(&e->postBits, memory_order_relaxed);
    const unsigned thr = atomic_load_explicit(&e->limThrBits, memory_order_relaxed);
    const unsigned atk = atomic_load_explicit(&e->limAtkBits, memory_order_relaxed);
    const unsigned rel = atomic_load_explicit(&e->limRelBits, memory_order_relaxed);
    const unsigned rat = atomic_load_explicit(&e->limRatioBits, memory_order_relaxed);
    int mbcCount = atomic_load_explicit(&e->mbcCount, memory_order_relaxed);
    if (mbcCount < 0)
        mbcCount = 0;
    if (mbcCount > JADOO_MBC_MAX)
        mbcCount = JADOO_MBC_MAX;
    const int postOn = atomic_load_explicit(&e->postOn, memory_order_relaxed) != 0;
    unsigned eq[JADOO_EQ_CH][JADOO_EQ_BANDS];
    int same = 1;
    for (int c = 0; c < JADOO_EQ_CH; c++)
        for (int b = 0; b < JADOO_EQ_BANDS; b++)
        {
            eq[c][b] = atomic_load_explicit(&e->eqBits[c][b], memory_order_relaxed);
            if (eq[c][b] != e->cEq[c][b])
                same = 0;
        }
    unsigned mbc[JADOO_MBC_MAX][JADOO_MBC_FIELDS];
    for (int b = 0; b < mbcCount; b++)
        for (int f = 0; f < JADOO_MBC_FIELDS; f++)
        {
            mbc[b][f] = atomic_load_explicit(&e->mbcReq[b][f], memory_order_relaxed);
            if (b >= e->cMbcCount || mbc[b][f] != e->cMbc[b][f])
                same = 0;
        }
    unsigned pq[JADOO_POST_EQ_BANDS][2];
    for (int b = 0; b < JADOO_POST_EQ_BANDS; b++)
        for (int f = 0; f < 2; f++)
        {
            pq[b][f] = atomic_load_explicit(&e->postReq[b][f], memory_order_relaxed);
            if (pq[b][f] != e->cPostEq[b][f])
                same = 0;
        }
    if (e->pValid && same && pre == e->cPre && post == e->cPost && thr == e->cThr && atk == e->cAtk &&
        rel == e->cRel && rat == e->cRatio && mbcCount == e->cMbcCount && postOn == e->cPostOn)
        return;

    /* A different band layout is a fresh MBC, like a rebuilt DynamicsProcessing:
     * envelopes restart. Changes of ratio, gains and the like keep them. */
    int layoutChanged = !e->pValid || mbcCount != e->cMbcCount;
    for (int b = 0; b < mbcCount && !layoutChanged; b++)
        if (mbc[b][0] != e->cMbc[b][0])
            layoutChanged = 1;
    if (layoutChanged)
        for (uint32_t c = 0; c < e->channelCount; c++)
            for (int b = 0; b < JADOO_MBC_MAX; b++)
                e->ch[c].env[b] = 0.0f;

    e->pValid = 1;
    e->cPre = pre;
    e->cPost = post;
    e->cThr = thr;
    e->cAtk = atk;
    e->cRel = rel;
    e->cRatio = rat;
    e->cMbcCount = mbcCount;
    e->cPostOn = postOn;
    for (int c = 0; c < JADOO_EQ_CH; c++)
        for (int b = 0; b < JADOO_EQ_BANDS; b++)
            e->cEq[c][b] = eq[c][b];
    for (int b = 0; b < mbcCount; b++)
        for (int f = 0; f < JADOO_MBC_FIELDS; f++)
            e->cMbc[b][f] = mbc[b][f];
    for (int b = 0; b < JADOO_POST_EQ_BANDS; b++)
        for (int f = 0; f < 2; f++)
            e->cPostEq[b][f] = pq[b][f];

    /* MBC bands */
    {
        const float bps = (float)e->sampleRate / (float)e->hop; /* blocks per second */
        int prevStop = -1;
        e->nBands = mbcCount;
        e->mbOn = mbcCount > 0;
        for (int b = 0; b < mbcCount; b++)
        {
            mbc_band_t *m = &e->band[b];
            m->cutoffHz = bits_to_float(mbc[b][0]);
            m->attackMs = clampf(bits_to_float(mbc[b][1]), 0.1f, 10000.0f);
            m->releaseMs = clampf(bits_to_float(mbc[b][2]), 0.1f, 10000.0f);
            m->ratio = clampf(bits_to_float(mbc[b][3]), 1.0f, 100.0f);
            m->threshold = bits_to_float(mbc[b][4]);
            m->knee = clampf(bits_to_float(mbc[b][5]), 0.0f, 60.0f);
            m->noiseGate = bits_to_float(mbc[b][6]);
            m->expander = clampf(bits_to_float(mbc[b][7]), 1.0f, 100.0f);
            m->preGainDb = bits_to_float(mbc[b][8]);
            m->postGainDb = bits_to_float(mbc[b][9]);
            m->preLin = db_to_linear(m->preGainDb);
            m->binStop = bin_stop(e, m->cutoffHz);
            m->binStart = prevStop + 1;
            prevStop = m->binStop;
            m->thetaAtt = exp2f(-1.4426950408889634f / (m->attackMs * 0.001f * bps));
            m->thetaRel = exp2f(-1.4426950408889634f / (m->releaseMs * 0.001f * bps));
        }
    }

    const uint32_t h = e->hop;
    /* PreEQ factor vectors (DPFrequency::updateParameters): bins inside a band get
     * band gain * input gain, bins above the last band stay at 1.0 */
    const float inDb = clampf(bits_to_float(pre), JADOO_GAIN_MIN_DB, JADOO_GAIN_MAX_DB);
    const float inLin = db_to_linear(inDb);
    for (int c = 0; c < JADOO_EQ_CH; c++)
    {
        float *pf = e->preFac[c];
        for (uint32_t k = 0; k < h; k++)
            pf[k] = 1.0f; /* DP's factor vector starts at 1.0 and only band bins are written */
        for (int b = 0; b < JADOO_EQ_BANDS; b++)
        {
            const float g = clampf(bits_to_float(eq[c][b]), JADOO_EQ_MIN_DB, JADOO_EQ_MAX_DB);
            const float f = db_to_linear(g) * inLin;
            for (int k = e->eqStart[b]; k <= e->eqStop[b] && k < (int)h; k++)
                if (k >= 0)
                    pf[k] = f;
        }
        e->preUnityCh[c] = 1;
        for (uint32_t k = 0; k < h; k++)
            if (pf[k] != 1.0f)
            {
                e->preUnityCh[c] = 0;
                break;
            }
    }

    /* limiter shape: smoothing coefficients at the block rate */
    {
        const float bps = (float)e->sampleRate / (float)e->hop;
        const float a = clampf(bits_to_float(atk), 0.1f, 5000.0f);
        const float r = clampf(bits_to_float(rel), 0.1f, 5000.0f);
        e->limTheta[0] = exp2f(-1.4426950408889634f / (a * 0.001f * bps));
        e->limTheta[1] = exp2f(-1.4426950408889634f / (r * 0.001f * bps));
        e->limRatio = clampf(bits_to_float(rat), 1.0f, 100.0f);
    }

    e->outGain = db_to_linear(clampf(bits_to_float(post), JADOO_GAIN_MIN_DB, JADOO_GAIN_MAX_DB));
    e->limThr = bits_to_float(thr);

    /* PostEQ: bands by upper cutoff, gain per band (DPFrequency bin rules) */
    for (uint32_t k = 0; k < h; k++)
        e->postFac[k] = 1.0f;
    e->postEqOn = postOn;
    {
        int prevStop = -1;
        for (int b = 0; b < JADOO_POST_EQ_BANDS; b++)
        {
            const int stop = bin_stop(e, bits_to_float(pq[b][0]));
            const float f = db_to_linear(clampf(bits_to_float(pq[b][1]), -30.0f, 30.0f));
            for (int k = prevStop + 1; k <= stop && k < (int)h; k++)
                if (k >= 0)
                    e->postFac[k] = f;
            prevStop = stop;
        }
    }
}

/* DPFrequency::processFirstStages: window, FFT, PreEQ, MBC, PostEQ, limiter
 * detector. Leaves the half spectrum in the channel's buffers. */
static void first_stages(jadoo_t *e, stft_ch_t *st, uint32_t chIndex)
{
    const uint32_t eqc = chIndex < JADOO_EQ_CH ? chIndex : (JADOO_EQ_CH - 1);
    const uint32_t n = e->block, h = e->hop;
    float *re = e->re, *im = e->im;
    const float *w = e->win;

    for (uint32_t i = 0; i < n; i++)
    {
        re[i] = st->in[i] * w[i];
        im[i] = 0.0f;
    }
    fft(e, re, im);

    /* PreEQ: EQ bands and input gain */
    if (!e->preUnityCh[eqc])
    {
        const float *pf = e->preFac[eqc];
        for (uint32_t k = 0; k < h; k++)
        {
            re[k] *= pf[k];
            im[k] *= pf[k];
        }
    }

    if (e->mbOn)
    {
        for (int b = 0; b < e->nBands; b++)
        {
            const mbc_band_t *m = &e->band[b];
            int hi = m->binStop;
            if (hi > (int)n - 1)
                hi = (int)n - 1;
            if (m->binStart > hi || m->binStart < 0)
                continue;
            const float preLin = m->preLin;
            double sum = 0.0;
            for (int k = m->binStart; k <= hi; k++)
                sum += (double)re[k] * re[k] + (double)im[k] * im[k];
            sum *= (double)preLin * preLin;
            const float energy = (float)(my_sqrt(sum * 2.0) / ((double)n * e->windowRms));
            const float prev = st->env[b];
            const float theta = energy > prev ? m->thetaAtt : m->thetaRel;
            float env = (1.0f - theta) * energy + theta * prev;
            st->env[b] = env;
            if (env < JADOO_MIN_ENVELOPE)
                env = JADOO_MIN_ENVELOPE;
            const float envDb = linear_to_db(env);

            const float t = m->threshold, kn = m->knee;
            float newDb = envDb;
            if (envDb > t + kn * 0.5f)
            {
                newDb = envDb + (1.0f / m->ratio - 1.0f) * (envDb - t);
            }
            else if (envDb > t - kn * 0.5f)
            {
                const float tmp = envDb - t + kn * 0.5f;
                newDb = envDb + (1.0f / m->ratio - 1.0f) * tmp * tmp / (kn * 0.5f * 4.0f);
            }
            else if (envDb < m->noiseGate)
            {
                newDb = m->noiseGate - m->expander * (m->noiseGate - envDb);
            }
            const float factor = db_to_linear(newDb - envDb) * db_to_linear(m->postGainDb);
            for (int k = m->binStart; k <= hi && k <= (int)h; k++)
            {
                re[k] *= factor;
                im[k] *= factor;
            }
        }
    }

    /* PostEQ */
    if (e->postEqOn)
    {
        for (uint32_t k = 0; k < h; k++)
        {
            re[k] *= e->postFac[k];
            im[k] *= e->postFac[k];
        }
    }

    /* limiter detector on the spectrum as it is now (bins below N / 2) */
    {
        double sum = 0.0;
        for (uint32_t k = 0; k < h; k++)
            sum += (double)re[k] * re[k] + (double)im[k] * im[k];
        const float energy = (float)(my_sqrt(sum * 2.0) / ((double)n * e->windowRms));
        const float prev = st->limEnv;
        const float theta = energy > prev ? e->limTheta[0] : e->limTheta[1];
        const float env = (1.0f - theta) * energy + theta * prev;
        st->limEnv = env;
        float fdb = 0.0f;
        const float envDb = linear_to_db(env);
        if (envDb > e->limThr)
            fdb = (1.0f / e->limRatio - 1.0f) * (envDb - e->limThr);
        st->limFactor = db_to_linear(fdb);
    }

    memcpy(st->sre, re, (size_t)(h + 1) * sizeof(float));
    memcpy(st->sim, im, (size_t)(h + 1) * sizeof(float));
}

/* DPFrequency::processLastStages: limiter gain (linked) and post gain, inverse
 * FFT, window, overlap-add. */
static void last_stages(jadoo_t *e, stft_ch_t *st, float linkFactor)
{
    const uint32_t n = e->block, h = e->hop;
    float *re = e->re, *im = e->im;
    const float *w = e->win;

    memcpy(re, st->sre, (size_t)(h + 1) * sizeof(float));
    memcpy(im, st->sim, (size_t)(h + 1) * sizeof(float));

    const float gain = linkFactor * e->outGain;
    if (gain != 1.0f)
    {
        for (uint32_t k = 0; k < h; k++)
        {
            re[k] *= gain;
            im[k] *= gain;
        }
    }

    /* real inverse: mirror the half spectrum, DC and Nyquist are real */
    im[0] = 0.0f;
    im[h] = 0.0f;
    for (uint32_t k = 1; k < h; k++)
    {
        re[n - k] = re[k];
        im[n - k] = -im[k];
    }
    /* inverse FFT through the swap trick: real part is imag(FFT(swap(X))) / N */
    fft(e, im, re);
    const float inv = 1.0f / (float)n;
    for (uint32_t i = 0; i < n; i++)
        re[i] = re[i] * inv * w[i];

    for (uint32_t i = 0; i < h; i++)
    {
        const float v = st->tail[i] + re[i];
        st->tail[i] = re[h + i];
        if (st->cnt < 4u * n) /* DP drops a write into a full buffer as well */
        {
            st->ring[st->wr] = v;
            if (++st->wr >= 4u * n)
                st->wr = 0;
            st->cnt++;
        }
    }
}

/* ------------------------------------------------------------- process --- */
/* DPFrequency::processSamples, input half: the samples of this call go into the
 * channel buffers and every complete hop is processed (blocks of the call are
 * handled in order, exactly as DP's processChannelBuffers does). Output is not
 * touched here, see drain_core. */
static void feed_core(jadoo_t *e, const float *buf, size_t frames)
{
    const uint32_t ch = e->channelCount;
    const uint32_t h = e->hop;

    for (size_t f = 0; f < frames; f++)
    {
        const float *fr = buf + f * ch;
        for (uint32_t c = 0; c < ch; c++)
        {
            stft_ch_t *st = &e->ch[c];
            st->in[h + st->fill] = fr[c];
            st->fill++;
        }
        if (e->ch[0].fill == h)
        {
            /* all channels reach the block boundary together */
            float link = 1.0f;
            for (uint32_t c = 0; c < ch; c++)
            {
                first_stages(e, &e->ch[c], c);
                if (e->ch[c].limFactor < link)
                    link = e->ch[c].limFactor;
            }
            for (uint32_t c = 0; c < ch; c++)
            {
                last_stages(e, &e->ch[c], link);
                memcpy(e->ch[c].in, e->ch[c].in + h, (size_t)h * sizeof(float));
                e->ch[c].fill = 0;
            }
        }
    }
}

/* Output half: DP hands back as many frames as every channel has ready (at most
 * the frames of the call) and puts zeros in front of them for the rest. */
static size_t available_frames(const jadoo_t *e, size_t frames)
{
    size_t a = e->ch[0].cnt;
    for (uint32_t c = 1; c < e->channelCount; c++)
        if (e->ch[c].cnt < a)
            a = e->ch[c].cnt;
    return a < frames ? a : frames;
}

/* writes frames [first, first + n) of the call's output; zeros while g < fill */
static void drain_core(jadoo_t *e, float *buf, size_t first, size_t n, size_t fill)
{
    const uint32_t ch = e->channelCount;
    const uint32_t cap = 4u * e->block;
    for (size_t f = 0; f < n; f++)
    {
        const int zero = (first + f) < fill;
        for (uint32_t c = 0; c < ch; c++)
        {
            stft_ch_t *st = &e->ch[c];
            float v = 0.0f;
            if (!zero && st->cnt > 0)
            {
                v = st->ring[st->rd];
                if (++st->rd >= cap)
                    st->rd = 0;
                st->cnt--;
            }
            buf[f * ch + c] = v;
        }
    }
}

static void reset_params(jadoo_t *e)
{
    atomic_store_explicit(&e->preBits, float_to_bits(0.0f), memory_order_relaxed);
    atomic_store_explicit(&e->postBits, float_to_bits(0.0f), memory_order_relaxed);
    atomic_store_explicit(&e->mbcCount, 0, memory_order_relaxed);
    atomic_store_explicit(&e->postOn, 0, memory_order_relaxed);
    for (int b = 0; b < JADOO_POST_EQ_BANDS; b++)
    {
        atomic_store_explicit(&e->postReq[b][0], float_to_bits(20000.0f), memory_order_relaxed);
        atomic_store_explicit(&e->postReq[b][1], float_to_bits(0.0f), memory_order_relaxed);
    }
    atomic_store_explicit(&e->psyOn, 0, memory_order_relaxed);
    {
        const float d[JADOO_PSY_FIELDS] = { 20.0f, 200.0f, 200.0f, 1.0f, 1.0f, 1.0f, 0.5f, 0.0f, 0.0f, -30.0f, 0.0f, 0.0f, 3.0f };
        for (int i = 0; i < JADOO_PSY_FIELDS; i++)
        {
            atomic_store_explicit(&e->psyReq[i], float_to_bits(d[i]), memory_order_relaxed);
            atomic_store_explicit(&e->psyReqR[i], float_to_bits(d[i]), memory_order_relaxed);
        }
    }
    atomic_store_explicit(&e->psySplit, 0, memory_order_relaxed);
    psy_free(e);
    {
        float d[JEQ_FIELDS] = { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, -0.1f, 60.0f, 0.0f };
        for (int i = 8; i < JEQ_FIELDS; i++)
            d[i] = 0.0f;
        for (int i = 0; i < JEQ_FIELDS; i++)
            atomic_store_explicit(&e->jeqReq[i], float_to_bits(d[i]), memory_order_relaxed);
    }
    jeq_free(e);
    atomic_store_explicit(&e->bypass, 0, memory_order_relaxed);
    atomic_store_explicit(&e->limThrBits, float_to_bits(JADOO_LIM_DEFAULT_THRESHOLD_DB), memory_order_relaxed);
    for (int c = 0; c < JADOO_EQ_CH; c++)
        for (int b = 0; b < JADOO_EQ_BANDS; b++)
            atomic_store_explicit(&e->eqBits[c][b], float_to_bits(0.0f), memory_order_relaxed);
    atomic_store_explicit(&e->limAtkBits, float_to_bits(JADOO_LIM_ATTACK_MS), memory_order_relaxed);
    atomic_store_explicit(&e->limRelBits, float_to_bits(JADOO_LIM_RELEASE_MS), memory_order_relaxed);
    atomic_store_explicit(&e->limRatioBits, float_to_bits(JADOO_LIM_RATIO), memory_order_relaxed);
    e->pValid = 0;
    if (e->configured)
        stft_clear(e);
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
    if (!e->diagLogged)
    {
        e->diagLogged = 1;
        LOGI("process: e=%p %u Hz %u ch fmt %u acc %d frames %u psyOn %d psy %d bypass %d enabled %d",
             (void *)e, e->sampleRate, e->channelCount, (unsigned)e->format, (int)e->accessMode,
             (unsigned)frames, atomic_load_explicit(&e->psyOn, memory_order_relaxed),
             e->psy != NULL || e->psyL != NULL, atomic_load_explicit(&e->bypass, memory_order_relaxed),
             atomic_load_explicit(&e->enabled, memory_order_relaxed));
    }
    const int acc = e->accessMode == EFFECT_BUFFER_ACCESS_ACCUMULATE;
    const size_t frameBytes = (e->format == AUDIO_FORMAT_PCM_16_BIT) ? 2u * e->channelCount
                              : (e->format == AUDIO_FORMAT_PCM_24_BIT_PACKED) ? 3u * e->channelCount
                                                                              : 4u * e->channelCount;

    /* A new frame duration is picked up here, on the audio thread: the block
     * is rebuilt like DP's configure() does when the preferred duration changes. */
    {
        float ms = bits_to_float(atomic_load_explicit(&e->frameMsBits, memory_order_relaxed));
        if (dp_block_size(e->sampleRate, ms) != e->block)
        {
            if (stft_configure(e) != 0)
                return -ENOMEM;
            e->pValid = 0;
        }
    }

    const int mode = atomic_load_explicit(&e->bypass, memory_order_relaxed);
    const int byp = mode == 1;
    const int psyOnly = mode == 2; /* only the psychoacoustic bass: sample by sample, no STFT block, no latency */
    if (mode != e->lastMode)
    {
        stft_clear(e); /* restart clean when the path changes */
        if (byp)
        {
            psy_free(e);
            jeq_free(e);
        }
    }
    e->lastMode = mode;
    if (!byp)
    {
        if (!psyOnly)
            refresh_params(e);
        psy_refresh(e);
        jeq_refresh(e);
    }
    e->processCalls++;

    if (byp && !acc)
    {
        /* bypass: bit-exact passthrough */
        if (in->raw != out->raw)
            memcpy(out->raw, in->raw, frames * frameBytes);
    }
    else
    {
        float tmp[JADOO_CHUNK_SAMPLES];
        size_t maxFrames = 0;  /* JADOO_CHUNK_SAMPLES / channelCount without a libgcc division (32-bit ARM) */
        for (size_t acc = e->channelCount; acc <= JADOO_CHUNK_SAMPLES; acc += e->channelCount) maxFrames++;
        if (byp || psyOnly)
        {
            for (size_t first = 0; first < frames; first += maxFrames)
            {
                size_t n = frames - first;
                if (n > maxFrames)
                    n = maxFrames;
                load_chunk(e, in->raw, tmp, first, n);
                if (psyOnly)
                {
                    psy_apply(e, tmp, n);
                    jeq_apply(e, tmp, n);
                    jeq_apply_output(e, tmp, n);
                }
                store_chunk(e, out->raw, tmp, first, n, acc);
            }
        }
        else
        {
            /* pass 1: all input of the call goes in (in-place buffers are read
             * completely before any output is written) */
            for (size_t first = 0; first < frames; first += maxFrames)
            {
                size_t n = frames - first;
                if (n > maxFrames)
                    n = maxFrames;
                load_chunk(e, in->raw, tmp, first, n);
                psy_apply(e, tmp, n);
                jeq_apply(e, tmp, n);
                feed_core(e, tmp, n);
            }
            /* pass 2: what is ready comes out, zeros in front for the rest */
            const size_t fill = frames - available_frames(e, frames);
            for (size_t first = 0; first < frames; first += maxFrames)
            {
                size_t n = frames - first;
                if (n > maxFrames)
                    n = maxFrames;
                drain_core(e, tmp, first, n, fill);
                jeq_apply_output(e, tmp, n);
                store_chunk(e, out->raw, tmp, first, n, acc);
            }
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
    psy_free(e);
    jeq_free(e);
    int st = stft_configure(e);
    if (st != 0)
        return st;
    e->lastMode = 0;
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
    case JADOO_PARAM_LIM_THRESHOLD:
    {
        float t;
        if (p->vsize != sizeof t)
            return -EINVAL;
        memcpy(&t, val, sizeof t);
        if (t != t)
            return -EINVAL;
        atomic_store_explicit(&e->limThrBits, float_to_bits(clampf(t, -60.0f, 12.0f)), memory_order_relaxed);
        return 0;
    }
    case JADOO_PARAM_LIM_SHAPE:
    {
        float v[3];
        if (p->vsize != sizeof v)
            return -EINVAL;
        memcpy(v, val, sizeof v);
        if (v[0] != v[0] || v[1] != v[1] || v[2] != v[2])
            return -EINVAL;
        atomic_store_explicit(&e->limAtkBits, float_to_bits(clampf(v[0], 0.1f, 5000.0f)), memory_order_relaxed);
        atomic_store_explicit(&e->limRelBits, float_to_bits(clampf(v[1], 0.1f, 5000.0f)), memory_order_relaxed);
        atomic_store_explicit(&e->limRatioBits, float_to_bits(clampf(v[2], 1.0f, 100.0f)), memory_order_relaxed);
        return 0;
    }
    case JADOO_PARAM_EQ_GAINS:
    {
        float g[JADOO_EQ_CH * JADOO_EQ_BANDS];
        if (p->vsize != sizeof g)
            return -EINVAL;
        memcpy(g, val, sizeof g);
        for (int i = 0; i < JADOO_EQ_CH * JADOO_EQ_BANDS; i++)
            if (g[i] != g[i])
                return -EINVAL;
        for (int c = 0; c < JADOO_EQ_CH; c++)
            for (int i = 0; i < JADOO_EQ_BANDS; i++)
                atomic_store_explicit(&e->eqBits[c][i],
                                      float_to_bits(clampf(g[c * JADOO_EQ_BANDS + i], JADOO_EQ_MIN_DB, JADOO_EQ_MAX_DB)),
                                      memory_order_relaxed);
        return 0;
    }
    case JADOO_PARAM_MBC_COUNT:
    {
        int32_t n;
        if (p->vsize != sizeof n)
            return -EINVAL;
        memcpy(&n, val, sizeof n);
        if (n < 0 || n > JADOO_MBC_MAX)
            return -EINVAL;
        atomic_store_explicit(&e->mbcCount, n, memory_order_relaxed);
        return 0;
    }
    case JADOO_PARAM_MBC_BAND:
    {
        float v[1 + JADOO_MBC_FIELDS];
        if (p->vsize != sizeof v)
            return -EINVAL;
        memcpy(v, val, sizeof v);
        for (int i = 0; i < 1 + JADOO_MBC_FIELDS; i++)
            if (v[i] != v[i])
                return -EINVAL;
        const int idx = (int)v[0];
        if (idx < 0 || idx >= JADOO_MBC_MAX)
            return -EINVAL;
        for (int f = 0; f < JADOO_MBC_FIELDS; f++)
            atomic_store_explicit(&e->mbcReq[idx][f], float_to_bits(v[1 + f]), memory_order_relaxed);
        return 0;
    }
    case JADOO_PARAM_POST_EQ:
    {
        float v[1 + 2 * JADOO_POST_EQ_BANDS];
        if (p->vsize != sizeof v)
            return -EINVAL;
        memcpy(v, val, sizeof v);
        for (int i = 0; i < 1 + 2 * JADOO_POST_EQ_BANDS; i++)
            if (v[i] != v[i])
                return -EINVAL;
        for (int b = 0; b < JADOO_POST_EQ_BANDS; b++)
        {
            atomic_store_explicit(&e->postReq[b][0], float_to_bits(v[1 + 2 * b]), memory_order_relaxed);
            atomic_store_explicit(&e->postReq[b][1], float_to_bits(v[2 + 2 * b]), memory_order_relaxed);
        }
        atomic_store_explicit(&e->postOn, v[0] != 0.0f, memory_order_relaxed);
        return 0;
    }
    case JADOO_PARAM_FRAME_MS:
    {
        float ms;
        if (p->vsize != sizeof ms)
            return -EINVAL;
        memcpy(&ms, val, sizeof ms);
        if (ms != ms)
            return -EINVAL;
        ms = clampf(ms, JADOO_FRAME_MS_MIN, JADOO_FRAME_MS_MAX);
        atomic_store_explicit(&e->frameMsBits, float_to_bits(ms), memory_order_relaxed);
        return 0;
    }
    case JADOO_PARAM_PSY_BASS:
    {
        float v[1 + JADOO_PSY_FIELDS];
        if (p->vsize != sizeof v)
            return -EINVAL;
        memcpy(v, val, sizeof v);
        for (int i = 0; i < 1 + JADOO_PSY_FIELDS; i++)
            if (v[i] != v[i])
                return -EINVAL;
        for (int i = 0; i < JADOO_PSY_FIELDS; i++)
            atomic_store_explicit(&e->psyReq[i], float_to_bits(v[1 + i]), memory_order_relaxed);
        atomic_store_explicit(&e->psyOn, v[0] != 0.0f, memory_order_relaxed);
        LOGI("psy params: e=%p on %.0f amount %.3f ceiling %.3f dry %.0f", (void *)e, v[0], v[4], v[8], v[9]);
        return 0;
    }
    case JADOO_PARAM_PSY_BASS_R:
    {
        float v[1 + JADOO_PSY_FIELDS];
        if (p->vsize != sizeof v)
            return -EINVAL;
        memcpy(v, val, sizeof v);
        for (int i = 0; i < 1 + JADOO_PSY_FIELDS; i++)
            if (v[i] != v[i])
                return -EINVAL;
        for (int i = 0; i < JADOO_PSY_FIELDS; i++)
            atomic_store_explicit(&e->psyReqR[i], float_to_bits(v[1 + i]), memory_order_relaxed);
        atomic_store_explicit(&e->psySplit, v[0] != 0.0f, memory_order_relaxed);
        LOGI("psy right params: e=%p split %.0f amount %.3f", (void *)e, v[0], v[4]);
        return 0;
    }
    case JADOO_PARAM_JEQ:
    {
        float v[JEQ_FIELDS];
        if (p->vsize != sizeof v)
            return -EINVAL;
        memcpy(v, val, sizeof v);
        for (int i = 0; i < JEQ_FIELDS; i++)
            if (v[i] != v[i])
                return -EINVAL;
        for (int i = 0; i < JEQ_FIELDS; i++)
            atomic_store_explicit(&e->jeqReq[i], float_to_bits(v[i]), memory_order_relaxed);
        return 0;
    }
    case JADOO_PARAM_BYPASS:
    {
        int32_t b;
        if (p->vsize != sizeof b)
            return -EINVAL;
        memcpy(&b, val, sizeof b);
        if (b < 0 || b > 2)
            return -EINVAL;
        LOGI("bypass mode: e=%p %d", (void *)e, (int)b);
        atomic_store_explicit(&e->bypass, b, memory_order_relaxed);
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
    case JADOO_PARAM_LIM_THRESHOLD:
        v.f = bits_to_float(atomic_load_explicit(&e->limThrBits, memory_order_relaxed));
        break;
    case JADOO_PARAM_MBC_COUNT:
        v.i = atomic_load_explicit(&e->mbcCount, memory_order_relaxed);
        break;
    case JADOO_PARAM_RESERVED:
        v.i = 0;
        break;
    case JADOO_PARAM_FRAME_MS:
        v.i = (int32_t)atomic_load_explicit(&e->frameMsBits, memory_order_relaxed);
        break;
    case JADOO_PARAM_BLOCK:
        v.i = (int32_t)e->block;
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
        reset_params(e);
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
        psy_free(e);
        jeq_free(e);
        stft_clear(e);
        reply_status(replySize, pReplyData, 0);
        return 0;

    case EFFECT_CMD_ENABLE:
        LOGI("enable: e=%p", (void *)e);
        e->diagLogged = 0;
        atomic_store_explicit(&e->enabled, 1, memory_order_relaxed);
        reply_status(replySize, pReplyData, 0);
        return 0;

    case EFFECT_CMD_DISABLE:
        LOGI("disable: e=%p", (void *)e);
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
    atomic_store_explicit(&e->frameMsBits, float_to_bits(JADOO_FRAME_MS), memory_order_relaxed);
    reset_params(e);
    *pEffect = (effect_handle_t)e;
    LOGI("create: e=%p session %d, io %d, live now %d", (void *)e, (int)sessionId, (int)ioId,
         atomic_fetch_add(&g_live, 1) + 1);
    return 0;
}

static int32_t lib_release(effect_handle_t handle)
{
    if (handle == NULL)
        return -EINVAL;
    LOGI("release: e=%p, live now %d", handle, atomic_fetch_sub(&g_live, 1) - 1);
    psy_free((jadoo_t *)handle);
    jeq_free((jadoo_t *)handle);
    stft_free((jadoo_t *)handle);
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

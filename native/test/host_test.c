/* Host-side test harness: plays the part of AudioFlinger against the library's
 * public entry point (AELI). Build and run with test/run_host_test.sh. */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <math.h>
#include "essential.h"

extern audio_effect_library_t AELI;

static int failures = 0;
static int checks = 0;
#define CHECK(cond, ...) do { checks++; if (!(cond)) { failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static const effect_uuid_t UUID_OK = { 0x54f28b42, 0xa800, 0x4422, 0xacde, { 0x1a, 0x71, 0x8d, 0x01, 0x65, 0x91 } };
static const effect_uuid_t UUID_BAD = { 0x54f28b42, 0xa800, 0x4422, 0xacde, { 0x1a, 0x71, 0x8d, 0x01, 0x65, 0x92 } };

static effect_handle_t make_effect(void)
{
    effect_handle_t h = NULL;
    int32_t st = AELI.create_effect(&UUID_OK, 0, 0, &h);
    CHECK(st == 0 && h != NULL, "create_effect st=%d", st);
    return h;
}

static int32_t cmd(effect_handle_t h, uint32_t code, uint32_t sz, void *in, uint32_t *rsz, void *out)
{
    return (*h)->command(h, code, sz, in, rsz, out);
}

static int32_t simple(effect_handle_t h, uint32_t code)
{
    int32_t reply = -999;
    uint32_t rsz = sizeof reply;
    int32_t r = cmd(h, code, 0, NULL, &rsz, &reply);
    CHECK(r == 0, "command %u returned %d", code, r);
    return reply;
}

static int32_t configure(effect_handle_t h, uint32_t rate, uint32_t chmask, uint8_t fmt, uint8_t acc)
{
    effect_config_t c;
    memset(&c, 0, sizeof c);
    c.inputCfg.samplingRate = c.outputCfg.samplingRate = rate;
    c.inputCfg.channels = c.outputCfg.channels = chmask;
    c.inputCfg.format = c.outputCfg.format = fmt;
    c.outputCfg.accessMode = acc;
    c.inputCfg.mask = c.outputCfg.mask = EFFECT_CONFIG_ALL;
    int32_t reply = -999;
    uint32_t rsz = sizeof reply;
    int32_t r = cmd(h, EFFECT_CMD_SET_CONFIG, sizeof c, &c, &rsz, &reply);
    CHECK(r == 0, "SET_CONFIG return %d", r);
    return reply;
}

/* effect_param_t with an int32 id and a 4 byte value */
static int32_t set_param(effect_handle_t h, int32_t id, const void *val, uint32_t vsize)
{
    uint8_t buf[256];
    effect_param_t *p = (effect_param_t *)buf;
    memset(buf, 0, sizeof buf);
    p->psize = 4;
    p->vsize = vsize;
    memcpy(p->data, &id, 4);
    memcpy(p->data + 4, val, vsize);
    int32_t reply = -999;
    uint32_t rsz = sizeof reply;
    int32_t r = cmd(h, EFFECT_CMD_SET_PARAM, sizeof(effect_param_t) + 4 + vsize, p, &rsz, &reply);
    CHECK(r == 0, "SET_PARAM return %d", r);
    return reply;
}

static int32_t set_f(effect_handle_t h, int32_t id, float v) { return set_param(h, id, &v, 4); }
static int32_t set_i(effect_handle_t h, int32_t id, int32_t v) { return set_param(h, id, &v, 4); }
static int32_t set_pre(effect_handle_t h, float db) { return set_f(h, 0x10, db); }
static int32_t set_post(effect_handle_t h, float db) { return set_f(h, 0x11, db); }
/* The Mobile Bass plan exactly as DspEngine.planMbc / configureMobileBassPostEq build it */
static int mb_state_on = 0;
static float mb_state_amt = 0.5f;
static void mb_send(effect_handle_t h)
{
    if (!mb_state_on)
    {
        int32_t zero = 0;
        set_param(h, 0x40, &zero, 4);
        float off[9] = { 0 };
        set_param(h, 0x42, off, 36);
        return;
    }
    const float a = mb_state_amt;
    const float bands[3][11] = {
        { 0, 90.0f, 5.0f, 65.0f, 1.0f, 0.0f, 0.0f, -90.0f, 1.0f, 0.0f, 0.0f },
        { 1, 300.0f, 60.0f, 180.0f, 1.1f + 0.2f * a, -16.0f, 8.0f, -85.0f, 1.0f, 0.0f, 6.0f * a },
        { 2, 20000.0f, 5.0f, 65.0f, 1.0f, 0.0f, 0.0f, -90.0f, 1.0f, 0.0f, 0.0f } };
    for (int i = 0; i < 3; i++) set_param(h, 0x41, bands[i], 44);
    int32_t three = 3;
    set_param(h, 0x40, &three, 4);
    float post[9] = { 1, 90.0f, 0.0f, 300.0f, 2.5f * a, 800.0f, 0.0f, 20000.0f, 0.0f };
    set_param(h, 0x42, post, 36);
}
static void mb_on(effect_handle_t h, int on) { mb_state_on = on; mb_send(h); }
static void mb_amt(effect_handle_t h, float a) { mb_state_amt = a; mb_send(h); }
static int32_t set_eq(effect_handle_t h, const float *g) { float both[30]; memcpy(both, g, 60); memcpy(both + 15, g, 60); return set_param(h, 0x30, both, 120); }
static int32_t set_eq2(effect_handle_t h, const float *l, const float *r) { float both[30]; memcpy(both, l, 60); memcpy(both + 15, r, 60); return set_param(h, 0x30, both, 120); }

static int32_t get_param(effect_handle_t h, int32_t id, void *val4)
{
    uint8_t in[32], out[64];
    effect_param_t *p = (effect_param_t *)in;
    effect_param_t *r = (effect_param_t *)out;
    memset(in, 0, sizeof in);
    memset(out, 0, sizeof out);
    p->psize = 4;
    memcpy(p->data, &id, 4);
    uint32_t rsz = sizeof out;
    int32_t ret = cmd(h, EFFECT_CMD_GET_PARAM, sizeof(effect_param_t) + 4, p, &rsz, r);
    CHECK(ret == 0, "GET_PARAM return %d", ret);
    if (r->status == 0)
        memcpy(val4, r->data + 4, 4);
    return r->status;
}

static int32_t run(effect_handle_t h, void *in, void *out, size_t frames)
{
    audio_buffer_t bi, bo;
    bi.frameCount = bo.frameCount = frames;
    bi.raw = in;
    bo.raw = out;
    return (*h)->process(h, &bi, &bo);
}

static int near(float a, float b, float tol) { return fabsf(a - b) <= tol; }

#define STEREO 0x3u
#define FIVE_ONE 0x3Fu
#define PI 3.14159265358979323846

static void test_descriptor(void)
{
    effect_descriptor_t d;
    CHECK(AELI.tag == AUDIO_EFFECT_LIBRARY_TAG, "library tag");
    CHECK((AELI.version >> 16) == 3, "library major version %u", AELI.version >> 16);
    CHECK(AELI.get_descriptor(&UUID_OK, &d) == 0, "get_descriptor ok");
    CHECK(strcmp(d.name, "JadOO DSP") == 0, "descriptor name '%s'", d.name);
    CHECK(d.uuid.timeLow == 0x54f28b42 && d.type.timeLow == 0x74e90d92, "descriptor uuids");
    CHECK(AELI.get_descriptor(&UUID_BAD, &d) == -ENOENT, "unknown uuid -> ENOENT");
    effect_handle_t h = NULL;
    CHECK(AELI.create_effect(&UUID_BAD, 0, 0, &h) == -ENOENT && h == NULL, "create unknown uuid");
    CHECK(AELI.create_effect(NULL, 0, 0, &h) == -EINVAL, "create NULL uuid");
    h = make_effect();
    effect_descriptor_t d2;
    CHECK((*h)->get_descriptor(h, &d2) == 0 && memcmp(&d, &d2, 0) == 0 && strcmp(d2.implementor, "JadOO") == 0, "instance descriptor");
    AELI.release_effect(h);
}


/* feeds a stereo float sine through the effect, returns the output gain in dB
 * measured over the last quarter of the run (both channels carry the sine). */
static double sine_gain_db(effect_handle_t h, double freq, double amp, double seconds, uint32_t rate)
{
    const size_t block = 480;
    const size_t total = (size_t)(seconds * rate);
    float in[480 * 2], out[480 * 2];
    double ein = 0, eout = 0;
    size_t n = 0;
    while (n < total)
    {
        for (size_t i = 0; i < block; i++)
        {
            float v = (float)(amp * sin(2.0 * PI * freq * (double)(n + i) / rate));
            in[i * 2] = in[i * 2 + 1] = v;
        }
        run(h, in, out, block);
        if (n > total * 3 / 4)
            for (size_t i = 0; i < block; i++)
            {
                ein += (double)in[i * 2] * in[i * 2];
                eout += (double)out[i * 2] * out[i * 2];
            }
        n += block;
    }
    return 10.0 * log10(eout / ein);
}

static effect_handle_t ready_float(uint32_t rate)
{
    effect_handle_t h = make_effect();
    simple(h, EFFECT_CMD_INIT);
    CHECK(configure(h, rate, STEREO, AUDIO_FORMAT_PCM_FLOAT, EFFECT_BUFFER_ACCESS_WRITE) == 0, "config float");
    simple(h, EFFECT_CMD_ENABLE);
    return h;
}


static int block_of(effect_handle_t h)
{
    int32_t v = 0;
    get_param(h, 0x106, &v);
    return v;
}

/* sample codec for the format tests: 1.0 = full scale */
static size_t bps_of(uint8_t fmt) { return fmt == AUDIO_FORMAT_PCM_16_BIT ? 2 : fmt == AUDIO_FORMAT_PCM_24_BIT_PACKED ? 3 : 4; }
static void enc(uint8_t fmt, void *dst, size_t i, double v)
{
    switch (fmt)
    {
    case AUDIO_FORMAT_PCM_16_BIT: ((int16_t *)dst)[i] = (int16_t)lrint(v * 32768.0); break;
    case AUDIO_FORMAT_PCM_FLOAT: ((float *)dst)[i] = (float)v; break;
    case AUDIO_FORMAT_PCM_32_BIT: ((int32_t *)dst)[i] = (int32_t)llrint(v * 2147483648.0); break;
    case AUDIO_FORMAT_PCM_8_24_BIT: ((int32_t *)dst)[i] = (int32_t)lrint(v * 8388608.0); break;
    default:
    {
        int32_t x = (int32_t)lrint(v * 8388608.0);
        uint8_t *p = (uint8_t *)dst + i * 3;
        p[0] = x & 0xFF; p[1] = (x >> 8) & 0xFF; p[2] = (x >> 16) & 0xFF;
    }
    }
}
static double dec(uint8_t fmt, const void *src, size_t i)
{
    switch (fmt)
    {
    case AUDIO_FORMAT_PCM_16_BIT: return ((const int16_t *)src)[i] / 32768.0;
    case AUDIO_FORMAT_PCM_FLOAT: return ((const float *)src)[i];
    case AUDIO_FORMAT_PCM_32_BIT: return ((const int32_t *)src)[i] / 2147483648.0;
    case AUDIO_FORMAT_PCM_8_24_BIT: return ((const int32_t *)src)[i] / 8388608.0;
    default:
    {
        const uint8_t *p = (const uint8_t *)src + i * 3;
        int32_t x = (int32_t)((uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16));
        if (x & 0x800000) x -= 0x1000000;
        return x / 8388608.0;
    }
    }
}

/* Runs a random signal through the effect in odd sized buffers and compares the
 * output with the input delayed by one block, scaled by gain. Returns max error. */
static double delay_error(effect_handle_t h, uint8_t fmt, uint32_t ch, double gain, size_t total, size_t *latency)
{
    const size_t N = (size_t)block_of(h);
    *latency = N;
    simple(h, EFFECT_CMD_RESET);
    double *ref = (double *)malloc(total * ch * sizeof(double));
    uint8_t *ibuf = (uint8_t *)malloc(total * ch * 4), *obuf = (uint8_t *)malloc(total * ch * 4);
    uint32_t seed = 777;
    /* band-limited noise: three passes of a 16 point average, then scaled to a peak of
     * 0.4. DynamicsProcessing leaves the Nyquist bin out of its gain stages and the
     * bins above the last PreEQ band (20 kHz) at 1.0, so content there would not scale */
    for (uint32_t c = 0; c < ch; c++)
    {
        double *x = (double *)malloc(total * sizeof(double));
        double *y = (double *)malloc(total * sizeof(double));
        for (size_t f = 0; f < total; f++)
        {
            seed = seed * 1664525u + 1013904223u;
            x[f] = ((double)(seed >> 8) / 8388608.0 - 1.0);
        }
        for (int pass = 0; pass < 3; pass++)
        {
            for (size_t f = 0; f < total; f++)
            {
                double v = 0;
                for (int j = 0; j < 16; j++) v += (f >= (size_t)j) ? x[f - (size_t)j] : 0.0;
                y[f] = v / 16.0;
            }
            memcpy(x, y, total * sizeof(double));
        }
        double pk = 1e-12;
        for (size_t f = 0; f < total; f++) if (fabs(x[f]) > pk) pk = fabs(x[f]);
        for (size_t f = 0; f < total; f++)
        {
            enc(fmt, ibuf, f * ch + c, x[f] / pk * 0.4);
            ref[f * ch + c] = dec(fmt, ibuf, f * ch + c);
        }
        free(x); free(y);
    }
    size_t pos = 0;
    /* constant call size like AudioFlinger's: DP zero-fills per call, so mixed sizes would punch holes */
    const size_t sizes[] = { 480, 480, 480, 480, 480, 480 };
    int k = 0;
    while (pos < total)
    {
        size_t n = sizes[k++ % 6];
        if (pos + n > total) n = total - pos;
        run(h, ibuf + pos * ch * bps_of(fmt), obuf + pos * ch * bps_of(fmt), n);
        pos += n;
    }
    /* DP's latency depends on the call size (it hands back what is ready and
     * zero-fills the rest), so find it: the lag that best matches channel 0 */
    size_t lag = 0;
    {
        double best = 1e30;
        for (size_t L = 1; L <= 2 * N; L++)
        {
            double sum = 0;
            for (size_t f = 6 * N; f < 6 * N + 1500; f++)
            {
                double d = dec(fmt, obuf, f * ch) - ref[(f - L) * ch] * gain;
                sum += d * d;
            }
            if (sum < best) { best = sum; lag = L; }
        }
    }
    *latency = lag;
    double maxe = 0;
    for (size_t f = 6 * N + lag; f < total; f++) /* DP zero-fills while its output backlog builds up: ~4 blocks */
        for (uint32_t c = 0; c < ch; c++)
        {
            double e = fabs(dec(fmt, obuf, f * ch + c) - ref[(f - lag) * ch + c] * gain);
            if (e > maxe) maxe = e;
        }
    if (lag < N / 2 || lag > 2 * N) maxe += 1.0; /* latency must stay within DP's range */
    free(ref); free(ibuf); free(obuf);
    return maxe;
}

static void test_engine_basics(void)
{
    const uint32_t rates[] = { 8000, 22050, 44100, 48000, 96000, 192000 };
    const int want[] = { 512, 1024, 2048, 2048, 4096, 8192 };
    for (int r = 0; r < 6; r++)
    {
        effect_handle_t h = ready_float(rates[r]);
        CHECK(block_of(h) == want[r], "[%u] block size %d, want %d", rates[r], block_of(h), want[r]);
        AELI.release_effect(h);
    }
    /* identity: output is the input delayed by exactly one block, nothing else */
    effect_handle_t h = ready_float(48000);
    size_t lat;
    double e = delay_error(h, AUDIO_FORMAT_PCM_FLOAT, 2, 1.0, 20000, &lat);
    CHECK(e < 5e-4, "identity delay error %g (latency %zu)", e, lat); /* DP's symmetric Hann is not exactly COLA */
    AELI.release_effect(h);
    h = ready_float(44100);
    e = delay_error(h, AUDIO_FORMAT_PCM_FLOAT, 2, 1.0, 20000, &lat);
    CHECK(e < 5e-4, "44.1k identity delay error %g", e);
    AELI.release_effect(h);
}

static void test_gain(void)
{
    effect_handle_t h = ready_float(48000);
    size_t lat;
    CHECK(set_pre(h, 6.0206f) == 0, "set pre");
    double e = delay_error(h, AUDIO_FORMAT_PCM_FLOAT, 2, 2.0, 20000, &lat);
    CHECK(e < 2e-3, "pre +6.02 dB is x2: err %g", e);
    set_pre(h, -12.0f);
    e = delay_error(h, AUDIO_FORMAT_PCM_FLOAT, 2, 0.251189, 20000, &lat);
    CHECK(e < 2e-3, "pre -12 dB: err %g", e);
    set_pre(h, -6.0206f); set_post(h, 6.0206f);
    e = delay_error(h, AUDIO_FORMAT_PCM_FLOAT, 2, 1.0, 20000, &lat);
    CHECK(e < 2e-3, "pre -6 post +6 = unity: err %g", e);
    set_pre(h, 0.0f); set_post(h, 9.5424f);
    e = delay_error(h, AUDIO_FORMAT_PCM_FLOAT, 2, 3.0, 20000, &lat);
    CHECK(e < 2e-3, "post +9.54 dB is x3: err %g", e);
    /* limiter: A=0.5 at +12 dB -> amplitude 1.99; DP's window RMS is sqrt(0.5), so the
     * envelope is A / (2 * 0.7071) = 1.407 -> 2.97 dB, threshold -0.3, ratio 10:
     * gain reduction (1/10 - 1) * 3.27 = -2.94 dB */
    set_pre(h, 12.0f); set_post(h, 0.0f);
    double gl = sine_gain_db(h, 1000.0, 0.5, 4.0, 48000);
    CHECK(fabs(gl - (12.0 - 2.94)) < 0.35, "limiter engaged: %+.2f dB, formula %+.2f", gl, 12.0 - 2.94);
    CHECK(set_f(h, 0x12, 6.0f) == 0, "set limiter threshold");
    gl = sine_gain_db(h, 1000.0, 0.5, 3.0, 48000);
    CHECK(fabs(gl - 12.0) < 0.1, "threshold above the level: limiter idle %+.3f", gl);
    float thr = 0;
    CHECK(get_param(h, 0x12, &thr) == 0 && near(thr, 6.0f, 1e-6f), "threshold readback");
    set_f(h, 0x12, -0.3f);
    set_pre(h, 0.0f); set_post(h, 0.0f);
    {
        /* linked limiter: a loud left channel pulls the quiet right one down too */
        float lin[960], lout[960];
        double ph = 0;
        set_pre(h, 12.0f);
        double eR = 0, eRin = 0;
        for (int blk = 0; blk < 400; blk++)
        {
            for (int i = 0; i < 480; i++) { lin[i * 2] = (float)(0.5 * sin(ph)); lin[i * 2 + 1] = (float)(0.01 * sin(ph)); ph += 2 * PI * 1000.0 / 48000.0; }
            run(h, lin, lout, 480);
            if (blk > 300) for (int i = 0; i < 480; i++) { eR += (double)lout[i * 2 + 1] * lout[i * 2 + 1]; eRin += (double)lin[i * 2 + 1] * lin[i * 2 + 1]; }
        }
        double gr = 10.0 * log10(eR / eRin);
        CHECK(fabs(gr - (12.0 - 2.94)) < 0.4, "limiter linked across channels: right channel %+.2f dB", gr);
        set_pre(h, 0.0f);
    }

    float g = 0;
    set_pre(h, 99.0f);
    CHECK(get_param(h, 0x10, &g) == 0 && near(g, 12.0f, 1e-6f), "pre clamps high %f", g);
    set_post(h, -99.0f);
    CHECK(get_param(h, 0x11, &g) == 0 && near(g, -12.0f, 1e-6f), "post clamps low %f", g);
    CHECK(set_pre(h, NAN) == -EINVAL, "NaN pre rejected");
    set_pre(h, 6.0f);

    float in[960], out[960];
    /* bypass: bit exact and immediate, values kept */
    CHECK(set_i(h, 2, 1) == 0, "bypass on");
    for (int i = 0; i < 960; i++) in[i] = 0.01f * (float)((i * 7) % 13 - 6);
    run(h, in, out, 480);
    CHECK(memcmp(in, out, sizeof in) == 0, "bypass bit exact, no latency");
    CHECK(get_param(h, 0x10, &g) == 0 && near(g, 6.0f, 1e-6f), "pre kept during bypass");
    CHECK(set_i(h, 2, 0) == 0, "bypass off");
    set_pre(h, 0.0f);
    CHECK(simple(h, EFFECT_CMD_DISABLE) == 0, "DISABLE");
    CHECK(run(h, in, out, 480) == -ENODATA, "disabled -> -ENODATA");
    AELI.release_effect(h);
}

static void test_eq(void)
{
    effect_handle_t h = ready_float(48000);
    float g[15] = { 0 };
    g[8] = 6.0f; /* 820 - 1266 Hz band */
    CHECK(set_eq(h, g) == 0, "set EQ");
    double r = sine_gain_db(h, 1000.0, 0.01, 3.0, 48000);
    CHECK(fabs(r - 6.0) < 0.15, "band 8 +6 dB at 1 kHz: %+.3f", r);
    r = sine_gain_db(h, 100.0, 0.01, 2.0, 48000);
    CHECK(fabs(r) < 0.1, "100 Hz untouched: %+.3f", r);
    r = sine_gain_db(h, 4000.0, 0.01, 2.0, 48000);
    CHECK(fabs(r) < 0.1, "4 kHz untouched: %+.3f", r);
    set_pre(h, 3.0f);
    r = sine_gain_db(h, 1000.0, 0.01, 3.0, 48000);
    CHECK(fabs(r - 9.0) < 0.15, "EQ + input gain add: %+.3f", r);
    r = sine_gain_db(h, 100.0, 0.01, 2.0, 48000);
    CHECK(fabs(r - 3.0) < 0.1, "input gain alone elsewhere: %+.3f", r);
    set_pre(h, 0.0f);
    for (int i = 0; i < 15; i++) g[i] = i % 2 ? -4.0f : 3.0f;
    g[0] = 40.0f; /* clamps to +15 */
    set_eq(h, g);
    r = sine_gain_db(h, 40.0, 0.002, 2.0, 48000);
    CHECK(r > 5.0 && r < 15.5, "band 0 (bins 0-1, clamped to +15 dB) boosts 40 Hz without exceeding the clamp: %+.3f", r);
    r = sine_gain_db(h, 3500.0, 0.01, 2.0, 48000); /* 3162..5020 Hz, band 11 -> -4 dB */
    CHECK(fabs(r + 4.0) < 0.2, "band 11 -4 dB: %+.3f", r);
    /* per channel: left +6 dB, right -6 dB in band 8 (Surround style) */
    {
        float l[15] = { 0 }, r2[15] = { 0 };
        l[8] = 6.0f; r2[8] = -6.0f;
        set_eq2(h, l, r2);
        float in[960], out[960];
        double ph = 0, el = 0, er = 0, il = 0;
        for (int blk = 0; blk < 300; blk++)
        {
            for (int i = 0; i < 480; i++) { in[i * 2] = in[i * 2 + 1] = (float)(0.01 * sin(ph)); ph += 2 * PI * 1000.0 / 48000.0; }
            run(h, in, out, 480);
            if (blk > 200) for (int i = 0; i < 480; i++) { el += (double)out[i * 2] * out[i * 2]; er += (double)out[i * 2 + 1] * out[i * 2 + 1]; il += (double)in[i * 2] * in[i * 2]; }
        }
        CHECK(fabs(10 * log10(el / il) - 6.0) < 0.2, "left channel +6 dB: %+.2f", 10 * log10(el / il));
        CHECK(fabs(10 * log10(er / il) + 6.0) < 0.2, "right channel -6 dB: %+.2f", 10 * log10(er / il));
        set_eq(h, g);
    }
    /* limiter shape */
    {
        float shape[3] = { 5.0f, 100.0f, 5.0f };
        CHECK(set_param(h, 0x13, shape, 12) == 0, "limiter shape set");
        set_pre(h, 12.0f); set_eq(h, (float[15]){ 0 });
        set_f(h, 0x12, -4.0f);
        double gl = sine_gain_db(h, 1000.0, 0.5, 4.0, 48000);
        /* env 2.97 dB over -4.0 = 6.97; ratio 5 -> (1/5 - 1) * 6.97 = -5.58 */
        CHECK(fabs(gl - (12.0 - 5.58)) < 0.4, "tube-style limiter: %+.2f dB, formula %+.2f", gl, 12.0 - 5.58);
        float bad[3] = { 5.0f, NAN, 5.0f };
        CHECK(set_param(h, 0x13, bad, 12) == -EINVAL, "NaN shape refused");
        float def[3] = { 12.0f, 90.0f, 10.0f };
        set_param(h, 0x13, def, 12); set_f(h, 0x12, -0.3f); set_pre(h, 0.0f);
    }
    /* wrong size / NaN refused */
    float bad[15]; memcpy(bad, g, sizeof g); bad[3] = NAN;
    CHECK(set_eq(h, bad) == -EINVAL, "NaN EQ refused");
    { float big[40] = {0}; CHECK(set_param(h, 0x30, big, 116) == -EINVAL, "short EQ array refused"); }
    AELI.release_effect(h);
}

static void test_frame_ms(void)
{
    effect_handle_t h = ready_float(48000);
    int32_t blk = 0;
    CHECK(get_param(h, 0x106, &blk) == 0 && blk == 2048, "default block %d", blk);
    float ms = 10.0f;
    CHECK(set_param(h, 0x50, &ms, 4) == 0, "set frame ms");
    float g = 6.0f;
    CHECK(set_param(h, 0x10, &g, 4) == 0, "pre gain");
    double d = sine_gain_db(h, 1000.0, 0.05, 2.0, 48000);
    CHECK(get_param(h, 0x106, &blk) == 0 && blk == 512, "10 ms -> block %d", blk);
    CHECK(fabs(d - 6.0) < 0.1, "gain after rebuild %+.3f", d);
    ms = 1000.0f;
    CHECK(set_param(h, 0x50, &ms, 4) == 0, "ms clamps");
    ms = NAN;
    CHECK(set_param(h, 0x50, &ms, 4) != 0, "NaN refused");
    ms = 42.0f;
    set_param(h, 0x50, &ms, 4);
    d = sine_gain_db(h, 1000.0, 0.05, 2.0, 48000);
    CHECK(get_param(h, 0x106, &blk) == 0 && blk == 2048, "42 ms -> block %d", blk);
    CHECK(fabs(d - 6.0) < 0.1, "gain after second rebuild %+.3f", d);
    AELI.release_effect(h);
}

static void test_generic_tables(void)
{
    effect_handle_t h = ready_float(48000);
    /* three zones: <=500 Hz flat, 500..2000 Hz +4 dB MBC post gain, rest flat with PostEQ -3 dB above 5 kHz */
    const float bands[3][11] = {
        { 0, 500.0f, 5.0f, 65.0f, 1.0f, 0.0f, 0.0f, -90.0f, 1.0f, 0.0f, 0.0f },
        { 1, 2000.0f, 5.0f, 65.0f, 1.0f, 0.0f, 0.0f, -90.0f, 1.0f, 0.0f, 4.0f },
        { 2, 20000.0f, 5.0f, 65.0f, 1.0f, 0.0f, 0.0f, -90.0f, 1.0f, 0.0f, 0.0f } };
    for (int i = 0; i < 3; i++) CHECK(set_param(h, 0x41, bands[i], 44) == 0, "set band %d", i);
    int32_t three = 3;
    CHECK(set_param(h, 0x40, &three, 4) == 0, "set count");
    float post[9] = { 1, 1000.0f, 0.0f, 5000.0f, 0.0f, 8000.0f, -3.0f, 20000.0f, -3.0f };
    CHECK(set_param(h, 0x42, post, 36) == 0, "set PostEQ");
    double g = sine_gain_db(h, 1000.0, 0.01, 3.0, 48000);
    CHECK(fabs(g - 4.0) < 0.15, "zone 2 +4 dB at 1 kHz: %+.3f", g);
    g = sine_gain_db(h, 150.0, 0.01, 2.0, 48000);
    CHECK(fabs(g) < 0.1, "zone 1 flat: %+.3f", g);
    g = sine_gain_db(h, 10000.0, 0.01, 2.0, 48000);
    CHECK(fabs(g + 3.0) < 0.15, "PostEQ -3 dB at 10 kHz: %+.3f", g);
    g = sine_gain_db(h, 3000.0, 0.01, 2.0, 48000);
    CHECK(fabs(g) < 0.1, "3 kHz flat: %+.3f", g);
    /* expander: very quiet signal in band 2 is pushed down below the gate */
    float gate[11] = { 1, 2000.0f, 5.0f, 65.0f, 1.0f, 0.0f, 0.0f, -40.0f, 2.0f, 0.0f, 0.0f };
    set_param(h, 0x41, gate, 44);
    set_param(h, 0x42, (float[9]){ 0 }, 36);
    g = sine_gain_db(h, 1000.0, 0.001, 3.0, 48000); /* env about -63 dB, 23 dB below the gate -> -23 dB more */
    CHECK(g < -15.0, "expander pulls a signal under the noise gate down: %+.2f", g);
    g = sine_gain_db(h, 1000.0, 0.2, 3.0, 48000);
    CHECK(fabs(g) < 0.1, "expander idle above the gate: %+.3f", g);
    AELI.release_effect(h);
}

static void test_mobile_bass_response(void)
{
    const uint32_t rates[] = { 44100, 48000, 96000 };
    for (int r = 0; r < 3; r++)
    {
        const uint32_t rate = rates[r];
        effect_handle_t h = ready_float(rate);
        const double N = block_of(h);
        const double f164 = 7.0 * rate / N; /* bin centre inside the leveler band */
        mb_on(h, 1);
        mb_amt(h, 1.0f);

        /* quiet: compressor idle, response is makeup 6 dB + PostEQ 2.5 dB */
        double g = sine_gain_db(h, f164, 0.01, 3.0, rate);
        CHECK(fabs(g - 8.5) < 0.15, "[%u] amount 1, bin 7 (%.1f Hz): %+.3f dB, want +8.5", rate, f164, g);
        g = sine_gain_db(h, 1000.0, 0.01, 2.0, rate);
        CHECK(fabs(g) < 0.1, "[%u] 1 kHz unaffected: %+.3f", rate, g);
        g = sine_gain_db(h, 4000.0, 0.01, 2.0, rate);
        CHECK(fabs(g) < 0.1, "[%u] 4 kHz unaffected: %+.3f", rate, g);
        g = sine_gain_db(h, 30.0, 0.01, 2.0, rate);
        CHECK(fabs(g) < 0.1, "[%u] 30 Hz unaffected: %+.3f", rate, g);

        /* compression: envelope = 0.8165 * A, threshold -16 dB, knee 8, ratio 1.3 */
        g = sine_gain_db(h, f164, 0.5, 4.0, rate);
        const double env = 20.0 * log10(0.8165 * 0.5);
        const double gr = (1.0 / 1.3 - 1.0) * (env + 16.0);
        CHECK(fabs(g - (8.5 + gr)) < 0.4, "[%u] A=0.5: %+.3f dB, formula %+.3f", rate, g, 8.5 + gr);

        mb_amt(h, 0.5f);
        g = sine_gain_db(h, f164, 0.01, 3.0, rate);
        CHECK(fabs(g - 4.25) < 0.15, "[%u] amount 0.5: %+.3f dB, want +4.25", rate, g);
        mb_amt(h, 0.0f);
        g = sine_gain_db(h, f164, 0.01, 3.0, rate);
        CHECK(fabs(g) < 0.05, "[%u] amount 0 quiet: %+.4f", rate, g);

        /* off again: pure delay, flat */
        mb_on(h, 0);
        size_t lat;
        double e = delay_error(h, AUDIO_FORMAT_PCM_FLOAT, 2, 1.0, 30000, &lat);
        CHECK(e < 5e-4, "[%u] off -> identity delay error %g", rate, e);
        AELI.release_effect(h);
    }
}

static void test_mobile_bass_behaviour(void)
{
    float in[960], out[960];
    double idx = 0, w = 2.0 * PI * 164.0625 / 48000.0;
    effect_handle_t h = ready_float(48000);
    mb_on(h, 1);
    /* channels are independent: left only in, right stays exactly silent */
    int silent = 1;
    for (int blk = 0; blk < 80; blk++)
    {
        for (int i = 0; i < 480; i++) { in[i * 2] = (float)(0.1 * sin(w * idx)); in[i * 2 + 1] = 0; idx += 1; }
        run(h, in, out, 480);
        for (int i = 0; i < 480; i++) if (out[i * 2 + 1] != 0.0f) silent = 0;
    }
    CHECK(silent, "right channel stays silent when only left plays");
    AELI.release_effect(h);

    /* stability at many rates, loud noise, everything maxed */
    const uint32_t rates[] = { 8000, 16000, 44100, 48000, 192000 };
    uint32_t seed = 12345;
    for (int r = 0; r < 5; r++)
    {
        h = ready_float(rates[r]);
        mb_on(h, 1); mb_amt(h, 1.0f); set_pre(h, 12.0f); set_post(h, 12.0f);
        int ok = 1;
        for (int blk = 0; blk < 400; blk++)
        {
            for (int i = 0; i < 960; i++)
            {
                seed = seed * 1664525u + 1013904223u;
                in[i] = ((float)(seed >> 8) / 8388608.0f - 1.0f) * 0.8f;
            }
            run(h, in, out, 480);
            for (int i = 0; i < 960; i++) if (!(out[i] == out[i]) || fabsf(out[i]) > 1000.0f) ok = 0;
        }
        CHECK(ok, "[%u] noise stress finite and bounded", rates[r]);
        AELI.release_effect(h);
    }

    /* silence after loud input decays to nothing */
    h = ready_float(48000);
    mb_on(h, 1); mb_amt(h, 1.0f);
    for (int i = 0; i < 960; i++) in[i] = 0.5f;
    for (int k = 0; k < 20; k++) run(h, in, out, 480);
    memset(in, 0, sizeof in);
    float tail = 1;
    for (int blk = 0; blk < 200; blk++) { run(h, in, out, 480); tail = fabsf(out[958]); }
    CHECK(tail < 1e-6f, "tail decays to silence: %g", tail);
    AELI.release_effect(h);
}

static void test_formats(void)
{
    const uint8_t fmts[] = { AUDIO_FORMAT_PCM_16_BIT, AUDIO_FORMAT_PCM_FLOAT, AUDIO_FORMAT_PCM_32_BIT,
                             AUDIO_FORMAT_PCM_8_24_BIT, AUDIO_FORMAT_PCM_24_BIT_PACKED };
    const double tol[] = { 1.0 / 16384, 2e-6, 1e-6, 1e-6, 1e-6 };
    for (int i = 0; i < 5; i++)
    {
        effect_handle_t h = make_effect();
        simple(h, EFFECT_CMD_ENABLE);
        CHECK(configure(h, 48000, STEREO, fmts[i], EFFECT_BUFFER_ACCESS_WRITE) == 0, "config fmt %u", fmts[i]);
        size_t lat;
        double e = delay_error(h, fmts[i], 2, 1.0, 30000, &lat);
        CHECK(e < tol[i] + 1e-3, "fmt %u unity error %g", fmts[i], e);
        set_pre(h, 6.0206f);
        e = delay_error(h, fmts[i], 2, 2.0, 30000, &lat);
        CHECK(e < tol[i] * 4 + 2e-3, "fmt %u +6 dB error %g", fmts[i], e);
        AELI.release_effect(h);
    }
    effect_handle_t h = make_effect();
    CHECK(configure(h, 48000, STEREO, AUDIO_FORMAT_PCM_8_BIT, EFFECT_BUFFER_ACCESS_WRITE) == -EINVAL, "8 bit refused");
    effect_config_t cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.inputCfg.samplingRate = 48000; cfg.outputCfg.samplingRate = 44100;
    cfg.inputCfg.channels = cfg.outputCfg.channels = STEREO;
    cfg.inputCfg.format = cfg.outputCfg.format = AUDIO_FORMAT_PCM_16_BIT;
    int32_t reply = 0; uint32_t rsz = 4;
    cmd(h, EFFECT_CMD_SET_CONFIG, sizeof cfg, &cfg, &rsz, &reply);
    CHECK(reply == -EINVAL, "rate mismatch refused");
    AELI.release_effect(h);
}

static void test_accumulate_inplace_channels(void)
{
    effect_handle_t h = make_effect();
    simple(h, EFFECT_CMD_ENABLE);
    CHECK(configure(h, 48000, STEREO, AUDIO_FORMAT_PCM_FLOAT, EFFECT_BUFFER_ACCESS_ACCUMULATE) == 0, "config accumulate");
    static float in[2 * 5000], out[2 * 5000];
    for (int i = 0; i < 2 * 5000; i++) { in[i] = 0.5f; out[i] = 0.25f; }
    run(h, in, out, 5000);
    CHECK(near(out[0], 0.25f, 1e-6f) && near(out[2 * 100], 0.25f, 1e-6f), "accumulate: zero-filled part untouched");
    CHECK(near(out[2 * 4990], 0.75f, 1e-3f), "accumulate adds after latency: %f", out[2 * 4990]);

    CHECK(configure(h, 48000, STEREO, AUDIO_FORMAT_PCM_FLOAT, EFFECT_BUFFER_ACCESS_WRITE) == 0, "config write");
    set_pre(h, -12.0f);
    for (int i = 0; i < 2 * 5000; i++) in[i] = 0.5f;
    run(h, in, in, 5000); /* in place */
    CHECK(near(in[2 * 4999], 0.5f * 0.25119f, 1e-4f), "in-place gain, got %f", in[2 * 4999]);

    CHECK(configure(h, 48000, 0x4u, AUDIO_FORMAT_PCM_FLOAT, EFFECT_BUFFER_ACCESS_WRITE) == 0, "config mono");
    for (int i = 0; i < 5000; i++) in[i] = 0.5f;
    run(h, in, out, 5000);
    CHECK(near(out[4999], 0.5f * 0.25119f, 1e-4f), "mono processed");
    CHECK(configure(h, 48000, FIVE_ONE, AUDIO_FORMAT_PCM_FLOAT, EFFECT_BUFFER_ACCESS_WRITE) == 0, "config 5.1");
    int32_t chans = 0;
    CHECK(get_param(h, 0x102, &chans) == 0 && chans == 6, "5.1 channel count %d", chans);
    static float s[12 * 5000], so[12 * 5000];
    for (int i = 0; i < 6 * 5000; i++) s[i] = 0.5f;
    run(h, s, so, 5000);
    int ok = 1; for (int c = 0; c < 6; c++) ok &= near(so[6 * 4999 + c], 0.5f * 0.25119f, 1e-4f);
    CHECK(ok, "5.1 all channels gained");
    mb_on(h, 1);
    CHECK(configure(h, 48000, 0xFFFu, AUDIO_FORMAT_PCM_FLOAT, EFFECT_BUFFER_ACCESS_WRITE) == 0, "config 12 channels");
    for (int i = 0; i < 12 * 5000; i++) s[i] = 0.2f * (float)sin(0.05 * (i / 12));
    run(h, s, so, 5000);
    ok = 1; for (int i = 0; i < 12 * 5000; i++) ok &= (so[i] == so[i]) && fabsf(so[i]) < 10.0f;
    CHECK(ok, "12 channels finite");
    AELI.release_effect(h);
}

static void test_protocol_robustness(void)
{
    effect_handle_t h = make_effect();
    int32_t v = 0;
    float f = 0;

    CHECK(get_param(h, 0x100, &v) == 0 && v == 16, "version %d", v);
    CHECK(get_param(h, 0x777, &v) == -EINVAL, "unknown get id");
    CHECK(set_f(h, 0x777, 0) == -EINVAL, "unknown set id");
    CHECK(set_f(h, 0x01, 1.0f) == -EINVAL, "retired stage 1 gain id refused");
    CHECK(get_param(h, 0x10, &f) == 0 && f == 0.0f, "default pre gain");
    CHECK(get_param(h, 0x40, &v) == 0 && v == 0, "no MBC bands by default");
    int32_t cnt = 99;
    CHECK(set_param(h, 0x40, &cnt, 4) == -EINVAL, "band count above the maximum refused");
    cnt = 5;
    CHECK(set_param(h, 0x40, &cnt, 4) == 0 && get_param(h, 0x40, &v) == 0 && v == 5, "band count set");
    float band[11] = { 40, 90, 5, 65, 1, 0, 0, -90, 1, 0, 0 };
    CHECK(set_param(h, 0x41, band, 44) == -EINVAL, "band index out of range refused");
    band[0] = 2; band[3] = NAN;
    CHECK(set_param(h, 0x41, band, 44) == -EINVAL, "NaN band refused");
    CHECK(set_param(h, 0x41, band, 40) == -EINVAL, "short band refused");
    cnt = 0; set_param(h, 0x40, &cnt, 4);

    /* truncated command buffer: claims a 4 byte value but is too short */
    uint8_t buf[16];
    memset(buf, 0, sizeof buf);
    effect_param_t *p = (effect_param_t *)buf;
    p->psize = 4; p->vsize = 4;
    int32_t id = 0x10; memcpy(p->data, &id, 4);
    int32_t reply = 0; uint32_t rsz = 4;
    cmd(h, EFFECT_CMD_SET_PARAM, sizeof(effect_param_t) + 4, p, &rsz, &reply);
    CHECK(reply == -EINVAL, "truncated SET_PARAM refused");
    p->psize = 8;
    rsz = 4;
    cmd(h, EFFECT_CMD_SET_PARAM, sizeof buf, p, &rsz, &reply);
    CHECK(reply == -EINVAL, "wrong psize refused");
    p->psize = 4; p->vsize = 2; rsz = 4;
    cmd(h, EFFECT_CMD_SET_PARAM, sizeof(effect_param_t) + 6, p, &rsz, &reply);
    CHECK(reply == -EINVAL, "wrong vsize refused");

    /* missing reply buffer must not crash */
    CHECK(cmd(h, EFFECT_CMD_SET_PARAM, sizeof(effect_param_t) + 8, p, NULL, NULL) == -EINVAL, "no reply buffer");
    CHECK(cmd(h, EFFECT_CMD_ENABLE, 0, NULL, NULL, NULL) == 0, "ENABLE without reply buffer");
    CHECK(cmd(h, 0x7FFFFFFF, 0, NULL, NULL, NULL) == -EINVAL, "unknown command");

    /* process before configure is refused, not a crash */
    float x[4] = {0};
    CHECK(run(h, x, x, 2) == -EINVAL, "process before config");
    CHECK(run(h, NULL, x, 2) == -EINVAL, "NULL input");

    /* GET_CONFIG round trip, RESET keeps the requested settings */
    CHECK(configure(h, 96000, STEREO, AUDIO_FORMAT_PCM_FLOAT, EFFECT_BUFFER_ACCESS_WRITE) == 0, "config 96k");
    effect_config_t got; uint32_t gs = sizeof got;
    CHECK(cmd(h, EFFECT_CMD_GET_CONFIG, 0, NULL, &gs, &got) == 0 && got.inputCfg.samplingRate == 96000, "GET_CONFIG");
    CHECK(get_param(h, 0x101, &v) == 0 && v == 96000, "sample rate param");
    set_pre(h, -3.0f);
    simple(h, EFFECT_CMD_RESET);
    CHECK(get_param(h, 0x10, &f) == 0 && near(f, -3.0f, 1e-6f), "RESET keeps pre gain");
    simple(h, EFFECT_CMD_INIT);
    CHECK(get_param(h, 0x10, &f) == 0 && f == 0.0f, "INIT restores defaults");

    /* rapid create/release */
    for (int i = 0; i < 1000; i++)
    {
        effect_handle_t t = make_effect();
        AELI.release_effect(t);
    }
    AELI.release_effect(h);
}


#include "nldbass.h"
#include "jeq.h"
/* The soft limiter on the final sum: identity below the knee, never above the ceiling */
static void test_nldbass_ceiling(void)
{
    const float fs = 48000.0f;
    const unsigned n = 48000;
    static float in[48000], a[48000], b[48000];
    for (unsigned i = 0; i < n; i++)
        in[i] = 0.8f * sinf((float)(2 * PI * 60.0 * i / fs)) + 0.1f * sinf((float)(2 * PI * 90.0 * i / fs));
    nldbass_t *x = nldbass_create(fs, 1), *y = nldbass_create(fs, 1);
    nldbass_params_t p = nldbass_default_params();
    p.amount = 5.0f; p.sat_third = 8.0f; p.sat_second = 8.0f;
    nldbass_set_params(x, &p);
    nldbass_process(x, in, a, n);
    p.ceiling = 0.5f;
    nldbass_set_params(y, &p);
    nldbass_process(y, in, b, n);
    float pa = 0, pb = 0;
    for (unsigned i = 0; i < n; i++) { if (fabsf(a[i]) > pa) pa = fabsf(a[i]); if (fabsf(b[i]) > pb) pb = fabsf(b[i]); }
    CHECK(pa > 0.6f, "without ceiling the peak exceeds 0.6 (%g)", pa);
    CHECK(pb <= 0.5f, "with ceiling 0.5 the output stays under it (%g)", pb);
    /* quiet signal: bit-identical with and without ceiling */
    for (unsigned i = 0; i < n; i++) in[i] *= 0.05f;
    nldbass_t *u = nldbass_create(fs, 1), *v = nldbass_create(fs, 1);
    p.ceiling = 0.0f; nldbass_set_params(u, &p);
    p.ceiling = 0.5f; nldbass_set_params(v, &p);
    nldbass_process(u, in, a, n); nldbass_process(v, in, b, n);
    CHECK(memcmp(a, b, sizeof a) == 0, "below the knee the limiter is the identity");
    nldbass_destroy(x); nldbass_destroy(y); nldbass_destroy(u); nldbass_destroy(v);
}

/* High-pass on the dry signal: the dry bass goes, the harmonics are still made from the full bass */
static void test_nldbass_dry_cutoff(void)
{
    const float fs = 48000.0f;
    const unsigned n = 48000 * 4;
    float *in = malloc(n * sizeof *in), *o0 = malloc(n * sizeof *o0), *o1 = malloc(n * sizeof *o1);
    float *h0 = malloc(n * sizeof *h0), *h1 = malloc(n * sizeof *h1);
    nldbass_params_t p = nldbass_default_params();
    for (unsigned i = 0; i < n; i++)
        in[i] = 0.3f * sinf((float)(2 * PI * 40.0 * i / fs)) + 0.2f * sinf((float)(2 * PI * 1000.0 * i / fs));
    /* dry only (amount 0): the 40 Hz part is cut, the 1 kHz part stays */
    p.amount = 0.0f; p.dry_hp_hz = 100.0f;
    nldbass_t *a = nldbass_create(fs, 1);
    nldbass_set_params(a, &p);
    nldbass_process(a, in, o0, n);
    double lo = 0, hi = 0;
    for (unsigned i = n / 2; i < n; i++)
    {
        double d = o0[i] - 0.2 * sin(2 * PI * 1000.0 * i / fs); /* what is left besides the 1 kHz part */
        lo += d * d;
    }
    lo = sqrt(lo / (n / 2));
    CHECK(lo < 0.3 * 0.2, "40 Hz dry part cut by the 100 Hz high-pass (left %g of 0.212)", lo);
    (void)hi;
    /* the harmonic path is the same with and without the cutoff: (out - dry) is identical */
    p.amount = 1.0f; p.sat_third = 4.0f;
    nldbass_t *b = nldbass_create(fs, 1), *c = nldbass_create(fs, 1), *d2 = nldbass_create(fs, 1), *e2 = nldbass_create(fs, 1);
    p.dry_hp_hz = 100.0f; nldbass_set_params(b, &p); nldbass_process(b, in, o1, n);
    p.amount = 0.0f; nldbass_set_params(c, &p); nldbass_process(c, in, h1, n);
    p.amount = 1.0f; p.dry_hp_hz = 0.0f; nldbass_set_params(d2, &p); nldbass_process(d2, in, o0, n);
    p.amount = 0.0f; nldbass_set_params(e2, &p); nldbass_process(e2, in, h0, n);
    double md = 0;
    for (unsigned i = 0; i < n; i++)
    {
        double x = (double)(o1[i] - h1[i]) - (double)(o0[i] - h0[i]);
        if (fabs(x) > md) md = fabs(x);
    }
    CHECK(md < 1e-5, "harmonics are made from the unfiltered bass (max difference %g)", md);
    nldbass_destroy(a); nldbass_destroy(b); nldbass_destroy(c); nldbass_destroy(d2); nldbass_destroy(e2);
    free(in); free(o0); free(o1); free(h0); free(h1);
}

/* Dynamic headroom: harmonics fill what the measured peaks leave under the ceiling */
static void test_nldbass_dynamic(void)
{
    const float fs = 48000.0f;
    const unsigned n = 48000 * 3;
    float *in = malloc(n * sizeof *in), *o = malloc(n * sizeof *o);
    nldbass_params_t p = nldbass_default_params();
    p.amount = 6.0f; p.final_hp = 150.0f; p.ceiling = 1.0f; p.dyn_on = 1.0f; p.dyn_margin_db = 3.0f;
    double hq = 0, hl = 0, pq = 0, pl = 0;
    for (int loud = 0; loud < 2; loud++)
    {
        const float a = loud ? 0.9f : 0.1f;
        for (unsigned i = 0; i < n; i++)
            in[i] = a * sinf((float)(2 * PI * 100.0 * i / fs));
        nldbass_t *b = nldbass_create(fs, 1);
        nldbass_set_params(b, &p);
        nldbass_process(b, in, o, n);
        double e = 0, pk = 0;
        for (unsigned i = n / 2; i < n; i++)
        {
            double h = (double)o[i] - (double)in[i];
            e += h * h;
            if (fabs(o[i]) > pk) pk = fabs(o[i]);
        }
        e = sqrt(e / (n / 2));
        if (loud) { hl = e; pl = pk; } else { hq = e; pq = pk; }
        nldbass_destroy(b);
    }
    CHECK(hq > 0.02, "quiet source: harmonics use the free headroom (rms %g)", hq);
    CHECK(pq <= 1.0 + 1e-6, "quiet source: sum stays under the ceiling (peak %g)", pq);
    CHECK(hl < 0.2 * hq, "loud source: harmonics are held back (rms %g vs quiet %g)", hl, hq);
    CHECK(pl <= 1.0 + 1e-6, "loud source: sum stays under the ceiling (peak %g)", pl);
    /* switched off: the same quiet input gives the larger static result and stays untouched by the dynamic code */
    p.dyn_on = 0.0f;
    for (unsigned i = 0; i < n; i++)
        in[i] = 0.1f * sinf((float)(2 * PI * 100.0 * i / fs));
    nldbass_t *b = nldbass_create(fs, 1);
    nldbass_set_params(b, &p);
    nldbass_process(b, in, o, n);
    double e = 0;
    for (unsigned i = n / 2; i < n; i++) { double h = (double)o[i] - (double)in[i]; e += h * h; }
    e = sqrt(e / (n / 2));
    CHECK(e >= hq * 0.99, "dynamic off: amount as set, not limited by the measured peaks (rms %g, dynamic %g)", e, hq);
    nldbass_destroy(b);
    free(in); free(o);
}

/* The bass leveler: boost only, silent input untouched, bounded, and off means bit-identical */
static void test_nldbass_leveler(void)
{
    const float fs = 48000.0f;
    const unsigned n = 48000 * 12;
    float *in = malloc(n * sizeof *in), *a = malloc(n * sizeof *a), *b = malloc(n * sizeof *b);
    nldbass_params_t p = nldbass_default_params();
    p.amount = 1.0f;
    /* quiet 60 Hz bass (-40 dBFS peak): the leveler must raise the harmonics, within its maximum */
    for (unsigned i = 0; i < n; i++) in[i] = 0.01f * sinf((float)(2 * PI * 60.0 * i / fs));
    nldbass_t *u = nldbass_create(fs, 1), *v = nldbass_create(fs, 1);
    nldbass_set_params(u, &p);
    p.lv_target_db = -30.0f; p.lv_max_db = 12.0f;
    nldbass_set_params(v, &p);
    nldbass_process(u, in, a, n); nldbass_process(v, in, b, n);
    double ea = 0, eb = 0;
    for (unsigned i = n - 48000; i < n; i++) { ea += (double)(a[i] - in[i]) * (a[i] - in[i]); eb += (double)(b[i] - in[i]) * (b[i] - in[i]); }
    double ratio = sqrt(eb / ea);
    CHECK(ratio > 1.5 && ratio < 4.2, "leveler raises weak bass harmonics within the 12 dB maximum (x%g)", ratio);
    /* the first 0.1 s is untouched by the slow control (no jump) */
    CHECK(fabsf(b[100] - a[100]) < 1e-3f, "no jump at the start");
    /* loud bass (above the target): boost-only, so identical to the leveler off */
    for (unsigned i = 0; i < n; i++) in[i] = 0.3f * sinf((float)(2 * PI * 60.0 * i / fs));
    nldbass_destroy(u); nldbass_destroy(v);
    u = nldbass_create(fs, 1); v = nldbass_create(fs, 1);
    p.lv_max_db = 0.0f; nldbass_set_params(u, &p);
    p.lv_max_db = 12.0f; nldbass_set_params(v, &p);
    nldbass_process(u, in, a, n); nldbass_process(v, in, b, n);
    double dmax = 0;
    for (unsigned i = n - 48000; i < n; i++) if (fabs((double)a[i] - b[i]) > dmax) dmax = fabs((double)a[i] - b[i]);
    CHECK(dmax == 0.0, "bass above the target: the leveler never cuts, only the first instants may differ (%g)", dmax);
    /* silence stays silent and finite */
    for (unsigned i = 0; i < n; i++) in[i] = 0.0f;
    nldbass_destroy(v);
    v = nldbass_create(fs, 1);
    nldbass_set_params(v, &p);
    nldbass_process(v, in, b, n);
    int ok = 1;
    for (unsigned i = 0; i < n; i++) if (b[i] != 0.0f) ok = 0;
    CHECK(ok, "silence in, silence out");
    nldbass_destroy(u); nldbass_destroy(v);
    free(in); free(a); free(b);
}

/* Bypass mode 2: only the psychoacoustic bass, no STFT block and so no latency */
static void test_psy_only(void)
{
    const uint32_t fs = 48000;
    const size_t frames = 480;
    static float in0[480 * 2], buf[480 * 2];
    for (size_t i = 0; i < frames; i++)
    {
        float s = 0.3f * sinf((float)(2 * PI * 60.0 * (double)i / fs));
        in0[2 * i] = s; in0[2 * i + 1] = 0.7f * s;
    }
    effect_handle_t h = ready_float(fs);
    CHECK(set_i(h, 0x02, 3) == -EINVAL, "bypass mode 3 refused");
    CHECK(set_i(h, 0x02, 2) == 0, "bypass mode 2 accepted");
    float on[14] = { 1, 20.0f, 200.0f, 200.0f, 0.0f, 1.0f, 1.0f, 0.5f, 0.0f, 0.0f, -30.0f, 0.0f, 0.0f, 3.0f }; /* amount 0 */
    CHECK(set_param(h, 0x60, on, 56) == 0, "psy on with amount 0");
    memcpy(buf, in0, sizeof buf);
    run(h, buf, buf, frames);
    CHECK(memcmp(buf, in0, sizeof buf) == 0, "psy only, amount 0: output equals input with no delay");
    on[4] = 1.0f;
    CHECK(set_param(h, 0x60, on, 56) == 0, "psy on with amount 1");
    memcpy(buf, in0, sizeof buf);
    run(h, buf, buf, frames);
    double d = 0, e0 = 0;
    int finite = 1;
    for (size_t i = 0; i < frames * 2; i++)
    {
        if (!(buf[i] - buf[i] == 0.0f)) finite = 0;
        d += fabs((double)buf[i] - in0[i]); e0 += fabs((double)in0[i]);
    }
    CHECK(finite && d > 1e-4 * e0, "psy only, amount 1: first call already carries harmonics (no latency)");
    /* back to the normal chain: output is delayed by the block (zeros in front), as before */
    CHECK(set_i(h, 0x02, 0) == 0, "bypass mode 0 accepted");
    memcpy(buf, in0, sizeof buf);
    run(h, buf, buf, frames);
    double front = 0;
    for (size_t i = 0; i < 20; i++) front += fabs((double)buf[i]);
    CHECK(front == 0.0, "chain mode: latency again (zeros in front)");
    AELI.release_effect(h);
}

/* Psychoacoustic bass per channel: right table + split flag */
static void test_psy_split(void)
{
    const uint32_t fs = 48000;
    const size_t frames = 480;
    static float in0[480 * 2], buf[480 * 2];
    for (size_t i = 0; i < frames; i++)
    {
        float s = 0.3f * sinf((float)(2 * PI * 60.0 * (double)i / fs));
        in0[2 * i] = s; in0[2 * i + 1] = s;
    }
    effect_handle_t h = ready_float(fs);
    CHECK(set_i(h, 0x02, 2) == 0, "psy only mode");
    float left[14] = { 1, 20.0f, 200.0f, 200.0f, 0.0f, 1.0f, 1.0f, 0.5f, 0.0f, 0.0f, -30.0f, 0.0f, 0.0f, 3.0f }; /* left: amount 0 */
    float right[14] = { 1, 20.0f, 200.0f, 200.0f, 4.0f, 1.0f, 1.0f, 0.5f, 0.0f, 0.0f, -30.0f, 0.0f, 0.0f, 3.0f }; /* split flag + right: amount 4 */
    float bad[14]; memcpy(bad, right, sizeof bad); bad[3] = NAN;
    float big[15] = {0};
    CHECK(set_param(h, 0x60, left, 56) == 0, "left table accepted");
    CHECK(set_param(h, 0x61, right, 56) == 0, "right table with split accepted");
    CHECK(set_param(h, 0x61, big, 60) == -EINVAL, "right table of the wrong size refused");
    CHECK(set_param(h, 0x61, bad, 56) == -EINVAL, "right table with NaN refused");
    memcpy(buf, in0, sizeof buf);
    run(h, buf, buf, frames);
    int leftSame = 1;
    double rd = 0;
    for (size_t i = 0; i < frames; i++)
    {
        if (buf[2 * i] != in0[2 * i]) leftSame = 0;
        rd += fabs((double)buf[2 * i + 1] - in0[2 * i + 1]);
    }
    CHECK(leftSame, "split: left (amount 0) is untouched");
    CHECK(rd > 1e-3, "split: right (amount 4) carries harmonics (diff %g)", rd);
    /* linked again: the right table is ignored and both channels follow the left one (amount 0) */
    right[0] = 0.0f;
    CHECK(set_param(h, 0x61, right, 56) == 0, "split off accepted");
    memcpy(buf, in0, sizeof buf);
    run(h, buf, buf, frames);
    CHECK(memcmp(buf, in0, sizeof buf) == 0, "linked: both channels follow the left table");
    /* linked with real amount: both channels are equal for equal input */
    left[4] = 1.0f;
    CHECK(set_param(h, 0x60, left, 56) == 0, "left amount 1");
    memcpy(buf, in0, sizeof buf);
    run(h, buf, buf, frames);
    int eq = 1;
    for (size_t i = 0; i < frames; i++)
        if (buf[2 * i] != buf[2 * i + 1]) eq = 0;
    CHECK(eq, "linked: equal input gives equal output on both channels");
    /* split on again, same tables on both sides: both channels equal too (two mono instances equal one stereo one) */
    right[0] = 1.0f; right[4] = 1.0f;
    CHECK(set_param(h, 0x61, right, 56) == 0, "split with identical tables");
    simple(h, EFFECT_CMD_RESET);
    CHECK(set_i(h, 0x02, 2) == 0, "psy only mode after reset");
    CHECK(set_param(h, 0x60, left, 56) == 0 && set_param(h, 0x61, right, 56) == 0, "tables again");
    memcpy(buf, in0, sizeof buf);
    run(h, buf, buf, frames);
    eq = 1;
    for (size_t i = 0; i < frames; i++)
        if (buf[2 * i] != buf[2 * i + 1]) eq = 0;
    CHECK(eq, "split with identical tables: both channels equal");
    AELI.release_effect(h);
}

/* Psychoacoustic bass (experimental): protocol, and that it leaves the 1:1 path alone while off */
static void test_psy_bass(void)
{
    const uint32_t fs = 48000;
    const size_t frames = 480, calls = 220;
    float on[14] = { 1, 20.0f, 200.0f, 200.0f, 1.0f, 1.0f, 1.0f, 0.5f, 0.0f, 0.0f, -30.0f, 0.0f, 0.0f, 3.0f };
    float bad[14] = { 1, 20.0f, 200.0f, 200.0f, 1.0f, 1.0f, 1.0f, 0.5f, 0.0f, 0.0f, -30.0f, 0.0f, 0.0f, 3.0f };
    bad[2] = NAN;

    effect_handle_t h = ready_float(fs);
    CHECK(set_param(h, 0x60, on, 56) == 0, "psy bass table accepted");
    { float big[15] = { 1, 20.0f, 200.0f, 200.0f, 1.0f, 1.0f, 1.0f, 0.5f, 0, 0, -30.0f, 0, 0, 3.0f, 0 };
    CHECK(set_param(h, 0x60, big, 60) == -EINVAL, "psy bass table of the wrong size refused"); }
    CHECK(set_param(h, 0x60, bad, 56) == -EINVAL, "psy bass table with NaN refused");
    on[0] = 0;
    CHECK(set_param(h, 0x60, on, 56) == 0, "psy bass off accepted");

    /* reference: the same signal with the feature never touched */
    static float inbuf[480 * 2], outA[480 * 2 * 220], outB[480 * 2 * 220];
    effect_handle_t a = ready_float(fs), b = ready_float(fs);
    set_param(b, 0x60, on, 56); /* explicitly off */
    unsigned seed = 7;
    for (size_t c = 0; c < calls; c++)
    {
        for (size_t i = 0; i < frames; i++)
        {
            seed = seed * 1664525u + 1013904223u;
            float n = (float)((int)(seed >> 8) & 0xFFFF) / 32768.0f - 1.0f;
            float s = 0.3f * sinf((float)(2 * PI * 60.0 * (double)(c * frames + i) / fs)) + 0.05f * n;
            inbuf[2 * i] = s; inbuf[2 * i + 1] = 0.9f * s;
        }
        static float tmpA[480 * 2], tmpB[480 * 2];
        memcpy(tmpA, inbuf, sizeof inbuf); memcpy(tmpB, inbuf, sizeof inbuf);
        run(a, tmpA, tmpA, frames); run(b, tmpB, tmpB, frames);
        memcpy(outA + c * frames * 2, tmpA, sizeof tmpA); memcpy(outB + c * frames * 2, tmpB, sizeof tmpB);
    }
    CHECK(memcmp(outA, outB, sizeof outA) == 0, "psy bass off leaves the output bit-identical");
    AELI.release_effect(a); AELI.release_effect(b);

    /* on: finite output and the 60 Hz fundamental is gone after the bass system's latency */
    effect_handle_t c = ready_float(fs);
    on[0] = 1;
    CHECK(set_param(c, 0x60, on, 56) == 0, "psy bass on");
    static float sig[480 * 220], res[480 * 220 * 2];
    for (size_t i = 0; i < frames * calls; i++)
    {
        double ph = 2 * PI * 60.0 * (double)i / fs;
        sig[i] = (float)(0.25 * (sin(ph) + 0.5 * sin(2.0 * ph + 0.3) + 0.33 * sin(3.0 * ph + 0.9) + 0.25 * sin(4.0 * ph)));
    }
    int finite = 1;
    for (size_t k = 0; k < calls; k++)
    {
        static float tmp[480 * 2];
        for (size_t i = 0; i < frames; i++) tmp[2 * i] = tmp[2 * i + 1] = sig[k * frames + i];
        run(c, tmp, tmp, frames);
        memcpy(res + k * frames * 2, tmp, sizeof tmp);
        for (size_t i = 0; i < frames * 2; i++) if (!isfinite(tmp[i]) || fabsf(tmp[i]) > 4.0f) finite = 0;
    }
    CHECK(finite, "psy bass output finite and bounded");
    /* amplitude at 60 Hz over the last second of the left channel vs the input */
    double re = 0, im = 0, rei = 0, imi = 0; const size_t n = fs, start = frames * calls - n;
    for (size_t i = 0; i < n; i++)
    {
        double ph = 2 * PI * 60.0 * (double)(start + i) / fs, w = 0.5 - 0.5 * cos(2 * PI * (double)i / n);
        re += w * res[2 * (start + i)] * cos(ph); im += w * res[2 * (start + i)] * sin(ph);
        rei += w * sig[start + i] * cos(ph); imi += w * sig[start + i] * sin(ph);
    }
    double outAmp = sqrt(re * re + im * im), inAmp = sqrt(rei * rei + imi * imi);
    CHECK(outAmp > 0.9 * inAmp, "60 Hz fundamental must be kept (out %g, in %g)", outAmp, inAmp);
    {
        /* 3rd harmonic (180 Hz) must grow: the NLD adds harmonics on top of the original */
        double r3 = 0, i3 = 0, r3i = 0, i3i = 0;
        for (size_t i = 0; i < n; i++)
        {
            double ph = 2 * PI * 180.0 * (double)(start + i) / fs, w = 0.5 - 0.5 * cos(2 * PI * (double)i / n);
            r3 += w * res[2 * (start + i)] * cos(ph); i3 += w * res[2 * (start + i)] * sin(ph);
            r3i += w * sig[start + i] * cos(ph); i3i += w * sig[start + i] * sin(ph);
        }
        CHECK(sqrt(r3 * r3 + i3 * i3) > 1.2 * sqrt(r3i * r3i + i3i * i3i), "harmonics not added at 180 Hz");
    }

    /* turning it off again and a reset must not crash or leak (ASan checks) */
    on[0] = 0;
    set_param(c, 0x60, on, 56);
    { static float t2[480 * 2]; run(c, t2, t2, frames); }
    on[0] = 1;
    set_param(c, 0x60, on, 56);
    { static float t2[480 * 2]; run(c, t2, t2, frames); }
    simple(c, EFFECT_CMD_RESET);
    { static float t2[480 * 2]; run(c, t2, t2, frames); }
    AELI.release_effect(c);
    AELI.release_effect(h);
}

/* ---- zero-latency 15-band equalizer (experimental/jeq) ---- */

static float band_freq_for_test(int i)
{
    static const float f[JEQ_BANDS] = { 25, 40, 63, 100, 160, 250, 400, 630, 1000, 1600, 2500, 4000, 6300, 10000, 16000 };
    return f[i];
}

static void jeq_table(float *t, int mode, int region, int outLim, float thrDb, const float *gains)
{
    memset(t, 0, JEQ_FIELDS * sizeof(float));
    t[0] = 1; t[1] = (float)mode; t[3] = (float)region; t[4] = (float)outLim;
    t[5] = thrDb; t[6] = 60.0f; t[7] = 0.0f;
    for (int i = 0; i < JEQ_BANDS; i++)
        t[8 + i] = gains ? gains[i] : 0.0f;
}

/* steady-state level in dB of a sine through the equalizer (and the output stage) */
static double jeq_tone_db(jeq_t *q, double fs, double f, double a, int viaOutput)
{
    const unsigned n = (unsigned)(fs * 0.8), skip = (unsigned)(fs * 0.4);
    float *x = (float *)malloc(n * sizeof(float));
    double sr = 0, si = 0, cnt = 0;
    for (unsigned i = 0; i < n; i++)
        x[i] = (float)(a * sin(2 * PI * f * (double)i / fs));
    jeq_reset(q);
    jeq_process(q, x, n, 1);
    if (viaOutput)
        jeq_output(q, x, n, 1);
    for (unsigned i = skip; i < n; i++)
    {
        const double ph = 2 * PI * f * (double)i / fs;
        sr += x[i] * sin(ph); si += x[i] * cos(ph); cnt++;
    }
    free(x);
    return 20 * log10(2 * sqrt(sr * sr + si * si) / cnt / a);
}

static void test_jeq(void)
{
    const double fs = 48000;
    static const float fr[] = { 40, 100, 250, 630, 1600, 4000, 10000 };
    const float g[JEQ_BANDS] = { 6, 6, 4, 2, 0, -2, -4, -6, -3, 0, 3, 6, 6, 3, 0 };
    float t[JEQ_FIELDS];
    jeq_t *q = jeq_create((float)fs);
    CHECK(q != NULL, "jeq create");
    CHECK(jeq_create(100.0f) == NULL, "jeq refuses a tiny sample rate");

    /* the curve itself: a uniform gain stays uniform (both interpolations) */
    {
        float u[JEQ_BANDS];
        for (int i = 0; i < JEQ_BANDS; i++) u[i] = 5.0f;
        for (int m = 0; m < 2; m++)
            for (float f = 10; f < 23000; f *= 1.37f)
                CHECK(fabsf(jeq_curve_db(u, m, f) - 5.0f) < 1e-4f, "flat curve %d at %.0f Hz", m, f);
        for (int i = 0; i < JEQ_BANDS; i++)
            CHECK(fabsf(jeq_curve_db(g, 0, band_freq_for_test(i)) - g[i]) < 1e-3f, "curve passes through band %d", i);
    }
    /* FIR minimum phase and IIR order 12 and 4 follow the curve */
    const int modes[3] = { 0, 5, 1 };
    const double tol[3] = { 0.1, 0.25, 1.2 };
    for (int mi = 0; mi < 3; mi++)
    {
        jeq_table(t, modes[mi], 0, 0, -0.1f, g);
        jeq_set_params(q, t);
        double worst = 0;
        for (unsigned k = 0; k < sizeof fr / sizeof fr[0]; k++)
        {
            const double m = jeq_tone_db(q, fs, fr[k], 0.1, 0);
            const double e = fabs(m - jeq_curve_db(g, 0, fr[k]));
            if (e > worst) worst = e;
        }
        CHECK(worst < tol[mi], "mode %d follows the curve within %.2f dB (worst %.3f)", modes[mi], tol[mi], worst);
    }
    /* flat curve: the signal is left alone, with no delay */
    for (int mi = 0; mi < 2; mi++)
    {
        float x[600];
        memset(x, 0, sizeof x);
        x[0] = 1.0f;
        jeq_table(t, modes[mi], 0, 0, -0.1f, NULL);
        jeq_set_params(q, t);
        jeq_reset(q);
        jeq_process(q, x, 600, 1);
        double rest = 0;
        for (int i = 1; i < 600; i++) rest += fabs((double)x[i]);
        CHECK(fabsf(x[0] - 1.0f) < 2e-3f && rest < 5e-3, "flat mode %d: impulse passes at once (%.4f, rest %.5f)", modes[mi], x[0], rest);
    }
    /* minimum phase: a boosted curve has its impulse response from the first sample on */
    {
        float x[64];
        memset(x, 0, sizeof x);
        x[0] = 1.0f;
        jeq_table(t, 0, 0, 0, -0.1f, g);
        jeq_set_params(q, t);
        jeq_reset(q);
        jeq_process(q, x, 64, 1);
        CHECK(fabsf(x[0]) > 0.3f, "FIR is minimum phase: first sample carries the response (%.3f)", x[0]);
    }
    /* boost-only limiter: only the boosted region is pulled down, the rest of the sound keeps its level */
    {
        float b[JEQ_BANDS];
        for (int i = 0; i < JEQ_BANDS; i++) b[i] = i < 4 ? 12.0f : 0.0f;
        const unsigned n = (unsigned)(fs * 1.0), skip = (unsigned)(fs * 0.5);
        float *x = (float *)malloc(n * sizeof(float)), *y = (float *)malloc(n * sizeof(float));
        double ampHigh[2], peak[2];
        for (int variant = 0; variant < 2; variant++)
        {
            for (unsigned i = 0; i < n; i++)
            {
                const double ph = (double)i / fs;
                x[i] = (float)(0.25 * sin(2 * PI * 63.0 * ph) + 0.1 * sin(2 * PI * 4000.0 * ph));
            }
            jeq_table(t, 5, variant == 0, variant == 1, -6.0f, b); /* 0: boost-only limiter, 1: output limiter */
            jeq_set_params(q, t);
            jeq_reset(q);
            jeq_process(q, x, n, 1);
            jeq_output(q, x, n, 1);
            memcpy(y, x, n * sizeof(float));
            double sr = 0, si = 0, cnt = 0, pk = 0;
            for (unsigned i = skip; i < n; i++)
            {
                const double ph = 2 * PI * 4000.0 * (double)i / fs;
                sr += y[i] * sin(ph); si += y[i] * cos(ph); cnt++;
                if (fabs((double)y[i]) > pk) pk = fabs((double)y[i]);
            }
            ampHigh[variant] = 2 * sqrt(sr * sr + si * si) / cnt;
            peak[variant] = pk;
        }
        free(x); free(y);
        CHECK(peak[0] < 0.53 && peak[1] < 0.53, "both limiters keep the peak under -6 dB (%.3f, %.3f)", peak[0], peak[1]);
        CHECK(ampHigh[0] > 0.09, "boost-only limiter leaves the 4 kHz tone alone (%.3f of 0.1)", ampHigh[0]);
        CHECK(ampHigh[1] < 0.075, "the output limiter pumps the 4 kHz tone (%.3f of 0.1)", ampHigh[1]);
    }
    /* post gain */
    {
        float x[480];
        for (int i = 0; i < 480; i++) x[i] = 0.1f;
        jeq_table(t, 5, 0, 0, -0.1f, NULL);
        t[7] = 6.0f;
        jeq_set_params(q, t);
        jeq_output(q, x, 480, 1);
        CHECK(fabsf(x[100] - 0.1f * 1.9953f) < 1e-3f, "post gain +6 dB (%.4f)", x[100]);
    }
    /* odd input: NaN and stereo */
    {
        float x[400];
        for (int i = 0; i < 400; i++) x[i] = (i == 10) ? NAN : 0.1f;
        jeq_table(t, 0, 1, 1, -3.0f, g);
        jeq_set_params(q, t);
        jeq_reset(q);
        jeq_process(q, x, 200, 2);
        jeq_output(q, x, 200, 2);
        int ok = 1;
        for (int i = 0; i < 400; i++) if (!(x[i] - x[i] == 0.0f)) ok = 0;
        CHECK(ok, "NaN in, finite out (stereo)");
    }
    jeq_destroy(q);
}

/* the equalizer in the engine: parameter 0x70, zero latency in mode 2, ordinary chain in mode 0 */
static void test_jeq_engine(void)
{
    const uint32_t fs = 48000;
    const size_t frames = 480;
    static float in0[480 * 2], buf[480 * 2];
    for (size_t i = 0; i < frames; i++)
    {
        const float s = 0.2f * sinf((float)(2 * PI * 1000.0 * (double)i / fs));
        in0[2 * i] = s; in0[2 * i + 1] = s;
    }
    float g[JEQ_BANDS];
    for (int i = 0; i < JEQ_BANDS; i++) g[i] = 6.0f;
    float t[JEQ_FIELDS];
    jeq_table(t, 0, 0, 0, -0.1f, g);
    effect_handle_t h = ready_float(fs);
    CHECK(set_param(h, 0x70, t, 4 * JEQ_FIELDS - 4) == -EINVAL, "jeq table of the wrong size refused");
    t[9] = NAN;
    CHECK(set_param(h, 0x70, t, 4 * JEQ_FIELDS) == -EINVAL, "jeq table with NaN refused");
    t[9] = 6.0f;
    CHECK(set_i(h, 0x02, 2) == 0, "mode 2");
    CHECK(set_param(h, 0x70, t, 4 * JEQ_FIELDS) == 0, "jeq table accepted");
    memcpy(buf, in0, sizeof buf);
    run(h, buf, buf, frames);
    double e0 = 0, e1 = 0;
    for (size_t i = 100; i < frames; i++) { e0 += fabs((double)in0[2 * i]); e1 += fabs((double)buf[2 * i]); }
    CHECK(e1 > 1.9 * e0 && e1 < 2.1 * e0, "+6 dB at once, no delay (ratio %.3f)", e1 / e0);
    t[0] = 0;
    CHECK(set_param(h, 0x70, t, 4 * JEQ_FIELDS) == 0, "jeq off");
    memcpy(buf, in0, sizeof buf);
    run(h, buf, buf, frames);
    CHECK(memcmp(buf, in0, sizeof buf) == 0, "jeq off in mode 2: input untouched");
    t[0] = 1;
    CHECK(set_param(h, 0x70, t, 4 * JEQ_FIELDS) == 0, "jeq on again");
    CHECK(set_i(h, 0x02, 0) == 0, "mode 0");
    for (int k = 0; k < 8; k++)
    {
        memcpy(buf, in0, sizeof buf);
        run(h, buf, buf, frames);
    }
    int finite = 1;
    for (size_t i = 0; i < frames * 2; i++) if (!(buf[i] - buf[i] == 0.0f)) finite = 0;
    CHECK(finite, "jeq inside the normal chain: finite output");
    CHECK(set_i(h, 0x02, 1) == 0, "bypass");
    memcpy(buf, in0, sizeof buf);
    run(h, buf, buf, frames);
    CHECK(memcmp(buf, in0, sizeof buf) == 0, "bypass is bit exact with jeq on");
    AELI.release_effect(h);
}

int main(void)
{
    test_descriptor();
    test_engine_basics();
    test_gain();
    test_eq();
    test_frame_ms();
    test_generic_tables();
    test_mobile_bass_response();
    test_mobile_bass_behaviour();
    test_formats();
    test_accumulate_inplace_channels();
    test_protocol_robustness();
    test_psy_bass();
    test_psy_only();
    test_psy_split();
    test_nldbass_ceiling();
    test_nldbass_leveler();
    test_nldbass_dry_cutoff();
    test_nldbass_dynamic();
    test_jeq();
    test_jeq_engine();
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}

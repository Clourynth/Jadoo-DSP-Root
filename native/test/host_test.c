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
    uint8_t buf[64];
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

static void test_gain_ramps(void)
{
    effect_handle_t h = ready_float(48000);
    enum { FR = 480 };
    float in[FR * 2], out[FR * 2];
    for (int i = 0; i < FR * 2; i++) in[i] = 0.5f;

    CHECK(run(h, in, out, FR) == 0, "process while enabled returns 0");
    CHECK(out[0] == 0.5f && out[FR * 2 - 1] == 0.5f, "untouched at defaults, bit exact");

    /* pre gain -6 dB: monotonic 10 ms ramp to the target, channels identical */
    CHECK(set_pre(h, -6.0f) == 0, "set pre");
    float target = 0.5f * powf(10.0f, -6.0f / 20.0f);
    float prev = 0.5f, maxstep = 0.0f;
    int monotonic = 1;
    run(h, in, out, FR);
    for (int f = 0; f < FR; f++)
    {
        float v = out[f * 2];
        if (v > prev + 1e-7f) monotonic = 0;
        if (prev - v > maxstep) maxstep = prev - v;
        prev = v;
        CHECK(out[f * 2] == out[f * 2 + 1], "channels equal at frame %d", f);
    }
    CHECK(monotonic, "ramp is monotonic");
    CHECK(maxstep < (0.5f - target) / 480.0f * 1.01f, "ramp too steep: %g", maxstep);
    CHECK(near(out[(FR - 1) * 2], target, 1e-4f), "ramp end %f vs %f", out[(FR - 1) * 2], target);
    run(h, in, out, FR);
    CHECK(near(out[0], target, 1e-5f), "settled pre gain %f", out[0]);

    /* post gain stacks on pre gain: -6 + 6 dB = unity again */
    set_post(h, 6.0f);
    for (int i = 0; i < 3; i++) run(h, in, out, FR);
    CHECK(near(out[0], 0.5f, 2e-3f), "pre -6 post +6 -> %f", out[0]);
    set_pre(h, 0.0f); set_post(h, 0.0f);
    for (int i = 0; i < 3; i++) run(h, in, out, FR);
    CHECK(out[0] == 0.5f && out[FR * 2 - 1] == 0.5f, "back to bit-exact passthrough");

    /* retarget during a ramp starts from the current value, no jump */
    set_pre(h, 12.0f);
    run(h, in, out, 100);
    float mid = out[99 * 2];
    set_pre(h, -12.0f);
    run(h, in, out, 10);
    CHECK(fabsf(out[0] - mid) < 0.01f, "retarget continuity: %f -> %f", mid, out[0]);

    /* clamping, NaN */
    float g = 0;
    set_pre(h, 99.0f);
    CHECK(get_param(h, 0x10, &g) == 0 && near(g, 12.0f, 1e-6f), "pre clamps high %f", g);
    set_post(h, -99.0f);
    CHECK(get_param(h, 0x11, &g) == 0 && near(g, -12.0f, 1e-6f), "post clamps low %f", g);
    CHECK(set_pre(h, NAN) == -EINVAL, "NaN pre rejected");
    CHECK(get_param(h, 0x10, &g) == 0 && near(g, 12.0f, 1e-6f), "pre unchanged after NaN");

    /* bypass forces unity without touching stored values */
    CHECK(set_i(h, 2, 1) == 0, "bypass on");
    for (int i = 0; i < 5; i++) run(h, in, out, FR);
    CHECK(out[0] == 0.5f && out[FR * 2 - 1] == 0.5f, "bypass bit exact");
    CHECK(get_param(h, 0x10, &g) == 0 && near(g, 12.0f, 1e-6f), "pre kept during bypass");
    CHECK(set_i(h, 2, 0) == 0, "bypass off");
    set_pre(h, 0.0f); set_post(h, 0.0f);

    CHECK(simple(h, EFFECT_CMD_DISABLE) == 0, "DISABLE");
    CHECK(run(h, in, out, FR) == -ENODATA, "disabled -> -ENODATA");
    AELI.release_effect(h);
}

static void test_safety_ceiling(void)
{
    effect_handle_t h = ready_float(48000);
    float in[480 * 2], out[480 * 2];
    set_pre(h, 12.0f);
    for (int i = 0; i < 480 * 2; i++) in[i] = (i / 2) % 2 ? 0.9f : -2.0f;
    float peak = 0;
    for (int k = 0; k < 10; k++)
    {
        run(h, in, out, 480);
        for (int i = 0; i < 960; i++) { CHECK(out[i] == out[i], "no NaN"); if (fabsf(out[i]) > peak) peak = fabsf(out[i]); }
    }
    CHECK(peak <= 1.0f, "ceiling holds, peak %f", peak);
    int32_t hits = 0;
    CHECK(get_param(h, 0x105, &hits) == 0 && hits > 0, "clip hits counted: %d", hits);

    /* below the ceiling the curve is identity: +6 dB on 0.4 -> 0.798 */
    set_pre(h, 6.0206f);
    for (int i = 0; i < 480 * 2; i++) in[i] = 0.4f;
    for (int k = 0; k < 3; k++) run(h, in, out, 480);
    CHECK(near(out[900], 0.7999f, 2e-3f), "below ceiling untouched: %f", out[900]);

    /* smooth near the joint: output never decreases as input rises */
    set_pre(h, 0.1f); /* not exactly unity, so the chain (and its ceiling) is active */
    for (int k = 0; k < 3; k++) run(h, in, out, 480);
    float last = -1;
    int mono = 1;
    for (float x = 0.90f; x <= 4.0f; x += 0.01f)
    {
        float a[2] = { x, x }, o[2];
        run(h, a, o, 1);
        if (o[0] < last) mono = 0;
        last = o[0];
    }
    CHECK(mono && last <= 1.0f, "ceiling monotonic, ends %f", last);
    AELI.release_effect(h);
}

static void test_mobile_bass_response(void)
{
    const uint32_t rates[] = { 44100, 48000, 96000 };
    for (int r = 0; r < 3; r++)
    {
        uint32_t rate = rates[r];
        effect_handle_t h = ready_float(rate);
        set_i(h, 0x20, 1);
        set_f(h, 0x21, 1.0f);

        /* quiet signal: far below the -16 dB threshold, so the compressor is idle
         * and the response is the static lift of 6 + 2.5 dB inside 90-300 Hz */
        double g164 = sine_gain_db(h, 164.0, 0.01, 2.0, rate);
        CHECK(g164 > 7.2 && g164 < 8.0, "[%u] 164 Hz at amount 1: %+.2f dB (want ~+7.6: 8.5 dB nominal minus crossover overlap)", rate, g164);
        double g1k = sine_gain_db(h, 1000.0, 0.01, 1.0, rate);
        CHECK(fabs(g1k) < 0.3, "[%u] 1 kHz unaffected: %+.3f dB", rate, g1k);
        double g4k = sine_gain_db(h, 4000.0, 0.01, 1.0, rate);
        CHECK(fabs(g4k) < 0.05, "[%u] 4 kHz unaffected: %+.3f dB", rate, g4k);
        double g40 = sine_gain_db(h, 40.0, 0.01, 2.0, rate);
        CHECK(fabs(g40) < 1.0, "[%u] 40 Hz not boosted: %+.3f dB", rate, g40);

        /* amount scales the lift */
        set_f(h, 0x21, 0.5f);
        double g164h = sine_gain_db(h, 164.0, 0.01, 2.0, rate);
        CHECK(g164h > 3.4 && g164h < 4.0, "[%u] 164 Hz at amount 0.5: %+.2f dB (want ~+3.7)", rate, g164h);
        set_f(h, 0x21, 0.0f);
        double g0 = sine_gain_db(h, 164.0, 0.01, 2.0, rate);
        CHECK(fabs(g0) < 0.02, "[%u] amount 0 is transparent: %+.4f dB", rate, g0);

        /* louder in-band signal gets compressed a little: -14 dBFS, amount 1 */
        set_f(h, 0x21, 1.0f);
        double gl = sine_gain_db(h, 164.0, 0.2, 3.0, rate);
        CHECK(gl > 7.0 && gl < 8.0, "[%u] -14 dBFS in band: %+.2f dB (want ~+7.6)", rate, gl);
        double gloud = sine_gain_db(h, 164.0, 0.35, 3.0, rate);
        CHECK(gloud < gl - 0.2 && gloud > 5.0, "[%u] louder band is compressed more: %+.2f vs %+.2f", rate, gloud, gl);

        /* switching it off returns to bit-exact passthrough */
        set_i(h, 0x20, 0);
        float in[480 * 2], out[480 * 2];
        for (int i = 0; i < 960; i++) in[i] = 0.01f * (float)((i * 7) % 13 - 6);
        for (int k = 0; k < 12; k++) run(h, in, out, 480);
        CHECK(memcmp(in, out, sizeof in) == 0, "[%u] off -> bit exact", rate);
        AELI.release_effect(h);
    }
}

static void test_mobile_bass_behaviour(void)
{
    /* enabling mid-stream must not click */
    effect_handle_t h = ready_float(48000);
    float in[480 * 2], out[480 * 2];
    double idx = 0, A = 0.1, w = 2.0 * PI * 164.0 / 48000.0;
    float prev = 0, maxd = 0;
    for (int blk = 0; blk < 40; blk++)
    {
        if (blk == 10) { set_i(h, 0x20, 1); set_f(h, 0x21, 1.0f); }
        for (int i = 0; i < 480; i++) { in[i * 2] = in[i * 2 + 1] = (float)(A * sin(w * idx)); idx += 1; }
        run(h, in, out, 480);
        for (int i = 0; i < 480; i++) { float d = fabsf(out[i * 2] - prev); if (blk >= 1 && d > maxd) maxd = d; prev = out[i * 2]; }
    }
    double maxstep = A * 2.8 * w * 1.1; /* fully boosted sine's steepest slope, 10% margin */
    CHECK(maxd < maxstep, "no click on enable: max step %g (limit %g)", maxd, maxstep);

    /* disabling must not click either */
    maxd = 0;
    set_i(h, 0x20, 0);
    for (int blk = 0; blk < 20; blk++)
    {
        for (int i = 0; i < 480; i++) { in[i * 2] = in[i * 2 + 1] = (float)(A * sin(w * idx)); idx += 1; }
        run(h, in, out, 480);
        for (int i = 0; i < 480; i++) { float d = fabsf(out[i * 2] - prev); if (d > maxd) maxd = d; prev = out[i * 2]; }
    }
    CHECK(maxd < maxstep, "no click on disable: max step %g", maxd);

    /* channels are independent: left only in, right stays silent */
    set_i(h, 0x20, 1);
    int silent = 1;
    for (int blk = 0; blk < 30; blk++)
    {
        for (int i = 0; i < 480; i++) { in[i * 2] = (float)(0.1 * sin(w * idx)); in[i * 2 + 1] = 0; idx += 1; }
        run(h, in, out, 480);
        for (int i = 0; i < 480; i++) if (out[i * 2 + 1] != 0.0f) silent = 0;
    }
    CHECK(silent, "right channel stays silent when only left plays");
    AELI.release_effect(h);

    /* stability: loud noise at several rates and amounts stays finite and below 1 */
    const uint32_t rates[] = { 8000, 16000, 44100, 48000, 192000 };
    uint32_t seed = 12345;
    for (int r = 0; r < 5; r++)
    {
        h = ready_float(rates[r]);
        set_i(h, 0x20, 1);
        set_f(h, 0x21, 1.0f);
        set_pre(h, 12.0f);
        set_post(h, 12.0f);
        int ok = 1;
        float peak = 0;
        for (int blk = 0; blk < 400; blk++)
        {
            for (int i = 0; i < 960; i++)
            {
                seed = seed * 1664525u + 1013904223u;
                in[i] = ((float)(seed >> 8) / 8388608.0f - 1.0f) * 0.8f;
            }
            run(h, in, out, 480);
            for (int i = 0; i < 960; i++)
            {
                if (!(out[i] == out[i]) || fabsf(out[i]) > 1.0f) ok = 0;
                if (fabsf(out[i]) > peak) peak = fabsf(out[i]);
            }
        }
        CHECK(ok, "[%u] noise stress finite and bounded (peak %f)", rates[r], peak);
        AELI.release_effect(h);
    }

    /* long silence after loud input: filter tails decay, nothing denormal or stuck */
    h = ready_float(48000);
    set_i(h, 0x20, 1); set_f(h, 0x21, 1.0f);
    for (int i = 0; i < 960; i++) in[i] = 0.5f;
    run(h, in, out, 480);
    memset(in, 0, sizeof in);
    float tail = 1;
    for (int blk = 0; blk < 2000; blk++) { run(h, in, out, 480); tail = fabsf(out[958]); }
    CHECK(tail < 1e-6f, "tail decays to silence: %g", tail);
    AELI.release_effect(h);
}

static void test_formats(void)
{
    effect_handle_t h = make_effect();
    simple(h, EFFECT_CMD_ENABLE);

    /* int16: defaults lossless, boost saturates cleanly, ceiling keeps it in range */
    CHECK(configure(h, 44100, STEREO, AUDIO_FORMAT_PCM_16_BIT, EFFECT_BUFFER_ACCESS_WRITE) == 0, "config s16");
    int16_t a[8] = { 0, 1, -1, 12345, -12345, 32767, -32768, 100 }, b[8];
    run(h, a, b, 4);
    CHECK(memcmp(a, b, sizeof a) == 0, "s16 unity lossless");
    set_pre(h, 6.0206f);
    for (int i = 0; i < 400; i++) run(h, a, b, 4);
    CHECK(b[3] > 24000 && b[3] < 24800, "s16 +6 dB of 12345 -> %d", b[3]);
    CHECK(b[5] > 32000 && b[5] <= 32767 && b[6] < -32000 && b[6] >= -32768, "s16 near full scale stays in range: %d %d", b[5], b[6]);
    CHECK(b[0] == 0 && b[1] == 2 && b[2] == -2, "s16 small values: %d %d %d", b[0], b[1], b[2]);

    /* int32 and 8.24 */
    set_pre(h, 0.0f);
    CHECK(configure(h, 48000, STEREO, AUDIO_FORMAT_PCM_32_BIT, EFFECT_BUFFER_ACCESS_WRITE) == 0, "config s32");
    int32_t c[4] = { INT32_MAX, INT32_MIN, 123456789, -987654321 }, d[4];
    for (int i = 0; i < 400; i++) run(h, c, d, 2);
    CHECK(memcmp(c, d, sizeof c) == 0, "s32 unity lossless");
    set_pre(h, 6.0206f);
    for (int i = 0; i < 400; i++) run(h, c, d, 2);
    CHECK(d[0] > 2140000000 && d[1] < -2140000000, "s32 full scale stays in range %d %d", d[0], d[1]);
    CHECK(llabs((long long)d[2] - 246913578LL) < 4000, "s32 +6 dB, got %d", d[2]);
    CHECK(configure(h, 48000, STEREO, AUDIO_FORMAT_PCM_8_24_BIT, EFFECT_BUFFER_ACCESS_WRITE) == 0, "config 8.24");
    set_pre(h, 0.0f);
    int32_t e824[2] = { 1 << 21, -(1 << 21) }, o824[2];
    for (int i = 0; i < 1000; i++) run(h, e824, o824, 1);
    CHECK(o824[0] == (1 << 21), "8.24 unity lossless %d", o824[0]);
    set_pre(h, 6.0206f);
    for (int i = 0; i < 1000; i++) run(h, e824, o824, 1);
    CHECK(llabs((long long)o824[0] - (1LL << 22)) < (1 << 12), "8.24 +6 dB, got %d", o824[0]);

    /* packed 24 */
    set_pre(h, 0.0f);
    CHECK(configure(h, 48000, STEREO, AUDIO_FORMAT_PCM_24_BIT_PACKED, EFFECT_BUFFER_ACCESS_WRITE) == 0, "config p24");
    uint8_t p[12] = { 0x01, 0x02, 0x03, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x80, 0xFF, 0xFF, 0x7F }, q[12];
    for (int i = 0; i < 600; i++) run(h, p, q, 2);
    CHECK(memcmp(p, q, sizeof p) == 0, "p24 unity lossless");
    set_pre(h, 6.0206f);
    for (int i = 0; i < 600; i++) run(h, p, q, 2);
    int32_t lo = (int32_t)((uint32_t)q[6] | ((uint32_t)q[7] << 8) | ((uint32_t)q[8] << 16)); if (lo & 0x800000) lo -= 0x1000000;
    int32_t hi = (int32_t)((uint32_t)q[9] | ((uint32_t)q[10] << 8) | ((uint32_t)q[11] << 16)); if (hi & 0x800000) hi -= 0x1000000;
    CHECK(lo < -8300000 && lo >= -8388608 && hi > 8300000 && hi <= 8388607, "p24 near full scale stays in range %d %d", lo, hi);

    /* unsupported or mismatched configurations are refused, not mangled */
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
    float in[4] = { 0.5f, 0.5f, -0.25f, 0.25f }, out[4] = { 0.25f, 0.25f, 0.25f, 0.25f };
    run(h, in, out, 2);
    CHECK(near(out[0], 0.75f, 1e-6f) && near(out[2], 0.0f, 1e-6f), "accumulate adds: %f %f", out[0], out[2]);
    int16_t si[4] = { 1000, -1000, 500, 0 }, so[4] = { 100, 100, 100, 100 };
    CHECK(configure(h, 48000, STEREO, AUDIO_FORMAT_PCM_16_BIT, EFFECT_BUFFER_ACCESS_ACCUMULATE) == 0, "config s16 accumulate");
    run(h, si, so, 2);
    CHECK(so[0] == 1100 && so[1] == -900 && so[2] == 600 && so[3] == 100, "s16 accumulate: %d %d %d %d", so[0], so[1], so[2], so[3]);

    CHECK(configure(h, 48000, STEREO, AUDIO_FORMAT_PCM_FLOAT, EFFECT_BUFFER_ACCESS_WRITE) == 0, "config write");
    float buf[4] = { 0.1f, 0.2f, 0.3f, 0.4f };
    run(h, buf, buf, 2);
    CHECK(buf[0] == 0.1f && buf[3] == 0.4f, "in-place unity");
    set_pre(h, -12.0f);
    float big[2 * 4800], bigo[2 * 4800];
    for (int i = 0; i < 2 * 4800; i++) big[i] = 0.5f;
    run(h, big, big, 4800);
    CHECK(near(big[2 * 4800 - 1], 0.5f * 0.25119f, 1e-4f), "in-place gain, got %f", big[2 * 4800 - 1]);

    /* large buffers go through the chunked path unchanged in length */
    set_pre(h, 0.0f);
    static float huge[2 * 20000], huge_o[2 * 20000];
    for (int i = 0; i < 2 * 20000; i++) huge[i] = 0.001f * (float)((i * 31) % 17 - 8);
    run(h, huge, huge_o, 20000);
    run(h, huge, huge_o, 20000);
    CHECK(memcmp(huge, huge_o, sizeof huge) == 0, "large buffer passthrough");
    set_pre(h, -6.0206f);
    for (int k = 0; k < 4; k++) run(h, huge, huge_o, 20000);
    CHECK(near(huge_o[2 * 20000 - 3], huge[2 * 20000 - 3] * 0.5f, 1e-4f), "large buffer gain across chunk boundaries");

    /* mono, 5.1 and a 12 channel layout (only the first 8 get Mobile Bass) */
    CHECK(configure(h, 48000, 0x4u, AUDIO_FORMAT_PCM_FLOAT, EFFECT_BUFFER_ACCESS_WRITE) == 0, "config mono");
    set_pre(h, -12.0f);
    float m[100]; for (int i = 0; i < 100; i++) m[i] = 0.5f;
    for (int k = 0; k < 10; k++) run(h, m, bigo, 100);
    CHECK(near(bigo[99], 0.5f * 0.25119f, 1e-3f), "mono processed");
    CHECK(configure(h, 48000, FIVE_ONE, AUDIO_FORMAT_PCM_FLOAT, EFFECT_BUFFER_ACCESS_WRITE) == 0, "config 5.1");
    int32_t chans = 0;
    CHECK(get_param(h, 0x102, &chans) == 0 && chans == 6, "5.1 channel count %d", chans);
    static float s[12 * 3000], so12[12 * 3000];
    for (int i = 0; i < 6 * 3000; i++) s[i] = 0.5f;
    run(h, s, so12, 3000);
    int ok = 1; for (int c = 0; c < 6; c++) ok &= near(so12[6 * 2999 + c], 0.5f * 0.25119f, 1e-3f);
    CHECK(ok, "5.1 all channels gained");
    set_i(h, 0x20, 1);
    CHECK(configure(h, 48000, 0xFFFu, AUDIO_FORMAT_PCM_FLOAT, EFFECT_BUFFER_ACCESS_WRITE) == 0, "config 12 channels");
    for (int i = 0; i < 12 * 3000; i++) s[i] = 0.2f * (float)sin(0.05 * (i / 12));
    for (int k = 0; k < 5; k++) run(h, s, so12, 3000);
    ok = 1; for (int i = 0; i < 12 * 3000; i++) ok &= (so12[i] == so12[i]) && fabsf(so12[i]) <= 1.0f;
    CHECK(ok, "12 channels finite and bounded");
    AELI.release_effect(h);
}

static void test_protocol_robustness(void)
{
    effect_handle_t h = make_effect();
    int32_t v = 0;
    float f = 0;

    CHECK(get_param(h, 0x100, &v) == 0 && v == 2, "version %d", v);
    CHECK(get_param(h, 0x777, &v) == -EINVAL, "unknown get id");
    CHECK(set_f(h, 0x777, 0) == -EINVAL, "unknown set id");
    CHECK(set_f(h, 0x01, 1.0f) == -EINVAL, "retired stage 1 gain id refused");
    CHECK(get_param(h, 0x10, &f) == 0 && f == 0.0f, "default pre gain");
    CHECK(get_param(h, 0x20, &v) == 0 && v == 0, "mobile bass off by default");
    CHECK(get_param(h, 0x21, &f) == 0 && near(f, 0.5f, 1e-6f), "default amount %f", f);
    CHECK(set_f(h, 0x21, 7.0f) == 0 && get_param(h, 0x21, &f) == 0 && f == 1.0f, "amount clamps to 1");
    CHECK(set_f(h, 0x21, -1.0f) == 0 && get_param(h, 0x21, &f) == 0 && f == 0.0f, "amount clamps to 0");
    CHECK(set_f(h, 0x21, NAN) == -EINVAL, "NaN amount refused");
    CHECK(set_i(h, 0x20, 5) == 0 && get_param(h, 0x20, &v) == 0 && v == 1, "any nonzero enables");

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

int main(void)
{
    test_descriptor();
    test_gain_ramps();
    test_safety_ceiling();
    test_mobile_bass_response();
    test_mobile_bass_behaviour();
    test_formats();
    test_accumulate_inplace_channels();
    test_protocol_robustness();
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}

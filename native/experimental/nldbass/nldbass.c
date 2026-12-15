/* SPDX-License-Identifier: MIT
 * Port of bankstown (src/lib.rs), Copyright (C) 2023 James Calligeros, MIT.
 * Differences from the original (deviations): C instead of Rust; one set of filters per
 * channel (as the original has for L and R) for up to NLDBASS_MAX_CH channels; filter
 * coefficients are updated in place and the filter state is kept (the original rebuilds
 * the filters and resets their state); tanh is built from expf; input is clamped to +-10 and
 * non-finite samples become 0 as in the original; the amount follows its target with about 50 ms smoothing; an optional soft limiter on the final sum and a slow boost-only bass leveler and an optional high-pass on the dry signal were added. Biquads are the RBJ cookbook
 * Butterworth (Q = 1/sqrt 2) in direct form 2 transposed, like the "biquad" crate.
 */
#include "nldbass.h"
#include <math.h>
#include <stdlib.h>

#define PI_F 3.14159265358979323846f
#define Q_BW 0.70710678118654752f

typedef struct
{
    float b0, b1, b2, a1, a2;
} coef_t;

typedef struct
{
    float z1, z2;
} state_t;

#define LV_STEP 32u

typedef struct
{
    state_t hp_floor, lp_ceil, final_hp, clamp_lp, dry_hp;
} chan_t;

struct nldbass
{
    float fs;
    int ch;
    nldbass_params_t p;
    coef_t c_hp_floor, c_lp_ceil, c_final_hp, c_clamp_lp, c_dry_hp;
    float sat_k; /* PI / (0.5 + e) */
    float amt_cur, amt_coef; /* amount is smoothed (about 50 ms) so a step does not click; deviation from bankstown */
    int amt_init;
    /* Bass leveler (deviation from bankstown): a slow, shared envelope of the source band drives a
     * boost-only gain applied to the band before the saturation. Control rate: every LV_STEP frames. */
    float lv_pow;            /* smoothed power of the source band (mean over the channels) */
    double lv_gain, lv_step; /* gain now and its per-sample step to the next control point (double: the steps are below float resolution) */
    float lv_pa, lv_pr;      /* power envelope coefficients: rising / falling */
    float lv_ca, lv_cr;      /* gain coefficients per control step: gain falling / gain rising */
    unsigned lv_cnt;
    /* Dynamic headroom (deviation from bankstown): peak envelopes of the dry signal and of the source band
     * (instant attack, about 1 s release) give the largest amount that still fits under the ceiling. */
    float dy_pk_dry, dy_pk_band, dy_decay, dy_amt, dy_coef_dn;
    unsigned dy_cnt;
    chan_t c[NLDBASS_MAX_CH];
};

static float clampf(float x, float lo, float hi)
{
    return x < lo ? lo : (x > hi ? hi : x);
}

static coef_t design(int highpass, float fc, float fs)
{
    fc = clampf(fc, 1.0f, 0.45f * fs);
    const float w = 2.0f * PI_F * fc / fs;
    const float cs = cosf(w), alpha = sinf(w) / (2.0f * Q_BW);
    const float a0 = 1.0f + alpha;
    coef_t c;
    if (highpass)
    {
        c.b0 = (1.0f + cs) * 0.5f / a0;
        c.b1 = -(1.0f + cs) / a0;
        c.b2 = c.b0;
    }
    else
    {
        c.b0 = (1.0f - cs) * 0.5f / a0;
        c.b1 = (1.0f - cs) / a0;
        c.b2 = c.b0;
    }
    c.a1 = -2.0f * cs / a0;
    c.a2 = (1.0f - alpha) / a0;
    return c;
}

static float biquad(const coef_t *c, state_t *s, float x)
{
    const float y = c->b0 * x + s->z1;
    s->z1 = c->b1 * x - c->a1 * y + s->z2;
    s->z2 = c->b2 * x - c->a2 * y;
    return y;
}

static float tanh_f(float x)
{
    x = clampf(x, -15.0f, 15.0f);
    return 1.0f - 2.0f / (expf(2.0f * x) + 1.0f);
}

nldbass_params_t nldbass_default_params(void)
{
    nldbass_params_t p = { 20.0f, 200.0f, 200.0f, 1.0f, 1.0f, 1.0f, 0.5f, 0.0f, 0.0f, -30.0f, 0.0f, 0.0f, 3.0f };
    return p;
}

static void redesign(nldbass_t *b)
{
    b->c_hp_floor = design(1, b->p.floor_hz, b->fs);
    b->c_lp_ceil = design(0, b->p.ceil_hz, b->fs);
    b->c_final_hp = design(1, b->p.final_hp, b->fs);
    b->c_clamp_lp = design(0, b->p.ceil_hz * 3.0f, b->fs);
    /* the dry high-pass keeps running (at 10 Hz) while it is off, so its state is warm when it is switched on */
    b->c_dry_hp = design(1, b->p.dry_hp_hz > 0.0f ? b->p.dry_hp_hz : 10.0f, b->fs);
}

void nldbass_set_params(nldbass_t *b, const nldbass_params_t *p)
{
    if (!b || !p)
        return;
    b->p.floor_hz = clampf(p->floor_hz, 10.0f, 250.0f);
    b->p.ceil_hz = clampf(p->ceil_hz, 10.0f, 250.0f);
    b->p.final_hp = clampf(p->final_hp, 10.0f, 250.0f);
    b->p.amount = clampf(p->amount, 0.0f, 15.0f);
    if (!b->amt_init)
    {
        b->amt_cur = b->p.amount;
        b->amt_init = 1;
    }
    b->p.sat_second = clampf(p->sat_second, 0.0f, 15.0f);
    b->p.sat_third = clampf(p->sat_third, 0.0f, 15.0f);
    b->p.blend = clampf(p->blend, 0.0f, 1.0f);
    b->p.ceiling = clampf(p->ceiling, 0.0f, 10.0f);
    b->p.dry_hp_hz = p->dry_hp_hz <= 0.0f ? 0.0f : clampf(p->dry_hp_hz, 10.0f, 250.0f);
    b->p.lv_target_db = clampf(p->lv_target_db, -90.0f, 0.0f);
    b->p.lv_max_db = clampf(p->lv_max_db, 0.0f, 24.0f);
    b->p.dyn_on = p->dyn_on != 0.0f ? 1.0f : 0.0f;
    b->p.dyn_margin_db = clampf(p->dyn_margin_db, 0.0f, 12.0f);
    redesign(b);
}

nldbass_t *nldbass_create(float sample_rate, int channels)
{
    if (!(sample_rate >= 8000.0f) || channels < 1 || channels > NLDBASS_MAX_CH)
        return NULL;
    nldbass_t *b = (nldbass_t *)calloc(1, sizeof *b);
    if (!b)
        return NULL;
    b->fs = sample_rate;
    b->ch = channels;
    b->sat_k = PI_F / (0.5f + 2.71828182845904523536f);
    b->amt_coef = 1.0f - expf(-1.0f / (0.05f * sample_rate));
    b->lv_gain = 1.0f;
    b->dy_decay = expf(-1.0f / (1.00f * sample_rate)); /* peaks fall in about 1 s */
    b->dy_coef_dn = 1.0f - expf(-1.0f / (0.005f * sample_rate)); /* a reduced amount is reached in about 5 ms */
    b->dy_amt = 15.0f;
    b->lv_pa = 1.0f - expf(-1.0f / (0.10f * sample_rate)); /* level follows a rise in 0.1 s ... */
    b->lv_pr = 1.0f - expf(-1.0f / (2.00f * sample_rate)); /* ... and a fall in 2 s */
    b->lv_ca = 1.0f - expf(-(float)LV_STEP / (0.15f * sample_rate)); /* gain comes down in 0.15 s ... */
    b->lv_cr = 1.0f - expf(-(float)LV_STEP / (1.50f * sample_rate)); /* ... and goes up in 1.5 s */
    const nldbass_params_t d = nldbass_default_params();
    nldbass_set_params(b, &d);
    b->amt_init = 0; /* the first real set_params call snaps the amount instead of ramping from the default */
    return b;
}

void nldbass_destroy(nldbass_t *b)
{
    free(b);
}

static float exp2_f(float x) { return exp2f(x); }

void nldbass_process_stride(nldbass_t *b, const float *in, float *out, unsigned frames, unsigned stride)
{
    if (!b || stride < (unsigned)b->ch)
        return;
    const float third = b->p.sat_third, second = b->p.sat_second, blend = b->p.blend;
    const float ceil_hz_c = b->p.ceiling, knee = 0.9f * b->p.ceiling;
    const int lvOn = b->p.lv_max_db > 0.0f;
    const float gmax = exp2_f(b->p.lv_max_db * 0.16609640474436813f); /* 10^(dB/20) = 2^(dB * log2(10)/20) */
    const float lt2 = b->p.lv_target_db * 0.33219280948873626f;       /* log2(target power) = dB * log2(10)/10 */
    const float chInv = 1.0f / (float)b->ch;
    const int dryOn = b->p.dry_hp_hz > 0.0f;
    const int dynOn = b->p.dyn_on != 0.0f && b->p.ceiling > 0.0f;
    const float dyRoomTop = b->p.ceiling * exp2_f(-b->p.dyn_margin_db * 0.16609640474436813f);
    if (!dynOn)
    {
        b->dy_pk_dry = 0.0f;
        b->dy_pk_band = 0.0f;
        b->dy_amt = 15.0f;
        b->dy_cnt = 0;
    }
    for (unsigned n = 0; n < frames; n++)
    {
        float amtTarget = b->p.amount, amtCoef = b->amt_coef;
        if (dynOn)
        {
            if (b->dy_amt < amtTarget)
                amtTarget = b->dy_amt;
            if (amtTarget < b->amt_cur)
                amtCoef = b->dy_coef_dn; /* coming down is fast, going up keeps the slow ramp */
        }
        b->amt_cur += (amtTarget - b->amt_cur) * amtCoef;
        const float amt = b->amt_cur;
        float xs[NLDBASS_MAX_CH], ss[NLDBASS_MAX_CH], xd[NLDBASS_MAX_CH];
        float pw = 0.0f;
        for (int k = 0; k < b->ch; k++)
        {
            chan_t *c = &b->c[k];
            float x = in[n * stride + (unsigned)k];
            if (!(x - x == 0.0f))
                x = 0.0f;
            x = clampf(x, -10.0f, 10.0f);
            xs[k] = x;
            /* the dry copy that is added back (high-passed when the cutoff is on); the harmonics come from xs / ss */
            const float xdry = biquad(&b->c_dry_hp, &c->dry_hp, x);
            xd[k] = dryOn ? xdry : x;
            ss[k] = biquad(&b->c_lp_ceil, &c->lp_ceil, biquad(&b->c_hp_floor, &c->hp_floor, x));
            pw += ss[k] * ss[k];
        }
        float g = 1.0f;
        if (lvOn)
        {
            pw *= chInv;
            b->lv_pow += (pw - b->lv_pow) * (pw > b->lv_pow ? b->lv_pa : b->lv_pr);
            if (b->lv_cnt == 0)
            {
                /* control point: boost-only goal from the slow envelope, silence is left alone */
                float goal = 1.0f;
                if (b->lv_pow > 1e-7f)
                    goal = clampf(exp2_f(0.5f * (lt2 - log2f(b->lv_pow))), 1.0f, gmax);
                double next = b->lv_gain + ((double)goal - b->lv_gain) * (goal < b->lv_gain ? b->lv_ca : b->lv_cr);
                if (goal <= 1.0f && next < 1.0001)
                    next = 1.0; /* settle on exactly 1 once it is closer than 0.001 dB */
                b->lv_step = (next - b->lv_gain) * (1.0 / (double)LV_STEP);
                b->lv_cnt = LV_STEP;
            }
            b->lv_cnt--;
            b->lv_gain += b->lv_step;
            g = clampf((float)b->lv_gain, 1.0f, gmax);
        }
        if (dynOn)
        {
            float dp = 0.0f, bp = 0.0f;
            for (int k = 0; k < b->ch; k++)
            {
                const float ad = xd[k] < 0.0f ? -xd[k] : xd[k];
                const float sb = ss[k] * g;
                const float ab = sb < 0.0f ? -sb : sb;
                dp = ad > dp ? ad : dp;
                bp = ab > bp ? ab : bp;
            }
            b->dy_pk_dry *= b->dy_decay;
            b->dy_pk_band *= b->dy_decay;
            b->dy_pk_dry = dp > b->dy_pk_dry ? dp : b->dy_pk_dry;
            b->dy_pk_band = bp > b->dy_pk_band ? bp : b->dy_pk_band;
            if (b->dy_cnt == 0)
            {
                /* control point: the largest amount whose worst-case harmonic peak still fits under the ceiling */
                float room = dyRoomTop - b->dy_pk_dry;
                if (room < 0.0f)
                    room = 0.0f;
                const float pb = b->dy_pk_band;
                const float pu = b->sat_k * (blend * tanh_f(third * pb) + (1.0f - blend) * tanh_f(second * pb));
                b->dy_amt = pu > 1e-6f ? room / pu : 15.0f;
                b->dy_cnt = LV_STEP;
            }
            b->dy_cnt--;
        }
        for (int k = 0; k < b->ch; k++)
        {
            chan_t *c = &b->c[k];
            const float x = xd[k];
            const float s = ss[k] * g;
            float o = blend * b->sat_k * tanh_f(s * third);
            if (s <= 0.0f)
                o += (1.0f - blend) * b->sat_k * tanh_f(s * second);
            o = clampf(o, -10.0f, 10.0f) * amt;
            float y = biquad(&b->c_clamp_lp, &c->clamp_lp, biquad(&b->c_final_hp, &c->final_hp, o)) + x;
            if (ceil_hz_c > 0.0f)
            {
                /* soft limiter on the sum (deviation from bankstown): identity below the knee */
                const float a = y < 0.0f ? -y : y;
                if (a > knee)
                {
                    const float room = ceil_hz_c - knee;
                    const float lim = knee + room * tanh_f((a - knee) / room);
                    y = y < 0.0f ? -lim : lim;
                }
            }
            out[n * stride + (unsigned)k] = y;
        }
    }
}

void nldbass_process(nldbass_t *b, const float *in, float *out, unsigned frames)
{
    if (b)
        nldbass_process_stride(b, in, out, frames, (unsigned)b->ch);
}

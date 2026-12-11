/* SPDX-License-Identifier: MIT
 * Port of bankstown (src/lib.rs), Copyright (C) 2023 James Calligeros, MIT.
 * Differences from the original (deviations): C instead of Rust; one set of filters per
 * channel (as the original has for L and R) for up to NLDBASS_MAX_CH channels; filter
 * coefficients are updated in place and the filter state is kept (the original rebuilds
 * the filters and resets their state); tanh is built from expf; input is clamped to +-10 and
 * non-finite samples become 0 as in the original; the amount follows its target with about 50 ms smoothing; an optional soft limiter on the final sum was added. Biquads are the RBJ cookbook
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

typedef struct
{
    state_t hp_floor, lp_ceil, final_hp, clamp_lp;
} chan_t;

struct nldbass
{
    float fs;
    int ch;
    nldbass_params_t p;
    coef_t c_hp_floor, c_lp_ceil, c_final_hp, c_clamp_lp;
    float sat_k; /* PI / (0.5 + e) */
    float amt_cur, amt_coef; /* amount is smoothed (about 50 ms) so a step does not click; deviation from bankstown */
    int amt_init;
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
    nldbass_params_t p = { 20.0f, 200.0f, 200.0f, 1.0f, 1.0f, 1.0f, 0.5f, 0.0f };
    return p;
}

static void redesign(nldbass_t *b)
{
    b->c_hp_floor = design(1, b->p.floor_hz, b->fs);
    b->c_lp_ceil = design(0, b->p.ceil_hz, b->fs);
    b->c_final_hp = design(1, b->p.final_hp, b->fs);
    b->c_clamp_lp = design(0, b->p.ceil_hz * 3.0f, b->fs);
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
    const nldbass_params_t d = nldbass_default_params();
    nldbass_set_params(b, &d);
    b->amt_init = 0; /* the first real set_params call snaps the amount instead of ramping from the default */
    return b;
}

void nldbass_destroy(nldbass_t *b)
{
    free(b);
}

void nldbass_process(nldbass_t *b, const float *in, float *out, unsigned frames)
{
    if (!b)
        return;
    const float third = b->p.sat_third, second = b->p.sat_second, blend = b->p.blend;
    const float ceil_hz_c = b->p.ceiling, knee = 0.9f * b->p.ceiling;
    for (unsigned n = 0; n < frames; n++)
    {
        b->amt_cur += (b->p.amount - b->amt_cur) * b->amt_coef;
        const float amt = b->amt_cur;
        for (int k = 0; k < b->ch; k++)
        {
            chan_t *c = &b->c[k];
            float x = in[n * (unsigned)b->ch + (unsigned)k];
            if (!(x - x == 0.0f))
                x = 0.0f;
            x = clampf(x, -10.0f, 10.0f);
            float s = biquad(&b->c_lp_ceil, &c->lp_ceil, biquad(&b->c_hp_floor, &c->hp_floor, x));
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
            out[n * (unsigned)b->ch + (unsigned)k] = y;
        }
    }
}

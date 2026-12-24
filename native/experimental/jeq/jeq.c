/* SPDX-License-Identifier: GPL-3.0-or-later — see jeq.h */
#include "jeq.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define PI_D 3.14159265358979323846
#define NPTS (JEQ_BANDS + 2)
#define SHELVES (JEQ_BANDS - 1)
#define MAXSEC 6
#define SECTIONS (SHELVES * MAXSEC)
#define DFT 16384u /* design FFT */
#define BLK 256u   /* head length (direct) and partition size of the convolution */
#define SEG 512u
#define BINS 257u
#define PARTS 31u  /* (8192 - BLK) / BLK */

static const float band_hz[JEQ_BANDS] = { 25, 40, 63, 100, 160, 250, 400, 630, 1000, 1600, 2500, 4000, 6300, 10000, 16000 };

typedef struct { double b0, b1, b2, a1, a2; } sec_t;

typedef struct
{
    int enabled, fir, region, limiter;
    float thr, rel, post;
    int nsec[2];                     /* [0] full curve, [1] cuts only (boost-only limiter) */
    double gain[2];
    sec_t sec[2][SECTIONS];
    float head[2][BLK];
    float hre[2][PARTS][BINS], him[2][PARTS][BINS];
} slot_t;

typedef struct { float re[DFT], im[DFT], twr[DFT / 2], twi[DFT / 2]; } work_t;

struct jeq
{
    float fs;
    slot_t s;
    work_t *work;
    double z[2][2][SECTIONS][2];     /* [curve][channel][section] */
    float line[2][2 * BLK];          /* input history, written twice so a window never wraps */
    float block[2][SEG];             /* previous and current input block */
    float xre[2][PARTS][BINS], xim[2][PARTS][BINS];
    float tail[2][2][BLK];           /* [curve][channel] contribution of the long part to the current block */
    unsigned pos, part;
    int last_fir;
    float k_boost, env;
    float tw_re[SEG / 2], tw_im[SEG / 2];
};

/* in-place radix-2 FFT; the twiddle table has n/2 entries for exactly this size */
static void fft(float *re, float *im, unsigned n, const float *twr, const float *twi, int inverse)
{
    for (unsigned i = 1, j = 0; i < n; i++)
    {
        unsigned bit = n >> 1;
        for (; j & bit; bit >>= 1)
            j ^= bit;
        j ^= bit;
        if (i < j)
        {
            float t = re[i]; re[i] = re[j]; re[j] = t;
            t = im[i]; im[i] = im[j]; im[j] = t;
        }
    }
    unsigned step = n >> 1;
    for (unsigned half = 1; half < n; half <<= 1, step >>= 1)
        for (unsigned i = 0; i < n; i += half << 1)
            for (unsigned k = 0; k < half; k++)
            {
                const float wr = twr[k * step], wi = inverse ? -twi[k * step] : twi[k * step];
                const unsigned a = i + k, b = a + half;
                const float tr = re[b] * wr - im[b] * wi, ti = re[b] * wi + im[b] * wr;
                re[b] = re[a] - tr; im[b] = im[a] - ti;
                re[a] += tr; im[a] += ti;
            }
}

static void twiddles(float *re, float *im, unsigned n)
{
    for (unsigned k = 0; k < n / 2; k++)
    {
        const double a = -2.0 * PI_D * (double)k / (double)n;
        re[k] = (float)cos(a);
        im[k] = (float)sin(a);
    }
}

/* ---- the gain curve through (0, g1), the 15 bands and (24000, g15), on a linear frequency axis ---- */

static double sign_d(double v) { return v > 0 ? 1.0 : (v < 0 ? -1.0 : 0.0); }

static double pchip_end(double h0, double h1, double m0, double m1)
{
    double d = ((2 * h0 + h1) * m0 - h0 * m1) / (h0 + h1);
    if (sign_d(d) != sign_d(m0))
        d = 0;
    else if (sign_d(m0) != sign_d(m1) && fabs(d) > fabs(3 * m0))
        d = 3 * m0;
    return d;
}

typedef struct { double x[NPTS], y[NPTS], d[NPTS]; } curve_t;

static void curve_build(curve_t *c, const float *gains, int interp)
{
    double h[NPTS - 1], m[NPTS + 3];
    double *s = m + 2; /* segment slopes, with two extrapolated values at both ends */
    c->x[0] = 0;
    c->x[NPTS - 1] = 24000;
    for (int i = 0; i < JEQ_BANDS; i++)
    {
        c->x[i + 1] = band_hz[i];
        c->y[i + 1] = gains[i];
    }
    c->y[0] = gains[0];
    c->y[NPTS - 1] = gains[JEQ_BANDS - 1];
    for (int i = 0; i < NPTS - 1; i++)
    {
        h[i] = c->x[i + 1] - c->x[i];
        s[i] = (c->y[i + 1] - c->y[i]) / h[i];
    }
    if (!interp)
    {   /* PCHIP (Fritsch-Carlson) */
        for (int i = 1; i < NPTS - 1; i++)
        {
            if (s[i - 1] * s[i] <= 0)
                c->d[i] = 0;
            else
            {
                const double w1 = 2 * h[i] + h[i - 1], w2 = h[i] + 2 * h[i - 1];
                c->d[i] = (w1 + w2) / (w1 / s[i - 1] + w2 / s[i]);
            }
        }
        c->d[0] = pchip_end(h[0], h[1], s[0], s[1]);
        c->d[NPTS - 1] = pchip_end(h[NPTS - 2], h[NPTS - 3], s[NPTS - 2], s[NPTS - 3]);
    }
    else
    {   /* modified Akima */
        s[-1] = 2 * s[0] - s[1];
        s[-2] = 2 * s[-1] - s[0];
        s[NPTS - 1] = 2 * s[NPTS - 2] - s[NPTS - 3];
        s[NPTS] = 2 * s[NPTS - 1] - s[NPTS - 2];
        for (int i = 0; i < NPTS; i++)
        {
            const double w1 = fabs(s[i + 1] - s[i]) + fabs(s[i + 1] + s[i]) * 0.5;
            const double w2 = fabs(s[i - 1] - s[i - 2]) + fabs(s[i - 1] + s[i - 2]) * 0.5;
            c->d[i] = w1 + w2 > 0 ? (w1 * s[i - 1] + w2 * s[i]) / (w1 + w2) : 0;
        }
    }
}

static double curve_at(const curve_t *c, double f)
{
    if (f >= c->x[NPTS - 1])
        return c->y[NPTS - 1];
    int i = 0;
    while (i < NPTS - 2 && f >= c->x[i + 1])
        i++;
    const double h = c->x[i + 1] - c->x[i], t = (f - c->x[i]) / h, t2 = t * t, t3 = t2 * t;
    return (2 * t3 - 3 * t2 + 1) * c->y[i] + (t3 - 2 * t2 + t) * h * c->d[i] +
           (-2 * t3 + 3 * t2) * c->y[i + 1] + (t3 - t2) * h * c->d[i + 1];
}

float jeq_curve_db(const float gains[JEQ_BANDS], int interpolation, float f)
{
    curve_t c;
    curve_build(&c, gains, interpolation);
    return (float)curve_at(&c, f);
}

/* ---- IIR: a cascade of high-order Butterworth-type high shelves, one per step between neighbouring bands ----
 * Magnitude^2 of one shelf (normalized frequency w): (G^2 + gR w^-2N) / (1 + gR w^-2N) read from the high side,
 * gR = (G^2 - GB^2) / (GB^2 - 1), GB = G^(1/sqrt 2) the gain at the shelf frequency. Poles and zeros sit on
 * Butterworth angles; the bilinear transform with frequency prewarping gives the biquads. */

static void design_iir(slot_t *s, int set, const float *g, int order, float fs)
{
    int n = 0;
    s->gain[set] = (double)powf(10.0f, g[0] / 20.0f);
    for (int i = 0; i < SHELVES; i++)
    {
        const double dB = (double)g[i + 1] - (double)g[i];
        if (fabs(dB) < 1e-3)
            continue;
        const double fc = i ? 0.5 * (band_hz[i] + band_hz[i + 1]) : band_hz[0];
        if (fc > 0.49 * fs)
            continue;
        const double G2 = (double)powf(10.0f, (float)dB / 10.0f);
        const double GB2 = (double)powf(10.0f, (float)dB * 0.70710678f / 10.0f);
        /* below 0.01 dB the quotient loses its precision in float; its limit is sqrt(2) - 1 */
        const double gR = fabs(dB) < 0.01 ? 0.41421356237 : (G2 - GB2) / (GB2 - 1.0);
        const double wc = PI_D * fc / fs;
        const double a = sin(wc) / cos(wc) * (double)powf((float)gR, 0.5f / (float)order);
        const double q = (double)powf(10.0f, (float)dB / (20.0f * (float)order));
        for (int k = 0; k < order / 2; k++)
        {
            const double si = sin((2 * k + 1) * PI_D / (2.0 * order));
            const double a0 = 1 + 2 * a * si + a * a;
            sec_t *c = &s->sec[set][n++];
            c->b0 = (q * q + 2 * q * a * si + a * a) / a0;
            c->b1 = 2 * (a * a - q * q) / a0;
            c->b2 = (q * q - 2 * q * a * si + a * a) / a0;
            c->a1 = 2 * (a * a - 1) / a0;
            c->a2 = (1 - 2 * a * si + a * a) / a0;
        }
    }
    s->nsec[set] = n;
}

/* ---- FIR: minimum phase from the magnitude curve (real cepstrum), cut into a direct head and partitions ---- */

static void design_fir(jeq_t *q, int set, const float *g, int interp)
{
    work_t *w = q->work;
    slot_t *s = &q->s;
    curve_t c;
    curve_build(&c, g, interp);
    for (unsigned i = 0; i <= DFT / 2; i++)
    {
        double dB = curve_at(&c, (double)i * q->fs / DFT);
        if (dB < -100)
            dB = -100;
        w->re[i] = (float)(dB * 0.11512925464970228); /* ln |H| */
        w->im[i] = 0;
        if (i && i < DFT / 2)
        {
            w->re[DFT - i] = w->re[i];
            w->im[DFT - i] = 0;
        }
    }
    fft(w->re, w->im, DFT, w->twr, w->twi, 1);
    for (unsigned i = 0; i < DFT; i++)
    {
        const float k = (i == 0 || i == DFT / 2) ? 1.0f : (i < DFT / 2 ? 2.0f : 0.0f);
        w->re[i] *= k / (float)DFT;
        w->im[i] = 0;
    }
    fft(w->re, w->im, DFT, w->twr, w->twi, 0);
    for (unsigned i = 0; i < DFT; i++)
    {
        const float m = expf(w->re[i]), p = w->im[i];
        w->re[i] = m * cosf(p);
        w->im[i] = m * sinf(p);
    }
    fft(w->re, w->im, DFT, w->twr, w->twi, 1);
    const float inv = 1.0f / (float)DFT;
    for (unsigned i = 0; i < BLK; i++)
        s->head[set][i] = w->re[i] * inv;
    for (unsigned p = 0; p < PARTS; p++)
    {
        float re[SEG], im[SEG];
        for (unsigned i = 0; i < SEG; i++)
        {
            re[i] = i < BLK ? w->re[(p + 1) * BLK + i] * inv : 0.0f;
            im[i] = 0;
        }
        fft(re, im, SEG, q->tw_re, q->tw_im, 0);
        memcpy(s->hre[set][p], re, BINS * sizeof(float));
        memcpy(s->him[set][p], im, BINS * sizeof(float));
    }
}

/* ---- control ---- */

jeq_t *jeq_create(float sample_rate)
{
    if (!(sample_rate >= 8000.0f))
        return NULL;
    jeq_t *q = (jeq_t *)calloc(1, sizeof *q);
    if (!q)
        return NULL;
    q->work = (work_t *)calloc(1, sizeof *q->work);
    if (!q->work)
    {
        free(q);
        return NULL;
    }
    q->fs = sample_rate;
    q->k_boost = 1.0f;
    twiddles(q->tw_re, q->tw_im, SEG);
    twiddles(q->work->twr, q->work->twi, DFT);
    return q;
}

void jeq_destroy(jeq_t *q)
{
    if (q)
        free(q->work);
    free(q);
}

static float limit(float v, float lo, float hi) { return !(v >= lo) ? lo : (v > hi ? hi : v); }

void jeq_set_params(jeq_t *q, const float t[JEQ_FIELDS])
{
    slot_t *s = &q->s;
    float g[JEQ_BANDS], cut[JEQ_BANDS];
    int boosted = 0;
    for (int i = 0; i < JEQ_BANDS; i++)
    {
        g[i] = limit(t[8 + i], -24.0f, 24.0f);
        cut[i] = g[i] < 0 ? g[i] : 0;
        boosted |= g[i] > 0;
    }
    const int mode = (int)limit(t[1], 0.0f, 5.0f);
    const int interp = t[2] != 0.0f;
    s->enabled = t[0] != 0.0f;
    s->fir = mode == 0;
    s->region = t[3] != 0.0f && boosted;
    s->limiter = t[4] != 0.0f;
    s->thr = powf(10.0f, limit(t[5], -24.0f, -0.09f) / 20.0f);
    s->rel = expf(-1000.0f / (limit(t[6], 1.5f, 1000.0f) * q->fs));
    s->post = powf(10.0f, limit(t[7], -15.0f, 15.0f) / 20.0f);
    if (s->fir)
    {
        design_fir(q, 0, g, interp);
        if (s->region)
            design_fir(q, 1, cut, interp);
    }
    else
    {
        const int order = 2 + 2 * mode;
        design_iir(s, 0, g, order, q->fs);
        if (s->region)
            design_iir(s, 1, cut, order, q->fs);
    }
}

/* ---- audio ---- */

void jeq_reset(jeq_t *q)
{
    memset(q->z, 0, sizeof q->z);
    memset(q->line, 0, sizeof q->line);
    memset(q->block, 0, sizeof q->block);
    memset(q->xre, 0, sizeof q->xre);
    memset(q->xim, 0, sizeof q->xim);
    memset(q->tail, 0, sizeof q->tail);
    q->pos = q->part = 0;
    q->k_boost = 1.0f;
    q->env = 0.0f;
}

static double iir_run(const slot_t *s, int set, double z[SECTIONS][2], double x)
{
    x *= s->gain[set];
    for (int i = 0; i < s->nsec[set]; i++)
    {
        const sec_t *c = &s->sec[set][i];
        const double y = c->b0 * x + z[i][0];
        z[i][0] = c->b1 * x - c->a1 * y + z[i][1];
        z[i][1] = c->b2 * x - c->a2 * y;
        x = y;
    }
    return x;
}

/* A block of input is complete: transform it and prepare the long-part contribution to the next block. */
static void next_block(jeq_t *q, int channels, int curves)
{
    const slot_t *s = &q->s;
    for (int c = 0; c < channels; c++)
    {
        float re[SEG], im[SEG];
        memcpy(re, q->block[c], sizeof re);
        memset(im, 0, sizeof im);
        fft(re, im, SEG, q->tw_re, q->tw_im, 0);
        memcpy(q->xre[c][q->part], re, BINS * sizeof(float));
        memcpy(q->xim[c][q->part], im, BINS * sizeof(float));
        memcpy(q->block[c], q->block[c] + BLK, BLK * sizeof(float));
        for (int set = 0; set < curves; set++)
        {
            float yr[SEG], yi[SEG];
            memset(yr, 0, sizeof yr);
            memset(yi, 0, sizeof yi);
            unsigned idx = q->part;
            for (unsigned p = 0; p < PARTS; p++)
            {
                const float *hr = s->hre[set][p], *hi = s->him[set][p];
                const float *xr = q->xre[c][idx], *xi = q->xim[c][idx];
                for (unsigned k = 0; k < BINS; k++)
                {
                    yr[k] += xr[k] * hr[k] - xi[k] * hi[k];
                    yi[k] += xr[k] * hi[k] + xi[k] * hr[k];
                }
                idx = idx ? idx - 1 : PARTS - 1;
            }
            for (unsigned k = 1; k < BLK; k++)
            {
                yr[SEG - k] = yr[k];
                yi[SEG - k] = -yi[k];
            }
            fft(yr, yi, SEG, q->tw_re, q->tw_im, 1);
            for (unsigned i = 0; i < BLK; i++)
                q->tail[set][c][i] = yr[BLK + i] * (1.0f / (float)SEG);
        }
    }
    q->part = q->part + 1 < PARTS ? q->part + 1 : 0;
}

void jeq_process(jeq_t *q, float *buf, unsigned frames, int channels)
{
    const slot_t *s = &q->s;
    if (!s->enabled || channels < 1 || channels > 2)
        return;
    if (s->fir != q->last_fir)
    {
        jeq_reset(q);
        q->last_fir = s->fir;
    }
    const int curves = s->region ? 2 : 1;
    const float thr = s->thr;
    for (unsigned n = 0; n < frames; n++)
    {
        float *f = buf + n * (unsigned)channels;
        float out[2][2];
        for (int c = 0; c < channels; c++)
        {
            float x = f[c];
            if (!(x - x == 0.0f))
                x = 0.0f;
            if (s->fir)
            {
                q->line[c][q->pos] = x;
                q->line[c][q->pos + BLK] = x;
                q->block[c][BLK + q->pos] = x;
                const float *win = q->line[c] + q->pos + BLK; /* win[-i] is the sample i frames ago */
                for (int set = 0; set < curves; set++)
                {
                    float y = 0.0f;
                    for (unsigned i = 0; i < BLK; i++)
                        y += s->head[set][i] * win[-(int)i];
                    out[set][c] = y + q->tail[set][c][q->pos];
                }
            }
            else
                for (int set = 0; set < curves; set++)
                    out[set][c] = (float)iir_run(s, set, q->z[set][c], x);
        }
        if (s->fir && ++q->pos == BLK)
        {
            q->pos = 0;
            next_block(q, channels, curves);
        }
        if (!s->region)
        {
            for (int c = 0; c < channels; c++)
                f[c] = out[0][c];
            continue;
        }
        /* boost-only limiter: out = cuts + k * (full - cuts), with k held low enough to stay under the threshold */
        float want = 1.0f;
        for (int c = 0; c < channels; c++)
        {
            const float u = out[1][c], d = out[0][c] - u, y = u + d;
            float k = 1.0f;
            if (y > thr && d > 0.0f)
                k = (thr - u) / d;
            else if (y < -thr && d < 0.0f)
                k = (-thr - u) / d;
            k = limit(k, 0.0f, 1.0f);
            want = k < want ? k : want;
        }
        q->k_boost = want < q->k_boost ? want : want + s->rel * (q->k_boost - want);
        for (int c = 0; c < channels; c++)
            f[c] = out[1][c] + q->k_boost * (out[0][c] - out[1][c]);
    }
}

void jeq_output(jeq_t *q, float *buf, unsigned frames, int channels)
{
    const slot_t *s = &q->s;
    if (!s->enabled || channels < 1 || channels > 2)
        return;
    for (unsigned n = 0; n < frames; n++)
    {
        float *f = buf + n * (unsigned)channels;
        float m = 0.0f;
        for (int c = 0; c < channels; c++)
        {
            f[c] *= s->post;
            const float a = fabsf(f[c]);
            m = a > m ? a : m;
        }
        if (!s->limiter)
            continue;
        m = m > s->thr ? m : s->thr;
        q->env = m > q->env ? m : m + s->rel * (q->env - m);
        const float gr = s->thr / q->env;
        for (int c = 0; c < channels; c++)
            f[c] *= gr;
    }
}

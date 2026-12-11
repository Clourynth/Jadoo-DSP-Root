/*
 * vbass - hybrid virtual bass. See vbass.h and README.md.
 * License: GPL-3.0-or-later.
 *
 * Signal flow (rates: fs = input rate, fsd = fs / D = about 4 kHz):
 *
 *   x --+--> FIR low-pass (0.45 fsd) = L --> decimate by D --> xl (fsd)
 *       |                                          |
 *       |                                  STFT 512 / hop 64, Hann
 *       |                                          |
 *       |                      fuzzy separation: S (tonal), T (transient), N (noise)
 *       |                                          |
 *       |         S -> peak/f0/harmonic detection, Bark envelope, weights,
 *       |              harmonic enhancement and generation -> ISTFT
 *       |         T -> ISTFT -> FIR LP/HP at fc; LP -> NLD -> BP (fc..4fc) -> gain g
 *       |         N -> ISTFT (not processed)
 *       |         (S' + N) -> FIR HP at fc
 *       |                                          |
 *       |                          Q = HP(S'+N) + HP(T) + g * BP(NLD(LP(T)))
 *       |                                          |
 *       +--> y = x - L + interpolate(Q) -----------+
 *
 * All FIR filters are linear phase; every path is delay-compensated.
 */
#include "vbass.h"

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define PI_D 3.14159265358979323846
#define VB_N 512                 /* STFT frame size (paper) */
#define VB_HOP 64                /* STFT hop (paper) */
#define VB_BINS (VB_N / 2 + 1)
#define VB_PREFILL (VB_N - VB_HOP)
#define VB_MAXPEAKS 48
#define VB_MAXBARK 16
#define VB_KERNEL_RES 64         /* kernel table: 1/64 bin steps */
#define VB_KERNEL_SPAN 3         /* +-3 bins */

typedef struct { float re, im; } cpx;

/* ---------- small helpers ---------- */

static inline cpx cmul(cpx a, cpx b) { cpx r = { a.re * b.re - a.im * b.im, a.re * b.im + a.im * b.re }; return r; }
static inline cpx cscale(cpx a, float s) { cpx r = { a.re * s, a.im * s }; return r; }
static inline float cabs2(cpx a) { return a.re * a.re + a.im * a.im; }

static double bessel_i0(double x) {
    double sum = 1.0, term = 1.0, q = x * x / 4.0;
    for (int k = 1; k < 60; k++) { term *= q / ((double)k * k); sum += term; if (term < 1e-14 * sum) break; }
    return sum;
}

static int next_pow2(size_t n) { int p = 1; while ((size_t)p < n) p <<= 1; return p; }

/* ---------- FFT (radix-2, N = 512) ---------- */

typedef struct { cpx tw[VB_N / 2]; uint16_t rev[VB_N]; } fft_t;

static void fft_init(fft_t *f) {
    for (int i = 0; i < VB_N / 2; i++) { f->tw[i].re = (float)cos(2.0 * PI_D * i / VB_N); f->tw[i].im = (float)-sin(2.0 * PI_D * i / VB_N); }
    int bits = 0; while ((1 << bits) < VB_N) bits++;
    for (int i = 0; i < VB_N; i++) { int r = 0; for (int b = 0; b < bits; b++) if (i & (1 << b)) r |= 1 << (bits - 1 - b); f->rev[i] = (uint16_t)r; }
}

/* In place. inverse = 1 conjugates the twiddles; no 1/N scaling. */
static void fft_run(const fft_t *f, cpx *a, int inverse) {
    for (int i = 0; i < VB_N; i++) { int j = f->rev[i]; if (j > i) { cpx t = a[i]; a[i] = a[j]; a[j] = t; } }
    int step = VB_N >> 1;   /* VB_N / len without a division */
    for (int len = 2; len <= VB_N; len <<= 1, step >>= 1) {
        int half = len >> 1;
        for (int i = 0; i < VB_N; i += len) {
            for (int k = 0; k < half; k++) {
                cpx w = f->tw[k * step];
                if (inverse) w.im = -w.im;
                cpx u = a[i + k], t = cmul(a[i + k + half], w);
                a[i + k].re = u.re + t.re; a[i + k].im = u.im + t.im;
                a[i + k + half].re = u.re - t.re; a[i + k + half].im = u.im - t.im;
            }
        }
    }
}

/* ---------- FIR design ---------- */

/* Dolph-Chebyshev window, odd length m, attenuation `att` dB (same method as common DSP libraries). */
static void chebwin(double *w, int m, double att) {
    int order = m - 1;
    double beta = cosh(acosh(pow(10.0, att / 20.0)) / order);
    double *p = (double *)calloc((size_t)m, sizeof(double));
    for (int k = 0; k < m; k++) {
        double x = beta * cos(PI_D * k / m);
        if (x > 1.0) p[k] = cosh(order * acosh(x));
        else if (x < -1.0) p[k] = ((order & 1) ? -1.0 : 1.0) * cosh(order * acosh(-x));
        else p[k] = cos(order * acos(x));
    }
    int n = (m + 1) / 2;
    double *half = (double *)calloc((size_t)n, sizeof(double));
    for (int i = 0; i < n; i++) { double s = 0; for (int k = 0; k < m; k++) s += p[k] * cos(2.0 * PI_D * k * i / m); half[i] = s; }
    double mx = 0; for (int i = 0; i < n; i++) if (fabs(half[i]) > mx) mx = fabs(half[i]);
    for (int i = 0; i < n; i++) { w[n - 1 + i] = half[i] / mx; w[n - 1 - i] = half[i] / mx; }
    free(half); free(p);
}

/* Low-pass FIR, `taps` odd, cutoff in cycles/sample (0..0.5), with a precomputed window `w`. */
static void fir_lowpass_win(float *h, int taps, double cutoff, const float *w) {
    int mid = taps / 2;
    for (int i = 0; i < taps; i++) {
        double t = i - mid;
        double s = (t == 0) ? 2.0 * cutoff : sin(2.0 * PI_D * cutoff * t) / (PI_D * t);
        h[i] = (float)(s * w[i]);
    }
}

/* Low-pass FIR with a Kaiser window (decimation filter). Normalised to unity DC gain. */
static void fir_lowpass_kaiser(float *h, int taps, double cutoff, double beta) {
    int mid = taps / 2; double sum = 0;
    double *tmp = (double *)calloc((size_t)taps, sizeof(double));
    for (int i = 0; i < taps; i++) {
        double t = i - mid;
        double s = (t == 0) ? 2.0 * cutoff : sin(2.0 * PI_D * cutoff * t) / (PI_D * t);
        double r = (double)t / mid;
        double wv = bessel_i0(beta * sqrt(r * r < 1.0 ? 1.0 - r * r : 0.0)) / bessel_i0(beta);
        tmp[i] = s * wv; sum += tmp[i];
    }
    for (int i = 0; i < taps; i++) h[i] = (float)(tmp[i] / sum);
    free(tmp);
}

/* ---------- streaming FIR and delay line ---------- */

typedef struct { int taps; int pos; float *h; float *buf; } fir_t;

static int fir_init(fir_t *f, const float *h, int taps) {
    f->taps = taps; f->pos = 0;
    f->h = (float *)calloc((size_t)taps, sizeof(float));
    f->buf = (float *)calloc((size_t)taps * 2, sizeof(float));
    if (!f->h || !f->buf) return -1;
    memcpy(f->h, h, sizeof(float) * taps);
    return 0;
}
static void fir_free(fir_t *f) { free(f->h); free(f->buf); f->h = f->buf = NULL; }
static inline float fir_push(fir_t *f, float x) {
    if (++f->pos >= f->taps) f->pos = 0;
    f->buf[f->pos] = x; f->buf[f->pos + f->taps] = x;
    const float *b = f->buf + f->pos + f->taps;
    float y = 0;
    for (int i = 0; i < f->taps; i++) y += f->h[i] * b[-i];
    return y;
}

typedef struct { int len; int pos; float *buf; } delay_t;
static int delay_init(delay_t *d, int len) { d->len = len; d->pos = 0; d->buf = (float *)calloc((size_t)(len > 0 ? len : 1), sizeof(float)); return d->buf ? 0 : -1; }
static void delay_free(delay_t *d) { free(d->buf); d->buf = NULL; }
static inline float delay_push(delay_t *d, float x) {
    if (d->len == 0) return x;
    float y = d->buf[d->pos]; d->buf[d->pos] = x;
    if (++d->pos >= d->len) d->pos = 0;
    return y;
}

/* ---------- main state ---------- */

struct vbass {
    vbass_params_t p;
    unsigned fs;
    int D;                  /* decimation factor */
    float fsd;              /* decimated rate */
    int G;                  /* half length of the decimation filter */
    int Nh;                 /* decimation filter taps (2G+1) */
    int ord;                /* fc filter order */
    int Lt, Lf;
    size_t latency;
    unsigned long underruns;

    /* full-rate rings */
    int fmask; float *xring; float *lring; long long nin;
    float *dech;            /* decimation / interpolation taps */
    float *dbuf;            /* doubled input history for the decimation FIR (2*Nh) */
    int dpos;
    int dphase;             /* time index modulo D (decimation phase) */
    int started; long long mcur;           /* output time m, valid once started */
    int lphase; long long ceilcnt;         /* (m + D - 1) mod D and ceil(m / D), kept by counting */
    float *cheb;            /* Chebyshev window of the fc filters (independent of fc) */
    int fslot;              /* ring slot of the next STFT frame */

    /* decimated-rate STFT */
    fft_t fft;
    float win[VB_N];
    cpx kernel[(2 * VB_KERNEL_SPAN * VB_KERNEL_RES) + 1];
    float inbuf[VB_N]; long long dcount;   /* number of decimated samples fed (internal index) */
    int frames_done;                        /* frames analysed */
    int proc_frames;                        /* frames processed */
    cpx  *xspec;  float *xmag;              /* ring of Lt frames */
    float ola[3][1024];                     /* S', T, N overlap-add rings */
    float bark_center[VB_MAXBARK]; int nbark;

    /* downstream (decimated rate) */
    fir_t hp_final, hp_t, lp_t, bp;
    delay_t d_sn, d_a;
    float nld_env;
    float *qring; int qmask; long long qcount;  /* Q ring, real decimated index */
};

vbass_params_t vbass_default_params(void) {
    vbass_params_t p;
    p.fc = 120.0f; p.fir_order = 500; p.median_time = 16; p.median_freq = 24;
    p.harmonics = 3; p.transient_gain_db = 10.0f; p.harmonic_gain_db = 0.0f;
    p.alpha_low_db_oct = 10.0f; p.alpha_high_db_oct = 3.0f;
    p.peak_threshold_db = -40.0f; p.tau = 0.05f;
    return p;
}

static float clampf(float x, float lo, float hi) { return x < lo ? lo : (x > hi ? hi : x); }
static int clampi(int x, int lo, int hi) { return x < lo ? lo : (x > hi ? hi : x); }

static void sanitize_live(vbass_params_t *p) {
    p->harmonics = clampi(p->harmonics, 1, 6);
    p->transient_gain_db = clampf(p->transient_gain_db, -60.0f, 30.0f);
    p->harmonic_gain_db = clampf(p->harmonic_gain_db, -40.0f, 30.0f);
    p->alpha_low_db_oct = clampf(p->alpha_low_db_oct, 0.0f, 60.0f);
    p->alpha_high_db_oct = clampf(p->alpha_high_db_oct, 0.0f, 60.0f);
    if (p->alpha_high_db_oct > p->alpha_low_db_oct) p->alpha_high_db_oct = p->alpha_low_db_oct;
    p->peak_threshold_db = clampf(p->peak_threshold_db, -90.0f, -3.0f);
    p->tau = clampf(p->tau, 0.005f, 0.3f);
}

/* ---------- STFT kernel table, Bark helpers ---------- */

static float bark_of(float f) { return 13.0f * atanf(0.00076f * f) + 3.5f * atanf((f / 7500.0f) * (f / 7500.0f)); }

static cpx kernel_at(const vbass_t *v, float delta) {
    float x = (delta + VB_KERNEL_SPAN) * VB_KERNEL_RES;
    int last = 2 * VB_KERNEL_SPAN * VB_KERNEL_RES;
    if (x < 0) { x = 0; }
    if (x > last) { x = (float)last; }
    int i = (int)x; if (i >= last) i = last - 1;
    float fr = x - i;
    cpx a = v->kernel[i], b = v->kernel[i + 1], r = { a.re + (b.re - a.re) * fr, a.im + (b.im - a.im) * fr };
    return r;
}

static float tukey_roi(float d) {   /* flat for |d|<=2 bins, cosine taper to 0 at 3 bins */
    d = fabsf(d);
    if (d <= 2.0f) return 1.0f;
    if (d >= 3.0f) return 0.0f;
    return 0.5f * (1.0f + cosf((float)PI_D * (d - 2.0f)));
}

/* ---------- median helpers ---------- */

static float median_small(float *a, int n) {
    for (int i = 1; i < n; i++) { float x = a[i]; int j = i - 1; while (j >= 0 && a[j] > x) { a[j + 1] = a[j]; j--; } a[j + 1] = x; }
    return (n & 1) ? a[n / 2] : 0.5f * (a[n / 2 - 1] + a[n / 2]);
}

/* ---------- tonal enhancement (paper section 4) ---------- */

typedef struct { float f; float mag; float bin; } peak_t;

static float env_db_at(const float *band_db, int nb, float f) {
    float t = bark_of(f) - 0.5f;
    if (t < 0) { t = 0; }
    if (t > nb - 1) { t = (float)(nb - 1); }
    int i = (int)t; if (i >= nb - 1) i = nb - 2; if (i < 0) i = 0;
    float u = t - i;
    float p0 = band_db[i > 0 ? i - 1 : 0], p1 = band_db[i], p2 = band_db[i + 1], p3 = band_db[i + 2 < nb ? i + 2 : nb - 1];
    /* Catmull-Rom */
    return 0.5f * ((2 * p1) + (-p0 + p2) * u + (2 * p0 - 5 * p1 + 4 * p2 - p3) * u * u + (-p0 + 3 * p1 - 3 * p2 + p3) * u * u * u);
}

static void tonal_enhance(vbass_t *v, cpx *S) {
    const vbass_params_t *p = &v->p;
    const float df = v->fsd / VB_N;
    const float fc = p->fc;
    int kmin = (int)ceilf(0.25f * fc / df); if (kmin < 2) kmin = 2;
    int kmax = VB_N / 2 - 4;
    float ms[VB_BINS];
    float maxm = 0;
    for (int k = 0; k < VB_BINS; k++) ms[k] = sqrtf(cabs2(S[k]));
    for (int k = kmin; k <= kmax; k++) if (ms[k] > maxm) maxm = ms[k];
    if (maxm < 1e-6f) return;
    const float thr = maxm * powf(10.0f, p->peak_threshold_db / 20.0f);

    /* peak detection with parabolic interpolation on the log magnitude */
    peak_t pk[VB_MAXPEAKS]; int np = 0;
    for (int k = kmin; k <= kmax && np < VB_MAXPEAKS; k++) {
        if (ms[k] > thr && ms[k] > ms[k - 1] && ms[k] >= ms[k + 1]) {
            float a = 20.0f * log10f(ms[k - 1] + 1e-12f), b = 20.0f * log10f(ms[k] + 1e-12f), c = 20.0f * log10f(ms[k + 1] + 1e-12f);
            float den = a - 2 * b + c, d = (den != 0) ? 0.5f * (a - c) / den : 0.0f;
            d = clampf(d, -0.5f, 0.5f);
            float bd = b - 0.25f * (a - c) * d;
            pk[np].bin = k + d; pk[np].f = (k + d) * df; pk[np].mag = powf(10.0f, bd / 20.0f); np++;
        }
    }
    if (!np) return;

    /* f0: the largest peak in [fc/4, fc); if it is the 2nd harmonic of a lower peak, use the lower one */
    int i0 = -1;
    for (int i = 0; i < np; i++)
        if (pk[i].f >= 0.25f * fc && pk[i].f < fc && (i0 < 0 || pk[i].mag > pk[i0].mag)) i0 = i;
    if (i0 < 0) return;
    for (int i = 0; i < np; i++)
        if (pk[i].f >= 0.25f * fc && pk[i].f < pk[i0].f && fabsf(pk[i0].f - 2.0f * pk[i].f) < p->tau * 2.0f * pk[i].f) { i0 = i; break; }
    const float f0 = pk[i0].f, nu0 = pk[i0].bin, m0 = pk[i0].mag;

    /* phase of the fundamental at the frame start (kernel phase removed) */
    int b0 = (int)lroundf(nu0);
    cpx k0 = kernel_at(v, b0 - nu0);
    float phi0 = atan2f(S[b0].im, S[b0].re) - atan2f(k0.im, k0.re);

    /* Bark filter bank (eq. 18) -> band levels in dB */
    float band_db[VB_MAXBARK]; int nb = v->nbark;
    float last = 20.0f * log10f(maxm * 1e-3f + 1e-12f);
    for (int j = 0; j < nb; j++) {
        double sw = 0, sm = 0; float zc = j + 0.5f;
        for (int k = 1; k < VB_BINS; k++) {
            float w = 1.0f - fabsf(bark_of(k * df) - zc);
            if (w > 0) { sw += w; sm += w * ms[k]; }
        }
        if (sw > 1e-3) last = 20.0f * log10f((float)(sm / sw) + 1e-12f);
        band_db[j] = last;
    }

    /* normalisation (eq. 19): reference is f0, or a stronger harmonic below fc */
    float fref = f0, mref = m0;
    for (int kk = 2; kk * f0 < fc; kk++) {
        for (int i = 0; i < np; i++)
            if (fabsf(pk[i].f - kk * f0) < p->tau * kk * f0 && pk[i].mag > mref) { fref = pk[i].f; mref = pk[i].mag; }
    }
    const float off = 20.0f * log10f(mref + 1e-12f) - env_db_at(band_db, nb, fref);
    const float env_fc = env_db_at(band_db, nb, fc) + off;

    const int n0 = (f0 >= 0.5f * fc) ? 2 : (f0 >= fc / 3.0f ? 3 : 4);

    for (int kk = n0; kk < n0 + p->harmonics; kk++) {
        float fk = kk * f0;
        if (fk >= v->fsd * 0.5f - 4.0f * df) break;
        /* weight (eqs. 20-22), in dB, then linear magnitude */
        float env = env_db_at(band_db, nb, fk) + off;
        float lg = log2f(fk / fc);
        float lo = env_fc - p->alpha_low_db_oct * lg, hi = env_fc - p->alpha_high_db_oct * lg;
        float w_db = env; if (lo > env) w_db = lo; else if (hi < env) w_db = hi;
        w_db += p->harmonic_gain_db;
        float w_lin = powf(10.0f, w_db / 20.0f);

        int idet = -1; float best = 1e30f;
        for (int i = 0; i < np; i++) { float e = fabsf(pk[i].f - fk); if (e < p->tau * fk && e < best) { best = e; idet = i; } }

        if (idet >= 0) {                      /* detected harmonic: rescale around its peak (eq. 23) */
            float nu = pk[idet].bin, g = w_lin / (pk[idet].mag + 1e-12f);
            int bl = (int)floorf(nu) - 3, bh = (int)ceilf(nu) + 3;
            for (int b = bl; b <= bh; b++) if (b >= 1 && b < VB_BINS - 1) S[b] = cscale(S[b], 1.0f + (g - 1.0f) * tukey_roi(b - nu));
        } else {                              /* missing harmonic: generate it phase-locked to f0 (eqs. 24-25) */
            float nu = fk / df, ph = kk * phi0;
            cpx e = { cosf(ph), sinf(ph) };
            int bl = (int)floorf(nu) - 3, bh = (int)ceilf(nu) + 3;
            for (int b = bl; b <= bh; b++) {
                if (b < 1 || b >= VB_BINS - 1) continue;
                float om = tukey_roi(b - nu);
                cpx g = cscale(cmul(e, kernel_at(v, b - nu)), w_lin / 256.0f);
                S[b].re = S[b].re * (1.0f - om) + g.re; S[b].im = S[b].im * (1.0f - om) + g.im;
            }
        }
    }
}

/* ---------- STFT frame processing ---------- */

static void ola_add(vbass_t *v, int ring, const cpx *spec, long long start) {
    cpx a[VB_N];
    a[0].re = spec[0].re; a[0].im = 0; a[VB_N / 2].re = spec[VB_N / 2].re; a[VB_N / 2].im = 0;
    for (int k = 1; k < VB_N / 2; k++) { a[k] = spec[k]; a[VB_N - k].re = spec[k].re; a[VB_N - k].im = -spec[k].im; }
    fft_run(&v->fft, a, 1);
    const float sc = 1.0f / ((float)VB_N * 3.0f);   /* 1/N inverse scaling, 1/3 for the Hann^2 overlap sum at hop 64 */
    for (int n = 0; n < VB_N; n++) v->ola[ring][(start + n) & 1023] += a[n].re * v->win[n] * sc;
}

/* Called when frame `m` (index into the stream) has been analysed; processes frame m - Lt/2. */
static int wrap_slot(int x, int n) { if (x < 0) x += n; if (x >= n) x -= n; return x; }   /* x is within [-n, 2n) */

static void process_frame(vbass_t *v, int m, int slot_m) {
    const int Lt = v->Lt, Lf = v->Lf;
    const int mp = m - Lt / 2;
    if (mp < 0) return;
    const cpx *X = v->xspec + (size_t)wrap_slot(slot_m - Lt / 2, Lt) * VB_BINS;

    float Xs[VB_BINS], Xt[VB_BINS], tmp[128];
    int m_lo = mp - Lt / 2 + 1, m_hi = mp + Lt / 2;
    if (m_lo < 0) { m_lo = 0; }
    if (m_hi > m) { m_hi = m; }
    for (int k = 0; k < VB_BINS; k++) {
        int c = 0;
        for (int mm = m_lo; mm <= m_hi; mm++) tmp[c++] = v->xmag[(size_t)wrap_slot(slot_m - (m - mm), Lt) * VB_BINS + k];
        Xs[k] = median_small(tmp, c);
    }
    const float *mag = v->xmag + (size_t)wrap_slot(slot_m - Lt / 2, Lt) * VB_BINS;
    for (int k = 0; k < VB_BINS; k++) {
        int k_lo = k - Lf / 2 + 1, k_hi = k + Lf / 2; if (k_lo < 0) k_lo = 0; if (k_hi > VB_BINS - 1) k_hi = VB_BINS - 1;
        int c = 0; for (int kk = k_lo; kk <= k_hi; kk++) tmp[c++] = mag[kk];
        Xt[k] = median_small(tmp, c);
    }

    cpx S[VB_BINS], T[VB_BINS], Nn[VB_BINS];
    for (int k = 0; k < VB_BINS; k++) {
        float s2 = Xs[k] * Xs[k], t2 = Xt[k] * Xt[k], den = s2 + t2;
        float Rs = den > 1e-20f ? s2 / den : 0.5f, Rt = 1.0f - Rs;
        float Rn = 1.0f - sqrtf(fabsf(Rs - Rt));
        S[k] = cscale(X[k], Rs - 0.5f * Rn);
        T[k] = cscale(X[k], Rt - 0.5f * Rn);
        Nn[k] = cscale(X[k], Rn);
    }
    tonal_enhance(v, S);

    long long start = (long long)mp * VB_HOP;
    ola_add(v, 0, S, start); ola_add(v, 1, T, start); ola_add(v, 2, Nn, start);

    /* samples [start, start+HOP) are now final: run them through the downstream chain */
    for (int i = 0; i < VB_HOP; i++) {
        long long idx = start + i; int r = (int)(idx & 1023);
        float s = v->ola[0][r], t = v->ola[1][r], n = v->ola[2][r];
        v->ola[0][r] = v->ola[1][r] = v->ola[2][r] = 0;

        float sn = delay_push(&v->d_sn, fir_push(&v->hp_final, s + n));
        float a = delay_push(&v->d_a, fir_push(&v->hp_t, t));
        float lp = fir_push(&v->lp_t, t);
        /* NLD: half-wave rectifier + fuzz exponential on a level-normalised signal */
        float ae = fabsf(lp);
        v->nld_env = ae > v->nld_env ? ae : v->nld_env * 0.998f;
        float en = v->nld_env > 1e-4f ? v->nld_env : 1e-4f, u = lp / en;
        float nl = (u > 0 ? u : 0.0f) + (u >= 0 ? 1.0f : -1.0f) * (1.0f - expf(-fabsf(u)));
        float b = fir_push(&v->bp, nl * en);
        float g = powf(10.0f, v->p.transient_gain_db / 20.0f);
        float q = sn + a + g * b;
        long long jr = idx - VB_PREFILL;
        if (jr >= 0) { v->qring[jr & v->qmask] = q; v->qcount = jr + 1; }
    }
}

static void analyse_frame(vbass_t *v) {
    cpx a[VB_N];
    int base = (int)(v->dcount & (VB_N - 1));        /* oldest sample in the circular input buffer */
    for (int n = 0; n < VB_N; n++) { a[n].re = v->inbuf[(base + n) & (VB_N - 1)] * v->win[n]; a[n].im = 0; }
    fft_run(&v->fft, a, 0);
    int m = v->frames_done, slot = v->fslot;
    cpx *X = v->xspec + (size_t)slot * VB_BINS; float *M = v->xmag + (size_t)slot * VB_BINS;
    for (int k = 0; k < VB_BINS; k++) { X[k] = a[k]; M[k] = sqrtf(cabs2(a[k])); }
    v->frames_done++;
    if (++v->fslot >= v->Lt) v->fslot = 0;
    process_frame(v, m, slot);
}

static void feed_decimated(vbass_t *v, float x) {
    v->inbuf[v->dcount & (VB_N - 1)] = x;
    v->dcount++;
    if (v->dcount >= VB_N && ((v->dcount - VB_N) & (VB_HOP - 1)) == 0) analyse_frame(v);
}

/* ---------- create / destroy ---------- */

/* high-pass, low-pass and band-pass (fc..4 fc) taps for the given fc, each ord + 1 long */
static void design_fc_taps(const vbass_t *v, float fc, float *hp, float *lp, float *bp) {
    const int t = v->ord + 1;
    float *lp4 = (float *)calloc((size_t)t, sizeof(float));
    if (!lp4) { for (int i = 0; i < t; i++) { hp[i] = 0; lp[i] = 0; bp[i] = 0; } hp[t / 2] = 1.0f; return; }
    fir_lowpass_win(lp, t, fc / v->fsd, v->cheb);
    fir_lowpass_win(lp4, t, 4.0 * fc / v->fsd, v->cheb);
    for (int i = 0; i < t; i++) { hp[i] = -lp[i]; bp[i] = lp4[i] - lp[i]; }
    hp[t / 2] += 1.0f;
    free(lp4);
}

void vbass_destroy(vbass_t *v) {
    if (!v) return;
    free(v->xring); free(v->lring); free(v->cheb); free(v->dech); free(v->dbuf); free(v->xspec); free(v->xmag); free(v->qring);
    fir_free(&v->hp_final); fir_free(&v->hp_t); fir_free(&v->lp_t); fir_free(&v->bp);
    delay_free(&v->d_sn); delay_free(&v->d_a);
    free(v);
}

vbass_t *vbass_create(unsigned sample_rate, const vbass_params_t *params) {
    if (sample_rate < 8000 || sample_rate > 384000) return NULL;
    vbass_params_t p = params ? *params : vbass_default_params();
    p.fc = clampf(p.fc, 60.0f, 250.0f);
    p.fir_order = clampi(p.fir_order, 64, 1000) & ~1;
    p.median_time = clampi(p.median_time, 2, 64) & ~1;
    p.median_freq = clampi(p.median_freq, 2, 64) & ~1;
    sanitize_live(&p);

    vbass_t *v = (vbass_t *)calloc(1, sizeof(*v));
    if (!v) return NULL;
    v->p = p; v->fs = sample_rate;
    v->D = (int)lroundf(sample_rate / 4096.0f); if (v->D < 1) v->D = 1;
    v->fsd = (float)sample_rate / v->D;
    v->ord = p.fir_order; v->Lt = p.median_time; v->Lf = p.median_freq;

    /* decimation / interpolation filter: cutoff 0.45 fsd, transition 0.1 fsd, 80 dB */
    double cut = 0.45 * v->fsd / sample_rate, tw = 0.1 * v->fsd / sample_rate;
    int taps = (int)ceil((80.0 - 8.0) / (2.285 * 2.0 * PI_D * tw)) | 1;
    if (taps < 3) { taps = 3; }
    if (taps > 2047) { taps = 2047; }
    if (v->D == 1) taps = 3;   /* no decimation needed: pass-through low-pass of 0.45*fsd isn't applicable */
    v->Nh = taps; v->G = taps / 2;
    v->dech = (float *)calloc((size_t)taps, sizeof(float));
    v->dbuf = (float *)calloc((size_t)taps * 2, sizeof(float));
    if (!v->dech || !v->dbuf) goto fail;
    if (v->D == 1) { v->dech[0] = 0; v->dech[1] = 1; v->dech[2] = 0; }
    else fir_lowpass_kaiser(v->dech, taps, cut, 7.857);

    /* latency */
    size_t ldec = VB_N + (size_t)VB_HOP * (v->Lt / 2 + 2);
    v->latency = (size_t)2 * v->G + (size_t)v->ord * v->D + (size_t)v->D * ldec;
    int rs = next_pow2(v->latency + (size_t)v->G + 4096);
    v->fmask = rs - 1;
    v->xring = (float *)calloc((size_t)rs, sizeof(float)); v->lring = (float *)calloc((size_t)rs, sizeof(float));
    v->xspec = (cpx *)calloc((size_t)v->Lt * VB_BINS, sizeof(cpx)); v->xmag = (float *)calloc((size_t)v->Lt * VB_BINS, sizeof(float));
    v->qmask = 8191; v->qring = (float *)calloc(8192, sizeof(float));
    if (!v->xring || !v->lring || !v->xspec || !v->xmag || !v->qring) goto fail;

    /* STFT tables */
    fft_init(&v->fft);
    for (int n = 0; n < VB_N; n++) v->win[n] = (float)(0.5 - 0.5 * cos(2.0 * PI_D * n / VB_N));
    int nk = 2 * VB_KERNEL_SPAN * VB_KERNEL_RES;
    for (int i = 0; i <= nk; i++) {
        double d = (double)i / VB_KERNEL_RES - VB_KERNEL_SPAN, re = 0, im = 0;
        for (int n = 0; n < VB_N; n++) { double a = -2.0 * PI_D * d * n / VB_N; re += v->win[n] * cos(a); im += v->win[n] * sin(a); }
        v->kernel[i].re = (float)re; v->kernel[i].im = (float)im;
    }
    { int nb = (int)floorf(bark_of(v->fsd * 0.5f)); if (nb < 2) nb = 2; if (nb > VB_MAXBARK) nb = VB_MAXBARK; v->nbark = nb; }

    /* fc filters at the decimated rate (Chebyshev window, order `ord`; the window does not depend on fc) */
    {
        int t = v->ord + 1;
        double *wd = (double *)calloc((size_t)t, sizeof(double));
        v->cheb = (float *)calloc((size_t)t, sizeof(float));
        float *tap = (float *)calloc((size_t)t * 3, sizeof(float));
        if (!wd || !v->cheb || !tap) { free(wd); free(tap); goto fail; }
        chebwin(wd, t, 80.0);
        for (int i = 0; i < t; i++) v->cheb[i] = (float)wd[i];
        free(wd);
        design_fc_taps(v, p.fc, tap, tap + t, tap + 2 * t);
        int bad = fir_init(&v->hp_final, tap, t) | fir_init(&v->hp_t, tap, t) | fir_init(&v->lp_t, tap + t, t) | fir_init(&v->bp, tap + 2 * t, t);
        bad |= delay_init(&v->d_sn, v->ord / 2) | delay_init(&v->d_a, v->ord / 2);
        free(tap);
        if (bad) goto fail;
    }

    /* zero pre-fill so that the first STFT frame ends at the first real sample */
    for (int i = 0; i < VB_PREFILL; i++) feed_decimated(v, 0.0f);
    return v;
fail:
    vbass_destroy(v);
    return NULL;
}

void vbass_set_params(vbass_t *v, const vbass_params_t *params) {
    if (!v || !params) return;
    vbass_params_t p = v->p;
    p.harmonics = params->harmonics; p.transient_gain_db = params->transient_gain_db; p.harmonic_gain_db = params->harmonic_gain_db;
    p.alpha_low_db_oct = params->alpha_low_db_oct; p.alpha_high_db_oct = params->alpha_high_db_oct;
    p.peak_threshold_db = params->peak_threshold_db; p.tau = params->tau;
    sanitize_live(&p);
    v->p = p;
}

void vbass_set_fc(vbass_t *v, float fc) {
    if (!v) return;
    fc = clampf(fc, 60.0f, 250.0f);
    if (fc == v->p.fc) return;
    const int t = v->ord + 1;
    float *tap = (float *)calloc((size_t)t * 3, sizeof(float));
    if (!tap) return;
    design_fc_taps(v, fc, tap, tap + t, tap + 2 * t);
    memcpy(v->hp_final.h, tap, sizeof(float) * (size_t)t);
    memcpy(v->hp_t.h, tap, sizeof(float) * (size_t)t);
    memcpy(v->lp_t.h, tap + t, sizeof(float) * (size_t)t);
    memcpy(v->bp.h, tap + 2 * t, sizeof(float) * (size_t)t);
    free(tap);
    v->p.fc = fc;
}

size_t vbass_latency_samples(const vbass_t *v) { return v ? v->latency : 0; }
unsigned long vbass_underruns(const vbass_t *v) { return v ? v->underruns : 0; }

/* ---------- processing ---------- */

/* Zero-stuffed Q (Q[j] sits at j*D) filtered by D*h, evaluated at the full-rate index
 * n = m + 2G + ord*D. The first and last Q index and the filter offset follow from two counters
 * that are advanced once per output sample, so no integer division is needed:
 *   jlo = ord + ceil(m / D), offset of the first tap = 2G - (D - 1) + ((m + D - 1) mod D). */
static inline float interp_at(vbass_t *v) {
    const int D = v->D;
    long long j = (long long)v->ord + v->ceilcnt;
    int off = 2 * v->G - (D - 1) + v->lphase;
    float acc = 0;
    for (; off >= 0; off -= D, j++) {
        if (j >= v->qcount) { v->underruns++; break; }
        acc += v->qring[j & v->qmask] * v->dech[off];
    }
    return acc * (float)D;
}

void vbass_process(vbass_t *v, const float *in, float *out, size_t n) {
    const int Nh = v->Nh, D = v->D;
    for (size_t s = 0; s < n; s++) {
        float x = in[s];
        long long T = v->nin++;
        v->xring[T & v->fmask] = x;
        /* decimation filter output (low band, delayed by G) */
        int pos = v->dpos + 1; if (pos >= Nh) pos = 0; v->dpos = pos;
        v->dbuf[pos] = x; v->dbuf[pos + Nh] = x;
        const float *b = v->dbuf + pos + Nh;
        float L = 0; for (int i = 0; i < Nh; i++) L += v->dech[i] * b[-i];
        v->lring[T & v->fmask] = L;
        if (v->dphase == 0) feed_decimated(v, L);
        if (++v->dphase >= D) v->dphase = 0;

        float y = 0;
        if (!v->started && T >= (long long)v->latency) { v->started = 1; v->mcur = 0; v->lphase = D - 1; v->ceilcnt = 0; }
        if (v->started) {
            const long long m = v->mcur;
            y = v->xring[m & v->fmask] - v->lring[(m + v->G) & v->fmask] + interp_at(v);
            v->mcur++;
            if (++v->lphase >= D) { v->lphase = 0; v->ceilcnt++; }
        }
        out[s] = y;
    }
}

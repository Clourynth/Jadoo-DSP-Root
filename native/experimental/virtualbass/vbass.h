/*
 * vbass - hybrid virtual bass (psychoacoustic bass) for small loudspeakers.
 *
 * Stand-alone C implementation of the method described in
 *   E. Moliner, J. Rämö, V. Välimäki, "Virtual Bass System with Fuzzy
 *   Separation of Tones and Transients", DAFx-20, 2020.
 * written from the paper only. It contains no code from that paper's
 * authors, and none from JadOO DSP or the JadOO native engine.
 *
 * License: GPL-3.0-or-later (see repository LICENSE).
 *
 * Mono, float, any block size. Use one instance per channel, or feed it a
 * mono down-mix. The output is the complete signal: the part below `fc`
 * is removed and replaced by the processed bass (harmonics of the bass,
 * above `fc`), the rest of the spectrum passes through unchanged.
 * The output is delayed by vbass_latency_samples().
 */
#ifndef VBASS_H
#define VBASS_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct vbass vbass_t;

typedef struct {
    /* Fixed at creation (changing them needs vbass_create again) */
    float fc;               /* lowest frequency the speaker reproduces, Hz (60..250). Paper: 100-200 */
    int   fir_order;        /* order of the fc filters, even (paper: 500) */
    int   median_time;      /* Lt, median length over time in frames, even (not given in paper) */
    int   median_freq;      /* Lf, median length over frequency in bins, even (not given in paper) */

    /* Can be changed while running (vbass_set_params) */
    int   harmonics;        /* K, number of harmonics generated/enhanced (1..6) */
    float transient_gain_db;/* g, gain of the transient path (paper: 8..12 dB) */
    float harmonic_gain_db; /* extra gain on the weighted tonal harmonics (paper: tuned by ear) */
    float alpha_low_db_oct; /* lower limit of the harmonic weights (paper: 10 dB/oct) */
    float alpha_high_db_oct;/* upper limit of the harmonic weights (paper: 3 dB/oct) */
    float peak_threshold_db;/* peak detection threshold below the strongest peak (paper: tuned) */
    float tau;              /* harmonic detection tolerance (paper: 0.05) */
} vbass_params_t;

/* Defaults: values from the paper where it gives them, otherwise chosen by the author. */
vbass_params_t vbass_default_params(void);

/* Returns NULL on bad arguments or allocation failure. Allocates; not real-time safe. */
vbass_t *vbass_create(unsigned sample_rate, const vbass_params_t *params);
void     vbass_destroy(vbass_t *v);

/* Updates the live parameters only (fixed ones in `params` are ignored). */
void vbass_set_params(vbass_t *v, const vbass_params_t *params);

/* Changes fc while running: redesigns the four fc filters (a little allocation, a few ms) and swaps
 * their taps. A short transient may be audible at the instant of the change. */
void vbass_set_fc(vbass_t *v, float fc);

/* in and out may be the same buffer. No allocation. */
void vbass_process(vbass_t *v, const float *in, float *out, size_t n);

/* Delay of the output relative to the input, in samples at the input rate. */
size_t vbass_latency_samples(const vbass_t *v);

/* Number of output samples that were produced before the processed signal was ready
 * (should stay 0; non-zero means the latency estimate is too small). */
unsigned long vbass_underruns(const vbass_t *v);

#ifdef __cplusplus
}
#endif
#endif

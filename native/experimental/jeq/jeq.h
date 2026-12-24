/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * 15-band zero-latency equalizer (EXPERIMENTAL, not part of the original JadOO DSP).
 * It follows the METHOD of JamesDSP's multimodal equalizer (same band frequencies, same curve
 * interpolation, same shelf-cascade and minimum-phase FIR designs) but is an independent
 * implementation; no JamesDSP code is copied. The output limiter follows JamesDSP's behaviour
 * (instant attack, exponential release, stereo linked). The "boost only" limiter is our own.
 */
#ifndef JADOO_JEQ_H
#define JADOO_JEQ_H

#define JEQ_BANDS 15
#define JEQ_FIELDS 23 /* number of floats in the parameter table */

typedef struct jeq jeq_t;

/* Table: enabled, mode (0 = FIR minimum phase, 1..5 = IIR order 4..12), interpolation (FIR: 0 PCHIP,
 * 1 makima), boost-only limiter, output limiter, threshold dB, release ms, post gain dB, 15 gains dB. */
jeq_t *jeq_create(float sample_rate);  /* allocates everything (about 0.5 MB) */
void jeq_destroy(jeq_t *q);
void jeq_set_params(jeq_t *q, const float table[JEQ_FIELDS]); /* designs the filters; call it on the thread that processes (about 3-6 ms for FIR) */
float jeq_sample_rate(const jeq_t *q);

/* Audio thread. buf holds interleaved frames with 1 or 2 channels (other counts are left alone). */
void jeq_reset(jeq_t *q);
void jeq_process(jeq_t *q, float *buf, unsigned frames, int channels); /* equalizer (+ boost-only limiter) */
void jeq_output(jeq_t *q, float *buf, unsigned frames, int channels);  /* post gain + output limiter */

/* The design curve in dB at f Hz (exposed for the tests). */
float jeq_curve_db(const float gains[JEQ_BANDS], int interpolation, float f);
#endif

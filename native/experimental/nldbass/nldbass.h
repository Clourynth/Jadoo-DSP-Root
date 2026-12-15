/* SPDX-License-Identifier: MIT
 *
 * Low-latency psychoacoustic bass (EXPERIMENTAL, not part of the original JadOO DSP).
 * A C port of "bankstown" by James Calligeros (MIT, https://github.com/chadmed/bankstown):
 * band-pass -> saturation -> high-pass -> low-pass, added on top of the unchanged input.
 * Sample by sample with biquads only, so it adds no latency apart from filter phase.
 */
#ifndef JADOO_NLDBASS_H
#define JADOO_NLDBASS_H

#ifdef __cplusplus
extern "C" {
#endif

#define NLDBASS_MAX_CH 8

typedef struct
{
    float floor_hz;  /* 10..250, default 20: harmonics source band, low edge */
    float ceil_hz;   /* 10..250, default 200: source band high edge (also sets the 3x output low-pass) */
    float final_hp;  /* 10..250, default 200: high-pass applied to the harmonics */
    float amount;    /* 0..15, default 1: level of the harmonics */
    float sat_second;/* 0..15, default 1: drive of the asymmetric (2nd harmonic) stage */
    float sat_third; /* 0..15, default 1: drive of the symmetric (3rd harmonic) stage */
    float blend;     /* 0..1, default 0.5: 1 = only symmetric stage, 0 = only asymmetric stage */
    float ceiling;   /* 0 = off (default). Otherwise a soft limiter on the final sum (dry + harmonics):
                        untouched below 0.9 * ceiling, smoothly held under ceiling above it. Not in bankstown. */
    float dry_hp_hz;    /* 0 = off (default), else 10..250: high-pass on the original (dry) signal added to the output.
                           The harmonics are still made from the unfiltered input. Not in bankstown. */
    float lv_target_db; /* -90..0, default -30: bass level (RMS, dBFS, as seen by the effect) the leveler aims for */
    float lv_max_db;    /* 0..24, default 0 = leveler off: largest boost it may apply; it only boosts, never cuts */
    float dyn_on;       /* 0 = off (default). Nonzero (needs ceiling > 0): the amount is limited by the MEASURED peaks of the signal
                           instead of being trusted as set: harmonics may only fill what is left under the ceiling. Not in bankstown. */
    float dyn_margin_db;/* 0..12, default 3: how far below the ceiling the sum of dry peak and harmonics is kept in dynamic mode */
} nldbass_params_t;

typedef struct nldbass nldbass_t;

nldbass_params_t nldbass_default_params(void);
nldbass_t *nldbass_create(float sample_rate, int channels);
void nldbass_destroy(nldbass_t *b);
/* Safe to call between process calls; filter state is kept. */
void nldbass_set_params(nldbass_t *b, const nldbass_params_t *p);
/* Interleaved, in place allowed. */
void nldbass_process(nldbass_t *b, const float *in, float *out, unsigned frames);
/* Same, but the frames are `stride` floats apart (stride >= channels): lets a mono instance work on one channel of an
 * interleaved stereo buffer (pass in + channel index). In-place is fine. */
void nldbass_process_stride(nldbass_t *b, const float *in, float *out, unsigned frames, unsigned stride);

#ifdef __cplusplus
}
#endif
#endif

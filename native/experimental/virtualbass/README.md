# vbass: hybrid virtual bass (stand-alone)

A stand-alone C implementation of a psychoacoustic ("virtual") bass system for small loudspeakers, written from
the paper

> E. Moliner, J. Rämö, V. Välimäki, *Virtual Bass System with Fuzzy Separation of Tones and Transients*,
> DAFx-20, 2020.

It is **not connected to JadOO DSP or to the native engine** and nothing in the repository calls it. The folder
exists so the algorithm can be reviewed, tested and later wired in separately. The code was written from the
paper; no code from its authors or from other projects was copied.

Files: `vbass.h` (API), `vbass.c` (implementation), `test_vbass.c` + `run_tests.sh` (host tests).

## What it does

Speakers in phones cannot reproduce the lowest bass. The method removes everything below `fc` (the lowest
frequency the speaker plays well) and makes the brain "fill in" the missing fundamental by adding the harmonics
of the bass above `fc`.

1. The low band (below about 1.8 kHz) is decimated to about 4 kHz and analysed with a 512-point STFT (hop 64).
2. Median filters over time and over frequency split each frame into **tonal**, **transient** and **noise**
   parts with soft (fuzzy) masks. The three parts always add up to the input.
3. **Transients** go through a half-wave rectifier + exponential non-linearity, a band-pass (`fc` to `4 fc`) and
   a gain `g`.
4. **Tones** are processed in the frequency domain: the fundamental is found, existing harmonics are rescaled to
   a weight taken from the signal's own Bark-band spectral envelope (limited between two slopes, 10 and 3 dB per
   octave), and missing harmonics are generated phase-locked to the fundamental.
5. Noise is left alone. The processed bass replaces the low band, and the content below `fc` is removed.

## Using it

```c
vbass_params_t p = vbass_default_params();
p.fc = 120.0f;                       /* lowest frequency the speaker reproduces well */
vbass_t *v = vbass_create(48000, &p);
vbass_process(v, in, out, n);        /* mono, any block size; one instance per channel */
vbass_destroy(v);
```

Parameters that can change while running (`vbass_set_params`): `harmonics` (K), `transient_gain_db`,
`harmonic_gain_db`, `alpha_low_db_oct`, `alpha_high_db_oct`, `peak_threshold_db`, `tau`. `fc`, `fir_order`,
`median_time` and `median_freq` are fixed at creation. The paper says K, the alphas, the transient gain, the
peak threshold and the harmonic gain were tuned by ear for each test signal, so these are the parameters to
expose as sliders.

## Measured (host tests, `sh run_tests.sh`)

All 100023 checks pass (also under AddressSanitizer and UBSan). Both the arm64 and arm builds compile.

| Test | Result |
|---|---|
| STFT / overlap-add reconstruction | max error 1.8e-7 |
| Fuzzy masks | S + T + N equals the input, masks never negative |
| Chebyshev window | matches `scipy.signal.windows.chebwin` to 7e-13 |
| Non-bass content (600 Hz + 5 kHz), 44.1 / 48 / 96 kHz | error −49 to −53 dB against the delayed input |
| Bass note, f0 = 55 Hz, fc = 120 Hz | fundamental −94 dB, harmonics 3 to 5 about +3 dB, 2nd harmonic (below `fc`) removed |
| Missing 3rd harmonic of a 70 Hz note | 210 Hz generated from nothing (−21.6 dB, input was −210 dB) |
| Kick drum bursts | content below 90 Hz −34 dB, 250 to 500 Hz +9.7 dB, peak 0.40 |
| Block size 1 / 480 / 4096 | bit-identical output |
| Live parameter changes | no NaN, no overshoot |
| CPU | 10 s of mono audio in 0.3 s on an x86 host, plain `-O2` (3%); not measured on a phone |

## Limits and things to know

- **Latency is large: about 420 ms** (about 20000 samples at 48 kHz, reported by `vbass_latency_samples`). It
  comes from the paper's design: a 512-sample frame at 4 kHz, a median over time (`Lt`), and 500-tap filters.
  That is fine for music playback, but audio and video will be out of sync unless the player compensates for it.
  A smaller `median_time` and `fir_order` lower it, at the cost of quality that has not been measured.
- **Nobody has listened to it.** The tests show it behaves as designed; they cannot say whether it sounds good.
  The default parameters are the paper's values where it gives them and guesses otherwise.
- The paper reports 11 valid listeners and parameters tuned by hand per signal, so no single set of values is
  known to work for all music.
- The system follows **one fundamental per frame**. Several notes at once are handled only through that one.
- Mono only. Use one instance per channel, or a down-mix.

## Where this differs from the paper (the paper leaves these open or gives only a plot)

| Item | Here |
|---|---|
| Non-linearity | Half-wave rectifier plus `sign(u)(1 − exp(−|u|))` on a level-normalised signal (the paper shows HWR-FEXP1 only as a plot) |
| Median lengths `Lt`, `Lf` | 16 frames and 24 bins (not given) |
| Fuzzy masks, peak detection, Bark weights | As in the paper's equations; the Bark envelope is interpolated in dB with cubic (Catmull-Rom) interpolation |
| Peak threshold | 40 dB below the strongest peak (not given) |
| Harmonic generation | Instead of shifting the fundamental's spectral region with a Lagrange fractional-delay filter, each generated harmonic is built directly in the STFT domain from the Hann-window kernel, with phase `k` times the fundamental's measured phase |
| Downsampling | By the nearest integer factor, so the internal rate is `fs / round(fs / 4096)` (4000 Hz at 48 kHz) |
| Final mix | Output is `x − lowband + processed bass`, with the processed bass high-passed at `fc` |
| Noise path | Added back unprocessed (the paper does not say how) |
| Transient-branch filters | Chebyshev-window FIRs of order 500 for LP/HP, the same order for the band-pass |
| Harmonic gain | Extra user gain on the weighted harmonics (the paper tuned this by ear) |

## Patents and credits

Some virtual-bass variants are patented, and this repository has not checked whether the method or its variants
are covered. Check that before shipping it in a product.

Credit: E. Moliner, J. Rämö and V. Välimäki (Aalto University) for the method; the folder's code is
GPL-3.0-or-later like the rest of the repository.

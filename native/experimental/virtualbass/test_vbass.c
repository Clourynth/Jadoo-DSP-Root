/* Host tests for vbass. Build: sh run_tests.sh */
#include "vbass.c"
#include <stdio.h>
#include <time.h>

static int fails = 0, checks = 0;
#define CHECK(cond, ...) do { checks++; if (!(cond)) { fails++; printf("  FAIL: "); printf(__VA_ARGS__); printf("\n"); } } while (0)

static unsigned rng_state = 12345;
static float frand(void) { rng_state = rng_state * 1664525u + 1013904223u; return ((rng_state >> 8) & 0xFFFF) / 32768.0f - 1.0f; }

/* magnitude (peak amplitude) of a sinusoid at f in x[a..b), Hann windowed Goertzel-like DFT */
static double amp_at(const float *x, size_t a, size_t b, double f, double fs) {
    double re = 0, im = 0, ws = 0; size_t n = b - a;
    for (size_t i = 0; i < n; i++) {
        double w = 0.5 - 0.5 * cos(2.0 * PI_D * i / n), ph = 2.0 * PI_D * f * (double)(a + i) / fs;
        re += w * x[a + i] * cos(ph); im -= w * x[a + i] * sin(ph); ws += w;
    }
    return 2.0 * sqrt(re * re + im * im) / ws;
}
static double db(double x) { return 20.0 * log10(x + 1e-12); }
static double rms(const float *x, size_t a, size_t b) { double s = 0; for (size_t i = a; i < b; i++) s += (double)x[i] * x[i]; return sqrt(s / (double)(b - a)); }

static void fir_lowpass_cheb(float *h, int taps, double cutoff) {
    double *wd = (double *)calloc((size_t)taps, sizeof(double)); float *w = (float *)calloc((size_t)taps, sizeof(float));
    chebwin(wd, taps, 80.0); for (int i = 0; i < taps; i++) w[i] = (float)wd[i];
    fir_lowpass_win(h, taps, cutoff, w); free(wd); free(w);
}

static float *run(unsigned fs, const vbass_params_t *p, const float *x, size_t n, size_t chunk, vbass_t **keep) {
    vbass_t *v = vbass_create(fs, p);
    float *y = (float *)malloc(n * sizeof(float));
    for (size_t i = 0; i < n; i += chunk) { size_t c = n - i < chunk ? n - i : chunk; vbass_process(v, x + i, y + i, c); }
    if (keep) *keep = v; else vbass_destroy(v);
    return y;
}

static void test_window_dump(void) {
    printf("[chebwin dump]\n");
    double w[501]; chebwin(w, 501, 80.0);
    FILE *f = fopen("chebwin_c.txt", "w"); for (int i = 0; i < 501; i++) fprintf(f, "%.12f\n", w[i]); fclose(f);
}

static void test_stft_identity(void) {
    printf("[STFT / overlap-add identity]\n");
    vbass_t *v = vbass_create(48000, NULL);
    const int total = 6000; float *x = (float *)malloc(total * sizeof(float)); for (int i = 0; i < total; i++) x[i] = frand();
    memset(v->ola, 0, sizeof(v->ola));
    double maxerr = 0; int checked = 0;
    for (int m = 0; 64 * m + VB_N <= total; m++) {
        cpx a[VB_N]; for (int n = 0; n < VB_N; n++) { a[n].re = x[64 * m + n] * v->win[n]; a[n].im = 0; }
        fft_run(&v->fft, a, 0);
        ola_add(v, 0, a, 64LL * m);
        {   /* samples [64m, 64m+64) are covered by frames m-7..m, so they are final now */
            long long st = 64LL * m;
            for (int i = 0; i < 64; i++) {
                int r = (int)((st + i) & 1023);
                if (m >= 7) { double e = fabs(v->ola[0][r] - x[st + i]); if (e > maxerr) maxerr = e; checked++; }
                v->ola[0][r] = 0;
            }
        }
    }
    printf("  max reconstruction error %.2e over %d samples\n", maxerr, checked);
    CHECK(maxerr < 1e-5, "OLA reconstruction error %.2e", maxerr);
    free(x); vbass_destroy(v);
}

static void test_masks_sum(void) {
    printf("[fuzzy masks sum to the input]\n");
    double maxe = 0;
    for (int i = 0; i < 100000; i++) {
        float a = fabsf(frand()) + 1e-3f, b = fabsf(frand()) + 1e-3f;
        float s2 = a * a, t2 = b * b, Rs = s2 / (s2 + t2), Rt = 1 - Rs, Rn = 1 - sqrtf(fabsf(Rs - Rt));
        float sum = (Rs - 0.5f * Rn) + (Rt - 0.5f * Rn) + Rn; double e = fabs(sum - 1.0); if (e > maxe) maxe = e;
        CHECK(Rs - 0.5f * Rn >= -1e-6f && Rt - 0.5f * Rn >= -1e-6f, "negative mask");
        if (fails) break;
    }
    printf("  max |S+T+N-1| = %.2e\n", maxe);
    CHECK(maxe < 1e-6, "masks do not sum to 1");
}

static void test_passthrough(unsigned fs) {
    printf("[pass-through of non-bass content, fs=%u]\n", fs);
    vbass_params_t p = vbass_default_params();
    size_t n = (size_t)fs * 5; float *x = (float *)malloc(n * 4);
    for (size_t i = 0; i < n; i++) x[i] = 0.3f * sinf(2 * (float)PI_D * 600.0f * i / fs) + 0.2f * sinf(2 * (float)PI_D * 5000.0f * i / fs) + 0.02f * frand();
    vbass_t *v; float *y = run(fs, &p, x, n, 480, &v);
    size_t lat = vbass_latency_samples(v);
    double e = 0, r = 0; size_t a = lat + fs, b = n;
    for (size_t i = a; i < b; i++) { double d = y[i] - x[i - lat]; e += d * d; r += (double)x[i - lat] * x[i - lat]; }
    double edb = 10 * log10(e / r);
    printf("  latency %zu samples (%.0f ms), error vs delayed input %.1f dB, underruns %lu\n", lat, 1000.0 * lat / fs, edb, vbass_underruns(v));
    CHECK(edb < -30.0, "pass-through error %.1f dB", edb);
    CHECK(vbass_underruns(v) == 0, "underruns");
    for (size_t i = 0; i < n; i++) if (!isfinite(y[i])) { CHECK(0, "non-finite output"); break; }
    vbass_destroy(v); free(x); free(y);
}

static void test_bass_tone(void) {
    printf("[harmonic bass tone: f0 = 55 Hz, fc = 120 Hz]\n");
    const unsigned fs = 48000; vbass_params_t p = vbass_default_params();
    size_t n = (size_t)fs * 8; float *x = (float *)malloc(n * 4);
    for (size_t i = 0; i < n; i++) { double s = 0; for (int k = 1; k <= 20; k++) s += sin(2 * PI_D * 55.0 * k * i / fs + 0.3 * k * k) / k; x[i] = (float)(0.25 * s); }
    vbass_t *v; float *y = run(fs, &p, x, n, 512, &v);
    size_t lat = vbass_latency_samples(v), a = lat + 3 * fs, b = a + 2 * fs;
    printf("  freq   input[dB]  output[dB]\n");
    double in55 = db(amp_at(x, a - lat, b - lat, 55, fs)), out55 = db(amp_at(y, a, b, 55, fs));
    for (int k = 1; k <= 6; k++) printf("  %4d   %8.1f   %8.1f\n", 55 * k, db(amp_at(x, a - lat, b - lat, 55.0 * k, fs)), db(amp_at(y, a, b, 55.0 * k, fs)));
    CHECK(out55 < in55 - 25.0, "fundamental not removed (%.1f -> %.1f dB)", in55, out55);
    double hin = 0, hout = 0; for (int k = 3; k <= 5; k++) { hin += amp_at(x, a - lat, b - lat, 55.0 * k, fs); hout += amp_at(y, a, b, 55.0 * k, fs); }
    printf("  mean amplitude of harmonics 3..5: %.4f -> %.4f\n", hin / 3, hout / 3);
    CHECK(hout > 0.2 * hin, "harmonics 3..5 lost");
    CHECK(vbass_underruns(v) == 0, "underruns");
    vbass_destroy(v); free(x); free(y);
}

static void test_missing_fundamental(void) {
    printf("[harmonics generated when missing: 60 Hz sine + 4 harmonic-rich notes is not enough; use a note with a weak 3rd]\n");
    const unsigned fs = 48000; vbass_params_t p = vbass_default_params(); p.harmonics = 3;
    size_t n = (size_t)fs * 8; float *x = (float *)malloc(n * 4);
    /* f0 = 70 Hz, harmonics 1,2 strong, 3 absent, 4..10 present: harmonic 3 (210 Hz) must be generated */
    for (size_t i = 0; i < n; i++) { double s = 0; for (int k = 1; k <= 12; k++) { if (k == 3) continue; s += sin(2 * PI_D * 70.0 * k * i / fs) / k; } x[i] = (float)(0.25 * s); }
    vbass_t *v; float *y = run(fs, &p, x, n, 480, &v);
    size_t lat = vbass_latency_samples(v), a = lat + 3 * fs, b = a + 2 * fs;
    double in3 = db(amp_at(x, a - lat, b - lat, 210, fs)), out3 = db(amp_at(y, a, b, 210, fs));
    printf("  210 Hz: input %.1f dB, output %.1f dB (generated harmonic)\n", in3, out3);
    CHECK(out3 > in3 + 20.0, "missing harmonic was not generated");
    vbass_destroy(v); free(x); free(y);
}

static void test_transients(void) {
    printf("[kick drum transients]\n");
    const unsigned fs = 48000; vbass_params_t p = vbass_default_params();
    size_t n = (size_t)fs * 6; float *x = (float *)calloc(n, 4);
    for (size_t t0 = fs / 2; t0 + fs / 4 < n; t0 += fs / 2)
        for (size_t i = 0; i < fs / 4; i++) x[t0 + i] += 0.6f * expf(-(float)i / (0.04f * fs)) * sinf(2 * (float)PI_D * (50.0f + 40.0f * expf(-(float)i / (0.02f * fs))) * i / fs);
    for (size_t i = 0; i < n; i++) x[i] += 0.01f * frand();
    vbass_t *v; float *y = run(fs, &p, x, n, 480, &v);
    size_t lat = vbass_latency_samples(v), a = lat + fs, b = n;
    double peak = 0; for (size_t i = a; i < b; i++) { if (!isfinite(y[i])) { CHECK(0, "non-finite"); break; } if (fabs(y[i]) > peak) peak = fabs(y[i]); }
    /* energy of 120..480 Hz via a few tones is awkward for transients; compare broadband RMS above and below fc using FIRs */
    /* band energies: below 90 Hz, and 250..500 Hz (where the added harmonics should appear) */
    enum { FT = 2049 }; static float lp100[FT], lp250[FT], lp500[FT], bnd[FT];
    fir_lowpass_cheb(lp100, FT, 90.0 / fs); fir_lowpass_cheb(lp250, FT, 250.0 / fs); fir_lowpass_cheb(lp500, FT, 500.0 / fs);
    for (int i = 0; i < FT; i++) bnd[i] = lp500[i] - lp250[i];
    fir_t f1, f2, f3, f4; fir_init(&f1, lp100, FT); fir_init(&f2, lp100, FT); fir_init(&f3, bnd, FT); fir_init(&f4, bnd, FT);
    double elo_in = 0, elo_out = 0, emid_in = 0, emid_out = 0;
    for (size_t i = a; i < b; i++) {
        float xi = x[i - lat], yo = y[i];
        double l1 = fir_push(&f1, xi), l2 = fir_push(&f2, yo), m1 = fir_push(&f3, xi), m2 = fir_push(&f4, yo);
        elo_in += l1 * l1; elo_out += l2 * l2; emid_in += m1 * m1; emid_out += m2 * m2;
    }
    printf("  below 90 Hz: %.1f dB; 250..500 Hz: %+.1f dB; peak output %.3f\n", 10 * log10(elo_out / elo_in), 10 * log10(emid_out / emid_in), peak);
    CHECK(elo_out < 0.1 * elo_in, "sub-bass not removed");
    CHECK(emid_out > 2.0 * emid_in, "no bass added above the cutoff");
    CHECK(peak < 3.0, "output peak %.2f", peak);
    CHECK(vbass_underruns(v) == 0, "underruns");
    fir_free(&f1); fir_free(&f2); fir_free(&f3); fir_free(&f4);
    vbass_destroy(v); free(x); free(y);
}

static void test_chunking(void) {
    printf("[block-size invariance]\n");
    const unsigned fs = 44100; vbass_params_t p = vbass_default_params();
    size_t n = (size_t)fs * 4; float *x = (float *)malloc(n * 4);
    for (size_t i = 0; i < n; i++) { double s = 0; for (int k = 1; k <= 10; k++) s += sin(2 * PI_D * 65.0 * k * i / fs) / k; x[i] = (float)(0.25 * s) + 0.03f * frand() + ((i % 11025) < 300 ? 0.3f * frand() : 0); }
    float *y1 = run(fs, &p, x, n, 1, NULL), *y2 = run(fs, &p, x, n, 480, NULL), *y3 = run(fs, &p, x, n, 4096, NULL);
    CHECK(memcmp(y1, y2, n * 4) == 0 && memcmp(y2, y3, n * 4) == 0, "output depends on the block size");
    printf("  1 / 480 / 4096 sample blocks give %s output\n", (memcmp(y1, y2, n * 4) == 0 && memcmp(y2, y3, n * 4) == 0) ? "identical" : "DIFFERENT");
    free(x); free(y1); free(y2); free(y3);
}

static void test_live_params_and_rates(void) {
    printf("[live parameter changes, other sample rates]\n");
    const unsigned rates[] = { 44100, 48000, 96000 };
    for (int r = 0; r < 3; r++) {
        unsigned fs = rates[r]; vbass_params_t p = vbass_default_params();
        size_t n = (size_t)fs * 4; float *x = (float *)malloc(n * 4), *y = (float *)malloc(n * 4);
        for (size_t i = 0; i < n; i++) { double s = 0; for (int k = 1; k <= 10; k++) s += sin(2 * PI_D * 60.0 * k * i / fs) / k; x[i] = (float)(0.25 * s); }
        vbass_t *v = vbass_create(fs, &p);
        for (size_t i = 0; i < n; i += 512) {
            if (i == (size_t)fs) { p.harmonics = 5; p.transient_gain_db = 3; p.harmonic_gain_db = 6; vbass_set_params(v, &p); }
            if (i == (size_t)fs * 2) { p.harmonics = 1; p.alpha_low_db_oct = 20; vbass_set_params(v, &p); }
            vbass_process(v, x + i, y + i, (n - i < 512 ? n - i : 512));
        }
        int ok = 1; for (size_t i = 0; i < n; i++) if (!isfinite(y[i]) || fabsf(y[i]) > 4.0f) ok = 0;
        printf("  fs=%u: latency %zu samples (%.0f ms), underruns %lu, %s\n", fs, vbass_latency_samples(v), 1000.0 * vbass_latency_samples(v) / fs, vbass_underruns(v), ok ? "finite" : "BAD");
        CHECK(ok, "bad output at %u", fs); CHECK(vbass_underruns(v) == 0, "underruns at %u", fs);
        vbass_destroy(v); free(x); free(y);
    }
}

static void test_set_fc_live(void) {
    printf("[fc changed while running]\n");
    const unsigned fs = 48000; vbass_params_t p = vbass_default_params();
    size_t n = (size_t)fs * 12; float *x = (float *)malloc(n * 4), *y = (float *)malloc(n * 4);
    for (size_t i = 0; i < n; i++) { double s = 0; for (int k = 1; k <= 20; k++) s += sin(2 * PI_D * 55.0 * k * i / fs + 0.3 * k * k) / k; x[i] = (float)(0.25 * s); }
    vbass_t *v = vbass_create(fs, &p);
    for (size_t i = 0; i < n; i += 480) {
        if (i == (size_t)fs * 5) vbass_set_fc(v, 90.0f);
        vbass_process(v, x + i, y + i, (n - i < 480 ? n - i : 480));
    }
    size_t lat = vbass_latency_samples(v);
    int ok = 1; for (size_t i = 0; i < n; i++) if (!isfinite(y[i]) || fabsf(y[i]) > 4.0f) ok = 0;
    /* before: fc = 120 removes the 2nd harmonic (110 Hz); after: fc = 90 keeps it */
    size_t a1 = lat + 3 * fs, b1 = a1 + fs, a2 = lat + 9 * fs, b2 = a2 + fs;
    double h2_before = db(amp_at(y, a1, b1, 110, fs)), h2_after = db(amp_at(y, a2, b2, 110, fs)), f_after = db(amp_at(y, a2, b2, 55, fs));
    printf("  110 Hz: %.1f dB with fc=120, %.1f dB after switching to fc=90; 55 Hz after: %.1f dB; underruns %lu\n", h2_before, h2_after, f_after, vbass_underruns(v));
    CHECK(ok, "bad output after set_fc");
    CHECK(h2_after > h2_before + 15.0, "110 Hz harmonic not restored after lowering fc");
    CHECK(f_after < -40.0, "fundamental below the new fc not removed");
    CHECK(vbass_underruns(v) == 0, "underruns after set_fc");
    vbass_destroy(v); free(x); free(y);
}

static void test_speed(void) {
    printf("[CPU cost]\n");
    const unsigned fs = 48000; vbass_params_t p = vbass_default_params();
    size_t n = (size_t)fs * 10; float *x = (float *)malloc(n * 4);
    for (size_t i = 0; i < n; i++) { double s = 0; for (int k = 1; k <= 10; k++) s += sin(2 * PI_D * 60.0 * k * i / fs) / k; x[i] = (float)(0.25 * s) + 0.02f * frand(); }
    clock_t t0 = clock(); float *y = run(fs, &p, x, n, 480, NULL); double sec = (double)(clock() - t0) / CLOCKS_PER_SEC;
    printf("  10 s of mono audio in %.2f s CPU (%.1f%% of one core on this host)\n", sec, 10.0 * sec);
    free(x); free(y);
}

int main(void) {
    test_window_dump(); test_stft_identity(); test_masks_sum();
    test_passthrough(48000); test_passthrough(44100); test_passthrough(96000);
    test_bass_tone(); test_missing_fundamental(); test_transients(); test_chunking(); test_live_params_and_rates(); test_set_fc_live(); test_speed();
    printf("\n%d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}

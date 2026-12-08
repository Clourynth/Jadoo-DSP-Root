#!/usr/bin/env python3
"""Runs scenarios through the unmodified AOSP DPFrequency and through libjadoodsp, compares the output."""
import subprocess, numpy as np, os, sys
B = os.path.join(os.path.dirname(__file__), '..', '..', 'build', 'cmp')
fs = 48000
rng = np.random.default_rng(7)
def noise(sec, peak, lp=True):
    n = int(sec * fs)
    x = rng.standard_normal((n, 2)).astype(np.float32)
    if lp:  # band-limit
        k = np.ones(3) / 3
        x = np.stack([np.convolve(x[:, c], k, 'same') for c in range(2)], 1)
    x *= peak / np.abs(x).max()
    return x.astype(np.float32)
def sine_burst(sec):
    t = np.arange(int(sec * fs)) / fs
    env = 0.2 + 0.7 * (np.sin(2 * np.pi * 0.7 * t) > 0)
    x = (env * np.sin(2 * np.pi * 220 * t))[:, None].repeat(2, 1)
    return x.astype(np.float32)
FLAT = [0] * 15
NOMBC = []
LIMOFF = (0, 12, 90, 10)  # threshold, attack, release, ratio (threshold 0 dBFS = idle)
MB = [[90, 5, 65, 1, 0, 0, -90, 1, 0, 0], [300, 60, 180, 1.4, -16, 8, -85, 1, 0, 3], [20000, 5, 65, 1, 0, 0, -90, 1, 0, 0]]
POST = [1, 90, 0, 300, 2.5, 800, 0, 20000, 0]
OFF = [0] * 9
SC = {
 'identity':      (0, 0, FLAT, NOMBC, OFF, LIMOFF, noise(3, 0.4)),
 'pre+post gain': (-3, 4, FLAT, NOMBC, OFF, LIMOFF, noise(3, 0.3)),
 'eq shape':      (0, 0, [6,5,4,3,2,1,0,-1,-2,-3,-4,-5,-6,3,0], NOMBC, OFF, LIMOFF, noise(3, 0.3)),
 'mbc+posteq':    (0, 0, FLAT, MB, POST, LIMOFF, noise(3, 0.5)),
 'limiter':       (0, 0, FLAT, NOMBC, OFF, (-6, 12, 90, 10), sine_burst(4)),
 'limiter+eq':    (0, 0, [8]*4+[0]*11, NOMBC, OFF, (-3, 12, 90, 10), noise(3, 0.5)),
}
def write(path, s):
    ig, og, eq, mbc, post, lim = s[:6]
    with open(path, 'w') as f:
        f.write(f"S {ig} {og}\nEQ {' '.join(map(str, eq))}\nMBC {len(mbc)}\n")
        for b in mbc: f.write(' '.join(map(str, b)) + '\n')
        f.write(f"POST {' '.join(map(str, post))}\nLIM {' '.join(map(str, lim))}\n")
ok = True
for name, s in SC.items():
    x = s[6]; x.tofile('/tmp/dpc_in.f32'); write('/tmp/dpc_sc.txt', s)
    subprocess.run([f'{B}/dp_run', '/tmp/dpc_sc.txt', '/tmp/dpc_in.f32', '/tmp/dpc_a.f32'], check=True)
    subprocess.run([f'{B}/ours_run', '/tmp/dpc_sc.txt', '/tmp/dpc_in.f32', '/tmp/dpc_b.f32'], check=True)
    a = np.fromfile('/tmp/dpc_a.f32', np.float32).reshape(-1, 2); b = np.fromfile('/tmp/dpc_b.f32', np.float32).reshape(-1, 2)
    def lag_of(y):
        X = np.fft.rfft(x[:, 0], 2**19); Y = np.fft.rfft(y[:, 0], 2**19)
        return int(np.argmax(np.fft.irfft(Y * np.conj(X))))
    la, lb = lag_of(a), lag_of(b)
    if name == "limiter": la, lb = 2016, 2016   # nonlinear case: xcorr peak is unreliable
    m = min(len(a) - la, len(b) - lb)
    a, b = a[la:la + m], b[lb:lb + m]   # align the two latencies
    skip = 6000
    d = a[skip:] - b[skip:]
    err = np.abs(d).max(); rms = np.sqrt((d ** 2).mean()); ref = np.sqrt((a[skip:] ** 2).mean())
    rel = 20 * np.log10(max(rms, 1e-12) / max(ref, 1e-12))
    print(f"{name:14s} latency DP {la} / lib {lb} samples | max|diff|={err:.2e}  rms diff {rel:6.1f} dB re signal  (DP rms {ref:.3f})")
    if rel > -60: ok = False
print('RESULT', 'MATCH' if ok else 'DIFFERENCES')
sys.exit(0 if ok else 1)

# Numerical comparison with the real DynamicsProcessing code

Runs the unmodified AOSP `DPFrequency.cpp` / `DPBase.cpp` (copied in `native/reference/aosp-dynamicsproc`)
and `libjadoodsp` on the same scenarios and compares the output sample by sample.
Needs Eigen 3 headers (`pip download cmeel-eigen`, unzip, use `cmeel.prefix/include/eigen3`).

    E=<eigen3 include dir>; REF=<aosp-dynamicsproc dir>
    g++ -std=gnu++17 -O2 -w -Itest/dp_compare -Itest/dp_compare/stubs -I$E -I$REF \
        test/dp_compare/dp_run.cpp test/dp_compare/dp_wrap.cpp -o build/cmp/dp_run
    gcc -std=gnu11 -O2 -w -DJADOO_HOST_TEST -include stddef.h -include stdint.h -include errno.h -Ithird_party \
        test/dp_compare/ours_run.c src/jadoo_fx.c -lm -o build/cmp/ours_run
    python3 test/dp_compare/compare.py

Result with the current library: identity, gains, EQ shape, MBC + PostEQ and limiter scenarios match DP
to about -125 dB or better (float rounding), including the call-size dependent latency.

#!/bin/sh
# Builds and runs the host tests (needs gcc and, for the window check, python3 + scipy).
set -e
cd "$(dirname "$0")"
gcc -std=gnu11 -O2 -g -Wall -Wextra -Wno-unused-function -fsanitize=address,undefined -fno-sanitize-recover=undefined test_vbass.c -lm -o /tmp/test_vbass
/tmp/test_vbass
python3 - <<'PY' 2>/dev/null || echo "(window check skipped: scipy not available)"
import numpy as np
from scipy.signal.windows import chebwin
c = np.loadtxt("chebwin_c.txt"); r = chebwin(501, 80)
print("chebwin max difference to scipy: %.2e" % np.abs(c - r).max())
assert np.abs(c - r).max() < 1e-6
PY
rm -f chebwin_c.txt

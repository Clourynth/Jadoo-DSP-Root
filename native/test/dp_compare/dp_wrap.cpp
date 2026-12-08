// Compiles the unmodified AOSP sources with a glibc/libstdc++ toolchain.
// Android's libc++ resolves std::max(sqrt(float expr), float) to float; glibc's
// global sqrt is double, so a float overload is declared for this one TU. All other
// code is untouched.
#include <cmath>
#include <vector>
#include <map>
#include <complex>
#include <algorithm>
#include <Eigen/Dense>
#include <unsupported/Eigen/FFT>
#include <stdint.h>
#include "stubs/android/log.h"
#include "stubs/log/log.h"
#include "dsp/RDsp.h"
#include "dsp/SHCircularBuffer.h"
#include "dsp/DPBase.h"
#include "dsp/DPFrequency.h"
inline float sqrt(float x) { return sqrtf(x); }
#include "dsp/DPBase.cpp"
#include "dsp/DPFrequency.cpp"

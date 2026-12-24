#!/bin/sh
# Cross-builds libjadoodsp.so for arm Android WITHOUT the Android NDK, using
# zig as the C compiler/linker (pip install ziglang).
#
# The library needs only bionic symbols: calloc, free, memcpy, memcmp, memset,
# __android_log_print and some libm functions (the psychoacoustic bass design code). Empty stub libraries named libc.so / libm.so /
# liblog.so are linked so the result carries the right DT_NEEDED entries; the
# real symbols are resolved by Android's linker at load time. The stubs are
# build-time only and are NOT shipped. They are passed as files, not -l flags,
# because zig would otherwise substitute its own glibc for -lc / -lm.
#
# Prefer tools/build_ndk.sh when an NDK is available: this script exists
# because the NDK could not be downloaded in the build sandbox.
set -e
cd "$(dirname "$0")/.."
ZIG="python3 -m ziglang cc"
OUT=build/arm
STUBS=build/stubs
mkdir -p "$OUT" "$STUBS"

# stub libraries (symbol names only)
echo 'void *calloc(unsigned long a,unsigned long b){return 0;} void free(void*p){} void *memcpy(void*d,const void*s,unsigned long n){return d;} int memcmp(const void*a,const void*b,unsigned long n){return 0;}' > $STUBS/c.c
for f in acos acosh atan2f atanf ceil ceilf cos cosf cosh exp2f expf floorf log10f log2f lroundf powf sin sinf sqrt; do echo "double $f(double x){return x;}"; done > $STUBS/m.c
echo 'int __android_log_print(int p,const char*t,const char*f,...){return 0;}' > $STUBS/log.c
for n in c:libc m:libm log:liblog; do
  src=${n%%:*}; lib=${n##*:}
  $ZIG -w -target arm-linux-gnueabi -shared -nostdlib -fno-stack-protector -Wl,-soname,$lib.so \
       $STUBS/$src.c -o $STUBS/$lib.so
done

# step 1: compile. Only declarations from the headers are used (types, errno
# values, prototypes); the object's undefined symbols are checked below.
$ZIG -target arm-linux-gnueabi -std=gnu11 -O2 -fPIC -c \
  -fvisibility=hidden -fno-unwind-tables -fno-asynchronous-unwind-tables -fno-stack-protector -mfloat-abi=softfp -mfpu=neon -mcpu=cortex_a9 \
  -ffunction-sections -fdata-sections \
  -Wall -Wextra -Ithird_party -Iexperimental/nldbass -Iexperimental/jeq \
  src/jadoo_fx.c -o $OUT/jadoo_fx.o
$ZIG -target arm-linux-gnueabi -std=gnu11 -O2 -fPIC -c \
  -fvisibility=hidden -fno-unwind-tables -fno-asynchronous-unwind-tables -fno-stack-protector -mfloat-abi=softfp -mfpu=neon -mcpu=cortex_a9 \
  -ffunction-sections -fdata-sections \
  -Wall -Wextra -Ithird_party -Iexperimental/nldbass -Iexperimental/jeq \
  experimental/nldbass/nldbass.c -o $OUT/nldbass.o
$ZIG -target arm-linux-gnueabi -std=gnu11 -O2 -fPIC -c \
  -fvisibility=hidden -fno-unwind-tables -fno-asynchronous-unwind-tables -fno-stack-protector -mfloat-abi=softfp -mfpu=neon -mcpu=cortex_a9 \
  -ffunction-sections -fdata-sections \
  -Wall -Wextra -Ithird_party -Iexperimental/nldbass -Iexperimental/jeq \
  experimental/jeq/jeq.c -o $OUT/jeq.o

# step 2: link without any libc of zig's own
$ZIG -target arm-linux-gnueabi -shared -nostdlib \
  $OUT/jadoo_fx.o $OUT/nldbass.o $OUT/jeq.o \
  $STUBS/liblog.so $STUBS/libm.so $STUBS/libc.so \
  -Wl,--no-as-needed -Wl,--gc-sections -Wl,--build-id=sha1 \
  -Wl,-z,noexecstack -Wl,-z,relro -Wl,-z,now \
  -Wl,-z,max-page-size=4096 \
  -Wl,-soname,libjadoodsp.so \
  -o $OUT/libjadoodsp.so
# only these may be undefined (all exist in bionic's libc and libm); anything else would fail
# to load on Android. Checked on the linked library.
ALLOWED=" bcmp __android_log_print calloc free memcmp memcpy memset acos acosh atan2f atanf ceil ceilf cos cosf cosh exp2f expf floorf log10f log2f lroundf powf sin sinf sqrt "
for sym in $(nm -D --undefined-only $OUT/libjadoodsp.so | awk 'NF==2{print $2}'); do
  case "$ALLOWED" in
    *" $sym "*) ;;
    *) echo "unexpected undefined symbol: $sym" >&2; exit 1;;
  esac
done
echo "built $OUT/libjadoodsp.so"

#!/bin/sh
# Builds libjadoodsp.so with the official Android NDK (preferred over the zig
# script). UNTESTED here: the NDK could not be downloaded in the sandbox where
# the rest of this project was built.
#   ANDROID_NDK_HOME=/path/to/ndk sh tools/build_ndk.sh
set -e
cd "$(dirname "$0")/.."
: "${ANDROID_NDK_HOME:?set ANDROID_NDK_HOME}"
CC=$(ls "$ANDROID_NDK_HOME"/toolchains/llvm/prebuilt/*/bin/aarch64-linux-android29-clang)
mkdir -p build/ndk
"$CC" -std=gnu11 -O2 -fPIC -shared -fvisibility=hidden -Ithird_party \
  src/jadoo_fx.c experimental/nldbass/nldbass.c experimental/jeq/jeq.c -Iexperimental/nldbass -Iexperimental/jeq -llog -lm \
  -Wl,--build-id=sha1 -Wl,-z,noexecstack -Wl,-z,relro -Wl,-z,now \
  -Wl,-z,max-page-size=16384 -Wl,-soname,libjadoodsp.so \
  -o build/ndk/libjadoodsp.so
echo "built build/ndk/libjadoodsp.so (copy it to module/payload/ to use it)"

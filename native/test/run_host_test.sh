#!/bin/sh
# Builds the library for the host and runs the protocol tests. Uses the
# strongest sanitizer set the local compiler can link.
set -e
cd "$(dirname "$0")/.."
mkdir -p build
SRC="src/jadoo_fx.c experimental/nldbass/nldbass.c experimental/jeq/jeq.c test/host_test.c"
FLAGS="-std=gnu11 -O1 -g -Wall -Wextra -Wno-unused-parameter -DJADOO_HOST_TEST -Ithird_party -Iexperimental/nldbass -Iexperimental/jeq"
for CC in gcc clang; do
  for SAN in "-fsanitize=address,undefined -fno-sanitize-recover=undefined" "-fsanitize=undefined -fno-sanitize-recover=undefined" ""; do
    if $CC $FLAGS $SAN $SRC -lm -o build/host_test 2>build/cc.log; then
      echo "built with: $CC $SAN"
      ./build/host_test
      exit $?
    fi
  done
done
cat build/cc.log
exit 1

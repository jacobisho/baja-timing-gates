#!/bin/sh
# Runs on a laptop, no boards needed. Uses its own throwaway key.
set -e
cd "$(dirname "$0")"
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
mkdir -p "$T/src/test" "$T/src/gate" "$T/src/base" "$T/inc/mbedtls"
cp fake_esp32.h test_security.cpp "$T/src/test/"
for d in gate base; do
  cp ../$d/*.ino ../$d/protocol.h ../$d/auth.h "$T/src/$d/"
  printf '#define TG_KEY "%s"\n#define AP_PASS "only-for-tests"\n' \
    000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f > "$T/src/$d/secrets.h"
done
cmp ../gate/protocol.h ../base/protocol.h
cmp ../gate/auth.h ../base/auth.h
for h in WiFi WebServer esp_now esp_wifi esp_timer esp_arduino_version mbedtls/md; do : > "$T/inc/$h.h"; done
LIBS=; [ "$(uname)" = Darwin ] || LIBS=-lcrypto
c++ -std=c++17 -w -I"$T/inc" -o "$T/t" "$T/src/test/test_security.cpp" $LIBS
"$T/t"

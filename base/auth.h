// Signs and checks every radio message so nobody else can fake a beam break.
// There's a copy of this in gate/ and base/. If you change one, copy it to the other.
#pragma once
#include <string.h>
#include <mbedtls/md.h>
#include "protocol.h"
#include "secrets.h"

static_assert(sizeof(TG_KEY) - 1 == 64, "TG_KEY needs to be 64 hex characters, run make_secrets.py");

inline uint8_t hexVal(char c) { return c <= '9' ? c - '0' : (c | 32) - 'a' + 10; }

// First 8 bytes of HMAC-SHA256: a checksum you can only make if you know the key
inline bool makeTag(const uint8_t *data, size_t len, uint8_t tag[TG_TAG_LEN]) {
  uint8_t key[32], full[32];
  for (int i = 0; i < 32; i++) key[i] = hexVal(TG_KEY[2 * i]) << 4 | hexVal(TG_KEY[2 * i + 1]);
  if (mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), key, sizeof key, data, len, full) != 0) return false;
  memcpy(tag, full, TG_TAG_LEN);
  return true;
}

// The tag is always the last thing in the message and covers everything before it
template <typename T> bool signMsg(T &m) {
  return makeTag((const uint8_t *)&m, sizeof m - TG_TAG_LEN, m.tag);
}

// Copies the message out only if it's the right size and the tag is right
template <typename T> bool openMsg(const uint8_t *data, int len, T &m) {
  if (len != (int)sizeof m) return false;
  memcpy(&m, data, sizeof m);
  uint8_t want[TG_TAG_LEN];
  if (!makeTag(data, sizeof m - TG_TAG_LEN, want)) return false;
  uint8_t diff = 0;
  for (int i = 0; i < TG_TAG_LEN; i++) diff |= want[i] ^ m.tag[i]; // no early exit
  return diff == 0;
}

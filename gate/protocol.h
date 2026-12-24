// The messages the gates and the base send each other over ESP-NOW.
// There's a copy of this in gate/ and base/. If you change one, copy it to the other.
#pragma once
#include <stdint.h>

// These two have to match on all three boards
#define TG_CHANNEL 6 // wifi channel everything talks on
#define TG_TAG_LEN 8 // bytes of signature on the end of every message, see auth.h
#define TG_MAGIC 0xBA1B // our ID tag, change it if another team nearby runs this same code

// What kind of message it is
enum MsgType : uint8_t {
  MSG_SYNC_REQ = 1, // gate -> base: "what time is it?" (also tells the base the gate is alive)
  MSG_SYNC_RESP = 2, // base -> gate: the answer
  MSG_EVENT = 3, // gate -> base: "my beam broke at this time"
  MSG_EVENT_ACK = 4, // base -> gate: "got it, stop resending"
};

// packed = no padding bytes, so both sides read the bytes the same way

// Every message starts with this
struct __attribute__((packed)) MsgHeader {
  uint16_t magic; // TG_MAGIC, so we ignore stray messages
  uint8_t type; // one of MsgType above
  uint8_t gate; // 1 = start gate, 2 = finish gate
};

struct __attribute__((packed)) SyncReq {
  MsgHeader h;
  int64_t t0; // gate's clock when it sent this (microseconds)
  uint8_t beamOk; // 1 = laser is hitting the receiver right now
  uint8_t synced; // 1 = gate's clock is synced with the base
  uint16_t rttUs; // how good the gate's sync is (round trip time, us)
  uint32_t bootId; // which base session the gate is synced to, 0 = none yet
  int64_t tBase; // what the gate thinks the base's clock says, so the base can spot old recordings
  uint8_t tag[TG_TAG_LEN];
};

struct __attribute__((packed)) SyncResp {
  MsgHeader h;
  int64_t t0; // sent back so the gate can match it to its request
  int64_t t1; // base's clock when the request came in
  int64_t t2; // base's clock when it sent this reply
  uint32_t bootId; // random number the base picks each time it powers up
  uint8_t tag[TG_TAG_LEN];
};

struct __attribute__((packed)) EventMsg {
  MsgHeader h;
  uint32_t seq; // break number, so the base can spot resends
  int64_t tBase; // when the beam broke, already converted to the base's clock (us)
  uint16_t rttUs; // sync quality when it was sent
  uint32_t bootId; // base session that tBase belongs to
  uint8_t tag[TG_TAG_LEN];
};

struct __attribute__((packed)) EventAck {
  MsgHeader h;
  uint32_t seq; // which break we're confirming
  uint8_t tag[TG_TAG_LEN];
};

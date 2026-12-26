// Runs the real gate and base sketches against each other with a fake radio,
// then plays an attacker who can record, change, forge and replay messages.
#include "fake_esp32.h"

namespace gate {
#include "../gate/gate.ino"
}
#undef TG_CHANNEL
#undef TG_MAGIC
#undef TG_TAG_LEN
#undef TG_KEY
namespace base {
#include "../base/base.ino"
}

const int64_t SKEW = 7300000; // base clock minus gate clock
int64_t now = 20000000;       // base clock
int failed = 0, checks = 0;

void check(bool ok, const char *what) {
  checks++;
  if (!ok) failed++;
  printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
}

void atGate() { fakeUs = now - SKEW; }
void atBase() { fakeUs = now; }
std::vector<Packet> take() { auto a = air; air.clear(); return a; }
void toBase(const Packet &p) { atBase(); base::handleRecv(p.data(), p.size()); }
void toGate(const Packet &p) { atGate(); gate::handleRecv(p.data(), p.size()); }

std::vector<Packet> log_; // everything that was ever on the air

// Run both boards for a while with a 500 us radio delay each way
void run(int ms) {
  for (int i = 0; i < ms; i++) {
    now += 1000;
    atGate(); gate::loop();
    auto up = take();
    now += 500;
    for (auto &p : up) { log_.push_back(p); toBase(p); }
    auto down = take();
    now += 500;
    for (auto &p : down) { log_.push_back(p); toGate(p); }
    atBase(); base::loop();
    take();
  }
}

Packet lastOf(uint8_t type) {
  for (size_t i = log_.size(); i--;) if (log_[i][2] == type) return log_[i];
  abort();
}
void breakBeam() {
  atGate(); beamPin = 1; gate::onBeamBlocked();
  run(50);
  beamPin = 0;
  run(400);
}
// Start gate break, sent by "another gate" that does have the key
void realStart() {
  now += 1000;
  base::EventMsg m{};
  m.h = {TG_MAGIC, base::MSG_EVENT, 1};
  static uint32_t seq = 50;
  m.seq = seq++; m.tBase = now; m.bootId = base::bootId;
  base::signMsg(m);
  toBase(Packet((uint8_t *)&m, (uint8_t *)&m + sizeof m));
  take();
  atBase(); base::loop();
}
bool gateOnline() { return base::gates[2].seen && now / 1000 - base::gates[2].lastSeenMs < base::GATE_TIMEOUT_MS; }

int main() {
  atGate(); gate::setup();
  atBase(); base::setup();
  run(1000);
  atGate();
  check(gate::isSynced() && llabs(gate::bestOffset - SKEW) < 2000, "gate syncs to the base");
  check(gateOnline(), "base shows the gate online");

  realStart();
  check(base::state == base::RUNNING, "start break starts the timer");
  run(3000);
  breakBeam();
  check(base::state == base::FINISHED && base::runCount == 1, "finish break stops it and saves one run");
  check(llabs(base::runs[0].us - 3000000 * 2) < 5000, "run time is right (each step is 2 ms)");
  check(gate::qLen == 0, "gate got the ack");
  Packet oldBreak = lastOf(base::MSG_EVENT), oldPing = lastOf(base::MSG_SYNC_REQ), oldReply = lastOf(base::MSG_SYNC_RESP);

  breakBeam();
  int64_t newest = base::lastBreak[2];
  toBase(oldBreak);
  atBase(); base::loop(); take();
  check(base::lastBreak[2] == newest, "older break replayed after a newer one is ignored");

  atBase(); base::armTimer();
  realStart();
  run(100);
  auto stillRunning = [&](const char *what) { atBase(); base::loop(); check(base::state == base::RUNNING, what); take(); };

  toBase(oldBreak);
  stillRunning("replayed break is ignored");

  Packet p = oldBreak;
  auto *e = (base::EventMsg *)p.data();
  e->tBase = now; e->seq += 100;
  toBase(p);
  stillRunning("break with a changed time is ignored");

  bool anyTook = false;
  for (size_t i = 0; i < oldBreak.size() * 8; i++) {
    Packet f = oldBreak; f[i / 8] ^= 1 << (i % 8);
    base::EventMsg m;
    anyTook |= base::openMsg(f.data(), f.size(), m);
  }
  check(!anyTook, "flipping any single bit breaks the signature");

  Packet shortOne(oldBreak.begin(), oldBreak.end() - 8);
  toBase(shortOne);
  stillRunning("unsigned break is ignored");

  // signed properly but with an impossible time, like a recording from another session
  base::EventMsg m{};
  m.h = {TG_MAGIC, base::MSG_EVENT, 2};
  auto send = [&] { base::signMsg(m); toBase(Packet((uint8_t *)&m, (uint8_t *)&m + sizeof m)); };
  m.seq = 900; m.tBase = now; m.bootId = base::bootId + 1; send();
  stillRunning("break from before a base reboot is ignored");
  m.seq = 901; m.tBase = now + 200000; m.bootId = base::bootId; send();
  stillRunning("break from the future is ignored");

  int64_t before = gate::bestOffset;
  toGate(oldReply);
  Packet bad = oldReply;
  ((gate::SyncResp *)bad.data())->t1 += 900000;
  toGate(bad);
  check(gate::bestOffset == before, "replayed or changed clock replies don't move the gate's clock");

  // answer that is signed and fresh gets used once, a second copy doesn't
  now += 200000; atGate(); gate::loop();
  Packet ping = take().back();
  toBase(ping);
  Packet reply = take().back();
  int idx = gate::sampleIdx;
  toGate(reply); toGate(reply);
  check(gate::sampleIdx == (idx + 1) % gate::NS, "a clock reply only counts once");

  now += 5000000;
  toBase(oldPing); toBase(ping);
  check(!gateOnline(), "replayed pings can't make a dead gate look online");

  // base loses power: new session, clock starts over, and the gate has to follow
  run(500);
  base::bootId += 5;
  now -= 9000000;
  for (auto &g : base::gates) g = {};
  run(600);
  check(gate::baseBoot == base::bootId && gateOnline(), "gate finds the base again after it reboots");
  check(llabs(gate::bestOffset - SKEW) < 2000, "and has the new clock right");

  atBase(); base::armTimer(); realStart(); run(100);
  timerHeader = ""; routes["/arm"]();
  check(httpCode == 403 && base::state == base::RUNNING, "reset from another website is refused");
  timerHeader = "1"; routes["/arm"]();
  check(httpCode == 200 && base::state == base::ARMED, "reset from our page works");

  // the car breaks the beam just after the gate looked at it
  auto carArrives = [] { beamPin = 1; gate::onBeamBlocked(); };
  uint32_t seq = gate::nextSeq;
  afterBeamRead = carArrives;
  run(50); beamPin = 0; run(400);
  check(gate::nextSeq == seq + 1, "break right after the beam was read still counts");

  // same, but while the gate is busy throwing out a flicker
  seq = gate::nextSeq;
  atGate(); gate::onBeamBlocked();
  afterBeamRead = carArrives;
  run(50); beamPin = 0; run(400);
  check(gate::nextSeq == seq + 1, "break during a flicker still counts");

  seq = gate::nextSeq;
  atGate(); gate::onBeamBlocked();
  run(50);
  check(gate::nextSeq == seq, "a flicker alone does not count");

  printf("%d checks, %d failed\n", checks, failed);
  return failed != 0;
}

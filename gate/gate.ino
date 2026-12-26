// Timing gate - same sketch goes on both gate boards, just change GATE_ID.
// LED on = laser lined up, off = blocked, little flicker = can't find the base.
//
// Rough idea: when the beam breaks we grab the time, convert it to the base's
// clock, and keep sending it to the base until it says it got it.

#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <esp_timer.h>
#include <esp_arduino_version.h>
#include "protocol.h"
#include "auth.h"

#define GATE_ID 2 // 1 = start, 2 = finish

const int RX_PIN = 27; // receiver's signal pin
const int LED_PIN = 2; // blue LED on the board
// What the receiver outputs while the laser is hitting it. Ours read LOW when lit.
// If the LED is off while the laser is lined up, swap this to HIGH.
const int BEAM_PRESENT_LEVEL = LOW;

const int64_t CONFIRM_US = 1000; // beam has to stay blocked 1 ms to count, so dust/flicker doesn't trigger it
const uint32_t CLEAR_MS = 250; // beam has to be clear this long before the gate can fire again
const uint32_t SYNC_PERIOD_MS = 200; // how often we check our clock against the base
const uint32_t RESEND_MS = 25; // how often we resend a break the base hasn't confirmed yet
const int64_t MAX_RTT_US = 30000; // ignore sync replies that took longer than 30 ms, they're useless
const int64_t EVENT_MAX_AGE = 10000000; // give up on a break after 10 s, it's too old to matter
const uint32_t SYNC_STALE_MS = 3000; // if we haven't heard from the base in 3 s, we're not synced

// sending to all FFs = broadcast, so we don't need to know the base's MAC address
static const uint8_t BCAST[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

// The interrupt below writes these and loop() reads them, so they need the lock
portMUX_TYPE isrMux = portMUX_INITIALIZER_UNLOCKED;
volatile bool edgePending = false;
volatile int64_t edgeTime = 0;
volatile int64_t newestEdge = 0; // edgeTime stays put while a break is pending, this one always moves

// Runs the instant the beam gets blocked. Keep it tiny: just note the time.
// loop() decides later if it was a real break or just a flicker.
void IRAM_ATTR onBeamBlocked() {
  int64_t now = esp_timer_get_time();
  portENTER_CRITICAL_ISR(&isrMux);
  newestEdge = now;
  if (!edgePending) {
    edgeTime = now;
    edgePending = true;
  }
  portEXIT_CRITICAL_ISR(&isrMux);
}

// Clock sync with the base. We keep the last few samples and trust whichever
// one had the quickest round trip, since that one had the least radio delay.
// offset = base clock - our clock, so base time = our time + offset
const int NS = 16;
struct Sample { int64_t offset; int32_t rtt; };
Sample samples[NS];
int sampleCount = 0, sampleIdx = 0;
int64_t bestOffset = 0;
int32_t bestRtt = -1; // -1 means we've never synced
uint32_t lastSyncMs = 0;
uint32_t baseBoot = 0; // which base session the offset is for, 0 = never synced
int64_t pingT0 = 0; // when we sent the ping we're waiting on, 0 = not waiting
portMUX_TYPE syncMux = portMUX_INITIALIZER_UNLOCKED;

// Grab the current best sync numbers safely (the radio callback can change them anytime)
void getSync(int64_t &off, int32_t &rtt, uint32_t &lastMs, uint32_t &boot) {
  portENTER_CRITICAL(&syncMux);
  off = bestOffset; rtt = bestRtt; lastMs = lastSyncMs; boot = baseBoot;
  portEXIT_CRITICAL(&syncMux);
}

// True if we have a recent, usable clock offset
bool isSynced() {
  int64_t off; int32_t rtt; uint32_t lastMs, boot;
  getSync(off, rtt, lastMs, boot);
  return rtt >= 0 && (millis() - lastMs) < SYNC_STALE_MS;
}

// Breaks waiting to be sent to the base. Each one gets a number (seq) so the
// base can tell a resend apart from a new break.
const int QN = 8;
struct Pending { uint32_t seq; int64_t tLocal; };
Pending q[QN];
int qHead = 0, qLen = 0;
uint32_t nextSeq;
volatile uint32_t lastAckSeq = 0; // last break number the base confirmed
volatile bool ackReceived = false;

// Add a break to the send list. If it's somehow full, drop the oldest one.
void enqueueEvent(int64_t tLocal) {
  if (qLen == QN) { qHead = (qHead + 1) % QN; qLen--; }
  q[(qHead + qLen) % QN] = {nextSeq++, tLocal};
  qLen++;
}

// Called whenever a radio message shows up
void handleRecv(const uint8_t *data, int len) {
  int64_t now = esp_timer_get_time(); // grab the time first, it's part of the sync math
  if (len < (int)sizeof(MsgHeader)) return;
  const MsgHeader *h = (const MsgHeader *)data;
  // ignore anything that isn't ours or isn't meant for this gate
  if (h->magic != TG_MAGIC || h->gate != GATE_ID) return;

  if (h->type == MSG_SYNC_RESP) {
    // Base answered our sync ping. Same math NTP uses:
    // t0 = we sent, t1 = base got it, t2 = base replied, now = we got the reply
    SyncResp r;
    if (!openMsg(data, len, r)) return; // not signed with our key
    int64_t rtt = (now - r.t0) - (r.t2 - r.t1); // time spent in the air, there and back
    if (rtt < 0 || rtt > MAX_RTT_US) return;
    int64_t offset = ((r.t1 - r.t0) + (r.t2 - now)) / 2;

    portENTER_CRITICAL(&syncMux);
    // only take the answer to the ping we just sent, and only once
    if (pingT0 == 0 || r.t0 != pingT0) { portEXIT_CRITICAL(&syncMux); return; }
    pingT0 = 0;
    // base got rebooted, old samples are junk now
    if (r.bootId != baseBoot || (sampleCount > 0 && llabs(offset - bestOffset) > 50000)) sampleCount = sampleIdx = 0;
    baseBoot = r.bootId;
    samples[sampleIdx] = {offset, (int32_t)rtt};
    sampleIdx = (sampleIdx + 1) % NS;
    if (sampleCount < NS) sampleCount++;
    // pick the sample with the fastest round trip
    int b = 0;
    for (int i = 1; i < sampleCount; i++)
      if (samples[i].rtt < samples[b].rtt) b = i;
    bestOffset = samples[b].offset;
    bestRtt = samples[b].rtt;
    lastSyncMs = millis();
    portEXIT_CRITICAL(&syncMux);

  } else if (h->type == MSG_EVENT_ACK) {
    // Base confirmed a break. loop() will take it off the send list.
    EventAck a;
    if (!openMsg(data, len, a)) return;
    lastAckSeq = a.seq;
    ackReceived = true;
  }
}

// The ESP32 core changed this callback's arguments in v3, this covers both
#if ESP_ARDUINO_VERSION_MAJOR >= 3
void onRecv(const esp_now_recv_info_t *info, const uint8_t *data, int len) { handleRecv(data, len); }
#else
void onRecv(const uint8_t *mac, const uint8_t *data, int len) { handleRecv(data, len); }
#endif

void setup() {
  Serial.begin(115200);
  pinMode(LED_PIN, OUTPUT);
  pinMode(RX_PIN, INPUT);

  // Radio setup. We don't join any wifi network, we just sit on the same
  // channel as the base so ESP-NOW messages get through.
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  WiFi.setSleep(false); // sleep messes with latency + WE DONT SLEEP AROUND THESE PARTS
  esp_wifi_set_promiscuous(true);
  esp_wifi_set_channel(TG_CHANNEL, WIFI_SECOND_CHAN_NONE);
  esp_wifi_set_promiscuous(false);

  if (esp_now_init() != ESP_OK) {
    Serial.println("ESP-NOW init failed, rebooting");
    delay(1000);
    ESP.restart();
  }
  esp_now_register_recv_cb(onRecv);
  esp_now_peer_info_t peer = {};
  memcpy(peer.peer_addr, BCAST, 6);
  peer.channel = 0; // 0 = whatever channel we're already on
  peer.ifidx = WIFI_IF_STA;
  peer.encrypt = false;
  esp_now_add_peer(&peer);

  // random starting number so the base doesn't mix up breaks from before a reboot
  nextSeq = esp_random();

  // Fire on the edge where the beam goes from "lit" to "blocked".
  // Lit = LOW for us, so that's when the pin goes up (RISING).
  attachInterrupt(digitalPinToInterrupt(RX_PIN), onBeamBlocked,
                  BEAM_PRESENT_LEVEL == HIGH ? FALLING : RISING);

  Serial.printf("Timing gate %d (%s) ready, MAC %s\n", GATE_ID,
                GATE_ID == 1 ? "START" : "FINISH", WiFi.macAddress().c_str());
}

void loop() {
  uint32_t nowMs = millis();

  // Did the interrupt catch something? Copy it out under the lock. This has to happen
  // before we read the beam. The other way around, a car breaking the beam in between
  // looks like a flicker and gets thrown out.
  bool pending; int64_t tEdge, tNewest;
  portENTER_CRITICAL(&isrMux);
  pending = edgePending; tEdge = edgeTime; tNewest = newestEdge;
  portEXIT_CRITICAL(&isrMux);

  bool beamOk = digitalRead(RX_PIN) == BEAM_PRESENT_LEVEL; // true = laser is hitting the receiver

  // don't fire again until the beam's been clear for a bit, otherwise the
  // gaps between the wheels set it off a second time
  static bool ready = false;
  static uint32_t lastBlockedMs = 0;
  if (!beamOk) lastBlockedMs = nowMs;
  if (!ready && beamOk && nowMs - lastBlockedMs >= CLEAR_MS) ready = true;

  if (pending) {
    bool done = true;
    if (!ready || beamOk) {
      // either locked out, or the beam came right back (just a flicker)
    } else if (esp_timer_get_time() - tEdge >= CONFIRM_US) {
      // still blocked after 1 ms, it's real
      enqueueEvent(tEdge); // use the interrupt time, not now
      ready = false;
      lastBlockedMs = nowMs;
      Serial.printf("BREAK at local %lld us\n", (long long)tEdge);
    } else {
      done = false; // too soon to tell, check again next loop
    }
    if (done) {
      portENTER_CRITICAL(&isrMux);
      // if the beam broke again since we copied it, look at that one next loop
      if (newestEdge != tNewest) edgeTime = newestEdge;
      else edgePending = false;
      portEXIT_CRITICAL(&isrMux);
    }
  }

  // base confirmed the oldest break, take it off the list
  if (ackReceived && qLen && lastAckSeq == q[qHead].seq) {
    qHead = (qHead + 1) % QN; qLen--;
    ackReceived = false;
  }
  // throw out breaks that have been stuck for too long (base was off or out of range)
  while (qLen && esp_timer_get_time() - q[qHead].tLocal > EVENT_MAX_AGE) {
    Serial.println("Dropping stale event (base unreachable)");
    qHead = (qHead + 1) % QN; qLen--;
  }
  // keep resending until the base acks it. Only send once we're synced,
  // otherwise we can't convert the time to the base's clock.
  static uint32_t lastSendMs = 0;
  if (qLen && isSynced() && nowMs - lastSendMs >= RESEND_MS) {
    int64_t off; int32_t rtt; uint32_t lastMs, boot;
    getSync(off, rtt, lastMs, boot);
    EventMsg m;
    m.h = {TG_MAGIC, MSG_EVENT, GATE_ID};
    m.seq = q[qHead].seq;
    m.tBase = q[qHead].tLocal + off; // our time -> base time
    m.rttUs = (uint16_t)min<int32_t>(rtt, 65535);
    m.bootId = boot;
    if (signMsg(m)) esp_now_send(BCAST, (uint8_t *)&m, sizeof m);
    lastSendMs = nowMs;
  }

  // Sync ping every 200 ms. Doubles as a heartbeat so the base knows we're
  // alive and whether our beam is lined up.
  static uint32_t lastPingMs = 0;
  if (nowMs - lastPingMs >= SYNC_PERIOD_MS) {
    lastPingMs = nowMs;
    int64_t off; int32_t rtt; uint32_t lastMs, boot;
    getSync(off, rtt, lastMs, boot);
    SyncReq r;
    r.h = {TG_MAGIC, MSG_SYNC_REQ, GATE_ID};
    r.beamOk = beamOk;
    r.synced = isSynced();
    r.rttUs = rtt < 0 ? 65535 : (uint16_t)min<int32_t>(rtt, 65535);
    r.bootId = boot;
    r.t0 = esp_timer_get_time(); // set right before sending so it's as accurate as possible
    r.tBase = r.t0 + off;
    portENTER_CRITICAL(&syncMux);
    pingT0 = r.t0;
    portEXIT_CRITICAL(&syncMux);
    // signing takes a moment, but the base signs its reply too, so it mostly cancels out
    if (signMsg(r)) esp_now_send(BCAST, (uint8_t *)&r, sizeof r);
  }

  // LED follows the beam, with a quick blip once a second if we lost the base
  bool led = beamOk;
  if (!isSynced() && (nowMs % 1000) < 80) led = !led;
  digitalWrite(LED_PIN, led);

  // status line once a second for the serial monitor
  static uint32_t lastPrintMs = 0;
  if (nowMs - lastPrintMs >= 1000) {
    lastPrintMs = nowMs;
    int64_t off; int32_t rtt; uint32_t lastMs, boot;
    getSync(off, rtt, lastMs, boot);
    Serial.printf("[G%d] beam=%s ready=%d synced=%d rtt=%ldus queued=%d\n", GATE_ID,
                  beamOk ? "OK" : "BLOCKED", ready, isSynced(), (long)rtt, qLen);
  }
}

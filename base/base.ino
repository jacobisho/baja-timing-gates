// Base station. Join the "BajaTimer" wifi on your phone and go to 192.168.4.1
// Both gates sync their clocks to this board, so this is the clock that matters.
// Reset with the web button, the BOOT button, or 'r' in the serial monitor.
//
// How a run works: ARMED (0.000) -> start gate breaks -> RUNNING -> finish
// gate breaks -> FINISHED (time saved). Hit reset to go again.

#include <WiFi.h>
#include <WebServer.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <esp_timer.h>
#include <esp_arduino_version.h>
#include "protocol.h"
#include "auth.h"

const char *AP_SSID = "BajaTimer";
static_assert(sizeof(AP_PASS) - 1 >= 12, "set AP_PASS in secrets.h, run make_secrets.py");

const int BUTTON_PIN = 0; // BOOT button
const int LED_PIN = 2; // blue LED on the board
const uint32_t GATE_TIMEOUT_MS = 1500; // gate shows OFFLINE if we haven't heard from it in 1.5 s
const int MAX_RUNS = 50; // how many runs we keep in the history
const int64_t MAX_CLOCK_ERR_US = 50000; // a gate's idea of our clock can be off by this much, 50 ms
const int64_t EVENT_MAX_AGE = 11000000; // gates give up on a break after 10 s, so anything older is a recording

// sending to all FFs = broadcast, so we don't need the gates' MAC addresses
static const uint8_t BCAST[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

WebServer server(80); // serves the timer page to your phone

// What we know about each gate, for the status cards on the page.
// Index 1 = start, 2 = finish (0 is unused so the numbers line up).
struct GateInfo {
  uint32_t lastSeenMs; // last time we heard from it
  bool seen, beamOk, synced;
  uint16_t rtt; // its sync quality
  bool seqValid;
  uint32_t lastSeq; // last break number, so we can ignore resends
  int64_t lastT; // time of the last break we took, new ones have to be later
};
GateInfo gates[3] = {};
uint32_t bootId; // random each power up, so messages recorded before a reboot don't count
// the radio callback writes gates[] and the web page reads it, so it needs a lock
portMUX_TYPE gMux = portMUX_INITIALIZER_UNLOCKED;

// Beam breaks get passed from the radio callback to loop() through this queue
struct GateEvent { uint8_t gate; int64_t t; uint16_t rtt; };
QueueHandle_t evQ;

// Timer state. All times are in microseconds on this board's clock.
enum State { ARMED, RUNNING, FINISHED };
const char *STATE_NAMES[] = {"ARMED", "RUNNING", "FINISHED"};
State state = ARMED;
int64_t armedAt = 0, tStart = 0, tFinish = 0;
uint32_t runNo = 0;
// most recent break on each gate, even when not armed (used for the accuracy check on the page)
bool hasBreak[3] = {};
int64_t lastBreak[3] = {};

// run history
struct Run { uint32_t n; int64_t us; };
Run runs[MAX_RUNS];
int runCount = 0;

// Called whenever a radio message shows up from a gate

void handleRecv(const uint8_t *data, int len) {
  int64_t tRx = esp_timer_get_time(); // grab this first
  if (len < (int)sizeof(MsgHeader)) return;
  const MsgHeader *h = (const MsgHeader *)data;
  if (h->magic != TG_MAGIC || h->gate < 1 || h->gate > 2) return;
  uint8_t g = h->gate;

  if (h->type == MSG_SYNC_REQ) {
    // Gate wants the time. Send back when we got its message (t1) and when
    // we're replying (t2), and it works out the difference between our clocks.
    SyncReq q;
    if (!openMsg(data, len, q)) return; // not signed with our key
    SyncResp r;
    r.h = {TG_MAGIC, MSG_SYNC_RESP, g};
    r.t0 = q.t0;
    r.t1 = tRx;
    r.t2 = esp_timer_get_time(); // set right before sending so it's as accurate as possible
    r.bootId = bootId;
    if (signMsg(r)) esp_now_send(BCAST, (uint8_t *)&r, sizeof r);

    // A replayed ping still gets an answer, but the gate ignores it. It can't
    // make a dead gate look alive though, because its clock reading is old.
    if (q.bootId != bootId || llabs(q.tBase - tRx) > MAX_CLOCK_ERR_US) return;

    // the ping also tells us the gate is alive and whether its beam is lined up
    portENTER_CRITICAL(&gMux);
    gates[g].lastSeenMs = millis();
    gates[g].seen = true;
    gates[g].beamOk = q.beamOk;
    gates[g].synced = q.synced;
    gates[g].rtt = q.rttUs;
    portEXIT_CRITICAL(&gMux);

  } else if (h->type == MSG_EVENT) {
    // A gate's beam broke
    EventMsg e;
    if (!openMsg(data, len, e)) return;
    // from before a reboot, too old, or in the future = not a real break
    if (e.bootId != bootId || e.tBase > tRx + MAX_CLOCK_ERR_US || e.tBase < tRx - EVENT_MAX_AGE) return;
    EventAck a;
    a.h = {TG_MAGIC, MSG_EVENT_ACK, g};
    a.seq = e.seq;
    // ack repeats too, the gate probably just missed our first ack
    if (signMsg(a)) esp_now_send(BCAST, (uint8_t *)&a, sizeof a);

    // same break number as last time = a resend we already handled.
    // not later than the last one = somebody replaying an old break.
    bool dup;
    portENTER_CRITICAL(&gMux);
    dup = gates[g].seqValid && (gates[g].lastSeq == e.seq || e.tBase <= gates[g].lastT);
    if (!dup) {
      gates[g].seqValid = true;
      gates[g].lastSeq = e.seq;
      gates[g].lastT = e.tBase;
      gates[g].lastSeenMs = millis();
    }
    portEXIT_CRITICAL(&gMux);

    // hand it to loop() instead of doing the timer logic in here
    if (!dup) {
      GateEvent ge = {g, e.tBase, e.rttUs};
      xQueueSend(evQ, &ge, 0);
    }
  }
}

// The ESP32 core changed this callback's arguments in v3, this covers both
#if ESP_ARDUINO_VERSION_MAJOR >= 3
void onRecv(const esp_now_recv_info_t *info, const uint8_t *data, int len) { handleRecv(data, len); }
#else
void onRecv(const uint8_t *mac, const uint8_t *data, int len) { handleRecv(data, len); }
#endif

// Reset to 0.000 and wait for the start gate
void armTimer() {
  state = ARMED;
  armedAt = esp_timer_get_time(); // breaks from before this moment get ignored
  tStart = tFinish = 0;
  Serial.println("ARMED");
}

// This is the actual timer: decides what a beam break means
void processEvent(const GateEvent &ev) {
  hasBreak[ev.gate] = true;
  lastBreak[ev.gate] = ev.t;
  Serial.printf("BREAK gate=%d t=%lld us (sync rtt %u us)\n", ev.gate, (long long)ev.t, ev.rtt);

  // start gate broke while we're armed -> start timing
  if (ev.gate == 1 && state == ARMED && ev.t > armedAt) {
    tStart = ev.t;
    state = RUNNING;
    Serial.println("START");
  // finish gate broke while running -> stop and save the time
  } else if (ev.gate == 2 && state == RUNNING && ev.t > tStart) {
    tFinish = ev.t;
    state = FINISHED;
    runNo++;
    // history full, bump the oldest run off
    if (runCount == MAX_RUNS) {
      memmove(runs, runs + 1, sizeof(Run) * (MAX_RUNS - 1));
      runCount--;
    }
    runs[runCount++] = {runNo, tFinish - tStart};
    // easy to paste into a spreadsheet
    Serial.printf("RESULT,%lu,%.4f\n", (unsigned long)runNo, (tFinish - tStart) / 1e6);
  }
  // anything else (wrong gate, wrong order, not armed) is ignored
}

// What the big timer on the page should show right now
int64_t elapsedUs() {
  switch (state) {
    case RUNNING: return esp_timer_get_time() - tStart;
    case FINISHED: return tFinish - tStart;
    default: return 0;
  }
}

// The phone page. It asks /status 10 times a second and fills everything in.
const char PAGE[] PROGMEM = R"rawliteral(<!DOCTYPE html>
<html><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Baja Timer</title>
<style>
body{margin:0;font-family:system-ui,sans-serif;background:#111;color:#eee;text-align:center}
#state{font-size:1.1rem;letter-spacing:.15em;padding:.7rem;font-weight:700;background:#444}
.ARMED{background:#1d4ed8!important}.RUNNING{background:#d97706!important}
.FINISHED{background:#15803d!important}.OFFLINE{background:#7f1d1d!important}
#time{font-size:min(25vw,10rem);font-variant-numeric:tabular-nums;font-weight:700;margin:.4rem 0 0;line-height:1.1}
#sub{color:#aaa;min-height:1.4em;font-size:1.1rem}
button{font-size:1.4rem;padding:1rem;border:0;border-radius:.6rem;background:#e11d48;color:#fff;
  font-weight:700;width:calc(100% - 2rem);max-width:420px;margin:1rem 0}
button:active{opacity:.7}
.gates{display:flex;gap:.6rem;justify-content:center;padding:0 1rem}
.g{flex:1;max-width:220px;background:#222;border-radius:.5rem;padding:.6rem;font-size:.9rem;line-height:1.6}
.ok{color:#4ade80}.bad{color:#f87171}
table{margin:1rem auto;border-collapse:collapse;min-width:280px}
td,th{padding:.35rem .9rem;border-bottom:1px solid #333;font-variant-numeric:tabular-nums}
th{color:#999;font-weight:500}
small,a{color:#888}
input{width:5.5rem;background:#222;color:#eee;border:1px solid #444;border-radius:.3rem;padding:.25rem;font-size:1rem}
</style></head><body>
<div id="state">CONNECTING</div>
<div id="time">0.000</div>
<div id="sub"></div>
<button id="arm">RESET / ARM</button>
<div class="gates"><div class="g" id="g1"></div><div class="g" id="g2"></div></div>
<p><small>Gate distance (m): <input id="dist" type="number" step="0.01" inputmode="decimal"> for avg speed</small></p>
<table><thead><tr><th>Run</th><th>Time (s)</th><th>Avg km/h</th></tr></thead><tbody id="runs"></tbody></table>
<p><small id="diag"></small><br><a href="/runs.csv">Download CSV</a></p>
<script>
// small helpers: grab an element, format times, work out speed
const $=id=>document.getElementById(id);
let st=null,rxAt=0,lastRunsKey='';
try{$('dist').value=localStorage.getItem('dist')||''}catch(e){}
$('dist').oninput=()=>{try{localStorage.setItem('dist',$('dist').value)}catch(e){};lastRunsKey='';render()};
const dist=()=>parseFloat($('dist').value)||0;
const fmt=us=>(Math.max(0,us)/1e6).toFixed(3);
const kmh=us=>{const d=dist();return d&&us>0?(d/(us/1e6)*3.6).toFixed(1):''};
// reset button tells the board to re-arm
$('arm').onclick=async()=>{try{await fetch('/arm',{method:'POST',headers:{'X-Timer':'1'}})}catch(e){};poll()};

// one gate's status card
function gateHtml(g,name){
  if(!g.online)return `<b>${name}</b><br><span class="bad">OFFLINE</span>`;
  return `<b>${name}</b><br><span class="${g.beam?'ok':'bad'}">${g.beam?'BEAM OK':'BEAM BLOCKED'}</span><br>`+
    (g.synced?`<span class="ok">sync &plusmn;${(g.rtt/2000).toFixed(2)} ms</span>`:'<span class="bad">not synced</span>');
}
// redraw the page from the latest status
function render(){
  if(!st)return;
  $('state').textContent=st.state;$('state').className=st.state;
  let sub='';
  if(st.state==='ARMED')sub='Ready &mdash; waiting for start gate';
  else if(st.state==='RUNNING')sub='Running&hellip;';
  else{const s=kmh(st.elapsed_us);sub='Run #'+st.run+(s?' &middot; '+s+' km/h avg':'');}
  if(!st.gates[0].online||!st.gates[1].online)sub+='<br><span class="bad">Gate offline!</span>';
  $('sub').innerHTML=sub;
  $('g1').innerHTML=gateHtml(st.gates[0],'START (1)');
  $('g2').innerHTML=gateHtml(st.gates[1],'FINISH (2)');
  // only rebuild the run table when it actually changed
  const key=JSON.stringify(st.runs);
  if(key!==lastRunsKey){
    lastRunsKey=key;
    $('runs').innerHTML=st.runs.slice().reverse().map(r=>`<tr><td>${r.n}</td><td>${fmt(r.us)}</td><td>${kmh(r.us)}</td></tr>`).join('');
  }
  $('diag').textContent=st.delta_us===null?'':'Last breaks: finish − start = '+(st.delta_us/1000).toFixed(2)+' ms';
}
// ask the board for the latest status (gives up after 1.5 s)
async function poll(){
  const ctl=new AbortController();const to=setTimeout(()=>ctl.abort(),1500);
  try{
    const r=await fetch('/status',{cache:'no-store',signal:ctl.signal});
    st=await r.json();rxAt=performance.now();render();
  }catch(e){st=null;$('state').textContent='NO CONNECTION';$('state').className='OFFLINE';}
  clearTimeout(to);
}
(async function loop(){await poll();setTimeout(loop,100)})();
// keep the clock ticking smoothly between updates while a run is going
(function frame(){
  if(st){let us=st.elapsed_us;if(st.state==='RUNNING')us+=(performance.now()-rxAt)*1000;$('time').textContent=fmt(us);}
  requestAnimationFrame(frame);
})();
</script></body></html>)rawliteral";

// /status - everything the page needs, as JSON
void handleStatus() {
  // copy the gate info under the lock so the radio can't change it halfway through
  GateInfo g[3];
  portENTER_CRITICAL(&gMux);
  memcpy(g, gates, sizeof g);
  portEXIT_CRITICAL(&gMux);
  uint32_t nowMs = millis();

  // build the JSON by hand, saves pulling in a library
  String s;
  s.reserve(256 + runCount * 40);
  s += "{\"state\":\"";
  s += STATE_NAMES[state];
  s += "\",\"elapsed_us\":";
  s += String((long long)elapsedUs());
  s += ",\"run\":";
  s += runNo;
  s += ",\"gates\":[";
  for (int i = 1; i <= 2; i++) {
    bool online = g[i].seen && nowMs - g[i].lastSeenMs < GATE_TIMEOUT_MS;
    if (i > 1) s += ",";
    s += "{\"online\":"; s += online ? "true" : "false";
    s += ",\"beam\":"; s += g[i].beamOk ? "true" : "false";
    s += ",\"synced\":"; s += g[i].synced ? "true" : "false";
    s += ",\"rtt\":"; s += g[i].rtt;
    s += "}";
  }
  // gap between the latest break on each gate, for the accuracy test
  s += "],\"delta_us\":";
  s += (hasBreak[1] && hasBreak[2]) ? String((long long)(lastBreak[2] - lastBreak[1])) : String("null");
  s += ",\"runs\":[";
  for (int i = 0; i < runCount; i++) {
    if (i) s += ",";
    s += "{\"n\":"; s += runs[i].n;
    s += ",\"us\":"; s += String((long long)runs[i].us);
    s += "}";
  }
  s += "]}";
  server.send(200, "application/json", s);
}

// /runs.csv - run history as a spreadsheet download
void handleCsv() {
  String s = "run,time_s\n";
  char line[40];
  for (int i = 0; i < runCount; i++) {
    snprintf(line, sizeof line, "%lu,%.4f\n", (unsigned long)runs[i].n, runs[i].us / 1e6);
    s += line;
  }
  server.sendHeader("Content-Disposition", "attachment; filename=runs.csv");
  server.send(200, "text/csv", s);
}

void setup() {
  Serial.begin(115200);
  pinMode(LED_PIN, OUTPUT);
  pinMode(BUTTON_PIN, INPUT_PULLUP);
  evQ = xQueueCreate(16, sizeof(GateEvent));

  // Start our own wifi hotspot. ESP-NOW runs on the same channel alongside it.
  WiFi.mode(WIFI_AP);
  WiFi.softAP(AP_SSID, AP_PASS, TG_CHANNEL);
  WiFi.setSleep(false);
  do bootId = esp_random(); while (bootId == 0); // radio is on by now, so this is properly random

  if (esp_now_init() != ESP_OK) {
    Serial.println("ESP-NOW init failed, rebooting");
    delay(1000);
    ESP.restart();
  }
  esp_now_register_recv_cb(onRecv);
  esp_now_peer_info_t peer = {};
  memcpy(peer.peer_addr, BCAST, 6);
  peer.channel = 0; // 0 = whatever channel we're already on
  peer.ifidx = WIFI_IF_AP;
  peer.encrypt = false;
  esp_now_add_peer(&peer);

  // web pages
  server.on("/", HTTP_GET, [] { server.send_P(200, "text/html", PAGE); });
  server.on("/status", HTTP_GET, handleStatus);
  // Only our own page can send the X-Timer header, so some other site open on
  // your phone can't reset the timer in the middle of a run.
  static const char *keep[] = {"X-Timer"};
  server.collectHeaders(keep, 1);
  server.on("/arm", HTTP_POST, [] {
    if (server.header("X-Timer") != "1") { server.send(403, "text/plain", "no"); return; }
    armTimer();
    server.send(200, "text/plain", "ok");
  });
  server.on("/runs.csv", HTTP_GET, handleCsv);
  server.begin();

  armTimer(); // start out ready to go
  Serial.printf("Base ready. Join WiFi \"%s\" and open http://%s\n",
                AP_SSID, WiFi.softAPIP().toString().c_str());
}

void loop() {
  server.handleClient(); // answer the phone

  // deal with any beam breaks the gates sent
  GateEvent ev;
  while (xQueueReceive(evQ, &ev, 0) == pdTRUE) processEvent(ev);

  // BOOT button resets (ignores bounces under 50 ms)
  static bool lastBtn = HIGH;
  static uint32_t lastBtnMs = 0;
  bool btn = digitalRead(BUTTON_PIN);
  if (btn != lastBtn && millis() - lastBtnMs > 50) {
    lastBtnMs = millis();
    lastBtn = btn;
    if (btn == LOW) armTimer();
  }

  // typing r in the serial monitor resets too
  if (Serial.available()) {
    char c = Serial.read();
    if (c == 'r' || c == 'R') armTimer();
  }

  // solid = armed, fast blink = running, slow blink = done
  uint32_t t = millis();
  digitalWrite(LED_PIN, state == ARMED ? HIGH : state == RUNNING ? (t / 100) % 2 : (t / 500) % 2);
}

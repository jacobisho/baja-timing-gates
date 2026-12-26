// Just enough of the ESP32 to run both sketches on a laptop. The test controls the clock and the radio.
#pragma once
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <algorithm>
#include <deque>
#include <functional>
#include <map>
#include <string>
#include <vector>
#ifdef __APPLE__
#include <CommonCrypto/CommonHMAC.h>
#else
#include <openssl/hmac.h>
#endif

typedef std::vector<uint8_t> Packet;
inline int64_t fakeUs = 0;            // clock of whichever board is running right now
inline int beamPin = 0;               // 0 = laser hitting the receiver
inline std::vector<Packet> air;       // everything sent since the test last looked
inline std::map<std::string, std::function<void()>> routes;
inline std::string timerHeader;
inline int httpCode = 0;

inline int64_t esp_timer_get_time() { return fakeUs; }
inline uint32_t millis() { return fakeUs / 1000; }
inline uint32_t esp_random() { static uint32_t x = 1000; return x += 7919; }
inline void delay(int) {}

#define IRAM_ATTR
#define PROGMEM
#define portMUX_TYPE int
#define portMUX_INITIALIZER_UNLOCKED 0
#define portENTER_CRITICAL(m) (void)(m)
#define portEXIT_CRITICAL(m) (void)(m)
#define portENTER_CRITICAL_ISR(m) (void)(m)
#define portEXIT_CRITICAL_ISR(m) (void)(m)
#define ESP_ARDUINO_VERSION_MAJOR 3
#define HIGH 1
#define LOW 0
#define INPUT 0
#define OUTPUT 1
#define INPUT_PULLUP 2
#define RISING 1
#define FALLING 2
#define ESP_OK 0
#define WIFI_STA 1
#define WIFI_AP 2
#define WIFI_IF_STA 0
#define WIFI_IF_AP 1
#define WIFI_SECOND_CHAN_NONE 0
#define HTTP_GET 0
#define HTTP_POST 1
#define pdTRUE 1

inline void pinMode(int, int) {}
inline void digitalWrite(int, int) {}
inline std::function<void()> afterBeamRead; // lets a test break the beam right after the sketch looked at it
inline int digitalRead(int pin) {
  if (pin != 27) return HIGH;
  int v = beamPin;
  if (afterBeamRead) { auto f = afterBeamRead; afterBeamRead = nullptr; f(); }
  return v;
}
#define digitalPinToInterrupt(p) p
inline void attachInterrupt(int, void (*)(), int) {}
template <class T> T min(T a, T b) { return a < b ? a : b; }

struct String : std::string {
  String() {}
  String(const char *s) : std::string(s) {}
  String(long long v) : std::string(std::to_string(v)) {}
  void operator+=(const char *s) { append(s); }
  void operator+=(const String &s) { append(s); }
  void operator+=(unsigned v) { append(std::to_string(v)); }
  void operator+=(int v) { append(std::to_string(v)); }
  void operator+=(uint16_t v) { append(std::to_string(v)); }
  bool operator!=(const char *s) const { return compare(s) != 0; }
};
struct { void begin(int) {} template <class... A> void printf(const char *, A...) {} void println(const char *) {}
         int available() { return 0; } int read() { return 0; } } Serial;
struct { void restart() {} } ESP;
struct { void mode(int) {} void disconnect() {} void setSleep(bool) {} void softAP(const char *, const char *, int) {}
         String macAddress() { return "x"; }
         struct IP { String toString() { return "x"; } }; IP softAPIP() { return {}; } } WiFi;
struct WebServer {
  WebServer(int) {}
  void on(const char *p, int, std::function<void()> f) { routes[p] = f; }
  void begin() {} void handleClient() {} void sendHeader(const char *, const char *) {}
  void send(int c, const char *, const String &) { httpCode = c; }
  void send_P(int c, const char *, const char *) { httpCode = c; }
  void collectHeaders(const char **, size_t) {}
  String header(const char *) { return timerHeader.c_str(); }
};
struct esp_now_recv_info_t {};
struct esp_now_peer_info_t { uint8_t peer_addr[6]; int channel, ifidx; bool encrypt; };
inline int esp_now_init() { return ESP_OK; }
template <class F> void esp_now_register_recv_cb(F) {}
inline void esp_now_add_peer(esp_now_peer_info_t *) {}
inline void esp_now_send(const uint8_t *, uint8_t *d, size_t n) { air.emplace_back(d, d + n); }
inline void esp_wifi_set_promiscuous(bool) {}
inline void esp_wifi_set_channel(int, int) {}

typedef std::deque<Packet> *QueueHandle_t;
inline QueueHandle_t xQueueCreate(int, size_t) { return new std::deque<Packet>; }
template <class T> void xQueueSend(QueueHandle_t q, T *v, int) { q->emplace_back((uint8_t *)v, (uint8_t *)v + sizeof *v); }
template <class T> int xQueueReceive(QueueHandle_t q, T *v, int) {
  if (q->empty()) return 0;
  memcpy(v, q->front().data(), sizeof *v);
  q->pop_front();
  return pdTRUE;
}

#define MBEDTLS_MD_SHA256 0
inline int mbedtls_md_info_from_type(int) { return 0; }
inline int mbedtls_md_hmac(int, const uint8_t *k, size_t kn, const uint8_t *d, size_t n, uint8_t *out) {
#ifdef __APPLE__
  CCHmac(kCCHmacAlgSHA256, k, kn, d, n, out);
#else
  unsigned len;
  HMAC(EVP_sha256(), k, kn, d, n, out, &len);
#endif
  return 0;
}

#pragma once
/* Enough of Arduino-ESP32 to compile the master's firmware on the host.
 *
 * The master and the slave are two different boards, so they get two different
 * shims and are compiled with different include paths. That is what lets both
 * live in one binary: "Serial" is the slave's RS-485 port on one side and the
 * master's debug console on the other, and neither has to know.
 */

#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>
#include <string>

#define HIGH 1
#define LOW  0
#define INPUT  0
#define OUTPUT 1
#define SERIAL_8N1 0x800001c

typedef int esp_err_t;
#define ESP_OK   0
#define ESP_FAIL -1

/* ---- Arduino String, over std::string ---- */
class String {
 public:
  String() {}
  String(const char* s) : v(s ? s : "") {}
  String(const std::string& s) : v(s) {}
  String(int n) { char b[24]; snprintf(b, sizeof(b), "%d", n); v = b; }

  const char* c_str() const { return v.c_str(); }
  size_t length() const { return v.size(); }
  bool   isEmpty() const { return v.empty(); }

  String substring(size_t from) const { return String(from < v.size() ? v.substr(from) : std::string()); }
  String substring(size_t from, size_t to) const {
    if (from >= v.size() || to <= from) return String();
    return String(v.substr(from, to - from));
  }
  int lastIndexOf(char c) const { size_t p = v.rfind(c); return p == std::string::npos ? -1 : (int)p; }
  bool operator==(const char* s) const { return v == (s ? s : ""); }
  bool operator!=(const char* s) const { return !(*this == s); }
  int indexOf(char c) const { size_t p = v.find(c); return p == std::string::npos ? -1 : (int)p; }
  bool startsWith(const char* s) const { return v.rfind(s, 0) == 0; }
  int  toInt() const { return atoi(v.c_str()); }

  void replace(const char* from, const char* to) {
    std::string f(from), t(to);
    if (f.empty()) return;
    for (size_t p = v.find(f); p != std::string::npos; p = v.find(f, p + t.size()))
      v.replace(p, f.size(), t);
  }

  String& operator=(const char* s) { v = s ? s : ""; return *this; }
  String& operator+=(const char* s) { v += (s ? s : ""); return *this; }
  char operator[](size_t i) const { return i < v.size() ? v[i] : '\0'; }

  /* what ArduinoJson's writer needs */
  size_t concat(char c) { v.push_back(c); return 1; }
  size_t concat(const char* s) { if (s) v += s; return 1; }
  size_t concat(const char* s, size_t n) { v.append(s, n); return n; }

  std::string v;
};

inline String operator+(const char* a, const String& b) { String r(a); r.v += b.v; return r; }
inline String operator+(const String& a, const String& b) { String r(a); r.v += b.v; return r; }
inline String operator+(const String& a, const char* b) { String r(a); r.v += (b ? b : ""); return r; }

/* ---- the chip, as far as /api/v1/system asks ---- */
class EspClass {
 public:
  const char* getChipModel() const { return "ESP32-SIM"; }
  uint32_t getFreeHeap() const     { return 200000; }
  uint32_t getHeapSize() const     { return 327680; }
  uint8_t  getChipRevision() const { return 1; }
  uint32_t getCpuFreqMHz() const   { return 240; }
  uint32_t getFlashChipSize() const { return 4194304; }
  uint32_t getSketchSize() const    { return 997401; }
  uint64_t getEfuseMac() const      { return 0x001122334455ULL; }
  void     restart() {}
};
extern EspClass ESP;


/* ---- IPAddress ---- */
class IPAddress {
 public:
  IPAddress() { o[0]=o[1]=o[2]=o[3]=0; }
  IPAddress(uint8_t a, uint8_t b, uint8_t c, uint8_t d) { o[0]=a; o[1]=b; o[2]=c; o[3]=d; }
  String toString() const {
    char s[20]; snprintf(s, sizeof(s), "%u.%u.%u.%u", o[0], o[1], o[2], o[3]);
    return String(s);
  }
  uint8_t operator[](int i) const { return o[i & 3]; }
  /* No fromString. Nothing here calls it, and the real one is lenient where
     this shim would be all-or-nothing -- firmware/master/src/net_config.cpp
     exists because of that difference, so a shim modelling the strict version
     would hide the bug it was written to prevent. */
 private:
  uint8_t o[4];
};

class EthClass {
 public:
  IPAddress localIP() const;
  String    macAddress() const { return String("AA:BB:CC:DD:EE:FF"); }
  bool      linkUp() const { return true; }
  int       linkSpeed() const { return 100; }
};
extern EthClass ETH;

/* ---- clock and pins: shared with the slave's shim, one virtual board rack ---- */
unsigned long millis(void);
void delay(unsigned long ms);
void pinMode(int pin, int mode);
void digitalWrite(int pin, int level);
int  digitalRead(int pin);

/* ---- serial ---- */
#define MSIM_FIFO 8192
/* Named apart from the slave's class of the same purpose. Both boards live in
   one binary, and two different types sharing a name would let the linker pick
   one set of inline members for both. */
class MasterSerial {
 public:
  MasterSerial() {}
  explicit MasterSerial(int) {}
  void begin(unsigned long) {}
  void begin(unsigned long, uint32_t, int, int) {}

  int  available() { return (int)(rxHead - rxTail); }
  int  read() { return (rxHead > rxTail) ? (unsigned char)rx[rxTail++] : -1; }
  void flush() {}

  size_t write(uint8_t b) { if (txLen < MSIM_FIFO) tx[txLen++] = (char)b; return 1; }
  size_t write(const uint8_t* p, size_t n) {
    for (size_t i = 0; i < n && txLen < MSIM_FIFO; i++) tx[txLen++] = (char)p[i];
    return n;
  }
  size_t print(const char*) { return 0; }
  size_t println(const char*) { return 0; }
  size_t println() { return 0; }
  int    printf(const char*, ...) { return 0; }

  void simFeed(const char* p, size_t n) {
    if (rxTail > 0 && rxHead == rxTail) rxHead = rxTail = 0;
    for (size_t i = 0; i < n && rxHead < MSIM_FIFO; i++) rx[rxHead++] = p[i];
  }
  size_t simTakeTx(char* out, size_t max) {
    size_t n = txLen < max ? txLen : max;
    memcpy(out, tx, n); txLen = 0; return n;
  }

 private:
  char rx[MSIM_FIFO]; size_t rxHead = 0, rxTail = 0;
  char tx[MSIM_FIFO]; size_t txLen = 0;
};

/* The master's console goes nowhere; only its RS-485 port matters here. */
extern MasterSerial masterDebug;
#define HardwareSerial MasterSerial
#define Serial masterDebug

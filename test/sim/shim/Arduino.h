#pragma once
/* Enough of Arduino to compile firmware/slave/src/main.cpp on the host.
 *
 * Not an emulator of the STM32: pins are an array, the clock is a counter the
 * harness advances, and the two serial ports are byte queues with something on
 * the far end. That is all the slave firmware actually touches -- 20 pins, a
 * clock, and eleven serial calls -- so the real setup() and loop() can run here
 * against a modelled board instead of a real one.
 */

#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#define HIGH 1
#define LOW  0
#define INPUT           0
#define OUTPUT          1
#define INPUT_PULLUP    2
#define INPUT_PULLDOWN  3

/* PA0..PA15 = 0..15, PB0..PB15 = 16..31, PC13..PC15 = 32..34 */
#define PA0 0
#define PA1 1
#define PA2 2
#define PA3 3
#define PA4 4
#define PA5 5
#define PA6 6
#define PA7 7
#define PA8 8
#define PA9 9
#define PA10 10
#define PA11 11
#define PA12 12
#define PA13 13
#define PA14 14
#define PA15 15
#define PB0 16
#define PB1 17
#define PB2 18
#define PB3 19
#define PB4 20
#define PB5 21
#define PB6 22
#define PB7 23
#define PB8 24
#define PB9 25
#define PB10 26
#define PB11 27
#define PB12 28
#define PB13 29
#define PB14 30
#define PB15 31
#define PC13 32
#define PC14 33
#define PC15 34

#define SIM_PIN_COUNT 40

/* ---- virtual board state, owned by test/sim/sim_board.cpp ---- */
extern int simPinMode[SIM_PIN_COUNT];
extern int simPinOut[SIM_PIN_COUNT];

/* Reads that the board model answers (card detect, modem status). Returns the
   level; the default handler returns whatever was last written. */
typedef int (*SimPinReader)(int pin);
void simSetPinReader(SimPinReader r);

/* Called by delay() so the modem and the bus keep moving while the firmware
   waits. Without it a delay(3000) would freeze the world and the modem would
   never answer. */
typedef void (*SimAdvance)(unsigned long ms);
void simSetAdvance(SimAdvance a);

void          simSetMillis(unsigned long ms);
unsigned long millis(void);
void          delay(unsigned long ms);
void          delayMicroseconds(unsigned long us);

void pinMode(int pin, int mode);
void digitalWrite(int pin, int level);
int  digitalRead(int pin);

/* ---- serial ---- */
#define SIM_FIFO 8192

class HardwareSerial {
 public:
  HardwareSerial() {}
  HardwareSerial(int, int) {}

  void begin(unsigned long) { rxHead = rxTail = txLen = 0; }
  int  available() { return rxHead - rxTail; }
  int  read() { return (rxHead > rxTail) ? (unsigned char)rx[rxTail++] : -1; }
  void flush() {}

  size_t write(uint8_t b) { if (txLen < SIM_FIFO) tx[txLen++] = (char)b; return 1; }
  size_t write(const uint8_t* p, size_t n) {
    for (size_t i = 0; i < n && txLen < SIM_FIFO; i++) tx[txLen++] = (char)p[i];
    return n;
  }
  size_t print(const char* s) { return write((const uint8_t*)s, strlen(s)); }
  size_t print(int v) { char b[16]; int n = snprintf(b, sizeof(b), "%d", v); return write((const uint8_t*)b, (size_t)n); }
  size_t println(const char* s) { size_t n = print(s); n += write((const uint8_t*)"\r\n", 2); return n; }
  size_t println() { return write((const uint8_t*)"\r\n", 2); }

  /* the far end */
  void simFeed(const char* p, size_t n) {
    if (rxTail > 0 && rxHead == rxTail) rxHead = rxTail = 0;
    for (size_t i = 0; i < n && rxHead < SIM_FIFO; i++) rx[rxHead++] = p[i];
  }
  size_t simTakeTx(char* out, size_t max) {
    size_t n = txLen < max ? txLen : max;
    memcpy(out, tx, n);
    txLen = 0;
    return n;
  }
  size_t simPendingTx() const { return txLen; }

 private:
  char rx[SIM_FIFO]; size_t rxHead = 0, rxTail = 0;
  char tx[SIM_FIFO]; size_t txLen = 0;
};

extern HardwareSerial Serial;

#include "sim_board.h"
#include <Arduino.h>
#include <EEPROM.h>
#include <IWatchdog.h>
#include "../../firmware/slave/src/board_pins.h"
#include "../../firmware/slave/src/slot_map.h"
#include <string.h>

int simPinMode[SIM_PIN_COUNT];
int simPinOut[SIM_PIN_COUNT];

uint8_t simEeprom[E2END + 1];
static uint8_t eepromShadow[E2END + 1];

HardwareSerial   Serial;
IWatchdogClass   IWatchdog;
SimBoard         simBoard;

static unsigned long simClock = 0;
static SimPinReader  pinReader = 0;
static SimAdvance    advanceHook = 0;

static const uint8_t EN[4]    = { MUX_EN_1, MUX_EN_2, MUX_EN_3, MUX_EN_4 };
static const uint8_t CD_EN[4] = { CD_MUX_EN_1, CD_MUX_EN_2, CD_MUX_EN_3, CD_MUX_EN_4 };

/* (group, channel) -> slot index, the inverse of SLOT_MAP. */
static int8_t slotOf[EN_PIN_COUNT][MUX_CHANNELS];

void simSetPinReader(SimPinReader r) { pinReader = r; }
void simSetAdvance(SimAdvance a)     { advanceHook = a; }
void simSetMillis(unsigned long ms)  { simClock = ms; }
unsigned long millis(void)           { return simClock; }

void delay(unsigned long ms) {
  /* The world has to keep moving while the firmware waits, or a delay(3000)
     would stall the modem it is waiting for. */
  simTick(ms);
}
void delayMicroseconds(unsigned long us) { simClock += (us + 999) / 1000; }

void simTick(unsigned long ms) {
  const unsigned long step = 10;
  for (unsigned long done = 0; done < ms; done += step) {
    unsigned long chunk = (ms - done < step) ? (ms - done) : step;
    simClock += chunk;
    if (advanceHook) advanceHook(chunk);
  }
  if (ms == 0 && advanceHook) advanceHook(0);
}

/* Declared here because pinMode can create the fault on its own: making a pin
   an output starts driving whatever the data register already held. */
static void checkEnables(void);

void pinMode(int pin, int mode) {
  if (pin < 0 || pin >= SIM_PIN_COUNT) return;
  simPinMode[pin] = mode;
  checkEnables();
}

static int liveSimSlot(void);

/* An enable only really asserts once the pin is driving it. Before pinMode the
   line is high impedance and the board decides, so counting it as LOW would
   report a fault the hardware does not have. */
static int enabledCount(const uint8_t* pins) {
  int n = 0;
  for (int i = 0; i < 4; i++)
    if (simPinMode[pins[i]] == OUTPUT && simPinOut[pins[i]] == LOW) n++;
  return n;
}

static void checkEnables(void) {
  if (enabledCount(EN) > 1)    simBoard.enViolations++;
  if (enabledCount(CD_EN) > 1) simBoard.cdViolations++;
  simBoard.simSlotConnected = liveSimSlot();
}

static int liveSimSlot(void) {
  int group = -1;
  /* OUTPUT as well as LOW, the same predicate enabledCount uses. INPUT and LOW
     are both 0 in the shim, so a level-only test reads every undriven pin as an
     asserted enable and reports a connected slot on a board driving nothing. */
  for (int g = 0; g < 4; g++)
    if (simPinMode[EN[g]] == OUTPUT && simPinOut[EN[g]] == LOW) { group = g; break; }
  if (group < 0) return 0;
  int ch = (simPinOut[MUX_S0] & 1) | ((simPinOut[MUX_S1] & 1) << 1) | ((simPinOut[MUX_S2] & 1) << 2);
  int idx = slotOf[group][ch];
  return (idx < 0) ? 0 : idx + 1;
}

void digitalWrite(int pin, int level) {
  if (pin < 0 || pin >= SIM_PIN_COUNT) return;

  /* Moving the shared address lines with a SIM multiplexer still enabled swaps
     the live card for another one under power. */
  if ((pin == MUX_S0 || pin == MUX_S1 || pin == MUX_S2) &&
      simPinOut[pin] != level && enabledCount(EN) > 0) {
    simBoard.liveSwitches++;
  }

  simPinOut[pin] = level ? HIGH : LOW;
  checkEnables();
}

int digitalRead(int pin) {
  if (pin < 0 || pin >= SIM_PIN_COUNT) return LOW;
  if (pinReader) return pinReader(pin);
  return simPinOut[pin];
}

/* Card detect: the CD multiplexer's common line reads LOW when the addressed
   slot holds a card. */
static int boardPinReader(int pin) {
  if (pin == SIM800_STATUS) return simBoard.modemStatusLevel;

  if (pin == CD_MUX_Z) {
    int group = -1;
    for (int g = 0; g < 4; g++) if (simPinOut[CD_EN[g]] == LOW) { group = g; break; }
    if (group < 0) return HIGH;                 /* nothing selected: pull-up */
    int ch = (simPinOut[MUX_S0] & 1) | ((simPinOut[MUX_S1] & 1) << 1) | ((simPinOut[MUX_S2] & 1) << 2);
    int idx = slotOf[group][ch];
    if (idx < 0) return HIGH;
    return simBoard.card[idx] ? LOW : HIGH;
  }

  return simPinOut[pin];
}

void eeprom_buffer_fill(void)  { memcpy(eepromShadow, simEeprom, sizeof(simEeprom)); }
void eeprom_buffer_flush(void) { memcpy(simEeprom, eepromShadow, sizeof(simEeprom)); }
uint8_t eeprom_buffered_read_byte(uint32_t pos)            { return (pos <= E2END) ? eepromShadow[pos] : 0xFF; }
void    eeprom_buffered_write_byte(uint32_t pos, uint8_t v){ if (pos <= E2END) eepromShadow[pos] = v; }

void IWatchdogClass::reload() { simTick(1); }

/* ---- the wire between the two boards, and one step of the slave ---- */
extern void loop(void);
extern void fakeModemTick(void);

extern "C" size_t simSlaveBusTake(char* out, size_t max) { return Serial.simTakeTx(out, max); }
extern "C" void   simSlaveBusFeed(const char* p, size_t n) { Serial.simFeed(p, n); }

/* Only loop() is guarded. The modem has to keep answering while the firmware
   sits inside at() waiting for it -- that wait reaches here through delay(),
   and if the modem were behind the same guard every AT command would time
   out. */
void simPumpSlave(void) {
  static bool inside = false;
  if (inside) return;
  inside = true;
  loop();
  inside = false;
}

void simBoardInit(void) {
  memset(simPinMode, 0, sizeof(simPinMode));
  memset(simPinOut, 0, sizeof(simPinOut));
  memset(&simBoard, 0, sizeof(simBoard));
  memset(simEeprom, 0xFF, sizeof(simEeprom));      /* erased flash */
  memset(eepromShadow, 0xFF, sizeof(eepromShadow));

  for (int g = 0; g < EN_PIN_COUNT; g++)
    for (int c = 0; c < MUX_CHANNELS; c++) slotOf[g][c] = -1;
  for (int i = 0; i < MAX_SIM_SLOT; i++)
    slotOf[SLOT_GROUP(i)][SLOT_CHANNEL(i)] = (int8_t)i;

  simBoard.modemStatusLevel = HIGH;               /* modem running */
  simClock = 0;
  simSetPinReader(boardPinReader);
}

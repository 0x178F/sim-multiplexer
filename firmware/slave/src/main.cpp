#include <Arduino.h>
#include <EEPROM.h>
#include "sms_list.h"
#include "eeprom_map.h"
#include "at_parse.h"
#include <protocol.h>

#define GSM_BUF_SIZE       256

#define SMS_SEND_TIMEOUT   5000
#define INIT_DELAY         3000
#define SLOT_SWITCH_DELAY  1500
#define CARD_SCAN_INTERVAL 1000

#define DEFAULT_ADDR       1

/* Outside this range setaddr: leaves the board unreachable over rs-485. */
#define MAX_SLAVE_ADDR     PROTO_MAX_ADDR

#define DEBUG_MODEM_URC         1

#define MODEM_CHECK_INTERVAL    1000
#define MODEM_INIT_RETRY        3000

#define OP_REFRESH_INTERVAL     60000
/* How often to ask whether the modem reset behind our back. Its own cadence,
   well below the health check's: that runs every second, and the probe's two
   commands budget up to 800 ms, which would leave loop() almost nothing for
   RS-485 if it ran every pass. */
#define MODEM_RESET_PROBE       30000
/* How far the empty-slot radio toggle backs off before giving up on being
   quick about it. */
#define CFUN_BACKOFF_MAX        30000
#define USSD_RETRY_INTERVAL     5000
#define USSD_MAX_RETRY          3
#define AT_DEFAULT_TIMEOUT      500

char gsmBuf[GSM_BUF_SIZE];
int gsmBufLen = 0;
char responseBuf[RESPONSE_BUF_SIZE];

struct ModemContext {
  uint8_t slaveAddr = DEFAULT_ADDR;

  bool sim = false;
  bool net = false;
  bool locked = false;
  int signal = 0;
  char op[32] = "";

  char imsi[IMSI_LEN + 1] = "";
  char iccid[ICCID_LEN + 1] = "";

  bool ready = false;
  bool initInProgress = false;
  bool initDelayPending = false;
  bool slotSwitchPending = false;
  bool ussdPending = false;
  bool simReadPending = false;
  bool phonePending = false;

  uint32_t cardMask = 0;
  unsigned long lastCardScan = 0;

  uint8_t ussdRetries = 0;

  unsigned long lastCheck = 0;
  unsigned long lastUssdRetry = 0;
  unsigned long lastOpQuery = 0;
  unsigned long initDelayStart = 0;
} ctx;

#include <IWatchdog.h>

HardwareSerial gsm(PA3, PA2);

#define GSM_BAUD    115200
#define GSM_BEGIN() gsm.begin(GSM_BAUD)
#define WDT_INIT()  IWatchdog.begin(8000000)
#define WDT_RESET() IWatchdog.reload()

#include "board_pins.h"

#define RS485_TX()  digitalWrite(RS485_DE, HIGH)
#define RS485_RX()  digitalWrite(RS485_DE, LOW)

#include "slot_map.h"
#include "card_mask.h"
#include "urc_parse.h"
#include "port_status.h"
#include "slave_link.h"

const uint8_t EN_PINS[EN_PIN_COUNT] = {MUX_EN_1, MUX_EN_2, MUX_EN_3, MUX_EN_4};

const uint8_t CD_EN_PINS[CD_EN_COUNT] = {CD_MUX_EN_1, CD_MUX_EN_2, CD_MUX_EN_3, CD_MUX_EN_4};

/* The mux geometry and the wire protocol each carry a slot count, and they
   agree only by coincidence: MAX_SIM_SLOT is EN_PIN_COUNT * MUX_CHANNELS while
   PROTO_MAX_SLOT is a literal the master validates against. Change the fabric
   without this and the master keeps accepting slots the slave rejects. */
static_assert(MAX_SIM_SLOT == PROTO_MAX_SLOT,
              "the mux fabric and PROTO_MAX_SLOT disagree about how many slots exist");

static_assert(SIM_TABLE_BASE + MAX_SIM_SLOT * SIM_TABLE_ENTRY_SIZE <= E2END + 1,
              "SIM slot table overflows the emulated EEPROM: reduce ICCID_LEN/PHONE_LEN "
              "or lower MAX_SIM_SLOT");

#define CMD_TIMEOUT 5000

unsigned long cmdStart = 0;

/* Frame assembly, the address filter and the replay cache all live in
   slave_link now; what is left here is the wire itself. */
static unsigned long nextCfunRetry = 0;
static unsigned long cfunBackoff   = MODEM_CHECK_INTERVAL;
SlaveLink link;
uint8_t wireBuf[COBS_ENCODE_BUF_SIZE + 1];

#define LOG_RING_SIZE 1024
char logRing[LOG_RING_SIZE];
int logHead = 0;
int logUsed = 0;

void debugLog(const char* msg) {
  while (*msg) {
    logRing[logHead] = *msg++;
    logHead = (logHead + 1) % LOG_RING_SIZE;
    if (logUsed < LOG_RING_SIZE) logUsed++;
  }
  logRing[logHead] = '\n';
  logHead = (logHead + 1) % LOG_RING_SIZE;
  if (logUsed < LOG_RING_SIZE) logUsed++;
}

void onURC(const char* ln);
void initModem();
void saveAddress(uint8_t addr);
/* foreignPayload marks a command whose reply carries text this system did not
   write -- an sms body, an at: passthrough. Two things follow from it.

   The modem state machine must not see those lines: "RDY" is three characters
   anybody can put in a message.

   And the modem's end-of-response markers are ordinary words too. A body line
   reading "OK" ended the read, so every later +CMGL record was never seen --
   and atTruncated stayed false, so the list came back looking complete with a
   wrong count and no truncation marker. Anyone able to send an sms to a card
   could hide every message arriving after theirs, and "OK" is a common reply.
   For these replies a terminator is only accepted where the AT grammar puts
   one: on its own line, after a blank line. */
char* at(const char* cmd, uint16_t ms = AT_DEFAULT_TIMEOUT, bool foreignPayload = false);
void resetModemState();
void selectSimSlot(uint8_t slot);

uint8_t currentSlot = 1;

static inline void muxSetChannel(uint8_t ch) {
  digitalWrite(MUX_S0, (ch >> 0) & 1);
  digitalWrite(MUX_S1, (ch >> 1) & 1);
  digitalWrite(MUX_S2, (ch >> 2) & 1);
}

void selectSimSlot(uint8_t slot) {
  if (slot < 1 || slot > MAX_SIM_SLOT) return;

  for(int i = 0; i < EN_PIN_COUNT; i++) {
    digitalWrite(EN_PINS[i], HIGH);
  }

  uint8_t index = slot - 1;
  uint8_t group = SLOT_GROUP(index);
  uint8_t ch    = SLOT_CHANNEL(index);

  muxSetChannel(ch);
  digitalWrite(EN_PINS[group], LOW);

  currentSlot = slot;

  delay(5);

}

static bool readCardSlot(uint8_t index) {
  for (int i = 0; i < CD_EN_COUNT; i++) {
    digitalWrite(CD_EN_PINS[i], HIGH);
  }

  uint8_t group = SLOT_GROUP(index);
  uint8_t ch    = SLOT_CHANNEL(index);

  muxSetChannel(ch);

  digitalWrite(CD_EN_PINS[group], LOW);
  delayMicroseconds(10);

  bool inserted = (digitalRead(CD_MUX_Z) == LOW);

  digitalWrite(CD_EN_PINS[group], HIGH);
  return inserted;
}

uint32_t scanAllCards() {
  for (int i = 0; i < EN_PIN_COUNT; i++) {
    digitalWrite(EN_PINS[i], HIGH);
  }

  uint32_t mask = 0;
  for (uint8_t s = 0; s < MAX_SIM_SLOT; s++) {
    if (readCardSlot(s)) {
      mask |= (1UL << s);
    }
  }

  selectSimSlot(currentSlot);
  return mask;
}

/* The stm32f103 has no real eeprom. The core's EEPROM.write() does a full page
 * erase plus a 1 kB write for a single byte: ~60 ms, against a 10k-cycle
 * rating. A 31-byte slot record that way is 31 erase cycles, and reset:eeprom
 * would be 2 + 32*31 = 994 -- about 60 s, long enough to trip the 8 s
 * watchdog, and 10% of the page's rated life in one command.
 *
 * So writes are collected and flushed once:
 *     eepromBegin() -> eepromPut()... -> eepromCommit()
 *
 * Never call EEPROM.read() between begin and commit: the core's
 * eeprom_read_byte() refills the buffer from flash and discards pending
 * changes. Use eepromGet() instead.
 */
static bool eepromDirty = false;

static void eepromBegin() {
  eeprom_buffer_fill();
  eepromDirty = false;
}

static uint8_t eepromGet(int loc) {
  return eeprom_buffered_read_byte(loc);
}

static void eepromPut(int loc, uint8_t val) {
  if (eeprom_buffered_read_byte(loc) == val) return;
  eeprom_buffered_write_byte(loc, val);
  eepromDirty = true;
}

static void eepromCommit() {
  if (!eepromDirty) return;
  eeprom_buffer_flush();
  eepromDirty = false;
}

bool eepromCheckMagic(int loc, uint8_t magic) {
  eepromBegin();
  return eepromGet(loc) == magic;
}

void eepromSetMagic(int loc, uint8_t magic) {
  eepromPut(loc, magic);
}

void saveSlotToEeprom(uint8_t slot) {
  eepromBegin();
  eepromPut(EEPROM_SLOT_LOC, slot);
  eepromSetMagic(EEPROM_SLOT_MAGIC_LOC, EEPROM_SLOT_MAGIC);
  eepromCommit();
}

void loadSlotFromEeprom() {
  if (eepromCheckMagic(EEPROM_SLOT_MAGIC_LOC, EEPROM_SLOT_MAGIC)) {
    uint8_t slot = eepromGet(EEPROM_SLOT_LOC);
    if (slot >= 1 && slot <= MAX_SIM_SLOT) {
      currentSlot = slot;
    }
  }
}

void resetModemState() {
  ctx.sim = false;
  ctx.net = false;
  ctx.locked = false;
  ctx.signal = 0;
  ctx.op[0] = '\0';
  ctx.imsi[0] = '\0';
  ctx.iccid[0] = '\0';
  ctx.ready = false;
  ctx.simReadPending = false;
  ctx.phonePending = false;
  ctx.ussdRetries = 0;
}

void loadSlotSIMInfo(int slot, char* iccid, char* phone) {
  iccid[0] = '\0';
  phone[0] = '\0';
  if (slot < 1 || slot > MAX_SIM_SLOT) return;
  int base = simTableAddr(slot);
  eepromBegin();
  eepromReadString(eepromGet, base, ICCID_LEN, iccid);
  eepromReadString(eepromGet, base + ICCID_LEN, PHONE_LEN, phone);
}

void saveSlotSIMInfo(int slot, const char* iccid, const char* phone) {
  if (slot < 1 || slot > MAX_SIM_SLOT) return;
  int base = simTableAddr(slot);
  eepromBegin();
  eepromWriteString(eepromPut, base, iccid, ICCID_LEN);
  eepromWriteString(eepromPut, base + ICCID_LEN, phone, PHONE_LEN);
  eepromCommit();
}

/* The only part of the reply path that touches hardware. Which address a reply
 * goes out on is decided in slave_link.cpp, not here. */
static void sendWire(const uint8_t* wire, int len) {
  if (len <= 0) return;
  Serial.flush();
  RS485_TX();
  Serial.write(wire, (size_t)len);
  Serial.flush();
  RS485_RX();
}

void saveImeiCache(const char* imei) {
  eepromBegin();
  eepromWriteString(eepromPut, EEPROM_IMEI_LOC, imei, IMEI_LEN);
  eepromSetMagic(EEPROM_IMEI_MAGIC_LOC, EEPROM_IMEI_MAGIC);
  eepromCommit();
}

void getCachedImei(char* out) {
  out[0] = '\0';
  if (!eepromCheckMagic(EEPROM_IMEI_MAGIC_LOC, EEPROM_IMEI_MAGIC)) {
    return;
  }
  eepromReadString(eepromGet, EEPROM_IMEI_LOC, IMEI_LEN, out);
}

void saveSIMCache(const char* iccid, const char* phone) {
  saveSlotSIMInfo(currentSlot, iccid, phone);
}

bool atTruncated = false;

char* at(const char* cmd, uint16_t ms, bool foreignPayload) {
  static char atBuf[RESPONSE_BUF_SIZE];
  int bufIdx = 0;
  char ln[GSM_BUF_SIZE];   /* the same bound loop()'s reader uses; both feed onURC */
  int lnIdx = 0;
  bool prevLineBlank = true;

  atBuf[0] = '\0';
  atTruncated = false;

  if (cmd[0] != '\0') {

    while (gsm.available()) gsm.read();
    gsmBufLen = 0;
    gsm.println(cmd);
  }

  unsigned long t = millis();
  while (millis() - t < ms) {
    while (gsm.available()) {
      char c = gsm.read();
      if (bufIdx < RESPONSE_BUF_SIZE - 1) {
        atBuf[bufIdx++] = c;
        atBuf[bufIdx] = '\0';
      } else {
        atTruncated = true;
      }

      if (c == '\n') {
        ln[lnIdx] = '\0';
        trimRight(ln, lnIdx);
        if (lnIdx > 0 && !foreignPayload) onURC(ln);

        if (lnIdx > 0 && (!foreignPayload || prevLineBlank)) {
          if (strcmp(ln, "OK") == 0 || strcmp(ln, "ERROR") == 0 ||
              strncmp(ln, "+CME ERROR", 10) == 0 ||
              strncmp(ln, "+CMS ERROR", 10) == 0) {
            return atBuf;
          }
        }
        prevLineBlank = (lnIdx == 0);
        lnIdx = 0;
      } else if (c != '\r') {
        if (lnIdx < (int)sizeof(ln) - 1) {
          ln[lnIdx++] = c;
        }
      }

      /* A fallback for a reply whose last line never gets its newline. Not used
         for a foreign payload: there the line-based rule above already applies
         the AT grammar, and this one cannot tell a body line "OK" from the real
         terminator -- both are preceded by a CRLF. The CRLF is in the match
         either way, because without it this fired on any line merely ENDING in
         OK, and a body of " OK" cut the list too. */
      if (!foreignPayload) {
        if (bufIdx >= 6 && strcmp(atBuf + bufIdx - 6, "\r\nOK\r\n") == 0) return atBuf;
        if (bufIdx >= 9 && strcmp(atBuf + bufIdx - 9, "\r\nERROR\r\n") == 0) return atBuf;
      }
    }
    WDT_RESET();
  }
  return atBuf;
}

void readIccid() {
  extractDigits(at("AT+CCID", AT_DEFAULT_TIMEOUT), ctx.iccid, ICCID_LEN, 10);
}

void readImsi(char* out) {
  extractDigits(at("AT+CIMI", AT_DEFAULT_TIMEOUT), out, IMSI_LEN, 5);
}

void readImei(char* out) {
  extractDigits(at("AT+GSN", AT_DEFAULT_TIMEOUT), out, IMEI_LEN, 14);
}

void logModemInfo() {
  char imei[IMEI_LEN + 1];
  char iccid[ICCID_LEN + 1];
  char phone[PHONE_LEN + 1];
  char imsi[IMSI_LEN + 1];
  char logBuf[64];

  getCachedImei(imei);
  loadSlotSIMInfo(currentSlot, iccid, phone);
  if (ctx.imsi[0]) strcpy(imsi, ctx.imsi);
  else imsi[0] = '\0';

  snprintf(logBuf, sizeof(logBuf), ">>> IMEI:%s ICCID:%s",
           imei[0] ? imei : "-", iccid[0] ? iccid : "-");
  debugLog(logBuf);
  snprintf(logBuf, sizeof(logBuf), ">>> IMSI:%s PHONE:%s",
           imsi[0] ? imsi : "-", phone[0] ? phone : "-");
  debugLog(logBuf);
}

void startUssdQuery() {
  at("AT+CUSD=1", 500);
  gsm.println("AT+CUSD=1,\"*101#\",15");

  unsigned long start = millis();
  char buf[RESPONSE_BUF_SIZE];
  int pos = 0;
  buf[0] = '\0';

  while (millis() - start < 10000) {
    while (gsm.available()) {
      char c = gsm.read();
      if (pos < RESPONSE_BUF_SIZE - 1) {
        buf[pos++] = c;
        buf[pos] = '\0';
      }
    }
    WDT_RESET();

    const char* cusd = strstr(buf, "+CUSD:");
    if (cusd && strchr(cusd, '\n')) break;

    delay(5);
  }

#if DEBUG_MODEM_URC
  debugLog(">>> USSD RAW:");
  debugLog(buf);
#endif

  char phone[PHONE_LEN + 1];
  extractUssdPhone(buf, phone, PHONE_LEN);

  at("AT+CUSD=0", 500);
  saveSIMCache(ctx.iccid, phone);

  if (phone[0] == '\0') {
    debugLog(">>> PHONE NUMBER NOT READ, RETRY IN 5s");
    ctx.phonePending = true;
    ctx.lastUssdRetry = millis();
  } else {
    ctx.phonePending = false;
  }

  logModemInfo();
}

void fetchSIMInfo() {
  if (ctx.iccid[0] == '\0') {
    readIccid();
  }
  if (ctx.iccid[0] == '\0') {
    return;
  }

  char cachedIccid[ICCID_LEN + 1];
  char cachedPhone[PHONE_LEN + 1];
  loadSlotSIMInfo(currentSlot, cachedIccid, cachedPhone);

  if (strcmp(cachedIccid, ctx.iccid) == 0 && cachedPhone[0]) {
    logModemInfo();
    return;
  }

  startUssdQuery();
}

bool checkModemAlive() {
  return strstr(at("AT", AT_DEFAULT_TIMEOUT), "OK") != NULL;
}

void configureModem() {
  at("ATE0", 300);
  at("AT+IPR=115200", 300);
  at("AT&W", 500);
  at("AT+CREG=1", 300);
  at("AT+CNMI=2,1", 300);

  at("AT+CMER=2,0,0,2,0", 300);
  at("AT+COPS=0", 600);
}

void readInitialState() {

  at("AT+CPIN?", 500);

  at("AT+CREG?", 500);

  at("AT+COPS?", 600);

  at("AT+CSQ", 300);
}

/* The modem answered AT+CSQ, but is it the same session? initModem sets the
   CREG URC mode to 1 and a power-on modem reports 0.

   This is the only thing that notices a reset now. RDY says so too, but at()
   stops feeding lines to the state machine while it reads a command's payload
   -- an sms body must not be able to drive the modem -- so a reset inside that
   window leaves no URC behind. Without this ctx.ready stayed true, AT+CSQ kept
   answering OK, initModem never re-ran, and the settings a reset clears stayed
   cleared. +CREG is the one that matters: without it ctx.net freezes at
   whatever it held, and the master keeps reporting a network state nothing is
   updating. (+CNMI is set too, but no code here reads the +CMTI it produces,
   and the +CIEV that CMER enables is covered by the AT+COPS? refresh.) */
static bool modemResetUnseen(unsigned long now) {
  static unsigned long lastProbe = 0;
  if (now - lastProbe < MODEM_RESET_PROBE) return false;
  lastProbe = now;

  /* Ask about the card in the same visit. AT+CPIN?'s reply goes through onURC
     like any other, so handleCpinNotReady does the clearing -- what was missing
     was anyone asking. The only other AT+CPIN? in loop() sits behind
     "else if (!ctx.sim)", which is unreachable once ctx.sim is stuck true, and
     a card pulled while at() was reading an sms list leaves it exactly there:
     the port then reports the absent card's iccid, imsi and number forever.
     Neither AT+CREG? nor AT+CSQ says anything about a SIM. */
  const char* line = strstr(at("AT+CREG?", 300), "+CREG:");
  bool reset = line && urcCregMode(line) == 0;
  at("AT+CPIN?", 500);
  return reset;
}

void initModem() {
  if (ctx.initInProgress) return;
  ctx.initInProgress = true;

  if (!checkModemAlive()) {
    debugLog(">>> MODEM OFF");
    ctx.initInProgress = false;
    return;
  }

  char imei[IMEI_LEN + 1];
  char cachedImei[IMEI_LEN + 1];
  readImei(imei);
  getCachedImei(cachedImei);

  if (imei[0] && strcmp(imei, cachedImei) != 0) {
    saveImeiCache(imei);
  }

  configureModem();
  readInitialState();

  ctx.ready = true;
  ctx.initInProgress = false;
}

void handleRdy() {
  if (ctx.initInProgress) return;

  resetModemState();

  ctx.initDelayPending = true;
  ctx.initDelayStart = millis();
}

void handleCpinReady() {
  if (!ctx.sim || ctx.iccid[0] == '\0') {
    ctx.sim = true;
    ctx.locked = false;
    ctx.simReadPending = true;
  }
}

void handleCpinNotReady() {
  if (ctx.sim) {
    ctx.sim = false;
    ctx.net = false;
    ctx.locked = false;
    ctx.op[0] = '\0';
    ctx.imsi[0] = '\0';
    ctx.iccid[0] = '\0';
  }
}

void handleCpinLocked() {
  ctx.locked = true;
  ctx.sim = true;
}

void handleCreg(const char* ln) {
  int stat = urcCregStat(ln);
  if (stat < 0) return;

  if (stat == 1 || stat == 5) {
    if (!ctx.net) ctx.ussdPending = true;
    ctx.net = true;
  } else {
    if (ctx.net) {
      ctx.net = false;
      ctx.op[0] = '\0';
    }
  }
}

void handleCiev(const char* ln) {

  char newOp[sizeof(ctx.op)];
  if (extractQuotedString(ln, 1, newOp, sizeof(newOp))) {
    if (strcmp(newOp, ctx.op) != 0) {
      strcpy(ctx.op, newOp);
      ctx.net = true;
    }
  }
}
void onURC(const char* ln) {
#if DEBUG_MODEM_URC
  if (strcmp(ln, "OK") != 0 && strcmp(ln, "ERROR") != 0) {
    debugLog(ln);
  }
#endif

  switch (urcClassify(ln)) {
    case URC_RDY:            handleRdy();            break;
    case URC_POWER_DOWN:     resetModemState();      break;
    case URC_CPIN_NOT_READY: handleCpinNotReady();   break;
    case URC_CPIN_READY:     handleCpinReady();      break;
    case URC_CPIN_LOCKED:    handleCpinLocked();     break;
    case URC_CREG:           handleCreg(ln);         break;
    case URC_CIEV_OPERATOR:  handleCiev(ln);         break;

    case URC_CSQ: {
      /* Out-of-range values are not readings: unguarded, -900 lands in
         ctx.signal and comes back out in the PING reply. 99 is the modem's
         "not known or not detectable" and is not a reading either -- stored as
         31/99 it reaches the dashboard's sig/31 bar and draws full signal on a
         slot the modem cannot measure. 0 is what the rest of this firmware
         means by no reading. */
      int rssi = urcCsqRssi(ln);
      if (rssi == 99)     ctx.signal = 0;
      else if (rssi >= 0) ctx.signal = rssi;
      break;
    }

    case URC_COPS:
      if (extractQuotedString(ln, 0, ctx.op, sizeof(ctx.op))) {
        if (ctx.op[0]) ctx.net = true;
      }
      break;

    case URC_NONE:
    default:
      break;
  }
}

const char* cmdSmsGonder(const char* c) {
  const char* colon = strchr(c + 4, ':');
  if (colon) {
    char number[20];
    int numLen = colon - (c + 4);
    if (numLen > 0 && numLen < (int)sizeof(number)) {
      strncpy(number, c + 4, numLen);
      number[numLen] = '\0';

      at("AT+CMGF=1", 300);
      gsm.print("AT+CMGS=\"");
      gsm.print(number);
      gsm.println("\"");

      unsigned long promptStart = millis();
      bool promptFound = false;
      while (millis() - promptStart < 500) {
        if (gsm.available()) {
          char ch = gsm.read();
          if (ch == '>') {
            promptFound = true;
            break;
          }
        }
        WDT_RESET();
      }

      if (!promptFound) {
        return "ERR,no_prompt";
      }

      gsm.print(colon + 1);
      gsm.write(26);

      char* r = at("", SMS_SEND_TIMEOUT);
      return strstr(r, "OK") ? "OK" : "ERR,send_failed";
    }
  }
  return "ERR,bad_format";
}

const char* cmdSmsOku() {

  at("AT+CMGF=1", 300);
  const char* r = at("AT+CMGL=\"ALL\"", 5000, true);

  bool truncated = false;
  buildSmsList(r, atTruncated, responseBuf, RESPONSE_BUF_SIZE, &truncated);
  if (truncated) debugLog("smsoku: list truncated (sim may be full, clear it with smssil)");
  return responseBuf;
}

const char* cmdPortStatus() {
  char imei[IMEI_LEN + 1];
  char cachedIccid[ICCID_LEN + 1];
  char cachedPhone[PHONE_LEN + 1];

  getCachedImei(imei);
  loadSlotSIMInfo(currentSlot, cachedIccid, cachedPhone);

  PortInputs in;
  in.addr        = ctx.slaveAddr;
  in.simPresent  = ctx.sim;
  in.locked      = ctx.locked;
  in.net         = ctx.net;
  in.signal      = ctx.signal;
  in.imei        = imei;
  in.liveIccid   = ctx.iccid;
  in.cachedIccid = cachedIccid;
  in.cachedPhone = cachedPhone;
  in.imsi        = ctx.imsi;
  in.op          = ctx.op;

  static char buf[PORT_REPLY_BUF_SIZE];
  if (buildPortStatus(&in, buf, sizeof(buf)) < 0) return "ERR,port_status_too_long";
  return buf;
}

const char* cmdPing() {

  static char buf[32];
  snprintf(buf, sizeof(buf), "PING,%d,%d,%d,%02d",
           ctx.ready ? 1 : 0,
           ctx.sim ? 1 : 0,
           ctx.net ? 1 : 0,
           ctx.signal);
  return buf;
}

static char cmdResultBuf[128];

static const char* cardMaskResult() {
  formatCardMask(ctx.cardMask, MAX_SIM_SLOT, cmdResultBuf, sizeof(cmdResultBuf));
  return cmdResultBuf;
}

const char* cmd(const char* c) {

  if (strncmp(c, "sms:", 4) == 0) {
    return cmdSmsGonder(c);
  }
  else if (strcmp(c, "smsoku") == 0) {
    return cmdSmsOku();
  }
  else if (strncmp(c, "smssil:", 7) == 0) {

    at("AT+CMGF=1", 300);
    const char* arg = c + 7;
    char buf[24];
    char* r;
    if (strcmp(arg, "all") == 0) {
      r = at("AT+CMGD=1,4", 10000);
    } else {
      int idx = atoi(arg);
      if (idx < 1) return "ERR,bad_index";
      snprintf(buf, sizeof(buf), "AT+CMGD=%d", idx);
      r = at(buf, 5000);
    }
    return strstr(r, "OK") ? "OK" : "ERR,del_fail";
  }
  else if (strcmp(c, "reset") == 0) {
    resetModemState();
    char* r = at("AT+CFUN=1,1", 3000);
    return strstr(r, "OK") ? "OK" : "ERR,reset_fail";
  }
  else if (strcmp(c, "reset:eeprom") == 0) {

    /* EEPROM_MAGIC_LOC is the ADDRESS magic and is deliberately left alone.
       Clearing it made the board keep answering on its configured address until
       the next power cycle and then come back on 1 -- on a populated bus,
       several of them at once, recoverable only with physical access because
       setaddr is itself an rs-485 command. API.md documents this as clearing
       the slot table and the IMEI cache, which is what it now does. */
    eepromBegin();
    eepromPut(EEPROM_IMEI_MAGIC_LOC, 0x00);
    eepromPut(EEPROM_SLOT_MAGIC_LOC, 0x00);
    for (int i = 0; i < MAX_SIM_SLOT * SIM_TABLE_ENTRY_SIZE; i++) {
      eepromPut(SIM_TABLE_BASE + i, 0x00);
    }
    eepromCommit();
    resetModemState();
    char* r = at("AT+CFUN=1,1", 3000);
    return strstr(r, "OK") ? "OK" : "ERR,reset_fail";
  }
  else if (strncmp(c, "at:", 3) == 0) {

    const char* raw = at(c + 3, AT_DEFAULT_TIMEOUT, true);
    int j = 0;
    for (int i = 0; raw[i] && j < RESPONSE_BUF_SIZE - 1; i++) {
      if (raw[i] == '\r') continue;
      if (raw[i] == '\n') {
        if (j > 0 && responseBuf[j-1] != '|') responseBuf[j++] = '|';
      } else {
        responseBuf[j++] = raw[i];
      }
    }
    while (j > 0 && responseBuf[j-1] == '|') j--;
    responseBuf[j] = '\0';
    return responseBuf;
  }
  else if (strncmp(c, "setaddr:", 8) == 0) {
    int newAddr = atoi(c + 8);
    if (newAddr >= 1 && newAddr <= MAX_SLAVE_ADDR) {
      saveAddress(newAddr);
      snprintf(cmdResultBuf, sizeof(cmdResultBuf), "OK,%d", newAddr);
      return cmdResultBuf;
    } else {
      return "ERR,invalid_addr";
    }
  }
  else if (strcmp(c, "getaddr") == 0) {
    snprintf(cmdResultBuf, sizeof(cmdResultBuf), "ADDR,%d", ctx.slaveAddr);
    return cmdResultBuf;
  }
  else if (strcmp(c, "getPortStatus") == 0) {
    return cmdPortStatus();
  }
  else if (strcmp(c, "ping") == 0) {
    return cmdPing();
  }
  else if (strcmp(c, "eeprom") == 0) {
    logModemInfo();
    return "OK";
  }
  else if (strncmp(c, "setslot:", 8) == 0) {
    int slot = atoi(c + 8);
    if (slot >= 1 && slot <= MAX_SIM_SLOT) {
      debugLog(">>> SWITCHING SLOT (SOFT)...");

      at("AT+CFUN=0", 1000);
      delay(100);

      selectSimSlot(slot);
      saveSlotToEeprom(slot);

      delay(100);

      at("AT+CFUN=1", 2000);

      resetModemState();
      ctx.initDelayPending = true;
      ctx.slotSwitchPending = true;
      ctx.initDelayStart = millis();

      snprintf(cmdResultBuf, sizeof(cmdResultBuf), "OK,slot_%d", slot);
      return cmdResultBuf;
    } else {
      return "ERR,invalid_slot";
    }
  }
  else if (strcmp(c, "muxinfo") == 0) {

    snprintf(cmdResultBuf, sizeof(cmdResultBuf), "MUX,ch:%d,grp:%d,slots:%d",
             MUX_CHANNELS, EN_PIN_COUNT, MAX_SIM_SLOT);
    return cmdResultBuf;
  }
  else if (strcmp(c, "getslot") == 0) {
    snprintf(cmdResultBuf, sizeof(cmdResultBuf), "SLOT,%d", currentSlot);
    return cmdResultBuf;
  }
  /* Sweeps the mux and drops the active sim for ~1 ms. Do not poll with this.
     The slave's own periodic scan is guarded by !ctx.sim for the same reason. */
  else if (strcmp(c, "scancard") == 0) {
    ctx.cardMask = scanAllCards();
    ctx.lastCardScan = millis();
    return cardMaskResult();
  }
  /* Cached mask, no mux activity. This is the one polling must use. */
  else if (strcmp(c, "getcards") == 0) {
    return cardMaskResult();
  }
  else if (strcmp(c, "getlog") == 0) {
    if (logUsed == 0) return "LOG,0,";
    int pos = snprintf(responseBuf, RESPONSE_BUF_SIZE, "LOG,%d,", logUsed);
    int maxContent = RESPONSE_BUF_SIZE - pos - 10;
    int copyLen = (logUsed < maxContent) ? logUsed : maxContent;
    int start = (logHead - copyLen + LOG_RING_SIZE) % LOG_RING_SIZE;
    for (int i = 0; i < copyLen && pos < RESPONSE_BUF_SIZE - 1; i++) {
      char ch = logRing[(start + i) % LOG_RING_SIZE];
      responseBuf[pos++] = (ch == '\n') ? '|' : ch;
    }
    responseBuf[pos] = '\0';
    return responseBuf;
  }
  else if (strcmp(c, "?") == 0) {
    return "HELP,sms:NUM:MSG,smsoku,smssil:N|all,reset,reset:eeprom,at:CMD,setaddr:N,getaddr,getPortStatus,ping,eeprom,setslot:N,getslot,scancard,getcards,muxinfo,getlog";
  }
  snprintf(cmdResultBuf, sizeof(cmdResultBuf), "ERR,unknown_cmd:%.32s", c);
  return cmdResultBuf;
}

void loadAddress() {
  if (eepromCheckMagic(EEPROM_MAGIC_LOC, EEPROM_MAGIC)) {
    uint8_t addr = eepromGet(EEPROM_ADDR_LOC);
    if (addr >= 1 && addr <= MAX_SLAVE_ADDR) {
      ctx.slaveAddr = addr;
    }
  }
  /* No previous address after a boot: whatever eeprom holds is the only one. */
  slaveLinkInit(&link, ctx.slaveAddr);
}

void saveAddress(uint8_t addr) {
  eepromBegin();
  eepromPut(EEPROM_ADDR_LOC, addr);
  eepromSetMagic(EEPROM_MAGIC_LOC, EEPROM_MAGIC);
  eepromCommit();
  /* The old address stays acceptable briefly, so a retry of the setaddr that
     lost its ack still reaches the replay cache. */
  slaveLinkAddressChanged(&link, addr, millis());
  ctx.slaveAddr = addr;
}

void setup() {

  pinMode(RS485_DE, OUTPUT);
  RS485_RX();

  pinMode(MUX_S0, OUTPUT); digitalWrite(MUX_S0, LOW);
  pinMode(MUX_S1, OUTPUT); digitalWrite(MUX_S1, LOW);
  pinMode(MUX_S2, OUTPUT); digitalWrite(MUX_S2, LOW);

  for(int i = 0; i < EN_PIN_COUNT; i++) {
    pinMode(EN_PINS[i], OUTPUT);
    digitalWrite(EN_PINS[i], HIGH);
  }

  for(int i = 0; i < CD_EN_COUNT; i++) {
    pinMode(CD_EN_PINS[i], OUTPUT);
    digitalWrite(CD_EN_PINS[i], HIGH);
  }

  pinMode(CD_MUX_Z, INPUT_PULLUP);

  pinMode(SIM800_STATUS, INPUT_PULLDOWN);

  pinMode(LED_R, OUTPUT); digitalWrite(LED_R, LOW);
  pinMode(LED_G, OUTPUT); digitalWrite(LED_G, LOW);
  pinMode(LED_B, OUTPUT); digitalWrite(LED_B, LOW);

  Serial.begin(115200);
  debugLog(">>> SYSTEM STARTING...");

  loadSlotFromEeprom();
  selectSimSlot(currentSlot);

  GSM_BEGIN();

  pinMode(SIM800_POWER_KEY, OUTPUT);
  digitalWrite(SIM800_POWER_KEY, LOW);

  delay(500);

  bool modemAlive = (digitalRead(SIM800_STATUS) == HIGH);

  if (!modemAlive) {
    modemAlive = strstr(at("AT", 500), "OK") != NULL;
  }

  if (!modemAlive) {
    debugLog(">>> MODEM OFF, PULSING POWER KEY...");
    digitalWrite(SIM800_POWER_KEY, HIGH);
    delay(2000);
    digitalWrite(SIM800_POWER_KEY, LOW);
    debugLog(">>> POWER KEY RELEASED, MODEM STARTING...");
    delay(3000);
  } else {
    debugLog(">>> MODEM ALREADY ON, SKIPPING POWER KEY");
  }

  WDT_INIT();

  loadAddress();

  {
    char banner[64];
    snprintf(banner, sizeof(banner), "=== SIM800C [Addr:%d] v%d @%lu baud ===",
             ctx.slaveAddr, PROTO_VERSION, (unsigned long)GSM_BAUD);
    debugLog(banner);
  }

  ctx.initDelayPending = true;
  ctx.initDelayStart = millis();
}

void loop() {
  unsigned long now = millis();

  if (ctx.initDelayPending) {
    unsigned long delayMs = ctx.slotSwitchPending ? SLOT_SWITCH_DELAY : INIT_DELAY;
    if (now - ctx.initDelayStart > delayMs) {
      ctx.initDelayPending = false;
      ctx.slotSwitchPending = false;
      if (!ctx.ready) initModem();
    }
  }

  while (gsm.available()) {
    char c = gsm.read();
    if (c == '\n') {
      gsmBuf[gsmBufLen] = '\0';
      trimRight(gsmBuf, gsmBufLen);
      if (gsmBufLen > 0) onURC(gsmBuf);
      gsmBufLen = 0;
    }
    else if (c != '\r') {
      if (gsmBufLen < GSM_BUF_SIZE - 1) {
        gsmBuf[gsmBufLen++] = c;
      }
    }
  }

  while (Serial.available()) {
    if (link.len == 0) cmdStart = millis();

    char payload[MAX_CMD_LEN];
    SlaveLinkEvent ev = slaveLinkPush(&link, (uint8_t)Serial.read(), millis(),
                                      payload, sizeof(payload));

    if (ev == SLAVE_LINK_REPLAY) {
      sendWire(wireBuf, slaveLinkReplayFrame(&link, wireBuf, sizeof(wireBuf)));
    } else if (ev == SLAVE_LINK_COMMAND) {
      const char* response = cmd(payload);
      sendWire(wireBuf, slaveLinkReply(&link, response, wireBuf, sizeof(wireBuf)));
    }

    /* One frame per pass when the master is talking faster than the commands
       run; the rest of loop() still has to get a turn. */
    if (ev != SLAVE_LINK_NONE && millis() - cmdStart > 1000) {
      while (Serial.available()) Serial.read();
      break;
    }
  }

  if (link.len > 0 && millis() - cmdStart > CMD_TIMEOUT) {
    slaveLinkResetRx(&link);
  }

  /* A card appearing ends the backoff, so the next empty slot starts over. */
  /* now, not 0. The comparison below is the wrap-safe signed-difference idiom,
     which only holds while the two values are less than 2^31 apart; a fixed 0
     sentinel breaks that for the 24.8 days after millis() passes 2^31, and the
     CFUN toggle is what makes a SIM800 re-read a hot-inserted card. */
  if (ctx.sim) { cfunBackoff = MODEM_CHECK_INTERVAL; nextCfunRetry = now; }

  unsigned long checkInterval = ctx.ready ? MODEM_CHECK_INTERVAL : MODEM_INIT_RETRY;
  if (!ctx.initDelayPending && now - ctx.lastCheck > checkInterval) {
    ctx.lastCheck = now;
    if (strstr(at("AT+CSQ", 300), "OK")) {
      if (!ctx.ready) {
        debugLog(">>> MODEM BACK");
        initModem();
      } else if (modemResetUnseen(now)) {
        debugLog(">>> MODEM RESET UNSEEN, RECONFIGURING");
        resetModemState();
        initModem();
      } else if (ctx.net && (ctx.op[0] == '\0' ||
                             now - ctx.lastOpQuery > OP_REFRESH_INTERVAL)) {

        ctx.lastOpQuery = now;
        at("AT+COPS?", 600);
      } else if (!ctx.sim && (long)(now - nextCfunRetry) >= 0) {
        /* Toggling the radio is how a SIM800 re-reads a hot-inserted card, so
           this has a purpose -- but an empty slot is the normal state for most
           of a 32-slot bank, and without a backoff it ran every second forever.
           The timeouts match what setslot budgets for the same two commands;
           at 500 each the branch could outlast the master's ping window and
           get a healthy slave declared offline. */
        debugLog(">>> NO SIM, CFUN RETRY");
        at("AT+CFUN=0", 1000);
        delay(100);
        at("AT+CFUN=1", 2000);
        at("AT+CPIN?", 500);
        cfunBackoff = (cfunBackoff < CFUN_BACKOFF_MAX) ? cfunBackoff * 2 : CFUN_BACKOFF_MAX;
        nextCfunRetry = millis() + cfunBackoff;
      }
    } else if (ctx.ready) {
      debugLog(">>> MODEM NOT RESPONDING");
      resetModemState();
    }
  }

  if (ctx.simReadPending && ctx.ready) {
    ctx.simReadPending = false;
    if (ctx.iccid[0] == '\0') readIccid();
    if (ctx.iccid[0] != '\0' && ctx.imsi[0] == '\0') {
      readImsi(ctx.imsi);
    }
  }

  if (!ctx.sim && now - ctx.lastCardScan > CARD_SCAN_INTERVAL) {
    ctx.lastCardScan = now;
    ctx.cardMask = scanAllCards();
  }

  if (ctx.ussdPending && ctx.ready && ctx.net) {
    ctx.ussdPending = false;
    fetchSIMInfo();
  }

  if (ctx.phonePending && ctx.ready && ctx.net &&
      ctx.ussdRetries < USSD_MAX_RETRY &&
      /* millis(), not the now captured at the top of loop(): startUssdQuery may
         already have run this pass, blocking ten seconds and stamping
         lastUssdRetry with a time LATER than now. The subtraction then
         underflows, the interval never applies, and the retries run back to
         back -- long enough for the master to declare a healthy slave gone. */
      millis() - ctx.lastUssdRetry > USSD_RETRY_INTERVAL) {
    ctx.phonePending = false;
    ctx.ussdRetries++;
    ctx.ussdPending = true;
  }

  /* Three states on a three-colour LED. Driving red LOW in both branches left
     "no card" and "card but no network" looking the same from across the room,
     with a whole channel wired up and never lit. */
  digitalWrite(LED_G, (ctx.sim && ctx.net)  ? HIGH : LOW);   /* registered */
  digitalWrite(LED_B, (ctx.sim && !ctx.net) ? HIGH : LOW);   /* card, no network */
  digitalWrite(LED_R, !ctx.sim              ? HIGH : LOW);   /* no card */

  WDT_RESET();
}

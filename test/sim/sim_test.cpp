/* The slave firmware, running.
 *
 * Not a unit test: firmware/slave/src/main.cpp's own setup() and loop() execute
 * here against a modelled board -- multiplexer fabric, card slots, emulated
 * eeprom -- and a SIM800C that answers AT commands. The master half is the real
 * wire code, so the two talk over an in-memory RS-485 bus.
 *
 * It exists because nothing else in this tree can reach the paths that only run
 * on hardware, and because two of the mistakes that would damage a board are
 * visible only in the ORDER of GPIO writes: two multiplexer enables low at
 * once, or the shared address lines moving while a SIM is live. The board model
 * counts both, so every scenario below is also a check that the firmware never
 * does either.
 */
#include "sim_board.h"
#include "../../firmware/slave/src/slot_map.h"
#include "../../firmware/slave/src/eeprom_map.h"
#include <EEPROM.h>
#include "fake_modem.h"
#include <Arduino.h>
#include "protocol.h"
#include "../../firmware/slave/src/board_pins.h"
#include <stdio.h>
#include <string.h>
#include "../harness.h"

extern void setup(void);
extern void loop(void);

/* ------------------------------------------------------------ the RS-485 bus */

static int masterSeq = 0;

/* Puts a command on the bus and runs the slave until it answers. */
static int masterCall(uint8_t addr, const char* body, char* out, size_t outSize,
                      unsigned long budgetMs) {
  char inner[CMD_FRAME_BUF_SIZE];
  uint8_t seq = (uint8_t)(masterSeq++ & 0xFF);
  int n = protoBuildFrame(inner, sizeof(inner), addr, seq, body);
  if (n < 0) return -1;

  uint8_t enc[COBS_ENCODE_BUF_SIZE];
  size_t e = cobsEncode((const uint8_t*)inner, (size_t)n, enc);
  char wire[COBS_ENCODE_BUF_SIZE + 1];
  memcpy(wire, enc, e);
  wire[e] = (char)COBS_DELIMITER;
  Serial.simFeed(wire, e + 1);

  unsigned long end = millis() + budgetMs;
  char rx[COBS_ENCODE_BUF_SIZE + 8];
  size_t rxLen = 0;

  while (millis() < end) {
    loop();
    simTick(1);
    rxLen += Serial.simTakeTx(rx + rxLen, sizeof(rx) - rxLen);
    for (size_t i = 0; i < rxLen; i++) {
      if ((uint8_t)rx[i] != COBS_DELIMITER) continue;
      uint8_t dec[FRAME_BUF_SIZE];
      size_t d = cobsDecode((const uint8_t*)rx, i, dec, sizeof(dec) - 1);
      uint8_t a, s;
      if (d && protoParseFrame((const char*)dec, d, &a, &s, out, outSize) &&
          a == addr && s == seq) return 1;
      memmove(rx, rx + i + 1, rxLen - i - 1);
      rxLen -= i + 1;
      i = (size_t)-1;
    }
  }
  return 0;
}

static void run(unsigned long ms) {
  unsigned long end = millis() + ms;
  while (millis() < end) { loop(); simTick(1); }
}

static void bootSlave(void) {
  simBoardInit();
  fakeModemInit();
  simSetAdvance([](unsigned long){ fakeModemTick(); });
  masterSeq = 0;

  fakeModem.iccid[1] = "8990011111111111111";
  fakeModem.imsi[1]  = "286011111111111";
  fakeModem.phone[1] = "5321111111";
  fakeModem.iccid[5] = "8990055555555555555";
  fakeModem.iccid[18] = "8990018888888888888";
  fakeModem.imsi[18]  = "286018888888888";
  fakeModem.phone[18] = "5328888888";
  fakeModem.imsi[5]  = "286015555555555";
  fakeModem.phone[5] = "5325555555";

  simBoard.card[0] = true;    /* slot 1  */
  simBoard.card[4] = true;    /* slot 5  */
  simBoard.card[17] = true;   /* slot 18 */

  setup();
  run(6000);
}

/* Every scenario ends here: nothing may have put two cards on one bus, and
   nothing may have switched a live one. */
static void assertBoardSafe(const char* what) {
  char m[128];
  snprintf(m, sizeof(m), "%s: never two SIM multiplexers enabled at once", what);
  eqi(m, simBoard.enViolations, 0);
  snprintf(m, sizeof(m), "%s: never two card-detect multiplexers at once", what);
  eqi(m, simBoard.cdViolations, 0);
  snprintf(m, sizeof(m), "%s: the address lines never moved with a SIM live", what);
  eqi(m, simBoard.liveSwitches, 0);
}

/* ---------------------------------------------------------------- scenarios */

static void test_boot(void) {
  printf("--- the slave boots and brings the modem up ---\n");
  bootSlave();

  ok("the modem was configured", fakeModem.commandsSeen > 5);
  eqi("  and its CREG URC mode was set to 1", fakeModem.cregMode, 1);
  ok("  echo was turned off", !fakeModem.echo);
  eqi("  slot 1 is the one connected", simBoard.simSlotConnected, 1);
  ok("  the RS-485 driver is left receiving", simPinOut[RS485_DE] == LOW);
  assertBoardSafe("boot");
}

static void test_master_talks_to_it(void) {
  printf("--- the master gets a PORT reply over the wire ---\n");
  bootSlave();
  char resp[RESPONSE_BUF_SIZE];

  eqi("ping is answered", masterCall(1, "ping", resp, sizeof(resp), 4000), 1);
  ok("  it is a PING record", strncmp(resp, "PING,", 5) == 0);

  eqi("getPortStatus is answered", masterCall(1, "getPortStatus", resp, sizeof(resp), 4000), 1);
  printf("      %s\n", resp);
  ok("  it is a PORT record", strncmp(resp, "PORT,", 5) == 0);
  ok("  carrying slot 1's iccid", strstr(resp, "8990011111111111111") != NULL);
  ok("  and the modem's imei", strstr(resp, "358901234567890") != NULL);
  assertBoardSafe("master exchange");
}

static void test_slot_switch(void) {
  printf("--- switching slots reaches a different card ---\n");
  bootSlave();
  char resp[RESPONSE_BUF_SIZE];

  /* Slot 18 on purpose: SLOT_MAP puts slots 1 and 5 both in mux group 0, so a
     switch between them never asks two multiplexers to be enabled and the
     "never two at once" check below could not fail. Slot 18 is in group 2. */
  eqi("setslot:18 is accepted", masterCall(1, "setslot:18", resp, sizeof(resp), 6000), 1);
  ok("  the answer is not an error", strncmp(resp, "ERR", 3) != 0);
  eqi("  slot 18 is now the one connected", simBoard.simSlotConnected, 18);
  eqi("  and it is reached through a different mux group",
      SLOT_GROUP(17), 2);

  run(8000);
  eqi("getPortStatus answers", masterCall(1, "getPortStatus", resp, sizeof(resp), 6000), 1);
  printf("      %s\n", resp);
  ok("  and reports slot 18's iccid", strstr(resp, "8990018888888888888") != NULL);
  ok("  not slot 1's", strstr(resp, "8990011111111111111") == NULL);

  eqi("getslot agrees", masterCall(1, "getslot", resp, sizeof(resp), 4000), 1);
  eq("  ", resp, "SLOT,18");
  assertBoardSafe("slot switch");
}

static void test_card_scan(void) {
  printf("--- the card scan finds exactly the cards that are there ---\n");
  bootSlave();
  char resp[RESPONSE_BUF_SIZE];

  eqi("scancard is answered", masterCall(1, "scancard", resp, sizeof(resp), 8000), 1);
  printf("      %s\n", resp);
  ok("  it is a CARDS record", strncmp(resp, "CARDS,", 6) == 0);

  /* Compared as a set, not with strstr: "1" matches inside "18", so substring
     checks pass when the sweep invents a slot or drops one. */
  bool reported[SIM_SLOTS + 1] = { false };
  int listed = 0;
  for (const char* p = resp + 6; *p; ) {
    if (*p < '0' || *p > '9') { p++; continue; }
    int v = 0;
    while (*p >= '0' && *p <= '9') v = v * 10 + (*p++ - '0');
    if (v >= 1 && v <= SIM_SLOTS) { reported[v] = true; listed++; }
  }
  int wrong = 0;
  for (int slot = 1; slot <= SIM_SLOTS; slot++) {
    if (reported[slot] != simBoard.card[slot - 1]) {
      printf("      slot %d: reported %d, really %d\n",
             slot, reported[slot], simBoard.card[slot - 1]);
      wrong++;
    }
  }
  ok("  the set reported is exactly the set on the board", wrong == 0);
  eqi("  and it is three slots", listed, 3);

  eqi("  and the live slot is restored afterwards", simBoard.simSlotConnected, 1);
  assertBoardSafe("card scan");
}

/* Two halves of the same story.
 *
 * A reset during an SMS read normally still gets noticed: at() returns at the
 * "OK" and leaves the RDY in the port, and loop()'s own reader picks it up on
 * the next pass. That is the primary recovery and the first case checks it.
 *
 * The CREG probe is for when that does not happen -- the announcement never
 * arrives, or an at() flushes the port at the wrong moment. Then AT+CSQ keeps
 * answering OK, ctx.ready stays true, and nothing else would ever look. */
static void test_reset_announced(void) {
  printf("--- a modem reset that still announced itself ---\n");
  bootSlave();
  char resp[RESPONSE_BUF_SIZE];

  fakeModem.resetAfterCmgl = true;
  eqi("smsoku is answered", masterCall(1, "smsoku", resp, sizeof(resp), 8000), 1);
  eqi("  the modem reset during the read", fakeModem.resetCount, 1);
  eqi("  and came back with its URC mode cleared", fakeModem.cregMode, 0);

  /* The RDY is still sitting in the port; loop() reads it on the next pass. */
  run(9000);
  eqi("loop()'s own reader caught the RDY and reconfigured it",
      fakeModem.cregMode, 1);
  ok("  without a second reset", fakeModem.resetCount == 1);
  assertBoardSafe("announced reset");
}

static void test_unseen_modem_reset(void) {
  printf("--- a modem reset nobody saw ---\n");
  bootSlave();
  char resp[RESPONSE_BUF_SIZE];

  eqi("the modem starts configured", fakeModem.cregMode, 1);
  int resetsBefore = fakeModem.resetCount;

  fakeModem.loseRdy = true;          /* nothing announces it */
  fakeModem.resetAfterCmgl = true;
  eqi("smsoku is answered", masterCall(1, "smsoku", resp, sizeof(resp), 8000), 1);
  eqi("  the modem did reset during the read", fakeModem.resetCount, resetsBefore + 1);
  eqi("  and came back with its URC mode cleared", fakeModem.cregMode, 0);

  /* The probe runs on its own 30 s cadence. */
  run(40000);
  eqi("within the probe interval the slave reconfigures the modem",
      fakeModem.cregMode, 1);
  ok("  without power-cycling it", fakeModem.resetCount == resetsBefore + 1);

  eqi("and it still answers the master", masterCall(1, "ping", resp, sizeof(resp), 4000), 1);
  assertBoardSafe("unseen reset");
}

/* The other half of the same fix: an SMS body that says RDY must NOT be taken
   for the modem announcing a reboot. */
static void test_sms_body_cannot_reset_the_modem(void) {
  printf("--- an SMS body saying RDY changes nothing ---\n");
  bootSlave();
  char resp[RESPONSE_BUF_SIZE];

  fakeModem.sms[0] = (FakeSms){ "+447700900111", "24/01/15,10:30:00+08", "RDY" };
  fakeModem.sms[1] = (FakeSms){ "+447700900222", "24/01/15,10:31:00+08", "+CPIN: SIM PIN" };
  fakeModem.smsCount = 2;

  eqi("the list comes back", masterCall(1, "smsoku", resp, sizeof(resp), 8000), 1);
  ok("  with both messages", strstr(resp, "SMS,02") != NULL);
  ok("  the \"RDY\" body survived intact", strstr(resp, "3:RDY") != NULL);

  eqi("the modem was not reconfigured", fakeModem.resetCount, 0);
  eqi("  its URC mode is untouched", fakeModem.cregMode, 1);

  eqi("the port still reports a working card",
      masterCall(1, "getPortStatus", resp, sizeof(resp), 4000), 1);
  ok("  not locked by the body that said SIM PIN", strstr(resp, ",locked,") == NULL);
  assertBoardSafe("hostile sms");
}

/* A message body is text somebody else wrote. The modem's own end-of-response
   markers are ordinary words, so a body line that reads "OK" ends the read and
   every later record is never seen -- with the count still claiming a complete
   list and no truncation marker to say otherwise. */
static void test_sms_body_cannot_end_the_read(void) {
  printf("--- an SMS body that looks like a response terminator ---\n");
  char resp[RESPONSE_BUF_SIZE];

  const char* bodies[] = { "second", "OK", "ERROR", "+CME ERROR: 100", " OK", "hello OK there" };
  for (unsigned b = 0; b < sizeof(bodies)/sizeof(bodies[0]); b++) {
    bootSlave();
    for (int i = 0; i < 5; i++)
      fakeModem.sms[i] = (FakeSms){ "+447700900111", "24/01/15,10:30:00+08",
                                    i == 1 ? bodies[b] : "plain" };
    fakeModem.smsCount = 5;

    resp[0] = '\0';
    ok("the slave answered smsoku", masterCall(1, "smsoku", resp, sizeof(resp), 8000) == 1);
    char what[96];
    snprintf(what, sizeof(what), "body \"%s\": all five records come back", bodies[b]);
    ok(what, strncmp(resp, "SMS,05", 6) == 0);
    if (strncmp(resp, "SMS,05", 6) != 0) printf("      got %.40s\n", resp);
  }
  assertBoardSafe("hostile sms body");
}

/* "reset:eeprom" is documented as clearing the slot table and the IMEI cache.
   The address is neither, and a board that forgets it comes back on address 1
   at the next power cycle -- on a populated bus, several of them at once. */
static void test_reset_eeprom_keeps_the_address(void) {
  printf("--- reset:eeprom does not forget the address ---\n");
  char resp[RESPONSE_BUF_SIZE];
  bootSlave();

  eqi("setaddr:5 is accepted", masterCall(1, "setaddr:5", resp, sizeof(resp), 4000), 1);
  eq("  the slave acks from the old address", resp, "OK,5");
  eqi("  and the address magic is written", simEeprom[EEPROM_MAGIC_LOC], EEPROM_MAGIC);
  eqi("  with the address itself", simEeprom[EEPROM_ADDR_LOC], 5);

  /* Fill a slot record so the wipe has something legitimate to do. */
  masterCall(5, "getPortStatus", resp, sizeof(resp), 4000);

  eqi("reset:eeprom is accepted", masterCall(5, "reset:eeprom", resp, sizeof(resp), 8000), 1);
  eqi("  the slot table really is cleared", simEeprom[SIM_TABLE_BASE], 0x00);
  eqi("  the imei cache magic is cleared", simEeprom[EEPROM_IMEI_MAGIC_LOC], 0x00);

  eqi("  but the ADDRESS magic survives", simEeprom[EEPROM_MAGIC_LOC], EEPROM_MAGIC);
  eqi("  and so does the address", simEeprom[EEPROM_ADDR_LOC], 5);
  assertBoardSafe("reset:eeprom");
}

/* A card pulled while at() is reading an sms list leaves ctx.sim stuck true:
   the URC that would have cleared it arrives inside a window the reader skips,
   and the only other AT+CPIN? sits behind "else if (!ctx.sim)". The port then
   reports the absent card's identity for as long as it is powered. */
static void test_card_pulled_during_sms_read(void) {
  printf("--- a card pulled while the list is being read ---\n");
  char resp[RESPONSE_BUF_SIZE];
  bootSlave();

  masterCall(1, "getPortStatus", resp, sizeof(resp), 4000);
  ok("the port starts ready with the card's iccid",
     strstr(resp, "8990011111111111111") != NULL && strstr(resp, ",ready,") != NULL);

  fakeModem.sms[0] = (FakeSms){ "+447700900111", "24/01/15,10:30:00+08", "hi" };
  fakeModem.smsCount = 1;
  fakeModem.ejectDuringCmgl = true;      /* the card leaves mid-reply */
  masterCall(1, "smsoku", resp, sizeof(resp), 8000);
  ok("the card is gone from the modem", !fakeModem.simPresent);

  /* Give the periodic probe a couple of visits. */
  run(70000);
  resp[0] = '\0';
  ok("the slave answered getPortStatus",
     masterCall(1, "getPortStatus", resp, sizeof(resp), 4000) == 1);
  printf("      %s\n", resp);
  ok("the port no longer claims a card", strstr(resp, ",ready,") == NULL);
  ok("  and does not report the absent card's iccid",
     strstr(resp, "8990011111111111111") == NULL);
  assertBoardSafe("card pulled mid-read");
}

int main(void) {
  RUN(test_boot);
  RUN(test_master_talks_to_it);
  RUN(test_slot_switch);
  RUN(test_card_scan);
  RUN(test_sms_body_cannot_end_the_read);
  RUN(test_reset_eeprom_keeps_the_address);
  RUN(test_card_pulled_during_sms_read);
  RUN(test_reset_announced);
  RUN(test_unseen_modem_reset);
  RUN(test_sms_body_cannot_reset_the_modem);
  return H_REPORT();
}

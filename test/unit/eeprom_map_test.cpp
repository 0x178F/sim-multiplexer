/* firmware/slave/src/eeprom_map.cpp
 *
 * Two things: that the layout regions are disjoint and inside the 1024-byte
 * emulated eeprom, and that the record codec round-trips. An overlap is
 * silent -- slot 1's iccid over the imei magic makes the board re-read the
 * modem on every boot without saying why. */
#include "../../firmware/slave/src/eeprom_map.h"
#include <stdio.h>
#include <string.h>
#include "../harness.h"

#define MAX_SIM_SLOT 32

static uint8_t img[EEPROM_CAPACITY];
static int oob = 0;

static uint8_t fakeGet(int loc) {
  if (loc < 0 || loc >= EEPROM_CAPACITY) { oob++; return 0; }
  return img[loc];
}
static void fakePut(int loc, uint8_t v) {
  if (loc < 0 || loc >= EEPROM_CAPACITY) { oob++; return; }
  img[loc] = v;
}

static void test_layout(void) {
  printf("--- layout: regions do not overlap ---\n");

  struct { int at; int len; const char* name; } r[] = {
    { EEPROM_ADDR_LOC,       1,         "addr" },
    { EEPROM_MAGIC_LOC,      1,         "addr magic" },
    { EEPROM_IMEI_LOC,       IMEI_LEN,  "imei" },
    { EEPROM_IMEI_MAGIC_LOC, 1,         "imei magic" },
    { EEPROM_SLOT_LOC,       1,         "slot" },
    { EEPROM_SLOT_MAGIC_LOC, 1,         "slot magic" },
    { SIM_TABLE_BASE,        MAX_SIM_SLOT * SIM_TABLE_ENTRY_SIZE, "sim table" },
  };
  const int n = (int)(sizeof(r) / sizeof(r[0]));

  int overlap = 0;
  for (int i = 0; i < n; i++) {
    for (int j = i + 1; j < n; j++) {
      int a1 = r[i].at, a2 = a1 + r[i].len;
      int b1 = r[j].at, b2 = b1 + r[j].len;
      if (a1 < b2 && b1 < a2) {
        printf("      OVERLAP: %s [%d,%d) with %s [%d,%d)\n",
               r[i].name, a1, a2, r[j].name, b1, b2);
        overlap++;
      }
    }
  }
  ok("no region overlaps another", overlap == 0);

  int last = 0;
  for (int i = 0; i < n; i++) {
    int end = r[i].at + r[i].len;
    if (end > last) last = end;
    ok(r[i].name, r[i].at >= 0 && end <= EEPROM_CAPACITY);
  }
  printf("      used: %d / %d bytes\n", last, EEPROM_CAPACITY);
  ok("all of it fits the emulated eeprom", last <= EEPROM_CAPACITY);

  ok("one more byte of ICCID_LEN OVERFLOWS the table (the comment's warning)",
     SIM_TABLE_BASE + MAX_SIM_SLOT * (SIM_TABLE_ENTRY_SIZE + 1) > EEPROM_CAPACITY);
}

static void test_slot_addr(void) {
  printf("--- simTableAddr ---\n");
  eqi("slot 1 sits at the table base", simTableAddr(1), SIM_TABLE_BASE);
  eqi("slot 2 is one record further",  simTableAddr(2), SIM_TABLE_BASE + SIM_TABLE_ENTRY_SIZE);

  int adjacent = 1;
  for (int s = 1; s < MAX_SIM_SLOT; s++)
    if (simTableAddr(s + 1) - simTableAddr(s) != SIM_TABLE_ENTRY_SIZE) adjacent = 0;
  ok("consecutive slots are exactly one record apart", adjacent);

  int lastByte = simTableAddr(MAX_SIM_SLOT) + SIM_TABLE_ENTRY_SIZE - 1;
  printf("      last byte of the last slot: %d\n", lastByte);
  ok("the last slot's last byte is inside the eeprom", lastByte < EEPROM_CAPACITY);
  ok("the first slot does not sit on the layout above it",
     simTableAddr(1) > EEPROM_SLOT_MAGIC_LOC);
}

static void test_string_codec(void) {
  printf("--- string write/read ---\n");
  memset(img, 0xFF, sizeof(img));
  oob = 0;
  char out[64];

  eepromWriteString(fakePut, 100, "8990011234567890123", ICCID_LEN);
  eepromReadString(fakeGet, 100, ICCID_LEN, out);
  eq("ICCID round-trip", out, "8990011234567890123");

  eepromWriteString(fakePut, 200, "123456789012345678901", ICCID_LEN);
  eepromReadString(fakeGet, 200, ICCID_LEN, out);
  eq("a full-maxLen string is stored without a terminator", out, "123456789012345678901");
  eqi("  length read back", (int)strlen(out), ICCID_LEN);

  eepromWriteString(fakePut, 300, "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAA", 10);
  eepromReadString(fakeGet, 300, 10, out);
  eqi("a long string is truncated to maxLen", (int)strlen(out), 10);
  ok("  the truncated byte was not written", img[310] == 0xFF);

  eepromWriteString(fakePut, 400, "", PHONE_LEN);
  eepromReadString(fakeGet, 400, PHONE_LEN, out);
  eq("an empty string reads back empty", out, "");
  int allZero = 1;
  for (int i = 0; i < PHONE_LEN; i++) if (img[400 + i] != 0) allZero = 0;
  ok("  the whole field is zeroed", allZero);

  eepromWriteString(fakePut, 500, "5551234567", PHONE_LEN);
  eepromWriteString(fakePut, 500, "555", PHONE_LEN);
  eepromReadString(fakeGet, 500, PHONE_LEN, out);
  eq("writing a shorter value hides the old tail", out, "555");
  int tailZero = 1;
  for (int i = 3; i < PHONE_LEN; i++) if (img[500 + i] != 0) tailZero = 0;
  ok("  the tail really is zeroed", tailZero);

  memset(img + 600, 'X', 20);
  img[605] = 0;
  eepromReadString(fakeGet, 600, 20, out);
  eq("the read stops at the first zero", out, "XXXXX");

  eqi("no out-of-range access", oob, 0);

  struct { char buf[ICCID_LEN + 1]; char canary[4]; } g;
  memset(&g, 0x7E, sizeof(g));
  eepromReadString(fakeGet, 200, ICCID_LEN, g.buf);
  ok("the terminator sits at out[maxLen]", g.buf[ICCID_LEN] == '\0');
  ok("never writes past the buffer",
     g.canary[0] == 0x7E && g.canary[1] == 0x7E &&
     g.canary[2] == 0x7E && g.canary[3] == 0x7E);
}

static void test_slot_isolation(void) {
  printf("--- slot isolation ---\n");
  memset(img, 0, sizeof(img));
  char iccid[ICCID_LEN + 1], phone[PHONE_LEN + 1];

  for (int s = 1; s <= MAX_SIM_SLOT; s++) {
    char ic[32], ph[32];
    snprintf(ic, sizeof(ic), "ICCID%d", s);
    snprintf(ph, sizeof(ph), "PH%d", s);
    int base = simTableAddr(s);
    eepromWriteString(fakePut, base, ic, ICCID_LEN);
    eepromWriteString(fakePut, base + ICCID_LEN, ph, PHONE_LEN);
  }

  int allMatch = 1;
  for (int s = 1; s <= MAX_SIM_SLOT; s++) {
    char ic[32], ph[32];
    snprintf(ic, sizeof(ic), "ICCID%d", s);
    snprintf(ph, sizeof(ph), "PH%d", s);
    int base = simTableAddr(s);
    eepromReadString(fakeGet, base, ICCID_LEN, iccid);
    eepromReadString(fakeGet, base + ICCID_LEN, PHONE_LEN, phone);
    if (strcmp(iccid, ic) != 0 || strcmp(phone, ph) != 0) {
      printf("      slot %d corrupted: \"%s\"/\"%s\"\n", s, iccid, phone);
      allMatch = 0;
    }
  }
  ok("all 32 slots keep their own value", allMatch);

  int mid = 16;
  eepromWriteString(fakePut, simTableAddr(mid), "999999999999999999999", ICCID_LEN);
  eepromWriteString(fakePut, simTableAddr(mid) + ICCID_LEN, "9999999999", PHONE_LEN);

  eepromReadString(fakeGet, simTableAddr(mid - 1), ICCID_LEN, iccid);
  eq("the previous slot is intact", iccid, "ICCID15");
  eepromReadString(fakeGet, simTableAddr(mid + 1), ICCID_LEN, iccid);
  eq("the next slot is intact", iccid, "ICCID17");

  eepromWriteString(fakePut, simTableAddr(1), "111111111111111111111", ICCID_LEN);
  ok("writing slot 1 does not touch the slot magic byte",
     img[EEPROM_SLOT_MAGIC_LOC] == 0);
  eqi("no out-of-range access", oob, 0);
}

/* Erased flash reads 0xFF. The slot table is the only region with no magic
   byte, so nothing else can tell an untouched record from a written one -- the
   read has to. An untouched record used to come back as ICCID_LEN bytes of
   0xFF, which is a non-empty string, and cmdPortStatus then reported the port
   as "ready" with a phone number made of 0xFF. */
static void test_erased_record(void) {
  printf("--- an untouched record reads back empty ---\n");
  memset(img, 0xFF, sizeof(img));
  oob = 0;
  char iccid[ICCID_LEN + 1], phone[PHONE_LEN + 1];

  int base = simTableAddr(1);
  eepromReadString(fakeGet, base, ICCID_LEN, iccid);
  eepromReadString(fakeGet, base + ICCID_LEN, PHONE_LEN, phone);
  eq("an erased iccid record is the empty string", iccid, "");
  eq("an erased phone record is the empty string", phone, "");
  ok("  so a caller testing phone[0] sees nothing cached", phone[0] == '\0');

  int nonEmpty = 0;
  for (int s = 1; s <= MAX_SIM_SLOT; s++) {
    eepromReadString(fakeGet, simTableAddr(s), ICCID_LEN, iccid);
    eepromReadString(fakeGet, simTableAddr(s) + ICCID_LEN, PHONE_LEN, phone);
    if (iccid[0] || phone[0]) nonEmpty++;
  }
  ok("every slot of a factory-erased eeprom reads empty", nonEmpty == 0);

  eepromReadString(fakeGet, EEPROM_IMEI_LOC, IMEI_LEN, iccid);
  eq("an erased imei reads empty too", iccid, "");

  /* A written record still reads back, and a shorter rewrite must not let the
     erased tail reappear as data. */
  memset(img, 0xFF, sizeof(img));
  eepromWriteString(fakePut, base, "8990011234567890123", ICCID_LEN);
  eepromReadString(fakeGet, base, ICCID_LEN, iccid);
  eq("a written record is unaffected", iccid, "8990011234567890123");

  eepromWriteString(fakePut, base, "899", ICCID_LEN);
  eepromReadString(fakeGet, base, ICCID_LEN, iccid);
  eq("a shorter rewrite hides the old tail", iccid, "899");

  /* 0xFF in the middle ends the string, the same as a zero would. Nothing
     stored here is anything but digits, so this cannot cut a real value. */
  memset(img, 0xFF, sizeof(img));
  img[700] = '1'; img[701] = '2'; img[702] = 0xFF; img[703] = '9';
  eepromReadString(fakeGet, 700, 10, iccid);
  eq("0xFF ends the string mid-record", iccid, "12");

  eqi("no out-of-range access", oob, 0);
}

int main(void) {
  RUN(test_layout);
  RUN(test_slot_addr);
  RUN(test_erased_record);
  RUN(test_string_codec);
  RUN(test_slot_isolation);
  return H_REPORT();
}

/* firmware/master/src/wire_parse.cpp
 *
 * PORT carries eleven fields and a one-place shift is silent: the iccid lands
 * in the imsi and nothing complains. Every field is asserted against its
 * member. */
#include "../../firmware/master/src/wire_parse.h"
#include <stdio.h>
#include <string.h>
#include "../harness.h"

static void test_parseField(void) {
  printf("--- parseField ---\n");
  char out[16];

  parseField("a,b,c", 0, out, sizeof(out)); eq("first field", out, "a");
  parseField("a,b,c", 1, out, sizeof(out)); eq("middle field", out, "b");
  parseField("a,b,c", 2, out, sizeof(out)); eq("last field (no trailing comma)", out, "c");

  parseField("a,b,c", 3, out, sizeof(out)); eq("missing field -> empty", out, "");
  parseField("a,b,c", 9, out, sizeof(out)); eq("field far past the end -> empty", out, "");

  parseField("a,,c", 1, out, sizeof(out));  eq("empty field -> empty", out, "");
  parseField("", 0, out, sizeof(out));      eq("empty input -> empty", out, "");
  parseField("tek", 0, out, sizeof(out));   eq("single field, no comma", out, "tek");
  parseField("a,b,", 2, out, sizeof(out));  eq("nothing after a trailing comma", out, "");

  char small[5];
  parseField("abcdefgh,x", 0, small, sizeof(small));
  eq("a field that does not fit is TRUNCATED, not rejected", small, "abcd");

  /* The boundary the clamp exists for: a field of exactly outSize characters.
     One relational operator out and this writes outSize bytes plus a
     terminator, one past the end. Longer fields cannot show that. */
  struct { char buf[5]; char edge[4]; } b;
  memset(&b, 0x7E, sizeof(b));
  parseField("abcde,x", 0, b.buf, sizeof(b.buf));
  eq("a field of exactly outSize characters is clamped to outSize-1", b.buf, "abcd");
  ok("  and the byte after the buffer is untouched", b.edge[0] == 0x7E);

  int over = 0;
  char src[40];
  for (int len = 1; len <= 20; len++) {
    struct { char buf[8]; char edge[8]; } g;
    memset(&g, 0x7E, sizeof(g));
    memset(src, 'a', len); src[len] = ',';  src[len + 1] = 'x'; src[len + 2] = '\0';
    parseField(src, 0, g.buf, sizeof(g.buf));
    if (strlen(g.buf) >= sizeof(g.buf)) over++;
    for (int k = 0; k < 8; k++) if (g.edge[k] != 0x7E) { over++; break; }
  }
  ok("no field length writes past the buffer", over == 0);

  struct { char buf[5]; char canary[4]; } g;
  memset(&g, 0x7E, sizeof(g));
  parseField("aaaaaaaaaaaaaaaaaaaa,b", 0, g.buf, sizeof(g.buf));
  ok("never writes past the buffer on a long field",
     g.canary[0] == 0x7E && g.canary[1] == 0x7E &&
     g.canary[2] == 0x7E && g.canary[3] == 0x7E);
}

static void test_parsePing(void) {
  printf("--- parsePingResponse ---\n");
  SlaveState s;

  memset(&s, 0, sizeof(s));
  ok("a valid PING is accepted", parsePingResponse(&s, "PING,1,1,1,25"));
  ok("  modemOk", s.modemOk);
  ok("  simOk",   s.simOk);
  ok("  netOk",   s.netOk);
  eqi("  signal", s.signal, 25);
  ok("  mcuOk is always set true", s.mcuOk);

  memset(&s, 0, sizeof(s));
  ok("a wrong prefix is rejected", !parsePingResponse(&s, "PONG,1,1,1,25"));
  ok("  s is untouched on rejection", !s.mcuOk && s.signal == 0);

  memset(&s, 0, sizeof(s));
  ok("an empty string is rejected", !parsePingResponse(&s, ""));

  memset(&s, 0, sizeof(s));
  parsePingResponse(&s, "PING,0,0,0,0");
  ok("zeroes become false", !s.modemOk && !s.simOk && !s.netOk);
  eqi("  signal 0", s.signal, 0);

  memset(&s, 0, sizeof(s));
  parsePingResponse(&s, "PING,1");
  ok("missing fields stay false", s.modemOk && !s.simOk && !s.netOk);
  eqi("  a missing signal reads 0", s.signal, 0);

  memset(&s, 0, sizeof(s));
  parsePingResponse(&s, "PING,2,2,2,9");
  ok("modemOk is true only for exactly \"1\" (strcmp)", !s.modemOk);
  ok("simOk/netOk use atoi>0 instead (known inconsistency)", s.simOk && s.netOk);

  memset(&s, 0, sizeof(s));
  parsePingResponse(&s, "PING,1,1,1,-5");
  eqi("a negative signal passes through", s.signal, -5);
}

static void test_parsePort(void) {
  printf("--- parsePortResponse ---\n");
  SlaveState s;
  memset(&s, 0, sizeof(s));

  ok("a valid PORT is accepted",
     parsePortResponse(&s,
       "PORT,3,READY,22,1,0,358901234567890,8990011234567890123,286011234567890,5551234567,Turkcell"));
  eq("  status  <- field 1", s.status, "READY");
  eqi("  signal  <- field 2", s.signal, 22);
  ok("  simOk   <- field 3", s.simOk);
  ok("  locked  <- field 4 (0 -> false)", !s.locked);
  eq("  imei    <- field 5", s.imei,  "358901234567890");
  eq("  iccid   <- field 6", s.iccid, "8990011234567890123");
  eq("  imsi    <- field 7", s.imsi,  "286011234567890");
  eq("  phone   <- field 8", s.phone, "5551234567");
  eq("  op      <- field 9", s.op,    "Turkcell");

  memset(&s, 0, sizeof(s));
  ok("a wrong prefix is rejected", !parsePortResponse(&s, "PING,3,READY"));
  ok("  s is untouched on rejection", s.status[0] == '\0' && s.signal == 0);

  /* Every PORT case used simOk=1, so the flag's false branch was never taken
     and "atoi(field) > 0" could have been any comparison at all. */
  memset(&s, 0, sizeof(s));
  parsePortResponse(&s, "PORT,3,NO_SIM,0,0,0,,,,,");
  ok("simOk field 0 -> false", !s.simOk);
  ok("  locked field 0 -> false", !s.locked);
  eq("  status still lands", s.status, "NO_SIM");

  memset(&s, 0, sizeof(s));
  parsePortResponse(&s, "PORT,3,READY,22,1,1");
  ok("locked field 1 -> true", s.locked);
  ok("  simOk field 1 -> true", s.simOk);
  eq("  a missing imei stays empty", s.imei, "");
  eq("  a missing op stays empty", s.op, "");

  memset(&s, 0, sizeof(s));
  parsePortResponse(&s, "PORT,");
  eq("prefix only: every field empty", s.status, "");

  memset(&s, 0, sizeof(s));
  parsePortResponse(&s,
    "PORT,3,COKCOKCOKUZUNSTATUSDEGERI,22,1,0,"
    "111111111111111111111111111111,222222222222222222222222222222,"
    "333333333333333333333333333333,444444444444444444444444444444,"
    "5555555555555555555555555555555555555555");
  ok("a long status is truncated and terminated", strlen(s.status) == sizeof(s.status) - 1);
  ok("a long imei is truncated",  strlen(s.imei)  == sizeof(s.imei)  - 1);
  ok("a long iccid is truncated", strlen(s.iccid) == sizeof(s.iccid) - 1);
  ok("a long imsi is truncated",  strlen(s.imsi)  == sizeof(s.imsi)  - 1);
  ok("a long phone is truncated", strlen(s.phone) == sizeof(s.phone) - 1);
  ok("a long op is truncated",    strlen(s.op)    == sizeof(s.op)    - 1);
  ok("each field keeps its own value (no spill into the neighbour)",
     s.imei[0] == '1' && s.iccid[0] == '2' && s.imsi[0] == '3' &&
     s.phone[0] == '4' && s.op[0] == '5');
}

static void test_parseSlot(void) {
  printf("--- parseSlotResponse ---\n");
  eqi("SLOT,5 -> 5",        parseSlotResponse("SLOT,5"), 5);
  eqi("SLOT,32 -> 32",      parseSlotResponse("SLOT,32"), 32);
  eqi("SLOT,0 -> 0",        parseSlotResponse("SLOT,0"), 0);
  eqi("wrong prefix -> -1",  parseSlotResponse("SLOTX,5"), -1);
  eqi("empty input -> -1",    parseSlotResponse(""), -1);
  eqi("an OK reply -> -1",    parseSlotResponse("OK"), -1);
  eqi("SLOT,abc -> 0 (atoi)", parseSlotResponse("SLOT,abc"), 0);
  eqi("SLOT, (empty) -> 0",   parseSlotResponse("SLOT,"), 0);

  eqi("SLOT,99 passes through -- range checking is the caller's job", parseSlotResponse("SLOT,99"), 99);
}

static void test_parseCardMask(void) {
  printf("--- parseCardMask ---\n");
  int out[32];

  eqi("CARDS,1,2,5 -> 3 slots", parseCardMask("CARDS,1,2,5", out, 32, 32), 3);
  ok("  values correct", out[0] == 1 && out[1] == 2 && out[2] == 5);

  eqi("CARDS,NONE -> 0", parseCardMask("CARDS,NONE", out, 32, 32), 0);
  eqi("wrong prefix -> 0", parseCardMask("PORT,1,2", out, 32, 32), 0);
  eqi("empty input -> 0",  parseCardMask("", out, 32, 32), 0);

  eqi("a single slot", parseCardMask("CARDS,7", out, 32, 32), 1);
  ok("  value correct", out[0] == 7);

  eqi("0 and maxSlot+1 are dropped", parseCardMask("CARDS,0,1,33,32", out, 32, 32), 2);
  ok("  what remains is 1 and 32", out[0] == 1 && out[1] == 32);

  eqi("a negative is dropped", parseCardMask("CARDS,-3,4", out, 32, 32), 1);
  ok("  what remains is 4", out[0] == 4);

  eqi("the maxOut bound is applied",
      parseCardMask("CARDS,1,2,3,4,5,6,7,8", out, 3, 32), 3);
  ok("  the first three values", out[0] == 1 && out[1] == 2 && out[2] == 3);

  eqi("with maxSlot=8, 9 is dropped", parseCardMask("CARDS,8,9", out, 32, 8), 1);
  ok("  what remains is 8", out[0] == 8);

  eqi("a trailing comma is harmless", parseCardMask("CARDS,1,2,", out, 32, 32), 2);

  struct { int buf[4]; int canary[2]; } g;
  memset(&g, 0x7E, sizeof(g));
  parseCardMask("CARDS,1,2,3,4,5,6,7,8,9,10", g.buf, 4, 32);
  ok("never writes past the array",
     g.canary[0] == 0x7E7E7E7E && g.canary[1] == 0x7E7E7E7E);
}

int main(void) {
  RUN(test_parseField);
  RUN(test_parsePing);
  RUN(test_parsePort);
  RUN(test_parseSlot);
  RUN(test_parseCardMask);
  return H_REPORT();
}

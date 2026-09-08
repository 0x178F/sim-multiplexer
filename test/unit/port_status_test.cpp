/* Slave's buildPortStatus against the master's parsePortResponse, on the host.
 *
 * Eleven fields in a fixed order. A one-place shift is silent: the iccid lands
 * in the imsi and every test still passes, because only the reader was ever
 * exercised. Running the pair together is what pins the order down. */
#include "../../firmware/slave/src/port_status.h"
#include "../../firmware/master/src/wire_parse.h"
#include <stdio.h>
#include <string.h>
#include "../harness.h"

static PortInputs base(void) {
  PortInputs in;
  in.addr = 3; in.simPresent = true; in.locked = false; in.net = true;
  in.signal = 22;
  in.imei = "358901234567890";
  in.liveIccid = "8990011234567890123";
  in.cachedIccid = "8990011234567890123";
  in.cachedPhone = "5321234567";
  in.imsi = "286011234567890";
  in.op = "Turkcell";
  return in;
}

static void test_field_order(void) {
  printf("--- every field lands on its own member ---\n");
  PortInputs in = base();
  char wire[PORT_REPLY_BUF_SIZE];
  ok("the reply builds", buildPortStatus(&in, wire, sizeof(wire)) > 0);
  printf("      %s\n", wire);

  SlaveState s; memset(&s, 0, sizeof(s));
  ok("the master accepts it", parsePortResponse(&s, wire));
  eq("  status", s.status, "ready");
  eqi("  signal", s.signal, 22);
  ok("  simOk", s.simOk);
  ok("  not locked", !s.locked);
  eq("  imei",  s.imei,  "358901234567890");
  eq("  iccid", s.iccid, "8990011234567890123");
  eq("  imsi",  s.imsi,  "286011234567890");
  eq("  phone", s.phone, "5321234567");
  eq("  op",    s.op,    "Turkcell");

  /* Each field given a value only it could have, so a shift of one is visible. */
  in.imei = "111111111111111";
  in.liveIccid = "2222222222222222222";
  in.cachedIccid = "2222222222222222222";
  in.imsi = "333333333333333";
  in.cachedPhone = "4444444444";
  in.op = "5555555";
  buildPortStatus(&in, wire, sizeof(wire));
  memset(&s, 0, sizeof(s));
  parsePortResponse(&s, wire);
  ok("no field has shifted into its neighbour",
     s.imei[0] == '1' && s.iccid[0] == '2' && s.imsi[0] == '3' &&
     s.phone[0] == '4' && s.op[0] == '5');
}

/* The defect: a cached number was reported as confirmed while the live iccid
   was still empty -- every moment between a slot switch and the first read. */
static void test_phone_needs_confirmation(void) {
  printf("--- a number is only reported once its card is confirmed ---\n");
  PortInputs in = base();
  char wire[PORT_REPLY_BUF_SIZE];
  SlaveState s;

  eq("card read and matching -> ready", portStatusWord(&in), "ready");

  in.liveIccid = "";                      /* just after a slot switch */
  eq("card not read yet -> no_phone", portStatusWord(&in), "no_phone");
  buildPortStatus(&in, wire, sizeof(wire));
  memset(&s, 0, sizeof(s));
  parsePortResponse(&s, wire);
  eq("  and the cached number is NOT sent", s.phone, "");
  ok("  the previous card's number cannot appear as ready",
     strcmp(s.status, "ready") != 0);

  in = base();
  in.liveIccid = "8990019999999999999";   /* a different card in the slot */
  eq("a different card -> no_phone", portStatusWord(&in), "no_phone");
  buildPortStatus(&in, wire, sizeof(wire));
  memset(&s, 0, sizeof(s));
  parsePortResponse(&s, wire);
  eq("  the other card's number is not sent", s.phone, "");

  in = base();
  in.cachedPhone = "";
  eq("no number cached -> no_phone", portStatusWord(&in), "no_phone");

  in = base();
  in.cachedIccid = "";                    /* an erased slot record */
  eq("an untouched slot record -> no_phone", portStatusWord(&in), "no_phone");
}

static void test_status_ladder(void) {
  printf("--- status word ---\n");
  PortInputs in = base();

  in.imei = "";
  eq("no imei -> invalid", portStatusWord(&in), "invalid");

  in = base(); in.simPresent = false;
  eq("no sim -> no_sim", portStatusWord(&in), "no_sim");

  in = base(); in.locked = true;
  eq("locked beats network", portStatusWord(&in), "locked");

  in = base(); in.net = false;
  eq("no network -> no_network", portStatusWord(&in), "no_network");

  in = base(); in.imei = ""; in.simPresent = false; in.locked = true;
  eq("invalid outranks everything", portStatusWord(&in), "invalid");

  in = base(); in.simPresent = false; in.locked = true;
  eq("no_sim outranks locked", portStatusWord(&in), "no_sim");
}

static void test_bounds(void) {
  printf("--- the reply buffer holds the worst case ---\n");
  PortInputs in;
  in.addr = 255; in.simPresent = true; in.locked = true; in.net = true;
  in.signal = -999;
  in.imei        = "1234567890123456";           /* IMEI_LEN  16 */
  in.liveIccid   = "222222222222222222222";      /* ICCID_LEN 21 */
  in.imsi        = "3333333333333333";           /* IMSI_LEN  16 */
  in.cachedIccid = "222222222222222222222";
  in.cachedPhone = "4444444444";                 /* PHONE_LEN 10 */
  in.op          = "5555555555555555555555555555555"; /* op[32] -> 31 */

  char wire[PORT_REPLY_BUF_SIZE];
  int n = buildPortStatus(&in, wire, sizeof(wire));
  printf("      worst case is %d bytes of %d\n", n, PORT_REPLY_BUF_SIZE);
  ok("the widest possible reply fits PORT_REPLY_BUF_SIZE", n > 0);

  SlaveState s; memset(&s, 0, sizeof(s));
  ok("  and the master still parses it", parsePortResponse(&s, wire));
  ok("  with the fields still in place",
     s.imei[0] == '1' && s.iccid[0] == '2' && s.imsi[0] == '3' && s.op[0] == '5');

  struct { char buf[64]; unsigned char canary[16]; } g;
  memset(&g, 0x7E, sizeof(g));
  eqi("a buffer too small is refused, not filled with half a reply",
      buildPortStatus(&in, g.buf, sizeof(g.buf)), -1);
  eq("  and left empty", g.buf, "");
  int intact = 1;
  for (int i = 0; i < 16; i++) if (g.canary[i] != 0x7E) intact = 0;
  ok("  writing nothing past it", intact);

  eqi("a null output is refused", buildPortStatus(&in, NULL, 64), -1);
  eqi("a null input is refused", buildPortStatus(NULL, g.buf, sizeof(g.buf)), -1);

  /* Null strings must read as empty, not crash: ctx fields are always arrays,
     but the struct does not enforce that. */
  PortInputs z; memset(&z, 0, sizeof(z));
  z.addr = 1;
  char out[PORT_REPLY_BUF_SIZE];
  ok("an all-null input builds an empty-field reply", buildPortStatus(&z, out, sizeof(out)) > 0);
  eq("  status is invalid", portStatusWord(&z), "invalid");

  memset(&s, 0, sizeof(s));
  ok("  and the master reads it", parsePortResponse(&s, out));
  eq("    with empty fields", s.imei, "");

  /* Every buffer size: either a whole reply or a refusal, never a cut one. */
  int partial = 0;
  for (size_t cap = 1; cap <= PORT_REPLY_BUF_SIZE; cap++) {
    char probe[PORT_REPLY_BUF_SIZE + 8];
    memset(probe, 0x7E, sizeof(probe));
    int r = buildPortStatus(&in, probe, cap);
    if (r < 0 && probe[0] != '\0') partial++;
    if (r >= 0 && (size_t)r != strlen(probe)) partial++;
    for (size_t k = cap; k < sizeof(probe); k++)
      if ((unsigned char)probe[k] != 0x7E) { partial++; break; }
  }
  ok("no buffer size yields a truncated reply", partial == 0);
}

int main(void) {
  RUN(test_field_order);
  RUN(test_phone_needs_confirmation);
  RUN(test_status_ladder);
  RUN(test_bounds);
  return H_REPORT();
}

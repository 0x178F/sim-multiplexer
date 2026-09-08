/* firmware/slave/src/urc_parse.cpp
 *
 * A URC is just a line of text. Every string below is something anybody can put
 * in an SMS body, and the reader used to hand message bodies to the state
 * machine: an sms whose body was the single line "RDY" reset the modem on every
 * read, and the message stayed on the SIM so it happened on every poll. The
 * classifier cannot tell where a line came from -- these tests fix what it
 * decides, and at(..., foreignPayload=true) is what keeps body text away from
 * it. */
#include "../../firmware/slave/src/urc_parse.h"
#include <stdio.h>
#include <string.h>
#include "../harness.h"

static void kind(const char* what, const char* line, UrcKind want) {
  UrcKind got = urcClassify(line);
  eqi(what, (int)got, (int)want);
}

static void test_classify(void) {
  printf("--- classification ---\n");
  kind("\"RDY\"",                  "RDY",                  URC_RDY);
  kind("\"NORMAL POWER DOWN\"",    "NORMAL POWER DOWN",    URC_POWER_DOWN);
  kind("\"+CPIN: READY\"",         "+CPIN: READY",         URC_CPIN_READY);
  kind("\"+CPIN: NOT INSERTED\"",  "+CPIN: NOT INSERTED",  URC_CPIN_NOT_READY);
  kind("\"+CPIN: SIM PIN\"",       "+CPIN: SIM PIN",       URC_CPIN_LOCKED);
  kind("\"+CPIN: SIM PUK\"",       "+CPIN: SIM PUK",       URC_CPIN_LOCKED);
  kind("\"+CREG: 1,1\"",           "+CREG: 1,1",           URC_CREG);
  kind("\"+CSQ: 22,0\"",           "+CSQ: 22,0",           URC_CSQ);
  kind("\"+COPS: 0,0,\\\"Op\\\"\"",    "+COPS: 0,0,\"Op\"",    URC_COPS);
  kind("\"+CIEV: 10,...\"",        "+CIEV: 10,\"286\",\"Op\"", URC_CIEV_OPERATOR);

  printf("--- text that is NOT a urc ---\n");
  kind("ordinary words",           "Merhaba nasilsin",     URC_NONE);
  kind("\"OK\"",                   "OK",                   URC_NONE);
  kind("\"ERROR\"",                "ERROR",                URC_NONE);
  kind("an empty line",            "",                     URC_NONE);
  kind("a null pointer",           NULL,                   URC_NONE);
  kind("\"RDY \" with a space",    "RDY ",                 URC_NONE);
  kind("\"rdy\" lower case",       "rdy",                  URC_NONE);
  kind("\"READY\"",                "READY",                URC_NONE);
  kind("\"+CPIN:\" with no state", "+CPIN: WHAT",          URC_NONE);
  kind("\"+CIEV: 9,\" other indicator", "+CIEV: 9,1",      URC_NONE);
  kind("a +CMGL header",           "+CMGL: 1,\"REC READ\"", URC_NONE);
  kind("\"POWER DOWN\" not at the end", "POWER DOWN NOW",  URC_NONE);
}

static void test_creg_stat(void) {
  printf("--- +CREG stat ---\n");
  eqi("solicited \"+CREG: 1,1\" -> 1", urcCregStat("+CREG: 1,1"), 1);
  eqi("roaming \"+CREG: 1,5\" -> 5",   urcCregStat("+CREG: 1,5"), 5);
  eqi("searching \"+CREG: 1,2\" -> 2", urcCregStat("+CREG: 1,2"), 2);
  eqi("unsolicited \"+CREG: 1\" -> 1", urcCregStat("+CREG: 1"), 1);
  eqi("unsolicited \"+CREG: 0\" -> 0", urcCregStat("+CREG: 0"), 0);
  eqi("no digit -> -1",                urcCregStat("+CREG:"), -1);
  eqi("not a +CREG line -> -1",        urcCregStat("RDY"), -1);
  eqi("a null line -> -1",             urcCregStat(NULL), -1);
  eqi("a trailing comma -> -1",        urcCregStat("+CREG: 1,"), -1);
}

/* 3GPP TS 27.007 8.5: rssi is 0..31, or 99 for unknown. Anything else is not a
   reading. "+CSQ: -900" used to be stored and reported as PING,1,1,1,-900. */
/* The mode field, not the stat. It is how a reset that left no RDY behind is
   noticed: initModem sets it to 1, a power-on modem reports 0. Reading an
   unsolicited "+CREG: 1" as the mode would call a registered modem freshly
   reset, so a stat must follow before the number counts. */
static void test_creg_mode(void) {
  printf("--- +CREG mode ---\n");
  eqi("\"+CREG: 1,1\" -> mode 1 (we configured it)", urcCregMode("+CREG: 1,1"), 1);
  eqi("\"+CREG: 0,1\" -> mode 0 (the modem reset)", urcCregMode("+CREG: 0,1"), 0);
  eqi("\"+CREG: 2,5\" -> mode 2",                   urcCregMode("+CREG: 2,5"), 2);
  eqi("no space still parses",                      urcCregMode("+CREG:1,1"), 1);

  eqi("unsolicited \"+CREG: 1\" is NOT a mode",  urcCregMode("+CREG: 1"), -1);
  eqi("unsolicited \"+CREG: 0\" is NOT a mode",  urcCregMode("+CREG: 0"), -1);
  eqi("no digits -> -1",                         urcCregMode("+CREG:"), -1);
  eqi("not a +CREG line -> -1",                  urcCregMode("+CSQ: 22,0"), -1);
  eqi("a null line -> -1",                       urcCregMode(NULL), -1);

  /* mode and stat must not be confused: the two readers of the same line have
     to disagree about which number they take. */
  ok("mode and stat are different fields",
     urcCregMode("+CREG: 0,1") == 0 && urcCregStat("+CREG: 0,1") == 1);
  ok("  and both are right on a configured, registered modem",
     urcCregMode("+CREG: 1,1") == 1 && urcCregStat("+CREG: 1,1") == 1);
}

static void test_csq_rssi(void) {
  printf("--- +CSQ rssi ---\n");
  eqi("\"+CSQ: 22,0\" -> 22",  urcCsqRssi("+CSQ: 22,0"), 22);
  eqi("\"+CSQ: 0,0\" -> 0",    urcCsqRssi("+CSQ: 0,0"), 0);
  eqi("\"+CSQ: 31,0\" -> 31",  urcCsqRssi("+CSQ: 31,0"), 31);
  eqi("\"+CSQ: 99,99\" -> 99 (unknown, a real value)", urcCsqRssi("+CSQ: 99,99"), 99);
  eqi("no space still parses", urcCsqRssi("+CSQ:22,0"), 22);

  eqi("\"+CSQ: 32\" is out of range -> -1", urcCsqRssi("+CSQ: 32"), -1);
  eqi("\"+CSQ: 98\" is out of range -> -1", urcCsqRssi("+CSQ: 98"), -1);
  eqi("\"+CSQ: 100\" -> -1",   urcCsqRssi("+CSQ: 100"), -1);
  eqi("\"+CSQ: -900\" -> -1",  urcCsqRssi("+CSQ: -900"), -1);
  eqi("\"+CSQ: abc\" -> -1",   urcCsqRssi("+CSQ: abc"), -1);
  eqi("\"+CSQ:\" -> -1",       urcCsqRssi("+CSQ:"), -1);
  eqi("not a +CSQ line -> -1", urcCsqRssi("+CREG: 1,1"), -1);
  eqi("a null line -> -1",     urcCsqRssi(NULL), -1);

  int accepted = 0;
  char buf[32];
  for (int v = 0; v <= 999; v++) {
    snprintf(buf, sizeof(buf), "+CSQ: %d,0", v);
    if (urcCsqRssi(buf) >= 0) accepted++;
  }
  eqi("exactly 0..31 and 99 are accepted, nothing else", accepted, 33);
}

/* The strings from the report, kept together: each is a line an outsider can
   put in a message body, and each drives a different piece of state. They are
   correctly classified -- which is the point. Body lines must never reach here,
   and at() is what enforces that with foreignPayload=true. */
static void test_attacker_supplied_lines(void) {
  printf("--- lines an sms body could carry ---\n");
  ok("\"RDY\" in a body would reset the modem state",
     urcClassify("RDY") == URC_RDY);
  ok("\"+CPIN: SIM PIN\" would report a working sim as locked",
     urcClassify("+CPIN: SIM PIN") == URC_CPIN_LOCKED);
  ok("\"+CREG: 0\" would drop the network flag",
     urcClassify("+CREG: 0") == URC_CREG && urcCregStat("+CREG: 0") == 0);
  ok("a line ending in \"POWER DOWN\" would reset the modem state",
     urcClassify("hello NORMAL POWER DOWN") == URC_POWER_DOWN);
  ok("\"+CSQ: -900\" is now refused rather than stored",
     urcClassify("+CSQ: -900") == URC_CSQ && urcCsqRssi("+CSQ: -900") == -1);
}

static void test_bounds(void) {
  printf("--- long and odd input ---\n");
  char big[1024];
  memset(big, 'A', sizeof(big) - 1); big[sizeof(big) - 1] = '\0';
  eqi("a very long line is not a urc", (int)urcClassify(big), (int)URC_NONE);

  memcpy(big + sizeof(big) - 11, "POWER DOWN", 11);
  eqi("  unless it ends in the marker", (int)urcClassify(big), (int)URC_POWER_DOWN);

  eqi("a line shorter than the marker", (int)urcClassify("DOWN"), (int)URC_NONE);
  eqi("a lone '+'", (int)urcClassify("+"), (int)URC_NONE);
  eqi("a truncated prefix", (int)urcClassify("+CRE"), (int)URC_NONE);

  unsigned rs = 424242;
  int crashed = 0;
  for (int it = 0; it < 20000; it++) {
    char junk[128];
    int n = 1 + (int)((rs >> 16) % 100);
    for (int i = 0; i < n; i++) { rs = rs * 1103515245u + 12345u; junk[i] = (char)(32 + (rs >> 16) % 95); }
    junk[n] = '\0';
    UrcKind k = urcClassify(junk);
    if (k < URC_NONE || k > URC_CIEV_OPERATOR) crashed++;
    urcCregStat(junk);
    urcCsqRssi(junk);
  }
  ok("20000 random lines classify without an impossible result", crashed == 0);
}

int main(void) {
  RUN(test_classify);
  RUN(test_creg_stat);
  RUN(test_creg_mode);
  RUN(test_csq_rssi);
  RUN(test_attacker_supplied_lines);
  RUN(test_bounds);
  return H_REPORT();
}

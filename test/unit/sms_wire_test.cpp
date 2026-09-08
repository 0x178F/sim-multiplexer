/* Slave builder against master parser, on the host.
 *
 * firmware/slave/src/sms_list.cpp writes the record list and
 * firmware/master/src/sms_parse.cpp reads it back. Neither firmware can run here,
 * but both compile the same firmware/shared/protocol/sms_wire.h, so the two halves can
 * be run against each other the way link_test does for the frame layer.
 *
 * What this catches that neither side's own suite can: a change to one half of
 * the format. The separators used to be spelled out separately in each
 * firmware, so a change to one would have left the other reading garbage --
 * silently, because a wrong split still produces records.
 */
#include "../../firmware/slave/src/sms_list.h"
#include "../../firmware/master/src/sms_parse.h"
#include <stdio.h>
#include <string.h>
#include "../harness.h"

#define RB 512

/* one +CMGL entry */
static int cmgl(char* out, int cap, int idx, const char* from,
                const char* date, const char* body) {
  return snprintf(out, cap,
    "+CMGL: %d,\"REC READ\",\"%s\",,\"%s\"\r\n%s\r\n", idx, from, date, body);
}

/* slave builds -> master reads */
static int roundtrip(const char* cmglText, bool inTrunc,
                     SmsRecord* rec, int maxRec, bool* outTrunc) {
  static char wire[RB];
  bool builderTrunc = false;
  buildSmsList(cmglText, inTrunc, wire, RB, &builderTrunc);
  return smsParseList(wire, rec, maxRec, outTrunc);
}

static void test_roundtrip(void) {
  printf("--- builder output survives the parser ---\n");
  char in[4096];
  int p = snprintf(in, sizeof(in), "\r\n");
  p += cmgl(in + p, sizeof(in) - p, 1, "+447700900111", "24/01/15,10:30:00+08", "First");
  p += cmgl(in + p, sizeof(in) - p, 2, "+447700900222", "24/01/16,11:00:00+08", "Second");
  snprintf(in + p, sizeof(in) - p, "\r\nOK\r\n");

  SmsRecord rec[SMS_MAX_RECORDS];
  bool trunc = true;
  eqi("two messages in, two records out", roundtrip(in, false, rec, SMS_MAX_RECORDS, &trunc), 2);
  ok("  not marked truncated", !trunc);
  eq("  first from",      rec[0].from,      "+447700900111");
  eq("  first timestamp", rec[0].timestamp, "24/01/15,10:30:00+08");
  eq("  first text",      rec[0].text,      "First");
  eq("  second from",     rec[1].from,      "+447700900222");
  eq("  second text",     rec[1].text,      "Second");
}

/* The reason the length field exists. A body carrying the separators must come
   back byte for byte; the reader slices by length instead of searching. */
static void test_body_with_separators(void) {
  printf("--- separators inside a body survive intact ---\n");
  const char* bodies[] = {
    "a|b:c",
    "|||",
    ":::",
    "pipe | and colon : together",
    "|~TRUNC",                      /* the marker itself, inside a body */
    "SMS,99|fake|record|3:xxx",     /* a whole forged record inside a body */
  };
  for (unsigned i = 0; i < sizeof(bodies)/sizeof(bodies[0]); i++) {
    char in[1024];
    int p = snprintf(in, sizeof(in), "\r\n");
    p += cmgl(in + p, sizeof(in) - p, 1, "+447700900111", "24/01/15,10:30:00+08", bodies[i]);
    snprintf(in + p, sizeof(in) - p, "\r\nOK\r\n");

    SmsRecord rec[SMS_MAX_RECORDS];
    bool trunc = false;
    int n = roundtrip(in, false, rec, SMS_MAX_RECORDS, &trunc);
    char what[96];
    snprintf(what, sizeof(what), "body \"%s\" round-trips", bodies[i]);
    if (n == 1) eq(what, rec[0].text, bodies[i]);
    else { printf("  %-58s FAIL\n", what); printf("      got %d records, expected 1\n", n); h_fails++; }
  }
}

/* A '|' in the sender would shift every field and drop body text into the
   length. The builder replaces it; this proves the pair agrees on that. */
static void test_sender_injection(void) {
  printf("--- a separator in the sender cannot shift the fields ---\n");
  char in[1024];
  int p = snprintf(in, sizeof(in), "\r\n");
  p += cmgl(in + p, sizeof(in) - p, 1, "A|B", "24/01/15,10:30:00+08", "body stays put");
  snprintf(in + p, sizeof(in) - p, "\r\nOK\r\n");

  SmsRecord rec[SMS_MAX_RECORDS];
  bool trunc = false;
  eqi("still exactly one record", roundtrip(in, false, rec, SMS_MAX_RECORDS, &trunc), 1);
  eq("  sender sanitised, not shifted", rec[0].from, "A_B");
  eq("  timestamp lands in the timestamp field", rec[0].timestamp, "24/01/15,10:30:00+08");
  eq("  body intact", rec[0].text, "body stays put");
}

static void test_truncation(void) {
  printf("--- the truncation marker crosses intact ---\n");
  char in[1024];
  int p = snprintf(in, sizeof(in), "\r\n");
  p += cmgl(in + p, sizeof(in) - p, 1, "+447700900111", "24/01/15,10:30:00+08", "only one");
  snprintf(in + p, sizeof(in) - p, "\r\nOK\r\n");

  SmsRecord rec[SMS_MAX_RECORDS];
  bool trunc = false;
  eqi("marked input still yields its record", roundtrip(in, true, rec, SMS_MAX_RECORDS, &trunc), 1);
  ok("  parser reports truncated", trunc);
  eq("  the marker is not read as a record", rec[0].text, "only one");

  trunc = true;
  roundtrip(in, false, rec, SMS_MAX_RECORDS, &trunc);
  ok("unmarked input reports not truncated", !trunc);
}

/* Every message the buffer holds must come back; the count the two halves agree
   on is what tells the operator the list was cut. */
static void test_capacity_agreement(void) {
  printf("--- builder count and parser count agree at every size ---\n");
  int mismatches = 0, truncatedCases = 0;
  for (int bodyLen = 1; bodyLen <= 120; bodyLen++) {
    char in[9000];
    int p = snprintf(in, sizeof(in), "\r\n");
    for (int m = 1; m <= 20; m++) {
      p += snprintf(in + p, sizeof(in) - p,
        "+CMGL: %d,\"REC READ\",\"+44770090%04d\",,\"24/01/15,10/30/00+08\"\r\n", m, m);
      for (int k = 0; k < bodyLen && p < (int)sizeof(in) - 8; k++) in[p++] = 'x';
      p += snprintf(in + p, sizeof(in) - p, "\r\n");
    }
    snprintf(in + p, sizeof(in) - p, "\r\nOK\r\n");

    char wire[RB];
    bool builderTrunc = false;
    int built = buildSmsList(in, false, wire, RB, &builderTrunc);

    SmsRecord rec[SMS_MAX_RECORDS];
    bool parserTrunc = false;
    int parsed = smsParseList(wire, rec, SMS_MAX_RECORDS, &parserTrunc);

    if (built != parsed) {
      printf("      bodyLen=%d: builder wrote %d, parser read %d\n", bodyLen, built, parsed);
      mismatches++;
    }
    if (builderTrunc != parserTrunc) {
      printf("      bodyLen=%d: truncation flag disagrees (%d vs %d)\n",
             bodyLen, builderTrunc, parserTrunc);
      mismatches++;
    }
    if (builderTrunc) truncatedCases++;
  }
  printf("      truncated cases: %d / 120\n", truncatedCases);
  ok("counts and truncation flags agree across 120 sizes", mismatches == 0);
  ok("  the sweep actually produced truncation", truncatedCases > 0);
}

/* SMS_MAX_RECORDS is derived from the buffer; the parser must never need more. */
static void test_record_bound(void) {
  printf("--- the record bound holds ---\n");
  char in[9000];
  int p = snprintf(in, sizeof(in), "\r\n");
  for (int m = 1; m <= 90; m++)
    p += snprintf(in + p, sizeof(in) - p,
      "+CMGL: %d,\"REC READ\",\"\",,\"\"\r\nx\r\n", m);
  snprintf(in + p, sizeof(in) - p, "\r\nOK\r\n");

  char wire[RB];
  bool bt = false;
  int built = buildSmsList(in, false, wire, RB, &bt);

  struct { SmsRecord rec[SMS_MAX_RECORDS]; unsigned char canary[16]; } g;
  memset(&g, 0x7E, sizeof(g));
  bool pt = false;
  int parsed = smsParseList(wire, g.rec, SMS_MAX_RECORDS, &pt);

  printf("      builder wrote %d records into %d bytes\n", built, RB);
  ok("builder never exceeds SMS_MAX_RECORDS", built <= SMS_MAX_RECORDS);
  ok("parser reads them all", parsed == built);
  int intact = 1;
  for (int i = 0; i < 16; i++) if (g.canary[i] != 0x7E) intact = 0;
  ok("parser writes nothing past the array", intact);
}

/* The builder always writes a correct length, so a round-trip never exercises
 * the parser's clamp. These feed the parser wire text directly -- what a
 * corrupted line, or a slave running older firmware, could hand it. */
static void test_hostile_wire(void) {
  printf("--- malformed wire reaches the parser, not the builder ---\n");
  struct { char buf[RB]; unsigned char canary[16]; } g;
  SmsRecord rec[SMS_MAX_RECORDS];
  bool trunc;

  const char* bad[] = {
    "SMS,01|a|b|-5:body",                  /* negative length */
    "SMS,01|a|b|9999:body",                /* length past the end */
    "SMS,01|a|b|:body",                    /* empty length */
    "SMS,01|a|b|xx:body",                  /* non-numeric length */
    "SMS,01|a|b|4",                        /* no length separator */
    "SMS,01|a|b",                          /* record cut after two fields */
    "SMS,01|a",                            /* record cut after one field */
    "SMS,01|",                             /* separator and nothing else */
    "SMS,",                                /* header cut short */
    "SM",                                  /* shorter than the prefix */
    "",                                    /* empty */
    "PORT,01|a|b|1:x",                     /* wrong prefix */
    "SMS,01|a|b|1:x|",                      /* trailing separator, no record */
    "SMS,01|a|b|1:x|~TRUNC",               /* well formed plus marker */
    "SMS,01|a|b|1:x|~TRUNCX",              /* marker with a tail: not the marker */
  };

  int crashed = 0, overran = 0;
  for (unsigned i = 0; i < sizeof(bad)/sizeof(bad[0]); i++) {
    memset(&g, 0x7E, sizeof(g));
    snprintf(g.buf, RB, "%s", bad[i]);
    trunc = false;
    int n = smsParseList(g.buf, rec, SMS_MAX_RECORDS, &trunc);
    if (n < 0 || n > SMS_MAX_RECORDS) crashed++;
    for (int k = 0; k < 16; k++) if (g.canary[k] != 0x7E) overran++;
    /* whatever it returns, every record it claims must be readable */
    for (int k = 0; k < n; k++)
      if (!rec[k].from || !rec[k].timestamp || !rec[k].text) crashed++;
  }
  ok("no malformed input produces an impossible count", crashed == 0);
  ok("no malformed input writes past the buffer", overran == 0);

  /* the clamp itself: a length longer than what is there must not read past it */
  memset(&g, 0x7E, sizeof(g));
  snprintf(g.buf, RB, "SMS,01|from|date|9999:short");
  trunc = false;
  eqi("an over-long length still yields one record",
      smsParseList(g.buf, rec, SMS_MAX_RECORDS, &trunc), 1);
  eq("  the body is clamped to what is actually there", rec[0].text, "short");

  memset(&g, 0x7E, sizeof(g));
  snprintf(g.buf, RB, "SMS,01|from|date|-5:short");
  trunc = false;
  eqi("a negative length still yields one record",
      smsParseList(g.buf, rec, SMS_MAX_RECORDS, &trunc), 1);
  eq("  the body is clamped, not read backwards", rec[0].text, "short");

  /* The clamp's real job is not the value it returns but the write it prevents:
     without it, "40:" on a five-byte body puts a NUL 35 bytes past the string,
     and a negative length puts one before it. The invariant is that the parser
     only ever writes inside the string it was handed. */
  {
    const char* wire = "SMS,01|from|date|40:short";
    size_t len = strlen(wire);
    memset(&g, 0x7E, sizeof(g));
    memcpy(g.buf, wire, len + 1);
    trunc = false;
    smsParseList(g.buf, rec, SMS_MAX_RECORDS, &trunc);
    int touched = 0;
    for (size_t k = len + 1; k < RB; k++) if ((unsigned char)g.buf[k] != 0x7E) touched++;
    ok("an over-long length writes nothing past the string", touched == 0);
  }
  {
    const char* wire = "SMS,01|from|date|-5:short";
    size_t len = strlen(wire);
    memset(&g, 0x7E, sizeof(g));
    memcpy(g.buf, wire, len + 1);
    trunc = false;
    smsParseList(g.buf, rec, SMS_MAX_RECORDS, &trunc);
    eq("a negative length leaves the timestamp readable", rec[0].timestamp, "date");
    int touched = 0;
    for (size_t k = len + 1; k < RB; k++) if ((unsigned char)g.buf[k] != 0x7E) touched++;
    ok("a negative length writes nothing past the string", touched == 0);
  }

  /* the marker must be the whole remainder, not a prefix of it */
  memset(&g, 0x7E, sizeof(g));
  snprintf(g.buf, RB, "SMS,01|from|date|1:x|~TRUNCX");
  trunc = false;
  smsParseList(g.buf, rec, SMS_MAX_RECORDS, &trunc);
  ok("\"|~TRUNCX\" is not the marker", !trunc);
}

int main(void) {
  printf("  SMS_MAX_RECORDS = %d (from RESPONSE_BUF_SIZE %d)\n\n",
         SMS_MAX_RECORDS, RESPONSE_BUF_SIZE);
  RUN(test_roundtrip);
  RUN(test_body_with_separators);
  RUN(test_sender_injection);
  RUN(test_truncation);
  RUN(test_capacity_agreement);
  RUN(test_record_bound);
  RUN(test_hostile_wire);
  return H_REPORT();
}

/* firmware/slave/src/sms_list.cpp
 *
 * The slave's only parser of hostile input: every message body and sender
 * name on the sim was written by someone else. Separator injection, the
 * truncation marker and buffer bounds come first. */
#include "../../firmware/slave/src/sms_list.h"
#include <stdio.h>
#include <string.h>
#include "../harness.h"

#define RB 512

static const char* ONE =
  "\r\n+CMGL: 1,\"REC READ\",\"+447700900111\",,\"24/01/15,10:30:00+08\"\r\n"
  "Message\r\n\r\nOK\r\n";

static const char* TWO =
  "\r\n+CMGL: 1,\"REC READ\",\"+447700900111\",,\"24/01/15,10:30:00+08\"\r\n"
  "First\r\n"
  "+CMGL: 2,\"REC UNREAD\",\"+447700900222\",,\"24/01/16,11:00:00+08\"\r\n"
  "Second\r\n\r\nOK\r\n";

static void test_basic(void) {
  printf("--- basic list ---\n");
  char out[RB]; bool tr = true;

  eqi("an empty list gives 0 records", buildSmsList("\r\nOK\r\n", false, out, RB, &tr), 0);
  eq("  body is just the counter", out, "SMS,00");
  ok("  no truncation marker", !tr);

  tr = true;
  eqi("one message gives 1 record", buildSmsList(ONE, false, out, RB, &tr), 1);
  eq("  wire format", out, "SMS,01|+447700900111|24/01/15,10:30:00+08|7:Message");
  ok("  no truncation marker", !tr);

  eqi("two messages give 2 records", buildSmsList(TWO, false, out, RB, &tr), 2);
  eq("  two records back to back", out,
     "SMS,02|+447700900111|24/01/15,10:30:00+08|5:First"
     "|+447700900222|24/01/16,11:00:00+08|6:Second");

  eqi("the counter is two digits, zero padded", buildSmsList(ONE, false, out, RB, &tr), 1);
  ok("  \"SMS,01\" shape", strncmp(out, "SMS,01", 6) == 0);
}

static void test_separator_injection(void) {
  printf("--- separator injection (hostile input) ---\n");
  char out[RB]; bool tr = false;

  const char* pipeSender =
    "\r\n+CMGL: 1,\"REC READ\",\"A|B\",,\"24/01/15,10:30:00+08\"\r\nhello\r\n\r\nOK\r\n";
  buildSmsList(pipeSender, false, out, RB, &tr);
  ok("a '|' in the sender is stripped", strstr(out, "A|B") == NULL);
  ok("  replaced with '_'", strstr(out, "A_B") != NULL);

  const char* colonSender =
    "\r\n+CMGL: 1,\"REC READ\",\"A:B\",,\"24/01/15,10:30:00+08\"\r\nhello\r\n\r\nOK\r\n";
  buildSmsList(colonSender, false, out, RB, &tr);
  ok("a ':' in the sender is KEPT", strstr(out, "A:B") != NULL);

  const char* pipeDate =
    "\r\n+CMGL: 1,\"REC READ\",\"+4477\",,\"24|01:15\"\r\nhello\r\n\r\nOK\r\n";
  buildSmsList(pipeDate, false, out, RB, &tr);
  ok("a '|' in the date is stripped", strstr(out, "24|01") == NULL);
  ok("  replaced with '_', but the ':' stays", strstr(out, "24_01:15") != NULL);

  const char* realDate =
    "\r\n+CMGL: 1,\"REC READ\",\"+4477\",,\"24/01/15,10:30:00+08\"\r\nx\r\n\r\nOK\r\n";
  buildSmsList(realDate, false, out, RB, &tr);
  ok("a real timestamp passes through intact", strstr(out, "10:30:00") != NULL);
  ok("  it is not turned into underscores", strstr(out, "10_30_00") == NULL);

  const char* pipeBody =
    "\r\n+CMGL: 1,\"REC READ\",\"+4477\",,\"24/01/15,10:30:00+08\"\r\na|b:c\r\n\r\nOK\r\n";
  eqi("a message with a body gives 1 record", buildSmsList(pipeBody, false, out, RB, &tr), 1);
  eq("separators in the BODY are KEPT (the length field slices it)", out,
     "SMS,01|+4477|24/01/15,10:30:00+08|5:a|b:c");
  ok("  the reported length is the body's real length", strstr(out, "|5:a|b:c") != NULL);
}

static void test_truncation(void) {
  printf("--- truncation marker ---\n");
  char out[RB]; bool tr = false;

  buildSmsList(ONE, true, out, RB, &tr);
  ok("the marker is added when the input was cut", strstr(out, TRUNC_MARK) != NULL);
  ok("  the flag is reported too", tr);
  ok("  the marker is last", strcmp(out + strlen(out) - TRUNC_MARK_LEN, TRUNC_MARK) == 0);

  tr = false;
  buildSmsList(ONE, false, out, RB, &tr);
  ok("no marker when the input was complete", strstr(out, TRUNC_MARK) == NULL);
  ok("  the flag is false", !tr);

  char big[8000];
  int p = snprintf(big, sizeof(big), "\r\n");
  for (int i = 1; i <= 40; i++) {
    p += snprintf(big + p, sizeof(big) - p,
      "+CMGL: %d,\"REC READ\",\"+4477009%04d\",,\"24/01/15,10:30:00+08\"\r\n"
      "This body is deliberately long enough to fill the buffer.\r\n", i, i);
  }
  snprintf(big + p, sizeof(big) - p, "\r\nOK\r\n");

  tr = false;
  int n = buildSmsList(big, false, out, RB, &tr);
  printf("      of 40 messages, fitted: %d\n", n);
  ok("the list is cut when the output buffer fills", n < 40);
  ok("  truncation is reported", tr);
  ok("  the marker is added", strstr(out, TRUNC_MARK) != NULL);
  ok("  the output fits the buffer", strlen(out) < RB);
}

static void test_trunc_mark_always_fits(void) {
  printf("--- room for the marker is always reserved ---\n");
  char out[RB]; bool tr;
  char in[9000];
  int missing = 0, truncatedCases = 0;

  for (int bodyLen = 1; bodyLen <= 120; bodyLen++) {
    int p = snprintf(in, sizeof(in), "\r\n");
    for (int m = 1; m <= 25; m++) {
      p += snprintf(in + p, sizeof(in) - p,
        "+CMGL: %d,\"REC READ\",\"+44775%04d\",,\"24/01/15,10/30/00+08\"\r\n", m, m);
      for (int k = 0; k < bodyLen && p < (int)sizeof(in) - 8; k++) in[p++] = 'x';
      p += snprintf(in + p, sizeof(in) - p, "\r\n");
    }
    snprintf(in + p, sizeof(in) - p, "\r\nOK\r\n");

    tr = false;
    int n = buildSmsList(in, false, out, RB, &tr);
    if (n < 25) {
      truncatedCases++;
      if (strstr(out, TRUNC_MARK) == NULL) {
        printf("      bodyLen=%d: %d records fitted but NO marker (length %d)\n",
               bodyLen, n, (int)strlen(out));
        missing++;
      }
      if (strlen(out) >= RB) {
        printf("      bodyLen=%d: the output did not fit\n", bodyLen);
        missing++;
      }
    }
  }
  printf("      truncated cases: %d / 120\n", truncatedCases);
  ok("every truncated case has the marker and still fits", missing == 0);
  ok("  the sweep really produced truncation", truncatedCases > 0);
}

static void test_malformed(void) {
  printf("--- malformed input ---\n");
  char out[RB]; bool tr = false;

  eqi("an empty string gives 0 records", buildSmsList("", false, out, RB, &tr), 0);
  eq("  body is just the counter", out, "SMS,00");

  eqi("+CMGL present but no line end -> 0",
      buildSmsList("+CMGL: 1,\"REC READ\"", false, out, RB, &tr), 0);

  eqi("a header without quotes still produces a record",
      buildSmsList("\r\n+CMGL: 1,malformed header\r\nbody\r\n\r\nOK\r\n", false, out, RB, &tr), 1);
  ok("  written with empty fields", strstr(out, "||") != NULL);

  eqi("a reply without OK still takes the last message",
      buildSmsList("\r\n+CMGL: 1,\"REC READ\",\"+4477\",,\"24/01/15,10:30:00+08\"\r\nend",
                   false, out, RB, &tr), 1);
  ok("  the body was read", strstr(out, "3:end") != NULL);
}

static void test_buffer_safety(void) {
  printf("--- buffer safety ---\n");
  struct { char buf[RB]; unsigned char canary[32]; } g;
  bool tr = false;

  char big[9000];
  int p = snprintf(big, sizeof(big), "\r\n");
  for (int i = 1; i <= 30; i++) {
    p += snprintf(big + p, sizeof(big) - p,
      "+CMGL: %d,\"REC READ\",\"AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA\",,"
      "\"BBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBB\"\r\n", i);
    for (int k = 0; k < 3; k++)
      p += snprintf(big + p, sizeof(big) - p,
        "CCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCC\r\n");
  }
  snprintf(big + p, sizeof(big) - p, "\r\nOK\r\n");

  memset(&g, 0x7E, sizeof(g));
  buildSmsList(big, false, g.buf, RB, &tr);
  int intact = 1;
  for (int i = 0; i < 32; i++) if (g.canary[i] != 0x7E) intact = 0;
  ok("never writes past the buffer on oversized input", intact);
  ok("  the output is terminated and fits", strlen(g.buf) < RB);

  memset(&g, 0x7E, sizeof(g));
  buildSmsList(big, true, g.buf, RB, &tr);
  intact = 1;
  for (int i = 0; i < 32; i++) if (g.canary[i] != 0x7E) intact = 0;
  ok("no overrun on truncated input either", intact);
  ok("  the marker still fitted", strstr(g.buf, TRUNC_MARK) != NULL);

  unsigned rs = 987654321;
  int survived = 1;
  for (int it = 0; it < 2000; it++) {
    char noise[600];
    int n = 20 + (int)(rs % 500);
    for (int i = 0; i < n; i++) {
      rs = rs * 1103515245u + 12345u;
      char c = (char)(32 + ((rs >> 16) % 95));
      noise[i] = c;
    }
    memcpy(noise, "\r\n+CMGL: ", 9);
    noise[n] = '\0';
    memset(&g, 0x7E, sizeof(g));
    buildSmsList(noise, (it & 1) != 0, g.buf, RB, &tr);
    for (int i = 0; i < 32; i++) if (g.canary[i] != 0x7E) survived = 0;
    if (strlen(g.buf) >= RB) survived = 0;
  }
  ok("no crash and no overrun across 2000 random malformed inputs", survived);
}

/* One +CMGL record with a body of exactly bodyLen characters. */
static int oneRecord(char* out, int cap, const char* from, int bodyLen, char fill) {
  int p = snprintf(out, cap,
    "\r\n+CMGL: 1,\"REC READ\",\"%s\",,\"24/01/15,10:30:00+08\"\r\n", from);
  for (int i = 0; i < bodyLen && p < cap - 8; i++) out[p++] = fill;
  p += snprintf(out + p, cap - p, "\r\n\r\nOK\r\n");
  return p;
}

/* 160 characters is a whole single-part GSM-7 message and the most common long
   sms there is. The builder's body buffer was 160 bytes including the
   terminator, so it kept 159 -- and wrote 159 into the length field, leaving a
   record the master could not tell from a complete one. */
static void test_body_length_limits(void) {
  printf("--- body length limits ---\n");
  char in[1024], out[RB];
  bool tr;

  oneRecord(in, sizeof(in), "+447700900111", SMS_MAX_BODY_LEN, 'A');
  tr = true;
  eqi("a 160-character body gives one record", buildSmsList(in, false, out, RB, &tr), 1);
  ok("  it is NOT reported as truncated", !tr);
  const char* body = strstr(out, "160:");
  ok("  the length field says 160", body != NULL);
  if (body) eqi("  and 160 characters really follow it",
                (int)strlen(body + 4), SMS_MAX_BODY_LEN);
  ok("  no truncation marker", strstr(out, TRUNC_MARK) == NULL);

  oneRecord(in, sizeof(in), "+447700900111", SMS_MAX_BODY_LEN - 1, 'B');
  tr = true;
  buildSmsList(in, false, out, RB, &tr);
  ok("a 159-character body is not flagged either", !tr);
  ok("  and its length field says 159", strstr(out, "159:") != NULL);

  /* Longer than a single part can hold. The cut is legitimate; being silent
     about it is not. */
  oneRecord(in, sizeof(in), "+447700900111", SMS_MAX_BODY_LEN + 1, 'C');
  tr = false;
  eqi("a 161-character body still gives one record",
      buildSmsList(in, false, out, RB, &tr), 1);
  ok("  and IS reported as truncated", tr);
  ok("  the marker is written", strstr(out, TRUNC_MARK) != NULL);
  ok("  the body is clamped to 160", strstr(out, "160:") != NULL);

  /* A body whose only excess is the trailing CRLF must not trip the flag: the
     separator bytes are not part of the message. */
  int cut = 0;
  for (int len = SMS_MAX_BODY_LEN - 4; len <= SMS_MAX_BODY_LEN; len++) {
    oneRecord(in, sizeof(in), "+4477", len, 'D');
    tr = false;
    buildSmsList(in, false, out, RB, &tr);
    if (tr) { printf("      %d-character body was flagged as cut\n", len); cut++; }
  }
  ok("no body at or below the limit is flagged", cut == 0);
}

/* A header longer than the builder's buffer used to be cut mid-timestamp.
   parseSmsHeader's strrchr then found the *opening* quote of the timestamp,
   walked back to the previous field's closing quote, and produced a stray
   comma as the date -- a wrong value, presented as a real one. */
static void test_oversized_header(void) {
  printf("--- header longer than the builder's buffer ---\n");
  char in[2048], out[RB];
  bool tr;

  char alpha[96];
  memset(alpha, 'N', sizeof(alpha) - 1); alpha[sizeof(alpha) - 1] = '\0';
  int p = snprintf(in, sizeof(in),
    "\r\n+CMGL: 1,\"REC READ\",\"+447700900123\",\"%s\",\"24/01/15,10:30:00+08\"\r\n"
    "body\r\n\r\nOK\r\n", alpha);
  ok("a long alphanumeric sender name still fits the header buffer",
     p > 0 && p < (int)sizeof(in));

  tr = false;
  eqi("it yields one record", buildSmsList(in, false, out, RB, &tr), 1);
  ok("  the timestamp is intact", strstr(out, "24/01/15,10:30:00+08") != NULL);
  ok("  and it is not flagged", !tr);

  /* Now past the buffer. */
  char huge[400];
  memset(huge, 'M', sizeof(huge) - 1); huge[sizeof(huge) - 1] = '\0';
  snprintf(in, sizeof(in),
    "\r\n+CMGL: 1,\"REC READ\",\"+447700900123\",\"%s\",\"24/01/15,10:30:00+08\"\r\n"
    "body\r\n\r\nOK\r\n", huge);

  tr = false;
  eqi("an unholdable header still yields one record",
      buildSmsList(in, false, out, RB, &tr), 1);
  ok("  it is reported as truncated", tr);
  eq("  and the fields are EMPTY, not assembled from the wrong quotes", out,
     "SMS,01|||4:body" TRUNC_MARK);
  ok("  no stray comma is passed off as a timestamp", strstr(out, "|,|") == NULL);
}

/* "+CMGL:" inside a message body is text an outsider wrote. Searched
   unanchored, it forges a record: the reader believes the modem announced a
   message and takes the sender, the timestamp and the read state from the body.
   The modem only ever emits the header at the start of a line, so that is where
   the search is anchored. */
static void test_header_injection(void) {
  printf("--- \"+CMGL:\" inside a body ---\n");
  char out[RB];
  bool tr = false;

  const char* in =
    "\r\n+CMGL: 1,\"REC READ\",\"+447700900123\",,\"24/01/15,10:30:00+08\"\r\n"
    "hello +CMGL: 2,\"REC UNREAD\",\"+900000000000\",,\"99/99/99,99:99:99+00\" forged\r\n"
    "\r\nOK\r\n";

  eqi("a body containing the header text yields one record",
      buildSmsList(in, false, out, RB, &tr), 1);
  ok("  the forged sender is not reported as a sender",
     strstr(out, "|+900000000000|") == NULL);
  ok("  the forged timestamp is not reported as a date",
     strstr(out, "|99/99/99,99:99:99+00|") == NULL);
  ok("  the real sender survives", strstr(out, "+447700900123") != NULL);
  ok("  and the text stays inside the body", strstr(out, "forged") != NULL);
}

int main(void) {
  RUN(test_basic);
  RUN(test_separator_injection);
  RUN(test_truncation);
  RUN(test_trunc_mark_always_fits);
  RUN(test_malformed);
  RUN(test_body_length_limits);
  RUN(test_oversized_header);
  RUN(test_header_injection);
  RUN(test_buffer_safety);
  return H_REPORT();
}

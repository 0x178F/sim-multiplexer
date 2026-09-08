/* firmware/master/src/async_cmd_core.cpp
 *
 * The pool's parameter fields used to be filled with strncpy and the result
 * dropped, so a command that did not fit was shortened and run anyway. The
 * caller saw 200 and the modem's answer to a command it never sent. */
#include "../../firmware/master/src/async_cmd_core.h"
#include <stdio.h>
#include <string.h>
#include "../harness.h"

static void test_fits(void) {
  printf("--- values that fit ---\n");
  char dst[16];

  memset(dst, 0x7E, sizeof(dst));
  ok("a short value is copied", asyncParamCopy(dst, sizeof(dst), "AT"));
  eq("  content correct", dst, "AT");

  ok("a value of dstSize-1 is the longest that fits",
     asyncParamCopy(dst, sizeof(dst), "123456789012345"));
  eq("  content correct", dst, "123456789012345");
  ok("  and it is terminated", dst[15] == '\0');

  ok("an empty value is fine", asyncParamCopy(dst, sizeof(dst), ""));
  eq("  and reads back empty", dst, "");

  ok("a null value succeeds and empties the field",
     asyncParamCopy(dst, sizeof(dst), NULL));
  eq("  field is empty", dst, "");
}

static void test_refuses(void) {
  printf("--- values that do not fit are REFUSED, not shortened ---\n");
  char dst[16];

  memset(dst, 'x', sizeof(dst)); dst[15] = '\0';
  ok("dstSize characters is one too many",
     !asyncParamCopy(dst, sizeof(dst), "1234567890123456"));
  eq("  and the field is left empty, not half written", dst, "");

  ok("far too long is refused too",
     !asyncParamCopy(dst, sizeof(dst), "AT+CFUN=1;+CMGD=1,4;+CSQ;+CREG?"));
  eq("  field empty", dst, "");

  /* The exact command from the report: cut at 63 it ended after "+CFUN=1" and
     ran as a valid command that never deleted anything. */
  const char* real = "AT+CMGF=1;+CSCS=\"GSM\";+CSMP=17,167,0,0;+CNMI=2,1,0,0,0;+CFUN=1;+CMGD=1,4";
  char field[64];
  ok("the 72-character AT command does not fit a 64-byte field",
     !asyncParamCopy(field, sizeof(field), real));
  eq("  so nothing is queued", field, "");
  ok("  and it is NOT silently cut at +CFUN=1",
     strcmp(field, "AT+CMGF=1;+CSCS=\"GSM\";+CSMP=17,167,0,0;+CNMI=2,1,0,0,0;+CFUN=1;") != 0);

  char big[ASYNC_PARAM1_SIZE];
  ok("  the field the pool actually uses accepts it",
     asyncParamCopy(big, sizeof(big), real));
  eq("  whole and unaltered", big, real);
}

static void test_bounds(void) {
  printf("--- bounds ---\n");
  struct { char buf[8]; unsigned char canary[8]; } g;

  memset(&g, 0x7E, sizeof(g));
  asyncParamCopy(g.buf, sizeof(g.buf), "0123456789ABCDEF");
  int intact = 1;
  for (int i = 0; i < 8; i++) if (g.canary[i] != 0x7E) intact = 0;
  ok("a refused copy writes nothing past the field", intact);

  memset(&g, 0x7E, sizeof(g));
  asyncParamCopy(g.buf, sizeof(g.buf), "1234567");
  intact = 1;
  for (int i = 0; i < 8; i++) if (g.canary[i] != 0x7E) intact = 0;
  ok("a full-length copy writes nothing past the field", intact);

  ok("a zero-sized field is refused", !asyncParamCopy(g.buf, 0, "x"));
  ok("a null field is refused, not dereferenced", !asyncParamCopy(NULL, 8, "x"));

  /* Every length either fits whole or is refused whole; nothing in between. */
  int partial = 0;
  char probe[32], src[64];
  for (int n = 0; n < 48; n++) {
    memset(src, 'a', n); src[n] = '\0';
    memset(probe, 0x7E, sizeof(probe));
    bool okCopy = asyncParamCopy(probe, sizeof(probe), src);
    if (okCopy && (int)strlen(probe) != n) partial++;
    if (!okCopy && probe[0] != '\0') partial++;
  }
  ok("no length is ever partially copied", partial == 0);
}

/* "at:" plus the parameter has to fit one RS-485 command frame. Sizing the
   field from the protocol is what makes the only reachable limit the real one. */
static void test_field_is_protocol_sized(void) {
  printf("--- the field is sized by the protocol ---\n");
  printf("      ASYNC_PARAM1_SIZE = %d (frame buffer %d)\n",
         ASYNC_PARAM1_SIZE, CMD_FRAME_BUF_SIZE);

  char field[ASYNC_PARAM1_SIZE];
  char longest[ASYNC_PARAM1_SIZE];
  memset(longest, 'A', sizeof(longest) - 1); longest[sizeof(longest) - 1] = '\0';
  ok("the longest accepted parameter fits", asyncParamCopy(field, sizeof(field), longest));

  char wire[MAX_CMD_LEN];
  int n = snprintf(wire, sizeof(wire), "at:%s", field);
  ok("  and \"at:\" + it still fits one command frame",
     n > 0 && (size_t)n < sizeof(wire));

  /* The worst case is the longest address and sequence the protocol allows. */
  char frame[CMD_FRAME_BUF_SIZE];
  ok("  and that command still builds a legal frame at the worst-case header",
     protoBuildFrame(frame, sizeof(frame), PROTO_MAX_ADDR, 255, wire) > 0);

  /* One character more must be refused by the field rather than reaching
     protoBuildFrame and being dropped there without an error the caller sees. */
  char over[ASYNC_PARAM1_SIZE + 1];
  memset(over, 'A', sizeof(over) - 1); over[sizeof(over) - 1] = '\0';
  ok("one character past the field is refused", !asyncParamCopy(field, sizeof(field), over));

  snprintf(wire, sizeof(wire), "at:%s", over);
  ok("  and that is exactly where the frame would have failed",
     protoBuildFrame(frame, sizeof(frame), PROTO_MAX_ADDR, 255, wire) < 0);

  /* Every length up to the field's limit must survive the whole path. */
  int broke = 0;
  char probe[ASYNC_PARAM1_SIZE];
  for (int len = 0; len < ASYNC_PARAM1_SIZE; len++) {
    memset(over, 'B', len); over[len] = '\0';
    if (!asyncParamCopy(probe, sizeof(probe), over)) { broke++; continue; }
    snprintf(wire, sizeof(wire), "at:%s", probe);
    if (protoBuildFrame(frame, sizeof(frame), PROTO_MAX_ADDR, 255, wire) <= 0) broke++;
  }
  ok("every accepted length builds a frame; the field never over-promises", broke == 0);
}

int main(void) {
  RUN(test_fits);
  RUN(test_refuses);
  RUN(test_bounds);
  RUN(test_field_is_protocol_sized);
  return H_REPORT();
}

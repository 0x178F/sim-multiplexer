/* A modem's +CMGL dump, and the record list a slave builds from it. Every byte
   here originates on somebody else's phone. */
#include "../../firmware/slave/src/sms_list.h"
#include "../../firmware/master/src/sms_parse.h"
#include <stdint.h>
#include <string.h>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  char in[4096];
  size_t n = size < sizeof(in) - 1 ? size : sizeof(in) - 1;
  memcpy(in, data, n); in[n] = '\0';

  struct { char buf[RESPONSE_BUF_SIZE]; unsigned char canary[32]; } g;
  memset(&g, 0x7E, sizeof(g));
  bool trunc = false;

  int built = buildSmsList(in, (n & 1) != 0, g.buf, RESPONSE_BUF_SIZE, &trunc);
  for (int i = 0; i < 32; i++) if (g.canary[i] != 0x7E) __builtin_trap();
  if (strlen(g.buf) >= RESPONSE_BUF_SIZE) __builtin_trap();
  if (built < 0) __builtin_trap();

  /* And the other half of the format, on the same bytes rather than on what the
     builder just produced -- a corrupted line, or an older slave. */
  SmsRecord rec[SMS_MAX_RECORDS];
  bool t2 = false;
  int parsed = smsParseList(in, rec, SMS_MAX_RECORDS, &t2);
  if (parsed < 0 || parsed > SMS_MAX_RECORDS) __builtin_trap();
  for (int i = 0; i < parsed; i++)
    if (!rec[i].from || !rec[i].timestamp || !rec[i].text) __builtin_trap();
  return 0;
}

/* Modem replies: a +CMGL header carries a sender name somebody else chose, and
   a USSD reply is free-form text from the operator. */
#include "../../firmware/slave/src/at_parse.h"
#include <stdint.h>
#include <string.h>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  char in[1024];
  size_t n = size < sizeof(in) - 1 ? size : sizeof(in) - 1;
  memcpy(in, data, n); in[n] = '\0';

  struct { char sender[20]; char date[24]; char status[16]; unsigned char canary[16]; } g;
  memset(&g, 0x7E, sizeof(g));
  parseSmsHeader(in, g.sender, g.date, g.status);
  for (int i = 0; i < 16; i++) if (g.canary[i] != 0x7E) __builtin_trap();

  struct { char out[32]; unsigned char canary[16]; } h;
  memset(&h, 0x7E, sizeof(h));
  extractQuotedString(in, (int)(n % 4), h.out, sizeof(h.out));
  for (int i = 0; i < 16; i++) if (h.canary[i] != 0x7E) __builtin_trap();

  /* at_parse.h promises out holds maxLen+1 bytes, so the canary has to sit at
     exactly maxLen+1. Given 32 bytes for a maxLen of 21, a write to out[25]
     lands in slack that neither the canary nor ASan can see. */
  struct { char out[22]; unsigned char canary[16]; } d;
  memset(&d, 0x7E, sizeof(d));
  extractDigits(in, d.out, 21, 10);
  for (int i = 0; i < 16; i++) if (d.canary[i] != 0x7E) __builtin_trap();

  struct { char out[11]; unsigned char canary[16]; } u;
  memset(&u, 0x7E, sizeof(u));
  extractUssdPhone(in, u.out, 10);
  for (int i = 0; i < 16; i++) if (u.canary[i] != 0x7E) __builtin_trap();

  char line[256];
  size_t m = n < sizeof(line) - 1 ? n : sizeof(line) - 1;
  memcpy(line, in, m); line[m] = '\0';
  int len = (int)m;
  trimRight(line, len);
  if (len < 0 || len > (int)m) __builtin_trap();
  return 0;
}

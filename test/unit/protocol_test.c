/* firmware/shared/protocol primitives: crc16, cobs, frame build and parse. */
#include "protocol.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "../harness.h"

static unsigned rs = 12345;
static unsigned rnd(void){ rs = rs*1103515245u + 12345u; return (rs>>16)&0x7FFF; }

/* Each test runs in its own process, so a seed advanced here is not carried
   into the next one. Seeding explicitly keeps the streams distinct and each
   test reproducible on its own. */

static void test_crc16(void){
  printf("--- CRC16-CCITT (poly 0x1021, init 0xFFFF) ---\n");
  struct { const char* in; uint16_t want; } v[] = {
    {"",                   0xFFFF},
    {"A",                  0xB915},
    {"123456789",          0x29B1},
    {"@1:0:ping",          0xFA40},
    {"@16:255:OK,slot=32", 0xC43D},
  };
  for (unsigned i = 0; i < sizeof(v)/sizeof(v[0]); i++) {
    uint16_t got = crc16((const uint8_t*)v[i].in, strlen(v[i].in));
    int good = (got == v[i].want);
    printf("  %-20s %04X (expected %04X) %s\n",
           v[i].in[0] ? v[i].in : "(empty)", got, v[i].want, good ? "OK" : "FAIL");
    if (!good) h_fails++;
  }
}

static void test_cobs_roundtrip(void){
  printf("--- COBS round-trip ---\n");
  rs = 12345;
  uint8_t src[600], enc[COBS_ENCODE_BUF_SIZE], dec[700];
  int rt = 0, rt_fail = 0;
  for (int it = 0; it < 40000; it++) {
    size_t n = 1 + rnd() % 540;
    int mode = it % 5;
    for (size_t k = 0; k < n; k++) {
      if      (mode == 0) src[k] = rnd() & 0xFF;
      else if (mode == 1) src[k] = 0x00;
      else if (mode == 2) src[k] = 1 + (rnd() % 255);
      else if (mode == 3) src[k] = (k % 254 == 0) ? 0x00 : 1 + (rnd() % 255);
      else                src[k] = (k == n-1) ? 0x00 : 1 + (rnd() % 255);
    }
    size_t e = cobsEncode(src, n, enc);
    for (size_t k = 0; k < e; k++) if (enc[k] == 0x00) { rt_fail++; break; }
    size_t d = cobsDecode(enc, e, dec, sizeof(dec));
    rt++;
    if (d != n || memcmp(src, dec, n) != 0) {
      rt_fail++;
      if (rt_fail < 4) printf("  FAIL n=%zu mode=%d -> dec=%zu\n", n, mode, d);
    }
  }
  printf("  %d round-trips, %d failures\n", rt, rt_fail);
  h_fails += rt_fail;
}

static void test_full_frame(void){
  printf("--- full frame ---\n");
  uint8_t enc[COBS_ENCODE_BUF_SIZE], dec[700];
  int fr = 0, fr_fail = 0;
  for (int a = 1; a <= 16; a++) for (int s = 0; s < 256; s += 37) {
    char inner[FRAME_BUF_SIZE];
    int pre = snprintf(inner, sizeof(inner), "@%d:%d:%s", a, s, "getPortStatus");
    int tot = pre + snprintf(inner + pre, sizeof(inner) - pre, "*%04X",
                             crc16((const uint8_t*)inner, pre));
    size_t e = cobsEncode((const uint8_t*)inner, tot, enc);
    size_t d = cobsDecode(enc, e, dec, sizeof(dec) - 1);
    dec[d] = '\0';
    fr++;
    char* star = strrchr((char*)dec, '*');
    if (!star || d != (size_t)tot ||
        (uint16_t)strtol(star + 1, NULL, 16) != crc16(dec, star - (char*)dec)) fr_fail++;
  }
  printf("  %d frames, %d failures\n", fr, fr_fail);
  h_fails += fr_fail;
}

static void test_bit_corruption(void){
  printf("--- single-bit corruption ---\n");
  rs = 998877;
  int t_data = 0, m_data = 0, t_crc = 0, m_crc = 0;
  for (int it = 0; it < 200000; it++) {
    char inner[128];
    int pre = snprintf(inner, sizeof(inner), "@%d:%d:OK,sig=%d", 1 + it%16, it%256, it%32);
    int tot = pre + snprintf(inner + pre, sizeof(inner) - pre, "*%04X",
                             crc16((const uint8_t*)inner, pre));
    int bit = rnd() % (tot * 8), byi = bit / 8;
    char bad[128];
    memcpy(bad, inner, tot); bad[tot] = '\0';
    bad[byi] ^= (1 << (bit % 8));
    char* st = strrchr(bad, '*');
    if (!st) continue;
    int detected = ((uint16_t)strtol(st + 1, NULL, 16) != crc16((uint8_t*)bad, st - bad));
    if (byi >= pre) { t_crc++;  if (!detected) m_crc++; }
    else            { t_data++; if (!detected) m_data++; }
  }
  printf("  DATA field: %6d flips, %d missed\n", t_data, m_data);
  printf("  CRC field : %6d flips, %d missed (hex case only, harmless)\n", t_crc, m_crc);
  h_fails += m_data;
}

static void test_buffer_budget(void){
  printf("--- buffer budget ---\n");
  uint8_t enc[COBS_ENCODE_BUF_SIZE], dec[700];

  char inner[CMD_FRAME_BUF_SIZE];
  size_t bodyMax = MAX_CMD_LEN - 1;
  int pre = snprintf(inner, sizeof(inner), "@%d:%d:", PROTO_MAX_ADDR, 255);
  memset(inner + pre, 'A', bodyMax - pre);
  int innerLen = (int)bodyMax;
  int tot = innerLen + snprintf(inner + innerLen, sizeof(inner) - innerLen,
                                "*%04X", crc16((const uint8_t*)inner, innerLen));
  size_t e = cobsEncode((const uint8_t*)inner, tot, enc);

  struct { const char* what; int got; int limit; } chk[] = {
    {"inner  <= MAX_CMD_LEN",        innerLen + 1, MAX_CMD_LEN},
    {"frame  <= CMD_FRAME_BUF_SIZE", tot + 1,      CMD_FRAME_BUF_SIZE},
    {"COBS+delimiter <= CMD_COBS_BUF_SIZE", (int)e + 1, CMD_COBS_BUF_SIZE},
  };
  for (unsigned i = 0; i < sizeof(chk)/sizeof(chk[0]); i++) {
    int good = chk[i].got <= chk[i].limit;
    printf("  %-40s %4d / %4d %s\n", chk[i].what, chk[i].got, chk[i].limit, good ? "OK" : "FAIL");
    if (!good) h_fails++;
  }

  size_t d = cobsDecode(enc, e, dec, CMD_FRAME_BUF_SIZE - 1);
  ok("worst-case command round-trip",
     d == (size_t)tot && memcmp(inner, dec, tot) == 0);

  ok("response direction budget",
     (RESPONSE_BUF_SIZE + 16 <= FRAME_BUF_SIZE) &&
     (FRAME_BUF_SIZE + FRAME_BUF_SIZE/254 + 2 <= COBS_ENCODE_BUF_SIZE));

  /* The address digits are part of the frame budget measured above: the
     longest inner frame this test builds uses PROTO_MAX_ADDR, so the budget
     only holds while the constant stays within those digits. */
  ok("the address fits the digits the frame budget assumed",
     PROTO_MAX_ADDR >= 1 && PROTO_MAX_ADDR <= 99);
}

/* The shortest frame the protocol allows, and the two bounds that protect the
   caller's buffers. protoParseFrame's dataOutSize check and cobsDecode's dstLen
   check are the only guards either function has against writing past what it
   was handed, and neither had a named assertion. */
static void test_frame_floor(void){
  printf("--- shortest legal frame ---\n");
  char inner[FRAME_BUF_SIZE];
  char data[64];
  uint8_t a, q;

  int n = protoBuildFrame(inner, sizeof(inner), 1, 0, "");
  printf("      empty payload builds %d bytes: \"%s\"\n", n, inner);
  eqi("an empty payload is PROTO_MIN_FRAME_LEN bytes", n, PROTO_MIN_FRAME_LEN);
  ok("and it parses", protoParseFrame(inner, n, &a, &q, data, sizeof(data)));
  eqi("  address survives", a, 1);
  eqi("  sequence survives", q, 0);
  eq("  payload is empty", data, "");

  ok("one byte below the floor is refused",
     !protoParseFrame(inner, PROTO_MIN_FRAME_LEN - 1, &a, &q, data, sizeof(data)));

  n = protoBuildFrame(inner, sizeof(inner), 1, 0, "x");
  ok("a one-character payload parses too",
     protoParseFrame(inner, n, &a, &q, data, sizeof(data)));
  eq("  payload correct", data, "x");
}

static void test_dataout_bound(void){
  printf("--- protoParseFrame respects dataOutSize ---\n");
  char inner[FRAME_BUF_SIZE];
  int n = protoBuildFrame(inner, sizeof(inner), 2, 9, "12345");

  struct { char buf[8]; unsigned char canary[8]; } g;

  memset(&g, 0x7E, sizeof(g));
  ok("a buffer exactly the payload's length is REFUSED, not truncated",
     !protoParseFrame(inner, n, NULL, NULL, g.buf, 5));
  eq("  the output is emptied on refusal", g.buf, "");

  memset(&g, 0x7E, sizeof(g));
  ok("one more byte, for the terminator, is accepted",
     protoParseFrame(inner, n, NULL, NULL, g.buf, 6));
  eq("  payload correct", g.buf, "12345");
  ok("  the terminator sits at out[payload]", g.buf[5] == '\0');

  memset(&g, 0x7E, sizeof(g));
  protoParseFrame(inner, n, NULL, NULL, g.buf, 5);
  int intact = 1;
  for (int i = 0; i < 8; i++) if (g.canary[i] != 0x7E) intact = 0;
  ok("  nothing is written past the caller's buffer", intact);

  ok("a null dataOut is refused, not dereferenced",
     !protoParseFrame(inner, n, NULL, NULL, NULL, 64));
}

static void test_cobs_dst_bound(void){
  printf("--- cobsDecode respects dstLen ---\n");
  uint8_t src[64], enc[COBS_ENCODE_BUF_SIZE];
  for (int i = 0; i < 64; i++) src[i] = (uint8_t)(1 + i);
  size_t e = cobsEncode(src, 64, enc);

  struct { uint8_t buf[64]; unsigned char canary[8]; } g;

  memset(&g, 0x7E, sizeof(g));
  eqi("decoding 64 bytes into 64 succeeds", (int)cobsDecode(enc, e, g.buf, 64), 64);

  memset(&g, 0x7E, sizeof(g));
  eqi("decoding 64 bytes into 63 returns 0", (int)cobsDecode(enc, e, g.buf, 63), 0);
  int intact = 1;
  for (int i = 0; i < 8; i++) if (g.canary[i] != 0x7E) intact = 0;
  ok("  nothing is written past the destination", intact);

  memset(&g, 0x7E, sizeof(g));
  eqi("a zero-length destination returns 0", (int)cobsDecode(enc, e, g.buf, 0), 0);
  intact = 1;
  for (int i = 0; i < 8; i++) if (g.canary[i] != 0x7E) intact = 0;
  ok("  and writes nothing at all", intact && g.buf[0] == 0x7E);

  /* The zero-run path writes a byte the length loop never counted, so it needs
     its own bound check. Build a payload that is all zeroes to exercise it. */
  uint8_t zeros[32];
  memset(zeros, 0x00, sizeof(zeros));
  e = cobsEncode(zeros, sizeof(zeros), enc);
  memset(&g, 0x7E, sizeof(g));
  eqi("an all-zero payload decodes back to its length",
      (int)cobsDecode(enc, e, g.buf, sizeof(zeros)), (int)sizeof(zeros));
  memset(&g, 0x7E, sizeof(g));
  eqi("  and is refused one byte short",
      (int)cobsDecode(enc, e, g.buf, sizeof(zeros) - 1), 0);
  intact = 1;
  for (int i = 0; i < 8; i++) if (g.canary[i] != 0x7E) intact = 0;
  ok("  without writing past the destination", intact);
}

/* The 256-entry table is transcribed by hand, and it has been wrong before:
   typos in three separate rows once cost days of debugging. Reference vectors
   only exercise the entries their particular bytes happen to index, and the
   corruption sweep cannot help -- a table with a typo is still a hash, so it
   still detects corruption. Nothing here checked the table itself.

   The table is static, but every entry can be recovered through crc16(). For a
   single byte b, crc = (0xFFFF << 8) ^ table[(0xFF ^ b)], so
   table[i] == crc16({0xFF ^ i}, 1) ^ 0xFF00. Recompute all 256 from the
   polynomial and compare. */
static uint16_t tableEntry(int i){
  uint8_t b = (uint8_t)(0xFF ^ i);
  return (uint16_t)(crc16(&b, 1) ^ 0xFF00);
}

static void test_crc16_table(void){
  printf("--- the whole CRC table, entry by entry ---\n");
  int wrong = 0, firstBad = -1;
  for (int i = 0; i < 256; i++) {
    uint16_t want = (uint16_t)(i << 8);
    for (int b = 0; b < 8; b++)
      want = (want & 0x8000) ? (uint16_t)((want << 1) ^ 0x1021) : (uint16_t)(want << 1);

    uint16_t got = tableEntry(i);
    if (got != want) {
      if (firstBad < 0) firstBad = i;
      if (wrong < 6)
        printf("      table[%3d] = %04X, the polynomial gives %04X\n", i, got, want);
      wrong++;
    }
  }
  if (wrong) printf("      %d of 256 entries are wrong, first at %d\n", wrong, firstBad);
  ok("all 256 entries match poly 0x1021, msb-first", wrong == 0);

  /* The reference vectors below only reach a handful of entries; count them so
     the gap this test closes stays visible. */
  int touched[256] = {0};
  const char* v[] = { "", "A", "123456789", "@1:0:ping", "@16:255:OK,slot=32" };
  for (unsigned k = 0; k < sizeof(v)/sizeof(v[0]); k++) {
    uint16_t crc = 0xFFFF;
    for (const char* c = v[k]; *c; c++) {
      touched[((crc >> 8) ^ (uint8_t)*c) & 0xFF] = 1;
      crc = (uint16_t)((crc << 8) ^ tableEntry(((crc >> 8) ^ (uint8_t)*c) & 0xFF));
    }
  }
  int n = 0;
  for (int i = 0; i < 256; i++) n += touched[i];
  /* Not an assertion. 37 characters can mark at most 37 of 256 entries, so any
     bound here holds whatever the table does -- the entry-by-entry check above
     is the one that can fail. This number just shows how little the vectors
     would have covered on their own. */
  printf("      the reference vectors reach %d of the 256 entries; the check above covers all 256\n", n);
}

int main(void){
  RUN(test_crc16);
  RUN(test_crc16_table);
  RUN(test_cobs_roundtrip);
  RUN(test_full_frame);
  RUN(test_bit_corruption);
  RUN(test_buffer_budget);
  RUN(test_frame_floor);
  RUN(test_dataout_bound);
  RUN(test_cobs_dst_bound);
  return H_REPORT();
}

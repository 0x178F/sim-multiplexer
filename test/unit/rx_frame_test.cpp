/* firmware/master/src/rx_frame.cpp
 *
 * The one place in the master that decides what comes off the wire. Bytes are
 * fed straight in rather than through a fake serial port, because the buffer
 * is independent of time and hardware. */
#include "../../firmware/master/src/rx_frame.h"
#include <stdio.h>
#include <string.h>
#include "../harness.h"

static int push_frame(RxBuf* rb, uint8_t addr, uint8_t seq, const char* data) {
  char inner[CMD_FRAME_BUF_SIZE];
  int n = protoBuildFrame(inner, sizeof(inner), addr, seq, data);
  if (n < 0) return 0;
  uint8_t enc[COBS_ENCODE_BUF_SIZE];
  size_t e = cobsEncode((const uint8_t*)inner, n, enc);
  for (size_t i = 0; i < e; i++) if (!rxBufPush(rb, enc[i])) return 0;
  return rxBufPush(rb, COBS_DELIMITER);
}

/* The decode gate used to sit at 13 bytes while the protocol's own floor is
   PROTO_MIN_FRAME_LEN (10), so a reply with an empty or one-character payload
   was dropped here -- silently, with no counter and no log line, and the
   comment above the gate claimed protoParseFrame would have rejected it. */
static void test_short_frames(void) {
  printf("--- frames at the protocol's length floor ---\n");
  RxBuf rb;
  char out[RESPONSE_BUF_SIZE];

  rxBufReset(&rb);
  strcpy(out, "DOKUNMA");
  ok("an empty-payload frame goes on the wire", push_frame(&rb, 3, 7, ""));
  ok("  and is accepted, not dropped by the gate",
     rxBufNext(&rb, 3, 7, out, sizeof(out)) == 1);
  eq("  the payload is empty", out, "");
  ok("  the buffer empties", rb.len == 0);

  rxBufReset(&rb);
  ok("a one-character payload is accepted", push_frame(&rb, 3, 7, "x")
     && rxBufNext(&rb, 3, 7, out, sizeof(out)) == 1);
  eq("  body correct", out, "x");

  /* Every payload length from empty upwards must survive, so no future floor
     can quietly cut the short end off again. */
  int dropped = 0;
  char body[24];
  for (int len = 0; len < 20; len++) {
    memset(body, 'a', len); body[len] = '\0';
    rxBufReset(&rb);
    push_frame(&rb, 3, 7, body);
    if (rxBufNext(&rb, 3, 7, out, sizeof(out)) != 1 || strcmp(out, body) != 0) {
      printf("      payload of %d byte(s) was dropped\n", len);
      dropped++;
    }
  }
  ok("every payload length from 0 to 19 survives the wire", dropped == 0);
}

static void test_normal(void) {
  printf("--- normal frame ---\n");
  RxBuf rb; rxBufReset(&rb);
  char out[RESPONSE_BUF_SIZE];

  ok("the frame goes on the wire", push_frame(&rb, 3, 7, "PING,1,1,1,25"));
  ok("the frame is accepted", rxBufNext(&rb, 3, 7, out, sizeof(out)) == 1);
  eq("  body correct", out, "PING,1,1,1,25");
  ok("the buffer empties", rb.len == 0);
  ok("a second call returns -1 (no frame)",
     rxBufNext(&rb, 3, 7, out, sizeof(out)) == -1);
}

static void test_partial(void) {
  printf("--- partial frame ---\n");
  RxBuf rb; rxBufReset(&rb);
  char out[RESPONSE_BUF_SIZE];

  char inner[CMD_FRAME_BUF_SIZE];
  int n = protoBuildFrame(inner, sizeof(inner), 3, 7, "PING,1,1,1,25");
  uint8_t enc[COBS_ENCODE_BUF_SIZE];
  size_t e = cobsEncode((const uint8_t*)inner, n, enc);

  for (size_t i = 0; i < e; i++) rxBufPush(&rb, enc[i]);
  ok("-1 until the delimiter arrives", rxBufNext(&rb, 3, 7, out, sizeof(out)) == -1);
  ok("  the bytes wait in the buffer", rb.len == (int)e);

  rxBufPush(&rb, COBS_DELIMITER);
  ok("accepted once the delimiter arrives", rxBufNext(&rb, 3, 7, out, sizeof(out)) == 1);
  eq("  body correct", out, "PING,1,1,1,25");
}

static void test_trailing_trim(void) {
  printf("--- trailing whitespace is trimmed ---\n");
  RxBuf rb; rxBufReset(&rb);
  char out[RESPONSE_BUF_SIZE];

  push_frame(&rb, 3, 7, "OK\r\n");
  ok("a reply ending in CRLF is accepted", rxBufNext(&rb, 3, 7, out, sizeof(out)) == 1);
  eq("  the CRLF is trimmed", out, "OK");

  rxBufReset(&rb);
  push_frame(&rb, 3, 7, "PORT,3,READY   ");
  ok("a reply with trailing spaces is accepted", rxBufNext(&rb, 3, 7, out, sizeof(out)) == 1);
  eq("  the spaces are trimmed", out, "PORT,3,READY");

  rxBufReset(&rb);
  push_frame(&rb, 3, 7, "A \r\n \r");
  ok("a mixed trailing run", rxBufNext(&rb, 3, 7, out, sizeof(out)) == 1);
  eq("  all of it is trimmed", out, "A");

  rxBufReset(&rb);
  push_frame(&rb, 3, 7, "  inner spaces  kept  ");
  ok("a reply with inner spaces", rxBufNext(&rb, 3, 7, out, sizeof(out)) == 1);
  eq("  only the tail is trimmed; leading and inner spaces stay", out, "  inner spaces  kept");
}

static void test_addr_seq(void) {
  printf("--- address and sequence filter ---\n");
  RxBuf rb; rxBufReset(&rb);
  char out[RESPONSE_BUF_SIZE];

  push_frame(&rb, 4, 7, "BASKA");
  strcpy(out, "DOKUNMA");
  ok("a frame from another address is rejected",
     rxBufNext(&rb, 3, 7, out, sizeof(out)) == 0);
  eq("  nothing is written to the output buffer", out, "DOKUNMA");
  ok("  it is consumed anyway", rb.len == 0);

  push_frame(&rb, 3, 6, "STALE,OK");
  strcpy(out, "DOKUNMA");
  ok("a stale seq is rejected", rxBufNext(&rb, 3, 6 + 1, out, sizeof(out)) == 0);
  eq("  nothing is written to the output buffer", out, "DOKUNMA");
}

static void test_corrupt(void) {
  printf("--- corrupted frame ---\n");
  RxBuf rb; rxBufReset(&rb);
  char out[RESPONSE_BUF_SIZE];

  char inner[CMD_FRAME_BUF_SIZE];
  int n = protoBuildFrame(inner, sizeof(inner), 3, 7, "PING,1,1,1,25");
  uint8_t enc[COBS_ENCODE_BUF_SIZE];
  size_t e = cobsEncode((const uint8_t*)inner, n, enc);
  enc[e / 2] ^= 0x08;
  for (size_t i = 0; i < e; i++) rxBufPush(&rb, enc[i]);
  rxBufPush(&rb, COBS_DELIMITER);
  ok("a bad crc is rejected", rxBufNext(&rb, 3, 7, out, sizeof(out)) == 0);
  ok("  the buffer is cleared anyway", rb.len == 0);

  rxBufReset(&rb);
  for (int i = 0; i < 5; i++) rxBufPush(&rb, 0x41);
  rxBufPush(&rb, COBS_DELIMITER);
  ok("a frame under the floor is rejected", rxBufNext(&rb, 3, 7, out, sizeof(out)) == 0);
  ok("  it is consumed", rb.len == 0);

  rxBufReset(&rb);
  rxBufPush(&rb, COBS_DELIMITER);
  ok("a lone delimiter is rejected", rxBufNext(&rb, 3, 7, out, sizeof(out)) == 0);
  ok("  it is consumed", rb.len == 0);
}

static void test_back_to_back(void) {
  printf("--- back-to-back frames ---\n");
  RxBuf rb; rxBufReset(&rb);
  char out[RESPONSE_BUF_SIZE];

  push_frame(&rb, 3, 6, "STALE");
  push_frame(&rb, 3, 7, "FRESH");

  int r1 = rxBufNext(&rb, 3, 7, out, sizeof(out));
  ok("the stale one is rejected but consumed", r1 == 0);
  int r2 = rxBufNext(&rb, 3, 7, out, sizeof(out));
  ok("the correct frame behind it is accepted", r2 == 1);
  eq("  body correct", out, "FRESH");
  ok("the buffer empties", rb.len == 0);
}

static void test_noise(void) {
  printf("--- line noise ---\n");
  RxBuf rb; rxBufReset(&rb);
  char out[RESPONSE_BUF_SIZE];

  for (int i = 0; i < 40; i++) rxBufPush(&rb, (uint8_t)(0x30 + (i % 60)));
  rxBufPush(&rb, COBS_DELIMITER);
  push_frame(&rb, 3, 7, "SAG,KALDI");

  ok("the garbage is rejected", rxBufNext(&rb, 3, 7, out, sizeof(out)) == 0);
  ok("the frame behind it is accepted", rxBufNext(&rb, 3, 7, out, sizeof(out)) == 1);
  eq("  body correct", out, "SAG,KALDI");
}

static void test_overflow_resync(void) {
  printf("--- resync on buffer overflow ---\n");
  RxBuf rb; rxBufReset(&rb); rb.resyncs = 0;
  char out[RESPONSE_BUF_SIZE];

  int pushed = 0;
  while (pushed < (int)sizeof(rb.buf) - 1 && rxBufPush(&rb, 0x41)) pushed++;
  ok("the buffer fills", pushed == (int)sizeof(rb.buf) - 1);
  ok("  no delimiter, so no frame comes out",
     rxBufNext(&rb, 3, 7, out, sizeof(out)) == -1);
  ok("  no drain needed (no frame waiting)", !rxBufNeedsDrain(&rb));

  ok("a full buffer with no delimiter resyncs", rxBufPush(&rb, 0x42));
  ok("  the buffer was dropped", rb.len == 1);
  ok("  the counter went up", rb.resyncs == 1);

  rxBufReset(&rb); rb.resyncs = 0;
  for (int i = 0; i < (int)sizeof(rb.buf) + 200; i++) rxBufPush(&rb, 0x41);
  ok("a frame CAN get in after the noise", push_frame(&rb, 3, 7, "BROKEN"));
  ok("  a second frame gets in too", push_frame(&rb, 3, 7, "KURTULDU"));
  ok("  the resync was counted", rb.resyncs > 0);

  out[0] = '\0';
  int r, got = 0, guard = 0;
  while ((r = rxBufNext(&rb, 3, 7, out, sizeof(out))) >= 0 && ++guard < 64)
    if (r == 1) got = 1;
  ok("the second frame after the noise is read", got);
  eq("  body correct", out, "KURTULDU");
}

static void test_full_with_frame_is_kept(void) {
  printf("--- a frame waiting in a full buffer is kept ---\n");
  RxBuf rb; rxBufReset(&rb); rb.resyncs = 0;
  char out[RESPONSE_BUF_SIZE];

  push_frame(&rb, 3, 7, "KORUNSUN");
  while (rb.len < (int)sizeof(rb.buf) - 1) rxBufPush(&rb, 0x41);

  ok("the buffer is full and holds a frame", rxBufNeedsDrain(&rb));
  ok("  the push is refused (NO resync)", !rxBufPush(&rb, 0x42));
  ok("  the counter did not move", rb.resyncs == 0);
  ok("the frame is still readable", rxBufNext(&rb, 3, 7, out, sizeof(out)) == 1);
  eq("  body correct", out, "KORUNSUN");
  ok("room frees up after the drain", rxBufPush(&rb, 0x42));
}

static void test_fuzz(void) {
  printf("--- random byte stream: no crash, no overrun ---\n");
  RxBuf rb; rxBufReset(&rb);
  struct { char payload[RESPONSE_BUF_SIZE]; uint8_t canary[16]; } g;
  memset(&g, 0x7E, sizeof(g));

  unsigned rs = 1234567;
  int accepted = 0;
  for (int i = 0; i < 400000; i++) {
    rs = rs * 1103515245u + 12345u;
    uint8_t b = (uint8_t)((rs >> 16) & 0xFF);
    if (!rxBufPush(&rb, b)) rxBufReset(&rb);
    int r, guard = 0;

    while ((r = rxBufNext(&rb, 3, 7, g.payload, sizeof(g.payload))) >= 0) {
      if (r == 1) accepted++;
      if (++guard > (int)sizeof(rb.buf)) {
        printf("  INFINITE LOOP: rxBufNext is not consuming the frame\n");
        h_fails++;
        rxBufReset(&rb);
        break;
      }
    }
  }
  printf("  400000 random bytes, accepted by chance: %d\n", accepted);
  ok("the canary is intact",
     g.canary[0] == 0x7E && g.canary[15] == 0x7E);
  ok("the buffer bounds held", rb.len >= 0 && rb.len < (int)sizeof(rb.buf));
}

int main(void) {
  RUN(test_short_frames);
  RUN(test_normal);
  RUN(test_partial);
  RUN(test_trailing_trim);
  RUN(test_addr_seq);
  RUN(test_corrupt);
  RUN(test_back_to_back);
  RUN(test_noise);
  RUN(test_overflow_resync);
  RUN(test_full_with_frame_is_kept);
  RUN(test_fuzz);
  return H_REPORT();
}

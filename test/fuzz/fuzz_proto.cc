/* Frames as they arrive: arbitrary bytes, then a delimiter. */
#include "protocol.h"
#include <stdint.h>
#include <stddef.h>
#include <string.h>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  if (size > CMD_COBS_BUF_SIZE) size = CMD_COBS_BUF_SIZE;

  uint8_t decoded[FRAME_BUF_SIZE];
  size_t d = cobsDecode(data, size, decoded, sizeof(decoded) - 1);
  if (d >= sizeof(decoded)) __builtin_trap();     /* must never overrun */
  decoded[d] = '\0';

  uint8_t addr, seq;
  char out[RESPONSE_BUF_SIZE];
  protoParseFrame((const char*)decoded, d, &addr, &seq, out, sizeof(out));

  /* And the same bytes as a frame directly, without the COBS layer. */
  char raw[CMD_FRAME_BUF_SIZE];
  size_t n = size < sizeof(raw) - 1 ? size : sizeof(raw) - 1;
  memcpy(raw, data, n); raw[n] = '\0';
  protoParseFrame(raw, n, &addr, &seq, out, sizeof(out));
  return 0;
}

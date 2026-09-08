#pragma once
/* RS-485 receive buffer: bytes in, frames out.
 *
 * Wire: [COBS(inner)][0x00]   inner: "@ADDR:SEQ:DATA*CRC16_HEX"
 */

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <protocol.h>

typedef struct {
  uint8_t buf[COBS_ENCODE_BUF_SIZE];
  int len;
  unsigned resyncs;
} RxBuf;

void rxBufReset(RxBuf* rb);

/* Adds a byte.
 *
 * A full buffer is two different situations:
 *   - it holds a delimiter: a complete frame is waiting. Returns false; the
 *     caller drains with rxBufNext first.
 *   - it holds none: all of it is line noise that belongs to no frame. The
 *     buffer is dropped, resyncs is bumped, the byte is stored and true is
 *     returned. Without this the noise wedges the buffer shut and the real
 *     reply behind it can never get in, so the command times out.
 */
bool rxBufPush(RxBuf* rb, uint8_t b);

bool rxBufNeedsDrain(const RxBuf* rb);

/* Consumes one delimiter-terminated frame if there is one.
 *    1  decoded, addr and seq matched, payload written
 *    0  a frame was there but rejected (too short, bad crc, wrong addr/seq)
 *   -1  nothing complete yet
 * A rejected frame is consumed too, so keep calling until -1. */
int rxBufNext(RxBuf* rb, uint8_t wantAddr, uint8_t wantSeq,
              char* payload, size_t payloadSize);

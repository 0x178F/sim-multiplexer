#include "rx_frame.h"
#include <string.h>

static bool hasDelimiter(const RxBuf* rb) {
  for (int i = 0; i < rb->len; i++) if (rb->buf[i] == COBS_DELIMITER) return true;
  return false;
}

void rxBufReset(RxBuf* rb) {
  rb->len = 0;
}

bool rxBufNeedsDrain(const RxBuf* rb) {
  return rb->len >= (int)sizeof(rb->buf) - 1 && hasDelimiter(rb);
}

bool rxBufPush(RxBuf* rb, uint8_t b) {
  if (rb->len >= (int)sizeof(rb->buf) - 1) {

    if (hasDelimiter(rb)) return false;

    rb->len = 0;
    rb->resyncs++;
  }
  rb->buf[rb->len++] = b;
  return true;
}

int rxBufNext(RxBuf* rb, uint8_t wantAddr, uint8_t wantSeq,
              char* payload, size_t payloadSize) {
  int delimIdx = -1;
  for (int i = 0; i < rb->len; i++) {
    if (rb->buf[i] == COBS_DELIMITER) { delimIdx = i; break; }
  }
  if (delimIdx < 0) return -1;

  int accepted = 0;

  /* Skip the decode for anything too short to be a frame. The floor has to be
     the protocol's own minimum: this read 13 before, which is above the real
     minimum of 10, so an empty-payload reply -- legal, and accepted by
     protoParseFrame -- was dropped here without a counter or a log line. The
     comment that stood here called the check an optimisation and claimed
     protoParseFrame rejected those frames anyway. It does not. */
  if (delimIdx >= PROTO_MIN_FRAME_LEN) {

    uint8_t decoded[FRAME_BUF_SIZE];

    size_t decLen = cobsDecode(rb->buf, delimIdx, decoded, sizeof(decoded) - 1);
    decoded[decLen] = '\0';

    uint8_t addr, seq;
    char body[RESPONSE_BUF_SIZE];
    if (protoParseFrame(reinterpret_cast<const char*>(decoded), decLen, &addr, &seq, body, sizeof(body))
        && addr == wantAddr

        /* Address alone is not enough. The slave blocks for seconds in places
           (startUssdQuery ~10 s), the master times out and sends the next
           command, and the late old reply would then be taken as the new
           command's. slaveSetSlot judges success with strstr(resp,"OK"), so a
           stale "OK" makes the master record the wrong slot. Retries reuse the
           same seq, so this does not break them. */
        && seq == wantSeq) {
      int len = (int)strlen(body);
      while (len > 0 && (body[len-1] == ' ' || body[len-1] == '\r' || body[len-1] == '\n'))
        body[--len] = '\0';
      if ((size_t)len < payloadSize) {
        memcpy(payload, body, (size_t)len + 1);
        accepted = 1;
      }
    }
  }

  memmove(rb->buf, rb->buf + delimIdx + 1, rb->len - delimIdx - 1);
  rb->len -= (delimIdx + 1);
  return accepted;
}

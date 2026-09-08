#include "slave_link.h"
#include <stdio.h>
#include <string.h>

/* COBS-encodes one frame and appends the delimiter. */
static int encodeWire(const char* frame, int frameLen, uint8_t* wire, size_t wireSize) {
  if (!wire || frameLen <= 0) return -1;

  /* cobsEncode takes no destination bound, so the room has to be proved first:
     it adds one code byte per run of at most 254, plus a leading one. Encoding
     straight into the caller's buffer keeps a second COBS_ENCODE_BUF_SIZE off
     the stack, which matters in a path already holding a decode buffer and a
     payload on a part with 20 KB of RAM. */
  size_t need = (size_t)frameLen + (size_t)frameLen / 254 + 2;
  if (need > wireSize) return -1;

  /* need is COBS's exact worst case plus the delimiter, so the pre-check above
     is the only bound there is: a second one here would run after cobsEncode
     had already written. */
  size_t encLen = cobsEncode(reinterpret_cast<const uint8_t*>(frame), (size_t)frameLen, wire);
  wire[encLen] = COBS_DELIMITER;
  return (int)encLen + 1;
}

void slaveLinkInit(SlaveLink* l, uint8_t addr) {
  l->len = 0;
  l->lastSeq = 0xFF;
  l->lastCommand[0] = '\0';
  l->cachedResponse[0] = '\0';
  l->replyAddr = addr;
  l->replySeq = 0;
  addrFilterInit(&l->addr, addr);
}

void slaveLinkAddressChanged(SlaveLink* l, uint8_t newAddr, unsigned long now) {
  addrFilterChanged(&l->addr, newAddr, now);
}

void slaveLinkResetRx(SlaveLink* l) {
  l->len = 0;
}

SlaveLinkEvent slaveLinkPush(SlaveLink* l, uint8_t byte, unsigned long now,
                             char* cmdOut, size_t cmdOutSize) {
  if (byte != COBS_DELIMITER) {
    /* A frame longer than the buffer is dropped byte by byte rather than
       wrapping: the delimiter that follows will discard what was kept, and a
       half frame can never pass the CRC anyway. */
    if (l->len < (int)sizeof(l->buf) - 1) l->buf[l->len++] = byte;
    return SLAVE_LINK_NONE;
  }

  if (l->len == 0) return SLAVE_LINK_NONE;

  uint8_t decoded[CMD_FRAME_BUF_SIZE];
  size_t decLen = cobsDecode(l->buf, (size_t)l->len, decoded, sizeof(decoded) - 1);
  decoded[decLen] = '\0';
  l->len = 0;

  uint8_t rxAddr, rxSeq;
  char payload[MAX_CMD_LEN];
  if (!protoParseFrame(reinterpret_cast<const char*>(decoded), decLen, &rxAddr, &rxSeq,
                       payload, sizeof(payload))) return SLAVE_LINK_NONE;

  if (!addrFilterAccepts(&l->addr, rxAddr, now)) return SLAVE_LINK_NONE;

  /* Same sequence AND same text: this is the master repeating itself, not a new
     command that happens to reuse the number. */
  if (rxSeq == l->lastSeq && l->cachedResponse[0] != '\0' &&
      strcmp(l->lastCommand, payload) == 0) {
    return SLAVE_LINK_REPLAY;
  }

  l->lastSeq = rxSeq;
  snprintf(l->lastCommand, sizeof(l->lastCommand), "%s", payload);

  /* Answer on the address the request arrived on: "setaddr" changes the address
     before the reply is built, and the master is still listening to the old
     one. */
  l->replyAddr = rxAddr;
  l->replySeq  = rxSeq;

  if (cmdOut && cmdOutSize) snprintf(cmdOut, cmdOutSize, "%s", payload);
  return SLAVE_LINK_COMMAND;
}

int slaveLinkReply(SlaveLink* l, const char* data, uint8_t* wire, size_t wireSize) {
  char frame[FRAME_BUF_SIZE];
  int len = protoBuildFrame(frame, sizeof(frame), l->replyAddr, l->replySeq, data);
  if (len < 0) {
    len = protoBuildFrame(frame, sizeof(frame), l->replyAddr, l->replySeq, "ERR,too_long");
    if (len < 0) return -1;
  }

  memcpy(l->cachedResponse, frame, (size_t)len + 1);
  return encodeWire(frame, len, wire, wireSize);
}

int slaveLinkReplayFrame(const SlaveLink* l, uint8_t* wire, size_t wireSize) {
  int len = (int)strlen(l->cachedResponse);
  if (len == 0) return -1;
  return encodeWire(l->cachedResponse, len, wire, wireSize);
}

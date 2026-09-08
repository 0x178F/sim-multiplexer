#pragma once
/* The slave's half of the RS-485 link: bytes in, commands out, frames back.
 *
 * Kept out of loop() so the rules that matter most -- which frames are
 * accepted, and when a retry is replayed instead of re-run -- are testable
 * against the code itself rather than a copy of it
 * (test/unit/link_test.cpp).
 *
 * Hardware stays out: the caller does Serial.read(), the direction pin and
 * Serial.write(). This side decides.
 */

#include <stddef.h>
#include <stdint.h>
#include "protocol.h"
#include "addr_filter.h"

typedef enum {
  SLAVE_LINK_NONE = 0,  /* nothing to do with this byte yet          */
  SLAVE_LINK_COMMAND,   /* run the command in cmdOut, then reply     */
  SLAVE_LINK_REPLAY     /* a retry: send the cached frame unchanged  */
} SlaveLinkEvent;

typedef struct {
  uint8_t buf[CMD_COBS_BUF_SIZE];   /* bytes since the last delimiter */
  int     len;

  /* The replay cache. A retry reuses the sequence number, so a command that
     already ran must be answered from here rather than run again -- "setslot"
     twice moves the mux twice, and "smssil" twice deletes twice. */
  uint8_t lastSeq;
  char    lastCommand[MAX_CMD_LEN];
  char    cachedResponse[FRAME_BUF_SIZE];

  uint8_t replyAddr;                /* address the command in flight arrived on */
  uint8_t replySeq;

  AddrFilter addr;
} SlaveLink;

void slaveLinkInit(SlaveLink* l, uint8_t addr);

/* Tells the link its address changed, so the old one stays acceptable long
   enough for a retry of the setaddr whose ack was lost. */
void slaveLinkAddressChanged(SlaveLink* l, uint8_t newAddr, unsigned long now);

/* Drops a part-received frame; for the receive timeout. */
void slaveLinkResetRx(SlaveLink* l);

/* Feeds one received byte. On SLAVE_LINK_COMMAND the payload is in cmdOut and
   the caller must follow with slaveLinkReply. */
SlaveLinkEvent slaveLinkPush(SlaveLink* l, uint8_t byte, unsigned long now,
                             char* cmdOut, size_t cmdOutSize);

/* Frames the answer to the command in flight, caches it, and writes the wire
   bytes (COBS plus the delimiter) into wire. Returns the length, or -1 when it
   does not fit. A response too long for a frame is replaced by "ERR,too_long"
   rather than dropped, so the master gets an answer instead of a timeout. */
int slaveLinkReply(SlaveLink* l, const char* data, uint8_t* wire, size_t wireSize);

/* The cached answer, framed again for a retry. Returns the length, or -1. */
int slaveLinkReplayFrame(const SlaveLink* l, uint8_t* wire, size_t wireSize);

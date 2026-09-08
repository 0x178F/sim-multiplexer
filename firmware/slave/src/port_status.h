#pragma once
/* Producer of the PORT reply.
 *
 * The master's parsePortResponse reads what this writes; only the reader had a
 * test. Eleven fields in a fixed order, where a one-place shift is silent --
 * the iccid lands in the imsi and nothing complains.
 *
 *   PORT,addr,status,signal,sim,locked,imei,iccid,imsi,phone,operator
 *
 * The status word is derived here rather than at the call site so the rule can
 * be tested: a phone number is only reported once the card it belongs to has
 * been confirmed, which is what stops the previous card's number appearing
 * under "ready" after a slot switch.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* "PORT," + addr(3) + status(10) + signal(4) + sim(1) + locked(1) + the five
   text fields, with a separator before each and a terminator: sized from the
   fields rather than a round number, so a longer operator name cannot start
   silently truncating the reply. */
#define PORT_REPLY_BUF_SIZE  160

typedef struct {
  uint8_t     addr;
  bool        simPresent;
  bool        locked;
  bool        net;
  int         signal;
  const char* imei;         /* cached; "" when the modem has not answered yet */
  const char* liveIccid;    /* read from the card now; "" before it is read */
  const char* cachedIccid;  /* what the slot's eeprom record holds */
  const char* cachedPhone;  /* the number cached against cachedIccid */
  const char* imsi;
  const char* op;
} PortInputs;

/* The status word alone, for callers that only need the verdict. */
const char* portStatusWord(const PortInputs* in);

/* Writes the PORT reply. Returns the length, or -1 when it does not fit --
   snprintf would have cut a field in half and the master would have read the
   remainder as the next one. */
int buildPortStatus(const PortInputs* in, char* out, size_t outSize);

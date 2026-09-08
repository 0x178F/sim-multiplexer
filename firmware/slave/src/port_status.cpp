#include "port_status.h"
#include <stdio.h>
#include <string.h>

static const char* orEmpty(const char* s) { return s ? s : ""; }

/* A cached number is only this card's number if this card has been identified
   and matches the record it was cached against. Guarding on "iccid is known AND
   differs" is not enough: the live iccid is empty for every moment between a
   slot switch and the first successful read, and the cached number would be
   reported as confirmed, with status "ready", throughout. */
static bool phoneIsConfirmed(const PortInputs* in) {
  const char* live   = orEmpty(in->liveIccid);
  const char* cached = orEmpty(in->cachedIccid);
  const char* phone  = orEmpty(in->cachedPhone);

  if (!phone[0]) return false;
  if (!live[0])  return false;
  return strcmp(live, cached) == 0;
}

const char* portStatusWord(const PortInputs* in) {
  if (!orEmpty(in->imei)[0]) return "invalid";
  if (!in->simPresent)       return "no_sim";
  if (in->locked)            return "locked";
  if (!in->net)              return "no_network";
  return phoneIsConfirmed(in) ? "ready" : "no_phone";
}

int buildPortStatus(const PortInputs* in, char* out, size_t outSize) {
  if (!in || !out || outSize == 0) return -1;
  out[0] = '\0';

  const char* phone = phoneIsConfirmed(in) ? orEmpty(in->cachedPhone) : "";

  int n = snprintf(out, outSize, "PORT,%u,%s,%d,%d,%d,%s,%s,%s,%s,%s",
                   (unsigned)in->addr,
                   portStatusWord(in),
                   in->signal,
                   in->simPresent ? 1 : 0,
                   in->locked ? 1 : 0,
                   orEmpty(in->imei),
                   orEmpty(in->liveIccid),
                   orEmpty(in->imsi),
                   phone,
                   orEmpty(in->op));

  if (n < 0 || (size_t)n >= outSize) { out[0] = '\0'; return -1; }
  return n;
}

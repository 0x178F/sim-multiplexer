#pragma once
/* Parsers for slave replies. Pure: no hardware, and lastUpdate is not stamped
 * here because millis() is the caller's business.
 */

#include "slave_state.h"
#include <stddef.h>

void parseField(const char* src, int fieldIdx, char* out, size_t outSize);

bool parsePingResponse(SlaveState* s, const char* data);

/* "PORT,port,st,sig,sim,lock,imei,iccid,imsi,phone,op" -> s. Eleven fields; a
   one-place shift puts the iccid in the imsi with nothing complaining. */
bool parsePortResponse(SlaveState* s, const char* data);

int parseSlotResponse(const char* data);

int parseCardMask(const char* raw, int* out, int maxOut, int maxSlot);

#include "sms_parse.h"
#include <string.h>
#include <stdlib.h>

int smsParseList(char* raw, SmsRecord* out, int maxOut, bool* truncated) {
  if (truncated) *truncated = false;
  if (!raw || !out || maxOut <= 0) return 0;
  if (strncmp(raw, SMS_PREFIX, SMS_PREFIX_LEN) != 0) return 0;

  /* The marker is only ever the tail of the whole list, never a substring:
     searching for it would let a message body carrying the literal text cut the
     list short and report a false truncation. Anyone who can send an sms to the
     sim could do that. Each body's extent comes from its length field, so the
     marker is only recognised where nothing follows it. */
  char* p = raw + SMS_HEADER_LEN;
  if (*p == '\0') return 0;
  if (strcmp(p, TRUNC_MARK) == 0) {
    if (truncated) *truncated = true;
    return 0;
  }
  if (*p != SMS_FIELD_SEP) return 0;
  p++;

  int n = 0;
  while (*p && n < maxOut) {
    char* d1 = strchr(p, SMS_FIELD_SEP);        if (!d1) break;  *d1 = '\0';
    char* d2 = strchr(d1 + 1, SMS_FIELD_SEP);   if (!d2) break;  *d2 = '\0';
    char* colon = strchr(d2 + 1, SMS_LEN_SEP);  if (!colon) break; *colon = '\0';

    int msgLen = atoi(d2 + 1);
    char* msgStart = colon + 1;
    size_t remaining = strlen(msgStart);
    /* Clamp from below as well as above. The length comes from the slave and
       fields are separated: a separator in the sender name shifted every field
       and put body text where the length belongs. A negative value passed the
       upper clamp and msgStart[msgLen] wrote before the buffer. The slave
       strips the separator now; this is the second line. */
    if (msgLen < 0 || msgLen > (int)remaining) msgLen = (int)remaining;

    char* after = msgStart + msgLen;
    char saved = *after;

    out[n].from = p;
    out[n].timestamp = d1 + 1;
    out[n].text = msgStart;
    n++;

    /* Look at what follows the body, then terminate it again. The marker opens
       with the field separator, so only "is the rest exactly the marker" tells
       the two apart. */
    int isMark = (strcmp(after, TRUNC_MARK) == 0);
    *after = '\0';
    if (isMark) {
      if (truncated) *truncated = true;
      break;
    }
    if (saved != SMS_FIELD_SEP) break;
    p = after + 1;
  }
  return n;
}

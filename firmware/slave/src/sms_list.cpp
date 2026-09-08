#include "sms_list.h"
#include "at_parse.h"
#include <stdio.h>
#include <string.h>

/* "+CMGL:" is a header only where a line begins. The modem never emits one
   anywhere else, but an SMS body is text an outsider wrote: searched
   unanchored, a message containing "+CMGL:" forges a record whose sender and
   timestamp the sender chooses. */
static const char* nextHeader(const char* from, const char* base) {
  for (const char* p = strstr(from, "+CMGL:"); p; p = strstr(p + 1, "+CMGL:"))
    if (p == base || p[-1] == '\n') return p;
  return NULL;
}

int buildSmsList(const char* r, bool inputTruncated, char* responseBuf, int outSize,
                 bool* outTruncated) {
  bool listTruncated = inputTruncated;

  int bufPos = SMS_HEADER_LEN;   /* the header is written last, over these bytes */
  int count = 0;
  const char* pos = r;

  while ((pos = nextHeader(pos, r)) != NULL) {
    const char* lineEnd = strchr(pos, '\n');
    if (!lineEnd) break;

    char header[SMS_MAX_HEADER_LEN];
    int hdrLen = lineEnd - pos;
    const bool headerFits = hdrLen <= (int)sizeof(header) - 1;
    if (!headerFits) hdrLen = sizeof(header) - 1;
    memcpy(header, pos, hdrLen);
    header[hdrLen] = '\0';

    const char* msgStart = lineEnd + 1;
    const char* msgEnd = nextHeader(msgStart, r);
    if (!msgEnd) msgEnd = strstr(msgStart, "\r\nOK");
    if (!msgEnd) {
      const char* p = msgStart;
      while (*p) p++;
      msgEnd = p;
    }

    /* Trim the trailing CR/LF off the source span before measuring, or the two
       bytes before the next "+CMGL:" would count against the body's length and
       flag a 158-character message as cut. */
    char msg[SMS_MAX_BODY_LEN + 1];
    int msgLen = msgEnd - msgStart;
    while (msgLen > 0 && (msgStart[msgLen - 1] == '\r' ||
                          msgStart[msgLen - 1] == '\n' ||
                          msgStart[msgLen - 1] == ' ')) msgLen--;
    if (msgLen > SMS_MAX_BODY_LEN) {
      msgLen = SMS_MAX_BODY_LEN;
      listTruncated = true;
    }
    memcpy(msg, msgStart, msgLen);
    msg[msgLen] = '\0';

    char sender[20], date[24], status[16];
    if (headerFits) {
      parseSmsHeader(header, sender, date, status);
    } else {
      /* strrchr would land on a quote belonging to a different field and hand
         back a timestamp assembled from two of them. Empty beats wrong. */
      /* status is written by parseSmsHeader and never read here; only the
         two fields that reach the wire need clearing. */
      sender[0] = date[0] = '\0';
      listTruncated = true;
    }

    /* Strip '|' from the header fields. An alphanumeric sender name may
       legitimately contain one (it is in the gsm 7-bit extension table), and
       that single character shifts every field in the master's record walker,
       dropping body text into the length field.

       ':' is deliberately NOT stripped. Both fields are bounded by '|' on the
       master side and its search for the length separator starts after the
       date's closing '|', so a colon here is never mistaken for one. Stripping
       it cost every timestamp its shape: "10:30:00" arrived as "10_30_00".

       The BODY is not scanned at all: its length is given in the len field,
       so the master slices it rather than searching for a separator. */
    for (char* s = sender; *s; s++) if (*s == '|') *s = '_';
    for (char* s = date;   *s; s++) if (*s == '|') *s = '_';

    const int finalMsgLen = strlen(msg);

    /* Of the three bounds reserving room for the marker, only the inner
       "bufPos + written < ... - TRUNC_MARK_LEN" is load-bearing. */
    if (bufPos < outSize - 1 - TRUNC_MARK_LEN) {
       int written = snprintf(responseBuf + bufPos, outSize - bufPos - TRUNC_MARK_LEN, "|%s|%s|%d:%s", sender, date, finalMsgLen, msg);
       if (written > 0 && bufPos + written < outSize - TRUNC_MARK_LEN) {
           bufPos += written;
       } else {
           listTruncated = true;
           break;
       }
    } else {
      listTruncated = true;
      break;
    }

    count++;
    pos = msgEnd;
  }

  responseBuf[bufPos] = '\0';

  char headerBuf[7];
  snprintf(headerBuf, sizeof(headerBuf), "SMS,%02d", count > 99 ? 99 : count);
  for (int i = 0; i < 6; i++) {
    responseBuf[i] = headerBuf[i];
  }

  if (listTruncated && bufPos + TRUNC_MARK_LEN < outSize) {
    memcpy(responseBuf + bufPos, TRUNC_MARK, TRUNC_MARK_LEN);
    responseBuf[bufPos + TRUNC_MARK_LEN] = '\0';
  }

  if (outTruncated) *outTruncated = listTruncated;

  return count;
}

#include "card_mask.h"
#include <stdio.h>
#include <string.h>

int formatCardMask(uint32_t mask, int maxSlot, char* out, size_t outSize) {
  const char* prefix = "CARDS,";
  const size_t prefixLen = 6;

  if (!out || outSize <= prefixLen) {
    if (out && outSize) out[0] = '\0';
    return 0;
  }

  memcpy(out, prefix, prefixLen);
  int pos = (int)prefixLen;
  int count = 0;

  for (int s = 1; s <= maxSlot && s <= 32; s++) {
    if (!(mask & (1UL << (s - 1)))) continue;

    char num[8];
    int n = snprintf(num, sizeof(num), "%d,", s);
    if (n < 0) break;

    /* Stop at a slot boundary. Cutting inside a number would leave "1" where
       "12" belonged, and the master cannot tell the difference. */
    if (pos + n >= (int)outSize) break;

    memcpy(out + pos, num, (size_t)n);
    pos += n;
    count++;
  }

  if (count > 0) {
    out[pos - 1] = '\0';      /* drop the trailing comma */
    return pos - 1;
  }

  /* No card anywhere. snprintf here would have cut "CARDS,NONE" down to
     "CARDS," in a buffer of 7 to 10 bytes and still reported 10, leaving a
     trailing comma and a length that was never written. An empty string is the
     only honest answer when the marker does not fit. */
  const size_t noneLen = 10;   /* strlen("CARDS,NONE") */
  if (noneLen >= outSize) { out[0] = '\0'; return 0; }
  memcpy(out, "CARDS,NONE", noneLen + 1);
  return (int)noneLen;
}

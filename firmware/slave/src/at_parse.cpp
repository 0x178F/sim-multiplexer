#include "at_parse.h"
#include <string.h>
#include <ctype.h>

void trimRight(char* str, int& len) {
  while (len > 0 && (str[len-1] == ' ' || str[len-1] == '\r' || str[len-1] == '\n')) {
    str[--len] = '\0';
  }
}

bool extractQuotedString(const char* src, int startQuote, char* out, int maxLen) {
  out[0] = '\0';
  const char* q1 = src;

  for (int i = 0; i <= startQuote * 2; i++) {
    q1 = strchr(q1, '"');
    if (!q1) return false;
    if (i < startQuote * 2) q1++;
  }

  const char* q2 = strchr(q1 + 1, '"');
  if (!q2) return false;

  int len = q2 - q1 - 1;
  if (len <= 0 || len >= maxLen) return false;

  strncpy(out, q1 + 1, len);
  out[len] = '\0';
  return true;
}

bool extractDigits(const char* raw, char* out, int maxLen, int minLen) {
  out[0] = '\0';
  const char* p = raw;
  while (*p) {
    while (*p == '\r' || *p == '\n') p++;
    if (*p == '\0') break;

    const char* lineEnd = p;
    while (*lineEnd && *lineEnd != '\r' && *lineEnd != '\n') lineEnd++;

    if (*p != '+' && isdigit((unsigned char)*p)) {
      int j = 0;
      for (const char* c = p; c < lineEnd && j < maxLen; c++) {
        if (isdigit((unsigned char)*c)) out[j++] = *c;
      }
      out[j] = '\0';
      if (j >= minLen) return true;
    }
    p = lineEnd;
  }
  /* Empty on failure, not a short read. All three callers -- readIccid,
     readImsi, readImei -- drop the return value and treat a non-empty buffer as
     a good read, so a clipped "8990" would become the slot's cached iccid. */
  out[0] = '\0';
  return false;
}

void parseSmsHeader(const char* header, char* sender, char* date, char* status) {
  sender[0] = '\0';
  date[0] = '\0';
  status[0] = '\0';

  const char* q1 = strchr(header, '"');
  if (!q1) return;
  const char* q2 = strchr(q1 + 1, '"');
  if (!q2) return;

  int len = q2 - q1 - 1;
  if (len > 0 && len < 16) {
    strncpy(status, q1 + 1, len);
    status[len] = '\0';
  }

  const char* q3 = strchr(q2 + 1, '"');
  if (!q3) return;
  const char* q4 = strchr(q3 + 1, '"');
  if (!q4) return;
  len = q4 - q3 - 1;
  if (len > 0 && len < 20) {
    strncpy(sender, q3 + 1, len);
    sender[len] = '\0';
  }

  const char* lastQ = strrchr(header, '"');
  if (!lastQ || lastQ == q4) return;
  const char* prevQ = lastQ - 1;
  while (prevQ > q4 && *prevQ != '"') prevQ--;
  if (prevQ > q4) {
    len = lastQ - prevQ - 1;
    if (len > 0 && len < 24) {
      strncpy(date, prevQ + 1, len);
      date[len] = '\0';
    }
  }
}

bool extractUssdPhone(const char* raw, char* out, int maxLen) {
  out[0] = '\0';
  if (!raw || maxLen <= 0) return false;

  for (const char* p = raw; *p; p++) {
    if (*p != '5') continue;

    /* The whole run, not just the first maxLen of it: a longer run is some
       other number that happens to contain a 5, not a subscriber number with
       extra digits on the end. */
    int n = 0;
    while (isdigit((unsigned char)p[n])) n++;
    if (n != maxLen) continue;

    memcpy(out, p, (size_t)maxLen);
    out[maxLen] = '\0';
    return true;
  }
  return false;
}

#include "wire_parse.h"
#include <string.h>
#include <stdlib.h>

void parseField(const char* src, int fieldIdx, char* out, size_t outSize) {
  out[0] = '\0';
  const char* p = src;
  for (int i = 0; i < fieldIdx; i++) {
    p = strchr(p, ',');
    if (!p) return;
    p++;
  }
  const char* end = strchr(p, ',');
  size_t len = end ? (size_t)(end - p) : strlen(p);
  if (len >= outSize) len = outSize - 1;
  strncpy(out, p, len);
  out[len] = '\0';
}

bool parsePingResponse(SlaveState* s, const char* data) {
  if (strncmp(data, "PING,", 5) != 0) return false;

  char field[16];
  parseField(data + 5, 0, field, sizeof(field));
  s->modemOk = (strcmp(field, "1") == 0);

  parseField(data + 5, 1, field, sizeof(field));
  s->simOk = (atoi(field) > 0);

  parseField(data + 5, 2, field, sizeof(field));
  s->netOk = (atoi(field) > 0);

  parseField(data + 5, 3, field, sizeof(field));
  s->signal = atoi(field);

  s->mcuOk = true;
  return true;
}

bool parsePortResponse(SlaveState* s, const char* data) {
  if (strncmp(data, "PORT,", 5) != 0) return false;

  const char* rest = data + 5;
  char field[32];

  parseField(rest, 0, field, sizeof(field));

  parseField(rest, 1, s->status, sizeof(s->status));

  parseField(rest, 2, field, sizeof(field));
  s->signal = atoi(field);

  parseField(rest, 3, field, sizeof(field));
  s->simOk = (atoi(field) > 0);

  parseField(rest, 4, field, sizeof(field));
  s->locked = (atoi(field) > 0);

  parseField(rest, 5, s->imei, sizeof(s->imei));

  parseField(rest, 6, s->iccid, sizeof(s->iccid));

  parseField(rest, 7, s->imsi, sizeof(s->imsi));

  parseField(rest, 8, s->phone, sizeof(s->phone));

  parseField(rest, 9, s->op, sizeof(s->op));

  return true;
}

int parseSlotResponse(const char* data) {
  if (strncmp(data, "SLOT,", 5) != 0) return -1;
  return atoi(data + 5);
}

int parseCardMask(const char* raw, int* out, int maxOut, int maxSlot) {
  int n = 0;
  if (strncmp(raw, "CARDS,", 6) != 0) return 0;
  if (strncmp(raw + 6, "NONE", 4) == 0) return 0;
  const char* p = raw + 6;
  while (*p && n < maxOut) {
    int slot = atoi(p);
    if (slot >= 1 && slot <= maxSlot) out[n++] = slot;
    const char* comma = strchr(p, ',');
    if (!comma) break;
    p = comma + 1;
  }
  return n;
}

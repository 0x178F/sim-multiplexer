#include "urc_parse.h"
#include <stdlib.h>
#include <string.h>

UrcKind urcClassify(const char* line) {
  if (!line || !line[0]) return URC_NONE;

  if (strcmp(line, "RDY") == 0) return URC_RDY;

  /* The modem prefixes this with its own text, so the match is on the tail. */
  size_t n = strlen(line);
  if (n >= 10 && strcmp(line + n - 10, "POWER DOWN") == 0) return URC_POWER_DOWN;

  if (strncmp(line, "+CPIN:", 6) == 0) {
    const char* rest = line + 6;
    if (strstr(rest, "NOT")) return URC_CPIN_NOT_READY;
    if (strstr(rest, "READY")) return URC_CPIN_READY;
    if (strstr(rest, "SIM PIN") || strstr(rest, "SIM PUK")) return URC_CPIN_LOCKED;
    return URC_NONE;
  }

  if (strncmp(line, "+CREG:", 6) == 0) return URC_CREG;
  if (strncmp(line, "+CSQ:", 5) == 0) return URC_CSQ;
  if (strncmp(line, "+COPS:", 6) == 0) return URC_COPS;
  if (strncmp(line, "+CIEV: 10,", 10) == 0) return URC_CIEV_OPERATOR;

  return URC_NONE;
}

int urcCregStat(const char* line) {
  if (!line || strncmp(line, "+CREG:", 6) != 0) return -1;

  /* "+CREG: <n>,<stat>" when solicited, "+CREG: <stat>" as a URC. */
  const char* comma = strchr(line, ',');
  const char* p = comma ? comma + 1 : line + 6;
  while (*p == ' ') p++;
  if (*p < '0' || *p > '9') return -1;
  return *p - '0';
}

int urcCregMode(const char* line) {
  if (!line || strncmp(line, "+CREG:", 6) != 0) return -1;

  const char* p = line + 6;
  while (*p == ' ') p++;
  if (*p < '0' || *p > '9') return -1;

  /* Only meaningful when a stat follows: an unsolicited "+CREG: 1" carries the
     stat alone, and reading that as the mode would call a registered modem
     freshly reset. */
  int v = 0;
  while (*p >= '0' && *p <= '9') { v = v * 10 + (*p - '0'); p++; }
  if (*p != ',') return -1;
  return v;
}

int urcCsqRssi(const char* line) {
  if (!line || strncmp(line, "+CSQ:", 5) != 0) return -1;

  const char* p = line + 5;
  while (*p == ' ') p++;
  if (*p < '0' || *p > '9') return -1;

  int v = 0, digits = 0;
  while (*p >= '0' && *p <= '9') {
    v = v * 10 + (*p - '0');
    if (++digits > 3) return -1;
    p++;
  }

  if (v <= 31 || v == 99) return v;
  return -1;
}

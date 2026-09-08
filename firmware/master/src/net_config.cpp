#include "net_config.h"

bool parseIpv4(const char* s, uint8_t out[4]) {
  if (!s || !out) return false;

  uint8_t octets[4];
  const char* p = s;

  for (int i = 0; i < 4; i++) {
    if (*p < '0' || *p > '9') return false;

    /* Leading zeros are read as decimal, the same as IPAddress::fromString
       does, so a config file that already works keeps working. The change here
       is only that a field is taken whole or not at all. */
    int v = 0, digits = 0;
    while (*p >= '0' && *p <= '9') {
      v = v * 10 + (*p - '0');
      if (++digits > 3 || v > 255) return false;
      p++;
    }

    octets[i] = (uint8_t)v;

    if (i < 3) {
      if (*p != '.') return false;
      p++;
    }
  }

  if (*p != '\0') return false;

  for (int i = 0; i < 4; i++) out[i] = octets[i];
  return true;
}

static uint32_t pack(const uint8_t a[4]) {
  return ((uint32_t)a[0] << 24) | ((uint32_t)a[1] << 16) |
         ((uint32_t)a[2] << 8)  |  (uint32_t)a[3];
}

bool netConfigUsable(const uint8_t ip[4], const uint8_t mask[4], const uint8_t gw[4]) {
  if (!ip || !mask || !gw) return false;

  uint32_t a = pack(ip), m = pack(mask), g = pack(gw);

  /* A contiguous mask: ~m + 1 is a power of two. Rules out 255.0.255.0 and the
     all-ones mask, which leaves no host bits at all. */
  if (m == 0 || m == 0xFFFFFFFFu) return false;
  uint32_t hosts = ~m;
  if (hosts & (hosts + 1)) return false;

  if (a == 0 || a == 0xFFFFFFFFu) return false;
  if (g == 0 || g == 0xFFFFFFFFu) return false;

  /* The network and broadcast addresses of the chosen subnet are not host
     addresses. */
  if ((a & hosts) == 0 || (a & hosts) == hosts) return false;
  if ((g & hosts) == 0 || (g & hosts) == hosts) return false;

  /* A gateway off the subnet cannot be reached to route through. */
  if ((a & m) != (g & m)) return false;

  return true;
}

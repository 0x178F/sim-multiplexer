/* firmware/master/src/net_config.cpp
 *
 * IPAddress::fromString writes octets as it goes and reports failure through a
 * return value the loader dropped, so one bad octet left the address half from
 * the config file and half from whatever it held before. On a static-IP board
 * that means it comes up somewhere nobody chose. */
#include "../../firmware/master/src/net_config.h"
#include <stdio.h>
#include <string.h>
#include "../harness.h"

static int is(const uint8_t o[4], int a, int b, int c, int d) {
  return o[0] == a && o[1] == b && o[2] == c && o[3] == d;
}

static void test_accepts(void) {
  printf("--- addresses that parse ---\n");
  uint8_t o[4];

  ok("a plain address", parseIpv4("192.168.0.20", o));
  ok("  octets correct", is(o, 192, 168, 0, 20));

  ok("a subnet mask", parseIpv4("255.255.255.0", o));
  ok("  octets correct", is(o, 255, 255, 255, 0));

  ok("all zeroes", parseIpv4("0.0.0.0", o));
  ok("  octets correct", is(o, 0, 0, 0, 0));

  ok("all 255", parseIpv4("255.255.255.255", o));
  ok("  octets correct", is(o, 255, 255, 255, 255));

  ok("a resolver address", parseIpv4("1.1.1.1", o));
  ok("  octets correct", is(o, 1, 1, 1, 1));

  /* fromString reads these as decimal and existing config files may hold
     them, so refusing would break a board that works today. */
  ok("leading zeros are read as decimal", parseIpv4("192.168.001.020", o));
  ok("  octets correct", is(o, 192, 168, 1, 20));
}

static void test_refuses(void) {
  printf("--- what must be refused ---\n");
  uint8_t o[4];

  const char* bad[] = {
    "192.168.0.256",     /* octet over 255 */
    "192.168.0.999",
    "192.168.0",         /* too few octets */
    "192.168.0.20.5",    /* too many */
    "192.168..20",       /* empty octet */
    ".168.0.20",
    "192.168.0.",
    "192.168.0.2a",      /* trailing rubbish */
    "192.168.0.20 ",     /* trailing space */
    " 192.168.0.20",     /* leading space */
    "192.168.0.-2",
    "192,168,0,20",      /* commas */
    "1921.68.0.20",      /* four digits */
    "not an address",
    "",
    "...",
  };
  int accepted = 0;
  for (unsigned i = 0; i < sizeof(bad)/sizeof(bad[0]); i++) {
    if (parseIpv4(bad[i], o)) { printf("      accepted \"%s\"\n", bad[i]); accepted++; }
  }
  ok("every malformed address is refused", accepted == 0);

  ok("a null string is refused, not dereferenced", !parseIpv4(NULL, o));
  ok("a null output is refused", !parseIpv4("1.2.3.4", NULL));
}

/* The actual defect: a refused address must leave the caller's octets exactly
   as they were, so the compiled-in default survives instead of being blended
   with the good prefix of a broken config value. */
static void test_all_or_nothing(void) {
  printf("--- a refused address changes nothing ---\n");
  uint8_t o[4] = { 10, 0, 0, 5 };

  ok("\"192.168.0.256\" is refused", !parseIpv4("192.168.0.256", o));
  ok("  and the previous address is untouched", is(o, 10, 0, 0, 5));

  ok("\"192.168.0\" is refused", !parseIpv4("192.168.0", o));
  ok("  still untouched", is(o, 10, 0, 0, 5));

  ok("\"192.168.0.2a\" is refused", !parseIpv4("192.168.0.2a", o));
  ok("  still untouched -- no 192.168 prefix leaked in", is(o, 10, 0, 0, 5));

  /* Every truncation of a good address: each one is refused, and none of them
     writes the part it did manage to read. */
  const char* full = "192.168.0.20";
  int leaked = 0;
  char probe[32];
  for (int cut = 1; cut < (int)strlen(full); cut++) {
    memcpy(probe, full, cut); probe[cut] = '\0';
    uint8_t keep[4] = { 10, 0, 0, 5 };
    if (parseIpv4(probe, keep)) continue;             /* a valid prefix may exist */
    if (!is(keep, 10, 0, 0, 5)) {
      printf("      \"%s\" was refused but wrote %d.%d.%d.%d\n",
             probe, keep[0], keep[1], keep[2], keep[3]);
      leaked++;
    }
  }
  ok("no refused prefix writes a partial address", leaked == 0);

  uint8_t good[4] = { 10, 0, 0, 5 };
  ok("an accepted address does replace it", parseIpv4("172.16.31.9", good));
  ok("  fully", is(good, 172, 16, 31, 9));
}

int main(void) {
  RUN(test_accepts);
  RUN(test_refuses);
  RUN(test_all_or_nothing);
  return H_REPORT();
}

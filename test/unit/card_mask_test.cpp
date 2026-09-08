/* Slave's formatCardMask against the master's parseCardMask, on the host.
 *
 * firmware/slave/src/card_mask.cpp writes the CARDS string and
 * firmware/master/src/wire_parse.cpp reads it back. Only the reader was tested,
 * so nothing checked that the two agree -- the same gap sms_wire_test closed
 * for the sms record list. A producer that emitted a trailing comma, or 0-based
 * slots, would have passed every test in the tree. */
#include "../../firmware/slave/src/card_mask.h"
#include "../../firmware/master/src/wire_parse.h"
#include <stdio.h>
#include <string.h>
#include "../harness.h"

#define MAXSLOT 32

static uint32_t maskOf(const int* slots, int n) {
  uint32_t m = 0;
  for (int i = 0; i < n; i++) m |= (1UL << (slots[i] - 1));
  return m;
}

static void test_shape(void) {
  printf("--- wire shape ---\n");
  char out[256];

  int a[] = {1, 2, 5};
  formatCardMask(maskOf(a, 3), MAXSLOT, out, sizeof(out));
  eq("three slots", out, "CARDS,1,2,5");
  ok("  no trailing comma", out[strlen(out) - 1] != ',');

  formatCardMask(0, MAXSLOT, out, sizeof(out));
  eq("an empty mask", out, "CARDS,NONE");

  int one[] = {7};
  formatCardMask(maskOf(one, 1), MAXSLOT, out, sizeof(out));
  eq("a single slot", out, "CARDS,7");

  int edge[] = {1, 32};
  formatCardMask(maskOf(edge, 2), MAXSLOT, out, sizeof(out));
  eq("the first and last slots", out, "CARDS,1,32");

  formatCardMask(0xFFFFFFFFUL, MAXSLOT, out, sizeof(out));
  ok("a full mask starts at slot 1, not 0", strncmp(out, "CARDS,1,2,3", 11) == 0);
  ok("  and ends at slot 32", strcmp(out + strlen(out) - 3, ",32") == 0);

  formatCardMask(0xFFFFFFFFUL, 8, out, sizeof(out));
  eq("maxSlot bounds the output", out, "CARDS,1,2,3,4,5,6,7,8");
}

/* The property that matters: whatever the slave writes, the master reads back
   the same set of slots. */
static void test_roundtrip(void) {
  printf("--- producer against consumer ---\n");
  char wire[256];
  int got[MAXSLOT];

  unsigned rs = 20260907;
  int mismatches = 0;
  for (int it = 0; it < 20000; it++) {
    rs = rs * 1103515245u + 12345u;
    uint32_t mask = ((uint32_t)(rs >> 8) ^ (uint32_t)(rs << 13));
    if (it < 33) mask = (it == 0) ? 0 : (1UL << (it - 1));   /* every single slot */

    formatCardMask(mask, MAXSLOT, wire, sizeof(wire));
    int n = parseCardMask(wire, got, MAXSLOT, MAXSLOT);

    int expected = 0;
    for (int s = 1; s <= MAXSLOT; s++) if (mask & (1UL << (s - 1))) expected++;
    if (n != expected) { mismatches++; continue; }

    int k = 0, wrong = 0;
    for (int s = 1; s <= MAXSLOT; s++)
      if (mask & (1UL << (s - 1))) { if (got[k++] != s) wrong++; }
    if (wrong) mismatches++;
  }
  ok("20000 masks survive the round trip, ascending and complete", mismatches == 0);

  /* Every slot on its own, so an off-by-one in either half shows up. */
  int off = 0;
  for (int s = 1; s <= MAXSLOT; s++) {
    formatCardMask(1UL << (s - 1), MAXSLOT, wire, sizeof(wire));
    if (parseCardMask(wire, got, MAXSLOT, MAXSLOT) != 1 || got[0] != s) {
      printf("      slot %d came back as %d\n", s, got[0]);
      off++;
    }
  }
  ok("every slot from 1 to 32 round-trips to itself", off == 0);

  formatCardMask(0, MAXSLOT, wire, sizeof(wire));
  eqi("\"CARDS,NONE\" reads back as zero slots",
      parseCardMask(wire, got, MAXSLOT, MAXSLOT), 0);
}

static void test_bounds(void) {
  printf("--- output bounds ---\n");
  struct { char buf[32]; unsigned char canary[16]; } g;
  int got[MAXSLOT];

  /* A sparse mask, not 0xFFFFFFFF. With every bit set the read-back check
     below passes for any slot number at all, which is exactly the failure it
     is supposed to catch: a number cut in half parses as a different slot. */
  const unsigned long MASK = 0x81422211UL;   /* 1,5,10,14,18,22,25,27,29,32 */
  memset(&g, 0x7E, sizeof(g));
  int n = formatCardMask(MASK, MAXSLOT, g.buf, sizeof(g.buf));
  int intact = 1;
  for (int i = 0; i < 16; i++) if (g.canary[i] != 0x7E) intact = 0;
  ok("a mask too wide for the buffer writes nothing past it", intact);
  ok("  the result is terminated and fits", n >= 0 && strlen(g.buf) < sizeof(g.buf));
  ok("  and it is cut at a slot boundary, not mid-number",
     g.buf[strlen(g.buf) - 1] != ',');

  /* A number cut in half would parse as a different slot -- that is the whole
     reason the cut has to land on a boundary. */
  int cnt = parseCardMask(g.buf, got, MAXSLOT, MAXSLOT);
  int bad = 0;
  for (int i = 0; i < cnt; i++)
    if (!(MASK & (1UL << (got[i] - 1)))) bad++;
  ok("  every slot the master reads back was really in the mask", bad == 0);

  int asc = 1;
  for (int i = 1; i < cnt; i++) if (got[i] <= got[i-1]) asc = 0;
  ok("  and they are still ascending", asc);

  memset(&g, 0x7E, sizeof(g));
  formatCardMask(0xFFUL, MAXSLOT, g.buf, 6);
  ok("a buffer too small even for the prefix yields an empty string",
     g.buf[0] == '\0');
  intact = 1;
  for (int i = 0; i < 16; i++) if (g.canary[i] != 0x7E) intact = 0;
  ok("  and writes nothing past it", intact);

  ok("a null buffer is refused, not dereferenced",
     formatCardMask(0xFFUL, MAXSLOT, NULL, 32) == 0);

  /* Every buffer size from too-small upward must stay well formed. */
  int broken = 0;
  for (size_t cap = 1; cap <= 200; cap++) {
    char probe[220];
    memset(probe, 0x7E, sizeof(probe));
    formatCardMask(0xFFFFFFFFUL, MAXSLOT, probe, cap);
    if (strlen(probe) >= cap) broken++;
    if (probe[0] != '\0' && probe[strlen(probe) - 1] == ',') broken++;
    for (size_t k = cap; k < sizeof(probe); k++)
      if ((unsigned char)probe[k] != 0x7E) { broken++; break; }
  }
  ok("no buffer size produces an overrun or a trailing comma", broken == 0);
}

int main(void) {
  RUN(test_shape);
  RUN(test_roundtrip);
  RUN(test_bounds);
  return H_REPORT();
}

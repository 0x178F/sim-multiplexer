/* firmware/slave/src/slot_map.c
 *
 * PROVES: the table is internally consistent -- 32 entries, every (group,
 * channel) pair used exactly once, groups in order.
 * DOES NOT PROVE: that it agrees with the schematic. Only a netlist reader
 * could, and there is none. The table is derived by hand. */
#include "../../firmware/slave/src/slot_map.h"
#include <stdio.h>
#include <string.h>
#include "../harness.h"

static void test_slot_map(void) {
  printf("--- slot map internal consistency ---\n");

  ok("table has 32 entries (EN_PIN_COUNT * MUX_CHANNELS)", MAX_SIM_SLOT == 32);
  ok("card-detect enable count matches the signal groups",
     CD_EN_COUNT == EN_PIN_COUNT);

  int seen[EN_PIN_COUNT][MUX_CHANNELS];
  memset(seen, 0, sizeof(seen));
  int dup = 0, badGroup = 0, badChan = 0, groupOrder = 0;

  for (int i = 0; i < MAX_SIM_SLOT; i++) {
    int g = SLOT_GROUP(i), c = SLOT_CHANNEL(i);
    if (g < 0 || g >= EN_PIN_COUNT) { badGroup++; continue; }
    if (c < 0 || c >= MUX_CHANNELS) { badChan++; continue; }
    if (seen[g][c]++) { printf("      slot %d: (group %d, channel %d) used twice\n", i + 1, g, c); dup++; }
    if (g != i / MUX_CHANNELS) {
      printf("      slot %d is in group %d, expected %d\n", i + 1, g, i / MUX_CHANNELS);
      groupOrder++;
    }
  }
  ok("every group is within 0..EN_PIN_COUNT-1", badGroup == 0);
  ok("every channel is within 0..MUX_CHANNELS-1", badChan == 0);
  ok("no (group, channel) pair is used twice", dup == 0);
  ok("slot i is in group i/8 (the enable line picks the range)", groupOrder == 0);

  int missing = 0;
  for (int g = 0; g < EN_PIN_COUNT; g++)
    for (int c = 0; c < MUX_CHANNELS; c++)
      if (!seen[g][c]) { printf("      (group %d, channel %d) feeds no slot\n", g, c); missing++; }
  ok("every mux output feeds exactly one slot", missing == 0);

  ok("SLOT_GROUP reads the high nibble",   SLOT_GROUP(8)   == (SLOT_MAP[8] >> 4));
  ok("SLOT_CHANNEL reads the low nibble", SLOT_CHANNEL(8) == (SLOT_MAP[8] & 0x0F));

  int offNatural = 0;
  for (int i = 0; i < MAX_SIM_SLOT; i++)
    if (SLOT_CHANNEL(i) != i % MUX_CHANNELS) offNatural++;
  printf("      off natural order: %d / %d slots\n", offNatural, MAX_SIM_SLOT);
  ok("the table is NOT in natural order (it comes from the schematic)", offNatural > 0);
  ok("  the deviation count is the known value, 24", offNatural == 24);
}

int main(void) {
  RUN(test_slot_map);
  return H_REPORT();
}

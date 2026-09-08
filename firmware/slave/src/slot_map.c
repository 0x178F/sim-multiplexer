#include "slot_map.h"

/* The 4051 Y outputs are NOT wired to the J connectors in order: channel
 * number does not equal slot number. Group 0 channel 0 goes to CLK_3, i.e.
 * slot 3. 24 of the 32 slots are off the natural order.
 *
 * Trap: the 4051's Y0..Y7 sit on pins 13,14,15,12,1,5,2,4 (datasheet table 2).
 * Pin order is not channel order -- reading the netlist as if Y0 were pin 12
 * produces 12 bogus mismatches.
 */
const uint8_t SLOT_MAP[MAX_SIM_SLOT] = {
  0x02, 0x01, 0x00, 0x03, 0x05, 0x07, 0x06, 0x04,
  0x12, 0x11, 0x10, 0x13, 0x15, 0x17, 0x16, 0x14,
  0x23, 0x20, 0x21, 0x22, 0x24, 0x26, 0x27, 0x25,
  0x33, 0x30, 0x31, 0x32, 0x34, 0x36, 0x37, 0x35
};

#pragma once
/* slot -> (mux group, channel) map.
 *
 * Derived from the schematic netlist by hand and NOT checked against it
 * automatically. Re-derive it whenever the SIM routing changes.
 *
 * Kept free of hardware dependencies on purpose so it compiles on the host;
 * selectSimSlot()/readCardSlot() live in main.cpp and consume this table.
 */

#include <stdint.h>

#define MUX_CHANNELS   8
#define EN_PIN_COUNT   4
#define CD_EN_COUNT    4
#define MAX_SIM_SLOT   (EN_PIN_COUNT * MUX_CHANNELS)

#ifdef __cplusplus
extern "C" {
#endif

extern const uint8_t SLOT_MAP[MAX_SIM_SLOT];

#ifdef __cplusplus
}
#endif

#define SLOT_GROUP(idx)   (SLOT_MAP[idx] >> 4)
#define SLOT_CHANNEL(idx) (SLOT_MAP[idx] & 0x0F)

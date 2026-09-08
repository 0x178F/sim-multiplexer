#pragma once
/* The board, as a model: multiplexer fabric, card slots, emulated eeprom and a
 * clock the harness advances.
 *
 * It also watches for the two wiring mistakes that damage things rather than
 * merely misbehave, and counts them instead of trusting the firmware:
 *
 *   enViolations   two CD4051 enables LOW at once -- two SIM cards on the same
 *                  modem bus, contending
 *   liveSwitches   the shared address lines moved while a SIM multiplexer was
 *                  still enabled -- the live card is swapped for another one
 *                  under power, which is the hot-swap case the design avoids
 *                  by disabling the SIM side before every scan
 *
 * Either count above zero fails the test. Nothing else in this tree can check
 * that, because it only happens in the order GPIO writes are issued.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SIM_SLOTS 32

typedef struct {
  bool card[SIM_SLOTS];      /* which slots hold a card */

  int  simSlotConnected;     /* 1..32 live on the modem bus, 0 when none */
  int  enViolations;
  int  cdViolations;
  int  liveSwitches;

  int  modemStatusLevel;     /* what SIM800_STATUS reads back */
} SimBoard;

extern SimBoard simBoard;

void simBoardInit(void);

/* The hook the clock calls; the full simulation points it at both boards. */
typedef void (*SimAdvanceFn)(unsigned long ms);
void simSetAdvance(SimAdvanceFn a);

/* Advances the virtual clock and lets everything attached to it run. */
void simTick(unsigned long ms);

/* The slave's RS-485 port, reachable from the master's translation units. The
   two boards are compiled against different Arduino shims, so neither can name
   the other's serial object -- these two calls are the wire between them. */
extern "C" size_t simSlaveBusTake(char* out, size_t max);
extern "C" void   simSlaveBusFeed(const char* p, size_t n);

/* One step of the slave firmware, plus its modem. Re-entrant safe: called from
   whichever board happens to be waiting. */
void simPumpSlave(void);

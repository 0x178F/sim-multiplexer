#pragma once
/* Which address a frame may arrive on.
 *
 * "setaddr:N" changes the address while the master is still talking to the old
 * one. The reply already goes out from the address the request arrived on, but
 * a LOST ack could not be recovered: the master's retry still carried the old
 * address and the slave, now answering to the new one, dropped it before the
 * replay cache could be reached. The change had happened, the master was told
 * it had failed, and the board was only reachable on an address the operator
 * did not know it had.
 *
 * So the old address stays acceptable for a short window after the change, and
 * is given up as soon as a frame arrives on the new one -- proof the master
 * found it.
 */

#include <stdbool.h>
#include <stdint.h>

/* Long enough for the master's retries (three, a few seconds apart) and short
   enough that two boards cannot share an address for any meaningful time. */
#define ADDR_GRACE_MS  30000UL

typedef struct {
  uint8_t       addr;
  uint8_t       prevAddr;    /* 0 when there is none */
  unsigned long prevUntil;
} AddrFilter;

void addrFilterInit(AddrFilter* f, uint8_t addr);

/* Records an address change made at `now`. */
void addrFilterChanged(AddrFilter* f, uint8_t newAddr, unsigned long now);

/* True when a frame addressed to rxAddr belongs to this slave. Accepting one on
   the new address ends the grace period. */
bool addrFilterAccepts(AddrFilter* f, uint8_t rxAddr, unsigned long now);

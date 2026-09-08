#pragma once
/* Which slave to poll next.
 *
 * Two cursors, not one. With a single cursor the scan stopped at the first
 * active slave and left the cursor pointing just past it, so the cursor was
 * pinned there: the only index an inactive-probe tick ever examined was the one
 * immediately after an active slave. With one slave online, fourteen of the
 * sixteen addresses were never probed and a slave that came up later could not
 * be discovered at all. A separate probe cursor walks the inactive addresses in
 * their own rotation, so every address is reached.
 *
 * Pure over the state and the active flags -- no clock, no bus -- so
 * poll_rotation_test can drive thousands of rounds and count what each address
 * actually received.
 */

#include <stdbool.h>

typedef struct {
  int           activeCursor;
  int           probeCursor;
  unsigned long tick;
} PollRotation;

void pollRotationReset(PollRotation* r);

/* Advances the tick and returns the index to poll, or -1 when nothing is due.
   Every probeEvery-th call goes to an inactive address; the rest rotate through
   the active ones. probeEvery <= 0 disables probing. */
int pollRotationNext(PollRotation* r, const bool* active, int count, int probeEvery);

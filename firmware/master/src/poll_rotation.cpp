#include "poll_rotation.h"

void pollRotationReset(PollRotation* r) {
  r->activeCursor = 0;
  r->probeCursor  = 0;
  r->tick         = 0;
}

static int nextMatching(int* cursor, const bool* active, int count, bool want) {
  for (int n = 0; n < count; n++) {
    int idx = *cursor;
    *cursor = (*cursor + 1) % count;
    if (active[idx] == want) return idx;
  }
  return -1;
}

int pollRotationNext(PollRotation* r, const bool* active, int count, int probeEvery) {
  if (count <= 0) return -1;
  r->tick++;

  if (probeEvery > 0 && (r->tick % (unsigned long)probeEvery) == 0) {
    int idx = nextMatching(&r->probeCursor, active, count, false);
    /* Every address is already active; spend the tick on the normal rotation
       rather than skipping a poll. */
    if (idx >= 0) return idx;
  }

  return nextMatching(&r->activeCursor, active, count, true);
}

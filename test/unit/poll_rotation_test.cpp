/* firmware/master/src/poll_rotation.cpp
 *
 * The property that matters is coverage, not the exact order: over enough
 * rounds every address must be polled, including the offline ones -- that is
 * the only way a slave that comes up later is ever discovered. The old
 * single-cursor rotation failed exactly that, and failed it silently. */
#include "../../firmware/master/src/poll_rotation.h"
#include <stdio.h>
#include <string.h>
#include "../harness.h"

#define N   16
#define EVERY 8

/* Polls each index over `rounds` calls. */
static void run(PollRotation* r, const bool* active, int rounds, int* counts) {
  memset(counts, 0, sizeof(int) * N);
  for (int i = 0; i < rounds; i++) {
    int idx = pollRotationNext(r, active, N, EVERY);
    if (idx >= 0) counts[idx]++;
  }
}

static void test_offline_slaves_are_reached(void) {
  printf("--- every offline address is probed ---\n");
  bool active[N] = { false };
  active[0] = true;                 /* one slave online, the usual state */

  PollRotation r; pollRotationReset(&r);
  int c[N];
  run(&r, active, 100000, c);

  int never = 0;
  for (int i = 0; i < N; i++) if (c[i] == 0) never++;
  printf("      100000 rounds, one slave online: %d address(es) never polled\n", never);
  ok("no address is left unpolled", never == 0);
  ok("  the online slave takes most of the traffic", c[0] > c[1] * 4);

  /* Whichever address is online, the rest must still be reachable -- the bug
     depended on where the active one sat. */
  int bad = 0;
  for (int on = 0; on < N; on++) {
    bool a[N] = { false };
    a[on] = true;
    PollRotation r2; pollRotationReset(&r2);
    int cc[N];
    run(&r2, a, 20000, cc);
    for (int i = 0; i < N; i++)
      if (cc[i] == 0) { printf("      online=%d: address %d never polled\n", on, i); bad++; }
  }
  ok("the same holds wherever the online slave sits", bad == 0);
}

static void test_probe_share(void) {
  printf("--- probes are spread evenly over the offline addresses ---\n");
  bool active[N] = { false };
  active[3] = true; active[9] = true;

  PollRotation r; pollRotationReset(&r);
  int c[N];
  run(&r, active, 140000, c);

  int lo = 1 << 30, hi = 0;
  for (int i = 0; i < N; i++) {
    if (active[i]) continue;
    if (c[i] < lo) lo = c[i];
    if (c[i] > hi) hi = c[i];
  }
  printf("      offline addresses polled between %d and %d times\n", lo, hi);
  ok("every offline address got probed", lo > 0);
  ok("  and no offline address is starved relative to another", hi - lo <= 1);
}

static void test_all_offline(void) {
  printf("--- cold start: nothing is online yet ---\n");
  bool active[N] = { false };
  PollRotation r; pollRotationReset(&r);
  int c[N];
  run(&r, active, 100000, c);

  int never = 0, total = 0;
  for (int i = 0; i < N; i++) { if (c[i] == 0) never++; total += c[i]; }
  ok("every address is still reached", never == 0);
  ok("  only probe ticks poll, so roughly one call in EVERY",
     total > 100000 / EVERY - 2 && total <= 100000 / EVERY + 1);
}

static void test_all_online(void) {
  printf("--- every address online ---\n");
  bool active[N];
  for (int i = 0; i < N; i++) active[i] = true;
  PollRotation r; pollRotationReset(&r);
  int c[N];
  run(&r, active, 160000, c);

  int lo = 1 << 30, hi = 0, total = 0;
  for (int i = 0; i < N; i++) {
    if (c[i] < lo) lo = c[i];
    if (c[i] > hi) hi = c[i];
    total += c[i];
  }
  ok("no probe tick is wasted when there is nothing to probe", total == 160000);
  ok("  and the rotation is even", hi - lo <= 1);
}

static void test_slave_comes_up(void) {
  printf("--- a slave that comes up later is discovered ---\n");
  bool active[N] = { false };
  active[0] = true;

  PollRotation r; pollRotationReset(&r);
  int c[N];

  /* Address 13 is offline and, under the old rotation, unreachable. It is the
     probe that has to find it. */
  run(&r, active, 5000, c);
  ok("address 13 was probed while offline", c[13] > 0);

  active[13] = true;
  run(&r, active, 5000, c);
  ok("  and is polled normally once it answers", c[13] > 100);
}

static void test_degenerate(void) {
  printf("--- degenerate inputs ---\n");
  bool active[N] = { false };
  PollRotation r; pollRotationReset(&r);

  eqi("a count of zero returns -1", pollRotationNext(&r, active, 0, EVERY), -1);
  eqi("a negative count returns -1", pollRotationNext(&r, active, -1, EVERY), -1);

  pollRotationReset(&r);
  int polled = 0;
  for (int i = 0; i < 100; i++) if (pollRotationNext(&r, active, N, 0) >= 0) polled++;
  eqi("probeEvery 0 disables probing, so nothing offline is polled", polled, 0);

  active[5] = true;
  pollRotationReset(&r);
  polled = 0;
  for (int i = 0; i < 100; i++) if (pollRotationNext(&r, active, N, 0) == 5) polled++;
  eqi("  the active one is still polled every round", polled, 100);

  pollRotationReset(&r);
  eqi("a single address works", pollRotationNext(&r, active + 5, 1, EVERY), 0);
}

int main(void) {
  RUN(test_offline_slaves_are_reached);
  RUN(test_probe_share);
  RUN(test_all_offline);
  RUN(test_all_online);
  RUN(test_slave_comes_up);
  RUN(test_degenerate);
  return H_REPORT();
}

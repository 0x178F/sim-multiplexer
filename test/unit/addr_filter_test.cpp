/* firmware/slave/src/addr_filter.cpp
 *
 * "setaddr:N" changes the address mid-conversation. The ack goes out from the
 * address the request arrived on, but if that ack is lost the master retries on
 * the OLD address -- and the slave, now answering to the new one, dropped it
 * before the replay cache could be reached. The change had happened and the
 * master was told it failed, leaving a board reachable only on an address
 * nobody knew about. */
#include "../../firmware/slave/src/addr_filter.h"
#include <stdio.h>
#include "../harness.h"

static void test_steady_state(void) {
  printf("--- no address change ---\n");
  AddrFilter f;
  addrFilterInit(&f, 3);

  ok("its own address is accepted", addrFilterAccepts(&f, 3, 1000));
  ok("another address is not", !addrFilterAccepts(&f, 4, 1000));
  ok("address 0 is not", !addrFilterAccepts(&f, 0, 1000));

  int wrong = 0;
  for (int a = 1; a <= 16; a++)
    if (a != 3 && addrFilterAccepts(&f, (uint8_t)a, 1000)) wrong++;
  ok("no other address in the range is accepted", wrong == 0);
}

static void test_retry_after_change(void) {
  printf("--- a lost setaddr ack can be retried ---\n");
  AddrFilter f;
  addrFilterInit(&f, 1);

  addrFilterChanged(&f, 7, 10000);
  ok("the new address is accepted at once", addrFilterAccepts(&f, 7, 10000));

  addrFilterInit(&f, 1);
  addrFilterChanged(&f, 7, 10000);
  ok("the OLD address is still accepted right after the change",
     addrFilterAccepts(&f, 1, 10000));
  ok("  and one second later", addrFilterAccepts(&f, 1, 11000));
  ok("  and just inside the window",
     addrFilterAccepts(&f, 1, 10000 + ADDR_GRACE_MS - 1));
  ok("but not once the window has passed",
     !addrFilterAccepts(&f, 1, 10000 + ADDR_GRACE_MS + 1));

  ok("  and it stays refused afterwards",
     !addrFilterAccepts(&f, 1, 10000 + ADDR_GRACE_MS + 5000));
  ok("  while the new address still works",
     addrFilterAccepts(&f, 7, 10000 + ADDR_GRACE_MS + 5000));
}

/* The overlap must be as short as it can be: two boards answering to one
   address is worse than the problem being solved. */
static void test_old_address_given_up_early(void) {
  printf("--- the old address is dropped as soon as the master finds the new one ---\n");
  AddrFilter f;
  addrFilterInit(&f, 1);
  addrFilterChanged(&f, 7, 10000);

  ok("the old address works before the master catches up",
     addrFilterAccepts(&f, 1, 10500));
  ok("the master reaches the new address", addrFilterAccepts(&f, 7, 11000));
  ok("  and the old one is given up immediately, not on the timer",
     !addrFilterAccepts(&f, 1, 11001));
}

static void test_repeated_and_odd_changes(void) {
  printf("--- repeated and degenerate changes ---\n");
  AddrFilter f;
  addrFilterInit(&f, 1);

  addrFilterChanged(&f, 7, 1000);
  addrFilterChanged(&f, 9, 2000);
  /* Ask about the previous address first: a frame on the new one is what ends
     the grace period, so checking it first would answer the next question. */
  ok("after two changes the one before is still accepted", addrFilterAccepts(&f, 7, 2000));
  ok("  and so is the newest", addrFilterAccepts(&f, 9, 2000));
  ok("  which then ends the grace period", !addrFilterAccepts(&f, 7, 2000));

  addrFilterInit(&f, 1);
  addrFilterChanged(&f, 7, 1000);
  addrFilterChanged(&f, 9, 2000);
  ok("  but only one back: address 1 is gone", !addrFilterAccepts(&f, 1, 2000));

  addrFilterInit(&f, 5);
  addrFilterChanged(&f, 5, 1000);
  ok("setting the same address changes nothing", addrFilterAccepts(&f, 5, 1000));
  ok("  and does not create a second acceptable address",
     !addrFilterAccepts(&f, 0, 1000));

  addrFilterInit(&f, 3);
  ok("a fresh filter has no previous address", !addrFilterAccepts(&f, 1, 1000));
}

/* millis() wraps every 49.7 days. The window must not become permanent, or
   never open, across the wrap. */
static void test_millis_wrap(void) {
  printf("--- across the millis() wrap ---\n");
  AddrFilter f;
  unsigned long nearWrap = 0xFFFFFFFFUL - 5000UL;

  addrFilterInit(&f, 1);
  addrFilterChanged(&f, 7, nearWrap);
  ok("the old address works before the wrap", addrFilterAccepts(&f, 1, nearWrap + 1000));
  ok("  and after it", addrFilterAccepts(&f, 1, nearWrap + 20000));  /* wrapped */

  addrFilterInit(&f, 1);
  addrFilterChanged(&f, 7, nearWrap);
  ok("but the window still closes across the wrap",
     !addrFilterAccepts(&f, 1, nearWrap + ADDR_GRACE_MS + 1000));

  /* Sweep the whole window from several starting points, wrap included. */
  unsigned long starts[] = { 0, 1000, 0x7FFFFFFFUL, 0xFFFFFFFFUL - 1000UL, 0xFFFFFFFFUL };
  int bad = 0;
  for (unsigned s = 0; s < sizeof(starts)/sizeof(starts[0]); s++) {
    for (unsigned long d = 0; d < ADDR_GRACE_MS + 2000; d += 500) {
      addrFilterInit(&f, 1);
      addrFilterChanged(&f, 7, starts[s]);
      bool accepted = addrFilterAccepts(&f, 1, starts[s] + d);
      bool wanted = d < ADDR_GRACE_MS;
      if (accepted != wanted) bad++;
    }
  }
  ok("the window is exactly ADDR_GRACE_MS wide from every start", bad == 0);
}

int main(void) {
  RUN(test_steady_state);
  RUN(test_retry_after_change);
  RUN(test_old_address_given_up_early);
  RUN(test_repeated_and_odd_changes);
  RUN(test_millis_wrap);
  return H_REPORT();
}

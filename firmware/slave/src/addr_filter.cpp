#include "addr_filter.h"

void addrFilterInit(AddrFilter* f, uint8_t addr) {
  f->addr = addr;
  f->prevAddr = 0;
  f->prevUntil = 0;
}

void addrFilterChanged(AddrFilter* f, uint8_t newAddr, unsigned long now) {
  if (newAddr == f->addr) return;
  f->prevAddr = f->addr;
  f->addr = newAddr;
  f->prevUntil = now + ADDR_GRACE_MS;
}

bool addrFilterAccepts(AddrFilter* f, uint8_t rxAddr, unsigned long now) {
  if (rxAddr == f->addr) {
    /* The master is talking to the new address, so the old one is no longer
       needed. Giving it up here rather than on the timer keeps the overlap as
       short as it can be. */
    f->prevAddr = 0;
    return true;
  }

  if (f->prevAddr != 0 && rxAddr == f->prevAddr) {
    /* Unsigned subtraction, so this stays right across the millis() wrap. */
    if ((long)(now - f->prevUntil) < 0) return true;
    f->prevAddr = 0;
  }

  return false;
}

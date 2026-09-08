#pragma once
/* One slave's state as the master tracks it.
 *
 * Separate from slave_manager.h, which pulls in Arduino.h and ArduinoJson for
 * the rest of its API. This struct needs neither, so splitting it lets the
 * host tests reach the parsers that fill it.
 */

#include <stdint.h>
#include <stdbool.h>

struct SlaveState {
  uint8_t addr;
  bool active;
  uint8_t missCount;

  bool mcuOk;
  bool modemOk;
  bool simOk;
  bool netOk;
  int signal;

  char status[16];
  char imei[20];
  char iccid[24];
  char imsi[20];
  char phone[16];
  char op[32];
  bool locked;
  uint8_t slot;

  unsigned long lastUpdate;
};

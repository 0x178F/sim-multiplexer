#pragma once

#include <Arduino.h>
#include "config.h"

struct RS485Response {
  bool success;
  char data[RESPONSE_BUF_SIZE];
};

void rs485Init();
void rs485Loop();

RS485Response rs485Send(uint8_t addr, const char* cmd, uint32_t timeout = DEFAULT_TIMEOUT, uint8_t retries = MAX_RETRIES);

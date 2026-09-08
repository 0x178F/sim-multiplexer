#pragma once

#include <Arduino.h>
#include "config.h"
#include "slave_state.h"
#include "slave_result.h"

void slaveManagerInit();
uint8_t slaveManagerNextPoll();

SlaveState* getSlaveState(uint8_t addr);

int getActiveSlaves(SlaveState** out, int maxCount);

/* Every operation below crosses the RS-485 bus and reports a SlaveResult, so
   the caller can tell a silent slave from one that answered and refused.
   Payloads come back through the reference parameter. */
SlaveResult slavePing(uint8_t addr);
SlaveResult slaveGetPortStatus(uint8_t addr);
SlaveResult slaveSmsDelete(uint8_t addr, const char* which);
SlaveResult slaveSmsRead(uint8_t addr, String& out);
SlaveResult slaveSmsSend(uint8_t addr, const char* number, const char* message);
SlaveResult slaveAt(uint8_t addr, const char* cmd, String& out);
SlaveResult slaveRawCmd(uint8_t addr, const char* cmd, String& out, uint16_t timeout = 5000);
SlaveResult slaveReset(uint8_t addr);
SlaveResult slaveGetSlot(uint8_t addr, int& slot);
SlaveResult slaveSetSlot(uint8_t addr, uint8_t slot);
SlaveResult slaveGetLog(uint8_t addr, String& out);

void slaveScan();


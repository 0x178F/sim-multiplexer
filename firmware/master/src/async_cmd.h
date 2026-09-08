#pragma once

#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>
#include "config.h"
#include "slave_result.h"
#include "async_cmd_core.h"

enum CmdType {
  CMD_PING,
  CMD_PORT_STATUS,
  CMD_SMS_READ,
  CMD_SMS_DELETE,
  CMD_SMS_SEND,
  CMD_AT,
  CMD_RESET,
  CMD_GET_SLOT,
  CMD_SET_SLOT,
  CMD_GET_LOG,
  CMD_RAW
};

struct AsyncCmd {
  CmdType type;
  uint8_t addr;
  char param1[ASYNC_PARAM1_SIZE];
  char param2[ASYNC_PARAM2_SIZE];

  SemaphoreHandle_t done;
  volatile bool inUse;
  SlaveResult result;
  char response[RESPONSE_BUF_SIZE];
};

void asyncCmdInit();

/* Each call queues one command for the single RS-485 worker and blocks until it
   finishes. SlaveResult::Busy means the pool was full and nothing reached the
   bus, so the caller may retry. */
SlaveResult asyncPing(uint8_t addr);
SlaveResult asyncPortStatus(uint8_t addr);
SlaveResult asyncSmsRead(uint8_t addr, char* out, size_t outSize);
SlaveResult asyncSmsSend(uint8_t addr, const char* number, const char* message);
SlaveResult asyncSmsDelete(uint8_t addr, const char* which);
SlaveResult asyncAt(uint8_t addr, const char* atCmd, char* out, size_t outSize);
SlaveResult asyncReset(uint8_t addr);
SlaveResult asyncGetSlot(uint8_t addr, int& slot);
SlaveResult asyncSetSlot(uint8_t addr, uint8_t slot);
SlaveResult asyncGetLog(uint8_t addr, char* out, size_t outSize);
SlaveResult asyncRawCmd(uint8_t addr, const char* cmd, char* out, size_t outSize, uint16_t timeout = 5000);

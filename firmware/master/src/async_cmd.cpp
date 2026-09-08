#include "async_cmd.h"
#include "slave_manager.h"

static QueueHandle_t cmdQueue = NULL;
/* Pre-allocated pool: no per-command heap alloc, so memory use is bounded and
   a command can never fail for lack of heap. */
static AsyncCmd cmdPool[CMD_POOL_SIZE];
static SemaphoreHandle_t poolMutex = NULL;

static AsyncCmd* acquireCmd(uint32_t wait_ms) {
  unsigned long start = millis();
  do {
    if (xSemaphoreTake(poolMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
      for (int i = 0; i < CMD_POOL_SIZE; i++) {
        if (!cmdPool[i].inUse) {
          cmdPool[i].inUse = true;
          cmdPool[i].result = SlaveResult::NoResponse;
          cmdPool[i].response[0] = '\0';
          cmdPool[i].param1[0] = '\0';
          cmdPool[i].param2[0] = '\0';
          xSemaphoreGive(poolMutex);
          return &cmdPool[i];
        }
      }
      xSemaphoreGive(poolMutex);
    }
    vTaskDelay(pdMS_TO_TICKS(10));
  } while (millis() - start < wait_ms);
  return nullptr;
}

static void releaseCmd(AsyncCmd* cmd) {
  if (xSemaphoreTake(poolMutex, portMAX_DELAY) == pdTRUE) {
    cmd->inUse = false;
    xSemaphoreGive(poolMutex);
  }
}

/* portMAX_DELAY is safe only because the rs-485 layer guarantees every
   command completes or times out on its own. */
static SlaveResult execute(AsyncCmd* cmd) {
  xSemaphoreTake(cmd->done, 0);

  /* No releaseCmd here on purpose: the slot is always released by the caller.
     Releasing on both sides would split ownership and risk a double release. */
  if (xQueueSend(cmdQueue, &cmd, pdMS_TO_TICKS(500)) != pdTRUE) {
    return SlaveResult::Busy;
  }

  xSemaphoreTake(cmd->done, portMAX_DELAY);
  return cmd->result;
}

/* Exactly one worker: rs-485 is a shared bus, commands must stay serialised.
   Polling happens here rather than in loop() because the worker already owns
   the bus, which keeps the arduino task free for ArduinoOTA.handle(). */
static void cmdWorkerTask(void*) {
  AsyncCmd* cmd;

  while (true) {
    if (xQueueReceive(cmdQueue, &cmd, pdMS_TO_TICKS(50)) != pdTRUE) {
      uint8_t due = slaveManagerNextPoll();
      if (due) slavePing(due);
      continue;
    }

    cmd->result = SlaveResult::NoResponse;
    cmd->response[0] = '\0';

    String payload;
    switch (cmd->type) {
      case CMD_PING:        cmd->result = slavePing(cmd->addr); break;
      case CMD_PORT_STATUS: cmd->result = slaveGetPortStatus(cmd->addr); break;
      case CMD_SMS_DELETE:  cmd->result = slaveSmsDelete(cmd->addr, cmd->param1); break;
      case CMD_SMS_SEND:    cmd->result = slaveSmsSend(cmd->addr, cmd->param1, cmd->param2); break;
      case CMD_RESET:       cmd->result = slaveReset(cmd->addr); break;
      case CMD_SET_SLOT:    cmd->result = slaveSetSlot(cmd->addr, atoi(cmd->param1)); break;

      case CMD_SMS_READ:    cmd->result = slaveSmsRead(cmd->addr, payload); break;
      case CMD_AT:          cmd->result = slaveAt(cmd->addr, cmd->param1, payload); break;
      case CMD_GET_LOG:     cmd->result = slaveGetLog(cmd->addr, payload); break;

      case CMD_GET_SLOT: {
        int slot = 0;
        cmd->result = slaveGetSlot(cmd->addr, slot);
        payload = String(slot);
        break;
      }

      case CMD_RAW: {
        uint16_t timeout = atoi(cmd->param2) > 0 ? atoi(cmd->param2) : 5000;
        cmd->result = slaveRawCmd(cmd->addr, cmd->param1, payload, timeout);
        break;
      }
    }

    if (payload.length()) {
      strncpy(cmd->response, payload.c_str(), RESPONSE_BUF_SIZE - 1);
      cmd->response[RESPONSE_BUF_SIZE - 1] = '\0';
    }

    xSemaphoreGive(cmd->done);
  }
}

void asyncCmdInit() {
  poolMutex = xSemaphoreCreateMutex();

  for (int i = 0; i < CMD_POOL_SIZE; i++) {
    cmdPool[i].done = xSemaphoreCreateBinary();
    cmdPool[i].inUse = false;
  }

  cmdQueue = xQueueCreate(CMD_POOL_SIZE, sizeof(AsyncCmd*));

  xTaskCreatePinnedToCore(cmdWorkerTask, "CmdWorker", 8192, NULL, 1, NULL, 0);

  Serial.println("[AsyncCmd] Initialized");
}

/* One shape for every wrapper: take a slot, fill it, run it, copy any payload
   out, give the slot back. */
static SlaveResult run(CmdType type, uint8_t addr,
                       const char* p1, const char* p2,
                       char* out, size_t outSize) {
  if (out && outSize > 0) out[0] = '\0';

  AsyncCmd* cmd = acquireCmd(2000);
  if (!cmd) return SlaveResult::Busy;

  cmd->type = type;
  cmd->addr = addr;
  if (!asyncParamCopy(cmd->param1, sizeof(cmd->param1), p1) ||
      !asyncParamCopy(cmd->param2, sizeof(cmd->param2), p2)) {
    releaseCmd(cmd);
    return SlaveResult::TooLong;
  }

  SlaveResult r = execute(cmd);

  if (out && outSize > 0) {
    strncpy(out, cmd->response, outSize - 1);
    out[outSize - 1] = '\0';
  }
  releaseCmd(cmd);
  return r;
}

SlaveResult asyncPing(uint8_t addr) {
  return run(CMD_PING, addr, nullptr, nullptr, nullptr, 0);
}

SlaveResult asyncPortStatus(uint8_t addr) {
  return run(CMD_PORT_STATUS, addr, nullptr, nullptr, nullptr, 0);
}

SlaveResult asyncSmsRead(uint8_t addr, char* out, size_t outSize) {
  return run(CMD_SMS_READ, addr, nullptr, nullptr, out, outSize);
}

SlaveResult asyncSmsSend(uint8_t addr, const char* number, const char* message) {
  return run(CMD_SMS_SEND, addr, number, message, nullptr, 0);
}

SlaveResult asyncSmsDelete(uint8_t addr, const char* which) {
  return run(CMD_SMS_DELETE, addr, which, nullptr, nullptr, 0);
}

SlaveResult asyncAt(uint8_t addr, const char* atCmd, char* out, size_t outSize) {
  return run(CMD_AT, addr, atCmd, nullptr, out, outSize);
}

SlaveResult asyncReset(uint8_t addr) {
  return run(CMD_RESET, addr, nullptr, nullptr, nullptr, 0);
}

SlaveResult asyncGetSlot(uint8_t addr, int& slot) {
  char buf[16];
  SlaveResult r = run(CMD_GET_SLOT, addr, nullptr, nullptr, buf, sizeof(buf));
  slot = atoi(buf);
  return r;
}

SlaveResult asyncSetSlot(uint8_t addr, uint8_t slot) {
  char buf[8];
  snprintf(buf, sizeof(buf), "%d", slot);
  return run(CMD_SET_SLOT, addr, buf, nullptr, nullptr, 0);
}

SlaveResult asyncGetLog(uint8_t addr, char* out, size_t outSize) {
  return run(CMD_GET_LOG, addr, nullptr, nullptr, out, outSize);
}

SlaveResult asyncRawCmd(uint8_t addr, const char* cmd, char* out, size_t outSize, uint16_t timeout) {
  char t[8];
  snprintf(t, sizeof(t), "%u", (unsigned)timeout);
  return run(CMD_RAW, addr, cmd, t, out, outSize);
}

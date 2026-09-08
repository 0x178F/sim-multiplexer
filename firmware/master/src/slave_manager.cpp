#include "slave_manager.h"
#include "rs485_master.h"
#include "wire_parse.h"
#include "poll_rotation.h"

static SlaveState slaves[MAX_SLAVES];
static unsigned long lastAutoPoll = 0;
static PollRotation rotation;

void slaveManagerInit() {
  memset(slaves, 0, sizeof(slaves));
  pollRotationReset(&rotation);
  for (int i = 0; i < MAX_SLAVES; i++) {
    slaves[i].addr = i + 1;
    slaves[i].slot = 1;
  }
  Serial.println("[SlaveManager] Initialized");
}

uint8_t slaveManagerNextPoll() {
  if (millis() - lastAutoPoll < AUTO_POLL_INTERVAL) return 0;
  lastAutoPoll = millis();

  bool active[MAX_SLAVES];
  for (int i = 0; i < MAX_SLAVES; i++) active[i] = slaves[i].active;

  int idx = pollRotationNext(&rotation, active, MAX_SLAVES, INACTIVE_PROBE_EVERY);
  return idx < 0 ? 0 : slaves[idx].addr;
}

SlaveState* getSlaveState(uint8_t addr) {
  if (addr < 1 || addr > MAX_SLAVES) return nullptr;
  return &slaves[addr - 1];
}

int getActiveSlaves(SlaveState** out, int maxCount) {
  int count = 0;
  for (int i = 0; i < MAX_SLAVES && count < maxCount; i++) {
    if (slaves[i].active) {
      out[count++] = &slaves[i];
    }
  }
  return count;
}

void slaveScan() {
  Serial.printf("[SlaveManager] Scanning %d-%d...\n", SCAN_START_ADDR, SCAN_END_ADDR);

  for (uint8_t addr = SCAN_START_ADDR; addr <= SCAN_END_ADDR; addr++) {

    RS485Response resp = rs485Send(addr, "ping", PING_TIMEOUT, 2);
    SlaveState* s = getSlaveState(addr);
    if (!s) continue;

    if (resp.success) {
      s->active = true;
      s->mcuOk = true;
      s->missCount = 0;
      if (parsePingResponse(s, resp.data)) s->lastUpdate = millis();

      RS485Response slotResp = rs485Send(addr, "getslot", 1000, 1);
      if (slotResp.success) {
        int slot = parseSlotResponse(slotResp.data);
        if (slot > 0) s->slot = slot;
      }

      Serial.printf("  Slave %d: OK (sig=%d)\n", addr, s->signal);
    } else {
      s->active = false;
      s->mcuOk = false;
    }
  }

  Serial.println("[SlaveManager] Scan complete");
}

SlaveResult slavePing(uint8_t addr) {
  RS485Response resp = rs485Send(addr, "ping", PING_TIMEOUT, 2);
  SlaveState* s = getSlaveState(addr);
  if (!s) return SlaveResult::NoResponse;

  if (resp.success) {
    /* A reply that does not parse is not an answer. Counting it as one marks a
       slave active on garbage and leaves mcuOk at whatever the last good ping
       set, which is how a board that answers but no longer speaks the protocol
       stays green. slaveGetPortStatus applies the same rule. */
    if (!parsePingResponse(s, resp.data)) return SlaveResult::Refused;
    s->active = true;
    s->missCount = 0;
    s->lastUpdate = millis();
    return SlaveResult::Ok;
  }
  s->mcuOk = false;
  if (s->missCount < 255) s->missCount++;
  if (s->missCount >= SLAVE_MISS_LIMIT) s->active = false;
  return SlaveResult::NoResponse;
}

SlaveResult slaveGetPortStatus(uint8_t addr) {
  RS485Response resp = rs485Send(addr, "getPortStatus", DEFAULT_TIMEOUT, MAX_RETRIES);
  SlaveState* s = getSlaveState(addr);
  if (!s) return SlaveResult::NoResponse;
  if (!resp.success) return SlaveResult::NoResponse;
  /* A reply that does not parse means the slave answered with something this
     master does not understand -- an upstream fault, not a timeout. */
  if (!parsePortResponse(s, resp.data)) return SlaveResult::Refused;
  s->lastUpdate = millis();
  return SlaveResult::Ok;
}

SlaveResult slaveSmsDelete(uint8_t addr, const char* which) {
  char cmd[32];
  snprintf(cmd, sizeof(cmd), "smssil:%s", which);
  RS485Response resp = rs485Send(addr, cmd, 12000, MAX_RETRIES);
  if (!resp.success) return SlaveResult::NoResponse;
  return strstr(resp.data, "OK") ? SlaveResult::Ok : SlaveResult::Refused;
}

/* The slave's own rejections are the frames that begin "ERR," -- slave_link
   answers that way when it will not run a command at all. Passed through as a
   200 they read as the command's output, so the caller cannot tell a refusal
   from an answer. A modem "ERROR" is different: that is the modem's reply to a
   command that did run, and it belongs in the body. */
static bool slaveRefused(const char* d) { return strncmp(d, "ERR,", 4) == 0; }

SlaveResult slaveSmsRead(uint8_t addr, String& out) {
  RS485Response resp = rs485Send(addr, "smsoku", 8000, MAX_RETRIES);
  if (!resp.success) return SlaveResult::NoResponse;
  if (slaveRefused(resp.data)) return SlaveResult::Refused;
  out = String(resp.data);
  return SlaveResult::Ok;
}

SlaveResult slaveSmsSend(uint8_t addr, const char* number, const char* message) {
  /* Last resort. The web layer refuses an over-long text with a 400, but a
     truncated command here would still be sent and answered as a success, so
     the builder refuses too rather than cutting. */
  char cmd[MAX_CMD_LEN];
  int n = snprintf(cmd, sizeof(cmd), "sms:%s:%s", number, message);
  if (n < 0 || (size_t)n >= sizeof(cmd)) return SlaveResult::TooLong;
  RS485Response resp = rs485Send(addr, cmd, 10000, MAX_RETRIES);
  if (!resp.success) return SlaveResult::NoResponse;
  return strstr(resp.data, "OK") ? SlaveResult::Ok : SlaveResult::Refused;
}

SlaveResult slaveAt(uint8_t addr, const char* cmd, String& out) {
  /* snprintf truncates and reports the length it wanted; discarding that turned
     an over-long AT command into a shorter, valid, different one. */
  char fullCmd[MAX_CMD_LEN];
  int n = snprintf(fullCmd, sizeof(fullCmd), "at:%s", cmd);
  if (n < 0 || (size_t)n >= sizeof(fullCmd)) return SlaveResult::TooLong;
  RS485Response resp = rs485Send(addr, fullCmd, DEFAULT_TIMEOUT, MAX_RETRIES);
  if (!resp.success) return SlaveResult::NoResponse;
  if (slaveRefused(resp.data)) return SlaveResult::Refused;
  out = String(resp.data);
  return SlaveResult::Ok;
}

SlaveResult slaveRawCmd(uint8_t addr, const char* cmd, String& out, uint16_t timeout) {
  RS485Response resp = rs485Send(addr, cmd, timeout, MAX_RETRIES);
  if (!resp.success) return SlaveResult::NoResponse;
  if (slaveRefused(resp.data)) return SlaveResult::Refused;
  out = String(resp.data);
  return SlaveResult::Ok;
}

SlaveResult slaveReset(uint8_t addr) {
  RS485Response resp = rs485Send(addr, "reset", RESET_TIMEOUT, MAX_RETRIES);
  if (!resp.success) return SlaveResult::NoResponse;
  return strstr(resp.data, "OK") ? SlaveResult::Ok : SlaveResult::Refused;
}

SlaveResult slaveGetSlot(uint8_t addr, int& slot) {
  RS485Response resp = rs485Send(addr, "getslot", 3000, MAX_RETRIES);
  if (!resp.success) return SlaveResult::NoResponse;
  slot = parseSlotResponse(resp.data);
  if (slot < 1) return SlaveResult::Refused;
  SlaveState* s = getSlaveState(addr);
  if (s) s->slot = slot;
  return SlaveResult::Ok;
}

SlaveResult slaveSetSlot(uint8_t addr, uint8_t slot) {
  char cmd[32];
  snprintf(cmd, sizeof(cmd), "setslot:%d", slot);
  RS485Response resp = rs485Send(addr, cmd, 10000, MAX_RETRIES);
  if (!resp.success) return SlaveResult::NoResponse;
  if (!strstr(resp.data, "OK")) return SlaveResult::Refused;
  SlaveState* s = getSlaveState(addr);
  if (s) s->slot = slot;
  return SlaveResult::Ok;
}

SlaveResult slaveGetLog(uint8_t addr, String& out) {
  RS485Response resp = rs485Send(addr, "getlog", DEFAULT_TIMEOUT, MAX_RETRIES);
  if (!resp.success) return SlaveResult::NoResponse;
  if (slaveRefused(resp.data)) return SlaveResult::Refused;
  if (strncmp(resp.data, "LOG,", 4) == 0) {
    const char* comma = strchr(resp.data + 4, ',');
    if (comma) {
      out = String(comma + 1);
      out.replace("|", "\n");
      return SlaveResult::Ok;
    }
  }
  out = String(resp.data);
  return SlaveResult::Ok;
}

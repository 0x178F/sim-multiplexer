#include "web_server.h"
#include "api_route.h"
#include "net_config.h"
#include <stdlib.h>
#include "wire_parse.h"
#include "sms_parse.h"
#include <PsychicHttp.h>
#include <ETH.h>
#include <LittleFS.h>
#include <ArduinoJson.h>
#include "config.h"
#include "slave_manager.h"
#include "async_cmd.h"

static PsychicHttpServer server;

extern IPAddress cfgIp, cfgGw, cfgSub, cfgDns1, cfgDns2;

/* ---------------------------------------------------------------- responses */

static esp_err_t sendJson(PsychicResponse* response, JsonDocument& doc, int code = 200) {
  String json;
  serializeJson(doc, json);
  response->addHeader("Cache-Control", "no-store");
  return response->send(code, "application/json", json.c_str());
}

static esp_err_t sendNoContent(PsychicResponse* response) {
  response->addHeader("Cache-Control", "no-store");
  return response->send(204);
}

/* RFC 9457 problem details. "type" stays about:blank because there is nowhere
   to host per-problem documentation on the device; the RFC allows that as long
   as "title" carries the status phrase. "code" is an extension member and is
   the field a client should branch on -- the human-readable parts may change. */
static esp_err_t sendProblem(PsychicRequest* request, PsychicResponse* response,
                             int status, const char* code, const char* detail) {
  const char* title;
  switch (status) {
    case 400: title = "Bad Request"; break;
    case 404: title = "Not Found"; break;
    case 500: title = "Internal Server Error"; break;
    case 503: title = "Service Unavailable"; break;
    case 502: title = "Bad Gateway"; break;
    case 504: title = "Gateway Timeout"; break;
    default:  title = "Error"; break;
  }
  JsonDocument doc;
  doc["type"] = "about:blank";
  doc["title"] = title;
  doc["status"] = status;
  doc["detail"] = detail;
  doc["code"] = code;
  doc["instance"] = request->uri();

  String json;
  serializeJson(doc, json);
  response->addHeader("Cache-Control", "no-store");
  return response->send(status, "application/problem+json", json.c_str());
}

/* The master is a gateway onto the RS-485 bus, so the bus outcome maps straight
   onto the gateway status codes:
     Refused     the slave answered and rejected the command   502
     NoResponse  the slave never answered                      504
     Busy        the command pool was full, nothing was sent    503, retryable
   Collapsing these into one code once made an unreachable board and a rejected
   command look identical on the dashboard. */
static esp_err_t sendSlaveProblem(PsychicRequest* request, PsychicResponse* response,
                                  SlaveResult r, int addr) {
  char detail[96];
  switch (r) {
    case SlaveResult::Refused:
      snprintf(detail, sizeof(detail), "Slave %d answered but rejected the command.", addr);
      return sendProblem(request, response, 502, "slave_refused", detail);
    case SlaveResult::Busy:
      snprintf(detail, sizeof(detail), "No command slot free; slave %d was not contacted.", addr);
      return sendProblem(request, response, 503, "gateway_busy", detail);
    /* The caller's fault, not the slave's: nothing was sent, so this is a 4xx
       and must not be reported as a gateway failure. */
    case SlaveResult::TooLong:
      snprintf(detail, sizeof(detail), "The command is too long for the RS-485 frame.");
      return sendProblem(request, response, 400, "command_too_long", detail);
    case SlaveResult::NoResponse:
    default:
      snprintf(detail, sizeof(detail), "Slave %d did not answer.", addr);
      return sendProblem(request, response, 504, "slave_no_response", detail);
  }
}

/* ------------------------------------------------------------------ routing */

/* The address space is fixed at 1..MAX_SLAVES, so an address outside it names
   a resource that cannot exist -- 404, not 400. */
static bool addrExists(int addr) {
  return addr >= 1 && addr <= MAX_SLAVES;
}

/* An address with no slave behind it cannot answer, so there is nothing to wait
   for: 404 now, instead of a full RS-485 timeout and a 504. Without this the
   same inactive address answers 404 on one endpoint and 504 on the next.
   ping is deliberately not guarded -- probing a quiet address is how a slave
   that has come back is found again. */
static bool notActive(PsychicRequest* req, PsychicResponse* res, int addr, esp_err_t* out) {
  SlaveState* s = getSlaveState(addr);
  if (s && s->active) return false;
  *out = sendProblem(req, res, 404, "slave_not_active",
                     "That address is not an active slave.");
  return true;
}

/* ------------------------------------------------------------ serialisation */

static void slaveSummary(SlaveState* s, JsonObject o) {
  o["address"] = s->addr;
  o["online"] = s->mcuOk;
  o["modem_online"] = s->modemOk;
  o["sim_present"] = s->simOk;
  o["network_registered"] = s->netOk;
  o["signal"] = s->signal;
  o["slot"] = s->slot;
  o["operator_name"] = s->op;
}

/* -------------------------------------------------------------- collections */

static esp_err_t handleSystem(PsychicRequest*, PsychicResponse* response) {
  JsonDocument doc;
  doc["firmware_version"] = FW_VERSION;
  doc["chip_model"] = ESP.getChipModel();
  doc["cpu_freq_mhz"] = ESP.getCpuFreqMHz();
  doc["flash_size_bytes"] = ESP.getFlashChipSize();
  doc["sketch_size_bytes"] = ESP.getSketchSize();
  doc["heap_free_bytes"] = ESP.getFreeHeap();
  doc["heap_total_bytes"] = ESP.getHeapSize();
  doc["uptime_seconds"] = millis() / 1000;
  doc["ip_address"] = ETH.localIP().toString();
  return sendJson(response, doc);
}

static esp_err_t handleNetworkGet(PsychicRequest*, PsychicResponse* response) {
  JsonDocument doc;
  doc["ip_address"] = cfgIp.toString();
  doc["gateway"] = cfgGw.toString();
  doc["subnet_mask"] = cfgSub.toString();
  doc["dns1"] = cfgDns1.toString();
  doc["dns2"] = cfgDns2.toString();
  return sendJson(response, doc);
}

/* PUT, not POST: this replaces the whole configuration, so a client that
   retries after a lost response ends up in the same state. */
static esp_err_t handleNetworkPut(PsychicRequest* request, PsychicResponse* response) {
  JsonDocument json;
  if (deserializeJson(json, request->body()))
    return sendProblem(request, response, 400, "invalid_json", "The request body is not valid JSON.");

  const char* ip = json["ip_address"];
  const char* gw = json["gateway"];
  const char* subnet = json["subnet_mask"];
  if (!ip || !gw || !subnet)
    return sendProblem(request, response, 400, "missing_field",
                       "ip_address, gateway and subnet_mask are all required.");

  /* parseIpv4 rather than IPAddress::fromString, so the check here and the one
     the loader applies at boot are the same grammar. */
  uint8_t ipo[4], gwo[4], subo[4], dnso[4];
  if (!parseIpv4(ip, ipo) || !parseIpv4(gw, gwo) || !parseIpv4(subnet, subo))
    return sendProblem(request, response, 400, "invalid_ip_format",
                       "ip_address, gateway or subnet_mask is not a dotted-quad address.");

  /* Syntax is not enough: the board reboots into whatever is stored here, and
     an address it cannot answer on takes OTA and the REST API with it. */
  if (!netConfigUsable(ipo, subo, gwo))
    return sendProblem(request, response, 400, "unusable_network",
                       "The address, mask and gateway are syntactically valid but "
                       "cannot be used together: check for a broadcast or network "
                       "address, a non-contiguous mask, or a gateway off the subnet.");

  /* Optional, but stored and used, so they are checked too. */
  if (json["dns1"].is<const char*>() && !parseIpv4(json["dns1"], dnso))
    return sendProblem(request, response, 400, "invalid_ip_format",
                       "dns1 is not a dotted-quad address.");
  if (json["dns2"].is<const char*>() && !parseIpv4(json["dns2"], dnso))
    return sendProblem(request, response, 400, "invalid_ip_format",
                       "dns2 is not a dotted-quad address.");

  JsonDocument stored;
  stored["ip"] = ip;
  stored["gw"] = gw;
  stored["subnet"] = subnet;
  if (json["dns1"].is<const char*>()) stored["dns1"] = json["dns1"];
  if (json["dns2"].is<const char*>()) stored["dns2"] = json["dns2"];

  LittleFS.mkdir("/config");
  File f = LittleFS.open("/config/network.json", "w");
  if (!f)
    return sendProblem(request, response, 500, "config_write_failed",
                       "The network configuration could not be written to flash.");
  /* A short write leaves a truncated file that the loader will reject at boot,
     and the board would come up on the compiled-in defaults with a 202 in hand
     saying otherwise. */
  size_t written = serializeJson(stored, f);
  f.close();
  if (written == 0)
    return sendProblem(request, response, 500, "config_write_failed",
                       "The network configuration could not be written to flash.");

  Serial.printf("[NET] Config saved: %s\n", ip);

  /* 202: the configuration is stored but not in effect until the reboot below,
     and the caller's connection dies with it. */
  JsonDocument doc;
  doc["ip_address"] = ip;
  doc["rebooting"] = true;
  esp_err_t err = sendJson(response, doc, 202);

  delay(500);
  ESP.restart();
  return err;
}

static esp_err_t handleSlaveList(PsychicRequest*, PsychicResponse* response) {
  JsonDocument doc;
  JsonArray arr = doc["slaves"].to<JsonArray>();
  SlaveState* active[MAX_SLAVES];
  int count = getActiveSlaves(active, MAX_SLAVES);
  for (int i = 0; i < count; i++) slaveSummary(active[i], arr.add<JsonObject>());
  return sendJson(response, doc);
}

/* The cached card map for every active slave. Each entry reports whether its
   slave answered, so an unreachable board is not reported as "no cards". */
static esp_err_t handleCardMap(PsychicRequest*, PsychicResponse* response) {
  JsonDocument doc;
  JsonArray arr = doc["slaves"].to<JsonArray>();
  SlaveState* active[MAX_SLAVES];
  int count = getActiveSlaves(active, MAX_SLAVES);

  for (int i = 0; i < count; i++) {
    char raw[RESPONSE_BUF_SIZE];
    SlaveResult r = asyncRawCmd(active[i]->addr, "getcards", raw, sizeof(raw), 3000);
    JsonObject o = arr.add<JsonObject>();
    o["address"] = active[i]->addr;
    o["reachable"] = (r == SlaveResult::Ok);
    JsonArray slots = o["occupied_slots"].to<JsonArray>();
    if (r == SlaveResult::Ok) {
      int found[MAX_SLOT];
      int n = parseCardMask(raw, found, MAX_SLOT, MAX_SLOT);
      for (int k = 0; k < n; k++) slots.add(found[k]);
    } else if (r == SlaveResult::NoResponse) {
      /* Take it out of the sweep. This handler asks every active address in
         turn and blocks on each, so a bus where the slaves have gone quiet held
         one HTTP worker for the full timeout times the retries times the
         address count -- minutes, with the client long gone and eight such
         requests enough to occupy every worker. The auto-poll re-probes
         offline addresses on its own cursor, so nothing is lost by dropping it
         here and the worst case becomes one sweep. */
      active[i]->active = false;
    }
  }
  return sendJson(response, doc);
}

/* ------------------------------------------------------------- one slave: GET */

static esp_err_t slaveCached(PsychicRequest* request, PsychicResponse* response, int addr) {
  SlaveState* s = getSlaveState(addr);
  if (!s || !s->active)
    return sendProblem(request, response, 404, "slave_not_active",
                       "That address is not an active slave.");
  JsonDocument doc;
  slaveSummary(s, doc.to<JsonObject>());
  return sendJson(response, doc);
}

static esp_err_t slavePingLive(PsychicRequest* request, PsychicResponse* response, int addr) {
  SlaveResult r = asyncPing(addr);
  if (r != SlaveResult::Ok) return sendSlaveProblem(request, response, r, addr);
  SlaveState* s = getSlaveState(addr);
  if (!s) return sendSlaveProblem(request, response, SlaveResult::NoResponse, addr);
  JsonDocument doc;
  slaveSummary(s, doc.to<JsonObject>());
  return sendJson(response, doc);
}

static esp_err_t slaveModem(PsychicRequest* request, PsychicResponse* response, int addr) {
  esp_err_t na; if (notActive(request, response, addr, &na)) return na;
  SlaveResult r = asyncPortStatus(addr);
  if (r != SlaveResult::Ok) return sendSlaveProblem(request, response, r, addr);
  SlaveState* s = getSlaveState(addr);
  if (!s) return sendSlaveProblem(request, response, SlaveResult::NoResponse, addr);

  JsonDocument doc;
  doc["address"] = s->addr;
  doc["slot"] = s->slot;
  doc["status"] = s->status;
  doc["signal"] = s->signal;
  doc["sim_present"] = s->simOk;
  doc["sim_locked"] = s->locked;
  doc["imei"] = s->imei;
  doc["iccid"] = s->iccid;
  doc["imsi"] = s->imsi;
  doc["phone_number"] = s->phone;
  doc["operator_name"] = s->op;
  return sendJson(response, doc);
}

static esp_err_t slaveSlotGet(PsychicRequest* request, PsychicResponse* response, int addr) {
  esp_err_t na; if (notActive(request, response, addr, &na)) return na;
  int slot = 0;
  SlaveResult r = asyncGetSlot(addr, slot);
  if (r != SlaveResult::Ok) return sendSlaveProblem(request, response, r, addr);
  JsonDocument doc;
  doc["slot"] = slot;
  return sendJson(response, doc);
}

static esp_err_t slaveCardsGet(PsychicRequest* request, PsychicResponse* response, int addr) {
  esp_err_t na; if (notActive(request, response, addr, &na)) return na;
  char raw[RESPONSE_BUF_SIZE];
  SlaveResult r = asyncRawCmd(addr, "getcards", raw, sizeof(raw), 3000);
  if (r != SlaveResult::Ok) return sendSlaveProblem(request, response, r, addr);

  JsonDocument doc;
  JsonArray slots = doc["occupied_slots"].to<JsonArray>();
  int found[MAX_SLOT];
  int n = parseCardMask(raw, found, MAX_SLOT, MAX_SLOT);
  for (int k = 0; k < n; k++) slots.add(found[k]);
  return sendJson(response, doc);
}

static esp_err_t slaveSmsList(PsychicRequest* request, PsychicResponse* response, int addr) {
  esp_err_t na; if (notActive(request, response, addr, &na)) return na;
  /* Both buffers on the heap, not the frame. The reply is RESPONSE_BUF_SIZE and
     the record array another SMS_MAX_RECORDS pointers-triples, together about
     1.5 KB; PsychicHttp gives each async worker a 4 KB stack, and with the
     prologue and everything this handler calls the frame was within a few
     hundred bytes of it. A stack overflow here is a reboot, not an error. They
     cannot be static: ENABLE_ASYNC runs several workers at once. */
  char*      raw = (char*)malloc(RESPONSE_BUF_SIZE);
  SmsRecord* rec = (SmsRecord*)malloc(sizeof(SmsRecord) * SMS_MAX_RECORDS);
  if (!raw || !rec) {
    free(raw); free(rec);
    return sendProblem(request, response, 503, "out_of_memory",
                       "Not enough memory to read the message list right now.");
  }

  SlaveResult r = asyncSmsRead(addr, raw, RESPONSE_BUF_SIZE);
  esp_err_t out;

  if (r != SlaveResult::Ok) {
    out = sendSlaveProblem(request, response, r, addr);
  } else {
    bool truncated = false;
    int n = smsParseList(raw, rec, SMS_MAX_RECORDS, &truncated);

    JsonDocument doc;
    doc["truncated"] = truncated;
    JsonArray arr = doc["messages"].to<JsonArray>();
    for (int i = 0; i < n; i++) {
      JsonObject m = arr.add<JsonObject>();
      m["from"] = rec[i].from;
      m["timestamp"] = rec[i].timestamp;
      m["text"] = rec[i].text;
    }
    out = sendJson(response, doc);
  }

  free(raw);
  free(rec);
  return out;
}

static esp_err_t slaveLog(PsychicRequest* request, PsychicResponse* response, int addr) {
  esp_err_t na; if (notActive(request, response, addr, &na)) return na;
  char buf[RESPONSE_BUF_SIZE];
  SlaveResult r = asyncGetLog(addr, buf, sizeof(buf));
  if (r != SlaveResult::Ok) return sendSlaveProblem(request, response, r, addr);
  JsonDocument doc;
  doc["log"] = buf;
  return sendJson(response, doc);
}

/* ------------------------------------------------------ one slave: mutations */

static esp_err_t slaveSlotPut(PsychicRequest* request, PsychicResponse* response, int addr) {
  JsonDocument json;
  if (deserializeJson(json, request->body()))
    return sendProblem(request, response, 400, "invalid_json", "The request body is not valid JSON.");

  int slot = json["slot"] | 0;
  if (slot < 1 || slot > MAX_SLOT) {
    char detail[64];
    snprintf(detail, sizeof(detail), "slot must be between 1 and %d.", MAX_SLOT);
    return sendProblem(request, response, 400, "invalid_slot", detail);
  }

  SlaveState* s = getSlaveState(addr);
  if (!s || !s->active)
    return sendProblem(request, response, 404, "slave_not_active",
                       "That address is not an active slave.");

  SlaveResult r = asyncSetSlot(addr, slot);
  if (r != SlaveResult::Ok) return sendSlaveProblem(request, response, r, addr);

  JsonDocument doc;
  doc["slot"] = slot;
  return sendJson(response, doc);
}

static esp_err_t slaveCardsScan(PsychicRequest* request, PsychicResponse* response, int addr) {
  esp_err_t na; if (notActive(request, response, addr, &na)) return na;
  char raw[RESPONSE_BUF_SIZE];
  SlaveResult r = asyncRawCmd(addr, "scancard", raw, sizeof(raw), 10000);
  if (r != SlaveResult::Ok) return sendSlaveProblem(request, response, r, addr);

  JsonDocument doc;
  JsonArray slots = doc["occupied_slots"].to<JsonArray>();
  int found[MAX_SLOT];
  int n = parseCardMask(raw, found, MAX_SLOT, MAX_SLOT);
  for (int k = 0; k < n; k++) slots.add(found[k]);
  return sendJson(response, doc);
}

static esp_err_t slaveSmsSend(PsychicRequest* request, PsychicResponse* response, int addr) {
  esp_err_t na; if (notActive(request, response, addr, &na)) return na;
  JsonDocument json;
  if (deserializeJson(json, request->body()))
    return sendProblem(request, response, 400, "invalid_json", "The request body is not valid JSON.");

  const char* number = json["number"];
  const char* text = json["text"];
  if (!number || !*number || !text || !*text)
    return sendProblem(request, response, 400, "missing_field",
                       "number and text are both required and must be non-empty.");

  /* The wire command is "sms:<number>:<text>", so a ':' in the number moves the
     split and the slave dials something else with something else. */
  if (!apiValidSmsNumber(number, SMS_NUMBER_MAX))
    return sendProblem(request, response, 400, "invalid_number",
                       "number must be digits, optionally with one leading '+', "
                       "and at most 19 characters.");

  /* Refuse here rather than let the wire builder cut it: a truncated message is
     still delivered, and the caller would be told it succeeded. */
  if (!apiValidSmsText(text, SMS_TEXT_MAX)) {
    char detail[96];
    snprintf(detail, sizeof(detail), "text must be between 1 and %d characters.",
             SMS_TEXT_MAX);
    return sendProblem(request, response, 400, "text_too_long", detail);
  }

  SlaveResult r = asyncSmsSend(addr, number, text);
  if (r != SlaveResult::Ok) return sendSlaveProblem(request, response, r, addr);
  return sendNoContent(response);
}

static esp_err_t slaveSmsDelete(PsychicRequest* request, PsychicResponse* response,
                                int addr, const char* index) {
  esp_err_t na; if (notActive(request, response, addr, &na)) return na;
  char which[16];
  if (index && index[0]) {
    for (const char* i = index; *i; i++)
      if (!isdigit((unsigned char)*i))
        return sendProblem(request, response, 400, "invalid_index",
                           "The message index must be a positive integer.");
    int n = atoi(index);
    if (n < 1)
      return sendProblem(request, response, 400, "invalid_index",
                         "The message index is 1-based; 0 is not a message.");
    snprintf(which, sizeof(which), "%d", n);
  } else {
    snprintf(which, sizeof(which), "all");
  }

  SlaveResult r = asyncSmsDelete(addr, which);
  if (r != SlaveResult::Ok) return sendSlaveProblem(request, response, r, addr);
  return sendNoContent(response);
}

static esp_err_t slaveReset(PsychicRequest* request, PsychicResponse* response, int addr) {
  esp_err_t na; if (notActive(request, response, addr, &na)) return na;
  SlaveResult r = asyncReset(addr);
  if (r != SlaveResult::Ok) return sendSlaveProblem(request, response, r, addr);
  return sendNoContent(response);
}

/* AT commands only. Anything else goes to /command, the documented
   unrestricted surface. One endpoint for both would let "reset:eeprom" posted
   to /at wipe the slot table. */
static esp_err_t slaveAtCommand(PsychicRequest* request, PsychicResponse* response, int addr) {
  esp_err_t na; if (notActive(request, response, addr, &na)) return na;
  JsonDocument json;
  if (deserializeJson(json, request->body()))
    return sendProblem(request, response, 400, "invalid_json", "The request body is not valid JSON.");

  const char* cmd = json["command"];
  if (!cmd || !*cmd)
    return sendProblem(request, response, 400, "missing_field", "command is required.");
  if (strncasecmp(cmd, "AT", 2) != 0)
    return sendProblem(request, response, 400, "not_an_at_command",
                       "This endpoint accepts AT commands only. Use /command for slave commands.");

  char out[RESPONSE_BUF_SIZE];
  SlaveResult r = asyncAt(addr, cmd, out, sizeof(out));
  if (r != SlaveResult::Ok) return sendSlaveProblem(request, response, r, addr);

  JsonDocument doc;
  doc["response"] = out;
  return sendJson(response, doc);
}

/* The slave's own command surface, unrestricted: it includes reset:eeprom and
   setaddr:N, which change the board's persistent configuration. */
static esp_err_t slaveRawCommand(PsychicRequest* request, PsychicResponse* response, int addr) {
  esp_err_t na; if (notActive(request, response, addr, &na)) return na;
  JsonDocument json;
  if (deserializeJson(json, request->body()))
    return sendProblem(request, response, 400, "invalid_json", "The request body is not valid JSON.");

  const char* cmd = json["command"];
  if (!cmd || !*cmd)
    return sendProblem(request, response, 400, "missing_field", "command is required.");

  char out[RESPONSE_BUF_SIZE];
  SlaveResult r = asyncRawCmd(addr, cmd, out, sizeof(out), 10000);
  if (r != SlaveResult::Ok) return sendSlaveProblem(request, response, r, addr);

  JsonDocument doc;
  doc["response"] = out;
  return sendJson(response, doc);
}

/* ---------------------------------------------------------- method routers */

static esp_err_t notFound(PsychicRequest* request, PsychicResponse* response, const char* detail) {
  return sendProblem(request, response, 404, "unknown_endpoint", detail);
}

static esp_err_t slaveGet(PsychicRequest* request, PsychicResponse* response) {
  ApiPath p;
  apiParsePath(request->uri().c_str(), &p);
  if (!addrExists(p.addr)) return notFound(request, response, "No slave has that address.");

  switch (apiRoute("GET", &p)) {
    case API_SLAVE: return slaveCached(request, response, p.addr);
    case API_PING: return slavePingLive(request, response, p.addr);
    case API_MODEM: return slaveModem(request, response, p.addr);
    case API_SLOT_GET: return slaveSlotGet(request, response, p.addr);
    case API_CARDS_GET: return slaveCardsGet(request, response, p.addr);
    case API_SMS_LIST: return slaveSmsList(request, response, p.addr);
    case API_LOG: return slaveLog(request, response, p.addr);
    default:
      return notFound(request, response, "That slave sub-resource does not exist.");
  }
}

static esp_err_t slavePut(PsychicRequest* request, PsychicResponse* response) {
  ApiPath p;
  apiParsePath(request->uri().c_str(), &p);
  if (!addrExists(p.addr)) return notFound(request, response, "No slave has that address.");

  switch (apiRoute("PUT", &p)) {
    case API_SLOT_PUT: return slaveSlotPut(request, response, p.addr);
    default:
      return notFound(request, response, "That slave sub-resource does not exist.");
  }
}

static esp_err_t slavePost(PsychicRequest* request, PsychicResponse* response) {
  ApiPath p;
  apiParsePath(request->uri().c_str(), &p);
  if (!addrExists(p.addr)) return notFound(request, response, "No slave has that address.");

  switch (apiRoute("POST", &p)) {
    case API_SMS_SEND: return slaveSmsSend(request, response, p.addr);
    case API_CARDS_SCAN: return slaveCardsScan(request, response, p.addr);
    case API_RESET: return slaveReset(request, response, p.addr);
    case API_AT: return slaveAtCommand(request, response, p.addr);
    case API_COMMAND: return slaveRawCommand(request, response, p.addr);
    default:
      return notFound(request, response, "That slave sub-resource does not exist.");
  }
}

static esp_err_t slaveDelete(PsychicRequest* request, PsychicResponse* response) {
  ApiPath p;
  apiParsePath(request->uri().c_str(), &p);
  if (!addrExists(p.addr)) return notFound(request, response, "No slave has that address.");

  switch (apiRoute("DELETE", &p)) {
    case API_SMS_DELETE_ALL: return slaveSmsDelete(request, response, p.addr, "");
    case API_SMS_DELETE_ONE: return slaveSmsDelete(request, response, p.addr, p.sub2);
    /* The index belongs in the path. A query string here means the caller was
       aiming at one message, and erasing the whole sim is not a reading of that. */
    case API_SMS_DELETE_AMBIGUOUS:
      return sendProblem(request, response, 400, "ambiguous_delete",
                         "Delete one message with /sms/{index}. "
                         "A query string is not accepted on the collection.");
    default:
      return notFound(request, response, "That slave sub-resource does not exist.");
  }
}

/* ------------------------------------------------------------------ startup */

void webServerInit() {
  server.config.max_uri_handlers = 16;

  server.on("/api/v1/system",  HTTP_GET, handleSystem);
  server.on("/api/v1/network", HTTP_GET, handleNetworkGet);
  server.on("/api/v1/network", HTTP_PUT, handleNetworkPut);
  server.on("/api/v1/slaves",  HTTP_GET, handleSlaveList);
  server.on("/api/v1/cards",   HTTP_GET, handleCardMap);

  /* Registered after the exact paths above so those win. */
  server.on("/api/v1/slaves/*", HTTP_GET,    slaveGet);
  server.on("/api/v1/slaves/*", HTTP_PUT,    slavePut);
  server.on("/api/v1/slaves/*", HTTP_POST,   slavePost);
  server.on("/api/v1/slaves/*", HTTP_DELETE, slaveDelete);

  PsychicUploadHandler* uploadHandler = new PsychicUploadHandler();
  uploadHandler->onUpload([](PsychicRequest*, const String& filename, uint64_t index,
                             uint8_t* data, size_t len, bool last) -> esp_err_t {
    /* Flatten the client's filename to a base name: a browser may send a path,
       and "../" in it would escape the filesystem root. */
    int slash = filename.lastIndexOf('/');
    String base = (slash >= 0) ? filename.substring(slash + 1) : filename;
    slash = base.lastIndexOf('\\');
    if (slash >= 0) base = base.substring(slash + 1);
    if (base.length() == 0 || base == "." || base == "..") {
      Serial.println("[Upload] Rejected filename");
      return ESP_FAIL;
    }
    String path = "/" + base;

    File file = LittleFS.open(path, index == 0 ? FILE_WRITE : FILE_APPEND);
    if (!file) {
      Serial.printf("[Upload] Failed to open: %s\n", path.c_str());
      return ESP_FAIL;
    }
    size_t wrote = file.write(data, len);
    file.close();
    if (wrote != len) {
      Serial.printf("[Upload] Short write: %u/%u\n", (unsigned)wrote, (unsigned)len);
      return ESP_FAIL;
    }
    if (!index) Serial.printf("[Upload] Start: %s\n", path.c_str());
    if (last) Serial.printf("[Upload] Complete: %s (%llu bytes)\n", path.c_str(), index + len);
    return ESP_OK;
  });
  uploadHandler->onRequest([](PsychicRequest*, PsychicResponse* response) -> esp_err_t {
    return response->send(204);
  });
  server.on("/upload", HTTP_POST, uploadHandler);

  server.serveStatic("/", LittleFS, "/")->setDefaultFile("index.html");

  server.onNotFound([](PsychicRequest* request, PsychicResponse* response) -> esp_err_t {
    return sendProblem(request, response, 404, "unknown_endpoint", "No route matches that request.");
  });

  server.begin();
  Serial.println("[WebServer] Started on port 80");
}

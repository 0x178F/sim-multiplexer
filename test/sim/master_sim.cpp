#include "master_sim.h"
#include <Arduino.h>
#include <PsychicHttp.h>
#include <LittleFS.h>
#include <freertos/FreeRTOS.h>
#include "sim_board.h"
#include "fake_modem.h"
#include <setjmp.h>
#include <deque>
#include <vector>
#include <string>
#include <string.h>

extern MasterSerial RS485;                 /* the master's bus, in rs485_master.cpp */


void rs485Init(void);
void rs485Loop(void);
void slaveManagerInit(void);
void asyncCmdInit(void);
void webServerInit(void);

MasterSerial masterDebug;

/* Normally defined in the master's main.cpp, which is ethernet and OTA
   bring-up and not part of the simulation. */
IPAddress cfgIp(192,168,0,20), cfgGw(192,168,0,1), cfgSub(255,255,255,0),
          cfgDns1(1,1,1,1), cfgDns2(1,0,0,1);

std::vector<PsychicRoute>& psychicRoutes() { static std::vector<PsychicRoute> r; return r; }
PsychicHandler& psychicNotFound() { static PsychicHandler h = 0; return h; }
EspClass       ESP;
EthClass       ETH;
LittleFSClass  LittleFS;
IPAddress EthClass::localIP() const { return IPAddress(192,168,0,20); }

/* ------------------------------------------------------------------ freertos */

struct SimSem   { int count; };
struct SimQueue { size_t itemSize; size_t cap; std::deque<std::string> items; };

static void (*workerFn)(void*) = 0;
static void*  workerArg = 0;
static bool   inWorker = false;
static int    emptyReceives = 0;
static jmp_buf workerExit;

static void masterPump(void) {
  if (inWorker || !workerFn) return;
  inWorker = true;
  emptyReceives = 0;
  if (setjmp(workerExit) == 0) workerFn(workerArg);
  inWorker = false;
}

SemaphoreHandle_t xSemaphoreCreateMutex(void)  { SimSem* s = new SimSem{1}; return s; }
SemaphoreHandle_t xSemaphoreCreateBinary(void) { SimSem* s = new SimSem{0}; return s; }

BaseType_t xSemaphoreTake(SemaphoreHandle_t h, TickType_t wait) {
  SimSem* s = (SimSem*)h;
  if (!s) return pdFALSE;
  if (s->count > 0) { s->count--; return pdTRUE; }

  /* Waiting on a binary semaphore means waiting for the worker, and the worker
     only runs when someone gives it a turn. */
  unsigned long budget = (wait == portMAX_DELAY) ? 60000 : wait;
  unsigned long spent = 0;
  while (spent <= budget) {
    masterPump();
    if (s->count > 0) { s->count--; return pdTRUE; }
    delay(1);
    spent++;
  }
  return pdFALSE;
}

BaseType_t xSemaphoreGive(SemaphoreHandle_t h) {
  SimSem* s = (SimSem*)h;
  if (!s) return pdFALSE;
  s->count++;
  return pdTRUE;
}

QueueHandle_t xQueueCreate(size_t len, size_t itemSize) {
  SimQueue* q = new SimQueue; q->itemSize = itemSize; q->cap = len; return q;
}

BaseType_t xQueueSend(QueueHandle_t h, const void* item, TickType_t) {
  SimQueue* q = (SimQueue*)h;
  if (!q || q->items.size() >= q->cap) return pdFALSE;
  q->items.push_back(std::string((const char*)item, q->itemSize));
  return pdTRUE;
}

BaseType_t xQueueReceive(QueueHandle_t h, void* out, TickType_t) {
  SimQueue* q = (SimQueue*)h;
  if (q && !q->items.empty()) {
    memcpy(out, q->items.front().data(), q->itemSize);
    q->items.pop_front();
    emptyReceives = 0;
    return pdTRUE;
  }
  /* Empty. Let the worker take its polling turn once, then leave the loop it
     was never written to leave. */
  if (inWorker && ++emptyReceives >= 2) longjmp(workerExit, 1);
  return pdFALSE;
}

BaseType_t xTaskCreatePinnedToCore(void (*fn)(void*), const char*, uint32_t,
                                   void* arg, unsigned, TaskHandle_t* handle, int) {
  workerFn = fn; workerArg = arg;
  if (handle) *handle = (TaskHandle_t)fn;
  return pdPASS;
}

void vTaskDelay(TickType_t ticks) { delay(ticks); }

/* ---------------------------------------------------------------- the wire */

static void carryBytes(void) {
  char buf[4096];
  size_t n = RS485.simTakeTx(buf, sizeof(buf));
  if (n) simSlaveBusFeed(buf, n);
  n = simSlaveBusTake(buf, sizeof(buf));
  if (n) RS485.simFeed(buf, n);
}

/* Every millisecond of virtual time moves both boards and the wire. */
static void advance(unsigned long) {
  carryBytes();
  fakeModemTick();     /* unguarded: at() waits for it from inside loop() */
  simPumpSlave();
  carryBytes();
}

void masterSimInit(void) {
  simSetAdvance(advance);
  rs485Init();
  slaveManagerInit();
  asyncCmdInit();
  webServerInit();
}

void masterSimRun(unsigned long ms) {
  for (unsigned long i = 0; i < ms; i++) { masterPump(); delay(1); }
}

/* ---------------------------------------------------------------- requests */

static bool pathMatches(const String& route, const char* uri) {
  const std::string& r = route.v;
  if (!r.empty() && r[r.size() - 1] == '*')
    return strncmp(uri, r.c_str(), r.size() - 1) == 0;
  return r == uri;
}

int simHttp(const char* method, const char* uri, const char* body, SimHttpResult* out) {
  PsychicHttpMethod m = HTTP_GET;
  if      (!strcmp(method, "POST"))   m = HTTP_POST;
  else if (!strcmp(method, "PUT"))    m = HTTP_PUT;
  else if (!strcmp(method, "DELETE")) m = HTTP_DELETE;

  PsychicRequest  req(uri, body);
  PsychicResponse res;

  PsychicHandler chosen = 0;
  /* Exact paths win over the wildcard, the way they are registered. */
  for (size_t pass = 0; pass < 2 && !chosen; pass++) {
    for (size_t i = 0; i < psychicRoutes().size(); i++) {
      const PsychicRoute& r = psychicRoutes()[i];
      if (r.method != m) continue;
      bool wild = !r.path.v.empty() && r.path.v[r.path.v.size() - 1] == '*';
      if ((pass == 0) == wild) continue;
      if (pathMatches(r.path, uri)) { chosen = r.fn; break; }
    }
  }
  if (!chosen) chosen = psychicNotFound();
  if (!chosen) return 0;

  chosen(&req, &res);

  if (out) {
    out->status = res.status;
    snprintf(out->contentType, sizeof(out->contentType), "%s", res.contentType.c_str());
    snprintf(out->body, sizeof(out->body), "%s", res.body.c_str());
  }
  return res.sent ? 1 : 0;
}

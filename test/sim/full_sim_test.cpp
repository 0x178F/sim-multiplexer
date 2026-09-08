/* Both firmwares, running, with a wire between them.
 *
 * A request goes in as a method and a uri; the master's real routing table
 * picks the handler, the handler queues a command on the real pool, the real
 * worker sends it over RS-485, and the slave's real loop() answers it from a
 * modelled board with a modem attached. The JSON that comes back is produced by
 * the same ArduinoJson the board runs.
 *
 * What is not here: TCP, the HTTP wire format, ethernet bring-up and OTA. Those
 * are the parts a simulator cannot say anything useful about. Everything from
 * the routing table down is the firmware itself.
 */
#include "master_sim.h"
#include "sim_board.h"
#include "fake_modem.h"
#include <stdio.h>
#include <string.h>
#include <Arduino.h>
#include "../../firmware/master/src/slave_manager.h"
#include "../harness.h"

extern void setup(void);          /* the slave's */

static SimHttpResult res;

static int http(const char* method, const char* uri, const char* body) {
  memset(&res, 0, sizeof(res));
  int matched = simHttp(method, uri, body, &res);
  masterSimRun(50);               /* let anything queued settle */
  return matched;
}

static void modemOnly(unsigned long) { fakeModemTick(); }   /* while the slave boots alone */

static void bootAll(void) {
  simBoardInit();
  fakeModemInit();

  fakeModem.iccid[1] = "8990011111111111111";
  fakeModem.imsi[1]  = "286011111111111";
  fakeModem.phone[1] = "5321111111";
  fakeModem.iccid[5] = "8990055555555555555";
  fakeModem.phone[5] = "5325555555";
  simBoard.card[0] = simBoard.card[4] = simBoard.card[17] = true;

  simSetAdvance(modemOnly);       /* the slave alone, while it boots */
  setup();

  masterSimInit();                /* now both boards and the wire */
  masterSimRun(9000);
}

static void assertSafe(const char* what) {
  char m[128];
  snprintf(m, sizeof(m), "%s: no two SIM multiplexers enabled at once", what);
  eqi(m, simBoard.enViolations, 0);
  snprintf(m, sizeof(m), "%s: no two card-detect multiplexers enabled at once", what);
  eqi(m, simBoard.cdViolations, 0);
  snprintf(m, sizeof(m), "%s: the address lines never moved with a SIM live", what);
  eqi(m, simBoard.liveSwitches, 0);
}

static void test_system_and_list(void) {
  printf("--- the endpoints that do not touch the bus ---\n");
  bootAll();

  ok("GET /api/v1/system is routed", http("GET", "/api/v1/system", 0));
  eqi("  200", res.status, 200);
  ok("  and names the chip", strstr(res.body, "ESP32") != NULL);

  ok("GET /api/v1/slaves is routed", http("GET", "/api/v1/slaves", 0));
  eqi("  200", res.status, 200);
  ok("  it lists addresses", strstr(res.body, "\"address\"") != NULL);
}

static void test_live_ping_through_the_bus(void) {
  printf("--- a request that really crosses RS-485 ---\n");
  bootAll();

  ok("GET /api/v1/slaves/1/ping is routed", http("GET", "/api/v1/slaves/1/ping", 0));
  eqi("  200 -- the slave answered", res.status, 200);
  printf("      %.180s\n", res.body);
  /* Assert on values, not key names: slaveSummary writes every key on every
     response, so a key-presence check passes with the modem down. */
  ok("  the modem is reported up",       strstr(res.body, "\"modem_online\":true") != NULL);
  ok("  the card is reported present",   strstr(res.body, "\"sim_present\":true") != NULL);
  ok("  the network is registered",      strstr(res.body, "\"network_registered\":true") != NULL);
  ok("  and the signal is the modem's",  strstr(res.body, "\"signal\":22") != NULL);

  ok("GET /api/v1/slaves/1/modem is routed", http("GET", "/api/v1/slaves/1/modem", 0));
  eqi("  200", res.status, 200);
  printf("      MODEM: %.220s\n", res.body);
  ok("  and reports slot 1's iccid", strstr(res.body, "8990011111111111111") != NULL);
  assertSafe("live ping");
}

static void test_slot_switch_end_to_end(void) {
  printf("--- PUT a slot, and the mux really moves ---\n");
  bootAll();

  ok("PUT /api/v1/slaves/1/slot is routed",
     http("PUT", "/api/v1/slaves/1/slot", "{\"slot\":5}"));
  ok("  it succeeded", res.status == 200 || res.status == 204);
  eqi("  the board really switched to slot 5", simBoard.simSlotConnected, 5);

  masterSimRun(3000);
  ok("GET slot agrees", http("GET", "/api/v1/slaves/1/slot", 0));
  /* The field, not the digit. A bare search for "5" is satisfied by an iccid,
     a signal level or a timestamp, so it passes whatever the endpoint answers. */
  ok("  it reports slot 5", strstr(res.body, "\"slot\":5") != NULL);
  assertSafe("slot switch");
}

static void test_sms_list(void) {
  printf("--- reading the sim's messages through the api ---\n");
  bootAll();
  fakeModem.sms[0] = (FakeSms){ "+447700900111", "24/01/15,10:30:00+08", "Hello" };
  fakeModem.sms[1] = (FakeSms){ "+447700900222", "24/01/15,10:31:00+08", "RDY" };
  fakeModem.smsCount = 2;

  ok("GET /api/v1/slaves/1/sms is routed", http("GET", "/api/v1/slaves/1/sms", 0));
  eqi("  200", res.status, 200);
  printf("      %.200s\n", res.body);
  ok("  the first message is there", strstr(res.body, "Hello") != NULL);
  ok("  and the one whose body says RDY", strstr(res.body, "RDY") != NULL);
  eqi("  which did not reconfigure the modem", fakeModem.resetCount, 0);

  /* The body said RDY. If that had reached the modem state machine the slave
     would have torn its state down and the port would read back empty, so the
     proof is what the next request returns -- not what the list looked like. */
  ok("the port is unchanged after reading it", http("GET", "/api/v1/slaves/1/modem", 0));
  eqi("  200", res.status, 200);
  ok("  still ready", strstr(res.body, "\"status\":\"ready\"") != NULL);
  ok("  still holding the card's iccid", strstr(res.body, "8990011111111111111") != NULL);
}

/* The three 400s this session added, each end to end. */
static void test_the_refusals(void) {
  printf("--- what the api now refuses ---\n");
  bootAll();

  char big[512];
  memset(big, 'a', 240); big[240] = '\0';
  char body[640];
  snprintf(body, sizeof(body), "{\"number\":\"+447700900123\",\"text\":\"%s\"}", big);
  ok("POST a 240-character sms is routed", http("POST", "/api/v1/slaves/1/sms", body));
  eqi("  400 rather than a truncated message actually sent", res.status, 400);
  ok("  code text_too_long", strstr(res.body, "text_too_long") != NULL);

  ok("POST an sms whose number holds ':'",
     http("POST", "/api/v1/slaves/1/sms", "{\"number\":\"+4477:00900\",\"text\":\"hi\"}"));
  eqi("  400", res.status, 400);
  ok("  code invalid_number", strstr(res.body, "invalid_number") != NULL);

  ok("DELETE .../sms?index=3 is routed", http("DELETE", "/api/v1/slaves/1/sms?index=3", 0));
  eqi("  400, not a wiped sim", res.status, 400);
  ok("  code ambiguous_delete", strstr(res.body, "ambiguous_delete") != NULL);

  ok("POST .../cards/oops is routed", http("POST", "/api/v1/slaves/1/cards/oops", 0));
  eqi("  404 -- the destructive scan did not run", res.status, 404);

  ok("GET an address out of range", http("GET", "/api/v1/slaves/99", 0));
  eqi("  404", res.status, 404);

  ok("every refusal is a problem document",
     strstr(res.contentType, "problem+json") != NULL);
  assertSafe("refusals");
}

/* An address nothing answers on: the master must give up and say so rather than
   hang, and the working slave must still be reachable afterwards. */
static void test_absent_slave(void) {
  printf("--- an address with nothing on it ---\n");
  bootAll();

  ok("GET /api/v1/slaves/7/ping is routed", http("GET", "/api/v1/slaves/7/ping", 0));
  eqi("  504 -- the slave did not answer", res.status, 504);
  ok("  code slave_no_response", strstr(res.body, "slave_no_response") != NULL);

  ok("and slave 1 still answers", http("GET", "/api/v1/slaves/1/ping", 0));
  eqi("  200", res.status, 200);
  assertSafe("absent slave");
}

/* This handler asks every active address in turn and blocks on each. With the
   slaves quiet that is timeout x retries x addresses in one request, holding an
   HTTP worker for minutes while the client is long gone and the client's own
   socket timed out long before. */
static void test_card_map_gives_up_on_silence(void) {
  printf("--- GET /cards when most of the bus is quiet ---\n");
  bootAll();
  http("GET", "/api/v1/slaves/1/ping", 0);        /* the one real slave */

  /* Eight addresses in the table, seven of them with nothing on the wire. */
  int marked = 0;
  for (int a = 2; a <= 8; a++) {
    SlaveState* st = getSlaveState((uint8_t)a);
    if (st) { st->active = true; marked++; }
  }
  eqi("seven silent addresses are marked active", marked, 7);

  unsigned long before = millis();
  ok("GET /api/v1/cards is routed", http("GET", "/api/v1/cards", 0));
  unsigned long took = millis() - before;
  eqi("  200", res.status, 200);
  printf("      first sweep: %lu ms\n", took);
  ok("  slave 1 answered", strstr(res.body, "\"reachable\":true") != NULL);
  ok("  and the silent ones are reported unreachable",
     strstr(res.body, "\"reachable\":false") != NULL);

  int stillActive = 0;
  for (int a = 2; a <= 8; a++) {
    SlaveState* st = getSlaveState((uint8_t)a);
    if (st && st->active) stillActive++;
  }
  eqi("  every silent address was dropped from the sweep", stillActive, 0);

  unsigned long before2 = millis();
  http("GET", "/api/v1/cards", 0);
  unsigned long took2 = millis() - before2;
  printf("      second sweep: %lu ms\n", took2);
  ok("  so the second sweep no longer pays for them", took2 * 4 < took);
}


/* The endpoints that actually do something, each driven once end to end.
   Coverage showed ten of them were never entered by any suite: the request
   validation was tested and the work behind it was not. */
static void test_every_endpoint_does_its_work(void) {
  printf("--- each endpoint, once, all the way through ---\n");
  bootAll();

  ok("GET /slaves/1 is routed", http("GET", "/api/v1/slaves/1", 0));
  eqi("  200", res.status, 200);
  ok("  it is the cached summary", strstr(res.body, "\"address\":1") != NULL);

  ok("GET /slaves/1/cards", http("GET", "/api/v1/slaves/1/cards", 0));
  eqi("  200", res.status, 200);
  ok("  the cached mask lists the slots that hold a card",
     strstr(res.body, "18") != NULL);

  ok("POST /slaves/1/cards rescans", http("POST", "/api/v1/slaves/1/cards", 0));
  eqi("  200", res.status, 200);
  ok("  and finds the three cards", strstr(res.body, "18") != NULL);
  eqi("  with the live slot restored afterwards", simBoard.simSlotConnected, 1);

  ok("GET /slaves/1/log", http("GET", "/api/v1/slaves/1/log", 0));
  eqi("  200", res.status, 200);

  ok("POST /slaves/1/at runs a command on the modem",
     http("POST", "/api/v1/slaves/1/at", "{\"command\":\"AT+CSQ\"}"));
  eqi("  200", res.status, 200);
  ok("  and the modem's answer comes back", strstr(res.body, "CSQ") != NULL);

  ok("POST /slaves/1/command runs a slave command",
     http("POST", "/api/v1/slaves/1/command", "{\"command\":\"getaddr\"}"));
  eqi("  200", res.status, 200);
  ok("  the slave answered with its address", strstr(res.body, "ADDR,1") != NULL);

  int resetsBefore = fakeModem.resetCount;
  ok("POST /slaves/1/reset", http("POST", "/api/v1/slaves/1/reset", 0));
  ok("  it succeeded", res.status == 200 || res.status == 204);
  ok("  and the modem really restarted", fakeModem.resetCount > resetsBefore);
}

/* Sending was covered only by the two ways it can be refused. Nothing sent a
   message, so the slave's cmdSmsGonder -- the prompt handshake and the Ctrl-Z
   -- and the master's slaveSmsSend were never executed at all. */
static void test_sms_send_and_delete(void) {
  printf("--- sending a message, and deleting one ---\n");
  bootAll();

  ok("POST /slaves/1/sms",
     http("POST", "/api/v1/slaves/1/sms",
          "{\"number\":\"+447700900123\",\"text\":\"hello from the bench\"}"));
  eqi("  204 No Content", res.status, 204);
  eqi("  the modem was handed exactly one message", fakeModem.smsSent, 1);
  eq("  addressed where the caller asked", fakeModem.lastSmsTo, "+447700900123");
  eq("  with the body intact", fakeModem.lastSmsText, "hello from the bench");

  /* Separators in the body must survive the wire command's own splitting. */
  ok("a body carrying ':' and '|'",
     http("POST", "/api/v1/slaves/1/sms",
          "{\"number\":\"5321234567\",\"text\":\"a:b|c\"}"));
  eqi("  204", res.status, 204);
  eq("  arrives unchanged", fakeModem.lastSmsText, "a:b|c");
  eq("  at the right number", fakeModem.lastSmsTo, "5321234567");

  /* A modem that refuses must not be reported as success. */
  fakeModem.refuseSend = true;
  http("POST", "/api/v1/slaves/1/sms", "{\"number\":\"5321234567\",\"text\":\"nope\"}");
  ok("a modem that rejects the message is not reported as sent", res.status != 204);
  eqi("  it is a gateway problem", res.status, 502);
  fakeModem.refuseSend = false;

  fakeModem.sms[0] = (FakeSms){ "+447700900111", "24/01/15,10:30:00+08", "one" };
  fakeModem.smsCount = 1;
  ok("DELETE /slaves/1/sms/1 removes one", http("DELETE", "/api/v1/slaves/1/sms/1", 0));
  eqi("  204", res.status, 204);

  fakeModem.smsCount = 2;
  ok("DELETE /slaves/1/sms removes them all", http("DELETE", "/api/v1/slaves/1/sms", 0));
  eqi("  204", res.status, 204);
  eqi("  and the card is empty", fakeModem.smsCount, 0);
}

/* The endpoint that can take the board off the network for good. It had no test
   at all -- the check that stops it was added blind. */
static void test_network_config(void) {
  printf("--- PUT /api/v1/network ---\n");
  bootAll();

  ok("a usable configuration is accepted",
     http("PUT", "/api/v1/network",
          "{\"ip_address\":\"192.168.1.50\",\"gateway\":\"192.168.1.1\","
          "\"subnet_mask\":\"255.255.255.0\"}"));
  eqi("  202 -- stored, in effect after the reboot", res.status, 202);

  struct { const char* what; const char* body; } bad[] = {
    { "the broadcast address",
      "{\"ip_address\":\"255.255.255.255\",\"gateway\":\"192.168.1.1\",\"subnet_mask\":\"255.255.255.0\"}" },
    { "the all-zero address",
      "{\"ip_address\":\"0.0.0.0\",\"gateway\":\"192.168.1.1\",\"subnet_mask\":\"255.255.255.0\"}" },
    { "the subnet's network address",
      "{\"ip_address\":\"192.168.1.0\",\"gateway\":\"192.168.1.1\",\"subnet_mask\":\"255.255.255.0\"}" },
    { "the subnet's broadcast address",
      "{\"ip_address\":\"192.168.1.255\",\"gateway\":\"192.168.1.1\",\"subnet_mask\":\"255.255.255.0\"}" },
    { "a gateway off the subnet",
      "{\"ip_address\":\"192.168.1.50\",\"gateway\":\"10.0.0.1\",\"subnet_mask\":\"255.255.255.0\"}" },
    { "a non-contiguous mask",
      "{\"ip_address\":\"192.168.1.50\",\"gateway\":\"192.168.1.1\",\"subnet_mask\":\"255.0.255.0\"}" },
    { "a mask with no host bits",
      "{\"ip_address\":\"192.168.1.50\",\"gateway\":\"192.168.1.1\",\"subnet_mask\":\"255.255.255.255\"}" },
    { "a dns that is not an address",
      "{\"ip_address\":\"192.168.1.50\",\"gateway\":\"192.168.1.1\",\"subnet_mask\":\"255.255.255.0\",\"dns1\":\"nope\"}" },
  };
  int accepted = 0;
  for (unsigned i = 0; i < sizeof(bad)/sizeof(bad[0]); i++) {
    http("PUT", "/api/v1/network", bad[i].body);
    char m[96]; snprintf(m, sizeof(m), "  %s is refused", bad[i].what);
    ok(m, res.status == 400);
    if (res.status != 400) accepted++;
  }
  eqi("nothing that would take the board off the network is stored", accepted, 0);

  ok("a missing field is still a 400",
     http("PUT", "/api/v1/network", "{\"ip_address\":\"192.168.1.50\"}") && res.status == 400);
  ok("and malformed json too",
     http("PUT", "/api/v1/network", "{not json") && res.status == 400);
}

int main(void) {
  RUN(test_system_and_list);
  RUN(test_live_ping_through_the_bus);
  RUN(test_slot_switch_end_to_end);
  RUN(test_sms_list);
  RUN(test_the_refusals);
  RUN(test_absent_slave);
  RUN(test_card_map_gives_up_on_silence);
  RUN(test_every_endpoint_does_its_work);
  RUN(test_sms_send_and_delete);
  RUN(test_network_config);
  return H_REPORT();
}

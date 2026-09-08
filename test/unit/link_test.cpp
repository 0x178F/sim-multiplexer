/* One master<->slave frame exchange on the host: the real
 * firmware/slave/src/slave_link.cpp against the same protoBuildFrame and
 * protoParseFrame the master calls, so neither side can change alone.
 *
 * Each case pins a failure this tree has produced: a stale seq accepted, a
 * retry replayed as a new command, the longest legal command not surviving the
 * wire, a truncated frame accepted. */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "protocol.h"
#include "../../firmware/slave/src/slave_link.h"
#include "../harness.h"

/* The slave, with cmd() stubbed: the link decides what runs, this counts it. */
typedef struct {
  SlaveLink link;
  int       executions;
  char      lastCmd[MAX_CMD_LEN];
  char      reply[FRAME_BUF_SIZE * 2];  /* big enough to hold one that will NOT fit a frame */
} Slave;

static void slaveInit(Slave* s, uint8_t addr) {
  slaveLinkInit(&s->link, addr);
  s->executions = 0;
  s->lastCmd[0] = '\0';
  snprintf(s->reply, sizeof(s->reply), "OK");
}

/* Feeds wire bytes one at a time, exactly as loop() does, and returns the wire
   the slave answered with (0 when it said nothing). */
static int slaveFeed(Slave* s, const uint8_t* wire, int wireLen,
                     uint8_t* out, size_t outSize, unsigned long now) {
  int replied = 0;
  for (int i = 0; i < wireLen; i++) {
    char payload[MAX_CMD_LEN];
    SlaveLinkEvent ev = slaveLinkPush(&s->link, wire[i], now, payload, sizeof(payload));
    if (ev == SLAVE_LINK_REPLAY) {
      replied = slaveLinkReplayFrame(&s->link, out, outSize);
    } else if (ev == SLAVE_LINK_COMMAND) {
      s->executions++;
      snprintf(s->lastCmd, sizeof(s->lastCmd), "%s", payload);
      replied = slaveLinkReply(&s->link, s->reply, out, outSize);
    }
  }
  return replied;
}

/* Master side: frame a command onto the wire. */
static int masterSend(uint8_t* wire, size_t wireSize, uint8_t addr, uint8_t seq,
                      const char* data) {
  char inner[CMD_FRAME_BUF_SIZE];
  int n = protoBuildFrame(inner, sizeof(inner), addr, seq, data);
  if (n < 0) return -1;
  uint8_t enc[COBS_ENCODE_BUF_SIZE];
  size_t e = cobsEncode((const uint8_t*)inner, (size_t)n, enc);
  if (e + 1 > wireSize) return -1;
  memcpy(wire, enc, e);
  wire[e] = COBS_DELIMITER;
  return (int)e + 1;
}

/* Master side: does this wire carry the answer we are waiting for? */
static int masterAccepts(const uint8_t* wire, int wireLen, uint8_t wantAddr,
                         uint8_t wantSeq, char* dataOut, size_t dataOutSize) {
  if (wireLen <= 1) return 0;
  char decoded[FRAME_BUF_SIZE];
  size_t d = cobsDecode(wire, (size_t)wireLen - 1, (uint8_t*)decoded, sizeof(decoded) - 1);
  if (d == 0) return 0;
  uint8_t addr, seq;
  if (!protoParseFrame(decoded, d, &addr, &seq, dataOut, dataOutSize)) return 0;
  return addr == wantAddr && seq == wantSeq;
}

static void test_normal_roundtrip(void) {
  printf("--- normal round trip ---\n");
  Slave s; slaveInit(&s, 3);
  uint8_t cmd[CMD_COBS_BUF_SIZE + 8], rsp[COBS_ENCODE_BUF_SIZE + 1];
  char data[RESPONSE_BUF_SIZE];

  int n = masterSend(cmd, sizeof(cmd), 3, 7, "ping");
  ok("master builds the frame", n > 0);
  int r = slaveFeed(&s, cmd, n, rsp, sizeof(rsp), 1000);
  ok("slave answers", r > 0);
  ok("master accepts addr 3 seq 7", masterAccepts(rsp, r, 3, 7, data, sizeof(data)));
  eq("payload is intact", data, "OK");
  ok("command ran exactly once", s.executions == 1);
  eq("  and the slave saw the command text", s.lastCmd, "ping");
}

static void test_stale_sequence(void) {
  printf("--- stale sequence must be rejected (M1) ---\n");
  Slave s; slaveInit(&s, 3);
  uint8_t cmd[CMD_COBS_BUF_SIZE + 8], rsp[COBS_ENCODE_BUF_SIZE + 1];
  char data[RESPONSE_BUF_SIZE];

  int n = masterSend(cmd, sizeof(cmd), 3, 7, "setslot:3");
  int r = slaveFeed(&s, cmd, n, rsp, sizeof(rsp), 1000);
  ok("rejected when the master is waiting on seq 8",
     !masterAccepts(rsp, r, 3, 8, data, sizeof(data)));
  ok("still accepted for seq 7", masterAccepts(rsp, r, 3, 7, data, sizeof(data)));
  ok("wrong address rejected", !masterAccepts(rsp, r, 4, 7, data, sizeof(data)));
}

static void test_retry_is_replayed(void) {
  printf("--- retry reuses the sequence and is replayed, not re-run ---\n");
  Slave s; slaveInit(&s, 1);
  uint8_t cmd[CMD_COBS_BUF_SIZE + 8], rsp[COBS_ENCODE_BUF_SIZE + 1];
  char data[RESPONSE_BUF_SIZE];

  int n = masterSend(cmd, sizeof(cmd), 1, 42, "reset");
  slaveFeed(&s, cmd, n, rsp, sizeof(rsp), 1000);
  ok("first attempt runs the command", s.executions == 1);

  int r = slaveFeed(&s, cmd, n, rsp, sizeof(rsp), 1100);
  ok("retry replays the cached answer", s.executions == 1);
  ok("  and the master still accepts it", masterAccepts(rsp, r, 1, 42, data, sizeof(data)));
  eq("  byte for byte the same payload", data, "OK");

  n = masterSend(cmd, sizeof(cmd), 1, 42, "ping");
  slaveFeed(&s, cmd, n, rsp, sizeof(rsp), 1200);
  ok("same seq with a different command still runs", s.executions == 2);
}

/* The replay cache is what stops a lost ack turning into a second slot move or
   a second delete, so the cached bytes must not be rebuilt from live state. */
static void test_replay_is_the_same_bytes(void) {
  printf("--- a replay is the original answer, not a fresh one ---\n");
  Slave s; slaveInit(&s, 5);
  uint8_t cmd[CMD_COBS_BUF_SIZE + 8], first[COBS_ENCODE_BUF_SIZE + 1], again[COBS_ENCODE_BUF_SIZE + 1];

  int n = masterSend(cmd, sizeof(cmd), 5, 9, "getslot");
  snprintf(s.reply, sizeof(s.reply), "SLOT,4");
  int a = slaveFeed(&s, cmd, n, first, sizeof(first), 1000);

  /* The slave's state moves on; a replay must ignore that. */
  snprintf(s.reply, sizeof(s.reply), "SLOT,7");
  int b = slaveFeed(&s, cmd, n, again, sizeof(again), 1100);

  ok("the command did not run again", s.executions == 1);
  eqi("  the replay is the same length", b, a);
  ok("  and the same bytes", a > 0 && memcmp(first, again, (size_t)a) == 0);
}

/* The slave's own address check. The master rejecting a stray reply is a
   different rule and was the only one tested: nothing fed the slave a frame
   meant for another board. */
static void test_frame_for_another_slave(void) {
  printf("--- a frame addressed elsewhere is ignored ---\n");
  Slave s; slaveInit(&s, 3);
  uint8_t cmd[CMD_COBS_BUF_SIZE + 8], rsp[COBS_ENCODE_BUF_SIZE + 1];

  int n = masterSend(cmd, sizeof(cmd), 4, 7, "reset");
  eqi("slave 3 says nothing to a frame for slave 4",
      slaveFeed(&s, cmd, n, rsp, sizeof(rsp), 1000), 0);
  ok("  and does not run the command", s.executions == 0);
  ok("  the buffer is still consumed", s.link.len == 0);

  int silent = 0;
  for (int a = 1; a <= PROTO_MAX_ADDR; a++) {
    if (a == 3) continue;
    Slave t; slaveInit(&t, 3);
    n = masterSend(cmd, sizeof(cmd), (uint8_t)a, 7, "reset");
    if (slaveFeed(&t, cmd, n, rsp, sizeof(rsp), 1000) != 0 || t.executions != 0) silent++;
  }
  ok("no other address in the range gets an answer", silent == 0);

  n = masterSend(cmd, sizeof(cmd), 3, 7, "ping");
  ok("its own address still works", slaveFeed(&s, cmd, n, rsp, sizeof(rsp), 1000) > 0);
  ok("  and runs the command", s.executions == 1);
}

/* "setaddr" changes the address before the reply is framed. The answer has to
   carry the address the request arrived on, or the master -- still listening to
   the old one -- drops it and burns its retries on a command that already ran. */
static void test_reply_carries_the_arrival_address(void) {
  printf("--- the answer goes back to the address it came from ---\n");
  Slave s; slaveInit(&s, 1);
  uint8_t cmd[CMD_COBS_BUF_SIZE + 8], rsp[COBS_ENCODE_BUF_SIZE + 1];
  char data[RESPONSE_BUF_SIZE];

  slaveLinkAddressChanged(&s.link, 7, 1000);

  int n = masterSend(cmd, sizeof(cmd), 1, 5, "setaddr:7");
  int r = slaveFeed(&s, cmd, n, rsp, sizeof(rsp), 1000);
  ok("the frame on the old address is still accepted", r > 0);
  ok("  and the answer is framed from the OLD address",
     masterAccepts(rsp, r, 1, 5, data, sizeof(data)));
  ok("  not from the new one", !masterAccepts(rsp, r, 7, 5, data, sizeof(data)));

  Slave t; slaveInit(&t, 1);
  slaveLinkAddressChanged(&t.link, 7, 1000);
  n = masterSend(cmd, sizeof(cmd), 7, 6, "ping");
  r = slaveFeed(&t, cmd, n, rsp, sizeof(rsp), 1100);
  ok("a frame on the new address is answered from the new one",
     masterAccepts(rsp, r, 7, 6, data, sizeof(data)));
}

static void test_longest_command(void) {
  printf("--- longest legal command survives the wire (X1) ---\n");
  Slave s; slaveInit(&s, PROTO_MAX_ADDR);
  uint8_t cmd[CMD_COBS_BUF_SIZE + 8], rsp[COBS_ENCODE_BUF_SIZE + 1];

  char body[MAX_CMD_LEN];
  int pre = snprintf(body, sizeof(body), "@%d:%d:", PROTO_MAX_ADDR, 255);
  size_t room = CMD_FRAME_BUF_SIZE - 5 - 1;
  size_t bodyMax = (room > sizeof(body) - 1 ? sizeof(body) - 1 : room) - (size_t)pre;
  memset(body, 'Z', bodyMax); body[bodyMax] = '\0';

  int n = masterSend(cmd, sizeof(cmd), PROTO_MAX_ADDR, 255, body);
  ok("it fits the wire", n > 0);
  ok("slave accepts it whole", slaveFeed(&s, cmd, n, rsp, sizeof(rsp), 1000) > 0);
  eq("body arrives unchanged", s.lastCmd, body);
}

static void test_overlong_refused(void) {
  printf("--- over-long command is refused, never truncated ---\n");
  char huge[CMD_FRAME_BUF_SIZE * 2];
  memset(huge, 'Q', sizeof(huge) - 1); huge[sizeof(huge) - 1] = '\0';
  char inner[CMD_FRAME_BUF_SIZE];
  ok("protoBuildFrame returns -1", protoBuildFrame(inner, sizeof(inner), 1, 0, huge) < 0);
}

/* A response the frame cannot hold must still produce an answer: a silent drop
   costs the master its full retry budget on a command that already ran. */
static void test_overlong_response(void) {
  printf("--- an over-long response becomes an error, not silence ---\n");
  Slave s; slaveInit(&s, 2);
  uint8_t cmd[CMD_COBS_BUF_SIZE + 8], rsp[COBS_ENCODE_BUF_SIZE + 1];
  char data[RESPONSE_BUF_SIZE];

  char big[FRAME_BUF_SIZE * 2];
  memset(big, 'R', sizeof(big) - 1); big[sizeof(big) - 1] = '\0';
  snprintf(s.reply, sizeof(s.reply), "%s", big);

  int n = masterSend(cmd, sizeof(cmd), 2, 3, "getlog");
  int r = slaveFeed(&s, cmd, n, rsp, sizeof(rsp), 1000);
  ok("the slave still answers", r > 0);
  ok("  and the master accepts the frame", masterAccepts(rsp, r, 2, 3, data, sizeof(data)));
  eq("  with the error in place of the payload", data, "ERR,too_long");
}

static void test_truncated_rejected(void) {
  printf("--- a frame cut short must not be accepted ---\n");
  char inner[CMD_FRAME_BUF_SIZE], data[RESPONSE_BUF_SIZE];
  int n = protoBuildFrame(inner, sizeof(inner), 2, 5, "getPortStatus");
  int rejected = 1;
  for (int cut = 1; cut <= 6; cut++) {
    char t[CMD_FRAME_BUF_SIZE];
    memset(t, 0, sizeof(t));
    memcpy(t, inner, (size_t)(n - cut));
    if (protoParseFrame(t, (size_t)(n - cut), NULL, NULL, data, sizeof(data)))
      rejected = 0;
  }
  ok("every truncation from 1 to 6 bytes is rejected", rejected);

  /* And through the link, byte by byte: a frame whose delimiter never arrives
     must leave the slave silent and the buffer holding it. */
  Slave s; slaveInit(&s, 2);
  uint8_t cmd[CMD_COBS_BUF_SIZE + 8], rsp[COBS_ENCODE_BUF_SIZE + 1];
  int w = masterSend(cmd, sizeof(cmd), 2, 5, "ping");
  ok("no answer before the delimiter arrives",
     slaveFeed(&s, cmd, w - 1, rsp, sizeof(rsp), 1000) == 0);
  ok("  the bytes are still held", s.link.len == w - 1);
  ok("  and the answer comes with it", slaveFeed(&s, cmd + w - 1, 1, rsp, sizeof(rsp), 1000) > 0);
  ok("  leaving the buffer empty", s.link.len == 0);
}

static void test_payload_corruption(void) {
  printf("--- single-bit corruption in the payload ---\n");
  Slave s; slaveInit(&s, 1);
  uint8_t rsp[COBS_ENCODE_BUF_SIZE + 1];
  int total = 0;

  for (int it = 0; it < 20000; it++) {
    char inner[CMD_FRAME_BUF_SIZE];
    int n = protoBuildFrame(inner, sizeof(inner), 1, (uint8_t)(it % 256), "PORT,1,ready,22");
    int payloadBits = (n - 5) * 8;
    inner[it % payloadBits / 8] ^= (char)(1 << (it % 8));

    uint8_t enc[COBS_ENCODE_BUF_SIZE], wire[COBS_ENCODE_BUF_SIZE + 1];
    size_t e = cobsEncode((const uint8_t*)inner, (size_t)n, enc);
    memcpy(wire, enc, e); wire[e] = COBS_DELIMITER;

    slaveFeed(&s, wire, (int)e + 1, rsp, sizeof(rsp), 1000);
    total++;
  }
  printf("  %d corrupted frames fed to the slave\n", total);
  ok("not one of them was executed as a command", s.executions == 0);
}

static void test_fuzz(void) {
  printf("--- fuzz: never crash, never overrun ---\n");
  Slave s; slaveInit(&s, 3);
  struct { uint8_t rsp[COBS_ENCODE_BUF_SIZE + 1]; uint8_t canary[16]; } g;
  memset(&g, 0x7E, sizeof(g));

  unsigned seed = 12345;
  for (int it = 0; it < 300000; it++) {
    seed = seed * 1103515245u + 12345u;
    uint8_t b = (uint8_t)((seed >> 16) & 0xFF);
    char payload[MAX_CMD_LEN];
    SlaveLinkEvent ev = slaveLinkPush(&s.link, b, (unsigned long)it, payload, sizeof(payload));
    if (ev == SLAVE_LINK_COMMAND) slaveLinkReply(&s.link, "OK", g.rsp, sizeof(g.rsp));
    if (ev == SLAVE_LINK_REPLAY)  slaveLinkReplayFrame(&s.link, g.rsp, sizeof(g.rsp));
  }
  printf("  300000 random bytes, accepted by chance: %d\n", s.executions);
  int intact = 1;
  for (int i = 0; i < 16; i++) if (g.canary[i] != 0x7E) intact = 0;
  ok("nothing written past the caller's buffer", intact);
  ok("the receive buffer stayed in bounds",
     s.link.len >= 0 && s.link.len < (int)sizeof(s.link.buf));
}

int main(void) {
  RUN(test_normal_roundtrip);
  RUN(test_stale_sequence);
  RUN(test_retry_is_replayed);
  RUN(test_replay_is_the_same_bytes);
  RUN(test_frame_for_another_slave);
  RUN(test_reply_carries_the_arrival_address);
  RUN(test_longest_command);
  RUN(test_overlong_refused);
  RUN(test_overlong_response);
  RUN(test_truncated_rejected);
  RUN(test_payload_corruption);
  RUN(test_fuzz);
  return H_REPORT();
}

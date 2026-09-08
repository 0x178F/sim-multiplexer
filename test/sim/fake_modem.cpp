#include "fake_modem.h"
#include <Arduino.h>
#include "sim_board.h"
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

extern HardwareSerial gsm;      /* defined by the slave firmware */

FakeModem fakeModem;

static char lineBuf[512];
static int  lineLen = 0;

/* Between the "> " prompt and the Ctrl-Z the module is taking a message body,
   not commands: it has no newline at the end, so the line splitter would never
   see it. */
static bool awaitingBody = false;
static char bodyBuf[192];
static int  bodyLen = 0;

static void say(const char* s) { gsm.simFeed(s, strlen(s)); }

static void sayf(const char* fmt, ...) {
  char b[512];
  va_list ap; va_start(ap, fmt);
  vsnprintf(b, sizeof(b), fmt, ap);
  va_end(ap);
  say(b);
}

static const char* slotOr(const char* const* table, const char* dflt) {
  int s = simBoard.simSlotConnected;
  if (s < 1 || s > 32 || !table[s]) return dflt;
  return table[s];
}

void fakeModemInit(void) {
  memset(&fakeModem, 0, sizeof(fakeModem));
  fakeModem.poweredOn = true;
  fakeModem.echo      = true;      /* power-on default */
  fakeModem.cregMode  = 0;
  fakeModem.cregStat  = 1;
  fakeModem.rssi      = 22;
  fakeModem.simPresent = true;
  fakeModem.op        = "TestNet";
  fakeModem.imei      = "358901234567890";
  lineLen = 0;
  awaitingBody = false;
  bodyLen = 0;
}

void fakeModemReset(void) {
  bool loseRdyFlag = fakeModem.loseRdy;
  bool sim = fakeModem.simPresent;
  int  stat = fakeModem.cregStat;
  const char* op = fakeModem.op;
  const char* imei = fakeModem.imei;
  FakeSms sms[FM_MAX_SMS]; memcpy(sms, fakeModem.sms, sizeof(sms));
  int smsCount = fakeModem.smsCount;
  const char* ic[33]; memcpy(ic, fakeModem.iccid, sizeof(ic));
  const char* im[33]; memcpy(im, fakeModem.imsi, sizeof(im));
  const char* ph[33]; memcpy(ph, fakeModem.phone, sizeof(ph));
  int resets = fakeModem.resetCount;

  fakeModemInit();
  fakeModem.simPresent = sim;
  fakeModem.cregStat = stat;
  fakeModem.op = op;
  fakeModem.imei = imei;
  memcpy(fakeModem.sms, sms, sizeof(sms));
  fakeModem.smsCount = smsCount;
  memcpy(fakeModem.iccid, ic, sizeof(ic));
  memcpy(fakeModem.imsi, im, sizeof(im));
  memcpy(fakeModem.phone, ph, sizeof(ph));
  fakeModem.resetCount = resets + 1;

  /* A real module announces itself a couple of seconds after coming back, and
     the firmware normally catches that from loop()'s own reader. loseRdy stages
     the case where it does not arrive at all -- line noise, or an at() flushing
     the port at exactly the wrong moment -- which is the only thing the CREG
     probe is there for. */
  if (!loseRdyFlag) say("\r\nRDY\r\n");
}

static void handleLine(const char* cmd) {
  fakeModem.commandsSeen++;
  if (fakeModem.echo) sayf("%s\r\n", cmd);

  if (strcmp(cmd, "AT") == 0)                       { say("\r\nOK\r\n"); return; }
  if (strcmp(cmd, "ATE0") == 0)                     { fakeModem.echo = false; say("\r\nOK\r\n"); return; }
  if (strncmp(cmd, "AT+IPR=", 7) == 0)              { say("\r\nOK\r\n"); return; }
  if (strcmp(cmd, "AT&W") == 0)                     { say("\r\nOK\r\n"); return; }
  if (strncmp(cmd, "AT+CNMI=", 8) == 0)             { say("\r\nOK\r\n"); return; }
  if (strncmp(cmd, "AT+CMER=", 8) == 0)             { say("\r\nOK\r\n"); return; }
  if (strncmp(cmd, "AT+CMGF=", 8) == 0)             { say("\r\nOK\r\n"); return; }
  if (strncmp(cmd, "AT+CMGD=", 8) == 0)             { fakeModem.smsCount = 0; say("\r\nOK\r\n"); return; }
  if (strncmp(cmd, "AT+CFUN=", 8) == 0) {
    say("\r\nOK\r\n");
    /* CFUN=1,1 is a module reset, not a mode change: everything set after the
       last power-on is gone and the module announces itself again. Answering it
       with a bare OK made the reset endpoint look like it worked when nothing
       had happened. */
    if (strcmp(cmd, "AT+CFUN=1,1") == 0) fakeModemReset();
    return;
  }
  if (strcmp(cmd, "AT+COPS=0") == 0)                { say("\r\nOK\r\n"); return; }

  if (strncmp(cmd, "AT+CREG=", 8) == 0) {
    fakeModem.cregMode = atoi(cmd + 8);
    say("\r\nOK\r\n");
    return;
  }
  if (strcmp(cmd, "AT+CREG?") == 0) {
    sayf("\r\n+CREG: %d,%d\r\n\r\nOK\r\n", fakeModem.cregMode, fakeModem.cregStat);
    return;
  }
  if (strcmp(cmd, "AT+CSQ") == 0) {
    sayf("\r\n+CSQ: %d,0\r\n\r\nOK\r\n", fakeModem.rssi);
    return;
  }
  if (strcmp(cmd, "AT+COPS?") == 0) {
    sayf("\r\n+COPS: 0,0,\"%s\"\r\n\r\nOK\r\n", fakeModem.op);
    return;
  }
  if (strcmp(cmd, "AT+CPIN?") == 0) {
    if (!fakeModem.simPresent)      say("\r\n+CPIN: NOT INSERTED\r\n\r\nERROR\r\n");
    else if (fakeModem.simLocked)   say("\r\n+CPIN: SIM PIN\r\n\r\nOK\r\n");
    else                            say("\r\n+CPIN: READY\r\n\r\nOK\r\n");
    return;
  }
  if (strcmp(cmd, "AT+GSN") == 0)  { sayf("\r\n%s\r\n\r\nOK\r\n", fakeModem.imei); return; }
  if (strcmp(cmd, "AT+CCID") == 0) {
    if (!fakeModem.simPresent) { say("\r\nERROR\r\n"); return; }
    sayf("\r\n%s\r\n\r\nOK\r\n", slotOr(fakeModem.iccid, "8990011234567890123"));
    return;
  }
  if (strcmp(cmd, "AT+CIMI") == 0) {
    if (!fakeModem.simPresent) { say("\r\nERROR\r\n"); return; }
    sayf("\r\n%s\r\n\r\nOK\r\n", slotOr(fakeModem.imsi, "286011234567890"));
    return;
  }
  if (strncmp(cmd, "AT+CUSD=", 8) == 0) {
    if (cmd[8] == '0') { say("\r\nOK\r\n"); return; }
    sayf("\r\nOK\r\n\r\n+CUSD: 0,\"Numaraniz %s\",15\r\n",
         slotOr(fakeModem.phone, "5321234567"));
    return;
  }
  if (strncmp(cmd, "AT+CMGL", 7) == 0) {
    say("\r\n");
    for (int i = 0; i < fakeModem.smsCount && i < FM_MAX_SMS; i++) {
      sayf("+CMGL: %d,\"REC READ\",\"%s\",,\"%s\"\r\n%s\r\n",
           i + 1, fakeModem.sms[i].from, fakeModem.sms[i].date, fakeModem.sms[i].text);
    }
    /* Pulled mid-reply. The notice lands INSIDE the response, which is the only
       place it is lost: at() reads it with foreignPayload set so the state
       machine never sees it, and the next command flushes the port, so loop()'s
       own reader -- which does catch anything left after the terminator -- never
       gets a look at it. */
    if (fakeModem.ejectDuringCmgl) {
      fakeModem.ejectDuringCmgl = false;
      fakeModem.simPresent = false;
      fakeModem.smsCount = 0;
      say("+CPIN: NOT INSERTED\r\n");
    }
    say("\r\nOK\r\n");
    /* The reset announces itself after the terminator, so loop()'s reader still
       has a chance at it -- that is the case test_reset_announced covers. */
    if (fakeModem.resetAfterCmgl) { fakeModem.resetAfterCmgl = false; fakeModemReset(); }
    return;
  }
  if (strncmp(cmd, "AT+CMGS=", 8) == 0) {
    const char* q = strchr(cmd + 8, '"');
    int n = 0;
    if (q) { q++; while (*q && *q != '"' && n < (int)sizeof(fakeModem.lastSmsTo) - 1)
               fakeModem.lastSmsTo[n++] = *q++; }
    fakeModem.lastSmsTo[n] = '\0';
    awaitingBody = true; bodyLen = 0;
    say("\r\n> ");
    return;
  }

  say("\r\nERROR\r\n");
}

void fakeModemTick(void) {
  char chunk[1024];
  size_t n = gsm.simTakeTx(chunk, sizeof(chunk));
  for (size_t i = 0; i < n; i++) {
    char c = chunk[i];

    if (awaitingBody) {
      if (c == 26) {                       /* Ctrl-Z ends the body */
        bodyBuf[bodyLen] = '\0';
        snprintf(fakeModem.lastSmsText, sizeof(fakeModem.lastSmsText), "%s", bodyBuf);
        awaitingBody = false; bodyLen = 0;
        if (fakeModem.refuseSend) { say("\r\nERROR\r\n"); }
        else { fakeModem.smsSent++; sayf("\r\n+CMGS: %d\r\n\r\nOK\r\n", fakeModem.smsSent); }
      } else if (bodyLen < (int)sizeof(bodyBuf) - 1) {
        bodyBuf[bodyLen++] = c;
      }
      continue;
    }

    if (c == '\n') {
      lineBuf[lineLen] = '\0';
      while (lineLen > 0 && (lineBuf[lineLen - 1] == '\r' || lineBuf[lineLen - 1] == ' '))
        lineBuf[--lineLen] = '\0';
      if (lineLen > 0 && fakeModem.poweredOn) handleLine(lineBuf);
      lineLen = 0;
    } else if (c != '\r' && lineLen < (int)sizeof(lineBuf) - 1) {
      lineBuf[lineLen++] = c;
    }
  }
}

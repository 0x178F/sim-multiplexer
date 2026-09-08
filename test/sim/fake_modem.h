#pragma once
/* A SIM800C that answers AT commands, as far as this firmware asks.
 *
 * It carries the state a reset destroys -- the +CREG URC mode above all -- so
 * the case the firmware now has to survive can actually be staged: reset the
 * modem while the slave is reading an SMS list, when at() is deliberately not
 * feeding lines to the modem state machine, and see whether the slave notices
 * and reconfigures.
 */

#include <stdbool.h>

#define FM_MAX_SMS 8

typedef struct {
  const char* from;
  const char* date;
  const char* text;
} FakeSms;

typedef struct {
  bool  poweredOn;
  bool  echo;          /* ATE0 clears it; a reset brings it back */
  int   cregMode;      /* 0 at power-on, 1 after AT+CREG=1 */
  int   cregStat;      /* 1 = registered */
  int   rssi;
  bool  simPresent;
  bool  simLocked;
  const char* op;

  const char* imei;
  /* Per slot, so switching slots really changes what the modem reports. */
  const char* iccid[33];
  const char* imsi[33];
  const char* phone[33];

  FakeSms sms[FM_MAX_SMS];
  int     smsCount;

  bool resetAfterCmgl;   /* stage a reset inside the window at() stops scanning */
  bool loseRdy;          /* the reset announces nothing at all */
  bool ejectDuringCmgl;  /* the card leaves inside the sms read */
  char lastSmsTo[24];    /* what AT+CMGS= was given */
  char lastSmsText[192]; /* what followed the ">" prompt, up to the Ctrl-Z */
  int  smsSent;
  bool refuseSend;       /* answer ERROR instead of accepting the body */

  int  commandsSeen;
  int  resetCount;
} FakeModem;

extern FakeModem fakeModem;

void fakeModemInit(void);

/* Drains what the firmware wrote and answers it. Called from the clock hook so
   the modem keeps working while the firmware sits in delay(). */
void fakeModemTick(void);

/* A power-on reset: everything set after the module booted is gone, and RDY
   goes out on the line whether or not anyone is listening. */
void fakeModemReset(void);

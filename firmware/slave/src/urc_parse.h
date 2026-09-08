#pragma once
/* Classifies one line of the modem stream.
 *
 * Pure string work, split out of onURC so it can be tested on the host. These
 * strings are ordinary text: "RDY" is three characters anybody can put in an
 * SMS. Feed an AT+CMGL dump through here -- message bodies included -- and a
 * message whose body is the single line "RDY" resets the modem state on every
 * read, forever, because the message stays on the SIM.
 *
 * The classifier cannot tell where a line came from; only the caller knows
 * whether it is reading a command's payload. That is why at() takes
 * foreignPayload.
 */

#include <stdbool.h>

typedef enum {
  URC_NONE = 0,
  URC_RDY,
  URC_POWER_DOWN,
  URC_CPIN_READY,
  URC_CPIN_NOT_READY,
  URC_CPIN_LOCKED,
  URC_CREG,
  URC_CSQ,
  URC_COPS,
  URC_CIEV_OPERATOR
} UrcKind;

UrcKind urcClassify(const char* line);

/* Registration state digit from a "+CREG:" line, or -1 when there is none.
   1 and 5 mean registered (home and roaming). */
int urcCregStat(const char* line);

/* The URC mode <n> from a "+CREG: <n>,<stat>" reply, or -1 when the line does
   not carry one. initModem sets it to 1; a modem that reset comes back with 0.

   This is how a reset is noticed at all. RDY says so too, but at() stops
   feeding lines to the state machine while it reads a command's payload -- an
   sms body must not be able to drive the modem -- so a reset inside that window
   leaves no URC behind. Without this check ctx.ready stayed true, AT+CSQ still
   answered OK, initModem never re-ran, and the settings a reset clears stayed
   cleared. +CREG is the one that matters: without it ctx.net freezes at
   whatever it held and the master reports a network state nothing updates. */
int urcCregMode(const char* line);

/* Signal strength from a "+CSQ:" line, or -1 when the line does not carry a
   usable one. 3GPP TS 27.007 8.5 allows 0..31 and 99 for "unknown"; anything
   else is not a reading, and storing it put values like -900 straight into the
   PING reply. */
int urcCsqRssi(const char* line);

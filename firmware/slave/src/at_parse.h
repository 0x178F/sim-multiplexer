#pragma once
/* Parsers for text coming back from the modem.
 *
 * parseSmsHeader runs on a string an outside party controls: the sender name
 * of an incoming sms.
 */

#include <stdbool.h>

/* Trailing spaces, CR and LF removed in place; len is updated. */
void trimRight(char* str, int& len);

/* Extracts the startQuote'th quoted pair (0 = the first). maxLen is the
   buffer's FULL size: a value that does not fit is REJECTED, never truncated,
   and out is left empty. */
bool extractQuotedString(const char* src, int startQuote, char* out, int maxLen);

/* Digits of the first line that starts with one, ignoring separators. A line
   starting with '+' is an AT echo, not a value, and is skipped.

   Returns false and EMPTIES out when fewer than minLen digits were found: the
   callers all discard the return value, so a partial result left in out was
   indistinguishable from a good read. */
bool extractDigits(const char* raw, char* out, int maxLen, int minLen);

/* +CMGL header -> status, sender, date. A field that does not fit its buffer
   is left EMPTY rather than truncated. Separators are NOT stripped here; that
   is buildSmsList's job. */
void parseSmsHeader(const char* header, char* sender, char* date, char* status);

/* Pulls a subscriber number out of a USSD reply -- free-form text written by
   the operator, which is why it lives here next to the other parsers of input
   this system does not control.

   Accepts a run of exactly maxLen consecutive digits that begins with '5', and
   only when no digit follows it. A scan that skipped non-digits and kept
   collecting would splice "Bakiye 55.5 TL, numaraniz 05321234567" into
   5550532123 -- a number nobody dialled, written to the slot's eeprom record
   and never re-queried, since a cached phone is what stops the USSD query
   running again.

   out must hold maxLen+1 bytes. Returns false and empties out when no run
   qualifies; a wrong number is worse than none. */
bool extractUssdPhone(const char* raw, char* out, int maxLen);

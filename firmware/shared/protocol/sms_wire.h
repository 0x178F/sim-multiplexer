#pragma once
/* Wire format of the sms record list.
 *
 * The slave builds it (firmware/slave/src/sms_list.cpp) and the master takes it
 * apart (firmware/master/src/sms_parse.cpp). Both compile this header, so the
 * separators cannot drift. Spelled out in each firmware separately, a change to
 * one would leave the other unable to tell a truncated list from a complete
 * one.
 *
 *   SMS,NN|from|date|len:msg|from|date|len:msg...        ("|~TRUNC" if cut)
 *
 * Fields are separated by SMS_FIELD_SEP. The body is NOT scanned for
 * separators -- its length is given ahead of it, after SMS_LEN_SEP, so the
 * reader slices rather than searches. That is what lets a message contain '|'
 * and ':' unharmed.
 */

#include "protocol.h"

#define SMS_PREFIX          "SMS,"
#define SMS_PREFIX_LEN      4
/* "SMS," plus a two-digit count */
#define SMS_HEADER_LEN      6

#define SMS_FIELD_SEP       '|'
#define SMS_LEN_SEP         ':'

/* Appended when the list had to be cut short. The master strips it before
   walking records, or it would parse as one. */
#define TRUNC_MARK          "|~TRUNC"
#define TRUNC_MARK_LEN      7

/* A single-part GSM-7 message holds 160 characters; longer text arrives from
   the modem as separate +CMGL records, so this is the real maximum for one
   body. The builder's buffer was 160 bytes including the terminator, which cut
   the last character off exactly the most common long message -- and because
   the length field is written from the cut body, the record still looked well
   formed to the master. Silent, and invisible on both sides. */
#define SMS_MAX_BODY_LEN    160

/* "+CMGL: <idx>,"<stat>","<oa>","<alpha>","<scts>"". Every field but <alpha>,
   the phonebook name the operator chose, is bounded by the AT spec; 192 holds
   the bounded fields plus a 64-character name. A header that still does not fit
   cannot be split on quotes reliably, so the record is emitted with empty
   fields rather than a timestamp assembled from the wrong ones. */
#define SMS_MAX_HEADER_LEN  192

/* Shortest possible record: both header fields empty and an empty body, which
   the builder does emit once the trailing CR/LF is trimmed off a blank message
   -- "|||0:", five bytes. Sizing this at six let the slave send more records
   than the master's array could hold, and the surplus was dropped in silence. */
#define SMS_MIN_RECORD_LEN  5

/* What can arrive in one response, so a reader sizes its array from the buffer
   instead of guessing. The builder reserves room for the marker, so that comes
   off the top. */
#define SMS_MAX_RECORDS \
  (((RESPONSE_BUF_SIZE - SMS_HEADER_LEN - TRUNC_MARK_LEN) / SMS_MIN_RECORD_LEN) + 1)

#pragma once
/* Path splitting, routing and field validation for /api/v1/slaves.
 *
 * Taken out of web_server.cpp so the routing table can be exercised without an
 * HTTP server. Three things it now decides that nothing checked before:
 *
 *  - A third path segment is an error, not something to ignore. Every router
 *    read p.sub and dropped p.sub2, so "POST /slaves/1/cards/oops" ran the
 *    ~10 s destructive card scan and answered 200, and "POST /slaves/1/at/x"
 *    ran the AT command.
 *
 *  - "DELETE /slaves/1/sms?index=3" is ambiguous, not "delete everything". The
 *    query string is stripped before routing, so it landed on the collection
 *    route and erased every message on the SIM -- answering 204, success. The
 *    index belongs in the path; a query string here means the caller meant
 *    something else.
 *
 *  - An SMS number is digits and a leading '+'. The wire command is
 *    "sms:<number>:<text>", so a ':' in the number moved the split and sent the
 *    message to a different number with a different body.
 */

#include <stdbool.h>
#include "protocol.h"

/* The slave holds the number in char[20]. */
#define SMS_NUMBER_MAX 19

/* "sms:<number>:<text>" has to fit one RS-485 command frame, which also carries
   "@ADDR:SEQ:" (at most 8 characters), "*XXXX" (5) and a terminator. Reserving
   the longest accepted number leaves this much for the text.

   A fixed limit rather than one that grows when the number is short: a caller
   cannot be asked to compute how much text fits from the number they happened
   to dial. The window this closes is real -- a text of 232 to 255 characters
   passed the command pool and was then cut by the wire builder, so a partial
   message was actually sent and the API answered 204. */
#define SMS_TEXT_MAX  (CMD_FRAME_BUF_SIZE - 8 - 5 - 1 - 4 - SMS_NUMBER_MAX - 1)

#define API_SEG_MAX 24

typedef struct {
  int  addr;                  /* -1 when the address segment is not a number */
  char sub[API_SEG_MAX];      /* "" when absent */
  char sub2[API_SEG_MAX];     /* "" when absent */
  bool hasQuery;              /* a '?' followed by anything */
  bool tooDeep;               /* a fourth segment, or a segment that does not fit */
} ApiPath;

/* False when the uri is not under /api/v1/slaves/. out is always initialised. */
bool apiParsePath(const char* uri, ApiPath* out);

typedef enum {
  API_UNKNOWN = 0,
  API_SLAVE,               /* GET    /slaves/{addr}              */
  API_PING,                /* GET    /slaves/{addr}/ping         */
  API_MODEM,               /* GET    /slaves/{addr}/modem        */
  API_SLOT_GET,            /* GET    /slaves/{addr}/slot         */
  API_CARDS_GET,           /* GET    /slaves/{addr}/cards        */
  API_SMS_LIST,            /* GET    /slaves/{addr}/sms          */
  API_LOG,                 /* GET    /slaves/{addr}/log          */
  API_SLOT_PUT,            /* PUT    /slaves/{addr}/slot         */
  API_SMS_SEND,            /* POST   /slaves/{addr}/sms          */
  API_CARDS_SCAN,          /* POST   /slaves/{addr}/cards        */
  API_RESET,               /* POST   /slaves/{addr}/reset        */
  API_AT,                  /* POST   /slaves/{addr}/at           */
  API_COMMAND,             /* POST   /slaves/{addr}/command      */
  API_SMS_DELETE_ALL,      /* DELETE /slaves/{addr}/sms          */
  API_SMS_DELETE_ONE,      /* DELETE /slaves/{addr}/sms/{index}  */
  API_SMS_DELETE_AMBIGUOUS /* DELETE /slaves/{addr}/sms?...  -> 400, never wipe */
} ApiRoute;

ApiRoute apiRoute(const char* method, const ApiPath* p);

/* Digits, optionally one leading '+', 1..maxLen characters. The slave holds the
   number in char[20], so maxLen is 19 there. */
bool apiValidSmsNumber(const char* s, int maxLen);

/* Non-empty and at most maxLen characters. The body is not otherwise
   constrained: the length field on the sms wire format means a message may
   carry the separators unharmed. */
bool apiValidSmsText(const char* s, int maxLen);

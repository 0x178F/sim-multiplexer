#pragma once
/* Takes apart the sms record list the slave produces.
 *
 * why its own file: this walker consumes text a stranger wrote -- every message
 * body and sender name on the sim -- and inside web_server.cpp it needed
 * PsychicHttp and ArduinoJson to compile, so no host test could reach it.
 * Separated, the slave's builder and this reader can be run against each other
 * on the host, the way link_test does for the frame layer.
 */
#include <stddef.h>
#include <stdbool.h>
#include <sms_wire.h>

typedef struct {
  const char* from;       /* into the caller's buffer, NUL-terminated in place */
  const char* timestamp;
  const char* text;
} SmsRecord;

/* Walks `raw` in place, writing terminators into it, and fills `out` with up to
 * maxOut records that point into it. `raw` must stay alive and unmodified while
 * the records are used.
 *
 * Sets *truncated when the slave marked the list as cut short.
 * Returns the number of records written.
 */
int smsParseList(char* raw, SmsRecord* out, int maxOut, bool* truncated);

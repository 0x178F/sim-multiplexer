#pragma once
#include <stdint.h>

/* Outcome of an operation that crosses the RS-485 bus.
 *
 * Deliberately not a bool. "The slave never answered" and "the slave answered
 * and refused" are different conditions for whoever is looking at the dashboard,
 * and they map to different HTTP status codes. Collapsed into one bool, an
 * unreachable board and a rejected command looked identical.
 *
 * A scoped enum on purpose: `if (asyncPing(addr))` does not compile, so every
 * call site has to say which outcome it means.
 */
enum class SlaveResult : uint8_t {
  Ok = 0,      /* the slave answered and the operation succeeded  -> 200 */
  Refused,     /* the slave answered, the operation failed        -> 502 */
  NoResponse,  /* the slave never answered                        -> 504 */
  Busy,        /* no command slot free; nothing reached the bus   -> 503 */
  TooLong,     /* the command does not fit the wire; not sent     -> 400 */
};

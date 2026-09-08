#pragma once
/* Parameter marshalling for the async command pool.
 *
 * Separate from async_cmd.h because that header pulls in Arduino and FreeRTOS
 * and cannot be compiled on the host. The copy rule is the part worth testing:
 * a command that does not fit its field must be REFUSED, not shortened. A
 * truncated AT command is a different command -- "AT+CFUN=1;+CMGD=1,4" cut at
 * the semicolon still runs, still answers OK, and the caller is told it
 * succeeded while the half that mattered never reached the modem.
 */

#include <stdbool.h>
#include <stddef.h>
#include "protocol.h"

/* The binding limit is the RS-485 frame, not MAX_CMD_LEN: the wire command is
   "at:" + param1 and the frame wraps it in "@ADDR:SEQ:" (at most 8 characters,
   for a two-digit address and a three-digit sequence) and "*XXXX" (5), with a
   terminator on top. Sizing the field from that means the only limit a caller
   can reach is the real one, and asyncParamCopy refusing is the same answer
   protoBuildFrame would give further down. */
#define ASYNC_PARAM1_SIZE   (CMD_FRAME_BUF_SIZE - 8 - 5 - 3)
#define ASYNC_PARAM2_SIZE   256

/* Copies src into dst. Returns false and leaves dst empty when src does not
   fit. A null src empties dst and succeeds -- an absent parameter is not an
   over-long one. */
bool asyncParamCopy(char* dst, size_t dstSize, const char* src);

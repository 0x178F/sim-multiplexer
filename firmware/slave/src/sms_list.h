#pragma once
/* Turns a +CMGL reply into the wire record list.
 *
 * Every message body and sender name on the sim was written by someone
 * outside this system, so this is the slave's one parser of hostile input.
 *
 * Wire:  SMS,NN|from|date|len:msg|from|date|len:msg...   ("|~TRUNC" if cut)
 */

#include <stdbool.h>
#include <sms_wire.h>

int buildSmsList(const char* r, bool inputTruncated, char* out, int outSize,
                 bool* outTruncated);

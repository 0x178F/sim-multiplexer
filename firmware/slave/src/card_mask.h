#pragma once
/* Producer half of the CARDS wire format.
 *
 * The master's parseCardMask reads what this writes. Only the reader had a
 * test, so the two halves were never run against each other and a change to
 * either would have gone unnoticed -- the same hole sms_wire_test closed for
 * the sms record list.
 *
 *   "CARDS,1,2,5"     slots holding a card, ascending, no trailing comma
 *   "CARDS,NONE"      no card anywhere
 */

#include <stdint.h>
#include <stddef.h>

/* Writes the mask as the wire string. Bit (slot-1) set means slot holds a
   card. Slots above maxSlot are ignored. Returns the string length. out is
   always terminated; a mask too wide for out is cut at a slot boundary rather
   than mid-number, because a half-written slot number would parse as a
   different slot. */
int formatCardMask(uint32_t mask, int maxSlot, char* out, size_t outSize);

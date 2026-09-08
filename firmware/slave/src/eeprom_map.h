#pragma once
/* Emulated eeprom layout and record codec.
 *
 * The offsets below must not overlap and the slot table's last byte must stay
 * inside EEPROM_CAPACITY. An overlap is silent: slot 1's iccid running over
 * the imei magic byte makes the board re-read the modem on every boot without
 * saying why. eeprom_map_test proves the regions are disjoint.
 *
 * Device access is a callback so the test can pass a plain byte array.
 */

#include <stdint.h>
#include <stdbool.h>

#define IMEI_LEN           16

/* An iccid is at most 20 digits (ITU-T E.118), so 21 bytes holds the digits.
   At 22 the 32-slot table overflows the 1024-byte eeprom by 21 bytes. */
#define ICCID_LEN          21
#define PHONE_LEN          10
#define IMSI_LEN           16

#define EEPROM_CAPACITY         1024

#define EEPROM_ADDR_LOC         0
#define EEPROM_MAGIC_LOC        1
#define EEPROM_MAGIC            0xAB

#define EEPROM_IMEI_LOC         2
#define EEPROM_IMEI_MAGIC_LOC   18
#define EEPROM_IMEI_MAGIC       0xDE

#define EEPROM_SLOT_LOC         19
#define EEPROM_SLOT_MAGIC_LOC   20
#define EEPROM_SLOT_MAGIC       0xEF

#define SIM_TABLE_BASE          21
#define SIM_TABLE_ENTRY_SIZE    (ICCID_LEN + PHONE_LEN)

typedef uint8_t (*EepromGetFn)(int loc);
typedef void    (*EepromPutFn)(int loc, uint8_t val);

int simTableAddr(int slot);

/* Writes exactly maxLen bytes: the string, then zeroes. A value that does not
   fit is truncated and stored without a terminator. The zero fill matters --
   without it the tail of a longer previous value would still read back. */
void eepromWriteString(EepromPutFn put, int loc, const char* str, int maxLen);

/* Reads at most maxLen bytes, stopping at the first 0x00 or 0xFF. out must be
   maxLen+1: a full-length record carries no terminator.

   0xFF ends the string because erased flash reads as 0xFF and the slot table is
   the one region with no magic byte to say "never written". Without it an
   untouched slot came back as ICCID_LEN bytes of 0xFF -- a non-empty string, so
   cmdPortStatus saw phone[0] set and reported status "ready" together with a
   phone number made of 0xFF. Every value stored here is a digit string, so
   0xFF is never part of one. */
void eepromReadString(EepromGetFn get, int loc, int maxLen, char* out);

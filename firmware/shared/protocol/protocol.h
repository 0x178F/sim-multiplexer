#pragma once
/* RS-485 frame protocol, compiled by both master and slave.
 * Wire: [COBS(inner)][0x00]   inner: "@ADDR:SEQ:DATA*CRC16_HEX"
 */

#include <stdint.h>
#include <stddef.h>

#define PROTO_VERSION         2
#define COBS_DELIMITER        0x00
#define MAX_CMD_LEN           256
#define RESPONSE_BUF_SIZE     512

#define FRAME_BUF_SIZE        (RESPONSE_BUF_SIZE + 16)

#define COBS_ENCODE_BUF_SIZE  550

/* Command direction. These were missing once and the two sides drifted: the
 * master built a 262-byte wire frame while the slave accepted 255, so the
 * "*CRC16" suffix fell off and the frame was dropped without a counter or a
 * log line. Every command over 241 characters vanished that way, including an
 * sms body over ~226. Both sides must compile with the same values. */
#define CMD_FRAME_BUF_SIZE    (MAX_CMD_LEN + 8)
#define CMD_COBS_BUF_SIZE     (CMD_FRAME_BUF_SIZE + (CMD_FRAME_BUF_SIZE / 254) + 2)

/* The slave once accepted 1..99 while the master could only reach 1..16. One
 * "setaddr:20" written to eeprom put a board permanently out of reach, and
 * "reset:eeprom" is itself an rs-485 command. */
/* Shortest legal inner frame: "@A:S:*CRC" -- one address digit, one sequence
 * digit, an empty payload, and the five-byte "*XXXX" tail. protoParseFrame
 * enforces it, and rx_frame gates on it before paying for a COBS decode. COBS
 * output is never shorter than its input, so an encoded frame below this
 * length cannot decode to a legal one. */
#define PROTO_MIN_FRAME_LEN   10

#define PROTO_MAX_ADDR        16
#define PROTO_MAX_SLOT        32

#ifdef __cplusplus
extern "C" {
#endif

/* CRC-16/CCITT-FALSE: poly 0x1021, init 0xFFFF, no reflection, xorout 0.
   Check value: crc16("123456789", 9) == 0x29B1 */
uint16_t crc16(const uint8_t* data, size_t len);

/* dst needs COBS_ENCODE_BUF_SIZE. Output never contains 0x00. */
size_t cobsEncode(const uint8_t* src, size_t srcLen, uint8_t* dst);

/* dstLen is the destination's CAPACITY, not a length. Returns 0 on overflow
   and writes nothing past the buffer. */
size_t cobsDecode(const uint8_t* src, size_t srcLen, uint8_t* dst, size_t dstLen);

/* Returns the length written, or -1 if it would not fit. Never a truncated
   frame carrying a valid-looking crc. */
int protoBuildFrame(char* out, size_t outSize, uint8_t addr, uint8_t seq,
                    const char* data);

int protoParseFrame(const char* frame, size_t frameLen,
                    uint8_t* addrOut, uint8_t* seqOut,
                    char* dataOut, size_t dataOutSize);

#ifdef __cplusplus
}
#endif

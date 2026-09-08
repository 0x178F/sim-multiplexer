#include "rs485_master.h"
#include "rx_frame.h"
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

HardwareSerial RS485(2);

static SemaphoreHandle_t rs485Mutex = NULL;

static uint8_t seqNum[MAX_SLAVES + 1] = {0};
static RxBuf rx;
static uint8_t cobsEncodeBuf[COBS_ENCODE_BUF_SIZE];

static volatile bool responseReady = false;
static uint8_t pendingAddr = 0;
static uint8_t pendingSeq = 0;
static char responseData[RESPONSE_BUF_SIZE];

static inline void rs485TX() {
  digitalWrite(RS485_DE_PIN, HIGH);
}

static inline void rs485RX() {
  digitalWrite(RS485_DE_PIN, LOW);
}

void rs485Init() {
  rs485Mutex = xSemaphoreCreateMutex();

  pinMode(RS485_DE_PIN, OUTPUT);
  rs485RX();

  RS485.begin(RS485_BAUD, SERIAL_8N1, RS485_RX_PIN, RS485_TX_PIN);
  Serial.printf("[RS485] Init: TX=GPIO%d, RX=GPIO%d, DE=GPIO%d, Baud=%d\n",
                RS485_TX_PIN, RS485_RX_PIN, RS485_DE_PIN, RS485_BAUD);
}

void rs485Loop() {

  /* Stop only when a complete frame sits in a full buffer: the unread byte
     stays in the uart fifo and is picked up after the drain below. A full
     buffer with no delimiter is noise and rxBufPush resyncs through it. */
  while (RS485.available() && !rxBufNeedsDrain(&rx)) {
    rxBufPush(&rx, (uint8_t)RS485.read());
  }

  while (true) {
    int r = rxBufNext(&rx, pendingAddr, pendingSeq, responseData, sizeof(responseData));
    if (r < 0) break;
    if (r > 0) responseReady = true;
  }
}

RS485Response rs485Send(uint8_t addr, const char* cmd, uint32_t timeout, uint8_t retries) {
  RS485Response result = {false, ""};

  if (addr > MAX_SLAVES) return result;

  /* Wait longer than the caller's timeout so a queued request outlives the
     in-flight one instead of failing while the bus is merely busy. */
  if (xSemaphoreTake(rs485Mutex, pdMS_TO_TICKS(timeout + 1000)) != pdTRUE) {
    return result;
  }

  uint8_t seq = seqNum[addr];

  for (uint8_t attempt = 0; attempt < retries; attempt++) {
    responseReady = false;
    pendingAddr = addr;
    pendingSeq = seq;
    responseData[0] = '\0';

    char frame[CMD_FRAME_BUF_SIZE];
    int frameLen = protoBuildFrame(frame, sizeof(frame), addr, seq, cmd);
    if (frameLen < 0) {
      Serial.printf("[RS485] cmd too long for one frame (addr=%d)\n", addr);
      break;
    }

    size_t encLen = cobsEncode((const uint8_t*)frame, frameLen, cobsEncodeBuf);

    /* Drop anything left from a previous timeout, or a late reply is decoded
       as this command's response. */
    while (RS485.available()) RS485.read();
    rxBufReset(&rx);

    Serial.printf("[RS485] TX addr=%d seq=%d cmd=%s frame=%s\n", addr, seq, cmd, frame);
    rs485TX();
    RS485.write(cobsEncodeBuf, encLen);
    RS485.write(0x00);

    /* flush must finish before DE drops, or the driver goes high-impedance
       mid-frame and truncates the tail. No guard delay around the turnaround:
       the MAX485 switches in ~200 ns and the stm32 replies fast. */
    RS485.flush();
    rs485RX();

    delay(POST_WRITE_DELAY);

    unsigned long start = millis();
    while (millis() - start < timeout) {
      rs485Loop();
      if (responseReady) {
        result.success = true;
        strncpy(result.data, responseData, RESPONSE_BUF_SIZE - 1);
        result.data[RESPONSE_BUF_SIZE - 1] = '\0';

        /* An 8-bit incrementing counter, not a one-bit toggle. After a command
           lost outright, a toggle would give the next one the same seq as the
           previous and the slave would replay its old answer as a retry. */
        seqNum[addr] = seq + 1;
        xSemaphoreGive(rs485Mutex);
        return result;
      }
      delay(1);
    }

    Serial.printf("[RS485] Timeout/Fail addr=%d rxBufLen=%d\n", addr, rx.len);
    if (rx.len > 0) {
      Serial.print("[RS485] RX bytes: ");
      for (int i = 0; i < rx.len && i < 32; i++) Serial.printf("%02X ", rx.buf[i]);
      Serial.println();
    }

    /* Retries deliberately reuse the same seq so the slave recognises them as
       duplicates rather than as new commands. */
    if (attempt < retries - 1) {
      Serial.printf("[RS485] Retry %d/%d addr=%d\n", attempt + 1, retries, addr);
      delay(RETRY_DELAY);
    }
  }

  /* Advance seq even though every attempt failed, or the next command looks
     like the same seq to the slave and is answered from its cache. */
  seqNum[addr] = seq + 1;
  xSemaphoreGive(rs485Mutex);
  return result;
}

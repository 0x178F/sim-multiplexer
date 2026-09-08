#include "eeprom_map.h"
#include <string.h>

int simTableAddr(int slot) {
  return SIM_TABLE_BASE + (slot - 1) * SIM_TABLE_ENTRY_SIZE;
}

void eepromWriteString(EepromPutFn put, int loc, const char* str, int maxLen) {
  int len = strlen(str);
  for (int i = 0; i < maxLen; i++) {
    put(loc + i, i < len ? str[i] : 0);
  }
}

void eepromReadString(EepromGetFn get, int loc, int maxLen, char* out) {
  int i;
  for (i = 0; i < maxLen; i++) {
    uint8_t c = get(loc + i);
    if (c == 0x00 || c == 0xFF) break;
    out[i] = (char)c;
  }
  out[i] = '\0';
}

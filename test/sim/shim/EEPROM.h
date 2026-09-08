#pragma once
/* The STM32 core's buffered emulated eeprom, as a byte array. */
#include <stdint.h>

#define E2END 1023

extern uint8_t simEeprom[E2END + 1];

void    eeprom_buffer_fill(void);
void    eeprom_buffer_flush(void);
uint8_t eeprom_buffered_read_byte(uint32_t pos);
void    eeprom_buffered_write_byte(uint32_t pos, uint8_t value);

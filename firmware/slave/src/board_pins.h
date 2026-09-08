#pragma once
/* Which STM32 pin each signal on the board is wired to.
 *
 * Kept out of main.cpp so the host simulator can model the same board without
 * a second copy of the numbers. A pin map that exists twice is a pin map that
 * will disagree with itself, and the simulator would then be proving something
 * about a board nobody built.
 *
 * Values come from hardware/X512_A_R1.0.kicad_sch.
 */

#include <Arduino.h>

#define RS485_DE    PA8

#define SIM800_POWER_KEY PA12
#define SIM800_STATUS    PA11

#define LED_G PB9
#define LED_R PB8
#define LED_B PB7

/* The three address lines are shared by the SIM multiplexers and the
   card-detect multiplexers, which is why a card scan has to disable the SIM
   side before it sweeps them. */
#define MUX_S0      PA0
#define MUX_S1      PA1
#define MUX_S2      PB10

/* CD4051 enable is active LOW. Exactly one of these four may be LOW at a time:
   two would connect two SIM cards to the same modem bus. */
#define MUX_EN_1    PA4
#define MUX_EN_2    PA5
#define MUX_EN_3    PA6
#define MUX_EN_4    PA7

#define CD_MUX_EN_1 PB12
#define CD_MUX_EN_2 PB13
#define CD_MUX_EN_3 PB14
#define CD_MUX_EN_4 PB15
#define CD_MUX_Z    PA15

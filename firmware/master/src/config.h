#pragma once

/* The six ethernet constants below come from
   hardware/datasheets/WT32-ETH01_V1.4_schematic.pdf, which is the only place
   they are written down -- the module's own datasheet carries no PHY GPIO
   information at all. IO16 enables the 50 MHz oscillator, IO0 takes that clock
   in, and the pull-up on LAN8720A pin 23 is what makes the PHY address 1. */
#define ETH_CLK_MODE    ETH_CLOCK_GPIO0_IN
#define ETH_POWER_PIN   16
#define ETH_TYPE        ETH_PHY_LAN8720
#define ETH_ADDR        1
#define ETH_MDC_PIN     23
#define ETH_MDIO_PIN    18

#define RS485_TX_PIN    17
#define RS485_RX_PIN    5
#define RS485_DE_PIN    33
#define RS485_BAUD      115200

#include <protocol.h>

#define DEFAULT_TIMEOUT     3000
#define PING_TIMEOUT        500
#define MAX_RETRIES         3

/* The slave runs at("AT+CFUN=1,1", 3000) and can take the full 3 s before it
   even starts framing a reply, so DEFAULT_TIMEOUT's 3000 was exactly equal to
   the block and lost the race on every slow modem. The rule is that the master
   budget must EXCEED the slave block, not match it. Nothing checks this
   automatically -- compare against firmware/slave/src/main.cpp when either side
   moves. */
#define RESET_TIMEOUT       6000
#define RETRY_DELAY         30
#define POST_WRITE_DELAY    1
#define AUTO_POLL_INTERVAL  1000

/* Sized from the longest the slave may legally stay silent, not picked. Its
   worst blocking path is startUssdQuery at ~11.5 s, so
   SLAVE_MISS_LIMIT * AUTO_POLL_INTERVAL has to exceed that or a healthy slave
   gets dropped mid-command. */
#define SLAVE_MISS_LIMIT    15

#define INACTIVE_PROBE_EVERY 8

#define FW_VERSION          "1.0.0"

#define MAX_SLOT            PROTO_MAX_SLOT

#define MAX_SLAVES          PROTO_MAX_ADDR
#define SCAN_START_ADDR     1
#define SCAN_END_ADDR       PROTO_MAX_ADDR

#define CMD_POOL_SIZE       4

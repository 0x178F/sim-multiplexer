# SIM Multiplexer

This project connects one GSM modem to 32 SIM card slots. Analog multiplexers do
the switching. An ESP32 board controls it over RS-485 and runs a web page and a
REST API over Ethernet.

The board is called `X512_A_R1.0`.

**Project status: prototype, R1.0.** This is not a product. It is not for sale.
It has no type approval. The circuit ran on a breadboard and it worked, but
nobody has ever made the board in `hardware/`. So anything that depends on the
board layout is not tested.

---

## Legal notice and scope

People call this kind of device a SIM bank, a SIM farm or a GSM gateway. Many
countries have telecom laws about these devices, and Turkey is one of them. In
some countries it is a crime to run one without permission. In some countries it
is a crime even to own one.

**You must find out which permit, licence, notice or operator approval you need,
and you must get it. This is your responsibility.**

The design does not do these things, and the code does not either: illegal
international call termination, bulk SMS or spam, collecting verification codes,
hiding or changing the caller ID, and changing an IMEI.

## Disclaimer

This project is given to you **"AS IS"**.

**Nobody accepts any legal, criminal, administrative or financial responsibility
for how you use it.** If you download, build, change or run this project, you
take all the risk.

Nobody claims that this design is legal in any country. There is no CE mark and
no FCC declaration. Nobody has checked it for electrical safety, EMC or RF
exposure. Nobody accepts responsibility for any damage, direct or indirect. This
includes lost data, damage to a network, fines, legal action, and claims from
other people.

> This section does not protect you. A disclaimer in a README does not remove
> your responsibility if you use the device against the rules.

There is no help with installing, running or setting up this project. Questions
about a regulated use are not answered. This repository holds design files and
source code. There is no finished device, and nobody sells one.

---

## System architecture

| Node | Hardware | Firmware |
|---|---|---|
| Slave | `X512_A_R1.0` board -- SIM800C, 32 SIM sockets, Blue Pill (`U18`) | `firmware/slave/` |
| Master | WT32-ETH01 (ESP32 + LAN8720A) development board | `firmware/master/` |

### The board

![X512_A R1.0, top](hardware/X512_A_R1.0_top.png)
![X512_A R1.0, bottom](hardware/X512_A_R1.0_bottom.png)

The board is 436 x 70 mm and has four layers. Each side carries sixteen SIM
sockets and eight multiplexers. The top side has `J1`-`J16` and the modem. The
bottom side has `J17`-`J32`.

These two pictures come from the board file. They are not photos.

### SIM switching

The board has 16 `74HC4051PW` multiplexers (`U1`–`U16`). Each one selects 1 of 8
channels.

The 32 sockets form four groups of eight. Each group uses four multiplexers:
three for the signals (CLK, RST, I/O) and one to detect a card. So 4 groups × 8
channels = **32 sockets** (`J1`–`J32`).

The 4051 outputs do not go to the J connectors in order. The map is in
`firmware/slave/src/slot_map.c`. The pin numbers are in
`firmware/slave/src/board_pins.h`.

### Modem

Each slave board has one SIM800C (`U17`). The AT command code that drives it is
in `firmware/slave/src/main.cpp`.

### Link

The two nodes talk over half-duplex multi-drop RS-485. The slave side uses a
`MAX485E` (`U20`). Addresses go from 1 to 16 (`PROTO_MAX_ADDR`). The framing code
is in `firmware/shared/protocol/`:

```
Wire:   [COBS(inner)][0x00]
inner:  @ADDR:SEQ:DATA*CRC16_HEX
CRC:    CRC-16/CCITT-FALSE -- poly 0x1021, init 0xFFFF, xorout 0
        check value: crc16("123456789") == 0x29B1
```

### Interface

The master runs a web dashboard from LittleFS (`firmware/master/data/`) and a
REST API under `/api/v1`. Errors use RFC 9457 problem details. The status codes
have different meanings: 502 means the slave refused, 503 means the command pool
is busy, and 504 means the slave never answered. The endpoints are listed in
[`firmware/master/API.md`](firmware/master/API.md).

**The API has no authentication.** Anyone who can reach the device can change
its network settings and send commands to every slave.

## Building and flashing

You need PlatformIO. The environments are `bluepill` for the slave, and
`wt32-eth01` and `wt32-eth01-ota` for the master.

```bash
make                # prints the target list (default goal: help)
make all            # build slave + master
make test           # host checks, no board needed
make test-san       # the same suites under ASan + UBSan
make fuzz           # coverage-guided fuzzing of the parsers

make slave          # build slave
make slave-flash    # upload via ST-Link
make slave-monitor  # serial monitor (115200)
make slave-dev      # flash + monitor

make master         # build master
make master-flash   # upload over serial (boot mode)
make master-ota     # upload over Ethernet (OTA)
make master-fs      # upload the LittleFS image over serial
make master-upload  # upload dashboard files over HTTP
make master-monitor # serial monitor
make master-dev     # flash + fs + monitor

make clean          # remove build output
make distclean      # clean + the .pio directories + hardware/.history
```

The master's address is `192.168.0.20` by default. Use `ESP32_IP` to change it
for `master-ota` and `master-upload`:

```bash
make master-ota ESP32_IP=10.0.0.42
```

## Verification

`make test` runs nineteen test suites on your computer. You do not need a board.
`make test-san` runs the same suites under AddressSanitizer and UBSan.
`make fuzz` runs libFuzzer against the four parsers that read data from outside
the system.

Two suites run the firmware itself against a model of the board and a model of
the SIM800C that answers AT commands. The board model also catches two mistakes
that damage the hardware instead of only working wrong: two multiplexer enables
turned on at the same time, and the shared address lines changing while a SIM
card is still powered.

The modem model reads the AT protocol the same way the firmware does. If that
reading is wrong, neither of them can see it. TCP, ethernet start-up and OTA are
not simulated.

## Repository layout

```
firmware/master/    ESP32 master firmware, dashboard assets, API reference
firmware/slave/     STM32 slave firmware
firmware/shared/    RS-485 framing, CRC and wire formats, compiled by both
hardware/           KiCad sources, schematic PDF, BOM
test/               Host suites, simulator and fuzz targets
```

## License

Everything in this repository -- firmware, host tools, KiCad sources and
documentation -- uses the [Apache License 2.0](LICENSE). The licence only gives
you copyright permission. It says nothing about telecom laws in any country.

Third-party components: PsychicHttp ^3.1.2 (MIT), ArduinoJson ^7.4.3 (MIT),
Arduino core / ESP-IDF / STM32duino (upstream licences).

The files in `hardware/datasheets/` come from other companies. They keep their
own copyright.

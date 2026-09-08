.DEFAULT_GOAL := help

# Flashing and monitoring the same board concurrently corrupts the upload, so
# the *-dev chains must stay sequential even under `make -j`.

.NOTPARALLEL:

.PHONY: help all clean distclean test test-san fuzz \
        slave slave-flash slave-monitor slave-dev \
        master master-flash master-monitor master-fs master-dev \
        master-ota master-upload

SLAVE_DIR      := firmware/slave
SLAVE_ENV      := bluepill

MASTER_DIR     := firmware/master
MASTER_ENV     := wt32-eth01
MASTER_OTA_ENV := wt32-eth01-ota

ESP32_IP ?= 192.168.0.20

# The serial device the boards appear as. It differs per host, so it is a
# variable rather than a value committed to platformio.ini.
MONITOR_PORT ?=

CC        ?= cc
CFLAGS    := -O2 -Wall -Wextra -I firmware/shared/protocol
CXX       ?= c++
CXXFLAGS  := -O2 -Wall -Wextra
BUILD_DIR := .build

help:
	@echo ""
	@echo "  SIM Multiplexer"
	@echo "  ==============="
	@echo ""
	@echo "  STM32 slave (Blue Pill):"
	@echo "    make slave          - build"
	@echo "    make slave-flash    - upload via ST-Link"
	@echo "    make slave-monitor  - serial monitor (115200)"
	@echo "    make slave-dev      - flash + monitor"
	@echo ""
	@echo "  ESP32 master (WT32-ETH01):"
	@echo "    make master         - build"
	@echo "    make master-flash   - upload over serial (boot mode)"
	@echo "    make master-ota     - upload over Ethernet (OTA)"
	@echo "    make master-fs      - upload LittleFS image over serial"
	@echo "    make master-upload  - upload dashboard files over HTTP"
	@echo "    make master-monitor - serial monitor"
	@echo "    make master-dev     - flash + fs + monitor"
	@echo ""
	@echo "  ESP32 address: $(ESP32_IP)"
	@echo "    applies to master-ota and master-upload"
	@echo "    override: make master-ota ESP32_IP=x.x.x.x"
	@echo ""
	@echo "  General:"
	@echo "    make all            - build both"
	@echo "    make test           - host checks, no board needed"
	@echo "    make test-san       - the same suites under ASan + UBSan"
	@echo "    make fuzz           - coverage-guided fuzzing of the parsers (FUZZ_SECS=60)"
	@echo "    make clean          - remove build output"
	@echo "    make distclean      - clean + the .pio directories"
	@echo ""

slave:
	pio run -d $(SLAVE_DIR) -e $(SLAVE_ENV)

slave-flash:
	pio run -d $(SLAVE_DIR) -e $(SLAVE_ENV) -t upload

slave-monitor:
	pio device monitor -d $(SLAVE_DIR) -e $(SLAVE_ENV) $(if $(MONITOR_PORT),-p $(MONITOR_PORT))

slave-dev: slave-flash slave-monitor

master:
	pio run -d $(MASTER_DIR) -e $(MASTER_ENV)

master-flash:
	pio run -d $(MASTER_DIR) -e $(MASTER_ENV) -t upload

master-fs:
	pio run -d $(MASTER_DIR) -e $(MASTER_ENV) -t uploadfs

master-monitor:
	pio device monitor -d $(MASTER_DIR) -e $(MASTER_ENV) $(if $(MONITOR_PORT),-p $(MONITOR_PORT))

master-dev: master-flash master-fs master-monitor

master-ota:
	pio run -d $(MASTER_DIR) -e $(MASTER_OTA_ENV) -t upload --upload-port $(ESP32_IP)

master-upload:
	@for f in $(MASTER_DIR)/data/*; do \
	    printf '  %s -> ' "$$f"; \
	    curl --fail --silent --show-error --connect-timeout 5 --max-time 60 \
	         -X POST -F "file=@$$f" http://$(ESP32_IP)/upload || exit 1; \
	    printf '\n'; \
	done
	@printf '\nDashboard uploaded: http://%s\n' "$(ESP32_IP)"

# No recipe line here may end in a pipe. The shell reports a pipeline's exit
# code as the LAST command's, so `check | grep` returns grep's status and make
# sees a pass. A harness that cannot fail is worse than none.
#
# suite: <binary>, <label>, <extra includes>, <sources>
define suite
@echo "== $(2) ==" && $(CXX) $(CXXFLAGS) $(3) -o $(BUILD_DIR)/$(1) $(4) && $(BUILD_DIR)/$(1) && echo ""
endef

PROTO := firmware/shared/protocol
SLAVE := firmware/slave/src
MSTR  := firmware/master/src

test:
	@mkdir -p $(BUILD_DIR)
	@echo "== protocol primitives ==" && $(CC) $(CFLAGS) -o $(BUILD_DIR)/protocol_test \
	     test/unit/protocol_test.c $(PROTO)/protocol.c && $(BUILD_DIR)/protocol_test && echo ""
	$(call suite,link_test,master <-> slave link rules (real slave_link),-I $(PROTO),test/unit/link_test.cpp $(SLAVE)/slave_link.cpp $(SLAVE)/addr_filter.cpp -x c $(PROTO)/protocol.c)
	$(call suite,at_parse_test,slave: AT response parsers,,test/unit/at_parse_test.cpp $(SLAVE)/at_parse.cpp)
	$(call suite,wire_parse_test,master: slave response parsers,,test/unit/wire_parse_test.cpp $(MSTR)/wire_parse.cpp)
	$(call suite,sms_list_test,slave: sms list builder,-I $(PROTO),test/unit/sms_list_test.cpp $(SLAVE)/sms_list.cpp $(SLAVE)/at_parse.cpp)
	$(call suite,sms_wire_test,sms wire: slave builder vs master parser,-I $(PROTO),test/unit/sms_wire_test.cpp $(SLAVE)/sms_list.cpp $(SLAVE)/at_parse.cpp $(MSTR)/sms_parse.cpp)
	$(call suite,slot_map_test,slave: slot map consistency,,test/unit/slot_map_test.cpp -x c $(SLAVE)/slot_map.c)
	$(call suite,eeprom_map_test,slave: eeprom layout and record codec,,test/unit/eeprom_map_test.cpp $(SLAVE)/eeprom_map.cpp)
	$(call suite,rx_frame_test,master: rs-485 receive buffer,-I $(PROTO),test/unit/rx_frame_test.cpp $(MSTR)/rx_frame.cpp -x c $(PROTO)/protocol.c)
	$(call suite,sim_test,simulator: the slave firmware running against a modelled board,-I test/sim/shim -I $(PROTO) -I $(SLAVE),test/sim/sim_test.cpp test/sim/sim_board.cpp test/sim/fake_modem.cpp $(SLAVE)/main.cpp $(SLAVE)/at_parse.cpp $(SLAVE)/eeprom_map.cpp $(SLAVE)/sms_list.cpp $(SLAVE)/card_mask.cpp $(SLAVE)/urc_parse.cpp $(SLAVE)/port_status.cpp $(SLAVE)/addr_filter.cpp $(SLAVE)/slave_link.cpp -x c $(SLAVE)/slot_map.c $(PROTO)/protocol.c)
	@echo "== simulator: both firmwares, one wire, an http request end to end =="
	@sh test/sim/build_full.sh $(BUILD_DIR) "$(SIMFLAGS)"
	@echo ""
	$(call suite,addr_filter_test,slave: rs-485 address filter across setaddr,,test/unit/addr_filter_test.cpp $(SLAVE)/addr_filter.cpp)
	$(call suite,api_route_test,master: api routing and field validation,-I $(PROTO),test/unit/api_route_test.cpp $(MSTR)/api_route.cpp -x c $(PROTO)/protocol.c)
	$(call suite,port_status_test,port wire: slave producer vs master parser,,test/unit/port_status_test.cpp $(SLAVE)/port_status.cpp $(MSTR)/wire_parse.cpp)
	$(call suite,urc_parse_test,slave: modem urc classification,,test/unit/urc_parse_test.cpp $(SLAVE)/urc_parse.cpp)
	$(call suite,net_config_test,master: network config parsing,,test/unit/net_config_test.cpp $(MSTR)/net_config.cpp)
	$(call suite,card_mask_test,cards wire: slave producer vs master parser,,test/unit/card_mask_test.cpp $(SLAVE)/card_mask.cpp $(MSTR)/wire_parse.cpp)
	$(call suite,async_cmd_test,master: async command marshalling,-I $(PROTO),test/unit/async_cmd_test.cpp $(MSTR)/async_cmd_core.cpp -x c $(PROTO)/protocol.c)
	$(call suite,poll_rotation_test,master: poll rotation coverage,,test/unit/poll_rotation_test.cpp $(MSTR)/poll_rotation.cpp)

# The same suites under AddressSanitizer and UBSan. A separate target because
# the instrumented binaries are slow and the sanitizers are not everywhere.
test-san:
	@$(MAKE) --no-print-directory test \
	    CFLAGS="-O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer -I firmware/shared/protocol" \
	    CXXFLAGS="-O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer" \
	    SIMFLAGS="-O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer"

# run.sh takes a wall-clock budget rather than running to completion, so the
# duration is a variable: a find is a bug report, not a regression, and how long
# you are willing to wait for one is the caller's decision.
FUZZ_SECS ?= 60

fuzz:
	@sh test/fuzz/run.sh $(BUILD_DIR) $(FUZZ_SECS)

all: slave master

clean:
	pio run -d $(SLAVE_DIR) -t clean
	pio run -d $(MASTER_DIR) -t clean
	rm -rf $(BUILD_DIR)

distclean: clean
	rm -rf $(SLAVE_DIR)/.pio $(MASTER_DIR)/.pio
	rm -rf hardware/.history
	@echo ""
	@echo "  Removed. To restore:"
	@echo "    make slave master   (.pio is refetched, the patch is reapplied)"

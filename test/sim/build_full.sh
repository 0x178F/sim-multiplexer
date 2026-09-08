# Builds and runs the two-board simulation. Two shims, so two include paths:
# the master and the slave are different boards and must not see each other's
# Arduino.
set -e
BUILD="${1:-.build}"
# make test-san passes its instrumented flags in; without this the two simulation
# suites were the only ones never seen by AddressSanitizer.
EXTRA="${2:-}"
find_aj() { ls -d firmware/master/.pio/libdeps/*/ArduinoJson/src 2>/dev/null | head -1; }
AJ=$(find_aj)
if [ -z "$AJ" ]; then
  # A fresh clone has no libdeps yet. Fetch them rather than telling the reader
  # to run a different target first: `make test` is the first command anyone
  # tries, and it has to work on a clone.
  echo "  fetching ArduinoJson (first run on this clone)"
  pio pkg install -s -d firmware/master -e wt32-eth01 >/dev/null 2>&1 || true
  AJ=$(find_aj)
fi
if [ -z "$AJ" ]; then
  echo "  ArduinoJson could not be fetched, so this suite cannot build."
  echo "  Check that PlatformIO is installed and the network is reachable."
  echo "  Failing rather than skipping: a suite that quietly does not run still"
  echo "  leaves make test exiting 0, and then the suite count is a lie."
  exit 1
fi

OBJ="$BUILD/fullsim"
rm -rf "$OBJ"; mkdir -p "$OBJ"
SLI="-I test/sim/shim -I firmware/shared/protocol -I firmware/slave/src -I test/sim"
SL="$EXTRA -Wall -Wextra -std=gnu++17 -I test/sim/shim -I firmware/shared/protocol -I firmware/slave/src -I test/sim"
MS="$EXTRA -Wall -Wextra -std=gnu++17 -I test/sim/master_shim -I $AJ -I firmware/shared/protocol -I firmware/master/src -I test/sim"

for f in firmware/slave/src/*.cpp; do g++ -c $SL -o "$OBJ/s_$(basename $f .cpp).o" $f; done
g++ -c $EXTRA -Wall -Wextra -x c $SLI -o "$OBJ/s_slot_map.o" firmware/slave/src/slot_map.c
g++ -c $SL -o "$OBJ/s_board.o" test/sim/sim_board.cpp
g++ -c $SL -o "$OBJ/s_modem.o" test/sim/fake_modem.cpp

for f in rs485_master slave_manager async_cmd web_server wire_parse rx_frame \
         sms_parse poll_rotation async_cmd_core net_config api_route; do
  g++ -c $MS -o "$OBJ/m_$f.o" firmware/master/src/$f.cpp
done
g++ -c $MS -o "$OBJ/m_sim.o" test/sim/master_sim.cpp

g++ -c $EXTRA -Wall -Wextra -x c -I firmware/shared/protocol -o "$OBJ/proto.o" firmware/shared/protocol/protocol.c
g++ -c $EXTRA -Wall -Wextra -std=gnu++17 -I test/sim/master_shim -I "$AJ" -I firmware/shared/protocol \
    -o "$OBJ/test.o" test/sim/full_sim_test.cpp

g++ $EXTRA -o "$BUILD/full_sim_test" "$OBJ"/*.o
"$BUILD/full_sim_test"

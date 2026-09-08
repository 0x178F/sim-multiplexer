# Coverage-guided fuzzing of the four parsers that read input this system does
# not control. Separate from `make test` because it runs for a wall-clock budget
# rather than to completion, and because a find here is a bug report, not a
# regression.
set -e
cd "$(dirname "$0")/../.."
OUT="${1:-.build}/fuzz"
SECS="${2:-60}"
# One corpus per target. libFuzzer writes what it finds back into the directory
# it was given, so a shared one fills each target with the other three's inputs.
mkdir -p "$OUT"
for t in proto sms at api; do
  mkdir -p "$OUT/corpus-$t"
  cp -n test/fuzz/corpus/* "$OUT/corpus-$t/" 2>/dev/null || true
done

# Apple's clang does not ship libFuzzer; homebrew's llvm does. Pick whichever
# is present and say so rather than failing with a missing-library link error.
CXX=g++
for c in /opt/homebrew/opt/llvm/bin/clang++ /usr/local/opt/llvm/bin/clang++ clang++; do
  [ -x "$c" ] || c=$(command -v "$c" 2>/dev/null) || continue
  if echo 'extern "C" int LLVMFuzzerTestOneInput(const unsigned char*,unsigned long){return 0;}' \
     | "$c" -fsanitize=fuzzer -x c++ - -o /dev/null 2>/dev/null; then CXX="$c"; break; fi
done
if [ "$CXX" = "g++" ]; then
  echo "  no clang with libFuzzer found."
  echo "  brew install llvm  (Apple's clang does not ship it)"
  exit 1
fi
echo "  using $CXX"

# -fno-sanitize-recover: UBSan only prints and carries on by default, so a
# finding would leave the target exiting 0 and this script reporting "nothing
# found". A sanitizer that cannot fail the run is worse than none.
F="-fsanitize=fuzzer,address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer -g -O1 -w -std=gnu++17"
P="firmware/shared/protocol"

build() { "$CXX" $F -I "$P" -I firmware/slave/src -I firmware/master/src -o "$OUT/$1" "$2" $3; }
build proto test/fuzz/fuzz_proto.cc "$P/protocol.c"
build sms   test/fuzz/fuzz_sms.cc   "firmware/slave/src/sms_list.cpp firmware/slave/src/at_parse.cpp firmware/master/src/sms_parse.cpp $P/protocol.c"
build at    test/fuzz/fuzz_at.cc    "firmware/slave/src/at_parse.cpp"
build api   test/fuzz/fuzz_api.cc   "firmware/master/src/api_route.cpp $P/protocol.c"

for t in proto sms at api; do
  printf "  %-6s " "$t"
  if "$OUT/$t" "$OUT/corpus-$t" -max_total_time="$SECS" -print_final_stats=1 \
       -artifact_prefix="$OUT/" > "$OUT/$t.log" 2>&1; then
    grep -oE "stat::number_of_executed_units: *[0-9]+" "$OUT/$t.log" \
      | awk '{printf "%s runs, nothing found\n", $2}'
  else
    echo "CRASH -- see $OUT/$t.log and the artifact in $OUT/"
    exit 1
  fi
done

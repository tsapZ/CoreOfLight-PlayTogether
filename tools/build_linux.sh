#!/bin/sh
# Builds the add-on and its tests on Linux and runs the tests: tools/build_linux.sh [build folder] [cmake arguments].
# JOBS compilers at a time (2), at the lowest priority. Packages (Ubuntu names): docs/linux.md.
set -e
source_dir=$(cd "$(dirname "$0")/.." && pwd)
build_dir=${1:-$source_dir/out/linux}
[ $# -gt 0 ] && shift
jobs=${JOBS:-2}
tests="session_messages_test codes_layout_test who_test direct_route_test game_link_test router_port_test connect_test peer_report_test
  rate_control_test figure_choice_test keyboard_pad_test leave_hold_test network_figures_test pad_reader_test sound_test viewer_sdl_test
  decoder_package_test"
nice -n 19 cmake -S "$source_dir" -B "$build_dir" -G Ninja -DCMAKE_BUILD_TYPE=Release "$@"
# shellcheck disable=SC2086
nice -n 19 cmake --build "$build_dir" -j "$jobs" --target $tests ${TARGETS-skylanders_coop coop_probe decode_time}
failed=0
for test in $tests; do
  if "$build_dir/$test" > "$build_dir/$test.log" 2>&1; then
    echo "ok   $test: $(tail -n 1 "$build_dir/$test.log")"
  else
    echo "FAIL $test ($?)"
    cat "$build_dir/$test.log"
    failed=1
  fi
done
exit $failed

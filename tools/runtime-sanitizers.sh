#!/usr/bin/env bash
# Targeted portable instrumentation. Never retry a race or an engine error.
set -euo pipefail
# Optional second argument is an isolated checkout with prefix.patch applied.
# Resolve relative paths before switching to the project root.
trial=
if (( $# > 2 )); then echo "usage: $0 [thread|address] [prefix-trial-dir]" >&2; exit 2; fi
if (( $# == 2 )); then
  trial=$(cd "$2" && pwd -P)
  grep -Fq 'class Feed {' "$trial/labs/compact_allocation.hpp" || { echo "prefix.patch required" >&2; exit 2; }
fi
cd "$(dirname "$0")/.."
case "${1:-thread}" in
  thread) san=thread; export TSAN_OPTIONS=halt_on_error=1 ;;
  address) san=address,undefined; export ASAN_OPTIONS=halt_on_error=1:detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 ;;
  *) echo "expected thread or address" >&2; exit 2 ;;
esac
dest=$(mktemp -d -t meridian-san.XXXXXXXX)
echo "proof=$dest sanitizer=$san"
args=(-G Ninja -DCMAKE_CXX_COMPILER=g++ -DCMAKE_BUILD_TYPE=Debug
  "-DCMAKE_CXX_FLAGS_DEBUG=-g1 -O1 -fno-omit-frame-pointer -fno-pie -fsanitize=$san"
  "-DCMAKE_EXE_LINKER_FLAGS=-no-pie -fsanitize=$san")
jobs=${JOBS:-4}
if [[ -n "$trial" ]]; then
  cmake -S "$trial" -B "$dest/build" "${args[@]}" -DBUILD_TESTING=ON -DMERIDIAN_BUILD_LABS=ON -DMERIDIAN_STRICT=ON >"$dest/config.txt"
  cmake --build "$dest/build" --parallel "$jobs" --target meridian_competition >"$dest/build.txt" 2>&1 || {
    tail -n 48 "$dest/build.txt"; exit 1;
  }
else
  cmake -S . -B "$dest/build" "${args[@]}" -DBUILD_TESTING=ON -DMERIDIAN_BUILD_LABS=ON -DMERIDIAN_STRICT=ON >"$dest/config.txt"
  cmake --build "$dest/build" --parallel "$jobs" --target meridian_core meridian_planet meridian_pixels \
    meridian_runtime_test meridian_entities_test meridian_road_network_test meridian_spatial_queries_test \
    meridian_windows_test meridian_renewal_windows_test meridian_periodic_stream_test meridian_regions_test \
    meridian_flow_reference_test meridian_local_transit_test meridian_matching_test \
    meridian_scheduled_test meridian_paged_test meridian_decision_checks meridian_competition \
    meridian_temporal_lifetime meridian_replay >"$dest/build.txt" 2>&1 || { tail -n 48 "$dest/build.txt"; exit 1; }
  cmake --install "$dest/build" --prefix "$dest/sdk" > "$dest/install.txt"
  cp -R examples/exact_windows "$dest/windows"
  cmake -S "$dest/windows" -B "$dest/windows-build" "${args[@]}" \
    "-DMeridianEngine_DIR:PATH=$dest/sdk/lib/cmake/MeridianEngine" -DCMAKE_FIND_USE_PACKAGE_REGISTRY=OFF \
    -DCMAKE_FIND_USE_SYSTEM_PACKAGE_REGISTRY=OFF >"$dest/windows-config.txt"
  cmake --build "$dest/windows-build" --parallel "$jobs" >"$dest/windows-build.txt" 2>&1 || { tail -n 48 "$dest/windows-build.txt"; exit 1; }
  cp -R examples/runtime_sandbox "$dest/app"
  cmake -S "$dest/app" -B "$dest/app-build" "${args[@]}" -DBUILD_TESTING=ON -DRIVERGATE_STRICT=ON -DRIVERGATE_WINDOW=OFF \
    "-DMeridianEngine_DIR:PATH=$dest/sdk/lib/cmake/MeridianEngine" -DCMAKE_FIND_USE_PACKAGE_REGISTRY=OFF \
    -DCMAKE_FIND_USE_SYSTEM_PACKAGE_REGISTRY=OFF >"$dest/app-config.txt"
  cmake --build "$dest/app-build" --parallel "$jobs" >"$dest/app-build.txt" 2>&1 || { tail -n 48 "$dest/app-build.txt"; exit 1; }
fi
cd "$dest"
runner=()
limit=20
if [[ $san == thread && ${MERIDIAN_TSAN_GDB:-0} == 1 ]]; then
  # WSL2 may load libtsan itself where its allocator reserves memory.
  # A signal is never enough to identify this startup failure. Capture the
  # call stack with ASLR enabled, before deciding whether to retry.
  cat > child.gdb <<'GDB'
set disable-randomization off
set print thread-events off
run
if $_isvoid($_exitcode)
  bt 16
end
GDB
  runner=(gdb -nx -q --batch --return-child-result -x child.gdb --args)
  limit=64
fi
run() {
  local attempt code log
  for ((attempt=1;attempt<=limit;++attempt)); do
    log="$(basename "$1")-$attempt.txt"
    if "${runner[@]}" "$@" >"$log" 2>&1; then
      cat "$log"
      echo "test=$1 attempts=$attempt result=PASS"
      return 0
    else code=$?; fi
    if grep -Eq 'WARNING: ThreadSanitizer:|SUMMARY: ThreadSanitizer:|runtime error:|[Aa]ssertion .*failed' "$log"; then
      cat "$log"
      return "$code"
    fi
    if [[ $san == thread && $code == 66 ]] &&
        grep -E '^FATAL: ThreadSanitizer: unexpected memory mapping 0x[0-9a-f]+-0x[0-9a-f]+$' "$log"; then continue; fi
    if [[ ${#runner[@]} -gt 0 ]] && grep -q '^#0 .*__sanitizer::internal_mmap ' "$log" &&
        grep -q '^#[0-9][0-9]* .*__tsan::InitializeAllocator' "$log" && grep -q '^#[0-9][0-9]* .* in _dl_init ' "$log"; then
      echo "pre_main=tsan_allocator_mapping stack=$log"
      # Keep the three relevant frames in the portable run log, even when
      # the transient build directory is not part of the published kit.
      grep -m 1 '^#0 .*__sanitizer::internal_mmap ' "$log"
      grep -m 1 '^#[0-9][0-9]* .*__tsan::InitializeAllocator' "$log"
      grep -m 1 '^#[0-9][0-9]* .* in _dl_init ' "$log"
      continue
    fi
    cat "$log"
    return "$code"
  done
  echo "test=$1 result=UNAVAILABLE"
  return 77
}
if [[ -n "$trial" ]]; then
  # Four production blocks, partial batches and the independent heap.
  run ./build/meridian_competition 800000 4 6 1 3333 8
  echo "prefix_sanitizer=$san result=PASS"
  exit 0
fi
for target in runtime windows renewal_windows periodic_stream regions flow_reference local_transit matching \
    entities road_network spatial_queries scheduled paged; do
  run "./build/meridian_${target}_test"
done
run ./windows-build/exact_windows
run ./windows-build/exact_streams
run ./windows-build/exact_host
run ./app-build/registration
run ./app-build/river_checks ./app/inputs
# Cover the actual lab adapters as well as the independent SDK programs.
# Cross the gather boundary and a live replay with readback and dual lanes.
run ./build/meridian_decision_checks
run ./build/meridian_competition 80000 4 4 1 33 8
run ./build/meridian_temporal_lifetime 8
run ./build/meridian_replay 600000 4 1 3 1310 8 37 2 --temporal 515815 256 --runtime-ss
echo "sanitizer=$san result=PASS"

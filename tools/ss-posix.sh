#!/usr/bin/env bash
# Run at the repository root with GCC and Clang on Linux (including WSL).
# These targets cover the changes to the portable core and the lab solvers.
set -euo pipefail
cd "$(dirname "$0")/.."
targets=(meridian_local_transit_test meridian_meters_test meridian_scheduled_test
    meridian_settlements_test meridian_workshops_test meridian_long_run_test
    meridian_phase_test meridian_live_test meridian_interchange meridian_replay meridian_competition
    meridian_settlements meridian_allocation_audit_test)
pattern='^(Core\.(local_transit|meters|scheduled)|Labs\.(live|settlements|workshops|long_run|phase|allocation_audit|replay|replay_restart|competition_.*))$'
case "${1:-both}" in
    both) compilers=(gcc clang) ;;
    gcc|clang) compilers=("$1") ;;
    *) echo "usage: bash tools/ss-posix.sh [gcc|clang]" >&2; exit 2 ;;
esac
for name in "${compilers[@]}"; do
    # Use the second toolchain to exercise the portable fallback even
    # on machines where the first toolchain detects AVX2 at runtime.
    cxx=g++
    avx=ON
    if [[ "$name" == clang ]]; then cxx=clang++; avx=OFF; fi
    dest="out/ss-$name"
    mkdir -p "$dest"
    "$cxx" --version | tee "$dest/compiler.log"
    cmake -S . -B "$dest" -G Ninja -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_CXX_COMPILER="$cxx" -DMERIDIAN_BUILD_LABS=ON \
        -DBUILD_TESTING=ON -DMERIDIAN_STRICT=ON -DMERIDIAN_LAB_AVX2="$avx"
    cmake --build "$dest" --parallel 5 --target "${targets[@]}"
    ctest --test-dir "$dest" --output-on-failure --no-tests=error -j 3 \
        -R "$pattern" | tee "$dest/ss-tests.log"
done

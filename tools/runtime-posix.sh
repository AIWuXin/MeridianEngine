#!/usr/bin/env bash
# C++20 portability + source-independent installed clients.
# bash tools/runtime-posix.sh [both|gcc|clang] [directory-with-Windows-evidence]
set -euo pipefail
cd "$(dirname "$0")/.."
source_root=$(pwd -P)
results=$(mktemp -d -t meridian-sdk.XXXXXXXX)
case "$(cd "$results" && pwd -P)/" in
  "$source_root/"*) echo "Set TMPDIR outside the source tree" >&2; exit 2 ;;
esac
echo "proof=$results"
case "${1:-both}" in
  both) compilers=(gcc clang) ;;
  gcc|clang) compilers=("$1") ;;
  *) echo "expected both, gcc or clang" >&2; exit 2 ;;
esac
ref=
if [[ -n "${2:-}" ]]; then ref=$(cd "$2" && pwd -P); fi
jobs=${JOBS:-5}
uname -srm
cmake --version
for which in "${compilers[@]}"; do
  compiler=g++
  avx=ON
  if [[ "$which" == clang ]]; then compiler=clang++; avx=OFF; fi
  b="$results/$which"
  mkdir -p "$b"
  "$compiler" --version | tee "$b/compiler.txt"
  args=(-G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER="$compiler")
  cmake -S "$source_root" -B "$b/build" "${args[@]}" -DBUILD_TESTING=ON -DMERIDIAN_BUILD_LABS=ON \
    -DMERIDIAN_STRICT=ON -DMERIDIAN_LAB_AVX2="$avx" >"$b/config.txt"
  cmake --build "$b/build" --parallel "$jobs" >"$b/build.txt" 2>&1 || { tail -n 70 "$b/build.txt"; exit 1; }
  ctest --test-dir "$b/build" -j 3 --output-on-failure --no-tests=error | tee "$b/tests.txt"
  cmake --install "$b/build" --prefix "$b/installed" >"$b/install.txt"
  # All copied and generated inputs below belong to this new temp dir.
  cp -R examples/consumer "$b/small"
  cp -R examples/exact_windows "$b/windows"
  cp -R examples/runtime_sandbox "$b/rivergate"
  mv "$b/installed" "$b/moved sdk"
  pushd "$b" >/dev/null
  for app in small rivergate windows; do
    flags=(-DRIVERGATE_STRICT=ON -DRIVERGATE_WINDOW=OFF -DBUILD_TESTING=ON)
    if [[ $app == small ]]; then flags=(-DCONSUMER_STRICT=ON -DCHECK_PUBLIC_HEADERS=ON); fi
    if [[ $app == windows ]]; then flags=("-DCMAKE_CXX_FLAGS=-Wall -Wextra -Wpedantic -Werror"); fi
    cmake -S "$app" -B "$app-build" "${args[@]}" \
      "-DMeridianEngine_DIR:PATH=$b/moved sdk/lib/cmake/MeridianEngine" \
      -DCMAKE_FIND_USE_PACKAGE_REGISTRY=OFF -DCMAKE_FIND_USE_SYSTEM_PACKAGE_REGISTRY=OFF \
      -DCMAKE_EXPORT_COMPILE_COMMANDS=ON "${flags[@]}" >"$app-config.txt"
    cmake --build "$app-build" --parallel "$jobs" >"$app-build.txt" 2>&1 || { tail -n 60 "$app-build.txt"; exit 1; }
    ninja -C "$app-build" -t commands >"$app-commands.txt"
    if grep -F "$source_root/" "$app-commands.txt" || grep -F "$b/build/" "$app-commands.txt"; then
      echo 'uninstalled reference' >&2; exit 1
    fi
    grep -Fq "$b/moved sdk/include" "$app-commands.txt"
    grep -Fq 'meridian_core.a' "$app-commands.txt"
    ctest --test-dir "$app-build" -j 2 --no-tests=error --output-on-failure | tee "$app-tests.txt"
  done
  evidence=$b/rivergate-build/evidence
  cli=$b/rivergate-build/rivergate
  if [[ -n "$ref" ]]; then
    # JSONL may use CRLF on Windows. Compare canonical lines and raw saves.
    for f in S0 S1 A B; do cmp "$ref/$f.bin" "$evidence/$f.bin"; done
    for f in A B; do "$cli" --compare "$ref/$f.jsonl" "$evidence/$f.jsonl"; done
    "$cli" --load "$ref/S1.bin" --to 60 --lanes 4 --expect B --trace from-other.jsonl --save from-other.bin
    "$cli" --compare "$ref/B.jsonl" from-other.jsonl --from 8
    cmp "$ref/B.bin" from-other.bin
    echo "cross_target=$which saves=4 streams=2 resumed=1 differences=0"
  else
    ref="$evidence"
  fi
  sha256sum "$evidence/"{S0,S1,A,B}.bin | tee "$b/archives.txt"
  "$b/build/meridian_replay" 100000 4 1 1 260 8 37 0 --export "$b/link.bin" --runtime >"$b/link.txt"
  tail -n 4 "$b/link.txt"
  sha256sum "$b/link.bin"
  if [[ -f "$ref/linked-260.bin" ]]; then
    cmp "$ref/linked-260.bin" "$b/link.bin"
    echo "cross_target=$which linked=100000 tick=260 differences=0"
  fi
  echo "compiler=$which avx2=$avx isolation=PASS result=PASS"
  popd >/dev/null
done

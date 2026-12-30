#!/usr/bin/env bash
# Optional, user-mode counters for this command only. No system-wide
# recording or changes to perf_event_paranoid. Run outside timed trials.
set -euo pipefail
cd "$(dirname "$0")/.."
exe="${1:-out/ss-gcc/meridian_settlements}"
if [[ ! -x "$exe" ]]; then echo "Build meridian_settlements first." >&2; exit 2; fi
if ! command -v perf >/dev/null 2>&1; then
    echo 'hardware_counters=unavailable reason=perf_not_installed'
    exit 77
fi
for flags in 33 289; do
    echo "routes=compact flags=$flags"
    # perf inherits just this command and its workers. Availability and
    # event definitions vary by PMU. Keep perf's scaling information.
    perf stat -e cycles:u,instructions:u,cache-references:u,cache-misses:u \
        -- "$exe" 30000 40 4 1 0 250 1 1 8 0 "$flags"
done

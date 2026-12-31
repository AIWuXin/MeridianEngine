#!/usr/bin/env bash
# Probe user-mode counters and ThreadSanitizer without changing kernel settings.
# A successful probe alone is not a measurement of the engine.
set -euo pipefail
dir=$(mktemp -d -t meridian-probes.XXXXXXXX)
cd "$dir"
uname -srm
g++ --version | head -n 1
if command -v perf >/dev/null; then
  perf stat -e cycles:u,instructions:u,cache-references:u,cache-misses:u -- true 2>&1 || echo 'perf unavailable'
else
  echo 'perf not installed'
fi
cat > events.cpp <<'CPP'
#include <cstdio>
#include <cerrno>
#include <cstring>
#include <linux/perf_event.h>
#include <sys/syscall.h>
#include <unistd.h>
int main() {
    perf_event_attr attr{};
    attr.size=sizeof(attr);
    attr.type=PERF_TYPE_HARDWARE;
    attr.config=PERF_COUNT_HW_CPU_CYCLES;
    attr.disabled=1;
    attr.exclude_kernel=1;
    attr.exclude_hv=1;
    auto fd=syscall(SYS_perf_event_open,&attr,0,-1,-1,0);
    if (fd<0) std::printf("hardware_cycles=unavailable error=%s\n",std::strerror(errno));
    else {std::puts("hardware_cycles=available");close(static_cast<int>(fd));}
}
CPP
g++ -std=c++20 -Wall -Werror events.cpp -o events
./events
cat > threads.cpp <<'CPP'
#include <thread>
int main() {
    int v=1;
    std::thread t([&]{v=0;});
    t.join();
    return v;
}
CPP
for mode in default nopie; do
  extra=()
  if [[ $mode == nopie ]]; then extra+=(-no-pie -fno-pie); fi
  g++ -std=c++20 -O1 -g -pthread -fsanitize=thread "${extra[@]}" threads.cpp -o threads
  if ./threads 2>&1; then echo "tsan_$mode=available"; else echo "tsan_$mode=unavailable exit=$?"; fi
done

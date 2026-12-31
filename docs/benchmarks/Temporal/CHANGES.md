# 0.5.0 引擎源码差量

[验收结论](../../TEMPORAL-REPORT.md) · [接入 SDK](../../TEMPORAL.md) · [复现命令](README.md) · [失败实验与补丁](EXPERIMENTS.md)

从审查基准 `1e535d5b949a6b84f6c53eb436f7830db181475f` 到集成验证源 `ffd3723661164b0f0ede6685871d99fc7ce3fdaf`，构建、引擎、客户端、实验和测试的非 Markdown 源文件共 **72** 个，增加 **5,642** 行，删除 **306** 行。以 Git 的 numstat 统计。v0.4.0 与审查基准仅差 README。手册、校验脚本和发布工具另列。

主要性能实验用 `274cafa653cdd8edbfce41f9faac4b1c915dd120`，当时为 70 个文件，增加 5,424 行，删除 306 行。`696ff5f804c3571baac1581ab50f077cd190d04c` 增加了变速宿主示例和 Windows 逐路绑定。随后 `ffd3723` 在同三个实验文件中加入乡镇按核类型分组的选项。三者的构建入口、SDK 头文件、库实现和测试源码完全一致。下表给出主要性能实验后全部受测源码差量，后续各节列出相对审查基准的总差量。

| 从 274cafa 到 ffd3723 | 增加 | 删除 | 用途 |
| --- | ---: | ---: | --- |
| [examples/exact_windows/CMakeLists.txt](../../../examples/exact_windows/CMakeLists.txt) | 2 | 1 | 声明第三个客户端 |
| [examples/exact_windows/host.cpp](../../../examples/exact_windows/host.cpp) | 138 | 0 | 用安装版 Core 演示变速、暂停和交付 |
| [labs/combined.cpp](../../../labs/combined.cpp) | 8 | 3 | 无画面布局参数 |
| [labs/lane_placement.hpp](../../../labs/lane_placement.hpp) | 52 | 0 | 从可用核拓扑生成每路的掩码 |
| [labs/replay.cpp](../../../labs/replay.cpp) | 23 | 1 | 将同一布局应用于受测回放 |

复核需要相应 Git 历史。前两条 diff 分别列出总差量和五项后续改动，接下来两条命令应无输出且返回零。最后两条列出工具和所有路径。

```powershell
$code = 'CMakeLists.txt','cmake','examples','include','src','labs','tests',':(exclude)**/*.md'
git diff --numstat 1e535d5 ffd3723 -- $code
git diff --numstat 274cafa ffd3723 -- $code
git diff --exit-code 274cafa ffd3723 -- CMakeLists.txt cmake include src tests
git diff --exit-code ffd3723 HEAD -- $code
git diff --stat 1e535d5 HEAD -- tools
git diff --name-status 1e535d5 HEAD
```

## SDK 与构建

版本 0.5.0，Runtime API 2。声明公开头文件、实验程序、新测试及相应导出属性。

| 源码 | 增加 | 删除 |
| --- | ---: | ---: |
| [CMakeLists.txt](../../../CMakeLists.txt) | 43 | 2 |
| [cmake/MeridianEngineConfig.cmake.in](../../../cmake/MeridianEngineConfig.cmake.in) | 3 | 3 |
| 小计，2 个文件 | 46 | 5 |

## 公开头文件

时间、窗口和流声明位于 Core。其余能力可以独立采用。业务代码仍需对资源所有权、批处理的任意前缀、外部消息和观察边界负责。

| 源码 | 增加 | 删除 |
| --- | ---: | ---: |
| [include/meridian/accrual.hpp](../../../include/meridian/accrual.hpp) | 2 | 0 |
| [include/meridian/executor.hpp](../../../include/meridian/executor.hpp) | 15 | 0 |
| [include/meridian/local_transit.hpp](../../../include/meridian/local_transit.hpp) | 7 | 0 |
| [include/meridian/matching.hpp](../../../include/meridian/matching.hpp) | 8 | 0 |
| [include/meridian/membership.hpp](../../../include/meridian/membership.hpp) | 19 | 0 |
| [include/meridian/periodic_meters.hpp](../../../include/meridian/periodic_meters.hpp) | 21 | 0 |
| [include/meridian/renewal_wheel.hpp](../../../include/meridian/renewal_wheel.hpp) | 66 | 5 |
| [include/meridian/routes.hpp](../../../include/meridian/routes.hpp) | 2 | 0 |
| [include/meridian/runtime.hpp](../../../include/meridian/runtime.hpp) | 97 | 0 |
| [include/meridian/scheduled.hpp](../../../include/meridian/scheduled.hpp) | 38 | 9 |
| [include/meridian/time.hpp](../../../include/meridian/time.hpp) | 14 | 0 |
| [include/meridian/transit.hpp](../../../include/meridian/transit.hpp) | 25 | 0 |
| [include/meridian/window_stream.hpp](../../../include/meridian/window_stream.hpp) | 54 | 0 |
| 小计，13 个文件 | 368 | 14 |

## 引擎实现

调度、事件归并、工作线程、通勤求解与成员变更使用通用数据结构。引擎不识别居民、人口规模或城市配置。

| 源码 | 增加 | 删除 |
| --- | ---: | ---: |
| [src/accrual.cpp](../../../src/accrual.cpp) | 4 | 1 |
| [src/direction_data.hpp](../../../src/direction_data.hpp) | 23 | 0 |
| [src/executor.cpp](../../../src/executor.cpp) | 108 | 7 |
| [src/local_transit.cpp](../../../src/local_transit.cpp) | 114 | 29 |
| [src/matching.cpp](../../../src/matching.cpp) | 5 | 0 |
| [src/membership.cpp](../../../src/membership.cpp) | 119 | 25 |
| [src/routes.cpp](../../../src/routes.cpp) | 7 | 0 |
| [src/runtime.cpp](../../../src/runtime.cpp) | 397 | 49 |
| [src/transit.cpp](../../../src/transit.cpp) | 314 | 16 |
| 小计，9 个文件 | 1091 | 127 |

## 仓库外客户端

原客户端更新查包版本。三个窗口示例只链接安装后的 Core。Windows 沙盒保留独立规则与自身的存档版本。

| 源码 | 增加 | 删除 |
| --- | ---: | ---: |
| [examples/consumer/CMakeLists.txt](../../../examples/consumer/CMakeLists.txt) | 1 | 1 |
| [examples/exact_windows/CMakeLists.txt](../../../examples/exact_windows/CMakeLists.txt) | 17 | 0 |
| [examples/exact_windows/host.cpp](../../../examples/exact_windows/host.cpp) | 138 | 0 |
| [examples/exact_windows/main.cpp](../../../examples/exact_windows/main.cpp) | 98 | 0 |
| [examples/exact_windows/streams.cpp](../../../examples/exact_windows/streams.cpp) | 119 | 0 |
| [examples/runtime_sandbox/CMakeLists.txt](../../../examples/runtime_sandbox/CMakeLists.txt) | 3 | 3 |
| [examples/runtime_sandbox/main.cpp](../../../examples/runtime_sandbox/main.cpp) | 1 | 1 |
| [examples/runtime_sandbox/trace.cpp](../../../examples/runtime_sandbox/trace.cpp) | 1 | 1 |
| [examples/runtime_sandbox/window.cpp](../../../examples/runtime_sandbox/window.cpp) | 1 | 1 |
| 小计，9 个文件 | 379 | 7 |

## 实验与独立参考

保留原有逐步通路。注册适配器、负载布局、固定通勤规则、分配输入、份额、计时器和核对程序均在实验层。

| 源码 | 增加 | 删除 |
| --- | ---: | ---: |
| [labs/allocation_audit.hpp](../../../labs/allocation_audit.hpp) | 102 | 0 |
| [labs/city_streams.hpp](../../../labs/city_streams.hpp) | 93 | 0 |
| [labs/combined.cpp](../../../labs/combined.cpp) | 96 | 2 |
| [labs/compact_allocation.hpp](../../../labs/compact_allocation.hpp) | 64 | 14 |
| [labs/competition.cpp](../../../labs/competition.cpp) | 70 | 8 |
| [labs/decision_checks.cpp](../../../labs/decision_checks.cpp) | 81 | 0 |
| [labs/lane_placement.hpp](../../../labs/lane_placement.hpp) | 52 | 0 |
| [labs/observe.cpp](../../../labs/observe.cpp) | 220 | 48 |
| [labs/population.hpp](../../../labs/population.hpp) | 47 | 0 |
| [labs/regional_fabric.hpp](../../../labs/regional_fabric.hpp) | 28 | 4 |
| [labs/registered_scenario.hpp](../../../labs/registered_scenario.hpp) | 225 | 18 |
| [labs/replay.cpp](../../../labs/replay.cpp) | 119 | 20 |
| [labs/replay_check.hpp](../../../labs/replay_check.hpp) | 8 | 1 |
| [labs/scenario.hpp](../../../labs/scenario.hpp) | 26 | 13 |
| [labs/settlements.cpp](../../../labs/settlements.cpp) | 6 | 0 |
| [labs/settlements.hpp](../../../labs/settlements.hpp) | 142 | 2 |
| [labs/ss_options.hpp](../../../labs/ss_options.hpp) | 3 | 2 |
| [labs/temporal.hpp](../../../labs/temporal.hpp) | 70 | 0 |
| [labs/temporal_clock.hpp](../../../labs/temporal_clock.hpp) | 165 | 0 |
| [labs/temporal_endpoints.cpp](../../../labs/temporal_endpoints.cpp) | 162 | 0 |
| [labs/temporal_history.hpp](../../../labs/temporal_history.hpp) | 103 | 0 |
| [labs/temporal_lifetime.cpp](../../../labs/temporal_lifetime.cpp) | 88 | 0 |
| [labs/temporal_parts.cpp](../../../labs/temporal_parts.cpp) | 147 | 0 |
| [labs/temporal_probe.cpp](../../../labs/temporal_probe.cpp) | 271 | 0 |
| [labs/window_receipts.hpp](../../../labs/window_receipts.hpp) | 58 | 0 |
| [labs/worker_placement.hpp](../../../labs/worker_placement.hpp) | 32 | 4 |
| [labs/workshops.hpp](../../../labs/workshops.hpp) | 28 | 9 |
| 小计，27 个文件 | 2506 | 145 |

## 自动测试

覆盖终点、并发、时钟、任意前缀、路网变更、恢复与错误注入。

| 源码 | 增加 | 删除 |
| --- | ---: | ---: |
| [tests/directions.cpp](../../../tests/directions.cpp) | 10 | 4 |
| [tests/flow_reference.cpp](../../../tests/flow_reference.cpp) | 170 | 2 |
| [tests/foundation.cpp](../../../tests/foundation.cpp) | 11 | 0 |
| [tests/local_transit.cpp](../../../tests/local_transit.cpp) | 54 | 0 |
| [tests/matching.cpp](../../../tests/matching.cpp) | 7 | 0 |
| [tests/periodic_stream.cpp](../../../tests/periodic_stream.cpp) | 80 | 0 |
| [tests/regions.cpp](../../../tests/regions.cpp) | 57 | 0 |
| [tests/renewal_windows.cpp](../../../tests/renewal_windows.cpp) | 85 | 0 |
| [tests/replay_restart.cmake](../../../tests/replay_restart.cmake) | 4 | 1 |
| [tests/scheduled.cpp](../../../tests/scheduled.cpp) | 40 | 1 |
| [tests/temporal_negative.cmake](../../../tests/temporal_negative.cmake) | 12 | 0 |
| [tests/windows.cpp](../../../tests/windows.cpp) | 722 | 0 |
| 小计，12 个文件 | 1252 | 8 |

## 工具与交付

* [temporal.ps1](../../../tools/temporal.ps1) 和 [temporal-all.ps1](../../../tools/temporal-all.ps1) 负责分组和串行复现。[runtime-bench.ps1](../../../tools/runtime-bench.ps1) 保留旧套件，并可分别传入 0.3 与 0.4 的安装来源。
* [check-temporal.cjs](../../../tools/check-temporal.cjs) 逐份验证并打包日志，[temporal-report.cjs](../../../tools/temporal-report.cjs) 核对组合、版本、硬件和完整证据，[temporal-charts.cjs](../../../tools/temporal-charts.cjs) 生成表格和图。[check-temporal-legacy.cjs](../../../tools/check-temporal-legacy.cjs) 复核旧套件重测，[check-temporal-platform.cjs](../../../tools/check-temporal-platform.cjs) 核对跨编译器、跨版本与检测器结果。[temporal-difference.cjs](../../../tools/temporal-difference.cjs) 用两种独立参考复跑最短的漏事件用例，并核对取消注入后的成功路径。[temporal-allocation-trials.cjs](../../../tools/temporal-allocation-trials.cjs) 单独验证每日名额实验。[check-temporal-repeats.cjs](../../../tools/check-temporal-repeats.cjs) 对比不同窗口上限、两轮未改动的分配程序与实验程序，逐项重算[复测表格](CONFIRMATION.md)。[test-temporal.cjs](../../../tools/test-temporal.cjs) 通过修改实际日志检查拒绝路径。
* 安装与搬迁分别使用 [runtime.ps1](../../../tools/runtime.ps1)、[temporal-sdk.ps1](../../../tools/temporal-sdk.ps1)、[verify-windows.ps1](../../../tools/verify-windows.ps1) 和 [verify-rule.ps1](../../../tools/verify-rule.ps1)。[verify-upgrade.ps1](../../../tools/verify-upgrade.ps1) 通过两个已发布接口分别重建外部应用，双向核对运行时档与事件。[runtime-posix.sh](../../../tools/runtime-posix.sh) 与 [runtime-sanitizers.sh](../../../tools/runtime-sanitizers.sh) 检查非 Windows 实现。
* [package-runtime.ps1](../../../tools/package-runtime.ps1) 从经过核对的已安装库和独立查看器构建交付包。[sdk-manual.cjs](../../../tools/sdk-manual.cjs) 重写包内本地链接，从代码块生成可独立编译的手册项目，[guide.cjs](../../../tools/guide.cjs) 提供离线阅读入口。[runtime-tour.cjs](../../../tools/runtime-tour.cjs) 分开呈现实测和复测，[verify-package.cjs](../../../tools/verify-package.cjs) 核对生成后的离线章节和文件链接。其他边界、运行时和历史日志检查仍由原有检查器负责。

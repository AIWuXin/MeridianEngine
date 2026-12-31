# Meridian 运行时 SDK 接入与迁移

**Meridian Engine 0.5.0** 延续 0.4.0 的逐步调度，新增可选的[精确时间窗口](TEMPORAL.md)。引擎提供系统顺序、时钟、实体、路网、计量、账本与存档。人口、职业、资源含义、地图和配方属于应用。

[独立沙盒](../examples/runtime_sandbox/README.md) · [0.5 时间推进验收](TEMPORAL-REPORT.md) · [0.4 验收结果](RUNTIME-REPORT.md) · [测量复现](benchmarks/Temporal/README.md) · [原 SS 时序](SS-CONTRACT.md)

## 从空目录接入

Windows x64 使用 VS 2022 的 C++ 工具、CMake 3.22 或更高版本。Linux 使用 C++20、线程库和 CMake。若已有交付包，直接将 `sdk` 和 `Rivergate` 复制到新目录。引擎源码、实验目标和网络都不需要。若从本仓库生成这两个目录，可在 PowerShell 7 中运行下列命令。

```powershell
$root = Join-Path ([IO.Path]::GetTempPath()) ("meridian-" + [guid]::NewGuid())
cmake -S . -B out/runtime -G "Visual Studio 17 2022" -A x64 -DMERIDIAN_STRICT=ON
if ($LASTEXITCODE) { throw "configure" }
cmake --build out/runtime --config Release --parallel 6
if ($LASTEXITCODE) { throw "build" }
cmake --install out/runtime --config Release --prefix "$root/sdk"
if ($LASTEXITCODE) { throw "install" }
Copy-Item examples/runtime_sandbox "$root/Rivergate" -Recurse
Set-Location $root
```

只需要调度的程序可从 [registration.cpp](../examples/runtime_sandbox/registration.cpp) 开始。将它放到新建的 `starter` 文件夹，在旁边写入以下 `CMakeLists.txt`。

```cmake
cmake_minimum_required(VERSION 3.22)
project(Starter LANGUAGES CXX)
find_package(MeridianEngine 0.5.0 EXACT CONFIG REQUIRED COMPONENTS Core)
get_target_property(api Meridian::Core MERIDIAN_RUNTIME_API)
if(NOT api OR api LESS 2)
    message(FATAL_ERROR "Core Runtime API 2 required")
endif()
add_executable(starter registration.cpp)
target_link_libraries(starter PRIVATE Meridian::Core)
```

从包含 `starter` 和 `sdk` 的父目录执行。示例检查三项外部系统颠倒注册顺序，在一条和四条执行通道上连续十步的事件和规范档逐字节相同。所有头都由导出目标提供。

```powershell
$sdk = (Resolve-Path sdk).Path
cmake -S starter -B starter-build -G "Visual Studio 17 2022" -A x64 "-DMeridianEngine_DIR:PATH=$sdk/lib/cmake/MeridianEngine" -DCMAKE_FIND_USE_PACKAGE_REGISTRY=OFF -DCMAKE_FIND_USE_SYSTEM_PACKAGE_REGISTRY=OFF
if ($LASTEXITCODE) { throw "configure" }
cmake --build starter-build --config Release
if ($LASTEXITCODE) { throw "compile" }
./starter-build/Release/starter.exe
if ($LASTEXITCODE) { throw "registration" }
```

## 注册系统、输入和观察

[Runtime 公共声明](../include/meridian/runtime.hpp) 使用单一模拟所有者。以下片段沿用示例中保存一个 64 位整数的 `number` 编解码函数。`RuntimeConfig` 依次给出种子、规则签名、总路数和独立组路数。总路数包括调用方，多个执行组各用自己的 `Executor`。

```cpp
using namespace meridian;
Runtime world({17, 9, 4, 2});
number(world, 1);
number(world, 2);
world.system({20, {}, {1}, {}, {10}, Trigger::on(1)}, [](const StepView& v) {
    for (const auto& cmd : v.commands()) {
        if (cmd.event.payload != 1) continue;
        if (cmd.arguments.size() != 1) throw std::invalid_argument("quantity");
        v.write<Number>(1) += cmd.arguments.front();
        v.emit(1);
    }
});
world.system({10, {}, {1}}, [](const StepView& v) { v.write<Number>(1) *= 2; });
world.system({30, {}, {2}, {}, {}, Trigger::every(2), Partition::independent},
    [](const StepView& v) { v.write<Number>(2) += v.sample(123); });
world.start();
const std::uint32_t units = 3;
const Command order{{1, 0, 0, 0, 1}, {&units, 1}};
if (!world.submit(std::span{&order, 1})) throw std::runtime_error("rejected");
world.pause();
if (!world.step()) throw std::runtime_error("stopped");
const auto image = world.freeze();  // boundary 1, the command is still pending
world.pause(false);
if (world.advance(9) != 9) throw std::runtime_error("incomplete");
world.inspect([](const BoundaryView& v) {
    std::cout << v.tick() << " " << v.read<Number>(1) << "\n"; // 10 1536
});
world.restore(image);
```

- `SystemSpec` 的顺序为 `id, reads, writes, after, before, trigger, group, revision`。标识和版本非零。预先注册资源，启动后关闭注册。最多 1024 个系统、256 条执行通道。建议为每种数据指定一个写入系统，或用显式依赖描述交接。
- 先检查资源与依赖，再做拓扑排序。多个候选均可执行时，取系统 ID 最小者。依赖环报告闭环。组内冲突按该顺序串行，组间存在先后依赖或写冲突时，两组合并并记录 `stats().fallback` 和 `fallback_steps`。不存在主组或只有一路时也能执行。
- 默认每步调用。`Trigger::every(p,offset)` 在 `t % p == offset` 时运行。`Trigger::on(op)` 在该步至少有一条匹配命令时运行一次。回调收到整批命令，需自行筛选。对外事件由应用在后续边界显式转为输入，系统不会递归触发。
- 命令按 `(tick, phase, source, sequence)` 排序，payload 与参数不参与去重。提交复制参数。迟到、重复、超限或目标为 `UINT64_MAX` 时整批拒绝。单条最多 65,536 个 32 位字，队列总计最多 1,000,000 条、16,777,216 个字。业务值在应用层验收。
- 使用 `step` 和 `advance` 时，主组和独立组最多重叠一个逻辑步。每个组内部串行调用系统，系统可把互不相交的区间交给 `workers().run`。回调内先取得读写引用，再分区。禁止工作线程重入同一个执行器、跨步保留引用、把 `StepView` 传给其他线程。陈旧视图调用会抛错，裸引用的寿命由 C++ 使用者负责。外部捕获对象也必须遵守相同分区规则。
- 动态结构变更应由独占阶段在边界提交。并发任务只形成私有结果，用持久对象 ID 和本地序号合并。随机数键来自种子、系统、逻辑步、对象及抽样序号。事件按静态计划的相位及系统内发出顺序发布。`events()` 只保留上一个完整步的结果，需要全程记录时逐步读取，或收集 `advance_window` 返回的完整有序事件。
- `advance(n)` 在暂停或停止请求时返回实际推进数，始终逐步推进。`step()` 可在暂停时单步。墙钟、显示快照和镜头不推进时钟。`request_stop()` 在提交间生效，窗口内不打断系统写入。所有者退出并汇合后销毁实例。推进期间其他线程仅使用 `now / pause / paused / request_stop / stop_requested`，其余重入请求会被拒绝。

## 完整边界与恢复

`inspect` 在一个所有权保护区间内同时读取资源、时钟、种子、上步事件和待执行命令。`BoundaryView` 只在同步回调内使用。界面应复制需要的字段或持有不可变索引，例如 [Rivergate 的 View](../examples/runtime_sandbox/state.cpp)。

`freeze` 在所有者线程写出完整规范字节。返回的 `RuntimeImage` 可独立交给后台线程调用 `save`，以临时文件和原子替换发布。大世界冻结的内存与编码成本由宿主承担，建议使用现有分页冻结路径。沙盒小档的后台写盘耗时与联动实验大档各自独立。

资源的编码器和解码器按 ID 升序依次处理，各自消耗至少一个递增的块标签。变量状态必须存入托管资源。解码器收到存档中的资源版本，可显式转换自己支持的旧版。未来版本、规则签名或系统描述不符均拒绝。保存内容含种子、下一逻辑步、排序后的待执行命令、完整上步事件、系统契约及各资源的状态。线程预算、分组提示、统计、显示缓存和暂停状态不入档。

可在 `start` 前注册一次 `check_restore`，在所有候选资源解码和档案校验结束后，核对跨资源约束。回调抛错则原世界不变。回调只能检查候选值，不应修改外部对象。成功后才交换整组资源和队列，重置停止请求。系统回调异常时等待所有分支汇合。多个分支失败时，按失败回调的起始步和静态计划顺序选择异常。批回调以区间起点记时。禁止读取、发布或继续推进未完成的世界。此时从最近的完整档恢复。运行时不承诺回滚外部 I/O。

## 实体与地理

| 对象 | 接入约定 |
| --- | --- |
| [Entities](../include/meridian/entities.hpp) | 每张独立表由应用分配不同的非零 domain。短期句柄含域、槽与代次。档案和历史引用使用域与单调的 64 位 serial。分支副本共享同一身份空间，跨世界记录应另带世界或分支标识。 |
| [PagedTable](../include/meridian/paged_table.hpp) | 活跃代次为奇数，删除后失效，再用时再次递增。最大代次删除后留下零墓碑，永不重新入空闲栈。页和空闲栈可保留供下一批复用。只读快照保留旧页，释放最后一个快照后页才可回收。 |
| `EntityBatch` | 所有句柄指向输入版本。退役按槽排序，创建按输入顺序分配身份。新建对象的组件及连边使用返回的新句柄，在后续批次提交。重复删除、自环、无效端点、不同值的重复设置、针对已退役对象的操作拒绝整批。相同设置去重。 |
| [Membership](../include/meridian/membership.hpp) | 每个存活实体只有一个排他归属。迁移验证原组，再原子更新反向索引。整数稀疏组件和有向多对多关系用非零类型 ID。双向联系在一批内写两条边。删除清理组件及两个方向的边。 |
| `EntityView` | 复制快照固定一个版本。槽序稳定遍历，邻接按类型和对端槽升序，类型筛选 0 表示全部。`membership()` 借用引用只在该快照存活期间有效。 |
| [SurfaceIndex](../include/meridian/surface_index.hpp) | 固定版本允许多读者各自持有输出缓冲。半径查询按地表弧长米，K 近邻按单位弦长平方、再按稳定 ID 升序。区域为闭球冠的交，边界容差 2e-15，空区域条件表示全球。按分类位相交过滤。增量覆盖层处理移动、删除与接缝，非空编辑加一版，压实不改变版本。 |

球面距离与路网成本分开使用。跨模块由应用在一个完整边界封装实体版本、路网版本和地表版本。双岸示例以快照边界重建地理显示索引。数据管理器没有自行选择单位、地图或人口密度。

## 路网、设施与库存

1. 在指定逻辑步提交编辑命令。在独占写阶段用 [RoadNetwork](../include/meridian/road_network.hpp) 的 `preview` 核对修订号、端点、通行时间和 ID。预览不写入。通过后用相同输入 `apply`。放置设施另用 `SiteGrid::preview / apply` 验证占地，冲突时也不消耗实体 ID。
2. 已进入道路的行程保留进入时的离开步。排队和阻塞行程保留等待年龄与优先级，在可能受影响的起点重新寻路。未出发的命令在到期后看新路网。道路使用递增、永久不复用的应用 ID，移除后保留关闭槽供在途退出和历史记录。指向已删除道路的新操作明确失败。
3. 修改既有边时，保守收集能沿开放前缀到达该边起点的节点。打开捷径也使用此范围。新增拓扑会在当前服务区重建邻接表，保留原有内部链接号。`RoadResult` 输出候选起点、涉及分区、缓存失效项、重排数、退回原因和墙钟纳秒。`invalidated_entries` 是目的地缓存中的节点条目，`replanned` 是交给下一步重排的行程。局部编辑仍会查看活跃排队边和阻塞表。没有跨全星球扫描移动中的居民。
4. 新增、关闭、重开、修改容量和移除由应用命令定义。编辑之后若时间已推进，用新的反向命令或恢复此前完整档重放。单独回滚道路会破坏到货和库存因果。当前接口适用于静态成本，班次网络另见 [服务与时刻表](SERVICES.md)。
5. 一个 [Ledger](../include/meridian/ledger.hpp) 指令至多 16 条转移腿。发行总额固定，生产需在同一指令内列明原料转入消耗账户和产品由源账户转出。多条指令按事件键裁定，每条独立成功或失败。需要整体原子性时不能自动拆分超限交易。沙盒对在途预留、待生产和发行主体限制删除。其余对象先删除，再按命令顺序处理购买。每批结束复核账户、票据、行程与对象的对应。

## 从原有联动实验迁移

[五个系统的适配器](../labs/registered_scenario.hpp) 只在实验程序内。星球大档已有自己的快照、时钟和输入日历，使用 5 个 `channel` 描述资源所有权并调用同一个公开调度器。通道模式与托管资源互斥，不允许把宿主数据漏存为一份空的运行时档。宿主完成解码和业务核验后在屏障处重设执行提示，再 `resume_external` 对齐逻辑边界。通道只检查声明，宿主捕获的原始指针和访问关系仍由宿主审计。

逐步路径按名册、城市、区域、工坊的计划顺序执行。窗口路径允许隔离的名册与区域工作重叠。城市把每步到达记录复制进 `WindowStream`，工坊只读取自己正在处理的那一步。城市在步 t 放行，工坊在边界 t+1 先结算到期再消费到岗，新成员从下一区间贡献。城市到岗数据保留到消费完毕。乡镇组的通勤者区间固定，迁移排除这些人的所有权。扩展跨区迁移时需在汇合后切换所有权版本，或把两组放在同一计划顺序中。不能同时写同一执行器或共享可变索引。

| 通用能力 | 前提与回退 |
| --- | --- |
| [RenewalWheel](../include/meridian/renewal_wheel.hpp) | 每个稠密 ID 只有一项有效预约，允许的最大延迟包含端点。先读 `due()`，按递增 ID 提交恰好一批绝对下次时刻。重复、越界和非法延迟拒绝。需要取消、多事件或长延迟时用 `Calendar`，在屏障转移未决事件。 |
| [PeriodicMeters](../include/meridian/periodic_meters.hpp) | 设周期 P，首次到期 first 在 1 到 P。每步速度为 1 到 65535，0 ≤ unused < speed。目标为 `P × speed − unused`。边界 t 的值为 `((t % P + P − first) % P) × speed`。只在已有量表与公式完全相符时激活，固定行命中后立即重启。激活失败保留原求解器。修改固定行成功时物化全部量表并返回通用模式，应用须显式继续重启。用 `rejected_rules()`、`interrupted_rules()` 查原因次数。 |
| [LocalTransit](../include/meridian/local_transit.hpp) | `prefer_two_queues` 为可替换的队列选择，`restart_empty` 只复用空网络，恢复后重新设置。预约和优化不得进入业务签名。 |
| [MeterState](../include/meridian/meters.hpp) | 固定行和可变行在保存时都展开为通用行。加载者先恢复一般状态，再验证能否启用公式。 |

## 兼容范围

将旧项目的包版本更新为 `MeridianEngine 0.5.0 EXACT` 并在新目录配置。组件边界保持不变。`Meridian::Core` 暴露 `MERIDIAN_RUNTIME_API=2`。静态库、头文件和配置须来自同一安装，更新后重新链接客户端。旧 0.3.0 没有新接口。旧联动档仍走原归档格式，旧档往返与本轮新增运行时档是两项独立验收。更改系统语义、参数解释或配方时应同时修订规则签名。更改资源编码时提高资源版本，并显式实现兼容转换。

完整仓库在 Windows 上可从根目录执行 `./tools/runtime.ps1 -Window -RuleChange`。它会按严格警告构建、运行 CTest 和 Node 检查、验证原 18 个客户端、搬迁安装包并重新构建、比较回放、测量诊断开销，最后只更改外部应用的规则。输出路径按运行生成。详见 [复现实验](benchmarks/Runtime/README.md)。

# 精确时间窗口 · Runtime API 2

适用于 Meridian Engine 0.5.0，C++20，目标 `Meridian::Core`。
[运行时与存读](RUNTIME.md) · [独立示例](../examples/exact_windows/README.md) · [SS 时序](SS-CONTRACT.md) · [测量结果](TEMPORAL-REPORT.md)

## 先跑一个不依赖引擎源码的程序

下载 Windows SDK ZIP 后，可在解压目录运行 `./verify-windows.ps1`。加上 `-WithManual` 还会构建 `manual` 目录中的项目，它把本章的三个 C++ 片段、闹钟资源和 SDK 首页的 CMake 片段组合成一个完整程序。若从源码构建，将安装树和 `examples/exact_windows` 分别复制到一个新目录，命名为 `sdk` 和 `exact_windows`。
手动构建时，从 `sdk` 和 `exact_windows` 的共同父目录执行下列命令。示例的 CMake 项目只查找已安装的 Core 和它声明的依赖。

```powershell
$package = (Resolve-Path ./sdk/lib/cmake/MeridianEngine).Path
cmake -S exact_windows -B build -G "Visual Studio 17 2022" -A x64 "-DMeridianEngine_DIR=$package"
if ($LASTEXITCODE) { throw 'configure' }
cmake --build build --config Release
if ($LASTEXITCODE) { throw 'build' }
ctest --test-dir build -C Release --no-tests=error --output-on-failure -V
if ($LASTEXITCODE) { throw 'examples' }
```

* [闹钟](../examples/exact_windows/main.cpp) 中，命令所属步为 37。第一次调用停在 37，闹钟仍定在 90。处理命令后在 50、140、230 响铃。推进 250 步只需 4 次系统回调。移除声明后仍然逐步得到相同的四条事件。
* [计数器](../examples/exact_windows/streams.cpp) 演示单向依赖。四路实例在边界 97 保存，单路实例读回，步 151 重置计数。与独立逐步调用逐事件比较，并在每次提交后校验最后一批事件与完整存档字节。513 步得到 1,026 条事件，分 5 次提交。
* [变速主循环](../examples/exact_windows/host.cpp) 将 `FixedClock`、`advance_window_into` 和 `ScheduledTask` 接起来。每帧最多处理 20 步，每次提交上限 8 步。积压时间保留到后续帧，后台结果在第 120 步生效。

从源码验收可运行 `./tools/temporal-sdk.ps1 -Build out/temporal -Destination "$env:TEMP/meridian-$([guid]::NewGuid())" -WithDebug`。
脚本在仓库外先安装，再改名搬迁，禁用 CMake 包注册表，分别编译并运行两个配置。需要已配置的 VS 2022 x64 构建树。

## 从 0.4 逐步迁移

1. 保留逐步系统回调和存档编码，更新 `find_package(MeridianEngine 0.5.0 EXACT CONFIG REQUIRED COMPONENTS Core)` 并重编客户端。导出目标的 `MERIDIAN_RUNTIME_API` 应为 2。C++ 二进制布局可能变化。
2. 用 `step()` 留一条独立参考。将需要每一步观察的调用保留为 `step`、`advance` 或 `advance_window(n,true)`。普通 `advance(n)` 仍循环逐步执行。
3. 先给各系统声明保守边界，模式保持 `ordered`。再逐个启用无动作、批处理、并行或单向流。缺一份证明，整次请求退回一步。外部变化无法提前界定时直接返回当前边界。
4. 保持系统描述、业务版本、规则、种子、命令键和存档资源相同。窗口声明、调度提示、流缓存、派工号和性能统计都不进存档。完整恢复后重建派生缓存。禁用时可随时切回普通步进，或重建实例时移除声明。

如果同时保留了可信的两个版本的 Windows SDK 包，在 0.5.0 的解压目录执行 `./verify-upgrade.ps1 -PreviousKit ../kit-040`。脚本还会从旧示例单独复制一份应用，只改变其 CMake 版本约束，核对重编后的存档与轨迹。迁移自己的应用时，选择至少一个命令尚未生效的边界、一个在途边界和一个到期边界。分别在新旧版本读入、立即重存，再用不同的路数续跑。检查有序事件和所有可见资源。

### 一个安全的宿主循环

```cpp
#include <meridian/runtime.hpp>
#include <algorithm>
#include <vector>

using namespace meridian;

void pump(Runtime& sim, Tick target, Tick save_at, std::vector<Event>& log) {
    const Tick end = std::min(target, save_at); // 调用者负责在这个边界保存
    WindowResult result;   // 每次调用重用事件缓冲区
    while (sim.now() < end) {
        sim.advance_window_into(result, end - sim.now());
        if (!result.steps) break;              // 暂停或停止
        log.insert(log.end(), result.events.begin(), result.events.end());
    }
}
```

`advance_window(limit, observe_each=false)` 的入参是**剩余步数**，每次最多提交一段。它直接返回 `WindowResult`。上例中的 `advance_window_into(result,limit,observe_each=false)` 语义相同，适合长时间复用事件向量。两种方式均可用下面的字段。

| 成员 | 用途 |
| --- | --- |
| `first`、`end()`、`steps` | 起点、终点和已提交步数。零步时起点等于终点 |
| `cut`、`limited_by` | 截断原因与给出最紧约束的系统 ID。宿主限制、命令、全局降级等返回 ID 0。约束同样紧时保留先到者 |
| `events`、`events_at(t)` | 全段有序事件和其中某一逻辑步的只读视图。无事件的合法步返回空视图，区间外抛出 `std::out_of_range` |

`events_at` 的视图借用当前结果，不能跨下一次写入、移动或销毁。输出对象仅供所有者线程使用，系统回调不得读取或改写。若系统执行或合并抛错，丢弃本次结果，恢复上一份完整存档后再推进。

`declare_window(id, probe, batch)` 的探针 `probe(const BoundaryView&, Tick proposed_end)` 接受和返回的都是**绝对边界**。先注册 `system`，在 `start` 前注册探针。例子假定资源 1 的整个可变状态都在 `Alarm` 中。

```cpp
sim.declare_window(10, [](const BoundaryView& world, Tick end) {
    const Tick due = world.read<Alarm>(1).due;
    return WindowHint{std::min(due, end), WindowMode::idle, WindowCut::action};
});
```

* 在边界 `t` 观察到的是步 `t-1` 完成后的状态。提交 `[t,b)` 后，命令 `b` 保持待执行。当前步有命令、到期或反馈时，执行原生一步。命令优先级、同刻稳定裁决和事件顺序与原计划相同。
* 每个探针只能缩短提议范围。必须对范围中**任意前缀**成立，后续系统可能进一步缩窗。探针应只读且无副作用，不可在其中改预约、抽走输入或持有资源引用。引擎会剪裁已提交的命令。外部日历、迁移、跨区消息、待保存或观察边界由应用取最小值。周期触发本身没有授权跳过工作。
* 每次工作上限是 `Runtime::max_window`（256 步），宿主可请求更小范围。零请求、暂停、停止返回 0 步。非零请求到达 `UINT64_MAX` 后抛出溢出错误。剩余空间不足会截短，建议只在 `target > now` 时做减法。
* `WindowResult::events` 拥有这一整段事件，按逻辑步、静态系统相位、系统内序号排列。`Runtime::events()` 保持最后一步语义，末步无事件时为空。若事件需要在下一步转为输入，必须先在反馈点截断，无法证明时用逐步模式。
* 渲染端应复制完整边界的不可变投影。要拿到某一帧对应的中间权威状态，先把请求终点设在那里。相机、线程结束先后和墙钟都不能进入抽样或竞争裁决。

### 看一次完整的推进

[闹钟程序](../examples/exact_windows/main.cpp)每次都请求剩余的全部步数。这里的系统编号为 10，除了改期或响铃，它没有其他动作。表中区间的右端点是返回时的 `now()`。

| 提交区间 | `cut` | `limited_by` | 返回时能看到什么 |
| --- | --- | ---: | --- |
| `[0,37)` | `command` | 0 | 步 37 的命令还在队列，闹钟仍定在 90 |
| `[37,38)` | `command` | 0 | 执行改期，发出事件 1，闹钟定在 50 |
| `[38,50)` | `action` | 10 | 到达闹钟边界，尚未响铃 |
| `[50,51)` | `action` | 10 | 步 50 发出事件 101，新到期为 140 |
| `[51,140)`、`[140,141)` | `action` | 10 | 第一次无事件，第二次发出 102，新到期为 230 |
| `[141,230)`、`[230,231)` | `action` | 10 | 第一次无事件，第二次发出 103，新到期为 320 |
| `[231,250)` | `request` | 0 | 达到宿主目标。最后一步没有事件 |

合计 9 次提交，5 个无动作区间覆盖 246 步，4 次单步各调用系统一次。把每次返回的 `result.events` 接在一起得到 4 条事件。循环结束后只调用一次 `sim.events()` 会得到空列表。若要在 120 保存，就把从 51 开始的请求长度限制为 69，保存后再续跑。

## 选择系统模式

| 模式 | 应用承诺 | 引擎检查与调用 |
| --- | --- | --- |
| `ordered` | 可在提交之间继续执行原有系统 | 保留每个步的触发与依赖顺序 |
| `idle` | 整段没有有效读写、事件、到期和副作用 | 拒绝入边或外部写入依赖。多步窗口省掉原回调 |
| `batch` | 对每个前缀等价，含所有可观察事件 | 系统每步触发且无依赖边和读写冲突。调用一次批回调 |
| `parallel` | 无外部可变状态依赖，任务可重排 | 同样要求隔离，保留原触发。并行时给系统一路执行器 |
| `producer` | 为每个步产生完整、只读的输出切片 | 无入边、每步触发、独占写入，读者全部显式声明直接依赖及 `consumer` |
| `consumer` | 只使用当步的流切片和自身可读资源 | 依原触发执行。禁止通过 `read<T>` 读取已前推的托管生产者资源 |

有写冲突、缺声明、缺批回调、边方向不符、预测过期或有逐步观察时，可通过 `window_cut_name(result.cut)` 输出原因，用 `stats().windows.cuts_for(result.cut)` 读取累计次数。批回调没有取代原回调。单步、命令和回退路径仍须正确。
引擎检查声明的读写集合。裸指针、外部捕获、宿主管理的 `channel` 需要应用自行证明所有权。

### 事件、随机和流

批回调使用 `view.tick()` 到 `view.end()` 的半开区间。`sample_at(t,id,k)` 与原步调用 `sample(id,k)` 取相同的随机键。每个真实抽样都要保留。`emit_at(t,payload)` 要求时间单调不减，序号逐步重置。越界采样、越界事件或逆序事件抛错。

`<meridian/window_stream.hpp>` 提供 `WindowStream<T>`。每个流只能有一个写者，读者通过系统的 `after` 或生产者的 `before` 声明直接依赖。
在生产者的派发线程调用 `stream.begin(view)`，之后按时间顺序为**每个**步调用 `stream.append(t,records)`，空步调用 `append(t)`。记录会被复制，建议使用值类型。多个线程可以分别填充不同流。
读者在生产者返回后调用 `stream.read(view)`。未写完、错时间、跨实例、跨提交、回滚复用的读取都会被拒绝。不要保存返回的 span。普通单步同样需要生产和消费当步数据。在多步窗口中，两个 `ordered` 系统没有声明流的读写契约，不能调用 `stream.read(view)`。需要临时退回普通流路径时，向宿主请求单步，或让探针返回当前边界。两种路径都会拒绝没有直接依赖边的读者，生产者也不能读取自己正在写入的流。
生产者有即时反馈、共享写入、读者需要可变对象引用或跨分区依赖时，保留逐步执行。

### 线程、暂停和恢复

* `RuntimeConfig::lanes` 包含所有者和独立组的派发线程。`independent_lanes` 指定其中分给独立组的数量。`WorkerLending::disabled` 为默认。纯批处理的独立组可选 `after_partition`，主组全部完成后借用空闲通道。选 `after_chain` 可在主链完成、隔离系统尚在执行时开始借用。总线程预算不变。
* 用块号写入独立输出，按固定键归并。借用时同一执行器的并发任务数可能超过常驻线程数。禁止按线程编号分配固定大小的任务状态。工作线程不得捕获 `StepView`，请先在派发线程取得资源，再分发互不重叠的区间。
* `sim.start(setup)` 和 `Executor(lanes,setup)` 接受 `void(std::uint32_t)` 的启动回调。调用者占用索引 0，**不运行**启动回调。索引 1 到 `lanes-1` 的常驻线程（含独立组派发线程）各运行一次。回调可能并行，不得互相等待。可设置线程名或本地分析器，不可据此分配业务身份。初始化失败时收回已启动线程并传播异常。
* 推进中其他线程只用 `now()`、`pause()`、`paused()`、`request_stop()` 和 `stop_requested()`。无部分可见提交。暂停和停止在提交之间生效，256 步是步数上限，耗时还取决于回调。交互宿主可用较小的 `limit` 控制等待。暂停时显式 `step()` 仍可执行。
* 系统异常会等待活动分支汇合，拒绝继续运行或导出半成品。用上一份完整的 `RuntimeImage` 恢复。解码或 `check_restore` 失败保留原状态。成功恢复会清除停止请求，暂停由宿主管理。外部副作用需要应用自行隔离。探针在写入之前运行，探针自身抛错不会推进时钟。

### 等后台工作时响应界面

`ScheduledTask<T>::advance_wait(end, 4ms, on_wait)` 与 `advance(end)` 使用相同的逻辑许可和交付边界。到期前只记许可。到达交付步后，每次等待超时才在所有者线程同步调用 `on_wait()`，直到工作完成。等待间隔必须为正，工作提前完成时可以一次也不回调。回调不能修改权威状态，不能在同一任务上再次推进。回调抛错时可以再次调用 `advance(due())` 等待交付。工作者抛错时在到期点传播。

应用可在交付步之前保存最后一份完整的显示投影，等待时只从这份投影响应选择。不能读取尚未交付的结果或显示新增世界时间。这个方法不降低日界墙钟成本。分别测量选择回显和下一份已推进世界的显示时间，渲染同一边界仍计入复用帧。

### 用帧时间驱动模拟

[完整主循环](../examples/exact_windows/host.cpp)用固定的帧间隔重演变速、积压和暂停，可直接替换为宿主实测的单调时钟间隔。令 `FixedClock` 按帧接收时间，只对已经成功提交的 `result.steps` 调用 `consume`。命令会把请求截短，用请求长度扣除时间会少算后续帧。

* 暂停时传入倍率 0，也要暂停运行时。前者使新的墙钟间隔不产生时间债务，后者阻止推进已经积压的逻辑步。恢复后按帧预算补足，停止时保留尚未消费的时间。
* 对宿主调度的任务，先把请求上限缩到 `job.due() - sim.now()`。到期时先交付，再开始下一次请求。示例在边界 120 提交属于步 120 的命令。工作者提前完成不会改变它生效的步号。
* `FixedClock` 和后台任务不随 `RuntimeImage` 自动保存。`channel` 模式需要应用自管输入和存档，不能调用 `submit`、`freeze` 和 `restore`。可在交付后保存，或自行保存可重建任务的输入、到期边界和许可进度。示例仅展示实时调度，另一个[计数器示例](../examples/exact_windows/streams.cpp)展示存读。

### 每次请求多少步

把模拟积压量、下一次命令或保存前的剩余步数和一次愿意等待的步数取最小值。先交付已经到期的任务，再做无符号减法。计算帧预算时把命令截短的部分留到下一次调用。

* 需要 60 Hz 选择回显的宿主可以从每次 8 步试起。以目标 2,400 步/秒计算，8 步对应约 3.33 ms 逻辑配额，48 步对应 20 ms，已超过一帧的 16.67 ms。一次回调仍可耗时更久。监控真实的提交尾延迟、复用帧数和下一份有世界进度的画面。
* 在[三千万人离屏飞行](TEMPORAL-REPORT.md)的同负载限速对照中，48 步改为 8 步后，1,500 帧中复用帧从 275 降至 8，输入回显 P99 从 58.61 降至 25.67 ms。推进 CPU 从 58.27 增至 76.61 秒，不限速吞吐从 6,488 降至 5,753 步/秒。这些是该场景的一次配对结果。
* 如果重视回显，可进一步对照 4 步上限。这次 4 步限速的回显 P99 为 21.86 ms，1,500 帧中复用 3 帧，推进 CPU 增至 84.81 秒。不限速为 5,482 步/秒，回显 P99 为 24.89 ms。每个上限与限速策略只测了一次，需在自己的系统回调和发布策略下实测。
* 没有绘制时，可先试 256 步。要缩短停止响应时间就下调请求上限。若系统内部一项工作本身超过预算，缩小窗口不会拆开单步，需要在系统内部划分工作。

## 可以单独采用的组件

* `<meridian/time.hpp>` 中的 `DrawSeries sample(seed,id,stream)` 适合多次使用同一组固定键。任意顺序调用 `sample(k)` 与 `draw(seed,id,stream,k)` 逐位一致。无可变游标，键变化时重新构造。它不适合直接替代 `StepView::sample_at`，后者会按系统和逻辑步改变流。每份前缀占 8 字节，建议只缓存有复用收益的键。
* `RenewalWheel<MaxDelay>::due_until(b)` 给出 `[now,b)` 内每个独立 ID 的首次预约，按时刻和 ID 排序。跨度最多 `MaxDelay+1`。该 ID 在窗口内的后续预约由调用者按原顺序处理，直至首次未处理的时刻。按返回顺序填入绝对时间 `next`，调用 `renew_until(b,next)`。要求 `next >= b`、`next-b < MaxDelay` 且小于 `UINT64_MAX`。批次校验失败保留轮内成员和时钟。相互依赖时用 `due/renew`，需要取消或无界时刻时用 `Calendar`。
* `PeriodicMeters::visit_due(end,visitor)` 以原顺序交付 `(const MeterHit&, bool fixed)`。固定项已自动重启。启用固定计划后一次推进一格，修改固定项会退回显式计量。访问者不能修改调度器或借用输出，抛错前计量时钟已经推进。
* `MembershipScratch` 可传给 `Membership::apply` 或 `Accrual::apply` 重用一次合并的暂存空间。每个并发调用独占一份。`MembershipScratch(limit)` 允许在总组数不超过 `limit` 时按原归属检查每个成员。遇到新入组成员或超出上限就退回整批排序。`indexed_batches()` 记录成功使用分组索引的批数。路由的 `prepare_hubs(bytes)` 有内存上限，准备失败仍可走通用查询。
* `LocalTransit::prefer_active_mask` 在最多 64 条边时启用位集合。 `prefer_arrival_mask` 在最多 4,096 个 ID 时按位收集到达。返回值表示是否实际生效。跨图恢复后按新规模判断。
* `Transit` 的 `prefer_shared_decisions`、`prefer_ordered_queues`、`prefer_packed_moves` 分别复用同一步相同查询、保留可验证的有序队列前缀、合并同刻同路段且路线参数相同的在途运动。第三个入口接受 `Transit::MovePacking` 枚举。`departures` 只合并相邻起步，`converge` 还能接纳中途汇入的单人，`combine` 也允许小组汇入，`disabled` 拆回独立行程。排序权、等待、跳数、独立事件和容量逐人保留，竞争、预算不足或班次约束下恢复逐人处理。以 `shared_decisions()`、`ordered_releases()`、`packed_moves()` 观察命中。缓存不需存档。
* 已用 `set_directions` 安装方向表并启用行程合并时，可调用 `prefer_batched_directions(true)`。它在当前决策阶段取得首张有效表，逐次检查通行档与目的地。道路变化后重新选择有效表，缺行、通行条件不同或无有效表时回到普通首跳查询。用 `batched_directions()` 查看自上次构造或成功恢复以来的直接命中数。

## 确认真的命中

`stats().windows` 的 `ranges` 和 `singles` 是多步与单步提交次数，`range_ticks + singles` 是通过窗口入口推进的逻辑步数。`idle_ticks` 和 `batch_ticks` 按系统分别累加，可能大于逻辑步数。`bulk_calls` 是实际批回调数。`stats().joins` 是实际双组汇合数，`wait_ns` 只在开启计时时统计，可能包含帮助另一组完成的工作。同一时间段的不同系统开销不能相加当作推进墙钟。

验收时固定种子和逻辑输入，并行保留一份独立的逐步运行。比较有序事件、完整资源、待处理命令与自选存读边界。若程序依赖外部资源、未声明的反馈或观察时机，先缩短窗口并用原路径重放到首个分歧。

### 提交为何变短

`WindowCut` 记录这一段的结束原因。探针声明和运行时检查会共同决定结果。若在调用前已将请求长度裁到保存点，运行时只看见 `request`，不会推断调用者在保存。希望统计保存截断时可由相关探针返回 `WindowCut::save`。

| 返回标识 | 排查入口 |
| --- | --- |
| `request`、`bound` | 到达请求终点，或被单次 256 步上限、时钟剩余空间裁短 |
| `command`、`observation` | 看最早的命令时间和 `observe_each` 参数。当前步有命令时执行一步 |
| `action`、`external`、`save`、`migration`、`feedback` | 查看提供边界的系统和应用日历。系统可以把当前步作为最早边界 |
| `missing` | 检查声明、批回调和模式是否齐全 |
| `dependency` | 检查系统边、共享资源、触发周期及生产者与读者的配对。另看 `stats().fallback` 中的分组原因 |
| `stale` | 检查预报是否早于当前边界，或返回了无效的截断枚举 |

`stats()` 返回一次拷贝，可以在提交之间采样。不要从系统回调中递归调用它。统计留在实例内，不写入存档。已有实例成功读回早期边界后，累计统计不会随时钟倒退。需要比较续跑阶段时，在读回后重新取一次起始样本。普通 `advance` 和 `step` 不增加窗口提交数。

```cpp
#include <meridian/runtime.hpp>
#include <cstdint>

struct WindowUse {
    std::uint64_t commits, steps;
    double fallback_fraction;
};

WindowUse usage(const meridian::Runtime& sim) {
    const auto stats = sim.stats();
    const auto& w = stats.windows;
    const auto commits = w.ranges + w.singles;
    const auto rejected = w.cuts_for(meridian::WindowCut::missing)
                        + w.cuts_for(meridian::WindowCut::dependency)
                        + w.cuts_for(meridian::WindowCut::stale);
    return {commits, w.range_ticks + w.singles,
            commits ? double(rejected) / double(commits) : 0.0};
}
```

这里的比例只计缺声明、依赖和过期三类。若探针用这些标识表达自定义原因，应同时查看每次返回的 `limited_by`。只统计单步比例会把宿主主动请求一步、命令或到期误判为证明失败。

例如，让上面的 `pump` 从 0 直接请求到 250，保留步 37 的命令，撤去闹钟的窗口声明。250 次提交都是单步。只有 247 次标为 `missing`，另外三次是从 36 停在命令前、在 37 处理命令和从 249 到达目标。前两次的原因是 `command`，最后一次是 `request`。因此 `fallback_fraction` 是 0.988。使用相同命令并启用声明，9 次提交中仍有 4 次单步，`fallback_fraction` 为 0。

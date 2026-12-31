# 复现时间推进与 SDK 验收

[结果与边界](../../TEMPORAL-REPORT.md) · [关键路径剖析](PROFILE.md) · [优化取舍与复原实验](EXPERIMENTS.md) · [源码差量](CHANGES.md) · [逐日时间账](MEASUREMENTS.md) · [交互与全员分配复测](CONFIRMATION.md) · [SDK 指南](../../TEMPORAL.md) · [SS 契约](../../SS-CONTRACT.md)

## 只核对已有结果

在源码根目录运行，使用 Node.js 22，无外部依赖。报告脚本重新读取进程输出，不从已写好的表格或图中提取数字。

```powershell
node tools/check-temporal.cjs --brief docs/benchmarks/Temporal/manifest.json
if ($LASTEXITCODE) { throw "incomplete or invalid measurements" }
node tools/temporal-charts.cjs --check docs/benchmarks/Temporal
if ($LASTEXITCODE) { throw "summary, chart or table differs" }
node tools/check-temporal-legacy.cjs
if ($LASTEXITCODE) { throw 'historical regressions' }
node tools/check-temporal-platform.cjs
if ($LASTEXITCODE) { throw 'platform validation' }
node tools/temporal-allocation-trials.cjs
if ($LASTEXITCODE) { throw 'experimental allocation results' }
node tools/check-temporal-repeats.cjs
if ($LASTEXITCODE) { throw 'repeat measurements' }
node tools/temporal-tail.cjs
if ($LASTEXITCODE) { throw "instrumented diagnostic logs" }
node tools/test-temporal.cjs
if ($LASTEXITCODE) { throw "negative controls" }
```

`--brief` 输出每种布局各自的平均、最慢窗口、各档通过窗口数和距下一档的差距。另列将同步存读加回实际首窗与全年后的吞吐和档位、全进程均值、飞行帧复用和全员分配逐日通过数。改用 `--report` 可输出完整 JSON。两种形式都要先核验原始证据。

[清单](manifest.json)引用未折叠的进程记录和环境样本。[机器可读汇总](summary.json)包含每一窗的墙钟和 CPU、逐日分配、输入样本数、判定及不足窗口。
对照脚本会检查负载、顺序、独立进程、引擎版本、可执行文件指纹、已提交边界、窗口覆盖、档位、双参考、分配核账、限速和存读。性能低于目标时仍会输出可用报告。证据缺失或内部不一致会以非零状态退出。

清单只接受说明过的分组。组路径与环境记录用清单目录内的相对路径，分隔符用 `/`，每份证据只出现一次。原始输出须有唯一的成功结束标志，同一行不能有互相覆盖的字段。报告按进程的 UTC 结束时刻及墙钟长度复核时序。相邻两次运行允许最多 100 ms 的采集误差，不能并行跑重负载后把它们合并成同一份报告。原标签早期测量没有可执行文件指纹。新套件对每一组同版本、同程序的记录核对指纹。脚本用于检验内部一致性，不能证明采集端可信。

也可以用 `node tools/check-temporal.cjs docs/benchmarks/Temporal/raw/v040-year.sslog` 核对单个原始包。
`node tools/temporal-charts.cjs --emit docs/benchmarks/Temporal out/tables` 在新目录产生四个文件。程序不会覆盖已有图表。

[复测脚本](../../../tools/check-temporal-repeats.cjs)另读宽度 4 的 10 日飞行、宽度 48 的第二轮 30 日全员分配及[分段生成实验](EXPERIMENTS.md)。它会比对源版本、线程布局、编译环境、所有逐日数据与首测口径，确认两次分配按同一配置运行，再从原始记录重算[复测表格](CONFIRMATION.md)。加 `--json` 可取得完整数据。只有未加补丁的程序进入跨轮判定。复测不改变主清单里的结果和图表。

## 小规模快速检查

本机使用 Windows 11 x64、PowerShell 7.2 以上、Visual Studio 2022 x64 C++、Windows SDK、CMake 3.22 以上、Git 和 Node.js 22。请从含 Git 历史的引擎源码根目录执行。每次用新结果目录，既有归档不参与写入。

```powershell
$run = Join-Path $env:TEMP ("meridian-" + [guid]::NewGuid())
./tools/temporal.ps1 -Suite Quick -Build out/temporal -Results $run
if (!$? -or $LASTEXITCODE) { throw "Quick" }
./tools/temporal-sdk.ps1 -Build out/temporal -Destination "$run/consumer" -WithDebug
if (!$? -or $LASTEXITCODE) { throw "SDK" }
```

`Quick` 自动构建所需 Release 目标，运行窗口、预约、调度、成员迁移、交通、分配、错误注入和恢复等测试。
其中[漏事件检查](../../../tools/temporal-difference.cjs)会各用一路通用参考和原 SS 求解器比较 60 万行的场景。每种参考分别请求 120 步、按诊断缩短到 1 步，再关闭注入执行 1 步。六次调用的参数、退出码和两个输出流留在 `$run/Quick/divergence.json`。要只核对[随附的记录](platform/divergence.json)，可运行 `node tools/temporal-difference.cjs`。平台检查还会比对全规模参考实验的程序指纹与提交号。

随后在 60 万行上分别用一路和分组执行回放，另用 8 万人核对申请与分配。第二条脚本安装并搬迁 SDK，在引擎仓库外编译[三个独立客户端](../../../examples/exact_windows/README.md)。
已有安装包则可以直接用示例目录的 CMake 命令，不需要实验程序和 Git 历史。

## 一次运行完整矩阵

建议使用独立的干净检出和足够的磁盘空间。旧档对照使用本地标签 `v0.3.0`、`v0.4.0` 和审查提交 `1e535d5`，需完整历史。原始日志、存档、工作树和构建文件均留在本机。脚本会用独立安装的 0.4.0 和 0.5.0 SDK 各编译自带的双岸客户端，在 11 个边界核对双向恢复。另用新 SDK 重编旧客户端，只有副本中的 CMake 版本约束改变。程序串行运行重负载，需能打开真实窗口的 Windows 桌面、D3D11 和充足的可用内存。不要在同时进行的其他性能试验中使用结果。

```powershell
$run = Join-Path $env:TEMP ("meridian-full-" + [guid]::NewGuid())
./tools/temporal.ps1 -Suite All -Build out/temporal-full -Results $run
if (!$? -or $LASTEXITCODE) { throw "acceptance" }
node tools/check-temporal.cjs --report "$run/manifest.json"
```

此命令采用 8 路模拟，其中 6 路乡镇，不调整亲和性。在具备 6 个高性能物理核和 8 个能效核、总计 20 个逻辑处理器的本次 Windows 机器上，复现主测和分配布局使用下列参数。不要把不同机器的窗口拼成一次运行。

```powershell
$run = Join-Path $env:TEMP ("meridian-hybrid-" + [guid]::NewGuid())
./tools/temporal.ps1 -Suite All -Build out/temporal-hybrid -Results $run `
    -Lanes 20 -TownLanes 14 -PhysicalPrimary -PinLanes -GroupTownCores -Placement 5 -ServeSelection
if (!$? -or $LASTEXITCODE) { throw "hybrid acceptance" }
```

[完整脚本](../../../tools/temporal-all.ps1)调用原有 SDK、兼容、数据、绘制和长程套件，并运行以下新增组。宿主不改变电源方案。拓扑选项只适用于受支持的 Windows 布局。旧版分核专项只在指定布局时运行。其他平台可用下文的独立命令进行正确性测试。

| 组 | 负载与说明 |
| --- | --- |
| Baseline | 分离的 v0.4.0 和原 main 工作树，五对单日及一次标签 360 日 |
| ReferenceFlight、ReferenceOwners | 原标签的限速 1080p 飞行和全员分配 |
| Probe | 空、稀疏、稠密和原场景，观察可跳区间与阶段成本，不计入档位 |
| Pairs、OffConfirm | 同一 8/6、原标志 37、块长 8。v0.4.0、关闭、候选正反向交替。原标签和关闭路径再独立交替至少五对 |
| Ablation、Overlap、Tune | 单项对照、区域与工坊重叠、窗口宽度与功能组合。Tune 无同步检查点，禁止计入档位 |
| Endpoints | 枚举所有短请求终点，比较逐步与窗口化世界，同时检查计数边界 |
| Proof | 30,000,000 行 × 6,000 步。两条独立参考各测宽度 1 和 256，比较有序事件、13 个存档边界与两次恢复 |
| Decisions、Seats | 按人核对志愿、申请和挤出，再单列构造、求解与核账时间 |
| YearFixed、Year | 全年原配置一次，候选布局两次。每次 2,160,000 步，按 12 个连续 30 日窗口复算 |
| YearReserve、ProofReserve | 20/14 且指定 PhysicalPrimary 时，另测 18/12 完整两轮及四组逐事件对照。两种布局各自判定 |
| YearPinned、ProofPinned | 在 All 中另指定 PinLanes 时，同一路数改为每条执行线程固定一个逻辑处理器，另测两个全年和四组逐事件对照 |
| YearClasses、ProofClasses | 另指定 GroupTownCores 时，主组与原分组相同。乡镇工作者在能效核和高性能核的额外硬件线程上分两组，另测两个全年和四组逐事件对照 |
| Long | 单镇 96,000 日和三千万人 513 日，和保留路径的模块记录及续跑结果对照 |
| Flight、Owners | 同场景分别限速与不限速，10 日飞行、30 日每日重建分配。每次均绘制、保存并检验恢复 |
| FlightInteractive、OwnersInteractive | 默认 48 步请求在 2,400 步/秒下可占 20 ms，长于一帧。两种工作负载都以宽度 8 复测限速与不限速，比较回显、复用帧、吞吐和日界等待 |
| FlightExtra、OwnersExtra | 主窗口为 48 步时，补跑 4 步飞行和第二轮 48 步分配，分别测限速与不限速。跨轮结果独立写到 `repeats.json` |
| older、old040、legacy040 | v0.3.0 参考程序、原 SS 和运行时矩阵、旧版本 SDK 拒绝、存档互读和数据测试 |

## 分段运行

单独执行组时，先用 `-Suite Build` 构建完整实验目标，或由 `tools/runtime.ps1` 完成严格构建。Quick 只构建快速检查所需目标。
以下示例与单独的探索数据隔离。每次都在同一干净候选版本和编译选项下运行。

```powershell
$run = Join-Path $env:TEMP ("meridian-parts-" + [guid]::NewGuid())
$params = @{ Build = "out/temporal"; Results = $run; Baseline = "$run/reference" }
./tools/temporal.ps1 -Suite Build @params
./tools/temporal.ps1 -Suite Pairs @params -Pairs 5
./tools/temporal.ps1 -Suite Off @params -Label Confirm -Pairs 5
./tools/temporal.ps1 -Suite Year @params -YearRuns 1 -Label Fixed
./tools/temporal.ps1 -Suite Year @params -Lanes 20 -TownLanes 14 -PhysicalPrimary -YearRuns 2
./tools/temporal.ps1 -Suite Endpoints @params
./tools/temporal.ps1 -Suite Proof @params -Lanes 20 -TownLanes 14
./tools/temporal.ps1 -Suite Year @params -Label Reserve -Lanes 18 -TownLanes 12 -PhysicalPrimary -YearRuns 2
./tools/temporal.ps1 -Suite Proof @params -Label Reserve -Lanes 18 -TownLanes 12
./tools/temporal.ps1 -Suite Year @params -Label Pinned -Lanes 20 -TownLanes 14 -PinLanes -YearRuns 2
./tools/temporal.ps1 -Suite Proof @params -Label Pinned -Lanes 20 -TownLanes 14 -PinLanes
./tools/temporal.ps1 -Suite Year @params -Label Classes -Lanes 20 -TownLanes 14 -GroupTownCores -YearRuns 2
./tools/temporal.ps1 -Suite Proof @params -Label Classes -Lanes 20 -TownLanes 14 -GroupTownCores
$masks = 515815,515814,515813,515811,515687,515303,513767,511719,483047,450279,384743,253671,482023,481447,171751
./tools/temporal.ps1 -Suite Tune @params -Label Features -Lanes 20 -TownLanes 14 -PhysicalPrimary `
    -Pairs 2 -Days 10 -Widths 256 -Masks $masks
./tools/temporal.ps1 -Suite Long @params -Lanes 20 -TownLanes 14
./tools/temporal.ps1 -Suite Decisions @params
./tools/temporal.ps1 -Suite Flight @params
./tools/temporal.ps1 -Suite Flight @params -Label Interactive -GraphicWidth 8
./tools/temporal.ps1 -Suite Owners @params -Lanes 11 -TownLanes 7 -Placement 5 -ServeSelection
./tools/temporal.ps1 -Suite Owners @params -Label Interactive -Lanes 11 -TownLanes 7 -Placement 5 -ServeSelection -GraphicWidth 8

# 两个补充组单独运行，保留首轮数据。需与上面的首测使用相同硬件和发布配置。
./tools/temporal.ps1 -Suite Flight @params -Label Extra -GraphicWidth 4
if (!$? -or $LASTEXITCODE) { throw "FlightExtra" }
./tools/temporal.ps1 -Suite Owners @params -Label Extra -Lanes 11 -TownLanes 7 -Placement 5 -ServeSelection -GraphicWidth 48
if (!$? -or $LASTEXITCODE) { throw "OwnersExtra" }
node tools/check-temporal-repeats.cjs --fresh $run > "$run/repeats.json"
if ($LASTEXITCODE) { throw "repeat measurements" }
```

`--fresh` 只读取新目录里的 Flight、FlightInteractive、FlightExtra、Owners 和 OwnersExtra，检查十个进程来自同一干净版本、同一程序和同一硬件。结果中的 `stability` 按限速和不限速分别统计两次合计的达标日数、最慢日与稳定性。两轮必须各自达成 30/30。发布时的历史进程和补丁成绩均不计入这次判定。

每个目录写入环境记录、标准输出、标准错误和进程统计。组名与 `-Label` 合成目录名。
重新测量要用新标签或新目录。打包示例为 `node tools/check-temporal.cjs --pack "$run/years.sslog" "$run/Year"`。
`.sslog` 在每个进程的原始输出前增加 `@@run` 和一行 JSON，包括程序、参数、起止口径、UTC 结束时刻、CPU 时间和峰值工作集。新套件还记录提交号、工作树状态和二进制 SHA-256。探索程序的 `dirty=true` 表示测量了尚未提交的改动，正式候选的判定拒绝这种记录。

## 配置、约束与回退

`--temporal MASK WIDTH` 在末尾的 `--runtime` 或 `--runtime-ss` 之前。旧有候选标志保持 37。删除 `--temporal` 可恢复原调用方式。宽度为最大请求步数，允许 1 到 256，实际提交由探针、命令与宿主观察点截短。宽度 1 不执行跨步批次。由宿主发起的单步与因缺少证明导致的回退分别记录。

| 位 | 本轮用途 |
| ---: | --- |
| 1 | 名册连续页写入，保留家庭内顺序、可见步、抽样键和写时复制 |
| 2 | 顺序访问到期量表 |
| 4 | 为区域路由预建有内存上限的枢纽索引 |
| 8 | 另一路街道查询实验，未选入组合 |
| 16 | 成员变更临时缓冲复用，单独用时仍排序 |
| 32 | 启用时间窗口和乡镇局部批处理 |
| 64 | 名册和区域在所有权允许时并行，保留原步内触发 |
| 128 | 小路网活动路段位集 |
| 256 | 相邻同向决策复用，独立于完整行程合并 |
| 512 | 城市按步写单向到达流，依赖 64，工坊先到期再接人 |
| 1024 | 主组完成后协助独立批处理 |
| 2048 | 小路网按到达 ID 位集交付 |
| 4096 | 保留已经有序的队列前缀 |
| 8192 | 只合并同时同向出发行程 |
| 16384 | 允许途中汇入，覆盖仅出发的合并模式 |
| 32768 | 主链结束即可开始协助，依赖 64 和 1024 |
| 65536 | 允许小组合并，依赖 16384 |
| 131072 | 成员变更索引与缓冲复用，超出上限或新增成员时回到排序 |
| 262144 | 已合并行程的一批查询复用方向表绑定，修改道路后重选 |

正式组合为 515815。旧入口和通用回退可分别验证。删去前置位时也要删去依赖项。完整组合的消融列表见 `tools/temporal-all.ps1`。各系统回调、可观测事件、线程所有权和计时边界见[SDK 指南](../../TEMPORAL.md)。
位值仅是本仓库的实验参数，不是 SDK 存档格式。

* `-PhysicalPrimary` 仅用于无画面布局试验。主组及调用线程可在每个高性能核的第一个逻辑处理器间调度，乡镇组使用其余逻辑处理器。借出的线程保持原亲和性。总模拟路数包含调用线程。
* `-PinLanes` 是 Windows 宿主的独立可选布局。在 `Year` 或 `Proof` 中单独传入，在 `All` 中则额外运行上述两组。要求主组路数等于可用高性能物理核数，并有足够的其他逻辑处理器。主组在各高性能核的首个逻辑处理器上各占一路，乡镇组先用能效核，再用高性能核的其余逻辑处理器。掩码从进程可用拓扑产生，超限直接报错。线程优先级、电源方案和其他进程均不改变。宿主结束后恢复调用线程的亲和性。
* `-GroupTownCores` 沿用 `-PinLanes` 的主组路数和拓扑要求。主组的每路线程可在全部主组逻辑处理器之间移动。乡镇优先分给能效核，多余的路数分给高性能核的其他逻辑处理器。两类线程均可在各自的掩码内移动，但不会跨类型调度。两类任务仍从同一个工作队列领取，不改变乡镇的所有权和裁决。
* 分配 `-Placement 5` 把模拟所有者和分配工作者分别放在第 2、3 个高性能核，各自的同核逻辑线程不分给其他测试线程。其余工作者、绘制与存档可在剩余处理器间调度。构造和并行核账各用 4 路，含分配工作者，二者分时使用。分配仍在原日界交付。选择回显只能从最后完成的投影中取值。
* `-Limiter limited` 测定速体验，`-Limiter uncapped` 解开模拟限速。默认依次运行两者。绘制和显示探针仍按 60 Hz 墙钟工作。不将限速结果当作产能上限，也不把图形速度混入无画面档位。

## Linux 移植性和检测器

在 Linux 源码根目录运行。需要 GCC 或 Clang、CMake、Ninja、Bash 和检测器运行库。
末尾的 Windows 证据目录可省略。给出时将额外比较 Windows、GCC 和 Clang 的沙盒事件与存档。

```sh
JOBS=8 bash tools/runtime-posix.sh both /path/to/acceptance/relocated/evidence
JOBS=8 bash tools/runtime-sanitizers.sh address
JOBS=8 bash tools/runtime-sanitizers.sh thread
```

两种检测器构建除了 13 个核心测试和 5 个外部应用，还运行 4 个实验用例。分别检查故意损坏的名额记录、每批 33 次申请时的竞争次序、千人单镇 8 日恢复和 60 万人四城的双组回放。回放使用与主测相同的功能位和最大区间，含存档、读回、快进、相机操作与逐事件核对。检测器不运行三千万人的性能场景。

WSL2 中若 ThreadSanitizer 在程序进入主函数之前因保留地址冲突无法启动，可安装 GDB 并设 `MERIDIAN_TSAN_GDB=1`。脚本仅对明确的运行库映射冲突或经启动栈确认的同类故障重试。后者会在日志中列出出错的内存映射、检测器分配器初始化和动态加载器初始化三个栈帧。竞态报告、一般信号或断言失败会直接终止。检测器数据不计入性能。

下列两条命令只用于[独立的分段生成补丁](EXPERIMENTS.md)。按复原步骤将 `prefix.patch` 应用在另一个 `ffd3723` 工作树，第二个参数指向该工作树。从 0.5.0 的源码根目录运行。传了该参数时单独编译分配实验并对照独立参考，不会运行上面的 22 项测试。

```sh
JOBS=4 bash tools/runtime-sanitizers.sh address /path/to/patched-tree
JOBS=4 MERIDIAN_TSAN_GDB=1 bash tools/runtime-sanitizers.sh thread /path/to/patched-tree
```

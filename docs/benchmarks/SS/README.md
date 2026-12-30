# SS 实测复现

[验收报告](../../SS-REPORT.md) · [比较契约](../../SS-CONTRACT.md) · [逐项数字](MEASUREMENTS.md) · [原始日志](raw) · [实验入口](../../../tools/ss.ps1) · [日志检查](../../../tools/check-ss.cjs)

在仓库根目录用 PowerShell 7 运行。需要 CMake 3.22 或更高版本、Visual Studio 2022 x64、Node.js 22、带有提交 `607cde484c84ac820c14313ae95876ee54dfd09d` 的本地 Git 仓库。图形项目还需要 Windows D3D11。构建和测试只使用本地文件。全流程会用数小时，保持机器的电源模式和后台负载一致，至少留出 20 GiB 可用磁盘。各实验逐项运行，同步存档和后台存档均使用独立目录。

## 只读现有证据

```powershell
node --test tools/check-ss.test.cjs
if ($LASTEXITCODE) { throw '日志测试失败' }
node tools/check-ss.cjs docs/benchmarks/SS/raw --json
if ($LASTEXITCODE) { throw '日志核验失败' }
node tools/ss-tables.cjs
if ($LASTEXITCODE) { throw '生成测量表失败' }
```

当前归档有 59 组、377 次程序运行。每组一个 UTF-8 文件。`@@run` 后是原始 `stats.json` 的单行表示，随后保留该次运行的标准输出，换行统一为 LF。含实参、结束 UTC 时间、退出码、外层进程墙钟和 CPU 秒数、工作集字节数。打包时检查标准错误为空。摘要保留完整十进制字符串。可对单个 `.sslog` 或新跑的结果目录执行相同的检查命令。检查器能发现参数错配、窗口缺失、处理量和恢复点不一致、慢步下标错误、积压和分母不自洽、摘要变化等。原始程序保留每个窗口的统计量及最慢步，没有把每步计时全部写盘。

## 完整运行

```powershell
./tools/ss.ps1 -Suite All -Lanes 8 -TownLanes 6 -Grain 8 -CandidateFlags 37 -InputLanes 4 -Pairs 5
```

脚本会先从本地对象库提取两个独立的原版目录，编译和测试历史代码，然后运行原版乡镇、单日及 360 天。第二个原版只替换计时驱动并定义 `MERIDIAN_SS_REFERENCE`，保留历史求解器。随后编译当前工作区，运行 CTest、Node 测试、短程对照、旧档、长程、分项、线程伸缩、回放、配对、多日、竞争和绘制实验。每次运行建立新目录。原生命令返回非零立即停止。输出和复核后的 `checked.json` 在脚本打印的 `out/ss-data/run-…` 中。单独的历史原版和新增计时驱动原版不能混为一组求中位数。

## 分开运行

下面各组可以分次执行。初次运行 `Prepare` 和 `Build` 后可重复选取所需组。若已有独立参考树，使用下面的新目录名或传入 `-Original`、`-Instrumented`。已准备的参考目录可以直接复用。首个指标是无画面推进墙钟，配对实验每对交替先后次序。

```powershell
$key = [guid]::NewGuid().ToString('N')
$ref = @{ Original="out/ss-$key-old"; Instrumented="out/ss-$key-timed" }
$fast = @{ Lanes=8; TownLanes=6; Grain=8; CandidateFlags=37 }
./tools/ss.ps1 -Suite Prepare @ref
./tools/ss.ps1 -Suite Baseline @ref
./tools/ss.ps1 -Suite Build
./tools/ss.ps1 -Suite Legacy @ref
./tools/ss.ps1 -Suite Replay @fast
./tools/ss.ps1 -Suite Horizon -CandidateFlags 0
./tools/ss.ps1 -Suite Horizon @fast
./tools/ss.ps1 -Suite Pairs @ref @fast -Pairs 5
./tools/ss.ps1 -Suite Long @ref @fast
# 只复测新增读档校验后的候选版本时，可用下行替换上行
# ./tools/ss.ps1 -Suite Year @fast
./tools/ss.ps1 -Suite Pairs @ref -Lanes 4 -TownLanes 0 -Pairs 5
./tools/ss.ps1 -Suite Long @ref -Lanes 4 -TownLanes 0
./tools/ss.ps1 -Suite Extended @fast
./tools/ss.ps1 -Suite Display @fast -InputLanes 4
```

`Long` 在相同总路数下各跑一次 360 天。只需其中一侧时可选 `ReferenceYear` 或 `Year`。无显卡环境可单独运行其余组，图形项应标为未运行。若只需要快速确认环境，先执行 `Build` 再执行 `Smoke`。

## 单项筛选

```powershell
./tools/ss.ps1 -Suite Scaling
./tools/ss.ps1 -Suite Towns -Flags 0,1 -Grain 12
./tools/ss.ps1 -Suite Screen -Flags 0,1 -Grain 12 -Lanes 4
./tools/ss.ps1 -Suite Split -Flags 1,3
./tools/ss.ps1 -Suite Production
./tools/ss.ps1 -Suite Screen -Flags 0,4,8,12 -Grain 12 -Lanes 4
./tools/ss.ps1 -Suite Towns -Flags 1,17,33,49
./tools/ss.ps1 -Suite Screen -Flags 5,21,37,53 -TownLanes 4
./tools/ss.ps1 -Suite Towns -Flags 33,97,161
./tools/ss.ps1 -Suite Screen -Flags 37,101,165 -TownLanes 4
./tools/ss.ps1 -Suite Locality
./tools/ss.ps1 -Suite Towns -Flags 33,289
./tools/ss.ps1 -Suite Screen -Flags 37,293 -TownLanes 4
./tools/ss.ps1 -Suite Split -Flags 37 -Days 5
./tools/ss.ps1 -Suite Screen -Flags 37 -TownLanes 5 -Days 30 -Pairs 1
./tools/ss.ps1 -Suite Screen -Flags 37 -TownLanes 6 -Days 30 -Pairs 1
./tools/ss.ps1 -Suite Competition
./tools/ss.ps1 -Suite Screen -Flags 5,37 -Lanes 8 -TownLanes 6 -Days 5
./tools/ss.ps1 -Suite Seats
./tools/ss.ps1 -Suite Vector
./tools/ss.ps1 -Suite Leaders
./tools/ss.ps1 -Suite Audit -Pairs 5
./tools/ss.ps1 -Suite Recycle -Pairs 5
```

筛选来自按实现顺序逐步增加功能的工作区。早期输出中尚无相应字段的开关保持当时的原路径。当前程序提供相同的实验参数，编译器生成的二进制和绝对时间可能不同。每个 `Towns` 组先跑一次带分解计时的单日，后续五轮关闭分解计时。分解计时的结果不放入五轮中位数。

## 从分歧前的存档重放

若报告出现 `verified_checkpoint`，保留原场景参数，指定该文件和更早的终点即可从上一致点开始重放。最后的数字是附加的规范比较间距。设为 1 会对每个边界写入完整世界，宜先在短区间使用。命令行示例复现 [Labs.replay_restart](../../../tests/replay_restart.cmake) 的第 99 步到第 110 步，期间换线程分组和粒度，跨越封桥、重复键拒绝和后台冻结。

```powershell
$save = "out/agreed-$([guid]::NewGuid()).bin"
./out/ss/Release/meridian_replay.exe 600000 4 1 0 99 8 37 2 --export $save
if ($LASTEXITCODE) { throw '导出通过比较的边界失败' }
./out/ss/Release/meridian_replay.exe 600000 8 1 3 110 4 293 6 --from $save 1
if ($LASTEXITCODE) { throw '短区间重放失败' }
```

## 联动绘制和次日分配

`Display` 包含一天的四路轨迹比较，三种次日分配，最后是连续十天飞行。下面可以只测选定负载。每组先运行同天数的单路无画面参照，再做定速联测。两次运行都保留在同一日志。首帧在逻辑时钟启动前绘制，GPU 按 60 Hz 运行。`PublishHz` 只调整冻结展示数据的频率。默认按逻辑时钟推算发布边界。`-WallPublish` 在每个实际刷新周期中点后的首个完整逻辑边界发布，选择居民时允许额外回显。所有权威步骤照常执行。

```powershell
$fast = @{ Lanes=8; TownLanes=6; Grain=8; CandidateFlags=37 }
./tools/ss.ps1 -Suite Wide @fast -InputLanes 4
./tools/ss.ps1 -Suite Packed @fast -InputLanes 4
./tools/ss.ps1 -Suite Packed @fast -InputLanes 4 -ProposalBudget 32768
./tools/ss.ps1 -Suite Separate @fast -InputLanes 4
./tools/ss.ps1 -Suite Flight @fast -Days 10 -PublishHz 120
./tools/ss.ps1 -Suite Flight @fast -Days 10 -PublishHz 60 -WallPublish
./tools/ss.ps1 -Suite Flight @fast -Days 10 -PublishHz 60 -WallPublish -TargetHz 2400
./tools/ss.ps1 -Suite Separate @fast -InputLanes 4 -ProposalBudget 131072 -WallPublish
./tools/ss.ps1 -Suite Separate -Lanes 4 -TownLanes 0 -Grain 8 -CandidateFlags 37 -InputLanes 4 -ProposalBudget 131072 -WallPublish
./tools/ss.ps1 -Suite Separate @fast -Days 10 -InputLanes 4 -ProposalBudget 131072 -WallPublish
./tools/ss.ps1 -Suite Separate @fast -Days 10 -InputLanes 4 -ProposalBudget 131072 -WallPublish -AuditLanes 4
./tools/ss.ps1 -Suite Separate @fast -Days 10 -InputLanes 4 -ProposalBudget 131072 -WallPublish -AuditLanes 4 -ReuseAllocation
./tools/ss.ps1 -Suite Separate @fast -Days 10 -InputLanes 4 -ProposalBudget 131072 -WallPublish -AuditLanes 4 -ReuseAllocation -TargetHz 2400
./tools/ss.ps1 -Suite Separate @fast -Days 30 -InputLanes 4 -ProposalBudget 131072 -WallPublish -AuditLanes 4 -ReuseAllocation -TargetHz 2400
```

`TargetHz` 只适用于单独的墙钟联测，默认 2,000。另有设定为 2,400 的飞行与名额竞争实验，以测量超出原定速上限的余量。各组都用 6,000 步一天和相同日志核验，步率都用实际步数除以推进秒数。30 天组额外记录每个日界处的墙钟，用相邻日界的间隔计算逐日吞吐。定速等待、日界结算、后台任务和逐步对照照常计入。较早的存量日志没有逐日计时。

分配组在逻辑日开始时才启动后台准备。每次试验都生成完整输入。`InputLanes` 仅用于生成志愿。随后单路按确定顺序处理申请。`ProposalBudget` 是每次工作许可最多可处理的申请数，日界到达时等待剩余任务全部结清。多日运行逐日验证，除最后一日的终审外，验证成本也在实测推进墙钟内。

`AuditLanes` 默认 0，日界在主线程核验。设为 1 让求解线程在完成后先做相同的串行核验，2 至 16 可在后台按编号分区全量核验。只用于多日分配，每次均于日界交付。`Audit` 组只测相同终态的核验成本，先与通用求解器逐次核对，再交替计时，不重复计入求解。

`Recycle` 组用不同志愿填满上一轮的名额，验证未完成时拒绝复用，结算后重新生成全部志愿，与通用 Matching 逐笔比较。再交替测准备和求解。`-ReuseAllocation` 仅适用于多日的 `Packed` 或 `Separate`，在同一份已释放使用权的存储内清空并重建所有动态数据，仍可分别配合主线程或后台核验。

## 可选的跨编译器对照

已按上文完成 `Build` 后，在同一仓库中执行。要求 WSL2 能访问当前 Windows 目录，Linux 端已安装 CMake、Ninja、G++、Clang++。换用本机的发行版名即可。脚本对 GCC 启用可选 AVX2 编译单元，Clang 则关闭它，让同一组申请用例也覆盖回退实现。

```powershell
$os = 'Ubuntu-22.04'
wsl.exe -d $os --exec bash tools/ss-posix.sh
if ($LASTEXITCODE) { throw 'Linux 构建或选定测试失败' }
./tools/interop.ps1 -WindowsDir out/ss/Release -GccDir out/ss-gcc -ClangDir out/ss-clang -Distribution $os -SS -World
```

`-World` 取三千万人，省略时为 120 万人。MSVC 写第 310 步，GCC 和 Clang 各自在读回后写第 3,150 步，再交给 Clang 与 MSVC 续跑至 6,000 步。每个读者都在本机从零推进通用解到相同边界，比较解码字节并检查续跑终点。`--ss` 只启用读回一侧的优化组合。路径和两组读回关系记录在 `out/interop-*/records.txt`。物理压缩字节是否相同另列。

支持硬件事件的 Linux 主机可以另行运行 [tools/ss-perf.sh](../../../tools/ss-perf.sh)，取当前命令及其工作线程在用户态的硬件计数。运行 `bash tools/ss-perf.sh` 前需装有可用的 `perf`，并按上一步生成 GCC 实验程序。工具缺失时返回 77。硬件不支持、权限不足或计数被复用时，保留原诊断和采样占比。不要将 `<not supported>` 记作零。脚本不修改系统设置。

## 回归证据和未验证项

| 内容 | 记录 |
| --- | --- |
| 起点 | [HEAD](tests/head.txt)、[初始分支和工作区](tests/status.txt)、[原版 CTest](tests/original-ctest.txt) |
| Windows | [MSVC Release 测试](tests/final-ctest.txt)、[部分测试正文](tests/final-selected.txt)、[141 项 Node 测试](tests/month-node.txt) |
| WSL2 Ubuntu 22.04 | [GCC 版本](tests/gcc-compiler.txt)与[选测](tests/final-gcc-ctest.txt)、[Clang 版本](tests/clang-compiler.txt)与[选测](tests/final-clang-ctest.txt) |
| 联动存档交换 | [三千万人、两次接力、四次读回](tests/interop-world.txt) |
| 性能计数器 | [WSL2 事件不可用](tests/pmu.txt)、[Windows 可枚举的源](tests/wpr-sources.txt)。未采集硬件缓存计数 |
| ThreadSanitizer | GCC 的最小线程程序在 [默认构建](tests/tsan.txt)及[非 PIE 构建](tests/tsan-nopie.txt)中均在运行库启动时报地址映射错误。未能用该工具检测引擎 |

测试文本把仓库绝对路径替换为 `.`，保留退出情况和运行时输出。图形仅在 Windows 测试。存档互读限于表中所列的 x86-64 环境和压缩档组合。没有用跨工具链的单日结果推断任意平台、任意输入和全部天数都相同。

## 单个实验的参数

- `meridian_combined` 顺序为 rows、cities、lanes、days、checkpoint、regional、trace、workshops、prepared、local、basins、expanded、grain、flags、town_lanes、checkpoint_tick。指定最后一项时会额外比较恢复后的规范字节。其余存读档默认在第 110 步边界。
- `meridian_settlements` 接受 places、share、lanes、days、dense、stagger、compact、basins、grain、profile、flags。profile 为 0 时测吞吐，1 时分解调度，2 时另做软件缓存模型。
- `meridian_replay` 接受 rows、lanes、days、camera、stop、grain、flags、town_lanes。camera 从 0 到 3 依次为无画面、固定、飞行和远近交替。仅提取显示数据，GPU 绘制另测。
- `meridian_observe` 的模式 2 会先跑完整四路对照，模式 3 只先跑串行无画面对照。旧参数之后可追加目标步率、总路数、乡镇路数、粒度、开关、日数、发布频率、分配输入生成路数、每次许可申请预算、墙钟发布开关、后台核验路数、缓冲区复用开关。jobs 0、4、5、6、7、8、9 依次为不分配、通用分配、紧凑堆、SSE2 分块、AVX2 分块、AVX2 合并状态和独立组首。后六者都在计时内生成完整输入。
- `meridian_competition` 接受 rows、input_lanes、method、scattered、budget、order、可选的 pairs。method 0、1、2、3 分别为通用、紧凑、逐笔双路对照、复用后再逐笔对照。order 0 到 5 依次为堆、标量分块、SSE2 分块、AVX2 分块、AVX2 合并状态和独立组首。日志中的 `avx2` 与 `sse2` 给出实际使用的指令集，均为 0 时采用相应的标量实现。

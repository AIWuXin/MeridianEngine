# 运行时与外部 SDK 复现实验

[八项验收](../../RUNTIME-REPORT.md) · [实测表格与曲线](MEASUREMENTS.md) · [公开接口](../../RUNTIME.md) · [外部双岸示例](../../../examples/runtime_sandbox/README.md)

本组记录来自 `0.3.0+runtime.1` 本地开发。基线为发布标签 `v0.3.0`，提交 `c294ee3448e9a9725f0504919ba95bb0f0d1da5a`。实测开发包使用 `0.3.0 EXACT`，正式 SDK 和示例改用 `0.4.0 EXACT`。下列命令面向正式包，历史性能与长时测量保留原始记录。运行时应用额外检查 Core 的 `MERIDIAN_RUNTIME_API` 是否至少为 1。没有改写 [上一轮 SS 记录](../SS/README.md)。

## 环境与记录范围

- Windows 11 x64，Intel Core i5-14600KF，32 GiB 内存，GeForce RTX 4060 8188 MiB，驱动 610.88，桌面 60 Hz。Visual Studio 2022，MSVC 19.31，CMake 4.2.0，PowerShell 7.7.0，Node.js 22.22.0，Git 2.51.0。Windows 计时程序用 Release，启用严格警告。小客户端另测 Debug。
- WSL2 Ubuntu 22.04 x86-64，Linux 6.18.58.1，GCC 11.4，Clang 14.0，Ninja 1.10.1，CMake 3.22.1。Linux 只测无窗口功能、跨编译器对照和插桩。Windows 计时与 Linux 插桩各自归档。
- 先保存 [工作树状态](status.txt) 和 [HEAD](head.txt)。[原版边界检查](baseline-bounds.txt) 的安装状态为 unchecked。[原版 Windows CTest](base-ctest.txt) 100 项、[Node](base-node.txt) 141 项、[旧日志](baseline-history.txt) 377 次。原版启动参数与 [重复 260 步摘要](base-repeat.txt) 同列，分别有 [第一次](original-1.txt) 和 [第二次](original-2.txt) 运行输出。
- [A 逐步轨迹](trace-A.txt) 和 [B 逐步轨迹](trace-B.txt) 为仓库外 CLI 输出的 JSONL。可读数据保留单独字段，64 位摘要应按字符串或无损整数读取。规范档及重启后缀、真实窗口 PNG 和逐帧 CSV 随完整验收包提供。源码中的两条小轨迹供离线测试，无需运行大世界。

## Windows 从零构建与隔离

从仓库根目录运行。使用可写的短路径，选择一个尚不存在的外部输出目录。`-Window` 会打开三个自动操作的真实窗口，测试期间请保持可见桌面。无桌面可去掉此开关，届时没有窗口验收数据。外部应用关闭 CMake 用户与系统包注册表，明确指定安装目录。脚本会核对缓存、编译与链接跟踪、图形输入文件、运行库、安装包搬迁与读回。

```powershell
$run = Join-Path ([IO.Path]::GetTempPath()) ("meridian-run-" + [guid]::NewGuid())
./tools/runtime.ps1 -Build out/runtime -OutputDir $run -WithDebug -Window -RuleChange
if (!$? -or $LASTEXITCODE) { throw "runtime" }
node tools/check-runtime.cjs "$run/acceptance" --window --rule --diagnostics
if ($LASTEXITCODE) { throw "evidence" }
$delivery = "$run-delivery"
./tools/package-runtime.ps1 -Acceptance "$run/acceptance" -Destination $delivery
if (!$? -or $LASTEXITCODE) { throw "package" }
Expand-Archive -LiteralPath "$delivery/Meridian-SDK-0.4.0-MSVC-x64.zip" -DestinationPath "$run-kit" -ErrorAction Stop
& "$run-kit/verify-rule.ps1"
if (!$? -or $LASTEXITCODE) { throw "consumer rule" }
```

如需只运行搬迁，可用 `./tools/check-runtime.ps1 -SdkDirectory <已安装 SDK> -WithDebug -Window -Diagnostics -RuleChange`，指定新的 `-OutputDir`。完整打包还会核对上一层的 CTest 和 Node 结果。最后一个脚本只用解压目录中的安装包和示例，以及本地编译工具。它在新目录编译原配方，再修改一行配方，核对 S1 恢复和不兼容规则拒绝。

MSBuild 有时会忽略系统临时目录下的头文件读取记录。这会让配方改动后仍然运行旧程序。`verify-rule.ps1` 检查三个受影响目标的依赖跟踪，全部包含 `rules.hpp` 才采用增量编译。否则，脚本输出 `example_build=rebuild`，只在刚创建的示例构建目录执行 `--clean-first`。两种路径均不重新编译引擎。`check-runtime.ps1` 还会将 MSVC 的 `/showIncludes` 结果和编译、链接跟踪一起核对，确保实际使用安装后的头文件及库。

本机 CMake 4.2.0 使用部分混合中文、数字和空格的构建目录或安装前缀时，会在写入配置缓存前退出。`verify-rule.ps1` 和 `check-runtime.ps1` 在输出路径含非 ASCII 字符时将编译目录分离至系统临时目录，源码、结果和存档仍在指定位置。若安装前缀也受影响，编译时用安装包的完整副本。脚本对照各文件的修改时间和 SHA-256 校验副本，并保留原包。编译目录分别记录在输出下的 `cmake-build.txt` 和 `proof/cmake-build.txt`。若临时目录也受影响，可将当前 PowerShell 进程的 `$env:TEMP` 和 `$env:TMP` 设置为一个可写的英文短路径。打包时只替换编译日志中的本机路径，`@cmake` 表示 CMake 程序，`@build` 表示分离的编译目录。

[中文与空格路径专项复测](windows-relocation.txt) 复用已验收的安装目录，在 `安装依赖 4 到 6` 下核对首次构建、搬迁和改配方三组测试。运行命令为 `./tools/check-runtime.ps1 -SdkDirectory "$run/acceptance/relocated sdk" -OutputDir "$run/安装依赖 4 到 6" -SkipSmallExamples -RuleChange`。另在系统临时目录执行开发者包的 `verify-rule.ps1`，触发示例重建后，4 步配方完工于 18 / 30，6 步配方完工于 20 / 36，恢复后 103 条记录相同，68 个 SDK 文件未修改。

## Windows 联动与性能

[主脚本](../../../tools/runtime-bench.ps1) 将所有结果放进指定的新目录。下例也可按需单选其中的套件。`Baseline` 需要一个含已发布标签的本地 Git 仓库，源码 ZIP 没有 Git 历史。使用同一个结果目录分套件依次运行，保留基线的构建以进行 `legacy030` 旧档往返。脚本在独立副本检出 c294ee3。原 [ss.ps1](../../../tools/ss.ps1) 的历史 Prepare 和 Baseline 继续保留 607cde4 的含义。

```powershell
$logs = "out/rt-reproduce-" + [guid]::NewGuid()
foreach ($suite in 'Baseline','OldSdk','Proof','Pairs','Years','Graphics','Extended','Allocation','Data') {
    ./tools/runtime-bench.ps1 -Build out/runtime -Suite $suite -Results $logs -Billion
    if (!$? -or $LASTEXITCODE) { throw $suite }
}
# 仅供单处理器组、至少三个高性能物理核且有能效核的 Windows 机器
foreach ($suite in 'Placement','Owners') {
    ./tools/runtime-bench.ps1 -Build out/runtime -Suite $suite -Results $logs
    if (!$? -or $LASTEXITCODE) { throw $suite }
}
```

`-Billion` 只在 Data 中增加十亿次生命周期操作。完整基准包含多次 3000 万人长测、大档比较和 1080p 图形输出，耗时以机器和后台负载为准。验收单个外部 SDK 不需要运行这些实验。

### 数据与入口

| 套件 | 归档与口径 |
| --- | --- |
| Baseline | 原版 [Smoke](raw/base-smoke.sslog)、[Matrix](raw/base-matrix.sslog)、[Globe](raw/base-globe.sslog)、[Year](raw/base-year.sslog)、[Flight](raw/base-flight.sslog)、[Separate](raw/base-separate.sslog)。原始程序与原脚本运行。 |
| OldSdk | [旧安装拒绝记录](old-sdk.txt)。将发布版安装到仓库外，CMake 必须正确找到它，并因缺少 Core Runtime API 1 拒绝。可用 `-OriginalBuild` 直接指定已构建的原版目录。 |
| Proof | [矩阵对通用求解器](raw/sdk-matrix.sslog)、[全规模对通用求解器](raw/sdk-globe.sslog)、[矩阵对原 SS](raw/ss-matrix.sslog)、[全规模对原 SS](raw/ss-globe.sslog)、[跨版本档](raw/legacy030.sslog)。`--runtime` 以原单路通用路径为参照，`--runtime-ss` 以同参数原优化路径为参照。 |
| Pairs | [同一二进制交替五对](raw/pairs.sslog)，每次 3000 万人、1 日、6000 步。按两组各自的总步数与总推进墙钟计算。 |
| Years | [原 SS](raw/ss-year.sslog) 与 [运行时](raw/sdk-year.sslog)，各 360 日。每个 30 日窗口 18 万步。 |
| Graphics | [离屏飞行](raw/sdk-flight.sslog) 10 日，[每日分配](raw/sdk-separate.sslog) 30 日。1920×1080、目标 2400 步/秒、按墙钟每秒发布 60 次。 |
| Extended | [单镇 96000 日和 60 万人 513 日](raw/sdk-horizon.sslog)，[3000 万人 513 日](raw/sdk-extended.sslog)。单镇调用乡镇程序，其余两项使用注册系统。 |
| Allocation | [完整逐申请比对及两种布局交替计时](raw/cutoffs.sslog)，[新布局联动](raw/sdk-detached.sslog)。新布局把当前最差名额单独存放，允许同时归约组首与组内数据。 |
| Placement / Owners | 使用原布局和同一工作量。[三方分核](raw/sdk-placed.sslog) 和 [双线程分核](raw/sdk-owners.sslog) 只约束实验进程的指定线程。后者放开绘制。默认关闭，两者均不包含在 All 中。 |
| Data | [3000 万实体](data-scale.txt)、[1% 反复替换](data-churn.txt)、[十亿次操作](data-billion.txt)、[千万关系](data-relations.txt)、[百万锚点优化前](data-spatial.txt) 和 [优化后](data-spatial-final.txt)、[99,200 行程局部及全局编辑](data-roads.txt)。Data 复现当前实现，保留优化前记录作历史对照。 |

计时组合固定为 `flags=37`、`grain=8`、8 路含 6 路乡镇。矩阵中还刻意改变配置。10 万人的逐步对照用 4 路。60 万人使用 1 路无图、4 路固定、8 路飞行及缩放，分别改变粒度、调度延迟和读取时机。两个非计时覆盖用例有单独的候选位组合。所有日志都保留实际参数和种子。

每日分配固定四路生成、单路提交申请、四路核对，每批最多 131072 次申请。复用分配空间，每天重新生成全部 1.2 亿志愿。前 29 次核账与模拟重叠，最后一次在结束时核账。重试次序和挤出者逐申请比对另在 Cutoffs 完成。GPU 日志的 `observed_ready_tick=0` 表示到日界时尚未看见就绪信号。`commit_ms` 包含等候和收取结果。时间目标以 2400 计算，2000 是持续吞吐的验收线。

图形程序计时前先按单路建立状态及大档参照。`advance_ms` 到最后逻辑步为止，`elapsed_s` 包含排空。`saving_peak_bytes` 是写盘期间按帧抽样的工作集，`peak_working_set_bytes` 覆盖整个进程。新增的恢复试验同时保留原世界与读回世界。`recovery_ms` 含解码及恢复优化提示，`validation_ms` 计规范流校验。每步与每帧耗时不可相加，后台写入也会与推进重叠。

### 仅复核存量记录

```powershell
node tools/check-ss.cjs docs/benchmarks/SS/raw --json
if ($LASTEXITCODE) { throw "historical records" }
node tools/check-ss.cjs docs/benchmarks/Runtime/raw --json
if ($LASTEXITCODE) { throw "runtime records" }
node tools/runtime-tables.cjs out/tables
if ($LASTEXITCODE) { throw "tables" }
```

[日志检查器](../../../tools/check-ss.cjs) 能拒绝工作量缩减、缺失窗口、运行时执行计数不符和错报参数。`--pack 目标目录 运行结果目录...` 按输入目录名生成新文件，保留原输出、参数、进程墙钟与工作集采样。`runtime-tables.cjs` 从本仓库归档重新生成表格与 SVG。输入日志保留到微秒量级不代表测量精度达到微秒。

## Linux 复验与检测限制

在 Linux 文件系统中放置仓库源文件。测试脚本通过 `mktemp` 创建新的仓库外树，关闭包注册表并检查 Ninja 的实际编译和链接命令。设置 `TMPDIR` 时需在源码外。可选的第二个参数指向含 Windows 版 `S0.bin S1.bin A.bin B.bin A.jsonl B.jsonl` 的目录，例如完整包的 `evidence/relocated/evidence`。若同目录另有 `linked-260.bin`，还会比较联动档。该档可用原 0.3.0 程序的 `meridian_replay.exe 100000 4 1 1 260 8 37 0 --export linked-260.bin` 生成。只有源码时，省略第二个参数可在 GCC 和 Clang 间复核小档。

```bash
set -euo pipefail
JOBS=6 bash tools/runtime-posix.sh both "$HOME/meridian-windows-reference"
bash tools/runtime-probes.sh
JOBS=4 bash tools/runtime-sanitizers.sh address
MERIDIAN_TSAN_GDB=1 JOBS=3 bash tools/runtime-sanitizers.sh thread
```

- [最终跨编译器日志](lx-release.txt) 及 [较早的联测](lx-full.txt) 包含 GCC 开启名额 AVX2、Clang 关闭名额 AVX2 的构建。二者均通过 102 项引擎测试、18 个原安装客户端和三项双岸测试。比较四份沙盒档、两条轨迹、独立重启及 10 万人第 260 步联动档。Windows 没有换成 Linux 的图形程序。
- [本机探针](probes-posix.txt) 中 `perf` 缺失，当前进程的硬件周期事件返回 ENOENT。硬件计数未测。默认 TSan 启动遇到映射冲突，单次非 PIE 最小程序成功。随后实测引擎，保留 [第一次失败](lx-thread.txt) 及 [GDB 调用栈](tsan-backtrace.txt)。崩溃发生在动态加载期间为 TSan 分配器预留地址时。
- [同一批插桩程序的 GDB 重试记录](lx-thread-gdb.txt) 覆盖调度、实体、路网、球面查询、到期任务、分页表、外部注册和沙盒业务。保留地址随机化。只对 TSan 明确的映射报错，或调用栈同时命中 `internal_mmap`、`InitializeAllocator` 和 `_dl_init` 的启动失败重试。定向用例全部成功执行。任意竞争报告及其他程序错误都会立即终止，启动次数已记录。该流程需要 GDB，默认模式不重试段错误。
- [ASan、泄漏及 UBSan 日志](lx-address.txt) 在 GCC 的 Debug 插桩构建上执行相同八项定向用例。没有以这些慢速构建测量吞吐。以上检测未覆盖 Win32 窗口、D3D11、全规模长测或 ARM。

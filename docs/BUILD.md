# 构建、接入和版本管理

外部系统注册、动态实体和双岸粮运示例见 [0.5.0 的安装与迁移流程](RUNTIME.md)。下文另列查看器与完整离线包的构建流程。

运行环境为小端、64 位，C++20 和 CMake 3.22 以上。Windows 图形后端使用 Windows SDK 的 D3D11、DXGI、D3DCompiler。无窗口部分只需要标准库、线程库与平台文件接口。正常构建和运行均无需网络、模型服务、脚本运行时或引擎编辑器。

## 从 0.2–0.4 升级到 0.5.0

将调用方的 `find_package` 版本改为 `0.5.0 EXACT`，选用新的安装目录和构建目录，重新编译并链接应用。使用[时间窗口](TEMPORAL.md)需要 Core Runtime API 2，示例项目会检查导出属性 `MERIDIAN_RUNTIME_API`。逐步接口继续可用。

0.4.0 在 Core 中提供运行时、动态实体与路网编辑，保留 0.3.0 引入的 `LocalTransit::prefer_two_queues`、`LocalTransit::restart_empty` 和 `MeterState::write`。原有调用默认沿用通用队列。[SS 实验](benchmarks/SS/README.md)显式启用优化组合，查看器的运行倍速保持不变。

新版能读回旧版联动存档。新建的长期实验使用滚动日历，旧程序无法读取这种新格式。需要在两版之间切换时请另存一份旧档。时间上限和跨版本测试范围见[存档说明](SS-CONTRACT.md)。

## 从源码构建

在源码根目录打开 PowerShell，使用 Visual Studio 2022 的 x64 C++ 工具链和 Windows SDK。

```powershell
cmake -S . -B out/win64 -G "Visual Studio 17 2022" -A x64 -DMERIDIAN_STRICT=ON
cmake --build out/win64 --config Release --parallel 6
ctest --test-dir out/win64 -C Release --output-on-failure --no-tests=error
cmake --install out/win64 --config Release --prefix "$PWD/out/installed-0.5.0"
.\out\win64\Release\meridian_viewer.exe
```

只需要看画面时，可将构建命令改为 `cmake --build out/win64 --config Release --target meridian_viewer --parallel 6`。运行前确认同目录的 `coast.atlas` 已复制。即使只改图集，构建任一图形实验时也会重新检查并同步。着色器嵌入库内，修改 `shaders/pixels.hlsl` 会触发重新配置。

Linux 示例使用 GCC 或 Clang 与 Ninja。复制到普通本地文件系统即可构建。

```sh
cmake -S . -B out/linux -G Ninja -DCMAKE_BUILD_TYPE=Release -DMERIDIAN_STRICT=ON
cmake --build out/linux --parallel 5
ctest --test-dir out/linux --output-on-failure --no-tests=error
cmake --install out/linux --prefix "$PWD/out/linux-sdk"
```

| 配置项 | 用途 |
| --- | --- |
| `MERIDIAN_BUILD_LABS` | 独立构建默认开启，生成负载、跨平台验证工具和可用的查看器 |
| `MERIDIAN_D3D11` | 仅 Windows 默认开启，关闭后不需要图形设备，不导出 D3D11 目标 |
| `BUILD_TESTING` | 构建 CTest。图形回读测试含 WARP，较长的集成实验在优化配置下运行，大规模性能实验需另行运行 |
| `MERIDIAN_STRICT` | 在本项目把常规警告当作错误，不向消费端传递警告策略 |
| `MERIDIAN_ROUTE_SIMD` | 默认开启。为支持的处理器构建向量化的两跳标签扫描，运行时按能力选择。设为 `OFF` 只保留标量实现，便于重放对照 |

最小安装可以同时关闭实验、测试和图形。三个跨平台库各自独立。多配置生成器需要给 `--build`、`--install` 指定相同的配置，并给 CTest 指定 `-C`。每种架构与工具链使用单独的构建目录。

## 在另一个项目里使用

把整个安装目录复制到任意位置。消费项目只保留自己的源文件和 CMake 配置。下面是可运行的最小项目。

```cmake
cmake_minimum_required(VERSION 3.22)
project(MySimulation LANGUAGES CXX)
find_package(MeridianEngine 0.5.0 EXACT CONFIG REQUIRED COMPONENTS Core)
add_executable(sim main.cpp)
target_link_libraries(sim PRIVATE Meridian::Core)
```

```cpp
#include <meridian/transit.hpp>
#include <iostream>
int main() {
    meridian::Transit traffic(2, {{0, 1, {2, 1}}});
    if (!traffic.submit({101, 0, 1}) || !traffic.submit({102, 0, 1})) return 1;
    for (unsigned step = 0; step < 4; ++step) {
        for (auto a : traffic.step())
            std::cout << a.id << " arrived " << a.finish << " waited " << a.waited << '\n';
    }
    return traffic.counts().total() == 0 ? 0 : 2;
}
```

每步容量 1、路程 2 步，两趟分别在第 2 和第 3 步抵达，第二趟等了 1 步。`Transit::now()` 是下一步编号。应用按自己的逻辑写入请求，并在步末复制要发布的结果。

### 验证已安装开发包

已下载 Windows SDK 包的用户可在解压目录中运行 `./verify-windows.ps1`。脚本将 SDK 和示例复制到新的临时目录，再核对 Release 和 Debug 的命令边界、回调数、全部事件和存档。添加 `-WithManual` 可一并编译由手册代码片段组成的独立程序，核对边界 37 保存、读回后 213 步的事件与回退次数。还可用 `./verify-rule.ps1` 在副本中把双岸示例的工时从 4 步改成 6 步，检验两条路线、旧配方拒绝和跨路数复跑。包内 `README.md` 提供入口，`api` 目录可离线查阅接口说明。

若同时保留了可信的 0.4.0 和 0.5.0 SDK 发布包，在 0.5.0 解压目录执行 `./verify-upgrade.ps1 -PreviousKit ../kit-040`。脚本用两个包自带的 `Rivergate` 工程分别编译，再保持旧版 C++ 源码不变，只更新副本中的 CMake 版本要求，用新 SDK 重编。测试比较四份存档、两条完整轨迹、11 个边界的双向读回、同边界重存和跨路数续跑。在下载包以外指定全新输出目录时可加 `-OutputDir`。仅需验证当前版时可以省略此项。

需要验证时间推进时，先用 [exact_windows](../examples/exact_windows/README.md) 检查外部命令和按步事件，再接入自己的系统。示例包含独立的逐步对照。完整验证和长跑命令见[复现实验](benchmarks/Temporal/README.md)。

以下从引擎源码根目录编译 [独立示例](../examples/consumer)。也可将该示例复制到其他目录，或直接用上面的两个文件替换示例工程。`MeridianEngine_DIR` 指向包含 `MeridianEngineConfig.cmake` 的目录。

```powershell
$sdk = "$PWD/out/installed-0.5.0"
cmake -S examples/consumer -B out/consumer -G "Visual Studio 17 2022" -A x64 "-DMeridianEngine_DIR=$sdk/lib/cmake/MeridianEngine" -DCHECK_PUBLIC_HEADERS=ON -DWITH_D3D11=ON
cmake --build out/consumer --config Release --parallel 6
ctest --test-dir out/consumer -C Release --output-on-failure --no-tests=error
```

Linux 或无图形安装将 `WITH_D3D11` 设为 `OFF`，可以用 `-DCMAKE_PREFIX_PATH="$PWD/out/linux-sdk"` 定位开发包。`CHECK_PUBLIC_HEADERS` 额外为每个顶层公开头生成独立翻译单元，能发现缺失的包含关系。加 `-DCONSUMER_STRICT=ON` 可将接入示例的编译警告作为错误处理。

用 Windows MSVC x64 的开发包时，也可以运行[独立验收脚本](../tools/check-sdk.ps1)。脚本将示例复制到一处新位置，要求 CMake 缓存中的安装路径匹配指定目录，逐个编译顶层头文件，最后从 CTest 清单和实际运行报告核对每一个示例。默认检查 Release 和 Debug 两套库。只有单个配置时加 `-Configuration Release` 或 `-Configuration Debug`，无图形包由脚本识别。

```powershell
.\tools\check-sdk.ps1 -SdkDirectory out/package-sdk
```

同一目标作用域内可以多次查找同一安装包。在导入目标前，配置会检查实际导出的组件，并核对已有 `Meridian::` 目标的配置文件路径和版本。桌面版和无图形版即使版本号相同也要分开构建。若看到 `already exists outside`，检查上层项目是否已加载了另一份 SDK，以及 `MeridianEngine_DIR` 是否指向预期目录。换包时保留旧构建用于对照，在新目录配置新依赖。

接入示例开启 `CHECK_PUBLIC_HEADERS` 后还会验证重复导入、可选 D3D11、应用自建的同名前缀目标以及另一份安装包路径。只希望按可用性启用渲染时，可在 `find_package` 中写 `REQUIRED COMPONENTS Core OPTIONAL_COMPONENTS D3D11`，再判断 `MeridianEngine_D3D11_FOUND`。不需要把任何实验代码加入游戏。

- [main.cpp](../examples/consumer/main.cpp) 从地格坐标投影到屏幕，再从屏幕拾回建筑。它提交占地修改、保存紧凑补丁、恢复、测试水位和寻路。开启图形时附加 WARP 回读。
- [flyover.cpp](../examples/consumer/flyover.cpp) 将时钟、通行、快照和相机放进同一个最小循环。半秒不出帧后仍需完成全部逻辑步。可选 D3D11 会用 WARP 检查地表、标记和拾取。
- [boulevard.cpp](../examples/consumer/boulevard.cpp) 链接 Core 与 Planet。两名旅客从同一住宅出发，一人过桥，另一人因封桥改道。示例保留第一步的街道画面，在移动房屋后对照两个地块版本，并检查四档缩放投影。
- [surface_layer.cpp](../examples/consumer/surface_layer.cpp) 只链接 Planet。在六面格网的接缝上画半径 200 米的圆，清除其中一格，核对旧版本、刷新范围和序列化结果。
- [shares.cpp](../examples/consumer/shares.cpp) 只链接 Core。带保底和上限分配二十份物资，核对容量限制、余数舍入与总量不足。
- [changes.cpp](../examples/consumer/changes.cpp) 用六个格子、两个站点、两种载重演示时间轮、涨水换网、原路抵达、排队绕行、像素缩图与选取。
- [shifts.cpp](../examples/consumer/shifts.cpp) 只链接 Core。三人竞争两席，后台任务到第 3 步才发布名单。两条行程竞争同一路口，最终都在第 6 步抵达。
- [sleeping.cpp](../examples/consumer/sleeping.cpp) 只链接 Core。两个乘客遇到停航，用九个活动步跨过两百多万逻辑步。
- [epochs.cpp](../examples/consumer/epochs.cpp) 只链接 Core。在 2³²、2⁵³、2⁶³ 逻辑步附近停航和读档。用日历、通行和工序三个下一到期时刻的最小值决定何时唤醒，核对完整存档及旅客等待时间。
- [transfer.cpp](../examples/consumer/transfer.cpp) 只链接 Core。有乘客已经上船，也有人还在排队。修改航时后，把整个网络从紧凑求解器交给通用求解器，再交回来。三人依次在第 5、11 和 16 步抵达。
- [passengers.cpp](../examples/consumer/passengers.cpp) 只链接 Core。十位旅客每人占一席，后来插入一张需要两席的优先票。三班船共载十一人，逐一检查等待、队列位置和分批到达的时刻。
- [crossings.cpp](../examples/consumer/crossings.cpp) 只链接 Core。两个城镇在同一条干线抢座。封路时让已出发者按时抵达，另两人绕行，核对优先权、等待与改道。详见[联网城市](CONNECTED.md)。
- [directions.cpp](../examples/consumer/directions.cpp) 只链接 Core。两个独立路网共享两份只读的下一跳表。东侧封路和临时改价，西侧的旅客仍按最短路线通过。
- [visits.cpp](../examples/consumer/visits.cpp) 只链接 Planet。在通行中发布另一口井，验证两个请求的路线、终点、服务顺序与等候步数。
- [recording.cpp](../examples/consumer/recording.cpp) 链接 Core 与 Planet。持久化有参数的出发和选址命令，从第 1 步分支。重建排队中的服务场并绑定日志后半段，核对加设服务点前后三人的每张回执。
- [timetable.cpp](../examples/consumer/timetable.cpp) 只链接 Core。两名乘客按时上船，另一名错过该班，示例核对预报和到达顺序。
- [meters.cpp](../examples/consumer/meters.cpp) 只链接 Core。进度从第 3 步起加快，第 5 步又放慢。原先预计第 8 步完成的分支被拒绝，实时状态第 9 步正确完成。
- [history.cpp](../examples/consumer/history.cpp) 只链接 Core。两人竞争库存，查看第二人被拒的依据，并在记录过期时明确报告。

### 把相机和模拟接在一起

可以先从 [flyover.cpp](../examples/consumer/flyover.cpp) 入手。它只读公开头，自带一张按公式填色的 32×16 菱形小图。整个程序使用合成时间，适合在没有窗口或专用显卡的机器上调试。运行 `ctest --test-dir out/consumer -C Release -R Installed.flyover -V` 可以单独观察结果。

1. 先直接推进 240 步作为参照。主机安排每步一个上桥请求，在第 72 步封桥，第 100 步开放。发出 200 趟后等待清空队列。
2. 第二遍使用 10 Hz 固定时钟与八倍速。将第 49 至 78 帧留空，恢复时一次计入全部经过的时间，每帧最多补 4 步。逻辑步完成后才从时钟扣除，保留未完成的步和不足一步的余量。这里的补步数和加速倍率均为主机选择。
3. 同时把画面交换区限制为两份。读者持有第 12 帧到第 24 帧。两份都被占用时会跳过发布，模拟继续运行。读者使用最近一次完整的画面，旧画面里的计数不随模拟改变。
4. 镜头从球面接缝上的同一地址出发并返回。每帧只给地表 8 次请求与 8 次上传，在地格逐渐缩小时改用最小图标。每帧检查焦点有地表覆盖，能选中同一地址。图形版另检查回读颜色和缺页诊断色。
5. 比对全部 200 份到达记录，包括旅客编号、出发与到达时刻、等待和跳数。这个小例子用于检查接入语义，不能用它测量实际显示器的帧率或输入延迟。

### 应用的推荐接入顺序

1. 只链接 `Meridian::Core`。固定世界种子、内容编号、阶段顺序和输入格式，先做短周期无画面测试。外部命令携带稳定编号，保存重放必需的实际参数。
2. 在同一输入下更改工作线程数，以完整规范存档或逐记录比对作为判据。只在逻辑步边界发布完成的世界状态。
3. 链接 `Meridian::Planet`，用固定站点顺序生成整数通行图。把静态地图的版本、地格和道路编号绑定至内容版本。
4. 链接 `Meridian::Pixels` 整理批次。Windows 可加 `Meridian::D3D11`，它公开依赖 Planet 与 Pixels。渲染只读快照。检查固定镜头、飞行、存读档期间的日末结果。
5. 固定已验收的精确 SDK 版本。升级时在新目录构建，回归通过后再改变应用的版本约束。应用层的存档迁移与 SDK 版本分别管理。

## 分发和工具链

Windows 开发包是静态库，仍需匹配架构、编译器 ABI、配置及 C++ 运行库。默认 Release 用 `/MD`，Debug 用 `/MDd` 且库名有 `d` 后缀。公开编译特性包含 C++20。发布目录的 SDK 同时带有 Release 和 Debug 库，按构建配置选择。其他平台从源码重建。源码默认构建的 Windows 查看器依赖系统图形组件和 Microsoft Visual C++ 2015–2022 x64 运行库。单独分发的 `viewer` 用 `/MT` 静态链接运行库，仍需要系统的 D3D11 与 D3DCompiler 47。无窗口运行不创建图形设备。

`cmake --install` 只复制库、公开头文件和 CMake 配置。发布的 SDK ZIP 将这棵安装树放在 `sdk/`，并在同级附带 `exact_windows/`、`manual/`、`Rivergate/`、`api/` 和验收脚本。应用只需要指向 `sdk/`。合成负载、图集、查看器和参考存档另行分发。安装后的 CMake 目标通过自身路径相对定位头文件和库。若存在多个 ABI 或版本的开发包，请为它们使用各自的安装根和独立的 CMake 缓存。

### 使用 0.5.0 的四份发布包

| 压缩包 | 解压后从哪里开始 |
| --- | --- |
| Review · Windows x64 | 打开 `index.html` 查看离线手册和实测图表，或运行 `bin/rivergate_view.exe`。此包包含 SDK、源码、示例和证据 |
| SDK · MSVC x64 | 在 `exact_windows`、`manual` 和 `Rivergate` 中分别构建时间推进示例、手册项目和双岸粮运。头文件、两套静态库及 CMake 目标位于 `sdk` |
| Source | 在 `source` 目录用 CMake 构建。旧版工作树对照需要含相应标签和历史提交的 Git 仓库 |
| Viewer · Windows x64 | 运行 `viewer/meridian_viewer.exe`，保留同目录的 `coast.atlas` |

四个 ZIP 都在 `SHA256SUMS.txt` 中列出。下载后，可在同一目录用 PowerShell 检查拿到的 ZIP。只下载部分附件时，脚本仅验证本地存在的附件。

```powershell
$checked = 0
foreach ($line in Get-Content -LiteralPath SHA256SUMS.txt) {
    if ($line -notmatch '^([0-9a-fA-F]{64})  (Meridian-[\w.-]+\.zip)$') { throw 'invalid checksum line' }
    $hash, $zip = $Matches[1], $Matches[2]
    if (Test-Path -LiteralPath $zip -PathType Leaf) {
        if ((Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash -ne $hash) { throw $zip }
        ++$checked
        "Verified $zip"
    }
}
if (!$checked) { throw 'no listed ZIP found' }
```

若要重新生成这些发布包，先按[验收说明](benchmarks/Temporal/README.md)运行 `runtime.ps1 -WithDebug -Window -RuleChange`，取得成功的 `acceptance` 目录。用下方静态运行库配置生成独立查看器。再执行以下命令，将路径换成本次构建目录。该流程不依赖影片。

```powershell
./tools/package-runtime.ps1 -Acceptance ../validation/acceptance -ViewerDirectory out/viewer-ship/Release -Destination ../kits-0.5.0
```

脚本核对安装树、系统接口、外部运行结果和时间推进报告，重放分支，检查离线导览中的本地文件和章节链接，并逐个读回 ZIP 成员验证内容。省略 `-ViewerDirectory` 仅生成 SDK 和 Review。每次都要使用新输出目录。

### 另行构建的带影片离线目录

`index.html` 是离线入口。`viewer` 已含可执行文件和图集。`sdk` 只含开发文件。`source` 内含测试、实验、未编译的示例与原始记录。三个同名 ZIP 各自包含一棵完整目录，影片与导览单独放在发布根目录。只用查看器时完整解开 Viewer ZIP 即可。要编译接入示例，解压 Source 和 SDK 到同一级，再在它们的上级目录执行下面的命令。

```powershell
cmake -S source/examples/consumer -B out/example -G "Visual Studio 17 2022" -A x64 "-DMeridianEngine_DIR=$PWD/sdk/lib/cmake/MeridianEngine" -DCHECK_PUBLIC_HEADERS=ON -DCONSUMER_STRICT=ON -DWITH_D3D11=ON
cmake --build out/example --config Release --parallel 4
ctest --test-dir out/example -C Release --output-on-failure --no-tests=error
```

以上命令会在当前路径下写入 `out/example`，建议在发行目录之外的新目录里操作。完整发行目录的清单会检查额外文件。若要从原目录直接编译，请把构建路径改到目录外。SDK 使用静态库，链接更新后需要重新构建使用它的应用。

### 复核带影片的本地交付

以下从完整发行目录的根执行。第一个命令使用 Node.js 比较文件清单和 SHA-256，检查本地链接、脚本模板和图集，忽略已知名称的查看器存档。第二个用 PowerShell 7.2 或以上检查三个压缩包中的每一项并解压到外部新目录。若只核对内容，可省略 `-ExtractTo` 选项。第三个命令可选，需 `ffprobe` 和 `ffmpeg` 在搜索路径上。它解码影片全部帧并比对章节、色彩标记和字幕文件。

```powershell
node source/tools/verify-package.cjs .
.\source\tools\check-zips.ps1 -Package . -ExtractTo ../checked-copy
node source/tools/check-film.cjs Meridian-Flight.mp4
```

校验清单有助于发现误改、复制遗漏和截断。它和包一起分发，无法证明来源。请先确认拿到的是可信的本地交付，再运行其中的程序与脚本。实际安装示例无需 Node.js 或 FFmpeg。

### 复查查看器交互

从完整发行目录根运行下面两条命令之一。需要 Windows 桌面和 D3D11 设备。第一条使用轻量单城。第二条依次运行单城、基础全球、工序、均匀乡镇、人口疏密、双岸联动。只想跑最后一个时把 `All` 改成 `Capital`。也可在源码目录使用 `.\tools\check-viewer.ps1 -ViewerDirectory out/win64/Release`。

```powershell
.\source\tools\check-viewer.ps1 -ViewerDirectory viewer
.\source\tools\check-viewer.ps1 -ViewerDirectory viewer -Suite All
```

[检查程序](../tools/check-viewer.ps1)先核对版本资源和图集，再让程序在隐藏窗口中执行[内建交互序列](../labs/viewer.cpp)。用独立的工作路径检验图集随程序定位。检查包括窗口大小、飞行、图层选取、规划、排队、撤销和封桥切换。不会向桌面注入按键或改写用户存档。输出列出临时日志目录，也可用 `-OutputDir` 指定新的目录。程序内部传入的窗口尺寸可以发现缩放比例漂移，实际跨显示器 DPI 切换仍需在相应设备上另测。

### 重绘手册中的 41 张图

在源码根目录按前文构建 Release 和 `meridian_gpu`，然后运行以下命令。需要能在搜索路径中找到 Node.js 和 FFmpeg。第一行使用 D3D11，生成到一个全新的目录，建议预留 500 MB 磁盘和至少 6 GiB 可用内存。第二行只重新比对已有图像。

```powershell
node tools/check-figures.cjs out/stills out/win64/Release/meridian_gpu.exe
node tools/check-figures.cjs out/stills
```

[图像检查](../tools/check-figures.cjs)调用[采集实验](../labs/gpu.cpp)的六组固定镜头，包括联动、独立街道、双岸、乡镇、服务点和全球场景。以手册里的 1280×720 PNG 为基准，按 RGB 三通道逐像素比较从显卡直接读回的图像。检查不覆盖影片编码。不同驱动、设备或系统字体可能改变少量像素，所以只要有差别就列出图名、变化像素数、最大单通道偏差及首个位置，并以非零状态退出。请先核对差异原因。脚本不会重写基准图。

### 构建静态查看器与带影片的离线目录

请将源码复制到独立的工作目录，把实录影片放在该目录的上一级，避免改动原始交付。下面从源码根构建查看器的静态运行库配置和两种 SDK 配置。静态查看器与 SDK 在不同构建树，避免混合链接运行库。

```powershell
cmake -S . -B out/viewer-ship -G "Visual Studio 17 2022" -A x64 -DMERIDIAN_STRICT=ON -DBUILD_TESTING=OFF -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded
cmake --build out/viewer-ship --config Release --parallel 4 --target meridian_viewer
cmake -S . -B out/libs -G "Visual Studio 17 2022" -A x64 -DMERIDIAN_BUILD_LABS=OFF -DBUILD_TESTING=OFF -DMERIDIAN_STRICT=ON
foreach ($cfg in 'Release','Debug') {
    cmake --build out/libs --config $cfg --parallel 4
    cmake --install out/libs --config $cfg --prefix "$PWD/out/package-sdk"
}
.\tools\package.ps1 -Movie ../Meridian-Flight.mp4 -Destination out/review
```

`package.ps1` 会先验证可执行文件、图集、SDK、实录、实验记录和独立复测，再生成离线手册、压缩包和校验清单。默认在新目录编译并运行两种配置的 SDK 示例，只要一个示例编译或运行失败就会在创建发布目录前停止。仅需重新封装已独立验收的文件时可加 `-SkipConsumerCheck`。使用 Windows PowerShell 的用户请改用 `pwsh` 7.2 以上。电影与配套字幕和章节须对应。若只有源码 ZIP，须另行提供影片，单独构建库、实验或查看器不受影响。打包工具拒绝写入已有的发布目录。

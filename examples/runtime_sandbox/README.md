# 双岸粮运 · Rivergate

一座小港口、两条跨河路线、六名信使和一间面包坊。应用自己定义工序、关系和库存规则。美术全部由本项目的 C++ 代码生成，启动时无需下载模型、地图、字体包或纹理。模拟和界面共享同一份边界状态。

## 先试一下

在 Windows 交付包的 `bin` 下运行 `rivergate_view.exe`。需要 Windows x64、VC++ 2015–2022 x64 运行库。默认停在 B 分支第 2 步。先看右侧选中的 5 号信使。按 N 六次到第 8 步，此时他已进入北岸绕行。按 G 飞向星球，再按 G 返回，暂停期间库存和进度不变。按空格播放。

| 操作 | 结果 |
| --- | --- |
| A / B | 重置到主桥常通或第 6 步临时封桥的分支。两个分支共用相同的初始状态。 |
| 空格 / N / V / R | 播放或暂停、单步、切换 1/2/4/8 倍速、重置当前分支。基础播放每秒 3 个逻辑步。 |
| 点击角色或设施 / F | 选取对象，开启或取消跟踪。地理位置按持久 ID 定位。 |
| 滚轮 / 拖动 / G | 以指针为中心连续缩放、平移、在街道和星球之间飞行。 |
| C / 右侧减号和加号 | 关桥或重开，调节通行容量。切换分支时预置指令会重新装载。 |
| E | 打开世界编辑。增删信使、切换供给、发运、增删近路、放置或移除仓棚。选位置时 Esc 取消。 |
| F5 / F9 | 在当前工作目录的 `Rivergate-saves` 中写入或读取存档，旁边保留输入文本。请从可写的文件夹启动。 |

暂停时发出的操作先进入命令队列，按 N 推进才会执行。再次编辑同一历史时，先恢复完整边界再发新命令。运行 `rivergate_view.exe --branch B --record session.txt` 可在正常退出时保存当前分支的日志。用 `--load 存档路径` 恢复，`--input` 可附加尚未入档的新命令，勿重复提交档中已有的命令。

## 仅用安装包重建

本目录可单独搬走。以下命令在只含 `Rivergate` 和 `sdk` 的父目录中执行。SDK 须来自 0.5.0 这次构建。当前示例要求 Core Runtime API 2，0.4.0 的 Core 仅声明 API 1。Windows 需要 CMake 3.22+、VS 2022 C++ x64，PowerShell 示例中的每条原生命令都会检查退出码。

```powershell
$sdk = (Resolve-Path sdk).Path
cmake -S Rivergate -B app-build -G "Visual Studio 17 2022" -A x64 "-DMeridianEngine_DIR:PATH=$sdk/lib/cmake/MeridianEngine" -DCMAKE_FIND_USE_PACKAGE_REGISTRY=OFF -DCMAKE_FIND_USE_SYSTEM_PACKAGE_REGISTRY=OFF -DRIVERGATE_STRICT=ON
if ($LASTEXITCODE) { throw "configure" }
cmake --build app-build --config Release --parallel 6
if ($LASTEXITCODE) { throw "build" }
ctest --test-dir app-build -C Release --output-on-failure --no-tests=error
if ($LASTEXITCODE) { throw "tests" }
./app-build/Release/rivergate_view.exe
```

不需要窗口时加 `-DRIVERGATE_WINDOW=OFF`。Linux 使用同一份源码及为 Linux 编译的 SDK。在父目录运行下列命令。

```bash
set -euo pipefail
cmake -S Rivergate -B app-build -G Ninja -DCMAKE_BUILD_TYPE=Release \
  "-DMeridianEngine_DIR:PATH=$PWD/sdk/lib/cmake/MeridianEngine" \
  -DCMAKE_FIND_USE_PACKAGE_REGISTRY=OFF -DCMAKE_FIND_USE_SYSTEM_PACKAGE_REGISTRY=OFF \
  -DRIVERGATE_STRICT=ON -DRIVERGATE_WINDOW=OFF
cmake --build app-build --parallel 5
ctest --test-dir app-build --no-tests=error --output-on-failure
```

`registration` 只链接 Core，展示注册、触发、命令和归档。`rivergate` 是命令行程序，`river_checks` 逐步核对模拟，`rivergate_view` 在 Windows 上启用实际窗口。应用只通过 `Meridian::Core / Planet / Pixels` 和系统库链接。Windows 窗口使用 GDI DIB 与 DWM 同步。

## 主桥怎样改变了生产

输入 `A.txt` 和 `B.txt` 只差封闭和重开主桥两条命令。第 3 步发运六袋小麦。主桥在路段 2，单步放行一人。备用路线为 4、5、6。已进入路段的行程一直走到既定离开时刻，排队者在路况变化后重选。竞争者先后顺序由逻辑输入决定。

| 5 号信使 | 实际经过的路段 | 到达 | 入库 | 开工 | 完成 | 第 60 步面包 |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| A 常通 | 1 → 2 → 3 | 13 | 14 | 14 | 18 | 6 |
| B 封桥 | 1 → 4 → 5 → 6 → 3 | 23 | 24 | 26 | 30 | 6 |

B 中其他信使等到第 10 步主桥重开，先于 5 号到达。5 号送达时工位仍被占用。每批生产消耗一袋小麦和一份柴薪，从预发行源账户转入一个面包。每一逻辑步先结算原有工序到期，再处理收到的小麦，最后尝试开工。整批预留失败时不会只扣一种原料。

## 从命令行重放

直接使用交付包时在父目录运行下列命令。从源码构建后把第一行改为 `$cli = (Resolve-Path app-build/Release/rivergate.exe).Path`。输出统一放在新目录中。

```powershell
$cli = (Resolve-Path bin/rivergate.exe).Path
$logs = (Resolve-Path Rivergate/inputs).Path
$run = New-Item -ItemType Directory -Path ("run-" + [guid]::NewGuid())
Push-Location $run
try {
    & $cli --seed 464384013 --lanes 1 --to 2 --save S0.bin
    if ($LASTEXITCODE) { throw "S0" }
    & $cli --load S0.bin --input "$logs/A.txt" --lanes 1 --to 60 --expect A --trace A.jsonl --save A.bin
    if ($LASTEXITCODE) { throw "A" }
    & $cli --load S0.bin --input "$logs/B.txt" --lanes 8 --reverse --jitter --record B.txt --trace B.jsonl --timing B-time.json --save-at 8 S1.bin --expect B --save B.bin
    if ($LASTEXITCODE) { throw "B" }
    & $cli --load S1.bin --to 8 --query 5
    if ($LASTEXITCODE) { throw "query" }
    & $cli --load S1.bin --lanes 4 --grain 3 --to 60 --expect B --trace resumed.jsonl --save resumed.bin
    if ($LASTEXITCODE) { throw "resume" }
    & $cli --compare B.jsonl resumed.jsonl --from 8
    if ($LASTEXITCODE) { throw "events" }
    if ((Get-FileHash B.bin).Hash -ne (Get-FileHash resumed.bin).Hash) { throw "state" }
} finally { Pop-Location }
```

S0 是第 2 步的开桥边界，还没有输入分支命令。S1 是 B 的第 8 步，在途有 6 袋小麦，5 号正在路段 4 上，第 10 步的重开命令已在档内。`--save-at` 冻结后交给单独线程保存。`--batch N` 逐步推进至目标或下一个保存点。启用逐步轨迹或详计时会把批次设为 1。`--seed` 用于新世界，读档从档内恢复原种子。

### 诊断

- `--trace 文件 --only 5 --from 6` 输出指定对象和共享的道路、命令记录。`--query 5` 输出该对象在终点的状态、货物和库存。`--record 文件` 写入命令行本轮载入的新命令。
- JSONL 的 `step` 表示决策步，`boundary` 表示完成后的边界，`at` 表示事件生效的逻辑时刻。时间单位为 tick。`module / object / reason` 表示模块、持久 ID 和原因。每次放行记录道路与退出步，每次提交保留完整输入。`world` 行保留 5 号或筛选对象的状态及全局库存。
- `--timing 文件` 用墙钟毫秒记录初始化、推进、冻结、保存、恢复、等待、核账和系统耗时。系统均值与峰值覆盖全程，分位数使用最近 8192 个样本。`--measure 文件` 只计整个推进循环等外层区间。后台写盘与推进可能重叠。
- `--compare 左 右 --from 8` 比较本程序产生的逐行轨迹，忽略换行风格。相等返回 0，错误返回 1，分歧返回 2 并输出首个分歧步、目标模块、对象、期望、实际和最近输入。`app-build/evidence/first-difference.json` 将第 6 步路段 2 的容量 0 改为了 2。二进制存档仍需独立逐字节比较。

### 编辑日志格式

每行是 `逻辑步 序号 操作 参数`，井号起注释。相同步内按结构、道路与关系、发运、购买排序，同阶段按序号。数字是无符号十进制，地块坐标可带负号。序号不必连续。见 [实例](inputs/edited.txt)。

| 操作 | 参数与含义 |
| --- | --- |
| `dispatch 6` | 按持久 ID 最多派出 6 名空闲西岸信使 |
| `capacity 2 0` | 道路 2 关闭，改正数即重开并设置单步容量 |
| `road 1 3 4 2` / `erase_road 9` | 新路的始点、终点、耗时和容量。按 ID 移除 |
| `spawn` / `retire 11` | 新建空闲信使或移除指定对象。在途和排产中的对象受保护 |
| `supply 1 2 0` | 关闭设施 1 至 2 的供给边，末位 1 为恢复 |
| `place 5 5` / `remove 12` | 在允许的岸边地块放置 2×2 仓棚，或按 ID 移除 |
| `move 11 1` | 将空闲信使迁至分区 1 |
| `buy 6` | 由信使 6 购买一份面包，按先后顺序裁决库存竞争 |

## 最后改一条规则

保留原始构建及其 `app-build/evidence`。复制 `Rivergate` 为 `Changed`，只在 [rules.hpp](rules.hpp) 中把 `work_ticks = 4` 改为 `work_ticks = 6`。使用同一 SDK 在新目录构建。新版规则会改变存档的业务签名，旧 S1 应明确被拒绝。

```powershell
cmake -S Changed -B changed-build -G "Visual Studio 17 2022" -A x64 "-DMeridianEngine_DIR:PATH=$sdk/lib/cmake/MeridianEngine" -DRIVERGATE_WINDOW=OFF -DRIVERGATE_STRICT=ON
if ($LASTEXITCODE) { throw "configure" }
cmake --build changed-build --config Release --parallel 6
if ($LASTEXITCODE) { throw "build" }
ctest --test-dir changed-build -C Release --no-tests=error --output-on-failure -V
if ($LASTEXITCODE) { throw "rule replay" }
```

新的 A 在第 20 步完成 5 号的面包。B 在第 36 步完成，等待前两批生产的时间也增加了。测试会创建新 S0 与新 S1，在新进程重放后比较事件流和终态字节。4 步和 6 步是两种验收配方，其他配方应同步调整终点和断言。

本示例演示通用能力的组合方式。它只模拟一个小港口，街道、岛屿与球面地形均属示例。3000 万人口实验是单独的规模证据。

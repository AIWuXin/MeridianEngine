# 在自己的程序里推进时间

本目录是独立 C++20 项目，只依赖已安装的 `Meridian::Core`。
需要 CMake 3.22 或更新版本、Meridian Engine 0.5.0、Runtime API 2。
安装目录、应用源码和构建目录可以分别搬迁，没有网络依赖。

在 Windows 的 SDK 压缩包中，`exact_windows` 和 `sdk` 位于同一层。
在它们的父目录打开 PowerShell，执行下面的命令。

```powershell
$package = (Resolve-Path sdk/lib/cmake/MeridianEngine).Path
cmake -S exact_windows -B build -G "Visual Studio 17 2022" -A x64 "-DMeridianEngine_DIR:PATH=$package"
if ($LASTEXITCODE) { throw "configure" }
foreach ($config in "Release","Debug") {
    cmake --build build --config $config
    if ($LASTEXITCODE) { throw "build $config" }
    ctest --test-dir build -C $config -V --output-on-failure --no-tests=error
    if ($LASTEXITCODE) { throw "tests $config" }
}
```

使用自己安装的 Linux SDK 时，在同样的目录结构下执行以下命令。

```sh
cmake -S exact_windows -B build -DCMAKE_BUILD_TYPE=Release -DMeridianEngine_DIR="$PWD/sdk/lib/cmake/MeridianEngine"
cmake --build build
ctest --test-dir build -V --output-on-failure --no-tests=error
```

## 闹钟在第 37 步收到改期命令

[main.cpp](main.cpp) 先跑逐步实现，再让只读探针声明无动作区间。
推进到边界 37 时，闹钟依然定在第 90 步。处理第 37 步后，下一次响铃改到第 50 步。
完整的事件序列发生在第 37、50、140、230 步。两次运行都在边界 250 停止。

```text
before_input=37 due=90
boundary=250 events=4 calls=4 undeclared_calls=250 result=PASS
```

## 保存、换线程数与单向依赖

[streams.cpp](streams.cpp) 将计数器的每步值复制到 `WindowStream`。累加器按步读取，
不能直接取已经前推的计数器终值。四路实例在边界 97 保存，一路实例读回，包含第 151 步的重置命令。
每次提交都与独立逐步路径比较整段事件、最后一批事件和完整存档字节。

```text
boundary=513 commits=5 events=1026 checkpoint=97 reset=151 byte_equal=1 result=PASS
```

接入自己的系统时，先保留逐步回调。只有能证明区间中每个前缀都等价时，才提供 `declare_window`。
宿主按返回的 `steps` 推进，零步表示本次没有交付。保存、读取和显示都应使用已经提交的边界。

## 暂停时保留积压，按时交付后台结果

[host.cpp](host.cpp) 将每秒 20 步的 `FixedClock` 接到宿主帧循环，一帧最多处理 20 步，每次最多提交 8 步。两帧各过 25 ms 合成一个逻辑步。随后按四倍速经过 750 ms，产生 60 步，只处理 20 步。暂停 900 ms 后仍有 40 步待处理。恢复和加速时按实际提交量扣除积压。

后台任务从不可变输入计算新的速率。到达边界 120 时，前面的累计值是 323，速率仍是 3。宿主在这里交付结果，提交属于第 120 步的命令。下一步开始使用速率 4。程序与独立逐步计数对照，最后请求停止并确认积压没有被消费。

```text
boundary=181 amount=567 events=2 paused_debt=40 delivery=120 stopped_debt=1 result=PASS
```

计量器和待执行命令由运行时管理。`FixedClock`、显示副本和正在进行的后台任务由宿主负责恢复。应用使用 `channel` 自管存读时，也需要自行管理输入队列，不能向这种实例调用 `Runtime::submit`。

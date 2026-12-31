# Meridian Engine 0.5.0 · Windows x64 SDK

本包提供 C++20 头文件、MSVC x64 静态库及 CMake 包配置，含 Release 和 Debug。需要 Visual Studio 2022 的 C++ 桌面开发工具和 CMake 3.22 以上版本。下列脚本还需 PowerShell 7.2 以上版本。所有示例均可离线构建。

## 先验证安装

解压全部文件，在本目录打开 PowerShell 7，执行

```powershell
./verify-windows.ps1
```

脚本把 `sdk` 和 `exact_windows` 复制到新的临时目录，禁用 CMake 包注册表，再构建并运行三个示例的 Release、Debug 配置。末行应为 `relocated=1 unchanged=1 configurations=2 result=PASS`。日志保存在输出目录中，`workspace.txt` 记录实际编译目录。输出路径含中文时，脚本另建临时编译目录以兼容 MSVC 生成器。也可按[手工步骤](exact_windows/README.md)运行。

| 要做的事 | 入口 | 可以看到的结果 |
| --- | --- | --- |
| 将调度器接入自己的项目 | [运行时与存读](api/RUNTIME.md) · [最小注册](Rivergate/registration.cpp) | 注册资源与系统，保存、恢复并核对事件 |
| 加快没有有效动作的区间 | [精确窗口指南](api/TEMPORAL.md) · [闹钟](exact_windows/main.cpp) | 命令在步 37 前截断。250 步只调 4 次系统，和逐步回调产生同样的 4 条事件 |
| 保留存在依赖的逐步结果 | [单向流](exact_windows/streams.cpp) · [声明](sdk/include/meridian/window_stream.hpp) | 513 步、5 次提交、1,026 条事件，四路保存一路恢复 |
| 驱动变速主循环 | [帧预算与后台交付](exact_windows/host.cpp) | 暂停时保留 40 步积压，第 120 步才应用后台结果，停止时未消费的 1 步仍保留 |
| 修改规则并检查旧档拒绝 | [双岸粮运](Rivergate/README.md) · [规则](Rivergate/rules.hpp) | 运行 `./verify-rule.ps1`，脚本只在副本中把配方由 4 步改成 6 步 |

`verify-rule.ps1` 会在全新目录编译两次双岸示例，分别检查 A 和 B 分支的完工步，再用改过配方的程序尝试读旧档。末行之前应有 `changed=0 old_recipe_rejected=1 restart_equal=1 result=PASS`。输出目录中的 `cmake-source.txt`、`cmake-build.txt` 分别指向临时示例和构建目录。所有验证脚本都可以用 `-OutputDir` 指定包外的新目录。

## 把手册当作一个可运行的项目

[示例程序](manual/client.cpp)把下方的 CMake 接入方式和[时间窗口指南](api/TEMPORAL.md)中的三个代码片段连在一起。它借用闹钟示例的资源注册和存档编码。可以直接复制 `manual` 文件夹，用自己的循环替换 `pump`。[项目文件](manual/CMakeLists.txt)只依赖已安装的 Core。默认验证仍运行上面的三个示例。加上 `-WithManual` 后，还会编译这个项目。

```powershell
./verify-windows.ps1 -WithManual
if (!$? -or $LASTEXITCODE) { throw 'manual sample' }
```

成功时，Release 和 Debug 各有一行 `checkpoint=37 restored_steps=213 events=4 fallback=0.988 commits=9 result=PASS`。暂停时没有消耗逻辑步。第一次推进刚好在 37 保存，改期命令仍在存档中。读回后再用 213 步推进到 250，四个事件依次来自步 37、50、140、230。启用窗口时一共提交 9 次，撤销声明后有 247 次因为缺少声明逐步回退。修改输入后需要同步更新 `main` 中的预期值。

## 从 0.4.0 升级时验证存档

如果保留了可信的 0.4.0 SDK 解压目录，可以用它和本包执行以下额外测试。两个目录都要有各自的 `sdk` 与 `Rivergate`。脚本会编译两边的示例，请只使用可信的本地开发包。

```powershell
./verify-upgrade.ps1 -PreviousKit ../kit-040
if (!$? -or $LASTEXITCODE) { throw 'archive interchange' }
```

脚本另复制一份 0.4.0 双岸示例，只把它的 CMake 版本约束改到 0.5.0。旧 C++ 文件原样重编，四份规范档和两条轨迹要与原版逐字节相同。两份原生示例保持相同业务规则，A、B 两条完整轨迹只允许版本字段不同。在 11 个边界从两个方向分别读档、原步重存，再换路数续跑到 60，核对余下事件与完整存档字节。末行有 `restarts=22 sdk_changed=0 result=PASS`。本例只验证双岸原配方。自己的应用需要保留原始输入和版本判定，不能把规则变化当作同一份存档继续使用。

## 链接 Core

在自己的 CMake 项目中，用应用目标名替换 `my_city`。将 `MeridianEngine_DIR` 指向本包的 `sdk/lib/cmake/MeridianEngine`，也可将 `sdk` 加入 `CMAKE_PREFIX_PATH`。

```cmake
find_package(MeridianEngine 0.5.0 EXACT CONFIG REQUIRED COMPONENTS Core)
get_target_property(runtime_api Meridian::Core MERIDIAN_RUNTIME_API)
if(NOT runtime_api OR runtime_api LESS 2)
    message(FATAL_ERROR "Exact windows require Core Runtime API 2")
endif()
target_compile_features(my_city PRIVATE cxx_std_20)
target_link_libraries(my_city PRIVATE Meridian::Core)
```

`MERIDIAN_RUNTIME_API` 是 CMake 导入目标的属性。[运行时头文件](sdk/include/meridian/runtime.hpp) 对应 API 2。客户端应使用相同架构和动态 CRT，Release 用 `/MD`，Debug 用 `/MDd`。升级自 0.4 时请重编客户端，保留旧系统的逐步回调作为对照。启用窗口前先核对每个命令边界、输出事件和存档。只有当系统可以证明整个区间的任意前缀都安全时，才声明提前执行或休眠。

本包不包含实验程序、引擎实现和性能数据。完整的实验记录和图形交互程序见同版本 Review 包。

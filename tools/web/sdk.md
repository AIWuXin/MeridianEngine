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

`verify-rule.ps1` 会在全新目录编译两次双岸示例，分别检查 A 和 B 分支的完工步，再用改过配方的程序尝试读旧档。末行之前应有 `changed=0 old_recipe_rejected=1 restart_equal=1 result=PASS`。输出目录中的 `cmake-source.txt`、`cmake-build.txt` 分别指向临时示例和构建目录。两条验证脚本都可以用 `-OutputDir` 指定包外的新目录。

## 链接 Core

在自己的 CMake 项目中，用应用目标名替换 `my_city`。将 `MeridianEngine_DIR` 指向本包的 `sdk/lib/cmake/MeridianEngine`，也可将 `sdk` 加入 `CMAKE_PREFIX_PATH`。

```cmake
find_package(MeridianEngine 0.5.0 EXACT CONFIG REQUIRED COMPONENTS Core)
target_compile_features(my_city PRIVATE cxx_std_20)
target_link_libraries(my_city PRIVATE Meridian::Core)
```

[运行时头文件](sdk/include/meridian/runtime.hpp) 对应 Runtime API 2。客户端应使用相同架构和动态 CRT，Release 用 `/MD`，Debug 用 `/MDd`。升级自 0.4 时请重编客户端，保留旧系统的逐步回调作为对照。启用窗口前先核对每个命令边界、输出事件和存档。只有当系统可以证明整个区间的任意前缀都安全时，才声明提前执行或休眠。

本包不包含实验程序、引擎实现和性能数据。完整的实验记录和图形交互程序见同版本 Review 包。

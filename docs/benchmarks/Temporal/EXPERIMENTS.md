# 从剖析到候选配置

[初始剖析](PROFILE.md) · [复现命令与位表](README.md) · [正式验收](../../TEMPORAL-REPORT.md)

这些结果用于选实现。正式档位只读取[清单](manifest.json)中的无画面 Year。
一次运行同时覆盖多个方法时，每轮结束都会逆转方法顺序。本文用各方法的中位数。墙钟成本越低越好，吞吐越高越好。微测没有运行所有系统，不能据此折算整体帧率。

## 先拆主链

* `raw/ablation-work.sslog`，8/6、宽度 1、五轮单日。关闭、只做名册连续页、只做周期交付、两项同时开启分别为 3,344、3,628、3,412、3,696 步/秒。名册仍逐人更新随机值、信号和账户。每页先取得写权限，同一家庭的账只写一次。
* `raw/ablation-route.sslog`，三轮单日。独立启用枢纽索引或额外街道准备没有改善整日中位数。带上连续页和周期交付后结果随并行布局变化。主组 8/6、宽度 128 下的组合 103 与 111 是 6,234 与 5,832 步/秒。14/10 下为 7,508 与 7,102。未把街道准备加入正式组合。见 `parallel-primary-8` 和 `parallel-primary-14`。
* `raw/ablation-transfers.sslog`，五轮单日。只复用成员缓冲从 3,714 变成 3,677 步/秒。改为用原归属分组的暂存索引后，区域七日单路微测从 895 毫秒降到 742 毫秒。仅用缓冲为 886 毫秒。见 `micro-region-batches`。新增成员和超预算分组仍走排序事务。
* `raw/overlap.sslog`，先用实验宿主测试无写冲突的区域和工坊。关闭并行时 3,109 步/秒，开启时 3,607。公开运行时随后加入隔离系统并行与按步只读的单向流。流中只包含该步新到岗者。到岗与完工同刻时仍先结算原区间。
* `raw/micro-roster-series.sslog`，三轮五日，含初次页分离。直接抽样 1,107 毫秒，预计算固定前缀 972 毫秒。无前缀时交错两户、四户分别为 1,184 和 1,247 毫秒。三千万份前缀共占 240,000,000 字节。在 `screen-roster-keys` 三轮 12 日对照中，名册本身约从 37 降到 25 μs/步，整体从 14,190 变为 14,032 步/秒。保留通用 `DrawSeries`，不用全员前缀表。

## 路网与乡镇

以下为隔离组件的墙钟中位数，单位为毫秒。除另注外，五轮反向交替。方法号是 `temporal_parts` 的局部编号，与主测位表分开。

| 原始文件名，省略 raw/ 与 .sslog | 场景 | 方法与结果 | 选择 |
| --- | --- | --- | --- |
| micro-gates | 乡镇 4 日 | 活动列表 2315，位集 2113 | 64 条边以内用位集 |
| micro-arrivals | 乡镇 4 日 | 到达排序 2901，分层位集 2808 | 在最多 4096 个本地 ID 时可用 |
| micro-local-buckets | 乡镇 3 日 | 17 为 1198，49 为 1187。另加静态特征后 21 为 1112，53 为 1139 | 无竞争时整体迁移链表，收益不稳定，撤回 |
| micro-local-stage | 乡镇 4 日 | 17 为 1475，49 为 1519 | 预先登记在途再处理竞争，撤回 |
| micro-local-deferred | 乡镇 4 日 | 17 为 1318，49 为 1325，81 为 1323，113 为 1314 | 延后无班次队列整理、短队列插入排序和两者合用都没有稳定收益 |
| micro-capital | 首城 4 日 | 原始 627，相邻同向复用 484 | 保留相邻复用接口，正式配置改用更完整的行程合并 |
| micro-ordered-capital、micro-ordered-grid | 首城 6 日、格网 10 日 | 首城 738 → 748，格网 554 → 516 | 只对格网开启有序前缀 |
| micro-moving-clean、micro-moving-grid | 首城 8 日、格网 5 日 | 首城 1000 → 755，格网 481 → 486 | 仅合并出发时格网无稳定收益，继续测试途中汇入 |
| micro-merge-capital、micro-merge-grid | 两种城市 8 日 | 首城 748 → 633，格网 418 → 312 | 开启途中单人汇入 |
| micro-combine-capital、micro-combine-grid | 两种城市 12 日 | 首城 997 → 950，格网 499 → 433 | 允许小组合并，保留每人自己的跳数、排队和事件 |
| micro-route-final | 首城 10 日 | 48 为 792，112 为 735 | 仅复用当前决策阶段匹配的方向表绑定 |

早期有其他负载时的 `micro-moving-busy`、`micro-moving-overlap` 均原样保留。
`micro-route-hints`、`micro-route-hints2` 和 `micro-route-direct` 测试了不同提示和查表方式，最终只保留有明确失效条件的接口。相同方向不代表相同通行权。容量不足、到期班次、路线编辑、下一跳失效或任务预算不足时，必须重新检查每一位参与者。

## 不能只看平均的三个例子

| 归档 | 路数 | 掩码 | 360 日平均步/秒 | 最慢 30 日步/秒 | 持续 10,000 |
| --- | --- | ---: | ---: | ---: | --- |
| screen-360 | 17/12 | 4071 | 10624.43 | 9274.88 | 未通过 |
| screen-lending-360 | 18/12 | 57063 | 11272.14 | 9836.02 | 未通过 |
| screen-index-360 | 18/12 | 253671 | 11965.30 | 9429.45 | 未通过 |

三个筛选版本都跑完了 360 日，均出现至少一个低于一万步/秒的窗口。
在混合核机器上，以 `tune-placement` 的 18/12、12 日交替数据为例，未限制调度的中位数为 13,369，主组限制在六个高性能核各自的首个逻辑处理器并让乡镇使用其余处理器时为 14,103。
该试验没有同步存档。加入存档后的两次 120 日筛选 `screen-primary-18` 和 `screen-primary-20`，分别为 13,885.51 和 14,141.80，最慢窗 13,380.35 和 13,415.68。这只用于选择正式布局。

## 正式布局的慢窗与独立复测

在同一个干净版本 `274cafa` 上，`raw/candidate-fixed.sslog` 的 8/6 布局全年 9,131.08 步/秒，最低 8,520.76。
`raw/candidate-years.sslog` 的 20/14 布局两轮分别为 12,507.85 和 13,756.07 步/秒。第一轮最后两窗为 9,891.19 和 9,389.18 步/秒。第二轮最低 13,299.37。两轮合起来仅持续通过 5,000 档，平均通过 10,000 档。

| 20/14，第几轮 | 推进墙钟 s | 进程推进 CPU s | 主组跨度 s | 乡镇组跨度 s | 主组结束后等待 s |
| --- | ---: | ---: | ---: | ---: | ---: |
| 1 | 172.691 | 1954.16 | 133.504 | 144.521 | 38.896 |
| 2 | 157.022 | 1963.45 | 137.594 | 126.496 | 19.126 |

第一轮在第 331–360 日用去 163.78 CPU 秒，墙钟 19.17 秒。第 1–30 日用去 159.91 CPU 秒，墙钟 12.65 秒。两窗提交次数均为 990。CPU 工作量没有同幅增加。仅凭这些汇总量不能区分操作系统调度、内存等待和工作分配不均。

为验证额外的调度余量能否减少长尾，单列一次 **18/12** 配置试验。保留六路主组、同样的处理器掩码和窗口 256，乡镇从 14 路降到 12 路。乡镇组仍可在其余 14 个逻辑处理器间调度，没有为系统独占保留任何核。先固定这组参数，再独立运行两年，各自记录连续 12 个窗口。它与 20/14 的两轮分别判定，全部原始记录保留。

```powershell
./tools/temporal.ps1 -Suite Year @params -Label Reserve -Lanes 18 -TownLanes 12 -PhysicalPrimary -YearRuns 2
```

原始数据在 `raw/candidate-reserve.sslog`。第一轮平均 11,401.77 步/秒，结束于第 240、330 日的两窗为 9,900.79 和 9,970.57。第二轮平均 11,865.62，第 331–360 日为 9,230.53 步/秒。共 21/24 窗过万，持续只通过 5,000 档。两轮主组结束后等待分别为 53.24、47.21 秒，均高于 20/14。仅减少线程并未改善持续下限。

## 乡镇组后半程的耗时

[测量补丁](experiments/tail.patch)应用在 `274cafa` 的独立 Windows 树上，只涉及 combined 和 settlements。每个块记录领取和完成的时间、开始和结束时的逻辑处理器、该线程的周期计数差。按原来的块号写入互不重叠的记录，原调度顺序、逐人规则和工作量保留。对照与固定线程各运行一次 360 日，都在 9,361 个多步窗口内处理了 3,700,758 个乡镇任务块，运行 [node tools/temporal-tail.cjs](../../../tools/temporal-tail.cjs) 可从[两个原始进程](experiments/tail.txt)重建这张表。

| 测量阶段，秒 | 组内调度 1–180 日 | 组内调度 181–360 日 | 逐路绑定 1–180 日 | 逐路绑定 181–360 日 |
| --- | --- | --- | --- | --- |
| 推进墙钟 | 84.507 | 110.579 | 84.185 | 88.986 |
| 进程 CPU | 992.188 | 969.750 | 970.063 | 994.500 |
| 主组跨度 | 68.906 | 66.176 | 65.657 | 67.974 |
| 乡镇跨度 | 69.373 | 97.795 | 69.553 | 74.940 |
| 主组结束至乡镇交付 | 15.453 | 44.264 | 18.324 | 20.814 |
| 首块开始至末块开始 | 65.279 | 93.141 | 56.853 | 62.503 |
| 末块开始至全部结束 | 1.432 | 2.097 | 9.211 | 9.031 |
| 全部结束至执行器返回 | 0.048 | 0.041 | 0.375 | 0.377 |
| 首尾处理器不同的块数 | 643,903 | 1,302,480 | 0 | 0 |

后半程各有 1,853,150 块。原掩码下，首尾处理器不同的比例从 34.85% 升到 70.28%。进程 CPU 下降，主组跨度也下降。增加的时间集中在多线程仍在处理和领取任务时。乡镇最后一块结束后到执行器返回的时间不到 0.05 秒。只削减这个屏障，无法解释或消除额外的 26 秒。

逐路绑定使整个进程推进 CPU 总量从 1,961.94 变成 1,964.56 秒，墙钟从 195.09 降到 173.17 秒。最慢窗从 9,160.62 提升到 11,145.88 步/秒，同时末块开始后的收尾变慢。绑定会减少操作系统移动线程的机会，也限制了操作系统绕开繁忙处理器的能力。起止处理器相同不能证明期间没有迁移，周期数也不能直接换算为 CPU 秒。两次运行的外部负载不完全相同，不能把全部收益归因于某个操作系统机制。

这些诊断运行都带有额外的时钟和处理器查询，原始信息中有 `dirty=true`，不用于判档。复现时按下方补丁方法构建 `meridian_combined`，使用日志中的参数，分别在两个空目录运行。正式的 `-PinLanes` 使用既有的 `Runtime::start(setup)`，只保留处理器映射，不采集逐块时钟。默认仍由系统调度。

## 逐路绑定的正式结果

[两个未插桩的全年](raw/candidate-pinned.sslog)在 `696ff5f` 独立工作树上运行。主组、乡镇组的可用逻辑处理器集合与原 20/14 布局相同。这次每条执行线程只能用其中一个逻辑处理器。没有更改系统电源方案或提高线程优先级。

| 布局与轮次 | 平均步/秒 | 最慢 30 日 | 推进 CPU 秒 / 墙钟秒 | 主组后等待，秒 | 其他负载占整机时间 |
| --- | ---: | ---: | ---: | ---: | ---: |
| 分组 1 | 12,507.85 | 9,389.18 | 11.32 | 38.90 | 6.35% |
| 分组 2 | 13,756.07 | 13,299.37 | 12.50 | 19.13 | 8.63% |
| 逐路 1 | 9,508.42 | 8,690.07 | 8.83 | 79.34 | 12.20% |
| 逐路 2 | 10,268.31 | 9,769.72 | 9.24 | 70.90 | 9.61% |

表中其他负载按各窗总忙时扣除进程 CPU 后除以总容量，包含同步检查点。推进 CPU 秒除以墙钟秒可估计平均并发占用。首轮还在外部读取了一次[三秒线程 CPU 差值](experiments/thread-sample.txt)，没有插入每块查询或修改进程。线程列表由操作系统返回，不按业务路号排序。两轮都完整提交了 2,160,000 步，同一摘要，同样的 11,880 次汇合和 3,700,758 个多步乡镇块。

逐路绑定仅 11/24 窗过万，分组为 22/24。相比诊断试验，固定单个逻辑处理器没能稳定复现收益。两轮实测的可并发占用更低，后台负载也更高。不能从这几次测量拆出两者的独立影响。保留这个选项用于对照，不把逐路固定作为 SDK 默认调度。

## 把乡镇线程按处理器类型分开

逐路绑定限制了操作系统调整工作者位置的能力。下一步保留组内调度，只把执行乡镇任务的能效核和高性能核的其他硬件线程分开。另以指定首选逻辑处理器、调整路数、任务块长和提交上限作对照。[实验补丁](experiments/cluster.patch)只修改 Windows 宿主。下表是[全部 28 次运行](experiments/cluster.txt)的推进吞吐，单位步/秒。正序与倒序各一次，每次 15 日，不做存读，不参与正式判档。每次的工作量、区域、工坊、人流与终审摘要 `1304248021749003464` 一致。

| 短测，默认 20/14、块长 8、上限 256 | 正序 | 倒序 | 两次较低值 |
| --- | ---: | ---: | ---: |
| 原分组 | 13,848 | 14,738 | 13,848 |
| 逐路固定 | 13,196 | 13,836 | 13,196 |
| 乡镇按核类型分组 | 14,644 | 14,556 | **14,556** |
| 按核类型分组并指定首选处理器 | 14,222 | 13,716 | 13,716 |
| 原分组并指定首选处理器 | 14,686 | 14,490 | 14,490 |
| 仅指定首选处理器 | 13,815 | 13,915 | 13,815 |
| 预留一个完整高性能核，18/13 | 14,022 | 13,959 | 13,959 |
| 主组逐路固定，乡镇按核类型分组 | 13,517 | 14,573 | 13,517 |
| 主组按原分组，乡镇逐路固定 | 13,853 | 13,678 | 13,678 |
| 仅物理核，14/8 | 13,000 | 13,324 | 13,000 |
| 按核类型分组，18/12 | 13,540 | 14,042 | 13,540 |
| 原分组，块长 4 | 14,586 | 13,766 | 13,766 |
| 原分组，块长 16 | 14,151 | 14,748 | 14,151 |
| 原分组，上限 192 | 13,717 | 13,923 | 13,717 |

按核类型分组的两次下限最高，推进 CPU 用时平均 80.43 秒。原分组加上首选处理器，两次下限只低 0.46%，平均 81.57 CPU 秒。样本太少，不能断言两者有稳定差距。选择前者做独立的完整复测。仅用物理核虽然慢一些，平均仅使用 70.92 CPU 秒。上述 18/13 试验最初误给主组 6 路，在初始化前[被拒绝](experiments/cluster-reject.txt)，改成 5 路后才开始计时。首选处理器只向系统提供提示。

## 每日名额竞争

各版本的编号是局部实验参数，不能跨补丁比较同一个整数。在原固定输入下，以下单项均用四路构造、一条串行申请序列和每包 131,072 次申请。表内仅含五次求解墙钟的中位数，单位为毫秒。完整交付和终审仍在 Owners 中测量。

| 记录 | 同组比较 | 结论 |
| --- | --- | --- |
| seats-pipeline | 5 为 1600，6 为 1655，7 为 1675 | 延后刷新资源阈值没有收益 |
| seats-bands-clean | 5 为 1596，7 为 1595，8 为 1832 | 按优先级分带更慢。另保留机器繁忙时的 seats-bands |
| seats-independent | 5 为 1595，7 为 1688 | 独立处理候选的维护成本偏高 |
| seats-hints | 5 为 1600，7 为 1622，8 为 1545，9 为 1590 | 只保留热数据预取，清理后编号 7 |
| seats-fill | 7 为 1638，8 为 1542，9 为 1641 | 8 在局部组填满时才写最大值 |
| seats-leaders | 7 为 1560，8 为 1518，9 为 1537，10 为 1560 | 继续使用 8，删除其他变体 |

使用决策日志与独立的 `Matching` 按申请检查。所有申请、挤出、未获分配者及最终分配都要核对。中间日可以并行核账，最后一天还要做完整终审。两种核账的配对数据见 `decisions-leaders` 和正式决策组。不同工作线程建立、选择回显、日界等待和分核的短测在 `screen-owners-*`、`screen-audit-*`、`screen-pin-*`、`screen-serve`、`screen-leader*`。这些日志中有不同日数与限速值，不能补进正式 30 日曲线。

## 复原已经移除的实现

下表所列基底的待替换源码与补丁逐段核对过。每份补丁单独使用。少数早期试验在第一次提交实现之前运行，原始日志中的 `revision` 是当时的 HEAD，且标记为 `dirty`。这里给出可以应用补丁的归档版本，并不声称重建了当时未提交的全部工作树字节。

| 补丁 | 基底 | 可执行程序后缀 | 原始文件前缀 |
| --- | --- | --- | --- |
| [cluster](experiments/cluster.patch) | 696ff5f | combined | experiments/cluster.txt |
| [tail](experiments/tail.patch) | 274cafa | combined | experiments/tail.txt |
| [pipeline](experiments/pipeline.patch) | 1e535d5 | competition | seats-pipeline |
| [bands](experiments/bands.patch) | 6b20e9f | competition | seats-bands |
| [independent](experiments/independent.patch) | 6b20e9f | competition | seats-independent |
| [hints](experiments/hints.patch) | b58fa1e | competition | seats-hints |
| [seat-leaves](experiments/seat-leaves.patch) | 01fdf44 | competition | seats-fill |
| [seat-leaders](experiments/seat-leaders.patch) | 01fdf44 | competition | seats-leaders |
| [route-hints](experiments/route-hints.patch) | 01fdf44 | temporal_parts | micro-route-hints、micro-route-hints2 |
| [route-direct](experiments/route-direct.patch) | 01fdf44 | temporal_parts | micro-route-direct |
| [local-buckets](experiments/local-buckets.patch) | 01fdf44 | temporal_parts | micro-local-buckets |
| [local-stage](experiments/local-stage.patch) | d5c8747 | temporal_parts | micro-local-stage |
| [local-deferred](experiments/local-deferred.patch) | 274cafa | temporal_parts | micro-local-deferred |
| [headless-placements](experiments/headless-placements.patch) | d5c8747 | combined | tune-placement |
| [roster-series](experiments/roster-series.patch) | 6b1b876 | temporal_parts | micro-roster-series |
| [roster-keys](experiments/roster-keys.patch) | 6b1b876 | combined | screen-roster-keys |

例如，恢复已撤回的乡镇队列改法。使用新的独立工作树，只有在基底完全相符、补丁检查通过后才应用。以下只在新目录生成代码和构建文件。

```powershell
$patch = (Resolve-Path docs/benchmarks/Temporal/experiments/local-deferred.patch).Path
$src = Join-Path $env:TEMP ("meridian-trial-" + [guid]::NewGuid())
git worktree add --detach $src 274cafa
if ($LASTEXITCODE) { throw "worktree" }
git -C $src apply --check --unidiff-zero $patch
if ($LASTEXITCODE) { throw "patch base" }
git -C $src apply --unidiff-zero $patch
if ($LASTEXITCODE) { throw "patch" }
cmake -S $src -B "$src/out/repro" -G "Visual Studio 17 2022" -A x64 -DMERIDIAN_STRICT=ON -DMERIDIAN_BUILD_LABS=ON
if ($LASTEXITCODE) { throw "configure" }
cmake --build "$src/out/repro" --config Release --parallel 8 --target meridian_temporal_parts
if ($LASTEXITCODE) { throw "build" }
& "$src/out/repro/Release/meridian_temporal_parts.exe" 0 12 4 256 5 17 49 81 113
if ($LASTEXITCODE) { throw "trial" }
```

其他补丁使用对应的基底和程序。参数由原始文件每个 `@@run` 的 `program` 和 `args` 给出。
`meridian_temporal_parts` 的前五个参数依次为组件、路数、天数、宽度和重复次数，此后是待比较方法。分组名称或旧版方法号不代表当前公开 SDK 提供同名接口。

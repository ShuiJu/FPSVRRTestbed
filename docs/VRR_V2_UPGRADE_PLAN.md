# VRR v2 升级蓝图：把每个鼠标包、每次呈现和每次判断放回同一条时间轴

**评审基线**：`G:\VSC\VRR`，`HEAD=d7a2e88`（M5.7）。下文行号均指此版本，路径相对仓库根。**实测**指已有文件，**推算**指在明确假设下的计算，**方案/门槛**均为待实现、待验证，不是已达标。本次只读核查，未构建、运行应用、采集新硬件数据或招募受试者。

**决策**：最先交付同一绝对时间可查询的「靶、镜头、误差」和可重演的逐包乐谱；然后分离队列、同步与显示证据；最后用不可预测任务测人。不要先做新皮肤或用更高 Present 数字证明显示器更快。

## 第 1 章　第一性原理：究竟在测什么

### 1.1 这个项目到底是什么？

它是一个**可编程视觉刺激源 + 输入到光子的测量夹具 + 人体感知运动实验台**。靶场提供可量化的视角、遮挡和行动目标，波形提供受控扰动。核心对象是一次有证据的对照试次，不是一次射击得分。三条链路必须能分开运行：

1. 被动：固定世界轨迹 `X(t)` 和镜头 `C(t)`，只换帧采样/显示策略，问“看得出或更喜欢吗？”；
2. 机器：触发器 → 输入截止 → 模拟 → GPU → Present → 给定扫描行亮度阈值，问“时间花在哪？”；
3. 主动：同分布但不可背板的目标 → 受试者眼手控制 → 逐包误差/命中，问“能否改善表现？” 人手输入在这里是**因变量**，不能要求 A/B 完全相同。

`仿真 Hz ≠ 新内容 FPS ≠ DXGI Present/s ≠ 面板扫描 Hz ≠ 可辨认的独立画面/s`。即使更低光延迟成立，也没有逻辑必然性推出人能辨认，更不能推出胜率。v2 每个结论都标明所属链路。

### 1.2 现在真正做到了什么？

**软件证据**。`CMakeLists.txt:4-11,15-24,58-97,110-172` 是 C++20、FXC/SM5、DX12、ImGui；Windows 且构建应用才有第九套 `motion_experiment`。`wc -l src/*/*.cpp` 为 **10,307**，不是 8,500；`src/ui/DebugConsoleUI.cpp` 在 HEAD 为 **1,535** 行，不是 1,452。`build/Testing/Temporary/LastTest.log` 的 Dec 26 21:13 记录为 9 套共 77 例零失败、零跳过；另有旧 `LastTestsFailed.log` 指向 `blind_controller`，不能代替完整日志。`build/screenshots_m57/` 有 `src/app/main.cpp:474-521` 列出的 16 张图。证据只支持相应测试和离屏输出存在，不证明真实翻转或盲法有效。

**机器证据**。以下记 `D=measurements/osltt_testbed_m56_20261226`。`D/verified-summary.csv:2-20` 的 19 条件各 20 次有效，合计 **380/380**；本次以 Python 逐条读 `D/<condition>/{device-raw.txt,shots.csv,latency.json}`，按 `D/analyze.py:11-45` 在 12,000 点上取前约 550 µs 基线中值，找连续 8 点 ≥基线+128 的起点 `i`，`(hid_us+i·span_us/12000)/1000` 与清单逐发相符（误差 <1e−8 ms），各组中位数复核一致。各组 flash marker 20，配对违规 0，completed=sleep。报告适配器为 RTX 3080、1920×1080、540.0 Hz（`D/diag_latency.json:2-24`）；AL249F 是项目给定型号，不从适配器名称推 EDID。M5.6 归档不是 M5.7 可执行文件的重新认证；未计入 pilot、hook_contaminated 等目录，不能说所有历史运行都无拒绝。

|归档条件，同类合并，数值按格内条件顺序|PM Present/s|光延迟 P50 / P95，ms|可复核的含义|
|---|---:|---:|---|
|timed tearing Off|2083.98|2.87 / 3.76|无限速的新帧路径，不是交互保活|
|timed vsync / fastsync，Off|539.51 / 539.51|5.92 / 6.80；6.13 / 7.26|同为约 540 次提交，无法据此鉴别物理同步|
|timed VRR Off / On / Boost|539.49 / 468.82 / 468.82|5.81 / 7.14；3.55 / 4.50；3.40 / 3.99|同时改变了吞吐和步调|
|gpu3p5 VRR Off / On / Boost|237.11 / 236.38 / 234.49|12.95 / 14.92；11.88 / 14.30；13.26 / 14.86|负载改变了延迟；Boost 不保证更快|
|gpu3p5 tearing Off / On|234.06 / 234.95|12.74 / 14.26；12.10 / 14.31|无交互保活，非物理固定刷新证明|
|lab300 perfect VRR / tearing_spoof|300.00 / 1984.15|3.45 / 6.29；4.09 / 5.25|重复提交不是约 2,000 次新输入|
|lab300 perfect vsync / fastsync|300.00 / 300.00|5.23 / 6.65；4.42 / 5.79|两种提交策略，非两种硬件状态|
|lab300 async / reflex 波形，VRR|300.00 / 300.01|4.45 / 6.18；3.66 / 6.52|两组驱动低延迟均为 Off|
|lab240 perfect VRR / tearing_spoof|240.00 / 1985.49|4.69 / 6.42；3.88 / 6.52|与 300 组的中位数排序相反|

`D/run_sweep.py:78-82` 区分 timed 与 lab。`D/analyze.py:58-77` 在首末触发的 CPU QPC 窗口按主链筛选有效正间隔；19 组主链占比 1，均见 `Hardware Composed: Independent Flip`，不是无条件等同 `Hardware: Independent Flip`。`display_hz_eff=1000/mean(MsBetweenDisplayChange)` 在保活组也达 1984，**物理解释已被屏幕上限直接否证**。部分组有 1 行不完整；归档 `sync_intervals` 甚至全部报 0，与若干源码请求 1 不符。保留矛盾，后续按二进制版本、调用参数和 ETW 逐帧对齐，不猜测驱动改写。

**可成立的能力**：在这台机器上产生不同波形、实负载和呈现节奏，接通 NVAPI 标记与指定位置光斑，取得可回算的输入到亮度阈值分布；生成/导入并按时间回放输入、固定相位锁靶、一次定位、盲测流程和追头统计有代码、测试及截图层面证据。真人录谱证明帧级记录可用，不证明逐包。尚无本批真人对照结果。

### 1.3 不能做什么，为什么？

- **不能宣称压队列就是 Reflex 差值的原因。** 3.5 ms 组 On−Off P50=−1.071 ms，Boost−Off=+0.311 ms；PCL 均值分别约 7.96、7.94、8.01 ms（On、Off、Boost）。Python `default_rng(42)` 按 On−Off、Boost−Off 依次对各自两组独立有放回抽 `(20000,20)`，中位数差百分位 95% 区间分别约 `[−1.860,+0.764]`、`[−1.365,+1.384] ms`。即使假设发次独立，两个粗区间也都跨零；单次连续跑组还有温度/顺序聚类，不能证明有效或等效。每组 20 发的 P95 几乎由顶端两发决定。
- **不能只靠 DXGI 模式名、截图或单点 OSLTT 判定 VRR 开关、LFC、整屏扫描或是否撕裂。** `src/core/TelemetryAnalyzer.cpp:20-41,81-94` 按数组下标相减、取较短长度并把光均值减 PC 均值；有缓存、丢帧、窗口不匹配时两者都可能失去物理含义。NVAPI 的 simulation start→GPU render end 不覆盖整个输入链，残差不是面板响应时间。
- **不能从旧谱反求 HID 时刻、靶相位或神经反应。** 帧内反向脉冲求和可为零；任意多种历史得到同一记录。周期靶可被预测，真实反应与起始相位不可辨识。锁定相机也不是被试跟枪。
- **不能把流程隐藏称为已验证双盲。** 操作者可见预设、OSD、风扇和跳变，实时成绩能影响投票；`src/core/BlindTestController.cpp:390-409,439-489` 把选测试条件和 ABX 答对复用为 successes 并统一算 2AFC d′。偏好没有正确答案，ABX 的决策模型也不同。

### 1.4 现设计的合理性审计

评级是对**用途匹配**的判断（A 保留，B 有条件，C 必修，D 禁止该解释），不是性能跑分。

|模块|评级与证据|取舍|
|---|---|---|
|波形与扰动|A/B：`include/vrr/core/QuantileWarper.hpp:11-49` 保序分位映射，`include/vrr/core/LoadModulator.hpp:25-66` 与 `src/core/LoadModulator.cpp:79-123` 有时间/方位卡顿及 burst，`include/vrr/core/Types.hpp:61-126` 有上限估计|保留源序列与实际交付两份；`include/vrr/core/FluctuationModel.hpp:22-64` 的 Reflex 是采样模板名，低帧段还用 NV 240 源，不是驱动状态。UI 分栏标注源、映射和实际 SDK 档|
|步调、负载、光斑|A/B：可复用 QPC 步调、GPU 时间戳、光学证据；`include/vrr/render/OslttFlashOverlay.hpp:11-18`、`src/render/OslttFlashOverlay.cpp:91-114,154-163` 左缘居中 160²，默认冷却 200 ms、至少两帧并保持约 30 ms|测边沿而非白块宽度；负载校准只量 dispatch，不能替代整帧。低延迟默认值合理，用它代表自然排队基线则 C|
|同步名称|B/D：`README.md:83,143` 已承认需外证；同屏同请求不能叫真固定刷新|保留模拟作可控教学，禁当物理对照|
|GPU 场景|B：统一投影、静态资源和小规模绘制合理；C：CPU/VS 重复算运动、隐藏靶和空资源|先消灭真值分叉，再测性能|
|录谱与盲测|C：时间索引与样条有价值，但包时序、初始相机、靶时间缺失。`src/app/MotionExperiment.cpp:682-727` 已按 dt 加权，`src/app/InteractiveLab.cpp:509-513,537-540` 却先 Advance 再 ReadBlindInput|上一镜头与区间末靶混配，卡顿尤其偏；从事件重算。`include/vrr/core/BlindTestController.hpp:11-46,142-144` 的遮罩/倒计时/约 20% 相同对照保留|
|交互|B/C：`src/ui/DebugConsoleUI.cpp:59-65,868-914,1175-1220` 五页、盲测 HUD 已存在；`README.md:63-79,128-143` 有按键和五预设|缺独立 RT/急停任务、误差复盘和安全取消，不是完全没有 HUD|

对照 `FPS VRR演示系统技术研究文档/FPSVRR.html`（单行，按“模块四”“低延迟管线集成”“双盲 2AFC”检索）：文档同时推荐缓冲排空、反对逐消息阻塞窗口，又要求每条增量带微秒 QPC。**批读时遍历打点也不能复原到达时刻**。文档的 360 Hz 固定栅格和 Mailbox 是模型，不能迁作 AL249F 的实证；其 60 秒翻转审查也不能由上述首末触发窗口替代。4× MSAA、无时间重建、主动/被动分开仍值得保留。

### 1.5 新改动的优先级

1. **必做**：绝对时间轨迹/拟人刺激、逐包录制与质量标签、v2 同步/路径、单一命中几何、取消与遮盲、呈现分类与队列观测、清理死资源。它们直接消除误差来源；拟人化用于重复刺激，不代替受试者。
2. **有条件**：深队列×Reflex、定频保活、真实固定刷新对照、随机急停/ADAD、Hitch/拍频/LFC。先校准硬件和任务难度，再做单因素对照；不能确认显示状态时降级为提交策略演示。
3. **砍掉或延期**：以拉大延迟差为验收、把 2,000 Present/s 做 KPI、从单谱训练通用人体模型、复刻整套 CS2、预留 Frame Warp 纹理、无剖析先上异步计算/多队列/全量 ECS、正式试次音效和排行榜。它们增加变量多于解释力。

## 第 2 章　支柱一：性能、管线与物理真实性

### 2.1 先给每一种时间一个名字

用 `int64_t` QPC tick + `uint64_t freq` 做主时钟；相对实验原点先做差、再以商余法转 ns，禁止用绝对秒的 float 相减。每个条件保存版本/二进制标识、屏幕链路/分辨率/刷新率分数、VRR/驱动设置的**请求、观测、证据来源**、OS/SDK、时钟/功耗状态、设备及内容配置。模拟采样点取 late latch 截止 `t_cut`；被动刺激时间为 `t_cut−epoch`，不是 `frameNo/FPS`。离屏预览显式注入 `t`，不掺实际 Sleep 耗时（现 `src/app/main.cpp:251-266,508-520` 会相加）。

```cpp
using TimeNs = int64_t;
enum class FrameKind : uint8_t { Content, Repeat, Mask, Calibration, Readback };
struct FrameTrace { uint64_t epoch, contentId, presentId, markerId, fence;
    FrameKind kind; int64_t wake, slotReady, sleepEnd, cut, submit, presentIn, presentOut;
    uint64_t lastInputSeq, chainEpoch; int64_t gpuBegin, gpuEnd; uint32_t backbufferIndex, loadRingSlot, interval, flags; int32_t hr; };
```

真实帧一组 marker，重复呈现只增 `presentId` 并指向相同 `contentId`；校准/遮罩明确分组。GPU tick 用队列频率和 `GetClockCalibration` 前后配准，报告误差；禁止直接减 CPU tick。ETW 按 PID、swapchain、QPC、顺序及允许误差关联，记录 missing、dropped、ambiguous；不按行号硬拼。真正可对齐的相邻独立内容才算 `E_i=(D_i−D_prev)−(S_i−S_prev)`，D 为同一扫描行的显示时刻或注明 PM 代理，S 为内容采样时刻；重复列持留时间，撕裂按行分开。报 `MAE、RMS、P95、sum|E|/秒` 和覆盖率，关联不足 99% 的比较不出精确动画误差。无观测填 null。

### 2.2 DX12 准入与 Reflex：拆开三个闸门

**现状**：`include/vrr/render/Dx12Context.hpp:38-39` 默认 3 缓冲、latency 1，`src/app/main.cpp:671-673` 聚合初始化未覆盖，**不是 API 写死 1**。`src/render/Dx12Context.cpp:151-164,181-182,217-223` 是 flip-discard + WAITABLE，允许 2/3 缓冲，传 options 但未核对设置返回值。`:445-451,463-479,564-568` 正常帧/缓存帧传 true，compute 传 false；等待有条件，且发生在 slot fence 之后，未处理超时/APC。`:593-598` Present 之后 signal。因此既不是每次都等，也不能从 1 推导 GPU 队列严格只有一帧。

还要防止把不同启动路径混为一组：`src/app/main.cpp:565-569,586-596` 的 timed 无负载仅 Off 且 VRR/固定同步请求时显式按 H 限节拍；On/Boost 不走这个 CPU 限制。540 Hz 代入 `include/vrr/latency/ILowLatencyBackend.hpp:61-78` 的 `H−H²/4096` 得 468.81 FPS，接近归档 468.82，只是相容性线索，不证明驱动采用该公式。

`src/app/main.cpp:251-294,312-330,610-617` 当前交互顺序是 `Pace → BeginFrameSleep → Drain → Input marker → PrepareFrame → Simulation markers → RenderSubmitStart → BeginFrame(此时才等) → scene/load/overlay/UI → Submit → Present`。这会让已采输入变旧，还把大量模拟工作放在 SimulationStart 之前。`src/latency/NvidiaReflexBackend.cpp:30-37,114-145` Off 也调 Sleep，不能用次数证明已开启。`include/vrr/latency/ILowLatencyBackend.hpp:54-59` 只因实际 GPU 负载 >0 绕过外部步调，并非所有 On 都绕过。

**正式约束：启动即固定队列策略，一条链只用一种 `Gate` 与 `maxFrameLatency`**。`QueuePolicy{uint32_t maxLatency; Gate gate; PacerOwner owner; bool repeats;}`，`Gate={EarlyWait,NoExplicitWait,LegacyLate}`。全组同为三缓冲且保留 waitable 创建标志，建链时 `SetMaximumFrameLatency(n)` 一次，核对 HRESULT、`GetMaximumFrameLatency` 回读和 `GetFrameLatencyWaitableObject()` 非空；任一失败停止。对照按独立进程随机排序，面板只显示当前策略和下次启动参数，禁止热切 `EarlyWait ↔ NoExplicitWait`，也禁止同 Gate 改 n。无 waitable 标志属另一建链实验，不调用该 Set。

把 waitable 按具有初始准入计数的信号量模型保守处理：NoExplicitWait 期间完成翻转可能留下未消费信号；内部计数不是公开可读契约。`WaitForGpuIdle()` 只保证 GPU 工作完成，`SetMaximumFrameLatency(1)` 及其回读都不能证明已重置信号状态，不能用反复零超时 wait 猜测“排空”。**若未来确需运行时切档，唯一允许的是遮罩下 Recreate SwapChain**：结束试次并屏蔽输入、停保活/新提交，完成所有事务和 GPU fence，释放旧后缓冲引用、RTV 关联和缓存，关闭旧句柄一次（参见 `src/render/Dx12Context.cpp:381-383`），释放旧链；以同 HWND/LUID 重建链及资源、设置和读回 n、重取 waitable，递增 chainEpoch、重置索引和缓存有效位、按新策略预热并验证首帧。任一步失败留遮罩并报错，不能继续用旧句柄；区间不混入任何试次。M6.4 首版只做重启，不提供热切按钮。

|档位|n / 显式 waitable|步调、后端和用途|
|---|---|---|
|旧版复跑|1 / LegacyLate|保留旧顺序仅诊断，不与新 marker 定义混报|
|交互低延迟、波形|1 / EarlyWait，每真实帧含首帧|有目标波形由 CPU 独占间隔，SDK limiter=0；无限速则无 CPU cap。若驱动自动限帧干扰波形，标记偏离并单测，别双重补偿|
|GPU 受限浅队列对照|1 / EarlyWait|定 iterations，关闭 CPU pacer 和保活，Off/On/Boost 同构，SDK limiter=0|
|GPU 受限深队列|独立启动 2 或 3 / NoExplicitWait|只受 allocator fence、DXGI 自身背压及驱动调度约束；同一深度三档只改 SDK 模式，不给 Off 加 sleep。另做 2 / EarlyWait 隔离主动等待效应|
|纯 tearing 保活演示|1 / 真实帧 EarlyWait；重复帧仅非阻塞准入|只用于 CPU paced；不与深队列/Reflex 收益实验合并|

**早等待新顺序**：`RunInteractive`/`RunTimed` 在 CPU 步调等待中可执行独立重复事务。决定要呈现真实帧之后，单线程进入 `ExecutePresentTransaction`：查当前 index、等对应 fence、按固定 Gate 等 waitable → 后端 `BeginFrameSleep(id)` → 截取输入/`MarkInputSample` → `MarkSimulationStart` 后更新实验/相机 → SimulationEnd → RenderSubmitStart → 只 reset/录制（旧 `BeginFrameCommands` 不再二次等）→ Submit/End/EndOfFrameRendering → PresentStart/End → fence。LegacyLate 只将准入等待放回旧位置，NoExplicitWait 不碰 waitable。准入后事务不可让出或插保活，不跨调用返回“已等”状态；若收到取消走安全黑帧完成该次 Present，再处理退出；不可恢复错误停测、废弃链。光斑按后端契约留在触发帧，`tests/test_low_latency.cpp` 校验不增伪 marker。只允许非队列的兼容条件在遮罩下预热，未就绪不进 Play。PCL 定义随版本导出，另量 cut→submit。

- `WaitForSingleObjectEx` 对 `WAIT_IO_COMPLETION` 在原超时预算内重试，`WAIT_FAILED/TIMEOUT` 记录并安全中断；检查 fence event、Reset、Close、Signal、Present、device removed、遮挡。**无等待策略不等于复用未完成 allocator**。`WaitForGpuIdle` 仅初始化/校准/回读/重建/退出。纯计算校准无 Present，不取准入；会 Present 的测量和 readback 仍各取一次，不在回读导出后再等。
- 记录 waitable、slot fence、Sleep、Present 阻塞各自分位，`inflight=已提交但 fence 未完成的内容数` 仅是代理；再看 `GPU_start−CPU_submit`、GPU busy 和 PM 交付，不把 fence 差叫扫描队列。`src/render/SyntheticGpuLoad.cpp:100-123,218-254,414-445` 三槽时间戳仅包 dispatch，正式测量按完成 fence 异步回收，分段量 scene/resolve/load/cache/UI，绝不逐帧 Map 等待。`src/app/main.cpp:230-236,384-431` 的同步校准不搬进热路径。
- **两个独立索引**：`src/app/main.cpp:295,313` 的 `(frameId−1)%bufferCount` 当前只给负载时间戳使用；保活不做此 dispatch，本身不造成现有环直接碰撞。`backbufferIndex=GetCurrentBackBufferIndex()` 只索引 RTV、allocator 与 swapchain fence。`loadRingSlot=loadSerial%kQuerySlots`（`src/render/SyntheticGpuLoad.cpp:23-24`，当前 3）只在有负载的 dispatch 上推进；各槽带 `{generation,loadSerial,contentId,fence}`。回卷前须确认上次 fence 完成且结果已读走；未完成则仍发相同负载但跳过该次时间戳，记 telemetry 缺失，不覆盖、不阻塞；测量缺口超门槛则加深独立环重跑。校准串行、换 epoch 排空；禁用 backbufferIndex 推断负载槽，也不以经过三次 Present 推断槽安全。
- **固定工作量**：`src/app/main.cpp:374-379,555-569,725` 当前按目标 ms 校准，四次启动不保证 N 相同。M6.4 用 `GetCurrentIterations()` 只取一次校准结果，随报告落盘。`--gpu-iterations N` 在 timed 分支直接启用固定 N，禁止校准、trim、`SetTargetGpuMs` 及隐式 CPU 限速；核对 `src/render/SyntheticGpuLoad.cpp:20-24,202-214,414-430` 的组数、线程数和 shader 版本，分别报告 N 与实测 GPU ms。
- **按卡绑定**：`include/vrr/render/Dx12Context.hpp:21-32` 的 `AdapterInfo` 新增 `LUID adapterLuid`。`src/render/Dx12Context.cpp:56-115` 在选择时保存 `DXGI_ADAPTER_DESC1::AdapterLuid`，建窗探测值传入初始化，与 `:226-255` 重新枚举的 LUID 高/低两部分精确匹配（当前仅比较厂商和设备号的实际位置是 **245 行**）。相同型号非同一卡，匹配失败不降级；建好设备再校验 `GetAdapterLuid()` 和输出名，按运行记录，不把 LUID 当跨重启永久 ID。
- **实机验收设计**：同机同驱动、关闭外部限帧/叠加/传感器 hook，记录功耗与温度、光斑位置、刷新模式和显示器响应档。预热 30 s；浅档先跑零负载负控；3.5、6 ms 各用参考档校准一次，随后各档固定相同的每线程迭代数 N（不是仅固定 Dispatch 组数），报告实际时长（Boost 可能改频率）。每格 ≥3 个随机顺序块×40 个随机间隔 0.6–2 s 有效触发，单独记录失败和拒绝，主比较为同负载同队列 On−Off P50/P95 与分块 CI。跑组同时检查完成标记、输入截点、真实帧 FPS 和忙碌率；若深档 Off GPU busy <95% 或中位在途数未比浅档增 ≥1 且排队时长未增加，判“未建立积压”，不是 Reflex 失败。多一帧约多 4.2 ms 是此吞吐下的条件预测，非通过线；Boost 无改善也照报。吞吐差 >3% 时分开给系统总效应和另跑的等吞吐敏感性分析。

### 2.3 保活：控制最大间隙，而非只压低均值

`src/core/FramePacer.cpp:97-100,185-212` 为 `clamp(1000/H/5,0.20,2)`，540 Hz 下约 0.370 ms，从 callback **结束**再排下次，有 EMA guard、无补发；`src/app/InteractiveLab.cpp:614-627` 只在交互有等待且缓存可用时调用。`src/render/Dx12Context.cpp:322-343,484-505,564-598` 每个 tearing 内容帧先 copy 到缓存，重复再 copy 回当前后缓冲，各一次全帧。清黑使缓存失效（`:453-460`）。

- `B=1920×1080×4=8,294,400 B`。稳态近似 `Ncopy/s=F内容+F重复=F总Present`。300→1984 时约 1684 次重复，含写缓存单向 **16.46 GB/s**，计读+写 **32.91 GB/s**；不是 1984 次重复外加 300。648 总提交理想值约 5.37/10.75 GB/s，省 67%。这是未压缩逻辑流量，不是 PCIe 或测得 DRAM，未含 resolve、资源状态、DWM。每次还有 Wait、allocator reset、barrier、提交、Present、signal 和自旋；CPU 用同内容帧数下线程周期/秒、callback 耗时 P50/P99、等待与 active 分拆，不由 GB/s 猜 CPU 占用。
- **对照策略** `Off / Legacy5x / Budgeted`。`R=H×{1.15,1.20,1.25}`（621/648/675 Hz）只作平均**总**提交量预算与带宽参照。最大间隙目标独立设置 `targetGap=1/H−ε` 秒（ε≥0 为计时抖动裕量且小于 1/H）。在连续两张内容帧的预测提交间隔 Δ 上动态取 `k=max(1,ceil(Δ/targetGap))`，插入 `k−1` 次，绝对候选时刻 `t0+jΔ/k, j=1…k−1`。用 QPC 整数做截止比较、余数均分；内容截止不动，预测改变就对剩余区间重算，错过不突发补发。优先级为真实帧截止 > 可行的间隙约束 > 平均预算；超预算单列，若设硬上限则明确报告 gap 目标失守。
- **540 Hz、ε=0 的反例**：`1/H=1.852 ms`。300 FPS 时 Δ=3.333 ms，分 2 段各 1.667 ms，总 600/s。240 FPS 时 Δ=4.167 ms，分 2 段各 **2.083 ms >1/H**，必须 3 段各 1.389 ms、总 720/s；即使混排达到 648/s，仍有超限段。200 FPS 的 5 ms 间隔需 3 段。固定 `last+1/R` 或只约束平均值都不够。真实卡顿、驱动阻塞、不可预测唤醒仍会破坏实得间隔；**没有证据表明 648 Hz 与约 1,985 Hz 的物理效果等价**。
- **单一准入事务**：同一渲染线程串行处理真实帧和重复帧；先查是否已到候选、距真实输入截止是否超过 guard（回调 P99+0.1 ms，初值 0.3 ms）、支持 tearing、非 mask、缓存代际有效、当前 slot fence 已完成、无长卡顿。任一不满足不碰 waitable。确认执行重复才在同一事务内 `WaitForSingleObjectEx(handle,0,FALSE)`；`WAIT_TIMEOUT` 跳过，`WAIT_FAILED` 停测，成功后立即录制 copy、提交、调用一次 Present 并 signal。**没有获取后再判跳过的分支，禁止跨函数移交已消费的准入或设“下次免等”标志**；异常不能完成则中止该链并按 §2.2 重建，不重试消费。`Wait(0)` 只保证准入非阻塞，Present 仍需测阻塞。已提交命令即使 Present 失败也保护 fence。不要另线程争 Present，不用 flip-discard 未定义旧像素、空列表或小脏矩形伪造全帧。若 copy 确为热点，再独立比较稳定单采样纹理 blit，不保证更省。
- 验收：240/300 各 60 s×3，对比 Legacy 总 copy 字节下降 ≥50%，新内容均值误差 ≤1%，P99 截止迟到增量 ≤0.10 ms，对同一链连续成功呈现的入口 QPC 差 `gap`（含内容与重复）同时报告 **`gap > 1/H` 占比、P99 gap、max gap**、样本数、跳过原因、点击 P95 与 CPU 变化。按原始精度比较，不将间隙四舍五入后判定；有 ETW 另列 PM 分布，不代替扫描核验。若小预算不能保持物理状态，回退 Legacy 或关保活并改名；不得为通过而掐真实帧。`presentCalls=contentPresents+repeatPresents`（统计窗口剔除非实验帧，另列尝试/失败）；原自测在插 3 次缓存**之前**检查 marker，相等式不可直接套总数。

### 2.4 同步模式审计与扫描核验

请求见 `include/vrr/core/Types.hpp:13`、`src/render/Dx12Context.cpp:535-559`；策略差异见 `src/app/InteractiveLab.cpp:664-718`、`src/app/main.cpp:555-569`。

|枚举|真实动作|540 Hz 且 VRR 可用时不能推断什么|界面默认标签|
|---|---|---|---|
|`VRR_VSyncOn`|`Present(1,0)`，用给定波形或负载|并不打开 VRR；是否在窗口内、触顶/低频补偿由 OS、链路、驱动与屏决定|同步提交 · VRR 待核验|
|`Fixed_VSyncOff_Tearing`|`Present(0,ALLOW_TEARING)`，不支持时 flags=0；交互可重复|允许撕裂不保证有裂线，VRR 仍可能工作；重复不能关闭 VRR|允许撕裂 · 保活策略/总提交/新内容，固定扫描未证实|
|`Fixed_VSyncOn`|同样 `Present(1,0)`；交互非 raw、未 bypass 路径量化 CPU 间隔|只合成节拍，不锁 VBlank 相位，不复现错过扫描、阻塞或扫描保持；timed 无此误差扩散，GPU bypass 跳过。盲测导入 raw 要核对实际分支|模拟固定栅格 + 同步提交；未量化则标“仅同步提交”|
|`Fixed_FastSync_Sim`|`Present(0,0)` 不显式允许撕裂|没有实现驱动的 latest-complete mailbox、丢帧选择或固定扫描|零间隔提交模拟 · 非硬件 Fast Sync|

固定节拍算法 `u=max(1,Δ/T)+r; k=round(u); r=u−k; Δ'=kT`，`T=1000/H`。300/540 理想每 5 帧共 9 格（1 个 1.852 ms、4 个 3.704 ms），**这是软件计划**，不是观测。归档 lab300 perfect VRR/vsync PM 间隔 SD 0.247/1.047 ms，后者中位 3.293 ms，不是晶振锁定。`rawReplay=!preset && ...` 意味着盲测导入原样也可能被再量化；改成显式 `waveSource × gridPolicy`，导出实际启用状态。

**调用与观测并列**：`src/render/Dx12Context.cpp:552-559` 的 case 在 552，误称 “Queue the newest complete frame” 的注释在 553–554，M6.4 删除并改成“`Present(0,0)`，不承诺选择最新完整帧”。在此处和 `:586` 走共同包装，调用前捕获 `presentId,contentId,kind,chainEpoch,swapChainAddress,PID,TID,QPC_in,appInterval,appFlags`，调用后捕获 `QPC_out,dxgiHr`（原始十六进制，单列遮挡/失败）。热路径只写预分配 trace。ETW/PresentMon 原表 `SyncInterval` 作为独立可空字段 `pmSyncInterval`，按 §2.1 关联，导出逐条并排日志及每链每类 `app_intervals`、`sync_intervals`（PM 直方图）、missing/ambiguous/mismatch；无 PM 时仍保留实参，不能填 0 或按源码反推。归档 19/19 组 PM 均只有 0；其中 timed VRR/vsync 各约 539.5/s，lab300 perfect vsync 是 300/s，并非三者都到 539.5。没有当时调用日志就不能把矛盾归因给驱动。

**证据等级**：请求日志 → PM 主链/丢帧与驱动指示、显示器 OSD 旁证 → 外部扫描时序。真固定对照需在应用外关闭 VRR、设 540 Hz 并复核，真 VRR 需外部开启且在实测窗口内扫多档、避触顶。用独立校准场输出可解码的递增帧码/高对比移动条，上中下光电共钟或足够快的相机测行相位、裂线及间隔；同时测链路 VBlank/扫描计数（有分析仪时）。保活重复相同图像在光电上不可见，逐次改码会改变刺激，**只作独立校准**；单点 30 ms 白块测不出连续扫描。以真固定为参照，建议 10 s×3、可判读扫描周期 ≥99% 落在 `1.852±0.05 ms` 且无随内容改变的长周期，报告仪器不确定度与漏检；若无重复扫描可判读的链路/面板证据，仅标“与固定相容”，链路锁定亦不等于面板内部扫描已证实。切驱动需分块反平衡并遮 OSD，无法遮操作者就注明单盲。

### 2.5 统一轨迹、场景与渲染预算

**唯一真值在 CPU**。现 `include/vrr/core/TargetTracking.hpp:43-65,100-138,165-179` 用 float sin 重算中心和角半径，`shaders/RangeScene.hlsl:1-8,13-19,29-41` 又按实例/顶点 sin。CPU 与 GPU 超越函数不能靠注释保证 bit 相同。保留现投影、静靶一次定位（`:184-279,326-343,365-466`）和默认靶描述，替换动态源：

```cpp
enum class PathKind : uint8_t { Static, LegacySine, CoverPeek, ReactiveADAD };
struct Segment { TimeNs begin, end; double x0, v0, a; uint32_t eventId; };
struct TrajectorySpec { uint32_t version; PathKind kind; MovingTargetId id;
    uint64_t seed; TimeNs anim0; double speed, baseX, y, z, amp, omega, phase; };
struct TargetState { TargetPoint3D head, velocity; double radius, scale, hitMix;
    uint32_t eventId; bool enabled, exposed; };
CompiledTrack Compile(const TrajectorySpec&, std::span<const Segment> keys, TimeNs duration);
TargetState Evaluate(const CompiledTrack&, TimeNs elapsed) noexcept;
SceneSample SampleScene(const ScenePlan&, TimeNs elapsed, std::span<const HitEvent> hits);
```

- 编译时固定版本、种子、事件和掩体，校验有界、无重叠/断层、有限值；Sine 用 `t=anim0·1e−9+speed·elapsed·1e−9`、`x=baseX+amp·sin(ωt+φ)`。分段在同一动画时间轴二分查 `[begin,end)`，`x=x0+v0τ+aτ²/2`，输出现实秒速度 `(v0+aτ)·speed`，最后停在末点。`anim0` 与相位不重复相加。事件点按解析根定位再舍入 ns，查找不依赖上次查询。真人反应参数以真实秒计，不随靶倍率倍速播放。暂停冻结 elapsed，seek 不重抽随机数。
- 每个真实帧生成不可变 `SceneSample`；同一 head → LookAt/误差/碰撞/投影/绘制，脚底 `offset=(head.x,0,head.z)`，`scale=head.y/mesh.headCenterY`，遮挡由同一组墙盒定义。视觉反馈 `hitMix=max(0,1−(t−hit)/80ms)` 只取已发生的最近可见命中，仅练习开；无反馈也要同样的几何和 shader 路径。盲测/测光禁止变亮污染。`src/render/ShootingRangeScene.cpp:325-329,449-469,503-506,774-832` 先复用 root 常量，把 `instanceAnim` 换状态；同步删 VS `ANIM`、输入布局、顶点冗余 16 B 和初始化，**不改**资产盘上 32 B 的 `AgentMeshVertex`（`:38-56`）。先保留逐实例 draw，规模扩大再按 mesh/material 用实例 VB 和 `SV_InstanceID`。

**M6.1 二进制接口**（`shaders/RangeScene.hlsl:1-19,29-41` ↔ `src/render/ShootingRangeScene.cpp:31,325-329,774-795`）。删顶点 `ANIM` 不删最后一组根常量：`b0`、root 参数 0，共 36×32-bit=144 B，均为 float，行主序矩阵不转置。C++ `struct alignas(16) SceneCB`：

|偏移 B|DWORD / HLSL 寄存器|CPU → HLSL|分量定义|
|---|---|---|---|
|0–63|0–15 / c0–c3|`float m[16] → row_major float4x4 g_ViewProj`|世界→裁剪，保持 `mul(float4(p,1),g_ViewProj)`|
|64–79|16–19 / c4|`Float4 camTime → g_CamTime`|眼位 xyz、显示时间秒 w（不再驱动运动）|
|80–95|20–23 / c5|`Float4 params → g_Params`|照明档、阵营、纹理开关、材质覆盖（0=无）|
|96–111|24–27 / c6|`Float4 lightDir → g_LightDir`|光向 xyz，w=0|
|112–127|28–31 / c7|`Float4 instanceOffset → g_InstanceOffset`|已求值脚底 xyz、统一缩放 w；环境 `(0,0,0,1)`|
|128–143|32–35 / c8|`Float4 instanceState → g_InstanceState`|x=hitMix，yzw 保留写 0，环境全零；不存 seed/时间真值|

CPU 每 draw 覆盖全部 36 项，`static_assert(sizeof(SceneCB)==144)` 加六个 `offsetof` 断言；核 FXC 反射（被优化掉的未用常量以专用反射夹具强制读取）。`include/vrr/render/ShootingRangeScene.hpp:53-59` 顶点上传布局独立：POSITION/NORMAL/TEXCOORD/MATERIAL 从字节 0/12/24/32 开始，步长 **36 B**，不再是 52 B；两种 VB 和 PSO 一起更新。`src/app/main.cpp:299-312` 的 timed 无 lab 分支也从 `QueryLock(plan,elapsed)` 取镜头和同一时刻的 `SceneSample`，不可只改交互路径。

- `src/render/ShootingRangeScene.cpp:533-559,823-832` 是 3 静+3 动，共 6 次 indexed draw，门板 z=14.98 **有 0.10 m 缝**，原点视角下 40 m 深处 `|x|<0.05×40/14.98≈0.134 m` 的区域可能漏出，不能只看头中心便断言网格全遮；平移视点也能改变可见性。按实验布局显式禁用静/动 Far40m（`include/vrr/core/TargetTracking.hpp:43-44,151-155`），不以武断的全遮挡推理做通用剔除。`assets/agents/ct_sas.vrrmesh` 95,661 索引=31,887 三角形/个，`assets/agents/t_phoenix.vrrmesh` 93,450=31,150/个；同阵营去掉两个即 **63,774/62,300** 个提交三角形，不等于相同比例 GPU 时间。对门缝、最远横移和近靶极值做图像差分，留 Legacy 布局复跑。
- **背面剔除单独验收**：`src/render/ShootingRangeScene.cpp:338-339,809-832` 共用 `D3D12_CULL_MODE_NONE`，去远靶后四个干员仍提交 127,548/124,600 面。只读两份资产（48 B 头、32 B 顶点、u32 索引），以 `dot(cross(p1−p0,p2−p0),n0+n1+n2)` 筛方向，CT 正/负 31,744/143，T 为 30,959/191，负向面积占比约 0.344%/0.365%。平滑法线与面法线的异号不等于面缠绕错误，更不能据此认定全闭合。逐资产复核共享边反向、开放/薄片和镜像变换；以已知外侧面投影到 D3D 屏幕空间检查正面（`include/vrr/render/D3D12Helpers.hpp:36` 默认 `FrontCounterClockwise=FALSE`）。干员切独立 `D3D12_CULL_MODE_BACK` PSO，验证并显式设置该布尔值，双面部件单独保留 NONE，不能拆分则整资产回退。`AddQuad`、墙、门板和新掩体先验两侧可见性，走廊 PSO 不随干员改。
- 固定资产、可见集合、位姿、投影、光照、4× MSAA，逐一对比 NONE/BACK：近/中、左右极限、侧视、门缝及 CT/T 各拍 ID mask 与颜色，要求轮廓掩码无缺口，干员 ROI 内任一通道差 >1 LSB 的像素 ≤0.01%，任何可见漏面直接失败。每组 10,000 帧×3 看 agent pass GPU P50/P95、PS 调用、整帧 CPU/GPU P95；只有时间节省超过重复测量噪声且无整帧回退才默认启用。剔除不减少提交索引，不承诺四倍采样就有四倍收益。
- 走廊 VB `src/render/ShootingRangeScene.cpp:596-627` 改 `DEFAULT/COPY_DEST`，借 `:677-731` 的一次初始化上传，CopyBufferRegion → VERTEX_AND_CONSTANT_BUFFER，fence 后释放 staging；干员 VB/IB 已是 DEFAULT。`include/vrr/render/Dx12Context.hpp:98-99,135-137`、`src/render/Dx12Context.cpp:345-369,399-400` 两个未用 RT 连 getter 删除；名义省 `2×4×1920×1080=15.82 MiB`，不是每帧省同等流量。缓存纹理可在首次进入 tearing 前分配，不能在试次中途分配。
- `src/render/ShootingRangeScene.cpp:357-374,834-851` 优先 4×、回退 2×/1×，非永远 4×；补查 D32 支持。**1× 仍走 ResolveSubresource 是错误分支**，M6.5 选择直画单采样后缓冲（不保留第二套 copy 路径）。4× RGBA8 resolve 理论读取+写出 41.47 MB/帧，540 下约 22.4 GB/s（未算压缩/片上缓存）。4× 作视觉基准；画质 A/B 不混入延迟试次。`src/render/Dx12Context.cpp:269-300,513-514` 单 Direct 队列、按槽 allocator、复用一条命令列表，当前规模不构成已知瓶颈。
- **1× 状态机**：单采样 PSO、后缓冲 RTV、单采样 D32 DSV（`DEPTH_WRITE`）一致；场景开始 `PRESENT → RENDER_TARGET`，直接 clear/draw 到当前后缓冲，不建多采样颜色目标，不走 RESOLVE_SOURCE/DEST。**进入 overlay 和 ImGui 时仍为 `RENDER_TARGET`**。遵循 `src/render/Dx12Context.cpp:484-511,521-529`：普通输出最后 `RENDER_TARGET → PRESENT`；缓存内容帧 `RENDER_TARGET → COPY_SOURCE → PRESENT`，缓存 `COPY_SOURCE → COPY_DEST → COPY_SOURCE`；重复帧 `PRESENT → COPY_DEST → PRESENT`，不重画 overlay。回读 `src/render/FrameReadbackExporter.cpp:96-118` 先 `RENDER_TARGET → COPY_SOURCE → RENDER_TARGET`，`PrepareReadbackForPresent` 再转 `PRESENT`；黑帧沿原 clear 路径，避免双 barrier。2×/4× 仍在 resolve 后回 `RENDER_TARGET`。
- **剖析闸门**：1080p、关闭 UI/开 UI、无负载/固定负载、4×/2×/1×、缓存开关分别单因素，预热后每组 ≥10,000 帧×3。CPU 录制/等待分列，GPU 量各 pass 和总时间，报 P50/P95/P99、显存、miss rate。目标无负载 540 Hz 的 CPU 非等待和 GPU 各 P95 <1.48 ms（1.852 ms 留 20%），不是把并行两项简单相加。若 draw 提交 <0.05 ms 且无 CPU 瓶颈就不合批；resolve >GPU 15% 再测降采样，需视觉等效另证。无效优化可单独撤回。

### 2.6 输入：保留逐包时间结构，不谎称 USB 测量

`include/vrr/app/Win32Window.hpp:19-27,44`、`src/app/Win32Window.cpp:58-78,91-127` 故意在普通泵绕开 WM_INPUT，Sleep 后 `GetRawInputBuffer` 逐结构相加。`src/app/MotionExperiment.cpp:430-442,505-531` 写入初末哨兵、每帧一笔，`pollingHz=0` 是诚实的未知。`:551-557,630-646` 还有另一处错误：现场 WASD 按当前 yaw 转向，回放按走廊轴 yaw=0；仅修时戳不够。

**单一实验时钟，后端互斥**。主泵 `src/app/Win32Window.cpp:67-78,149-180` 的键边沿和 `src/app/InteractiveLab.cpp:76-82,579` 的 HeldMovementKeys 在 Sleep/Hitch 后才更新，无法给反键急停定时。正式模式删除此输入依赖：主窗 `WM_KEYDOWN/UP` 只供 UI、Esc 与快捷键导航，不写入实验时间线。`BufferedLegacy` 仅供旧聚合演示；不得与逐包模式并存或声称能测急停。

1. **生产者**：`PacketQpc` 在一个 `std::jthread` 内创建不可见、不激活的消息窗，同一次 `RegisterRawInputDevices` 注册 `RAWMOUSE` (usage 01/02) 和 `RAWKEYBOARD` (01/06)，进程内每类仅一个 target；主窗不再注册或 `GetRawInputBuffer` 抢读。不用 `RIDEV_NOLEGACY` 以保留 UI；限前台、受控会话，检查前台 HWND/焦点和会话代际，失焦、文本输入及非实验键不得写录谱。优先 `THREAD_PRIORITY_ABOVE_NORMAL`，失败记实际 NORMAL 并报质量，不抢占 REALTIME；用 `RIDEV_DEVNOTIFY` 接收拔插，普通前台注册 `hwndTarget` 为该消息窗，不采后台；专用 `GetMessageW/DispatchMessageW` 不排除 WM_INPUT。消息入口立即 QPC，`GetRawInputData(RID_INPUT)` 入预分配缓冲；`RIM_INPUT` 走 `DefWindowProc` 清理。禁止磁盘、ImGui、堆分配、阻塞锁。隐藏验证仅使用假源，不注册后台设备。
2. **事件语义**：受控区间只录选定鼠标相对位移和按钮、选定键盘的 WASD make/break（按物理扫描码区分 E0/E1，重复 make 不重复起步）；`wasd` bit 0/1/2/3=W/A/S/D。每个有效 RAWINPUT 一包一个 seq，鼠标包先转动视角再逐位处理 `usButtonFlags` 低 10 位，bit 0/1 是左键 down/up，之后依次右、中、4、5，每对先 down 后 up；同包多键全部保留，不用 else-if，不把位移重复积分。同键双边沿保持两位并标同刻歧义，不推断按住时长。滚轮不属实验按钮。`(设备类别,hDevice)` 以会话内首次出现顺序在预分配表映射 u32 从 1 起，0 留给控制事件；不落盘句柄/序列号，空句柄不合并到有效设备。拔插使当前段失效并退休旧 ID，句柄复用也分配新号。绝对坐标、读错、时钟倒退记质量失败。
3. **单一 SPSC**：鼠键与控制标记在同一线程依消息顺序发布，QPC 同 tick 仍按 seq。预留 65,536 槽，`head`（下一写）、`tail`（下一读）分别放独占 `alignas(64)` 的填充结构，元素区另对齐；u64 单调计数，索引 `n & 65535`。各端读自己的索引用 relaxed；生产者 `tail.load(acquire)` 验 `head−tail<65536`，写完整槽后 `head.store(head+1,release)`；消费者在 SDK Sleep 之后只 `head.load(acquire)` 一次，紧接 QPC 定 cut，读到快照前缀并复制完才 `tail.store(next,release)`，随后 `MarkInputSample`。时间戳不得晚于 cut，晚发布留下一帧；相同 tick 不补微秒。满则不覆盖，独立原子 dropped 递增、置溢出、作废并停止该段。只由输入线程发布，主线程以控制消息请求开始/停止；禁双写或跨线程补键、归并。
4. **边界与消费**：待命时预置设备、清空启动点击；开始栅栏在生产者确认后以首个受控 cut 冻结相机、靶、初始按键与 `originQpc`，窗口外的旧 tick 丢弃并标明边界；文件 seq 从该段首个纳入包重新起 0，不重置并发环索引。结束时末 cut 固定最后已发布前缀，此后不追补。逐包流只消费一次：累积 64 位和、检查范围后生成旧 `RawInputSnapshot` 辅助 UI/光斑；相机、命中和录谱直接按包，不再叠加快照。上一姿态在事件间保持，按当前 yaw、2 m/s、对角归一和旧边界分段积分（`src/app/MotionExperiment.cpp:81-99`），v2 俯仰见 §2.7。保活不消费，磁盘/拟合移出热路径。失焦、换设备、溢出切 epoch，正式段无效；停线程时唤醒消息泵、生产者注销并销毁窗口，join 后释放环。

**轮询率修复口径**：QPC 精度不是设备时间准确度。导出 configuredHz、`observedPacketHz`、持续运动段 `activeReportHz`、设备可证的 `hardwarePollHz?` 四栏。仅计选定鼠标，不把键盘频率混入；同设备 ≥2 s 连续移动校准，分 250 ms 窗，报 `N/窗口时长` 的中值/IQR、全段 `(N−1)·freq/(last−first)`、正间隔直方图众峰、P50/P95、重复 tick、突发/长间隔、丢包数；同时报全包/移动包，静止抑报、按钮和调度合并会偏差。无独立 USB 分析仪/设备报告计数器，不显示“真实 USB Hz”；短样本、拥塞或抑报显示未知。用已知 125/1000/4000/8000 Hz 注入流和实鼠匀速段验证：注入零丢失、计数/边沿完全守恒；带参考的实测率偏差目标 ≤5%，超出保留原始记录并禁用于拍频定量。对比旧路径 cut→submit P99 新增 ≤0.10 ms。

### 2.7 `.vrrscore` v2 与路径契约

`include/vrr/core/InputScore.hpp:37-70,95-111`、`src/core/InputScore.cpp:16-34,77-167,418-438,468-504,543-563` 的 v1 为小端、CRC32、20 B 样本，有 RawDiscrete/样条/虚拟降采样。`src/app/MotionExperiment.cpp:574-599,613-646,888-900` 播放直接返回播放时间，没恢复录制中的 `targetAnimTimeSec_`、倍率或初始相机，结束还可能跳回旧靶时间。

**v2 线格式**：所有多字节值小端（LE），有符号整数为二补码，f64 为有限 IEEE-754 binary64；无 padding，严禁 memcpy 结构体。所有时刻、相对时戳和时长统一 `int64_t`（下称 i64，单位明确为 QPC tick 或 ns），频率、计数、ID、seed、序号不是时间戳。块 tag 为四个 ASCII 字节。写出顺序如下：

|块|编码及约束|
|---|---|
|固定头 64 B|`magic[8], version:u32=2, headerBytes:u32=64, flags:u32=0, chunkCount:u32, qpcHz:u64, originQpc:i64, durationTicks:i64, packetCount:u64, fileBytes:u64`。magic 精确 ASCII `VRRSCORE`，hex `56 52 52 53 43 4F 52 45`，无 NUL/BOM；频率 >0，时长 ≥0。fileBytes 含尾部 LE `crc32:u32`，CRC-32/ISO-HDLC 对之前所有字节，反射多项式 0xEDB88320，初值和 xorout 均 0xFFFFFFFF，`123456789` 应得 0xCBF43926。|
|块头 16 B|`tag[4], schema:u16=1, flags:u16(bit0=required), bytes:u64`，bytes 仅 payload，无隐式 padding，flags 其余位为 0；未知可选块跳过，未知必需/重复单例拒绝。|
|`META` 必需|`dpi:u32, sensitivity,mYaw,mPitch,configuredHz,observedHz,activeHz:f64×6, quality:u32, dropped:u64, nameLen:u32, name:utf8`；nameLen 为 UTF-8 字节数；未知率用 0。quality bit0=逐包、1=失焦、2=溢出、3=设备变化、4=时钟异常、5=聚合降级；后五位任一置位不得作正式同步结论。|
|`SCNE` 必需|`trackVersion,kind,targetId,faction,layout,aspect:u32×6; seed:u64; anim0Ns:i64; speed,baseX,y,z,amp,omega,phase,radius,eyeX,eyeY,eyeZ,yaw0,pitch0,fov4x3:f64×14; width,height,flags:u32×3`。trackVersion=1，faction=0 CT/1 T，layout=0 原廊/1 清理走廊/2 掩体/3 ADAD，aspect 0…4 按 `include/vrr/core/TargetTracking.hpp:281-287`，kind=0 静态/1 正弦/2 掩体/3 ADAD，targetId 为 0/1/2 或无靶 0xffffffff；flags 低四位 WASD，第 4–8 位为鼠标五键初态；未用位 0。角度 yaw/pitch 用度，omega 用 rad/s，phase 用 rad。|
|`KEYS` / `PLAN`|KEYS 当且仅当 kind=2/3 必需，`count:u32` 后每段 48 B：`beginNs,endNs:i64; x0,v0,a:f64; eventId,kind:u32`，kind 0 等待/1 加速/2 巡航/3 制动，动画轴 `[begin,end)`，位置 m，速度、加速度相对动画秒。PLAN 全部 v2 必需，见下方 schema。|
|`PKTS` 必需，每笔 40 B|`dtick:i64,seq:u64,dx:i32,dy:i32,device:u32,buttons:u16,wasd:u8,kind:u8,flags:u32,reserved:u32=0`。`dtick=packetQpc−originQpc` 为累计 tick；`seq=0…packetCount−1` 紧密编号，dtick 非递减且在 `[0,durationTicks]`。kind 0 鼠标/1 键盘/2 失焦/3 缺口；flags bit0=应用到实验，bit1=重复键，bit2=边沿时间歧义，其余 0。无关轴/键填 0；wasd 为包后有效状态。|
|`CUTS` 必需，每项 32 B|`cutTick:i64,lastSeq:u64,contentId:u64,sceneElapsedNs:i64`；cutTick 相对 originQpc，elapsed 为未乘速度的播放时间。首条原点 `(0,UINT64_MAX,0,0)` 为初姿（contentId 在文件内从 0 编号，与外部 trace 的起始 ID 映射记入 session.json），后续 contentId 递增，cutTick 和 elapsed 非递减。lastSeq 为**包含端点**的已消费前缀末序号；尚无包（含全空流）用 `UINT64_MAX`，无新增包保持上次值，不是每个空帧重置。|
|`HITS` 可选，每项 24 B|`dtick:i64,seq:u64,targetId:u32,result:u32`，引用同 tick 的有效左键按下，result=0 未中/1 命中/2 遮挡。记录条数由各块 payload 长度整除得到。|

**时序和符号**：`lastSeq` 先映射为前缀长度（哨兵→0，其他先验 `<packetCount` 再 +1），检查单调、有界、前缀内所有 dtick≤cutTick，允许同一 tick 跨两次提交。最后截止封口，包数等于末前缀长度；不推测未发布的包。`EventTime` 回放按时刻和 seq，仅作用 flags.bit0 的事件；`OriginalCuts` 逐差分前缀还原真实帧，不能从 dtick 猜当帧是否已发布。`META.mYaw`、`META.mPitch` 均为**正数**（默认 0.022 °/count，乘 sensitivity 前），dx 正向右、dy 正向下，v2 相机 pitch 正向上：`yaw+=dx·sensitivity·mYaw`，`pitch=clamp(pitch−dy·sensitivity·mPitch,−85,+85)`，只在事件转换处取负一次，此后 spline、显示、回放均直接使用相机角。`src/core/InputScore.cpp:62-63,481,491` 的 `+dy` 与 `src/app/MotionExperiment.cpp:622-623` 的 `−pose.pitchDeg` 仅保留在 v1 适配器。金样零初角、sens=.4、dy=+10，两版本末镜头都应为 −0.088°。

**PLAN schema 1（封闭对象）**：块 payload 是一个 UTF-8 JSON 对象。以下为结构示意，digest 的 16 个零仅用于计算，写盘必须替换；每个键必需且只出现一次，拒绝额外键、非有限值、非法组合。数值向量的字段顺序是协议的一部分。

```json
{"schema":1,"path":"LegacySine","tracker":"HumanLockV1","motionSeed":"000000000000002a","moveVersion":1,"lighting":"BrightNeutral","params":[41,0.16,12,0.35,180,80,120,160,1.5,1.8,2.2,450,620,40,60,100,340,510,235,437,300,0.235,45],"walls":[],"events":[],"digest":"0000000000000000"}
```

- `schema,moveVersion` 必为整数 1（本版移动规则见 §2.6）。`path` 依 SCNE.kind 取 `Static/LegacySine/CoverPeek/ReactiveADAD`；SCNE.seed 为路径种子，`motionSeed` 为该段经 trialPair 派生后的噪声种子（§3.4.2 的 pairSeed，不重复派生）、`digest` 为摘要，均 16 位小写十六进制字符串，最高位在左。`lighting=BrightNeutral/DarkStress`。`tracker=None/Perfect/HumanLockV1/CausalTrackerV1`；前两者 params 为空数组，真人录谱必须 None。Human 只配 LegacySine，Causal 只配独立 ADAD 自动对照，不允许自动叠加真人输入。
- `params` 为 f64 数组。Human 固定 23 项：yaw OU τ(ms)/σ/LP(ms)/裁剪幅度/回中(ms)，L 三角三参数(ms)、D 三参数(°)、B 两界(°/s²)、H 三参数(ms)、A/F 各两界(°/s²)、pitch OU τ(ms)/σ(°)/LP(ms)。Causal 固定 7 项 `[τ_vis_ms,ω_n,ζ,aMax,vMax,τ_noise_ms,σ_noise]`。时间、幅度和增益均正，分布下界≤众数≤上界且上下界不等；其余常量、事件抽样槽、1 ms 固定步由算法版本冻结，改变需新版本。路径参数由 SCNE 与 KEYS 给出，非解析路径的**展开段**为回放权威，不靠重抽还原。
- `walls` 为 `[xmin,ymin,zmin,xmax,ymax,zmax,mat]` 的数组，前六项 f64 米且每轴 min<max，最后为 u32；CoverPeek 恰含 §3.2 的一盒（mat=11），其余为空。`events` 为按 `(tNs,id)` 升序的 `[tNs:i64,id:u32,type:u32]` 数组，tNs 为未倍速的段内时间且在记录范围，type 0=反向/1=起步/2=停车/3=回缩；无事件为空。仅作标注，命中走 HITS；曝光事件另存报告。
- 摘要输入**按字节**为 `SCNE.payload || KEYS.payload（缺失为空） || PLAN.payload（digest 值的 16 个 ASCII 字节替换为 16 个字符 0）`，不含块头、文件 CRC 或 PKTS。PLAN 按示例键序紧凑 UTF-8、无 BOM/空白、枚举/键名不转义、整数十进制、f64 用可往返最短十进制；校验对收到的原始 payload 操作，不重新序列化。FNV-1a-64：初值 `0xcbf29ce484222325`，逐字节 `h=((h XOR byte)×0x100000001b3) mod 2^64`。摘要或 CRC 不符拒绝加载；仅查误用/损坏，不作为防篡改证明。

`LoadScoreDocument(path,...)` 按版本分派，v1 调用现有 `LoadVrrScore(path,...)`，保留 v1 只读兼容及原测试写法，新录制默认 `SaveScoreV2(path,const ScoreDocument&)`。上限建议 256 MiB、64 块、500 万事件、名称 4 KiB；分配前检查尺寸乘加溢出、计数与 payload 整除、CRC、有限数、枚举、频率、时间单调/末端、序列和 CUTS 引用。`src/core/InputScore.cpp:19-32` 的 `static bool init` 存在首次并发写表竞态；两版本共用 `static constexpr std::array<uint32_t,256>` 的编译期生成表，或函数局部 `static const auto table=[] {...}();` 一次初始化；并发首读金样。失败不替换当前选择。v1 显示“帧聚合 / 未绑定 / 初姿未知”，允许用户手动配准到新副本，永不静默补 seed 或覆盖原件。

播放倒计时冻结 `(C0,X(anim0))`，Play 首个 epoch 为零，`elapsed=clamp(now−epoch,0,duration)`，seek/循环重用绝对时刻；末帧冻结至退出并恢复原快照。速度变化、换靶和灵敏度录中锁定。Raw 在已发生的事件上零阶保持；Smooth 仅被动展示，离线去重时刻后拟合，避免提前看到点击/按键；8 kHz 长谱给预处理限额，投票前预载。绝不以帧增量推进噪声。

**路径**：`include/vrr/ui/DebugConsoleUI.hpp:73-82` 默认 `build/reports/aim.vrrscore` 由 `src/app/MotionExperiment.cpp:107-115,458-474` 按 CWD 打开，因此当前实物为 `build/Release/build/reports/aim.vrrscore`。统一 `ResolveReportPath(root,userPath)`：显式绝对路径优先；root 取显式绝对 `--report-dir`，否则开发树中可用的 `VRR_REPORT_DIR`（`CMakeLists.txt:170-173`，本机构建为 `G:\VSC\VRR\build\reports`），便携包用 `GetModuleFileNameW` 父目录下 `reports`，不可写则提示选择用户目录，禁止无声改道。相对默认仅 `aim.vrrscore`，拒绝越根、截断和驱动器相对路径；UI 始终显示规范化绝对路径，原生宽字符选择器、覆盖确认、同目录临时写+校验后原子替换。旧嵌套路径只读发现并提示导入，不迁移删除。盲测和抓取报告共用此服务。

**同一条宽路径链**：`src/core/InputScore.cpp:102-103,118-120` 已从 UTF-8 构造 `filesystem::path`；`src/core/TelemetryAnalyzer.cpp:100-101,121-149` 的 CSV/JSON 却直接 `std::ofstream` 打开窄串，中文路径会失败。M6.2 将 `include/vrr/core/TelemetryAnalyzer.hpp` 的 `ExportSummaryCsv/Json` 主接口改收 `const std::filesystem::path&`，保留旧 UTF-8 接口时明确经 `std::u8string` 转换，拒绝无效输入；流直接收 path，不再 `.string()` 回退本地代码页。`src/app/InteractiveLab.cpp:735-744,797-818`、`src/app/main.cpp:620-636` 和 M6.4 诊断由应用 `ReportPaths` 先解析根和文件名，传入原生宽路径，core 不反向依赖 app；`VRR_REPORT_DIR` 宏也按 UTF-8 解码。测试 `报告 根/鼠标甲/回放.csv` 与 JSON 的写入、再读、失败保旧。

## 第 3 章　支柱二：把 VRR、帧率和人体表现拆成可证伪的科目

### 3.1 共同实验设计与优先矩阵

先问物理差异是否存在，再问可辨性，最后问能否转化为任务优势。以下**效应量是先验量级或最小关注差（SESOI），不是预测用户必然能提高这么多**。所有实验都记录实际帧时间、负载、输入质量、显示证据等级；同一小实验只变一列因素。默认 1080p、亮场、同靶材质/角尺寸、同视距/姿势、同一鼠标/灵敏度、无音效/动态 HUD；预热、方向平衡、随机块、固定休息、伪试次和无效规则见 §3.6。

|科目与识别力|物理机制和自变量|客观因变量、量级|防学习和混淆控制|
|---|---|---|---|
|非整比节拍与抖动 **强 VRR 候选**|实证 VRR vs 真固定 540；恒定 270（整比负控）/300、同均值紧抖动/宽尾；另将同一组间隔洗牌检验时序相关|同位置持留 SD、重复率、E RMS、边缘跳移 px、ABX。理想 300→540 无丢帧固定分配给出 SD `T√(.8×.2)=0.741 ms`，整比理想 0；未核验只能比较策略|A/B/X 复用同段轨迹和源序列，跨题换 seed；锁平均新帧率、避免 LFC/触顶；方位负载关，排除额外亮度线索|
|刷新率与新内容速率 **不是同一因素**|固定显示模式变 240/360/540（只选系统实际支持），与固定 540 下变 120/240/360 内容分成两实验；sample-and-hold 运动模糊|行延迟、边缘宽度、On-Head、ABX；240→540 的半周期差 1.16 ms，30°/s 随眼跟随理想持留拖宽 0.125°→0.056°，非面板 GtG 实测|同帧率比较显示模式时配共同可交付帧率；测超调/背光，关插黑，分块隐藏换模；主观清晰度不能代替追拍相机|
|触顶、排队与 Reflex **强管线，弱纯 VRR**|固定物理模式，扫实测上限的 0.85/0.98/1.03 倍及 GPU 受限，队列深度×SDK|cap-hit%、Present 等待、排队时长、光 P50/P95、RT；每多一格约 1.85 ms 或一个负载帧，主要关注 ≥1 ms|校准上限而非套公式；同负载随机 Off/On/Boost、温度匹配；模板名不作分组；触顶和抖动分开|
|掩体急停 **中等**|随机显露，改变采样等待、清晰度或队列|首见、RT、首发命中、锁头/首杀时间；1–4 ms 系统变化可能淹没在人手数十 ms 离散中，关注 5 ms/3 个百分点|无靶 catch、左右/深度平衡，首发与连射分开，见 §3.2|
|随机 ADAD **中等**|不可预测反向打断前馈预测，比较交付抖动/额外延迟|恢复、误差 RMS、过冲、On-Head；30°/s×4 ms≈0.12°，关注 0.1°/2 个百分点/10 ms|镜像等难度新路径，速度/半径分层，延迟正控与被动清晰度对照，见 §3.3|
|正弦拟人锁、真实谱、完美锁 **强被动刺激，非人效**|完美锁把靶钉在屏心，拟人误差恢复视网膜相对运动；同镜头换时序|轨迹残差、像面速度、E、ABX；1.8° 在 16:9 中心约 `720 tan(1.8°)=22.6 px`，关注辨认率由 50% 到 65%|锁型分层，不把镜头识别当 VRR；每题共享内容 seed、下一题换 seed，不让鼠标改镜头|

### 3.2 掩体大拉、急停与反应基准

**几何与运动**。眼 `(0,1.65,0)` 朝 +z，单独清场，靶中心 `y=1.60`，`z_t∈{5,10,14} m`，头球 `r=0.13 m`。在 `z_c=0.75 z_t` 放宽 1.8、高 2.4、厚 0.10 m 的不透光中墙，左右边 `±0.9`；靶从中心后方沿 `s=±1` 出现，足够留在走廊内。薄面近似头中心过边 `|x|=0.9 z_t/z_c=1.20 m`，实际按墙厚和视点 ray-box、射线-头球的最近正交点比较。身体先露和头先露不是同一事件：存 mesh 首像素（离线 ID/深度掩码，过滤抗锯齿噪点，例如连续 ≥4 个满覆盖像素）、头球投影露出 ≥10% 与中心可击三个时刻。实时用同墙盒和固定采样头盘判定，离线核对，勿每帧同步 readback。未校验身体轮廓时 RT 主实验用简单圆靶，干员只报代理。

- **布局开关**：CoverPeek 直接跳过 `src/render/ShootingRangeScene.cpp:533-571` 的 z=15 横墙、14.98 门板和橙框，并禁用原六靶；基础走廊地面、侧墙、远背景保留。退出恢复原 layout。中墙为 `x=[−.90,.90], y=[0,2.4], z=[z_c−.05,z_c+.05]` 的有深度写入双面盒，`z_c=.75 z_t`。`shaders/RangeScene.hlsl:44-49,146-185` 的 0–10 已占用；新增 `mat==11`，在调暗/照明前 `return float4(96.0/255.0,96.0/255.0,96.0/255.0,1.0);`，清 `g_Params.w` 材质覆盖，非边缘像素检验 UNORM 96。碰撞与渲染共用墙盒。
- **主分析禁止跨深度合并**：水平角速度 `|θ̇|=180/π·|v|z_t/(z_t²+x²)`；x=1.20 m、v=5.46 m/s 时 5/10/14 m 分别 **59.2/30.8/22.2°/s**。同时头部角径也变化。以深度为层分别平衡方向/条件，独立报告 RT、首发率、恢复与分位差，样本不足标 NA；不能把不同难度混成同一个均值。

**CS2 风格，不冒充精确 CS2**。现有 `src/app/MotionExperiment.cpp:86-99` 是 2 m/s 匀速观察者，不是玩家反向键物理。计划用可标定的横向模型，初始示例以 1 unit=0.0254 m、步枪持枪 215 u/s 约 5.46 m/s 作尺度假设（单位、武器、地面、版本需复测）。`u(τ)=u0+aτ; x(τ)=x0+s(u0τ+aτ²/2)`，u 为沿出掩体方向有符号速度：

1. `Hidden` 前摇 `0.45+Exp(mean=.65) s` 截断重采到 ≤2.4 s；15% 无靶延长 catch，随机镜像、深度和暴露长度，倒计时不指示起跑。起步 `a=28 m/s²` 至 `V=5.46`（195 ms、0.53 m），再巡航。
2. 停点 `x*=s(1.20+U[0.65,1.65])`；提前 `u²/(2b)` 开始反向急停，`b=45 m/s²`（约 121 ms、0.33 m），零速截断，记录 `|v|<0.05V` 时刻；短程若 `L<V²(1/a+1/b)/2` 改三角速度 `V'=√(2L/(1/a+1/b))`。代入 `τ` 得连续位置/速度，停 100–350 ms，概率 0.5 镜像回缩至遮挡，否则维持，超时 1.5 s。松键滑停作为独立低减速对照，不混入主效应。 默认 L=1.85–2.85 m，永不触发三角分支。阈值 `Lcrit=0.86359 m`；纯动力学单测明设 `L=0.600 m`，应 `V′≈4.55108 m/s`、零巡航、两段面积和=0.600 m、末速零；再测 `Lcrit±1e−6 m` 与等号，不靠随机任务碰运气。
3. 要冠名“实测 CS2”：从授权本地训练记录采集同武器/移动键时刻、世界坐标、版本与 tick/subtick，直线启动、松键、反键各 ≥30 段。拟合地面摩擦 `u←sign(u) max(0,|u|−f max(|u|,u_stop)h)`，再沿意向 `d=±1` 加 `d·min(a_cmd h,max(0,V−du))`，无键只摩擦；按实际子步积分后烘焙 keys。不同地图/武器留出验证，速度平台误差 ≤5%、制动至零时间 MAE ≤10 ms、停点 MAE ≤5 cm 才标该版本已校准。现有帧时间 CSV 不是玩家坐标，不能完成这一步。

**事件钟与计分**：`t_geo` 连续首次显露，`t_sample` 第一张达到阈值的模拟帧，`t_present` 该帧提交，`t_visible(y)` 第一张实际交付的合格画面在目标行发光（若丢帧向后找），`t_down` 首个有效按下包。分别报离散等待 `t_sample−t_geo`、首帧端到端 `t_visible−t_geo`、`RT=t_down−t_visible`。同一时钟或经共同触发标定才可相减。用独立同扫描行亮度码/高速相机校准、屏蔽受试者可见提示；无光学只报 `RT_from_sample` 或 `RT_from_present`，不是纯视觉 RT。没有实际交付证据不把遮挡前后的 PM 行硬配。

- 简单 RT：固定方位/无需移动、见光即按；随机左右需选择和瞄准，报 acquisition RT，不混求平均。另做主动急停：参与者 A/D 横移后反键停，记录松键→反键→低速阈值→射击、停车位误差、静止开枪率；与“看靶急停”分开。
- 按下时用记录的眼位与朝向发射射线，同时算事件时间世界命中和最近已见画面命中代理。首发命中率分母为全部有效有靶试次（超时也报），首次持续头内 ≥50 ms 的起点为锁头时间，首个致命点击才叫 TTK（明定一击头杀、复射最短 150 ms），不是准星首次接触。无命中右删失，首版以全部有效有靶试次为分母，报告超时、共同随访窗内累计命中曲线及可估的 P50/P90/P95；分位不可达填 NA。按刷新率、同步证据、Reflex、方向、距离分层，RT<100 ms 标预按，报预按/空靶误报率与含/不含敏感性，禁止按成绩删慢试次。

### 3.3 不可预测 ADAD 与跟枪计量

`Near5m` 正弦半周期 1.428 s 固定，倒计时还能预瞄。改用按距离配角速度的有界分段路径：`x∈[−2.8,2.8] m`、初始偏移 ±0.4 m，抽目标角速 15–35°/s，换算 `v=z sec²θ·ω_rad` 并受已设速度上限约束；每 180–550 ms 重新抽指令（截断指数，均值参数 300 ms），约 60% 反向、25% 续行、15% 暂停 50–180 ms，按 §3.2 有限加减速。提前用制动距离检查越界，优先重采不可行段，不得瞬移或硬裁速度。边界强制回头打标，主分析排除并报比例。记录指令改变、速度过零、反向达到目标速 20% 三时刻，主锚为过零；反向无停顿才入恢复主分析。检查实得方向熵和速度分布，不宣称条件完全独立。

- 统一离线时间网格 1 ms 加事件断点，包间保持真实相机，真值靶连续求值；实际所见另做一条按可见帧保持的轨迹。`e=atan2(|f×d|,f·d)`，f、d 为单位视线与头方向，`α=asin(r/dist)`；`OnHead%=100∫I(可击∧e≤α)dt/∫I(可击)dt`，`RMS=√(∫e²dt/T可击)` 在相同有效时段积分。另存有符号解缠 yaw、pitch、归一误差 `e/α`，不要按渲染帧数平均。与 `include/vrr/core/TargetTracking.hpp:116-138` 的角度法做无墙一致性测试。
- 恢复：变向后首次离开头圈再连续入圈 80 ms 的起点减变向时刻；若初始就在圈内且前 80 ms 均未出圈记 0，并区分未脱靶；起点已在圈外直接找持续入圈。下一次变向/遮挡/500 ms 先到则截尾，另报 250 ms 恢复率。过冲峰 `max(0,max s_old·wrap(yaw_hand−yaw_target))` 取至下一事件或 300 ms，另报相对靶端点的越界，勿混淆。连续移动 6–10 s 一段，按被试聚合。
- 隔离：同物理链路插入已知 0/8/16 ms **画面反馈延迟正控**（延迟队列按时间而非帧，量光复核），再固定延迟用被动追拍测边缘清晰度；用时间滞后相关作辅助，不能由单个 RMS 反演视觉神经延迟。正式任务不允许吸附、锁靶、回放、外部自动化或重开挑种子；记录失焦与非人类恒定输入特征供复核，不据此自动判作弊。ABX 被动同 seed，主动用跨人交叉配平的同难度不同轨迹，避免记住第二遍。

**独立的自动对照 `CausalTrackerV1`**（M6.6，可用于 ADAD 的被动回放，绝不接真人瞄准）。禁用预知性的 Approach、未来根和双向滤波。固定 `h=1 ms`，默认 `τ_vis=120 ms`，每轴展开后只读 `r_i=θ(max(0,t_i−τ_vis))`（pitch 换 ψ），`u_i=(r_i−r_{i−1})/h`；负时刻保持初值，`y0=r0,v0=0`。令 `ω_n=22 rad/s, ζ=0.9`，`a_i=clamp(ω_n²(r_i−y_i)+2ζω_n(u_i−v_i)+η_i,±700°/s²)`，`η` 为独立流 7/8 的 §3.4.2 固定步 OU（τ=41 ms，σ=35°/s²）。`v_{i+1}=clamp(v_i+h a_i,±65°/s)`，`y_{i+1}=y_i+h(v_i+v_{i+1})/2`；区间内用这一拍决定的常加速度解析求值，不读下一靶样本。参数是待校准控制器假设，不是已测人类反应。按 ns 随机查询预生成曲线；两条轨迹在 t* 前一致、此后才分叉时，同 seed 镜头在 `t<t*+τ_vis` 必须一致。越界量由闭环自然产生，不强设 D。

### 3.4 拟人化不完美锁：数据、可识别性与生成模型

#### 3.4.1 对用户原谱的独立复核

只读 `build/Release/build/reports/aim.vrrscore`。76,968 B，`VRRSCORE` v1，名称“录制动作”，CRC32=`0x62468189` 通过，`64+3845×20+4` 精确闭合。2400 DPI，sens=0.4，mYaw=0.022，`s=0.0088°/count`、eDPI=960，`360×2.54/(960×.022)=43.295 cm`；pollingHz=0，WASD 全零。首末差 12.813518 s，`N/T=300.074`、正确的间隔率 `(N−1)/T=299.996 Hz`，dt 最小/中位/P95/最大 `3.031/3.323/3.519/3.768 ms`。双轴同时零约 16.0%；非零 dx 首末 0.593269/11.913474 s，端点有长静止，不能当有证据的完整转向。

**可复核的 Python 核心**（NumPy 2.4.3、SciPy 1.18.0；只对该文件的已核头长使用固定偏移；所有导数单位为度和秒）：

```python
import struct, zlib, numpy as np
from pathlib import Path
from scipy import signal as sg, ndimage as nd, optimize as opt
b = Path('build/Release/build/reports/aim.vrrscore').read_bytes()
assert len(b)==76968 and zlib.crc32(b[:-4])==int.from_bytes(b[-4:],'little')
x,dx,dy,k = np.array(list(struct.iter_unpack('<QiiB3x',b[64:-4]))).T
x=x*1e-6; t=np.arange(0,x[-1],.001)
y,p=[np.interp(t,x,np.cumsum(a)*.0088) for a in (dx,-dy)]
Y,P=[nd.gaussian_filter1d(a,10) for a in (y,p)] # reflect, truncate=4
G=lambda a: np.gradient(a)*1000
v,w=G(Y),G(P); acc=G(v); jerk=G(acc)
Q=lambda a: np.percentile(abs(a),[50,75,90,95,99])
I=np.sort(np.concatenate([sg.find_peaks(a,distance=950,prominence=8)[0] for a in (Y,-Y)]))
f,S=sg.periodogram(v,fs=1000,window='hann')
r=v-nd.gaussian_filter1d(v,80); ac=sg.correlate(r,r)[len(r)-1:]; ac/=ac[0]
W=(t>=.60)&(t<=11.90)
model=lambda z: np.degrees(np.arctan2(1.7-1.5*np.cos(2.2*t+z[0]),4.95))+z[1]
z=opt.least_squares(lambda z:(model(z)-Y)[W],[-1.2,0]).x
```

- 1 ms 线性重采样不增加原始带宽。相对 yaw `[−0.704,34.320]°`（35.024°），原始累计 `+dy` 的 pitch `[−0.2904,+0.9328]°`，**实际镜头取负** `[−0.9328,+0.2904]°`，跨度 1.2232°、σ=0.229°；见 `src/core/InputScore.cpp:61-70` 与 `src/app/MotionExperiment.cpp:551-557,620-624`。六个完整半程 pitch 跨度 `.634/.502/.370/.748/.739/.810°`，有俯仰联动也有漂移。
- 视点取原点、假定 `Near5m`、1×：`x=1.7−1.5cos(2.2t)`，`z=4.95`，角域 `[2.314,32.881]°`，半周期 π/2.2。**谱内没有这些标签**。上述规则只找到 **7 个内部高显著极值**：`2.010,3.431,4.722,6.200,7.553,9.192,10.479 s`，间隔 `1.421,1.291,1.478,1.353,1.639,1.287 s`，均值 1.4115 s。把首末活动边界也当转向可得到约九个锚，不能当九次有左右邻域的转向证据。

|全长、σ=10 ms，绝对值|P50|P75|P90|P95|P99|
|---|---:|---:|---:|---:|---:|
|yaw 速度 °/s|23.36|31.56|36.27|39.41|45.56|
|yaw 加速度 °/s²|87.9|178.2|285.5|364.7|538.6|
|yaw jerk °/s³|4,342|8,504|13,219|16,602|24,976|
|pitch 速度 °/s|0.678|1.400|2.249|2.694|3.958|

- σ 改 5/15 ms，`|a|` P95=430/326，`|jerk|` P95=56,924/12,018，故与初估 339 不必硬凑；jerk 是指定滤波下的质量指标，不是手的生理上限。`corr(v,w)=+0.061`，不能从低线性相关证明独立。全长 Hann 周期图分辨率 0.078 Hz，最大速度谱线 0.312 Hz（接近名义 0.350）；`[0,.6),[.6,1.5),[1.5,4),[4,10),[10,30)` Hz 的功率占约 `91.39/2.13/5.10/1.29/0.10%`。主要是在看靶周期，不能把 0.312 当手抖。pitch 位置功率约 92.7% 在 1.5 Hz 以下。
- 高通残差 `r` 标准差 4.40°/s，自相关（非无偏、零滞后归一）首过 1/e 在 41 ms、首零 60 ms；`P−mean(P)` 对应 361/1153 ms。去首尾取 `(1,11.5)s` 且离各极值 >300 ms 的巡航子集，`|v|` 四分位 24.50/30.72/35.13，残差 σ=4.14，`|r/v80|` 中位/P75/P90=7.2/14.4/27.6%（`v80=Gσ80*v` 表高斯卷积，慢段分母小）。所以 ±15–35% 是波动尾部而非全程固定振幅。
- 无初始偏移校正，平滑极值相对名义左右端点的向外越界 `1.37,3.01,1.41,.65,.52,2.38,.75°`。拟合角度为 `Y≈atan2(1.7−1.5cos(2.2t+φ_eff),4.95)·180/π+β`，`z=(有效相位,偏置)=(−1.19923 rad,−0.77081°)`，RMSE=1.008°；可变 ω 时 2.2031 rad/s、RMSE=1.002°。固定 ω 配准后越界 `2.14,2.24,2.19,−.12,1.29,1.61,1.52°`（中位 1.61°，负为未到端），极值相对拟合转向约 `−132…+79 ms`。只识别 `φ_eff=φ_target−ω·lag`，**不是测到负 RT，也不能据此认定 80–160 ms**。相对端点的越界与动态靶差是两个量。
- 各极值 ±100 ms 内 `|v|<5°/s` 最长连续段 `65,42,18,49,28,104,108 ms`。沿回追方向投影，前 200 ms 峰制动约 262–724°/s²；后 300 ms 内反向最高速度 19.4–39.8°/s，达峰 137–300 ms（含停顿，末例触窗边），从极值到该峰的加速峰 268–555，随后 150 ms 减速峰 77–427°/s²。因此以下数值是**单谱约束的展示先验**，不是每次都能拟合出的反应序列；严禁把一名用户四个多周期推广到人群。

#### 3.4.2 `HumanLockV1`：可实现、可随机访问的模型

**强制适用域：`HumanLockV1` 仅限平滑周期靶 `LegacySine` 的被动刺激原型**，固定眼位、无玩家反馈。输入冻结的 `CompiledTrack`、`HumanParams`、`motionSeed` 和时长；输出镜头展开角 `(Y,P)`、相对靶误差和阶段。令 `(θ,ψ)` 是 `ComputeCameraLookAtPoint` 的解缠角，时间以 s 计。先离线烘焙、再纯查询。`[T−0.20,T]` 的 Approach 已知道未来 T，会令突然变向前 30°/s 的镜头提前向 13.6°/s 调速，**不是神经反馈**。编译、CLI、预设、v2 导入均拒绝将此模型用于 `ReactiveADAD`、`CoverPeek` 或主动测评，不能隐式切成完美锁；不可预测自动对照见 §3.3。以下默认值仅为近靶 1× 的单谱参考先验。

**随机与时间**：演示根 seed `0x5652523200000001`；正式会话抽一次并在揭盲后导出。用固定 `SplitMix64` 终混函数 `M(x)`（无符号 64 位溢出，先加 `0x9E3779B97F4A7C15`，依次 `(x^(x>>30))*0xBF58476D1CE4E5B9`、`(x^(x>>27))*0x94D049BB133111EB`、`x^(x>>31)`）。`pairSeed=M(M(root)^trialPair); key=M(pairSeed^stream)`（独立演示 trialPair=0；读 PLAN 直接用已存 pairSeed），第 j 项 `U=((M(key+j)>>11)+0.5)·2^−53`，端点作开区间保护。流 1 路径、2 yaw、3 微冲、4 pitch、5 转向、6 试次排列；转向按 `j=eventId·32+参数槽`（从首个内部根起 eventId 从 0 递增，槽 0…6 分别抽 L、D、B、H、A、F、u）；微冲流按事件编号每项 4 槽依次抽间隔、宽度、符号与幅度；网格正态用固定两项 Box–Muller 余弦支，三角分布用逆 CDF。条件排序 seed 与内容 seed 分离，A/B/X 复用 pair，不用帧号、模式、X 身份、系统时间或随机调用次数作输入。

每题指定的固定参数、seed、时间原点和编译时长共同构成 cache key；短预览也使用完整计划，避免因尾部事件裁切改变前面的曲线。固定 `h=.001 s` 整数网格，从 `−2 s` 预热零初噪声；轨迹事件解析编译，非网格边界插入精确节点。只在编译阶段递推，缓存不可变的双精度位置/速度节点，运行时由 `elapsedNs` 二分区间作三次 Hermite（端点位置和每秒导数，斜率乘区间秒数），恒加速度段直接解析。统一舍入/禁 fast-math；在事件表里把正弦导数的零点解析列出，不以接近零的 float 做换号判断。同构建同查询应逐位一致，跨库需要逐位复验时保存烘焙表和版本，不能承诺不同 libm 的 sin/log 逐位相同。

**巡航基线 `C(t)`**：

1. `OU(τ,σ): u[i+1]=ρu[i]+σ√(1−ρ²)Z[i]`，`ρ=exp(−h/τ)`。yaw 取 `τ=.041,σ=.16` 无量纲，再用 `LPτ(x)[i+1]=λ LP[i]+(1−λ)x[i+1]`、`λ=exp(−h/τ)`，τ=12 ms，裁到 ±.35。令 `g=θ̇·u_filtered`，`e[i+1]=exp(−h/.18)e[i]+.18(1−exp(−h/.18))g[i]`，使速度扰动有回中约束，不无界漂移。
2. 独立小冲击间隔 `0.25−ln(U)/.7` 秒；起点 `t_j`，宽 `d_j=U[.12,.28] s`，幅值随机符号×`U[.12,.42]°`，`b_j=A_j sin²(π(t−t_j)/d_j)` 仅在支撑内非零。`C=θ+e+Σb_j`，偶发超前或滞后，首尾速度连续。初始 150 ms 用 `S(u)=6u⁵−15u⁴+10u³`（u 裁到 [0,1]）淡入误差，倒计时不抖。
3. `P=ψ+S(t/.15)·clamp(LP_.045(OU(.30,.235°)),−.65°,.65°)`，独立 seed，俯仰限 ±85°。保留几何 pitch，低频噪声不与 yaw 同向复制；0.229° 包含真实几何变化，待 v2 先扣除 ψ 再校 σ。噪声离散序列的斜率在固定网格上中心差分，端点单边。

**事件状态机**。只取正弦解析速度换号的内部根 T。`s` 为 T 之前最后一段非零速度的符号（不是对零极限取 sign），`θ*=θ(T)`，`q=s(Y−θ*)` 向旧方向为正。首个起步极值不是转向。各次抽 `L=Tri(80,120,160) ms`、目标端点越界 `D=Tri(1.5,1.8,2.2)°`、`B=U[450,620]`、死区 `H=Tri(40,60,100) ms`、回追加速 `A=U[340,510]`、减速 `F=U[235,437]`（角加速度单位 °/s²）。

|阶段与转移|解析位置/动作，τ 均从本阶段起算|
|---|---|
|Cruise → Approach，`T−.20`|从 `C,Ċ` Hermite 接到 T 的 `θ*,s·v0`，其中 `v0=2D/(L+√(L²+2D/B))`。这是为了在 T 连续进入指定惯性速度的预拟合，不能用于预测人类。|
|Coast `[T,T+L)`|`q=v0τ`；靶已转向，人镜头仍前冲。|
|Brake，持续 `v0/B`|`q=v0L+v0τ−Bτ²/2`，末速为零，`q=D`。L、速度和 D 不能独立指定。例 L=.12，B=540，D=1.8，`v0≈13.58°/s`，刹车约 25 ms；若直接沿 30°/s 前冲则约 4.43°，明显违背需求。|
|Hold，持续 H|`q=D`，yaw 死区，不冻结真实靶或 pitch。|
|CatchAccel，持续 `V/A`|抽 `u=U[.10,.14] s`，`V=clamp(Au,27,48)`，`q=D−Aτ²/2`。标称起速到峰约 100–140 ms，触限以真实 `V/A` 为准。|
|CatchDecel，持续 `(V−Vf)/F`|`q=D−V²/(2A)−Vτ+Fτ²/2`；取 `Vf=min(V−2,clamp(−s θ̇(t_peak),18,33))`。|
|Blend → Cruise|从当前 `(Y,Ẏ)` 到未来 `C(t_end),Ċ(t_end)` 做 Hermite 接续，初选 220 ms，以 20 ms 增到 500 ms，取首个速度 ≤55°/s、加速度 ≤700°/s² 且不侵入下一 Approach 的段。全程 pitch 沿上式。|

Hermite 统一实现：令 `u=(t−t0)/Δ`，`Δ=t1−t0>0`，位置 `H=(2u³−3u²+1)y0+(u³−2u²+u)Δv0+(−2u³+3u²)y1+(u³−u²)Δv1`，速度取 `dH/du / Δ`。每次状态转换都传递上一段末位置与速度，不重新从当前帧差分估计。

**边界、末位置与冲突**：按相邻 T 中点分配互斥事件窗口。CatchDecel 末端 `t_e` 先算 `q_e=D−V²/(2A)−(V²−Vf²)/(2F)`、`δ=θ*+s·q_e−θ(t_e)`，保存 `δ` 及与巡航基线的偏差，不假定已追上靶。按表尝试 Blend 长度，先检查 `abs(C(t_e+d)−Y_e)≤55d` 与 `abs(Ċ(t_e+d)−Ẏ_e)≤700d`，再检查 Hermite 速度二次式端点及驻点、加速度端点及末端位置/速度残差；Approach 同样验限且不能提前越过 θ*。若不可行，按距原 V 最近、同距先小的顺序枚举 27…48°/s 整数峰速，重算 Vf、t_e 和末状态；不能偷偷瞬移、削掉已声明的过冲或越过下一窗口。窗口截短、前 200 ms 行程 <0.5° 或候选全失败时用 `Y=(1−w)C+w·θ(max(0,t−L))`，w 在窗口两端各 25% 以 S 进出，中间为 1；记录 fallback 原因和实际峰值。退化段同样验连续和有限，失败则该计划不可用。所有尝试计入分母，不重抽 seed。

**验收分两类，不用 N=1 自证**：

- **硬门槛**：同构建、参数、seed、时长下，240/540 FPS、抖动、tear 重复、随机 seek、倒序、暂停重启查询相同 10,000 个 ns 点，输出数值字段逐位一致（不比 struct padding）。所有样本无 NaN/Inf；每个拼接点 C¹，解析左右极限差位置 ≤1e−6°、速度 ≤1e−4°/s；非退化转向的解析端点越界误差 `abs(q_peak−D)<0.01°`。重复帧不推进，循环无状态污染。冻结 Near5m、1×、初相位如 §3.4.1、seed 0…99、每条 12.814 s，T 两侧各有至少 `π/(2ω)` 秒余量者为可测内部转向，`fallback 数/可测数 <10%`（拒绝计划计失败，零分母不通过）。专测 L=160 ms、H=100 ms、B=450 的末位置与回接，不对域外轨迹承诺该比率。
- **仅描述、不可作为 CI 失败条件**：按同滤波和活动窗报告 ECDF、PSD、低速段与分位数；`|v| P50 20–28、P95 35–46，|a| P95 270–460，pitch σ .15–.32°` 只是可配置的单谱参考先验，不得为命中范围反复调参或据此判断人群拟真。需独立被试/会话留出验证。

**叠加真实谱**：读 SCNE/KEYS 还原同一坐标和靶时钟，按相同眼位分别求完美、合成、真人三条镜头（合成仅正弦用 HumanLockV1，ADAD 仅用因果对照），取 `e_real=unwrap(C_real−C_ideal)`、`e_sim=C_sim−C_ideal`，对齐事件 T 叠加中位与 10–90% 带。Raw 包时、原 CUTS、Spline 互斥且标注；不再给真人谱加一份噪声，不用动态时间扭曲抹去真实滞后。v2 另采不可预测段按会话划分训练/留出，独立拟合 `L,H,D,τ` 和个体差异；v1 只能显示虚线配准及相位敏感性，不纳入 RT 或延迟估计。

### 3.5 扩展科目：先判断有没有区分度

|科目 / 取舍|机制、可操纵的量|指标与事前量级|排除替代解释|
|---|---|---|---|
|LFC 边界与暗场闪烁，**有条件强**|先外测低端阈值 `Hmin` 和迟滞；在其 ±5%、±15% 双向慢扫、阶跃和定值停留，目标相对物理亮度 2/5/10%（见下方校准）与亮场对照。重复扫描/过驱和灰阶响应可能在模式切换时改变亮度|报告扫描倍数、进入/退出 Hz、光电 AC RMS/DC、峰峰值、亮度谱线、ABX。假设可出现 1→2 或更高倍数；以相对亮度 RMS 变化 1 个百分点或仪器底噪 3 倍中较大者为筛查线，不保证此屏会闪|先确认该屏有 LFC；低于软件 30 FPS 下限时用单独验证的扫频源。固定背光、关闭自动亮度/动态对比，测 PWM 和黑电平底噪；用线性光电而非二值白块。避免大面积高对比闪烁，告知风险、可立即停止，有风险者不参与。无传感器只演示阈值穿越|
|单/多帧 Hitch，**强卡顿、交互效应待证**|同 300 FPS 基线，随机插 0、1×24、3×8、1×50 ms；CPU 延后采样与 GPU 排队分组。比较 VRR 与真固定，负控为同长无卡顿|实得最大内容空窗、持留、0–500 ms 角误差积分、过冲与恢复；30°/s 多停 24 ms 约 0.72° 位移，关注恢复差 ≥10 ms；VRR 不会补出丢失内容|`src/app/InteractiveLab.cpp:458-461` 固定 0.8 s 注入可被背板。改独立时间 seed、半径/速度/变向相位匹配、随机无事件，事件间隔 >2 s。禁用依赖被试 yaw 的主实验触发，记录是否被步调器下一帧追赶抵消|
|鼠标率×FPS 拍频，**主要测输入**|125/500/1000/4000/8000 Hz 对 240/300/500/540 FPS；相位漂移改变每帧包数和最新包龄。理想周期流的低频折叠 `min_k abs(f_mouse−k f_frame)`，1000 对 300/540 为 100/80 Hz，500 FPS 为整比负控|包数直方图、`cut−lastPacket`、角步长去趋势 PSD、像面残差、ABX。理想平均等待 1000→8000 仅省 0.4375 ms，30°/s 约 0.013°，可能远小于手噪|先恒速机械扫或可控时间注入，再真人；定 DPI/厘米灵敏度、CPU 余量、相同物理路径、总 counts 与平滑策略，监控 DPC 和队列丢包；虚拟降采样不称硬件换档。若无频谱峰和设备参考，不宣传 VRR 差异|
|Aim Trainer，**基准优先**|完成同一任务规范的简单 RT、点射、横移反键急停、ADAD；独立练习可反馈，盲测入口只换一个显示因素|RT/TTK 分布、首发率、停准率、Recovery、RMS、速度-准确率曲线和日间重测 ICC；先关注 5 ms/3 pp 或配对 `d_z=0.3`，不合成玄学总分|正式前 2 个熟悉块、固定时间和姿势、每 5–8 min 强制休息、跨日平衡；跟踪疲劳量表、块序斜率和无操作。若重测误差大于预期差，作为练习而非 VRR 证据|

**灰阶是可测的光，不是 shader 常数**。`src/render/Dx12Context.cpp:154`、`src/render/ShootingRangeScene.cpp:344,365,844` 是 `DXGI_FORMAT_R8G8B8A8_UNORM`，不是 `_SRGB`；`shaders/RangeScene.hlsl:165-185` 将调暗和照明后的数值直接写出，没有线性→sRGB 编码。把 `0.02/0.05/0.10` 当码值直写，在理想 γ=2.2、未量化、黑位为零时，`100·c^2.2` 仅 **0.0183% / 0.1373% / 0.6310%**。不是预期的亮度。

- 定义 `L=(Y−Y黑)/(Y白−Y黑)`，同一位置、同一面积/平均画面亮度下测 Y。独立 SDR 中性灰校准场输出 `RGB=(c,c,c), A=1`，绕过光照、贴图、调暗、混合与 HUD，边缘之外读取 8-bit 码。标准 sRGB OETF 为 `c=12.92L`（`0≤L≤0.0031308`），否则 `c=1.055·L^(1/2.4)−0.055`（至 L=1）；UNORM 量化 `floor(255c+0.5)`。**精算** 2%→0.151704→39，5%→0.247801→63，10%→0.349190→89；不是把近似数 0.155/0.249 当金样。仅编码一次，不能给既有场景再套全局 gamma。
- 真实面板未必是标准 sRGB。关闭 HDR/自动亮度、固定色彩管理、背光和输出范围，实测黑白和灰阶阶梯，以亮度计或校准线性光电管复核各档 Y，必要时反查单调 LUT 选最近码；记录目标 L、码值、实得 L、误差、仪器不确定度、PWM 与采样带宽。建议静态误差 ≤0.2 个亮度百分点再进入动态对比；扫频时冻结码值，不能动态补偿掉闪烁。无实测时只能称“39/63/89 码值演示”。

**优先实验**：先做整比负控/非整比和抖动、其次做 GPU 队列与输入到光，最后做 ADAD×Hitch。低端闪烁必须有光学合作者；1 kHz vs 8 kHz 纯真人投票、540 Hz 下两种相近高 FPS 的简单 RT，很可能主要测疲劳。实验室无证据时允许“未分辨”，不把它写成“两者相同”。

### 3.6 盲法和统计协议（跨所有科目）

1. **冻结试次**。进入前定义主要终点、方向/双侧、最小差、样本量、排除规则和停止点。被动 A/B/X 用同内容时间轴，仅允许已支持的非队列设置在等长遮罩期间切换；队列档位按独立进程跨会话配平，不做同链热切 ABX；主动不复用可背板的确切事件表，采用匹配轨迹族、拉丁方跨人反平衡。`src/core/BlindTestController.cpp:187-249` 现在独立抛币不保证平衡，catch 总是 test/test；改为**隐藏变长块**：对非 catch 题数 n，随机从可行的 8/9/10 题块中选，余下 1–7 题并入末块，n<8 仅练习。块内对 AB/BA 与 X=A/B 两个边际分别平衡（差 ≤1，奇数多出的方向随机），独立洗牌，不规定最后一道的固定身份，约 20% 相同对照在 test/test、ref/ref 间平衡，偏序单列，区别于无靶 catch。24/30 轮（`src/app/MotionExperiment.cpp:315-330`）是探索块，不是功效保证。 将 catch 随机穿插，不对被试或现场操作者披露块长、块边界、剩余配额、逐题正误；休息、倒计时、题号和 UI 不随块重置。检验前审查末题与其他题正确率、序列依赖；怀疑记牌则报告敏感性并降级证据，不能靠置换检验修复设计泄露。
2. **遮蔽**。独立条件表由程序生成并封存，操作者和被试只见匿名 session/题号，隐藏帧率/日志、条件名、实时评分、导出文件名线索和驱动提示，固定遮罩 2.5 s、倒计时 3 s（窥视任务另加随机前摇）；若有一档重配更久，两档统一加长，不就绪则作废。掩盖风扇差异、不用有节拍的音效。正式结束锁定数据再揭盲。视觉撕裂本身是待测信号，不可能承诺受试者猜不到条件。无法隐藏的换屏/管理员操作如实标单盲。中途退出、晚帧、设备错误保留原因，禁止悄悄挑样重跑。
3. **区分题型**。2AFC 偏好报选择测试条件比例及置信区间；若题面指定客观正确项另报正确率。ABX 仅统计非 catch 的 X 匹配正确率，随机基线 0.5，仅独立 Bernoulli 猜测前提成立时用精确二项检验和 Clopper–Pearson 区间；受约束排程若回答相关或依赖余量，不再宣称二项推断精确，给描述统计及人/块配对区间。只有合适的等方差独立 2AFC 辨别模型才给 `d′=√2 Φ⁻¹((k+.5)/(n+1))`；不套到偏好或 ABX。catch 报 B 选择率、评分差、答题时长，样本太少不下作弊结论。
4. **人是统计单元**。每人每条件先按预注册指标汇总（如有效 RT 中位、On-Head%、P95），作 `Δ_i=test−ref`，列方向、人数、有效试次数与缺失。差值近正态用配对 t、`t=meanΔ·√n/sΔ`、Cohen `d_z=meanΔ/sΔ`、均差 t 区间；重尾但差对称用 Wilcoxon 符号秩，声明零差剔除、并列均秩及精确/近似法，给配对中位差及 `r=Z/√n_nonzero`（精确小样本可报配对秩二列相关）。严重不对称时仅作描述并报告分层区间；首版比例列分子/分母和每人差，TTK 保留删失标志、固定时限累计命中率，不能仅算命中者的分位数。不要把每帧、每包或同一人的几百发当几百位受试者。
5. **精度**。以人→块分层 bootstrap 10,000 次给分位差和效应量 95% CI，种子随报告导出；单人仅作块级描述，二级终点 Holm 校正，保留顺序/组别交互和异常值敏感性。每格 <100 次有效事件 P95 标“探索”，少于 20 次不报尾部。双侧 α=.05、功效 .8、`d_z=.3` 的正态近似 `n≈((1.96+.84)/.3)²≈88` 对，按脱落与重复相关再算；先做 8–12 人重测估方差，样本不足只给估计与区间。效果未显著不代表等效，首版不声称等效。

**M6.7 分析边界**：`tools/analyze_paired.py` v1 只做配对 t、Wilcoxon 符号秩、精确二项/Clopper–Pearson、Holm、分层 bootstrap CI，附上述描述量和效应量。成对重抽整块，不打散 A/B；组数不足、全零或零方差列 NA 和原因。符号检验、McNemar、混合 logistic、生存分析及以预设 ±SESOI 为界的 TOST 归二期，按数据结构和研究问题再开。无 NumPy/SciPy 时保留应用描述性导出与标准库金样格式检查；推断测试明确 SKIP，不报告推断通过，独立依赖齐全的 CI 才能签收。

## 第 4 章　支柱三：工作台、状态所有权和操作安全

### 4.1 拆掉单体但不打碎状态

`src/ui/DebugConsoleUI.cpp` 共 1,535 行；`include/vrr/ui/DebugConsoleUI.hpp:10-28,73-82,119-199` 混合渲染类型、可写设置、瞬时反馈和动作位，`include/vrr/app/MotionExperiment.hpp:15-25` 直接接受 UI 状态。若只分文件而保留跨页可写引用，逻辑仍是单体。按以下映射迁移，M6.3a 只搬已有函数（1097–1118 顶栏暂留原文件），公开接口、动作、布局、热键和像素输出不变；M6.3b 才加新页、路由、`IFileDialog` 和适配器，逐个去掉 `ConsoleActions` 的互斥布尔组合。

|原实现行|目标文件（新增，除保留项）|职责边界|
|---|---|---|
|29–137，138–355|`src/ui/ConsoleTheme.cpp`、`src/ui/ConsoleWidgets.hpp`、`src/ui/ConsoleWidgets.cpp`|字体回退、主题、卡片、数值编辑草稿、图表、可访问配色；模板留头文件，不读实验全局|
|356–486、624–665、735–803|`src/ui/WavePanel.cpp`|来源、原样/映射、波动范围、步调与卡顿、帧监控；从当前混合控件抽出显示状态|
|487–623、868–914|`src/ui/MotionPanel.cpp`、`src/ui/ScorePanel.cpp`|镜头/靶/投影与录谱设备、路径、同步质量分离；共用灵敏度控件，不存第二份 DPI|
|666–734、804–867|`src/ui/LatencyPanel.cpp`、`src/ui/MeasurementPanel.cpp`|队列门控、SDK 与波形分栏；测光、负载、抓取状态和证据标签|
|915–1096、1119–1174、1175–1220|`src/ui/BlindWizard.cpp`、`src/ui/VotePanel.cpp`、`src/ui/HudOverlay.cpp`|向导与资格、纯匿名作答、只读 HUD；投票层拿不到 TrialSpec 真值|
|1097–1118 和新入口|`src/ui/WorkbenchPanel.cpp`、`src/ui/PracticePanel.cpp`、`src/ui/ReviewPanel.cpp`|顶栏、任务卡、练习和结果复盘；只发事件，不直接切链或写盘|
|1221–1535|保留 `src/ui/DebugConsoleUI.cpp`、`include/vrr/ui/DebugConsoleUI.hpp`；新增 `src/ui/ConsolePanels.hpp`|仅 ImGui context、DX12 描述符/后端生命周期、模式路由、消息桥和帧边界；子页函数声明集中，禁止子页互相 include|

**依赖图**：`core（数值与冻结计划，无 Windows/ImGui） ← contracts（只含值类型） ← ui、app`；`render ← app`，仅 UI 后端 `.cpp` 需要 DX12，视图逻辑不依赖 `InteractiveLab`。`include/vrr/app/LabContracts.hpp` 为无窗口的 contracts 层；`include/vrr/ui/ConsoleView.hpp` 只有只读投影和显示草稿。`include/vrr/app/InteractiveLab.hpp:107-130` 继续组合服务，`MotionExperiment` 只接受计划、截止和输入，返回快照；`BlindTestController` 管试次状态，`SessionController` 管互斥和回滚，严禁双份阶段时钟。 `SessionController`、`InputRouter` 与其 contracts 的间接依赖也不得碰 UI/DX12。既有 `MotionExperiment.cpp` 属 Windows 测试目标，测试不链接渲染或 ImGui；旧 UI 类型转换集中在 `InteractiveLab.cpp`。

```cpp
struct WorkbenchView { SessionSummary session; DisplayEvidence display;
    InputHealth input; std::span<const PlotPoint> decimated; }; // 仅本帧有效
struct SubjectView { PublicPhase phase; int ordinal; double remaining; bool crosshair; };
using LabCommand = std::variant<ApplyPreset,EditSetting,StartSession,CancelSession,
                                CastVote,ChooseFile,SaveReport,ToggleConsole>;
void DrawWave(const WorkbenchView&, WaveDraft&, CommandSink&);
Transition Reduce(const SessionState&, const LabCommand&);
```

- 应用拥有一个可编辑 `LabConfig`，Apply 生成不可变 `SessionPlan` 与备份；每帧先读取输入/路由再统一提交命令，冲突优先级 `退出请求/安全取消 > 失焦 > 作答 > 开始 > 编辑`。计划版本变则重建一次轨迹/步调。UI 只有焦点、草稿、当前页和轻量快照；`SubjectView` 不含 `testLabel`、seed、计数真值或评分。拒绝不合法动作并返回可见原因。异步完成带 sessionId，旧结果不得污染新试次。
- `src/app/InteractiveLab.cpp:724-818` 已有 jthread/future 抓取。后台只收不可变副本、产出结果队列，UI 线程唯一调用 ImGui/命令队列；QPC 输入 SPSC 独立，后台停止可取消、退出前 join。绘图固定环形缓存，长序列按像素列保 min/max，HUD 数字 10 Hz 更新、准星随帧；投票/遮罩不启动抓取线程。热路径禁止文件对话框、同步导出、长谱拟合或每帧复制整个向量。

### 4.2 从任务入口到复盘

1. **首页**上栏只放输出、目标/实得新内容 FPS、显示证据、输入质量和报告位置；卡片为“看节拍”“跟枪与回放”“练习与基准”“盲测比较”“光电与负载”“查看结果”。高级抽屉保留原五页能力，不在首次进入时强制学习分位映射。预设一次点击应用并显示变更差异、可撤销；另按开始，绝不因选预设覆盖录谱或开始正式计分。
2. **可重现预设**：`Cadence300`=540 请求/300 Perfect、近靶拟人锁、VRR 请求；`ScoreCompare`=选择 v2 后三轨重叠；`Queue35`=3.5 ms 校准、按固定迭代数列出分进程浅/深队列×SDK 三档，不在页内热切；`PeekRT`=随机侧+简单 RT 分块；`Reactive`=ADAD 练习；`DarkSweep` 需亮度传感器确认。预设含版本、期望硬件、主指标、禁止项和失败提示。若当前输出不是 540，保留实际值、重算整比负控并询问应用，不能静默套 540。`src/app/InteractiveLab.cpp:400-416` 的 `preset==4` 改为能力需求位。
3. **练习与基准**不经盲测强制投票：任务→3 s 熟悉→自由练习/限时基准→复盘。练习微 HUD 放右下，峰值误差、方向条、On-Head、上次 RT/恢复与剩余时间；无数据用“—”，非仅颜色区分。基准只留中性准星与统一倒计时。**双盲向导**：提问类型→条件/平衡→输入/光学预检→练习→锁定→遮罩/倒计时/播放 A/B[/X]→中性作答→休息→锁定结果后揭盲。`src/app/MotionExperiment.cpp:730-754` 当前追头实时分和上段数据、`src/app/InteractiveLab.cpp:514-516` 的准星高亮在正式模式都关闭。计分与可见反馈隔离，光斑模式禁止叠 HUD 到传感区域。
4. **复盘**用共享时间轴联动帧间隔/输入包龄/角误差/靶和镜头/事件线，切换画面时间或世界时间；右侧 ECDF、P50/P90/P95、CI、有效数/总数和未命中标记；能点一次转向看前后 500 ms。导出 `session.json`（schema/版本/证据/盲法/排除/时钟）、`trials.csv`、`events.csv`、`frames.csv`、`.vrrscore`；以匿名 session/trial/segment/epoch/contentId 关联，列名带 `_ns/_ms/_deg/_pct`，CSV 引号转义、区域无关小数，缺失 null/空而非 0。正式中仅内存缓冲或匿名安全暂存，结束后按策略解锁条件表，导出前不收集设备序列号、姓名或绝对个人目录。保存失败保留内存和重试入口。

### 4.3 Esc、焦点和快捷键契约

`src/app/Win32Window.cpp:149-180` 在 **163** 行用 `!handled` 直接 quit；`src/ui/DebugConsoleUI.cpp:241-269,1099,1349-1368` 已消费部分编辑、弹窗和 Vote 的 Esc，并非仅数字。当前 `src/app/InteractiveLab.cpp:529-584` 又处理 F1/Tab 等。改为窗口只产生按下边沿和 CloseRequested；`InputRouter` 对每个 seq 最多分派一次，松开后再允许触发，同帧不向 ImGui 和相机双投递。 主窗 `WM_KEYDOWN/UP` 只供 UI 与安全导航，绝不写实验时钟；输入源只在有效任务上下文接受 RAWKEYBOARD 的运动键，快捷键组合不产生位移。

|输入|空闲/练习|正式试次及限制|
|---|---|---|
|Esc|有活动任务先安全取消；无任务时顶层弹窗/编辑回滚并关闭；否则切换工作台|Mask/Countdown/Play/AwaitResponse 都能取消，不自动投票、不退出。取消后释放鼠标、恢复配置、标 aborted，不生成完成结论；未存谱保留草稿，二次确认才丢弃|
|F1 / Tab|显示/隐藏，Tab 在文本、焦点导航或弹层内只导航|正式禁用；不允许 F1 越过录制锁|
|L / K / Space|切锁靶 / 开关一次定位 / 回放或重启选中动作；拟人或完美由镜头选择器决定|正式屏蔽；编辑、对话框不触发|
|左键 / WASD|UI 优先；否则射击/自由移动。测光模式左键只触发光斑|仅允许任务需要的按钮和轴；Vote 仅点击选项、确认后提交一次|
|F / 1、2|测光闪白 / 亮暗切换，保留冷却|正式全部禁用，避免改变光学条件|
|Ctrl+O / Ctrl+S|乐谱选择/保存，显示绝对路径与覆盖确认|录制或测试中禁用；Ctrl+S 不同时后移|
|Alt+F4 / 菜单退出|显式请求关闭，有未保存内容时确认|先安全中止、停止采集、等待后台与 GPU，再退出；系统强制关闭走清理路径|

**M6.3b Esc 防误退矩阵**（从上到下首个匹配即消费，窗口层 `quitRequested_` 对所有行均保持 false）：

|前态|一次 Esc 的唯一结果|不得发生|
|---|---|---|
|系统选框 / 丢弃确认|取消选框 / 保留草稿，回原页|改路径、二次路由|
|Mask、Countdown、Play、AwaitResponse|取消 session，锁结果、恢复原配置与光标|跳题、自动选票、揭盲|
|练习、基准、抓取、录制、播放|停止当前操作，保留未存结果，回工作台|关闭程序、覆盖原谱|
|空闲编辑 / 普通 popup|回滚编辑或仅关闭栈顶|同时翻转工作台|
|空闲且无上述状态|只切换工作台显隐|退出|
|同次长按的重复消息|忽略至 key-up|连续执行第二级动作|

- 取消优先于普通弹层；活动测试不允许打开文件框。若已有“丢弃草稿？”确认框则 Esc 选**保留**，不重复中止。失焦清按键和鼠标积压、暂停练习；正式标无效并回中性遮罩，需明确恢复/重排，不能后台继续计时。保留 `src/ui/DebugConsoleUI.cpp:1350-1359` 被动层释放 capture 的处理。文件框仅空闲时以主窗为 owner 调 `IFileDialog`，取消不改路径或当前谱。
- 音频默认不做。若练习无视觉提示确有需求，仅在练习前后用系统 WASAPI 共享、事件驱动、预生成短音（约 30 ms，淡入淡出防爆音），独立线程可停，设备丢失静默退化；不用阻塞 `Beep()`、不把播放提交当声学时刻。不进入 RT、ABX、OSLTT 或基准，免得测出听觉预警。
- HCI 验收：从首页应用预设到进入练习 ≤2 次操作；1080p 的 100/125/150% DPI 与 4:3 下检查控件、焦点顺序、中文缺字和遮挡；Esc 矩阵零误退，取消后一帧内停止计分；正式截图不得出现可辨条件、成绩或 debug 标识；HUD 开/关同负载 CPU P95 增量目标 ≤0.10 ms。

## 第 5 章　M6.1–M6.7 实施路线（面向 `gpt-6.2-sol --thinking low`）

### 5.0 交付和验证协议

**第一批只解决用户点名的两项**：M6.1 同一轨迹上的拟人锁，M6.2 同一轨迹上的逐包同步谱与稳定路径。第一个能对照真人和合成镜头的版本不等 UI 大改。M6.3a 等价搬迁后，M6.3b 才建立安全工作台（七个编号、八个独立验收点）。其后分成机器线 M6.4→6.5 和任务线 M6.6→6.7；6.6 不依赖深队列，6.7 的条件如缺实证只启用软件对照。每个里程碑是一次可发布、可关闭的纵向切片，单独合并后必须可编译，不能留调用下一阶段空符号的桩。红灯项内部按下列契约分小提交并复审，不把整章一次交给 low 自由改写。

下文按仓库相对路径列**新增/修改**，花括号为逐项展开，例如 `src/core/{Trajectory,HumanLock}.cpp` 是两个文件。每批的 `CMakeLists.txt` 负责把新增实现挂到 `vrr_core`、`vrr_render`、应用或 `vrr_tests`，用 `CMakeLists.txt:58-97` 注册具名 suite，Win32 依赖不泄漏到 core-only。`tests/test_main.cpp:8-36` 零匹配会退出 2，不接受跳过冒充通过。行数是含测试的改动量级，不是工期保证。

**下列 PowerShell 命令只供后续获准写入和实施后运行，本次未执行**。每批在仓库根执行本公共块再执行该节 `Gate` 行；现有参数依据 `README.md:13-61`、`src/app/main.cpp:128-193,642-666`。新增 suite、PNG 名和明确标“新增”的参数由对应批次实现，不声称 HEAD 支持。固定同一 VS/SDK、字体、分辨率与依赖提交，缓存 FetchContent；无 GPU 环境只报纯测试结果，不签 DX12 通过。

```powershell
$ErrorActionPreference = 'Stop'
$exe = '.\build\Release\FPSVRRTestbed.exe'
function CheckExit { if ($LASTEXITCODE -ne 0) { throw "exit $LASTEXITCODE" } }
cmake -S . -B build -G 'Visual Studio 18 2026' -A x64; CheckExit
cmake --build build --config Release -j 8; CheckExit
ctest --test-dir build -C Release --output-on-failure --no-tests=error; CheckExit
function Gate([string]$id,[string]$suite,[string]$png) {
  ctest --test-dir build -C Release -R "^($suite)$" --output-on-failure --no-tests=error; CheckExit
  & $exe --headless --self-test --low-latency off --trigger-flash-interval-ms 250; CheckExit
  $dir = ".\build\shots-$id-$(Get-Date -Format yyyyMMddHHmmssfff)"
  & $exe --headless --capture-screenshots $dir; CheckExit
  foreach ($name in $png.Split(',')) {
    if ((Get-Item (Join-Path $dir $name)).Length -lt 1000) { throw "bad PNG: $name" }
  }
}
function TestNoSdk {
  cmake -S . -B build-nosdk -G 'Visual Studio 18 2026' -A x64 -DVRR_ENABLE_REFLEX=OFF -DVRR_ENABLE_ANTILAG2=OFF; CheckExit
  cmake --build build-nosdk --config Release -j 8; CheckExit
  & .\build-nosdk\Release\vrr_tests.exe; CheckExit
  ctest --test-dir build-nosdk -C Release --output-on-failure --no-tests=error; CheckExit
}
```

**所有里程碑的不变量**：原 9 套与历次新增套全绿，保留 v1 和原 16 个截图入口，`src/app/Win32Window.cpp:29-44` 隐藏窗不得 `ShowWindow`、抢焦点、注册真实输入或弹对话框。`src/app/main.cpp:384-449` 原自测 30 次 4 ms dispatch 均值绝对误差 <0.10 ms、120 帧 smoke、支持后端时成对 marker 和光斑；硬件校准漂移须单报，不放宽条件。图像须解码、核对尺寸/场景/关键 ROI，不能只看文件大小：固定输入和 epoch，同构建重复图中靶心 ≤1 px 偏移、纯黑 mask 无前帧残影、投票不泄露标签；变更 UI 有意差异须留审查记录。禁用两 SDK 的独立配置至少在 M6.2、6.4、6.7 各运行 `TestNoSdk`（构建、完整 vrr_tests 和全部 CTest，不只编译）。隐藏窗只验渲染、计数和路由；显示扫描、实体鼠标、视觉阈值、真人效果分别按第 2/3 章另签，不在自动化中启动可见应用。

#### 5.0.1 CLI 契约（随各批在 `src/app/main.cpp` 的 `Options/ParseArgs` 与 `README.md` 同步实现）

这是未来改动清单，以下每个引入参数的里程碑的**修改文件**均另含 `README.md`。现 `src/app/main.cpp:88-93,105-208,641-655` 的未知 sync 会静默回落 VRR。改为先解析全量选项再做组合校验，顺序无关；`--sync-mode` 仅 `vrr/vsync_off/tearing/vsync_on/fastsync`。新开关名与枚举区分大小写，值为独立 argv，整数字面量仅 ASCII 十进制数字（不得含符号、浮点、空格或尾缀，检查溢出）。重复、未知、缺值、越界及互斥错误一律 stderr 指明参数、**建窗前退出 2**；路径不可写、硬件不支持、校准或执行失败为运行错误 1，不静默降档。原 `--headless` 必须配限时/自检/截图；三种任务互斥。新增参数失败用 `--headless --run-seconds 1` 加非法值作进程负测，断言 2 且零窗口/零输出文件。

|引入|参数、默认值|约束与负例|
|---|---|---|
|M6.1|`--human-lock` 无值，默认关；`--motion-seed <u64>` 0…18446744073709551615，默认 §3.4.2 演示 seed|仅交互或 timed 被动 `--lock-target near/mid`，seed 要求 human；与 `--flick-target`、自检、截图及主动任务互斥。无 lock、`-1` 或溢出报 2；UI 改到不兼容任务须显式解除锁。|
|M6.2|`--report-dir <绝对目录>`，缺省 §2.7|限非空盘符根绝对路径或完整 UNC 共享路径，拒绝驱动器相对、设备命名空间、`..` 与普通相对目录；只锚定相对输出，不覆盖显式绝对输出或截图目录。|
|M6.4|`--queue-policy legacy/early1/deep2/deep3`，默认 `early1`|分别为 LegacyLate/1、EarlyWait/1、NoExplicitWait/2 或 /3；深档仅 GPU 受限 timed，须正 `--gpu-load-ms` 或固定 N，禁止保活、外部目标 FPS、hitch 注入、截图/自检。诊断 early2 仅另开的开发实验，不是本 CLI 枚举。|
|M6.4|`--gpu-iterations <N>`，缺省不固定；1…4,000,000（`src/render/SyntheticGpuLoad.cpp:23`）|只允许 `--run-seconds`；与显式 `--gpu-load-ms`（含 0）、`--hitch-ms`、`--target-fps`、非 off 保活、自检/截图互斥。依 GPU 工作量而非 `gpuLoadMs>0` 决定禁用外部 pacer。|
|M6.5|`--keepalive off/legacy/budget`，缺省 off|非 off 只允许 tearing 请求的交互或 `--self-test`，必须 `early1`、无合成 GPU 负载、`--low-latency off`；自检自身的 4 ms 校准先单独完成并关闭负载，再开始保活段；禁 timed 和截图。legacy 指旧间隔，不等于旧队列策略。|
|M6.5|`--msaa 1/2/4`，缺省自动按 4→2→1|须同时支持 RGBA8 和 D32；显式请求不得回退，非法 3 报 2，合法但设备不支持报 1。|
|M6.3a/b、6.6、6.7|不增加 CLI|预设与任务走注册表；`--capture-screenshots` 内部 fixture 显式指定配置，不借未知开关。|

### M6.1　统一轨迹 + 拟人不完美锁（第一优先）

- **范围/依赖**：只依赖 M5.7。先交 §2.5、§3.4 的纯函数、旧 sine 对照和 `HumanLockV1`；再串入自由演示、限时渲染及被动 2AFC/ABX 镜头。场景传 CPU 位置，保留原材质、MSAA、六靶兼容布局，先不动队列/输入线程。新增枚举值只追加。盲测派生同题相同镜头种子，导出版本。
- **新增** `include/vrr/core/{Trajectory,HumanLock}.hpp`、`src/core/{Trajectory,HumanLock}.cpp`、`tests/{test_trajectory,test_human_lock}.cpp`。
- **修改** `CMakeLists.txt`、`include/vrr/core/{TargetTracking,BlindTestController}.hpp`、`src/core/BlindTestController.cpp`、`include/vrr/render/ShootingRangeScene.hpp`、`src/render/ShootingRangeScene.cpp`、`shaders/RangeScene.hlsl`、`include/vrr/app/{MotionExperiment,InteractiveLab}.hpp`、`src/app/{MotionExperiment,InteractiveLab,main}.cpp`、`include/vrr/ui/DebugConsoleUI.hpp`、`src/ui/DebugConsoleUI.cpp`、`tests/{test_motion_experiment,test_blind_controller}.cpp`。
- **接口/不变量**：`CompiledTrack Compile(const TrajectorySpec&,std::span<const Segment>,TimeNs); HumanCurve BakeHumanLock(const CompiledTrack&,const HumanParams&,uint64_t,TimeNs); LockSample Sample(const HumanCurve&,TimeNs) noexcept;`。`SceneSample` 同时供 render/LookAt/评分；常量布局同步编译；烘焙仅在播放前完成，Render 不抽 RNG。新增 CLI 依 §5.0.1。`LockSample QueryLock(const LockPlan&,TimeNs elapsed);` 是唯一镜头入口。`src/app/main.cpp:218-230,251-312,555-596,708-714` 的 `RunTimed → FrameRenderer::RecordAndSubmit(lab==nullptr)` 要与交互 `MotionExperiment::Camera` 同调 `QueryLock`，替换 timed 中直接完美锁分支；Plan 含 style/seed/epoch/倍率，按未缩放 elapsed 查询，不能在两层重复乘倍率。仅 `LegacySine` 被动原型允许 `HumanLockV1`；拒绝 ADAD/掩体或主动任务。§2.5 的 36 DWORD SceneCB 布局和 36 B 输入顶点一起落地。
- **验证**：`trajectory` 解析端点、半周期、合法性、旧轨迹偏差 ≤1e−5 m；`human_lock` 仅用 §3.4.2 不变量签收（C¹、有限、越界误差 <0.01°、fallback <10%、跨 FPS/跳帧/逆序同 t 逐位一致），单谱分位只打印参考；校验不支持的 kind 返回显式错误。motion 测 A/B/X 相位；`offsetof`/stride 静态断言与 shader 反射核对。timed 输出 `lockStyle,seed,sampleCount` 与固定 T 的 yaw/pitch 探针，和交互 fixture 比较并确认 Hold 相对完美锁非零，不能只看退出码。新增图固定相同 T 的 Hold/Catch，不靠 Sleep。

```powershell
Gate 'm61' 'trajectory|human_lock|motion_experiment|blind_controller' 'm5_target_lock.png,m61_hold.png,m61_catch.png'
& $exe --headless --run-seconds 3 --lock-target near --human-lock --motion-seed 42; CheckExit
```

- **适配/回滚**：🟡 黄灯，low 实现解析段和固定向量；medium 复核角度解缠、拼接限速及 CPU/VS ABI。约 900–1,400 行。`LockStyle=Perfect` 独立退拟人；旧轨迹适配器保留，着色器/输入布局必须同批撤回。

### M6.2　逐包 QPC + v2 同步录放 + 报告根（第一优先）

- **范围/依赖**：依赖 M6.1 的 `TrajectorySpec/CompiledTrack`，不是另写一个正弦回放器。内部按“编解码/路径 → 假输入分流 → Win32 生产者 → 同步回放”四个可测提交接入；先支持 v1 只读兼容，后切 v2 默认写入。可观测报告率和不确定性必须同屏交付。预留 §2.7 的分段路径/因果枚举并测 codec，M6.6 前遇到未实现的求值器只允许检查元数据，不静默改成正弦回放。
- **新增** `include/vrr/core/{InputTimeline,ScoreV2}.hpp`、`src/core/{InputTimeline,ScoreV2}.cpp`、`include/vrr/app/{RawInputSource,ReportPaths}.hpp`、`src/app/{RawInputSource,ReportPaths}.cpp`、`tests/{test_input_timeline,test_score_v2,test_report_paths,test_raw_input}.cpp`。
- **修改** `CMakeLists.txt`、`include/vrr/core/{InputScore,TelemetryAnalyzer}.hpp`、`src/core/{InputScore,TelemetryAnalyzer}.cpp`、`include/vrr/app/{Win32Window,MotionExperiment,InteractiveLab}.hpp`、`src/app/{Win32Window,MotionExperiment,InteractiveLab,main}.cpp`、`include/vrr/ui/DebugConsoleUI.hpp`、`src/ui/DebugConsoleUI.cpp`、`tests/{test_input_score,test_motion_experiment,test_telemetry}.cpp`。将 ReportPaths 加入 Windows 测试目标，`VRR_REPORT_DIR` 由应用注入，不硬依赖测试宏。 在 `if(VRR_BUILD_APP AND WIN32)` 中 `target_sources(vrr_tests PRIVATE src/app/RawInputSource.cpp src/app/ReportPaths.cpp tests/test_raw_input.cpp tests/test_report_paths.cpp)` 并 `target_link_libraries(vrr_tests PRIVATE user32)`；codec、时间线测试不需要窗口。
- **接口/不变量**：`PacketBatch DrainPrefix(int64_t cut,uint64_t headExclusive); RateEstimate EstimateRate(std::span<const RawPacket>,uint64_t hz); bool LoadScoreDocument(const std::filesystem::path&,ScoreDocument&,std::string&); ReplaySample ReplayAt(const ScoreDocument&,TimeNs,ReplayClock);`。v1 保持原符号规则；v2 按 §2.7 金样，`ReplayClock={EventTime,OriginalCuts}`，只在事件转换处减 dy，PLAN 精确 schema 与摘要、线程安全 CRC、i64 时间和 0-based 水位不可选。单一 `WM_INPUT` 线程同时注册鼠标/RAWKEYBOARD，按 §2.6 隔离缓存行、发布/回收、设备与多边沿规范实现；主泵不提供实验按键。Sleep 后只取一次前缀，不让文件或 UI 阻塞热线程。新增 §5.0.1 `--report-dir`，Score、Telemetry CSV/JSON、盲测与 CLI 报告共用宽路径；三轨截图用内存 fixture 和已有图表，交互复盘留 M6.3b。
- **验证**：空流与首包 seq=0、无新增包保持前缀、同 tick 鼠键、正 dy 向下、墙盒/PLAN 摘要、小端金样、CRC/溢出/损坏块/重复 tick、末包边沿、两次往返、未知必需块、v1 读取、非零 anim0+2×+WASD、同秒不同 cut、多按钮同包、键盘 make/break、模拟主泵停顿 50 ms 不改变注入事件时序、匿名重插、UI 捕获和失焦、8 kHz 60 s 注入零丢失及故意溢出必报警。Windows 路径测试从两个 CWD、中文/空格目录解析到同一路径，CSV/JSON 经中文根写入后读回，禁止覆盖源。截图来自内存 fixture，不依赖私人谱或鼠标；§2.6 实机校准另签。

```powershell
Gate 'm62' 'telemetry|input_score|input_timeline|score_v2|report_paths|raw_input|motion_experiment' 'm62_legacy.png,m62_bound.png,m62_overlay.png'
& $exe --headless --run-seconds 2 --report-dir "$PWD\build\reports"; CheckExit
TestNoSdk
```

- **适配/回滚**：🔴 红灯，medium+ 负责 SPSC、窗口消息生命周期和时钟契约；low 仅实现固定偏移 codec、路径及 fixtures。约 1,400–2,100 行。回滚只能降为 `BufferedLegacy` 演示，明确禁用正式同步录制、急停和拍频结论；保留 v1/v2 读取。

### M6.3a　机械分页（不改行为）

- **范围/依赖**：接 M6.2，严格限 §4.1 原函数平移、内部声明、命名空间和构建注册。`ConsoleState`、`ConsoleActions`、`Build/Render` 接口、默认值、可见文字、按键、ID 栈与调用次序不变；这批不改 Esc，不引入 reducer、工作台新行为或文件框。
- **新增** `src/ui/{ConsoleWidgets,ConsolePanels}.hpp`、`src/ui/{ConsoleTheme,ConsoleWidgets,WavePanel,MotionPanel,ScorePanel,LatencyPanel,MeasurementPanel,BlindWizard,VotePanel,HudOverlay}.cpp`、`tests/test_console_contract.cpp`。模板移入私有头文件，原匿名 namespace 中的跨页 helper 仅在 `vrr::ui::detail` 暴露给私有头。
- **修改** 仅 `CMakeLists.txt`、`src/ui/DebugConsoleUI.cpp`。测试只查现有公开类型/缺省行为，不引入 ImGui 链接。接口示例 `void ScoreTab(ScoreTabState&,ConsoleActions&,float);`；其余逐函数保签名。
- **不变量与验证**：单个 ImGui context、同一帧一次 Begin/End、后端资源寿命、盲测入口、线程与 GPU/输入路径不变。`console_contract` 覆盖动作默认全关、枚举/接口与 tab 顺序快照；同环境、同时间、同输入用 M6.2 末次全部截图逐像素比较，动态遥测以固定 fixture 冻结或单独标明掩码，其他 ROI 差异为零。

```powershell
Gate 'm63a' 'console_contract|motion_experiment|blind_controller' 'm4_console_overview.png,m5_console_score_tab.png,m57_blind_headtrack_hud.png'
```

- **适配/回滚**：🟢 绿灯，low 逐页机械搬迁，约 1,200–1,500 行移动、≤150 行声明/测试；一页一提交，截图异常只撤该页及注册项，未验等价不进入 b。

### M6.3b　工作台外壳、路由与安全取消

- **范围/依赖**：只在 M6.3a 等价通过后按 §4.1 加应用层适配器与 `Reduce`。交付任务卡、拟人/完美/真实三轨复盘、文件框和独立已有追头练习；M6.6 前未注册的卡片不显示。先保护用户数据和盲测状态，再做排版，不改引擎数值。
- **新增** `include/vrr/app/{LabContracts,SessionController,InputRouter}.hpp`、`src/app/{SessionController,InputRouter}.cpp`、`include/vrr/ui/ConsoleView.hpp`、`src/ui/{WorkbenchPanel,PracticePanel,ReviewPanel}.cpp`、`tests/{test_session_controller,test_input_router}.cpp`。
- **修改** `CMakeLists.txt`（原生对话框按需链接 ole32/shell32/uuid）、`include/vrr/ui/DebugConsoleUI.hpp`、`src/ui/{ConsolePanels,ConsoleWidgets}.hpp`、`src/ui/{DebugConsoleUI,ConsoleWidgets,WavePanel,MotionPanel,ScorePanel,LatencyPanel,MeasurementPanel,BlindWizard,VotePanel,HudOverlay}.cpp`、`include/vrr/app/{Win32Window,InteractiveLab,MotionExperiment,ReportPaths}.hpp`、`src/app/{Win32Window,InteractiveLab,MotionExperiment,ReportPaths,main}.cpp`、`tests/{test_motion_experiment,test_console_contract}.cpp`。
- **接口/不变量**：`RouteResult RouteKey(const KeyEdge&,const InputContext&); Transition Reduce(const SessionState&,const LabCommand&); SubjectView MakeSubjectView(const SessionState&);`。Esc 不再触发 quit，投票中断仍能恢复配置；UI 只能发命令，DX12 后端单实例，旧 screenshot tab 通过 router 映射。禁止 ImGui 依赖进 core 或后台，状态切换无悬空 span。 `CMakeLists.txt:70-71,90-93` 已将 `MotionExperiment.cpp` 直接编入 `vrr_tests`，没有 `vrr_imgui` / `vrr_render` 链接。同步在 Windows 应用测试分支加 `target_sources(vrr_tests PRIVATE src/app/SessionController.cpp src/app/InputRouter.cpp tests/test_session_controller.cpp tests/test_input_router.cpp)`，应用也编入两实现。两模块及 LabContracts 禁直接/传递 include UI、ImGui、render、DX12 头；原生 `IFileDialog` COM 实现在应用侧 `InteractiveLab.cpp`，不放到参与测试链接的纯路径服务。
- **验证**：把 §4.3 Esc 矩阵做成参数化测试：枚举阶段×编辑×弹窗×长按 Esc/失焦/WM_CLOSE；触发顺序、一次提交和 sessionId 过期结果；对旧 16 图逐页审阅，另验取消后光标和空闲状态，盲测画面无条件文字和计分，截图不弹系统文件框。

```powershell
Gate 'm63b' 'console_contract|session_controller|input_router|motion_experiment' 'm63_home.png,m63_review.png,m63_cancel.png,m57_blind_headtrack_hud.png'
```

- **适配/回滚**：🟡 黄灯，medium 审路由、状态机、COM 与退出；约 700–1,100 行新逻辑。工作台布局和文件选择各自可回旧入口，保留 Esc 安全策略、失焦作废和 v2 路径。

### M6.4　帧准入、队列证据与 SDK 对照

- **范围/依赖**：使用 M6.3b 面板和 M6.2 输入截止。只做 §2.1–2.2 的队列策略、观测、SDK 试验入口与 §2.4 的诊断，不同时优化 GPU 场景或修改保活定时。先接 `LegacyLate` trace 建立基线，再分进程验证早等待和深档；正式从建链到销毁固定 Gate 与 n，绝不在遮罩里只改 Set 值。运行中重配若不实现完整重建，一律要求重启。
- **新增** `include/vrr/core/{QueuePolicy,FrameTrace}.hpp`、`src/core/{QueuePolicy,FrameTrace}.cpp`、`tests/{test_queue_policy,test_frame_trace}.cpp`。
- **修改** `CMakeLists.txt`、`include/vrr/render/{Dx12Context,SyntheticGpuLoad}.hpp`、`src/render/{Dx12Context,SyntheticGpuLoad}.cpp`、`include/vrr/core/{TelemetryAnalyzer,CapFrameXImporter}.hpp`、`src/core/{TelemetryAnalyzer,CapFrameXImporter}.cpp`、`include/vrr/app/{LabContracts,InteractiveLab}.hpp`、`src/app/{InteractiveLab,main}.cpp`、`include/vrr/ui/ConsoleView.hpp`、`src/ui/LatencyPanel.cpp`、`tests/{test_low_latency,test_telemetry,test_stats_and_importer}.cpp`。复用厂商接口，不改 SDK 内部睡眠算法。
- **接口/不变量**：`bool CreateChain(const QueuePolicy&,LUID,std::string&); FrameResult ExecutePresentTransaction(FrameKind,const FrameWork&); LoadTicket ReserveLoadSlot(uint64_t loadSerial); void SetFixedIterations(uint32_t n);`。§2.2 单一准入事务，不导出 waitable 令牌；分离 `loadRingSlot` 和 `backbufferIndex`，以完成 fence 与代际保护前者。按 `AdapterLuid` 精确重选、无匹配中断。按 §5.0.1 校验 `--queue-policy` 和 `--gpu-iterations`；固定 N 绕过毫秒校准和外部步调，不能被 UI 重设。`src/latency/NvidiaReflexBackend.cpp:166-201` 可能延迟发送 Input 标记到 SimulationStart，CPU cut 单独记；不改帧号单调性。保活禁入深档，正式不显示 telemetry。
- **证据**：在 `src/render/Dx12Context.cpp:552-559` 把误导注释改为“零同步间隔、未请求 tearing，不实现 Mailbox/原生 Fast Sync”。普通/重复两处 Present 统一记录调用前实参、返回 HRESULT，采集器保留 PM `SyncInterval`，按 §2.4 将逐次并排记录和 `sync_intervals` 汇总同时写出。`WriteLatencyReport` 新增 `gpu_iterations`（实际 dispatch N）、策略读回、LUID、计数和分环字段，经 §2.7 路径导出。
- **验证**：假时钟及伪等待模拟 APC、超时、热切拒绝、重建代际、双同型 GPU、保活跳 buffer、负载环未完成回卷、重复领槽、错误 HRESULT、后台不支持、compute/readback 无双等；marker 违规=0。伪造 app interval=1 与 PM=0、缺行和 HRESULT 失败测试；两套 SDK 全关构建后必须跑完整 `vrr_tests`。用诊断 JSON 对比四档实际 policy、计数、帧槽代际，截图显示请求/实得差异（深档图用标记为模拟的 View fixture，不在截图进程切 Gate）。之后按 §2.2 做独立物理验收，不能以“差足够大”代替。 下例只校准一次取得 N，四个新进程共用；另按相同 N 交叉跑 Off/On/Boost 并记录实际 GPU 时长。

```powershell
Gate 'm64' 'queue_policy|frame_trace|low_latency|telemetry' 'm64_early.png,m64_deep.png,m4_osltt_flash.png'
TestNoSdk
& $exe --headless --run-seconds 3 --gpu-load-ms 3.5 --low-latency off --queue-policy early1 --capture-latency-report .\build\m64-cal.json; CheckExit
$n = [int](Get-Content .\build\m64-cal.json -Raw -Encoding UTF8 | ConvertFrom-Json).gpu_iterations
if ($n -lt 1 -or $n -gt 4000000) { throw 'invalid calibration' }
foreach ($p in 'legacy','early1','deep2','deep3') {
  & $exe --headless --run-seconds 3 --gpu-iterations $n --low-latency off --queue-policy $p --capture-latency-report ".\build\m64-$p.json"; CheckExit
  $r = Get-Content ".\build\m64-$p.json" -Raw -Encoding UTF8 | ConvertFrom-Json
  if ($r.gpu_iterations -ne $n -or $r.queue_policy -ne $p) { throw 'mismatched run' }
}
```

- **适配/回滚**：🔴 红灯，medium+；风险为 waitable 令牌、Present 阻塞、fence 死锁、标记语义跨版本失真。约 750–1,200 行。关闭进程，下一次启动回 `legacy`；trace 保留只读计数，采样定义版本分栏。

### M6.5　缓存节流与场景成本治理

- **范围/依赖**：依赖 M6.4 slot/token 和分段计时，复用 M6.1 变换。按“死资源/VB → 可见集合 → 干员独立背剔 PSO → MSAA → 定频调度”分别量 A/B；一项变差即可撤该项。只交付 §2.3–2.5 的预算路径，不实现自制 Mailbox 或多队列。
- **新增** `include/vrr/core/RepeatSchedule.hpp`、`src/core/RepeatSchedule.cpp`、`tests/{test_repeat_schedule,test_scene_policy}.cpp`。
- **修改** `CMakeLists.txt`、`include/vrr/core/{FramePacer,Trajectory,FrameTrace}.hpp`、`src/core/{FramePacer,Trajectory,FrameTrace}.cpp`、`include/vrr/render/{Dx12Context,ShootingRangeScene}.hpp`、`src/render/{Dx12Context,ShootingRangeScene}.cpp`、`include/vrr/app/{InteractiveLab,LabContracts}.hpp`、`src/app/{InteractiveLab,main}.cpp`、`src/ui/{LatencyPanel,MeasurementPanel}.cpp`、`tests/{test_frame_pacer,test_frame_trace}.cpp`。
- **接口/不变量**：`RepeatDecision PlanRepeat(const RepeatBudget&,TimeNs now,TimeNs nextCut); RepeatResult TryPresentCached(TimeNs deadline); VisibilityMask VisibleTargets(const ScenePlan&);`。调度器只交候选截止，不传已消费的 waitable。§2.3 单线程事务内先核验余量、缓存、index 和 fence，再 `Wait(0)`；未获准直接跳过，成功就提交一次，不能改派给真实帧。mask 失效、光斑仅由真实帧更新；保活不消费输入、不推进盲测/负载环、无伪 marker。失败也保护已提交命令。`--keepalive`、`--msaa` 按 §5.0.1。1× 走 §2.5 直画，`PRESENT → RENDER_TARGET`，overlay/UI 结束后才走现有提交/缓存/回读状态机，禁止 Resolve。
- **独立 PSO 子项**：`CreateAgentPso(..., D3D12_CULL_MODE_BACK)` 分 CT/T 先验绕序，再做 NONE/BACK 配对捕获和单 pass 时间戳，走廊/门板保持 NONE。两资产各自过 §2.5 的像素与性能门槛才启用，否则单独保留 NONE，不把删远靶的收益算作背剔。
- **验证**：`repeat_schedule` 注入时钟，240/300、5 ms 抖动、近截止、长卡、无缓存、Wait 超时、黑场与模式切换分别验证；统计 `gap > 1/H` 占比、P99 gap、最大值和错过原因。`scene_policy` 测 CT/T、1×/4×、横移门缝与回读。§2.5 实测成本和 §2.4 真实锁定另签。
- **改 `RunSelfTest`**（`src/app/main.cpp:409-432`）：先保留原 30+120 帧检查，记录计数基线。删掉通用“无间隔连调 3 次就必须成功”。`off` 断言零重复；`legacy` 单测旧通路；`budget` 先用假计时/假准入（540 Hz、无裕量、全成功）喂 1 s 内 240 或 300 个完整内容间隔，检查各 480 或 300 次插入；注入 guard/忙槽断言跳过且无双 wait。再用隐藏 DX12 后端、空输入和单调实钟，先真实帧建缓存，再按 240 FPS 运行 120 个间隔，实际走调度回调并重取统计。已支持 tearing 且窗口可提交时要求至少一次成功重复、真实帧数与 marker 增量一致、违规零、Present 尝试/成功/失败各自守恒；遮挡或不支持另报未验证，不伪造三次成功。假时钟只驱动纯策略，不用它驱动真实阻塞。

```powershell
Gate 'm65' 'repeat_schedule|scene_policy|frame_pacer|frame_trace' 'm65_door.png,m65_side.png,m65_mask.png,m65_ct_none.png,m65_ct_back.png,m65_t_none.png,m65_t_back.png'
& $exe --headless --self-test --sync-mode vsync_off --keepalive budget --msaa 1; CheckExit
```

- **适配/回滚**：死资源删除 🟢；调度和资源状态 🔴 红灯，medium+ 检查准入所有权和 guard。约 750–1,200 行。保留 Off/Legacy、LegacyLayout 和默认 4×；截图不等价时先恢复远靶而非修改图像容差。

### M6.6　掩体急停、ADAD 与独立 Aim Trainer

- **范围/依赖**：依赖 M6.1–6.3b，不依赖 M6.4–6.5。按 §3.2–3.3 先交虚拟圆靶与几何真值，再接干员、独立练习和无反馈基准。真实 CS2 标定数据缺失时只提供“参数化近似”。命中闪烁只在练习。机器线未合入时 `t_visible` 为空而不是模拟填充。 需要 ADAD 的自动对照才启用 §3.3 因果 PD，被试输入绝不经过控制器。
- **新增** `include/vrr/core/{PracticePlan,PracticeMetrics,CausalTracker}.hpp`、`src/core/{PracticePlan,PracticeMetrics,CausalTracker}.cpp`、`tests/{test_practice_plan,test_practice_metrics,test_causal_tracker}.cpp`。
- **修改** `CMakeLists.txt`、`include/vrr/core/{Trajectory,TargetTracking,ScoreV2}.hpp`、`src/core/{Trajectory,ScoreV2}.cpp`、`include/vrr/app/{LabContracts,SessionController,MotionExperiment,InteractiveLab}.hpp`、`src/app/{SessionController,MotionExperiment,InteractiveLab,main}.cpp`、`include/vrr/render/ShootingRangeScene.hpp`、`src/render/ShootingRangeScene.cpp`、`shaders/RangeScene.hlsl`、`include/vrr/ui/ConsoleView.hpp`、`src/ui/{WorkbenchPanel,PracticePanel,HudOverlay,ReviewPanel}.cpp`、`tests/{test_motion_experiment,test_trajectory}.cpp`。
- **接口/不变量**：`PracticePlan BuildPractice(TaskSpec,uint64_t seed); Exposure SampleExposure(const WallBox&,const TargetState&,Eye); ShotResult EvaluateShot(const SceneSample&,const AimRay&); EpisodeMetrics ScoreEpisode(const PracticePlan&,const InputTimeline&);`。共用已编译段，禁止 HLSL 再实现运动；每次点击按 seq 唯一，几何、事件、镜头和反键积分统一秒/米。练习与盲测互斥，正式帧不允许反馈；评分离线/后台处理单独快照。 `TrackerState StepDelayed(TrackerState,DelayedSample,NoiseSample);` 只看延迟样本。CoverPeek 禁画 z=15 门墙/门框和旧靶，中墙 z=0.75·z_t、mat=11、RGBA8=(96,96,96,255)；按 z=5/10/14 m 分表，禁止汇成一个总体速度效应。
- **验证**：固定种子 1,000 条运动指令、显式 `L=0.600 m <0.863 m` 三角速度（峰 4.551 m/s、巡航 0）及临界点两侧、左右镜像、墙边切线、部分可见、无靶预按、停点和回缩、截尾、解析恒速真值、同输入跨帧率行为分相同、三层角速分别约 59.2/30.8/22.2°/s；未来轨迹分叉前及其后视觉延迟内 PD 输出相同，HumanLockV1 对 ADAD 必拒绝。基准截图在首见前/后、制动为零、ADAD 反向和练习 HUD；用头球离线掩码核几何，首见误差不超过一个内容帧，像素/头心口径分别标记。

```powershell
Gate 'm66' 'practice_plan|practice_metrics|causal_tracker|trajectory|motion_experiment' 'm66_hidden.png,m66_exposed.png,m66_stop.png,m66_adad.png,m66_practice.png'
```

- **适配/回滚**：🟡 黄灯，low 可按解析公式写段和指标；medium 复核遮挡、事件时钟、删失。约 950–1,500 行。按任务注册表逐项禁用，保持旧靶路径；新 HITS/PLAN 以 schema 隔离，未知必需版本拒读。

### M6.7　盲测协议、统计报告与扩展实验

- **范围/依赖**：依赖 M6.3b 与 M6.6，接 M6.4–6.5 的可选证据。练习任务复用到正式入口，交付反平衡排程、匿名封存、揭盲后统计和导出。首发节拍/ADAD/Hitch；LFC 先交付独立均匀灰阶校准场及亮度证据门控，轮询率和真固定对照只提供已校验条件的预设、采集字段及离线分析，不承诺用纯软件打开硬件模式。未通过硬件门槛则置灰并解释。
- **新增** `include/vrr/core/{TrialSchedule,StudyReport}.hpp`、`src/core/{TrialSchedule,StudyReport}.cpp`、`tests/{test_trial_schedule,test_study_report}.cpp`、`tools/analyze_paired.py`、`tests/test_analyze_paired.py`（离线 NumPy/SciPy，不成为应用运行依赖）。
- **修改** `CMakeLists.txt`、`include/vrr/core/{BlindTestController,LoadModulator,TelemetryAnalyzer}.hpp`、`src/core/{BlindTestController,LoadModulator,TelemetryAnalyzer}.cpp`、`include/vrr/app/{LabContracts,SessionController,InteractiveLab,MotionExperiment}.hpp`、`src/app/{SessionController,InteractiveLab,MotionExperiment,main}.cpp`、`include/vrr/ui/ConsoleView.hpp`、`src/ui/{BlindWizard,VotePanel,HudOverlay,ReviewPanel,WorkbenchPanel}.cpp`、`tests/{test_blind_controller,test_motion_experiment,test_load_modulator,test_telemetry}.cpp`、`include/vrr/render/ShootingRangeScene.hpp`、`src/render/ShootingRangeScene.cpp`、`shaders/RangeScene.hlsl`、`README.md`（未来实施时汇总 §5.0.1 CLI 与证据边界）。
- **接口/不变量**：`TrialSchedule Counterbalance(const StudyPlan&,uint64_t); SubjectView Redact(const TrialState&); AnalysisInput Finalize(const SessionLog&); ExportResult ExportStudy(const AnalysisInput&,const ReportRoot&);`。应用只做描述统计与现有精确二项，离线 `analyze_paired.py` v1 严格限于配对 t、Wilcoxon 符号秩、精确二项/Clopper–Pearson、Holm、分层 bootstrap CI（含配对效应量）；多层模型、生存分析与等效检验留二期。按 §3.6 使用隐藏的 ≥8 道真题变长块，不向 UI/操作者传块号或余量，休息与分块解耦。条件表与公开视图物理分离，未完成不揭盲；`src/core/BlindTestController.cpp:321-346` 可跨相位推进，保留 `src/app/MotionExperiment.cpp:682-690` 的单相位限步，长 hitch 不许跳过遮罩/倒计时。主动任务不用被动轨迹重复策略；catch 不进主效应。记录缺失率和证据，而非用 0 补全。
- **验证**：块长下界、尾块合并、暂停不泄露边界、AB/BA 与 X 平衡、同条件 catch、跨次复现、选择顺序与实际映射、重复投票拒绝、晚帧/失焦/取消、泄露字段黑名单。金样含零差/并列/单人/缺失/全部未命中；用独立手算与 SciPy 固定向量核对配对 t、符号秩、效应量、CI 与校正。正式图遮住结果，结束图有 ECDF 和缺失警告；导出重新读入试次数一致。 按 §3.5 测 `EncodeSrgb(double L)` 分支、8-bit 灰阶 39/63/89 的中心像素、无光学校准时禁用物理结论；新增三张校准场截图。CI 设独立科学计算作业，安装锁定的 NumPy/SciPy 后强制跑全套；本地缺任一依赖时在测试 `setUpClass` 抛 `unittest.SkipTest` 并列缺包，标准库的格式/缺值测试仍跑，工具本身提示缺依赖并退出非零，不产伪统计。跳过不算通过，不阻塞 C++ 测试。

```powershell
Gate 'm67' 'trial_schedule|study_report|blind_controller|motion_experiment|load_modulator|telemetry' 'm67_blind.png,m67_vote.png,m67_review.png,m67_gray02.png,m67_gray05.png,m67_gray10.png'
python -B -m unittest discover -s tests -p test_analyze_paired.py; CheckExit
# 完整签收环境必做；先验依赖检查使 Skip 不能替代科学计算验收
python -B -c "import numpy, scipy; print(numpy.__version__,scipy.__version__)"; CheckExit
TestNoSdk
```

- **适配/回滚**：🟡 黄灯（序列化/图表可给 low），统计、盲法和跨阶段状态机 🔴 建议 medium+ 加研究者复核。约 1,000–1,700 行。`protocolVersion`、`analysisVersion` 独立版本化；新协议未过盲法审查则仅开练习与旧协议复跑，不混合新旧结果。

### 5.8 发布判据

按**软件一致性 → 仪器复测 → 人体证据**分别签字。第一批即可交付“给定同一输入与时刻，镜头和靶是否一致”的可验证答案；机器线必须附新一轮随机块、原始波形、PM 和帧迹，才能讨论队列和显示；任务线须发布题型、条件、有效人数与置信区间，才能谈表现改善。任何一级未通过，保留较低一级演示，收回较高一级表述。不得用一张漂亮截图、一次跟枪或一个最高 FPS 数字跨级验收。

### 审查修订核对表

|项|已落实的设计与验收约束（非实现状态）|本版正文 / 实施规格起始行|
|---|---|---|
|1|队列策略启动固定、重建边界|§2.2 L85、M6.4 L557|
|2|准入事务、240 FPS 间隙及 P99|§2.2 L85、§2.3 L114、M6.5 L581|
|3|UNORM、sRGB 与亮度实测|§3.5 L356、M6.7 L612|
|4|Fast Sync 注释、Present/HRESULT 与 PM 对照|§2.4 L124、M6.4 L557|
|5|干员绕序、背剔 PSO 与差分|§2.5 L141、M6.5 L581|
|6|同线程鼠键与单一前缀|§2.6 L181、§2.7 L194、M6.2 L514|
|7|ScoreV2、SPSC、宽路径与测试链接|§2.6 L181、§2.7 L194、M6.2 L514|
|8|正弦限定、因果 PD 与非循环验收|§3.3 L265、§3.4.2 L319、M6.1 L499、M6.6 L598|
|9|掩体材质、分层、短行程夹具|§3.2 L247、M6.6 L598|
|10|隐藏变长块、首版推断与缺依赖策略|§3.6 L372、M6.7 L612|
|11|UI 两步、双渲染入口、ABI、负载环、自检|§2.5 L141、§4.1 L384、§4.3 L420、M6.1 L499、M6.3a L530、M6.3b L543、M6.4 L557、M6.5 L581|
|12|LUID、宽路径、CLI 域与错误码|§2.2 L85、§2.7 L194、§5.0.1 L485、M6.2 L514、M6.4 L557|

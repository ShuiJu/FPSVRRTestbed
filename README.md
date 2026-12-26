# FPS / VRR 实验台

Windows DX12 实验程序，用同一套靶场、可复现的帧时间波形和输入回放，比较显示同步、低延迟模式与负载变化。交互控制台默认显示；回放和双盲刺激不绘制控制台，双盲掩蔽帧只提交黑色后缓冲。

| 层 | 职责 |
|---|---|
| `vrr_core` | 帧时间统计、CapFrameX / PresentMon 导入、波形、步调、动作乐谱和盲测统计。不依赖 DX12 或界面。 |
| `vrr_render` | DX12 翻转交换链、MSAA 靶场、可校准计算负载、OSLTT 光斑和 PNG 回读。 |
| `vrr_latency` | NVIDIA Reflex / AMD Anti-Lag 2 后端、帧标记和低延迟遥测。 |
| `vrr_imgui` | Dear ImGui 的 Win32 / DX12 后端。 |
| `FPSVRRTestbed` | 中文控制台、输入、回放、实验编排与 CLI。 |

## 构建

需要 Windows x64、CMake 4.x、Visual Studio 2026 的 C++ 桌面开发工作负载、Windows SDK 10.0.26100（含 `fxc.exe`）和支持 DX12 的显卡。首次配置需访问 GitHub：FetchContent 固定 Dear ImGui `v1.91.8` 和 nlohmann/json `v3.11.3`；官方 NVIDIA/nvapi 与 AMD AntiLag2-SDK 按配置跟踪各自 `main`，需要复现构建时请缓存并记录实际 SDK 提交。可用 `-DVRR_ENABLE_REFLEX=OFF` / `-DVRR_ENABLE_ANTILAG2=OFF` 分别禁用，或通过 `FETCHCONTENT_SOURCE_DIR_<依赖名>` 指向相应本地检出目录。

```powershell
cmake -S . -B build -G "Visual Studio 18 2026" -A x64
cmake --build build --config Release -j 8
ctest --test-dir build -C Release --output-on-failure
```

## 启动与控制

```powershell
.\build\Release\FPSVRRTestbed.exe
.\build\Release\FPSVRRTestbed.exe --self-test --low-latency on --trigger-flash-interval-ms 250
.\build\Release\FPSVRRTestbed.exe --capture-screenshots .\build\screenshots_m5
.\build\Release\FPSVRRTestbed.exe --headless --run-seconds 5 --lock-target near --target-speed 1.5
.\build\Release\FPSVRRTestbed.exe --headless --run-seconds 3 --flick-target near --fov 90 --aspect 4:3
.\build\Release\FPSVRRTestbed.exe --run-seconds 5 --presentmon-csv .\build\capture.csv --capture-latency-report .\build\latency.json
.\build\Release\FPSVRRTestbed.exe --headless --run-seconds 5
```

| CLI 参数 | 用途 |
|---|---|
| `--self-test` | 在无焦点隐藏窗口校准 GPU 负载、验证帧标记并报告实测数据，自动退出。 |
| `--capture-screenshots <目录>` | 在无焦点隐藏窗口输出十张 DX12 后缓冲 PNG：六张 `m4_*.png`，以及场景页、移动靶锁定、固定靶落点 `m5_flick_landed.png` 和 4:3 拉伸 `m5_aspect_4_3.png`，自动退出。 |
| `--run-seconds <秒>` | 限时渲染、不绘制控制台，默认显示窗口。 |
| `--headless` | 以无焦点隐藏窗口执行 CLI 任务；须与限时、自测或截图参数同用。隐藏窗口不用于验证实际显示翻转或光学时延。 |
| `--sync-mode <vrr\|vsync_off\|vsync_on\|fastsync>` | 选择初始同步模式，默认 `vrr`。 |
| `--low-latency <off\|on\|boost>` | 设置初始低延迟模式，默认 `off`。 |
| `--gpu-load-ms <ms>` | 指定合成 GPU 负载，GPU 工况绕过外部步调器。 |
| `--capture-latency-report <JSON>` | 退出前写入适配器、同步模式、帧标记、PCL 和 Reflex 上限估计。 |
| `--presentmon-csv <CSV>` | 随 `--run-seconds` 采集本进程，失败告警并继续。 |
| `--trigger-flash-interval-ms <ms>` | 自动触发光斑；每次仍受冷却窗口限制。 |
| `--hitch-ms <ms>` | 限时运行时按间隔注入一次卡顿；须与 `--hitch-interval` 同用。 |
| `--hitch-interval <sec>` | 卡顿注入间隔，首次在运行后一个间隔处触发。 |
| `--lock-target <near\|mid>` | 交互或限时模式启动时锁定近距（5 m）或中距（15 m）移动靶中心点；不能与 `--flick-target` 同用。 |
| `--target-speed <倍率>` | 移动靶动画速度倍率，限幅到 `0.25–4.0`，默认 `1.0`。 |
| `--fov <度>` | CS2 的 4:3 基准水平视野，默认 `90`，限幅到 `60–120`。 |
| `--aspect <16:9\|16:10\|3:2\|4:3\|5:4>` | 游戏画面比例，默认 `16:9`；切换时保持垂直 FOV，画面横向铺满窗口。 |
| `--flick-target <near\|mid>` | 交互或限时模式启动时向近距（5 m）或中距（15 m）固定靶执行一次定位。 |
| `--flick-duration <秒>` | 定位移动时间，默认 `0.50`，限幅到 `0.10–3.00`；不计起止停留时间。 |
| `--flick-accel <倍率>` | 加速权重，默认 `3.0`，限幅到 `0.25–10.0`。 |
| `--flick-decel <倍率>` | 减速权重，默认 `1.0`，限幅到 `0.25–10.0`。 |

| 快捷键 | 功能 |
|---|---|
| `Tab` / `F1` | 显隐控制台；正式刺激不显示。 |
| `Space` | 对当前乐谱执行 1.0 秒倒计时后回放。亦可在「乐谱与录制」页面的靶场空白处左击发起。 |
| `1` / `2` | 切换明亮／暗部靶场。 |
| `F` / 左键 | 手动闪光（控制台不接管输入时）。 |
| `W` / `A` / `S` / `D`、鼠标 | 开启自由瞄准后移动与转向；录制使用真实缓冲相对计数及微秒 QPC 采样时间。 |
| `L` | 开关「移动靶视角锁定」：准星与镜头持续对准所选移动靶中心点，忽略鼠标，`WASD` 平移视点观察视差。 |
| `K` | 触发「固定靶一次定位演示」；演示中再次按下会停止并复位。 |
| `Esc` | 退出。 |

### 移动靶视角锁定

- 在「场景与 OSLTT」页勾选视角锁定（或按 `L`），可选近距（5 m）/中距（15 m）目标并调整 `0.25–4.0x` 速度倍率；远距靶位于关闭的门板之后，不提供选择。
- 锁定角度复用与 HLSL 相同的行向量视图投影矩阵；窗口尺寸或位置改变不会漂移。
- 开始回放、录制或进入双盲测试前锁定会自动关闭，并把当前锁定视角无跳变地交接给自由瞄准/回放相机。
- 双盲测试页可选择「锁定移动靶中心点」作为视角模式，A/B/X 每段均从同一目标相位（时间 0）开始，倍率与目标写入导出元数据。

### CS2 FOV 与固定靶一次定位

- 在「场景与 OSLTT → 画面与 FOV（CS2）」选择 16:9（原生）、16:10、3:2、4:3 或 5:4。基准 FOV 为 90° 时，五种比例的垂直 FOV 均为 73.74°，水平 FOV 从 16:9 的 106.26° 变为 4:3 的 90°。拉伸倍率依据实际窗口尺寸计算：4:3 在 16:9 窗口是 1.33×，在 640×480 窗口是 1.00×。
- 在「固定靶一次定位演示」选择近距或中距固定靶，按 `K` 或点击触发。默认在初始视角停留 0.50 秒，以 3:1 加减速比移动 0.50 秒，再在靶心停留 1.00 秒。演示期间只绘制绿色准星，不闪光、不响应鼠标转向或 `WASD`；结束后恢复控制台并保持视角对准靶心。可调整时长与权重，也可循环。
- 双盲视角可选「内建乐谱横扫」「锁定移动靶中心点」或「固定靶一次定位」。一次定位的 A/B/X 均从同一初始视角按同一时序播放，不绘制准星或光斑；CSV/JSON 保存开始时选定的视角模式、定位目标和参数，以及 FOV 和画面比例。

### 盲测结果导出

盲测完成后，「盲测」页的统计区提供「导出盲测 CSV」「导出盲测 JSON」。文件写入构建目录 `reports/blind-session.csv` / `reports/blind-session.json`：CSV 为单张扁平表（每轮一行，含元数据与汇总列，RFC-4180 转义）；JSON 分 `meta`、`summary`、`trials`。非有限数值在 CSV 中留空、在 JSON 中写为 `null`。

## 内置实测样本

默认三份样本均是 RTX 3080、540 Hz 下采集的 CS2 DX11 记录，每份 301 帧（100 FPS 限帧），PresentMon 均记录为硬件合成独立翻转。

| 快捷按钮 | 归档文件 | 平均 FPS | 1% Low：P1 / 均值（FPS） | 帧时间范围（ms） | 帧时间样本标准差（ms） | 极端帧数¹ |
|---|---|---:|---:|---:|---:|---:|
| `Reflex 100 (纯净)` | `samples/cs2_rtss_reflex_100_clean_004128.json` | 100.023 | 86.18 / 86.07 | 8.30–11.63 | 1.0467 | 0 |
| `Async 100 (纯净)` | `samples/cs2_rtss_async_100_clean_004145.json` | 99.997 | 97.51 / 97.41 | 9.71–10.28 | 0.0956 | 0 |
| `Reflex 100 (含传感器)` | `samples/cs2_rtss_reflex_100_235536.json` | 100.052 | 81.33 / 79.95 | 6.43–12.75 | 1.1916 | 8 |

¹ 极端帧：帧时间小于 7.9 ms 或大于 12.0 ms。

**建议在 CapFrameX 录制基准时关闭硬件传感器日志。** 对比两份 Reflex 波形：含传感器样本里约每 250 ms 出现一次的极端毛刺，在关传感器的这次采集中未出现；1% Low 均值从 79.95 提高到 86.07 FPS。纯净 Async 样本中，96.7% 的帧落在 10 ms ± 0.2 ms 内。

- 在「波形 → 波形来源」点击任一样本，默认进入 **原样 1:1 回放**，按采集顺序逐帧使用原始间隔，不做重映射或负载注入。实时曲线是本机调度结果，仍受显示同步和系统调度影响。切换为 **保序映射至目标** 后，可调整平均和分位帧率，再以相同的采集顺序播放。点击「生成 AR(1)」会清除外部波形，并取消盲测的外部波形选项。
- 要做**真实波形双盲测试**，先选好样本和回放方式，再到「盲测」页勾选「使用当前已导入波形」，选预设并开始。每段从该波形首帧开始；预设仍决定对照同步、负载和卡顿。映射模式下，非刻意撞顶的预设会在需要时向下缩放帧率。播放与作答期间不会显示来源或条件。
- 搬移构建产物时，请保留可执行文件旁的 `samples/` 子目录。全部 16 份归档样本随程序打包：控制台默认显示 3 个快捷按钮，下方「全部内置实测样本（16 份）」下拉可选其余样本（含 240 / 392 / 457 / 470 / 490 / 740 FPS 等），均可用「导入采集」或内置下拉载入。

## PresentMon 和 OSLTT 实测

1. 安装 PresentMon Console 2.4.1（默认查找 `C:\Program Files\Intel\PresentMon\PresentMonConsoleApplication\PresentMon-2.4.1-x64.exe`）。在「场景与 OSLTT」启动 5 秒抓取。若 ETW 权限不足，以具有采集权限的账号运行或由有权限的 PresentMon 独立抓取。原始 CSV、汇总 CSV/JSON 位于构建目录的 `reports/`。
2. 核对采集的是本进程，同时记录刷新率、同步模式、低延迟配置及负载；检查 `Independent Flip` 比例和显示间隔，不以无 UI 直接推断翻转模式。未采得的统计保持空白，不当成零。
3. 将 OSLTT 光电探头对准屏幕左缘光斑，用控制台手动测试位置、大小与冷却，再关闭界面并使用接入 OSLTT 的输入设备重复触发。探头测量的点击到光子时延与 Reflex 的模拟开始到 GPU 渲染结束不同，不可互换。

## 双盲实验

选择 2AFC（二选一判断哪段更顺滑）或 ABX（判断 X 更接近 A 还是 B），并选择含约 20% 相同刺激对照的 24 或 30 轮。程序随机分配条件，用共同的动作和场景时间重放，每段前显示 2.5 秒纯黑，结束后才显示匿名投票。可给 A/B 各打 1–7 分；仅全部完成后出现统计结果。没有逐轮、逐段关联的真实动画误差时不做评分回归。

| 预设 | 对照因素 |
|---|---|
| Exp-1 | 恒定帧时间，VRR 设定对照固定 VSync。 |
| Exp-2 | 紧凑抖动，VRR 设定对照允许撕裂。 |
| Exp-3 | 宽尾抖动，VRR 设定对照允许撕裂。 |
| Exp-4 | 紧凑抖动加 20 ms 卡顿，VRR 设定对照固定 VSync。 |
| Exp-5 | 宽尾、GPU 工况加 33 ms 卡顿，VRR 设定对照模拟 Fast Sync。 |

预设按连接显示器的刷新率缩放。应用可改变提交和步调，但不能保证切换显示器或驱动的物理 VRR 开关：固定 VSync 的 CPU 步调使用刷新周期模拟，Fast Sync 不等于驱动原生模式。正式测量务必用显卡控制面板及显示器 OSD 核验实际状态。AMD Anti-Lag 2 已集成官方头文件并验证 Mock／非 AMD 回退，尚未在 AMD 实卡上测量。单显示器结果不宜外推到其他面板、驱动或人群。

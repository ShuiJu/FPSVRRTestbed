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
.\build\Release\FPSVRRTestbed.exe --capture-screenshots .\build\screenshots_m4
.\build\Release\FPSVRRTestbed.exe --run-seconds 5 --presentmon-csv .\build\capture.csv --capture-latency-report .\build\latency.json
.\build\Release\FPSVRRTestbed.exe --headless --run-seconds 5
```

| CLI 参数 | 用途 |
|---|---|
| `--self-test` | 在无焦点隐藏窗口校准 GPU 负载、验证帧标记并报告实测数据，自动退出。 |
| `--capture-screenshots <目录>` | 在无焦点隐藏窗口输出六张 DX12 后缓冲 PNG，自动退出。 |
| `--run-seconds <秒>` | 限时渲染、不绘制控制台，默认显示窗口。 |
| `--headless` | 以无焦点隐藏窗口执行 CLI 任务；须与限时、自测或截图参数同用。隐藏窗口不用于验证实际显示翻转或光学时延。 |
| `--sync-mode <vrr\|vsync_off\|vsync_on\|fastsync>` | 选择初始同步模式，默认 `vrr`。 |
| `--low-latency <off\|on\|boost>` | 设置初始低延迟模式，默认 `off`。 |
| `--gpu-load-ms <ms>` | 指定合成 GPU 负载，GPU 工况绕过外部步调器。 |
| `--capture-latency-report <JSON>` | 退出前写入适配器、同步模式、帧标记、PCL 和 Reflex 上限估计。 |
| `--presentmon-csv <CSV>` | 随 `--run-seconds` 采集本进程，失败告警并继续。 |
| `--trigger-flash-interval-ms <ms>` | 自动触发光斑；每次仍受冷却窗口限制。 |

| 快捷键 | 功能 |
|---|---|
| `Tab` / `F1` | 显隐控制台；正式刺激不显示。 |
| `Space` | 对当前乐谱执行 1.0 秒倒计时后回放。亦可在「乐谱与录制」页面的靶场空白处左击发起。 |
| `1` / `2` | 切换明亮／暗部靶场。 |
| `F` / 左键 | 手动闪光（控制台不接管输入时）。 |
| `W` / `A` / `S` / `D`、鼠标 | 开启自由瞄准后移动与转向；录制使用真实缓冲相对计数及微秒 QPC 采样时间。 |
| `Esc` | 退出。 |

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

# FPSVRRTestbed：Windows DX12 与 Android 高刷测试台

仓库包含 Windows DX12 桌面端 `FPSVRRTestbed.exe` 和 Android OpenGL ES 3.0 高刷靶场 `android/`，两端共享 CS2 比例走廊与 `assets/agents/` 3D 干员资产。桌面端用于复现帧时间、回放逐包输入、比较同步与低延迟策略，并提供瞄准练习和双盲测试；手机端用于检查高刷新率下的帧时间与构图。当前文档对应代码基准 `d842330`。

## 1. 项目简介与双端功能

### Windows DX12 桌面端

- 可复现帧时间波形与逐包输入回放。
- 对比显示同步模式、低延迟模式、帧队列策略和负载变化。
- 提供 CS2 物理瞄准练习、2AFC / ABX 双盲对比测试。
- 支持 OSLTT 光斑、PresentMon 采集、SDR 暗灰码值输出和 `16:9 3×3` 相机构图校准框。

### Android 高刷移动端

- Kotlin + OpenGL ES 3.0，横竖屏统一锁定垂直视角 `73.7°`。
- `minSdk 26`，`compileSdk/targetSdk 36`。
- Gradle Wrapper `9.9.4`，AGP `9.5.3`，JVM 17 字节码。
- 已打包 `ct_sas.vrrmesh` 与 `ct_sas.png`。

### Windows 代码分层

以下目标定义在 `CMakeLists.txt`：

| 目标 | 类型与职责 |
|---|---|
| `vrr_core` | 静态库，不依赖 DX12 或界面。包含帧时间统计、CapFrameX / PresentMon 导入、分位映射波形、帧步调、保活调度、队列策略、双环帧追踪、`.vrrscore` v2、轨迹计算、CS2 练习物理、盲测控制器、变长块排程与研究报告导出。 |
| `vrr_render` | 静态库。包含 DX12 翻转交换链、`1× / 2× / 4×` MSAA 靶场渲染、CT/T 蒙皮干员、可校准计算着色器 GPU 负载、OSLTT 光斑与相机构图框叠加层、PNG 后缓冲回读。 |
| `vrr_latency` | 静态库。包含 NVIDIA Reflex（官方 NVAPI）与 AMD Anti-Lag 2（官方 DX12 头文件）后端、帧标记与 PC 延迟遥测。 |
| `vrr_imgui` | 静态库，使用 Dear ImGui `v1.91.8` 的 Win32 / DX12 后端。 |
| `FPSVRRTestbed` | 可执行文件。包含中文工作台与匿名受试者双视图、`PacketQpc` 原始输入采集线程、会话状态机、输入路由与命令行入口。 |

## 2. 快速构建与测试

### Windows DX12 桌面端

| 环境项 | 要求 |
|---|---|
| 系统 | Windows x64 |
| CMake | `3.24+`，本机使用 CMake 4.x |
| 编译器 | Visual Studio 2026 C++ 桌面开发工作负载 |
| 生成器 | `"Visual Studio 18 2026"` |
| Windows SDK | `10.0.26100`，含 `fxc.exe` |
| 显卡 | 支持 DX12 |

FetchContent 会拉取 Dear ImGui `v1.91.8`、nlohmann/json `v3.11.3`、官方 `NVIDIA/nvapi`（`main`）和 `AMD AntiLag2-SDK`（`main`）。

- `-DVRR_ENABLE_REFLEX=OFF`：禁用 NVIDIA Reflex SDK。
- `-DVRR_ENABLE_ANTILAG2=OFF`：禁用 AMD Anti-Lag 2 SDK。
- 离线构建可用 `FETCHCONTENT_SOURCE_DIR_*` 指定本地依赖目录。

```powershell
cmake -S . -B build -G "Visual Studio 18 2026" -A x64
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
```

测试共 28 项 CTest 测试集，包含 `console_contract`、`practice_plan`、`practice_metrics`、`camera_guide`、`blind_controller`、`trial_schedule`、`study_report` 等。

### Android 移动端

环境要求为 JDK 17+、Android SDK（`compileSdk 36`、`minSdk 26`），工程内置 Gradle Wrapper `9.9.4`。

```powershell
cd android
.\gradlew.bat testDebugUnitTest assembleDebug
```

APK 输出路径：

```text
android\app\build\outputs\apk\debug\app-debug.apk
```

### Python 离线统计

```powershell
python -m pip install numpy==2.4.3 scipy==1.18.0
python -B tools/analyze_paired.py p01.json p02.json --participant P01 --participant P02 --endpoint mean --method t --seed 6701 -o analysis.json
python -B tools/analyze_paired.py --binomial 17 24 --independent-bernoulli --holm 0.02 0.04 NA
python -B -m unittest discover -s tests -p test_analyze_paired.py
```

## 3. 界面与实验功能

### 工作台首页

实现位于 `src/ui/WorkbenchPanel.cpp`。

- **任务入口**（6 项）：`帧率与画面设置`、`录制与回放鼠标轨迹`、`瞄准练习`、`双盲测试`、`端到端延迟测量与手动卡顿触发测试`、`结果复盘`。
- **快捷预设**（4 项）：`开启 3.5 ms 显卡负载压测`（需先完成显卡校准）、`掩体拉枪练习`、`急停变向追头`、`切换暗场测试光照`（需先完成 5 秒采集）。

#### 暗场灰阶测试

| 档位 | 线性目标 |
|---|---|
| `纯色暗灰 RGB 39` | `L = 0.02` |
| `纯色暗灰 RGB 63` | `L = 0.05` |
| `纯色暗灰 RGB 89` | `L = 0.10` |

输出应用标准 sRGB OETF，按 `floor(255c + 0.5)` 写入 SDR RGBA8 后缓冲，`A=1`。该路径绕过光照、贴图、MSAA 与 HUD。

#### 相机构图框

首页按钮为 `开启相机构图框 (G)` / `关闭相机构图框 (G)`。程序通过 `QueryDisplayConfig` 读取显示物理宽高比并补偿像素宽高比，`4:3` 拉伸画面下的构图框仍保持真实 `16:9` 比例。

### 五页控制台

实现位于 `src/ui/ConsolePanels.hpp`。

| 页面 | 设置与功能 |
|---|---|
| `控制台` | `30–1000 FPS` 目标帧率；波动模式（完美 / Async / Reflex）或原样回放实测样本；同步模式（VRR / 撕裂 / VSync / 模拟 Fast Sync）；显卡低延迟（关 / 开 / Boost）；亮场 / 暗场；CT (SAS) / T (Phoenix) 干员靶型；画面比例（16:9、16:10、3:2、4:3、5:4，垂直 FOV 锁定）；CS2 4:3 基准 FOV（`60°–120°`，默认 `90°`，对应垂直 FOV `73.74°`）；四种镜头动作（自由视角 / 锁移动靶 / 一次定位 / 轨迹回放）。 |
| `延迟` | 帧队列策略、同步间隔、高刷保活统计、CPU 定时方式、NVIDIA Reflex / AMD Anti-Lag 2 遥测、PC 延迟 (PCL) 与 Reflex 自动限帧参考。 |
| `测量` | OSLTT 光电闪光控制、PresentMon 5 秒采集、CPU 限帧或显卡压载切换、转角模拟掉帧、手动卡顿注入（`12 / 20 / 33 ms`、`3 帧×4 ms`）和高级波形参数。 |
| `轨迹` | 共用 CS2 灵敏度与 DPI，换算 eDPI 与 cm/360；录制、选择、回放与导入/导出 `.vrrscore`。 |
| `盲测` | 配置同步模式对比或帧率对比、轮次方案、任务模式、作答方式并导出报告。 |

### 瞄准练习

全部练习与追踪靶采用 CT / T 3D 人形干员模型，按头部中心对齐受击判定。

| 任务 | 说明 |
|---|---|
| `掩体拉枪`（CoverPeek） | 分层深度 `5 / 10 / 14 m` |
| `急停变向追头`（ReactiveADAD） | 移动靶按 CS2 地面物理加速，急停与反拉时切换方向 |

移动靶遵循 CS2 64-tick 地面物理参数：

| 参数 | 数值 |
|---|---|
| `sv_accelerate` | `5.5` |
| `sv_friction` | `5.2` |
| `sv_stopspeed` | `80 u/s = 2.032 m/s` |
| AK-47 移速 | `215 u/s = 5.46 m/s` |

目标加速度按 `wishspeed` 计算，急停与反拉瞬间归零，无刹车距离。

三个启动入口：

- `开始练习`
- `开始正式测试`：测试中显示 `正式测试进行中`，完成后进入 `正式测试结果`。
- `自动跟枪演示（完美锁头）`：每帧精确锁住头部中心，锁头率 `100%`，误差 `0° RMS`；演示期间禁用原始鼠标输入录制。

### 逐包输入与轨迹文件

`PacketQpc` 在隐藏控制台且应用处于前台时，由独立线程采集所选鼠标与键盘原始输入，按 QPC tick 与序号保序。失焦、换设备、溢出或时钟异常会把该段标为不可用于正式同步证据。

`.vrrscore` v2 保存初始相机、靶时钟与倍率、场景设置、输入包、每帧消费边界与命中注记，支持按 `EventTime` 或 `OriginalCuts` 回放；v1 保留只读回放。

报告目录规则：

- 开发构建默认写入构建目录下的 `reports/`。
- 便携运行时写入可执行文件旁的 `reports/`。
- `--report-dir` 可显式指定绝对目录，支持中文与空格；相对路径、`..` 与设备路径会被拒绝。

### 双盲测试与离线统计

对比维度：

- **同步模式对比**：`恒定·VSync`、`轻抖·撕裂`、`剧抖·撕裂`、`卡顿·VSync`、`压载·Fast` 五组实验预设。
- **帧率对比**：快捷档 `240 vs 360`、`240 vs 480`、`300 vs 540`，也支持 `30–1000 FPS` 自定义。

任务模式共六种：`自动横扫`、`自动锁靶`、`自动甩枪`、`手跟移动靶`、`掩体拉枪`、`急停追头`。`自动锁靶`可选拟人跟枪，A/B/X 共用同一烘焙镜头；主动任务采用二选一。

作答方式支持二选一（2AFC）或三段对比（ABX）。

| 轮次方案 | 流程 |
|---|---|
| `小试牛刀 4 轮` | 启动按钮同步显示为 `开始小试牛刀`。固定 4 轮有效对比，0 空靶、0 同条件校验轮；完成后直接锁定结果并支持导出 CSV / JSON 成绩，报告内保留 `practice: true` 标记。 |
| `标准 24 轮` / `进阶 30 轮` | 隐藏变长分块，非对照题按 `8 / 9 / 10` 分块，附同条件校验轮与空靶对照。每段 `2.5 s` 纯黑遮罩加 `3 s` 倒计时，约每 5 分钟安排 `60 s` 题间休息。作答界面仅显示题号，隐藏总题数、条件身份、分块与逐题正误。 |

每次测试写出 `study-S-<匿名编号>.csv` 与 `.json`（`vrr.study.v1`）。程序先写入同卷临时文件并重读校验，再逐文件替换。

离线脚本 `tools/analyze_paired.py` 以**人**为统计单元，支持配对 t 检验、Wilcoxon 符号秩检验、描述统计、`10,000` 次分层 bootstrap 置信区间，以及可选精确二项与 Holm 校正。

### Android 界面与实验功能

- 场景模式仅保留 `视角锁定中心` 和 `视角完美锁定近距离移动靶`。
- 波动模式仅保留完美帧时间，即恒定间隔。
- 帧率选项固定包含 `30 / 60 / 90 / 120 Hz`，并加入手机最大刷新率 `maxHz`、`maxHz/2`、`maxHz/4`。自适应档位与已有选项相差不超过 `0.5 Hz` 时自动隐藏。
- 全屏分栏控制台默认收起，右上角常驻按钮用于展开或隐藏。
- 左侧上下两个按钮切换两种场景模式，右侧为帧率滚动列表。
- 底部按钮开关 `16:9 构图校准框`，默认关闭。
- 构图校准框横屏为 `16:9`、竖屏为 `9:16`，外层使用 `3×3` 网格，右侧中间格内再画一层 `3×3` 子网格。长边遵循显示器物理长边，不受非原生比例拉伸影响。

真机验证设备为 Sony Xperia XQ-CQ72，系统 Android 14、API 34，分辨率 `1080×2520`，比例 `21:9`，支持 `60 / 120 Hz`，已安装并验证通过。

## 4. 常用操作与 CLI 参数速查

### 快捷键

实现位于 `src/app/InputRouter.cpp`。

| 按键 | 功能 |
|---|---|
| `F1` / `Tab` | 显隐控制台；编辑数值时 `Tab` 提交并切换焦点 |
| `G` | 开关 `16:9 3×3` 相机构图校准框 |
| `Space` | 倒计时 `1.0` 秒后回放当前轨迹 |
| `1` / `2` | 切换亮场 / 暗场照明 |
| `F` / 左键 | 手动触发 OSLTT 闪光，在控制台接管输入前生效 |
| `WASD` + 鼠标 | 自由视角移动与转向，隐藏控制台后响应鼠标 |
| `L` | 开关移动靶视角锁定 |
| `K` | 触发或停止固定靶一次定位演示 |
| `Ctrl+O` / `Ctrl+S` | 打开 / 保存 `.vrrscore` 文件 |
| `Esc` | 关闭文件框或弹窗、取消数值编辑、停止当前会话，或显隐控制台 |

### CLI 通用规则

入口位于 `src/app/main.cpp`。

- 参数顺序无关，参数名与值区分大小写，值需单独传入。
- 退出码 `0` 表示成功；`2` 表示参数非法或冲突，在建窗前返回；`1` 表示路径、硬件、校准或运行失败。
- `--self-test`、`--capture-screenshots`、`--run-seconds` 互斥，`--interactive-seconds` 也与这三项互斥。
- `--headless` 需搭配 `--self-test`、`--capture-screenshots`、`--run-seconds` 之一。

### 常用运行参数

| 参数 | 说明 |
|---|---|
| `--hide-console` | 隐藏控制台 |
| `--camera-guide` | 开启相机构图校准框 |
| `--target-fps <30–1000>` | 设置目标帧率 |
| `--fluctuation <perfect\|async\|reflex>` | 设置波动模式 |
| `--sync-mode <vrr\|vsync_off\|tearing\|vsync_on\|fastsync>` | 设置同步模式 |
| `--low-latency <off\|on\|boost>` | 设置显卡低延迟模式 |
| `--lighting <bright\|dark>` | 设置亮场或暗场 |
| `--width <N>` | 设置窗口宽度 |
| `--height <N>` | 设置窗口高度 |
| `--interactive-seconds <秒>` | 设置交互运行时长 |
| `--run-seconds <秒>` | 设置自动运行时长 |
| `--headless` | 隐藏窗口运行 |

### 画面与靶型

| 参数 | 说明 |
|---|---|
| `--fov <60–120>` | 设置 CS2 4:3 基准 FOV |
| `--aspect <16:9\|16:10\|3:2\|4:3\|5:4>` | 设置画面比例，垂直 FOV 锁定 |
| `--target-faction <ct\|t>` | 选择 CT 或 T 干员靶型 |
| `--msaa <1\|2\|4>` | 设置 MSAA；`1` 直画后缓冲且无 Resolve，默认按 `4→2→1` 自动选择 |

### 镜头动作

| 参数 | 说明 |
|---|---|
| `--lock-target <near\|mid>` | 锁定近距离或中距离移动靶 |
| `--target-speed <0.25–4.0>` | 设置目标速度倍率 |
| `--human-lock` | 拟人锁靶，仅配被动 `--lock-target`，限时最多 600 秒 |
| `--motion-seed <u64>` | 设置动作随机种子，仅配 `--human-lock` |
| `--flick-target <near\|mid>` | 一次定位到近距离或中距离目标，与 `--lock-target` 互斥 |
| `--flick-duration <0.10–3.00>` | 设置一次定位时长，单位秒 |
| `--flick-accel <0.25–10.0>` | 设置一次定位加速参数 |
| `--flick-decel <0.25–10.0>` | 设置一次定位减速参数 |

### 诊断与采集

| 参数 | 说明 |
|---|---|
| `--self-test` | 运行自检 |
| `--queue-policy <legacy\|early1\|deep2\|deep3>` | 帧队列策略，默认 `early1`；`deep2/3` 仅配正 `--gpu-load-ms` 或 `--gpu-iterations` 的 `--run-seconds` |
| `--gpu-load-ms <ms>` | 设置合成 GPU 负载 |
| `--gpu-iterations <1–4000000>` | 设置 GPU 迭代次数，仅限 `--run-seconds`；与显式负载、卡顿、目标帧率、波动、保活、自检、截图互斥 |
| `--keepalive <off\|legacy\|budget>` | 高刷保活策略，默认 `off`；非 `off` 仅限交互或自检，并要求 `early1` + `tearing` + `--low-latency off` + 无合成 GPU 负载 |
| `--hitch-ms <ms>` + `--hitch-interval <秒>` | 注入周期性卡顿，两个参数必须成对，仅限 `--run-seconds` |
| `--trigger-flash-interval-ms <ms>` | 设置自动 OSLTT 闪光间隔 |
| `--presentmon-csv <CSV>` | 输出 PresentMon CSV，需搭配 `--run-seconds` |
| `--capture-latency-report <JSON>` | 输出延迟报告 JSON |

### 报告与截图

| 参数 | 说明 |
|---|---|
| `--report-dir <绝对目录>` | 指定报告目录 |
| `--capture-screenshots <目录>` | 截取测试画面到指定目录 |
| `--capture-m65-fixtures` | 同时采集固定测试素材，需配 `--capture-screenshots` |

### 常用启动示例

```powershell
.\build\Release\FPSVRRTestbed.exe
.\build\Release\FPSVRRTestbed.exe --camera-guide
.\build\Release\FPSVRRTestbed.exe --headless --self-test --low-latency off
.\build\Release\FPSVRRTestbed.exe --headless --run-seconds 5 --presentmon-csv .\build\capture.csv --capture-latency-report .\build\latency.json
.\build\Release\FPSVRRTestbed.exe --headless --run-seconds 3 --lock-target near --human-lock --motion-seed 42
.\build\Release\FPSVRRTestbed.exe --headless --capture-screenshots .\build\shots
```

## 5. 内置实测样本与传感器提醒

`samples/` 共包含 21 份 CS2 记录：

- 16 份早期 CapFrameX JSON 记录。
- 5 份 2026-12-25 PresentMon CSV 记录：`Async 240`、`Async 457`、`Reflex 457`、`Reflex 自动 459`、`NVIDIA 限帧 240`。

早期对照使用 RTX 3080、`540 Hz`、CS2 DX11 `100 FPS` 限帧，每份记录 `301` 帧。下表中的极端帧指帧时间 `< 7.9 ms` 或 `> 12.0 ms`。

| 样本 | 传感器记录 | 平均帧率 | 1% Low P1 / 均值 | 帧时间范围 | 标准差 | 极端帧 |
|---|---|---:|---:|---:|---:|---:|
| `samples/cs2_rtss_reflex_100_clean_004128.json` | 无 | `100.023 FPS` | `86.18 / 86.07 FPS` | `8.30–11.63 ms` | `1.0467 ms` | `0` |
| `samples/cs2_rtss_async_100_clean_004145.json` | 无 | `99.997 FPS` | `97.51 / 97.41 FPS` | `9.71–10.28 ms` | `0.0956 ms` | `0` |
| `samples/cs2_rtss_reflex_100_235536.json` | 有 | `100.052 FPS` | `81.33 / 79.95 FPS` | `6.43–12.75 ms` | `1.1916 ms` | `8` |

实际录制基准时建议关闭硬件传感器日志，避免约每 `250 ms` 一次的轮询毛刺污染波形。移动程序时需保留可执行文件旁的 `samples/` 和 `assets/agents/` 子目录。

## 6. 实测边界

- 软件侧记录的帧间隔、合成 GPU 负载、重复 Present（保活）以及隐藏窗口截图，只验证应用渲染、输入与提交逻辑，不能替代显示器 OSD、光电探头或物理扫描观测。
- PresentMon 采集默认查找 `C:\Program Files\Intel\PresentMon\PresentMonConsoleApplication\PresentMon-2.4.1-x64.exe`。ETW 权限不足时，需以具备采集权限的账号运行。
- `fastsync` 选项提交 `Present(0,0)` 且不请求撕裂，用于对比测试，不等于显卡驱动原生 Fast Sync / Mailbox。
- AMD Anti-Lag 2 已接入官方头文件并通过回退测试，尚未在 AMD 实卡上实测。
- 暗灰阶 `RGB 39 / 63 / 89` 在无光度计校准时仅作为 SDR 码值输出演示。
- 离线统计要求同一人多个会话使用同一匿名 `participant` ID；单人或零方差数据时，对应推断量输出 `NA`。

## 7. 主要目录

| 路径 | 内容 |
|---|---|
| `include/`、`src/` | Windows C++ 核心库、DX12 渲染、低延迟后端、ImGui 界面与应用入口 |
| `shaders/` | HLSL 场景、合成负载与叠加层着色器 |
| `assets/agents/` | CT (SAS) 与 T (Phoenix) 干员网格与贴图，Android 打包复用 CT |
| `samples/` | 21 份内置 CS2 帧时间样本 |
| `tests/` | 28 项 C++ 单元/契约测试及 Python 图像与统计测试 |
| `tools/` | `analyze_paired.py` 配对统计分析脚本 |
| `android/` | Android 高刷靶场 Gradle 工程 |
| `cmake/` | CMake FetchContent 依赖定义 |

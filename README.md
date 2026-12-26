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
.\build\Release\FPSVRRTestbed.exe --capture-screenshots .\build\screenshots_m57
.\build\Release\FPSVRRTestbed.exe --headless --run-seconds 5 --lock-target near --target-speed 1.5
.\build\Release\FPSVRRTestbed.exe --headless --run-seconds 3 --lock-target near --human-lock --motion-seed 42
.\build\Release\FPSVRRTestbed.exe --headless --run-seconds 3 --flick-target near --fov 90 --aspect 4:3
.\build\Release\FPSVRRTestbed.exe --run-seconds 5 --presentmon-csv .\build\capture.csv --capture-latency-report .\build\latency.json
.\build\Release\FPSVRRTestbed.exe --headless --run-seconds 5 --report-dir "$PWD\build\reports"
```

| CLI 参数 | 用途 |
|---|---|
| `--self-test` | 在无焦点隐藏窗口校准 GPU 负载、验证帧标记并报告实测数据，自动退出。 |
| `--capture-screenshots <目录>` | 在无焦点隐藏窗口输出 DX12 后缓冲 PNG：保留原有截图（含 `m4_osltt_flash.png`），新增 `m64_early.png` 和 `m64_deep.png`；后者是明确标注的深档模拟，不切换实际队列。 |
| `--capture-m65-fixtures` | 仅与 `--capture-screenshots` 同用。基本截图成功后，额外输出 M6.5 颜色／ID 配对、可见集合与 1× 回读夹具；默认不运行这套扩展截图。 |
| `--hide-console` | 交互启动时隐藏控制台；仍可按 `F1` / `Tab` 切换。 |
| `--target-fps <fps>` | 设置交互初始目标平均帧率，限制为 30–1000 FPS。 |
| `--fluctuation <perfect\|async\|reflex>` | 设置交互初始波动模式，默认 `async`。 |
| `--interactive-seconds <秒>` | 限时运行交互模式并正常退出；省略时运行至窗口关闭。 |
| `--run-seconds <秒>` | 限时渲染、不绘制控制台，默认显示窗口。 |
| `--headless` | 以无焦点隐藏窗口执行 CLI 任务；须与限时、自测或截图参数同用。隐藏窗口不用于验证实际显示翻转或光学时延。 |
| `--sync-mode <vrr\|vsync_off\|tearing\|vsync_on\|fastsync>` | 选择初始同步模式，默认 `vrr`。 |
| `--low-latency <off\|on\|boost>` | 设置初始低延迟模式，默认 `off`。 |
| `--gpu-load-ms <ms>` | 指定合成 GPU 负载，GPU 工况绕过外部步调器。 |
| `--queue-policy <legacy\|early1\|deep2\|deep3>` | 启动时固定；默认 `early1`（首帧起早等待），`legacy` 用于旧顺序诊断，`deep2/3` 不等 DXGI waitable 但仍等待 allocator fence。深档只允许带正 `--gpu-load-ms` 或固定迭代的 `--run-seconds`，禁保活、目标 FPS、hitch、自检及截图。 |
| `--gpu-iterations <N>` | 固定每线程迭代数（纯十进制整数 1–4,000,000），仅限 `--run-seconds`。与显式 `--gpu-load-ms`（含 0）、`--hitch-ms`、`--target-fps`、`--fluctuation`、非 off 保活、自检及截图互斥。跳过校准、trim 和外部 CPU 限速。 |
| `--keepalive <off\|legacy\|budget>` | 默认 `off`。`legacy` 沿用旧保活节拍，`budget` 围绕真实帧截止分配重复：优先保护输入截止，再缩短间隙，平均量预算仅作参考。非 `off` 只允许 `early1`、请求 tearing、低延迟 `off`、无合成 GPU 负载的交互/自检。重复 Present 不等于物理扫描。 |
| `--msaa <1\|2\|4>` | 默认在 RGBA8 与 D32 共同支持的档位按 `4→2→1` 自动选；显式不支持的档位运行退出 `1`。`1` 直接绘制到后缓冲，无 Resolve。非法、重复、缺值或冲突的参数在建窗前退出 `2`。 |
| `--report-dir <绝对目录>` | 报告及乐谱相对路径的根目录；仅接受盘符根绝对路径或完整 UNC 共享路径。拒绝 `reports`、`C:foo`、包含 `..` 的路径和 `\\.\NUL` 等设备路径，建窗前退出 `2`。不影响显式绝对输出或截图目录。 |
| `--capture-latency-report <JSON>` | 退出前写入适配器、同步模式、帧标记、PCL 和 Reflex 上限估计。 |
| `--presentmon-csv <CSV>` | 随 `--run-seconds` 采集本进程，失败告警并继续。 |
| `--trigger-flash-interval-ms <ms>` | 自动触发光斑；每次仍受冷却窗口限制。 |
| `--hitch-ms <ms>` | 限时运行时按间隔注入一次卡顿；须与 `--hitch-interval` 同用。 |
| `--hitch-interval <sec>` | 卡顿注入间隔，首次在运行后一个间隔处触发。 |
| `--lock-target <near\|mid>` | 交互或限时模式启动时锁定近距（5 m）或中距（15 m）移动靶中心点；不能与 `--flick-target` 同用。 |
| `--human-lock` | 无值，默认关闭。仅与交互或限时（最多 600 秒）的 `--lock-target near/mid` 同用。固定眼位、离线烘焙，仅为被动正弦刺激原型，不是因果反应模型；不能用于一次定位、自测、截图或主动任务。 |
| `--motion-seed <u64>` | 仅配 `--human-lock`；严格 ASCII 十进制整数 `0..18446744073709551615`，默认演示根 `0x5652523200000001`。 |
| `--target-speed <倍率>` | 移动靶动画速度倍率，范围 `0.25–4.0`，默认 `1.0`。 |
| `--target-faction <ct\|t>` | 选择初始 3D 干员靶型：`ct`（SAS，默认）或 `t`（Phoenix）。 |
| `--fov <度>` | CS2 的 4:3 基准水平视野，默认 `90`，范围 `60–120`。 |
| `--aspect <16:9\|16:10\|3:2\|4:3\|5:4>` | 游戏画面比例，默认 `16:9`；切换时保持垂直 FOV，画面横向铺满窗口。 |
| `--flick-target <near\|mid>` | 交互或限时模式启动时向近距（5 m）或中距（15 m）固定靶执行一次定位。 |
| `--flick-duration <秒>` | 定位移动时间，默认 `0.50`，范围 `0.10–3.00`；不计起止停留时间。 |
| `--flick-accel <倍率>` | 加速权重，默认 `3.0`，范围 `0.25–10.0`。 |
| `--flick-decel <倍率>` | 减速权重，默认 `1.0`，范围 `0.25–10.0`。 |

CLI 遵循 §5.0.1：参数顺序无关，名称及选项值区分大小写，参数值单独传入。整数字面量仅接受 ASCII 十进制数字（无符号、浮点、空格或尾缀，检查溢出）。成功返回 `0`；未知、重复、缺值、越界或非法组合经 stderr 指明参数并在建窗前返回 `2`；路径不可写、硬件不支持、校准或执行失败返回 `1`，显式档位不静默降档。`--run-seconds`、`--self-test`、`--capture-screenshots` 互斥；`--headless` 必须配其中之一。M6.3a/b、M6.6、M6.7 不增加应用 CLI，扩展任务从工作台进入，截图使用内置 fixture。

限时锁定会输出 `lockStyle`、根种子、`pairSeed`、烘焙样本数，以及 `T=1.575 s` 的镜头探针。
交互与不超过 60 秒的限时预览共用 60 秒烘焙计划；交互到期会提示并从头循环，滑块松手后应用速度。控制台可选择拟人不完美锁；切入不兼容任务时会解除并显示原因。被动锁靶盲测每题 A/B/X 共用同一烘焙镜头，锁型、种子及版本在结果中导出，不进入刺激 HUD。固定截图使用近靶、1×、根种子 42，分别取 Hold `1.575 s` 和 CatchDecel `1.755 s`。

| 快捷键 | 功能 |
|---|---|
| `Tab` / `F1` | 显隐控制台；编辑数值时 `Tab` 提交并切换焦点。正式刺激不显示。 |
| `Space` | 对当前乐谱执行 1.0 秒倒计时后回放。亦可在「乐谱与录制」页面的靶场空白处左击发起。 |
| `1` / `2` | 切换明亮／暗部靶场。 |
| `F` / 左键 | 手动闪光（控制台不接管输入时）。 |
| `W` / `A` / `S` / `D`、鼠标 | 开启自由瞄准后可移动；隐藏控制台后才响应鼠标转向。录制使用前台 `PacketQpc` 逐包相对计数和 QPC tick。 |
| `L` | 开关「移动靶视角锁定」：准星与镜头持续对准所选移动靶中心点，忽略鼠标，`WASD` 平移视点观察视差。 |
| `K` | 触发「固定靶一次定位演示」；演示中再次按下会停止并复位。 |
| `Esc` | 取消当前数值编辑；未编辑时退出。 |

### 五页实验台

- **控制台**：设置目标帧率和波动模式，或原样回放实测；切换显示同步、显卡低延迟、照明、比例和 FOV，在四种镜头动作间切换并查看实时帧时间。
- **延迟**：查看 CPU 定时、Reflex / Anti-Lag 2 遥测、PC 延迟曲线和 Reflex 自动限帧参考。
- **测量**：运行 OSLTT 光电测试或 PresentMon 5 秒采集，设置负载、卡顿注入及进阶波形参数。
- **乐谱**：选择、回放、录制和导入／导出 `.vrrscore`；**盲测**：配置 2AFC / ABX 对比并导出结果。

在「控制台 → 镜头动作」与「乐谱」页可编辑同一组鼠标灵敏度和 DPI，并查看等效 CS2 eDPI 与 cm/360。录制期间参数锁定。

### 逐包输入、同步乐谱与报告路径

- **PacketQpc**：隐藏控制台后，在应用拥有前台焦点的受控区间，专用线程采集所选鼠标和键盘。每条消息按 QPC tick 与序号保序；在帧开始的 SDK Sleep 之后取一次已发布前缀。主窗口的普通按键只用于 UI 和快捷键。使用乐谱页开始录制，按 `F1` / `Tab` 停止；失焦、换设备、溢出或时钟异常会使该段不可作为正式同步证据。
- **`.vrrscore` v2**：新录制保存初始相机、靶时钟与倍率、场景设定、输入包、每帧消费边界及命中注记。`EventTime` 按事件时间回放；`OriginalCuts` 按录制时实际消费的包前缀回放。倒计时冻结初始状态，结束冻结末帧，按 `F1` / `Tab` 停止后恢复原场景。v1 仍可只读回放（帧聚合、未绑定、初姿未知），手动配准只能另存降级副本。尚未实现求值器的 `CoverPeek` / `ReactiveADAD` 乐谱只能检查元数据，不会改播正弦。
- **报告文件**：开发构建默认用构建树的 `reports/`，便携版用 exe 旁的 `reports/`。`--report-dir` 可显式指定包含中文或空格的根目录，乐谱默认相对路径为 `aim.vrrscore`。UI 显示绝对路径，可用原生路径选择器；覆盖需确认，已有导入源和检测到的旧嵌套乐谱不会被覆盖。目标目录不可用时报告错误，不静默改道。
- **证据边界**：四栏分别是配置率、观测包率、持续运动报告率和有独立证据的硬件轮询率。短样本、拥塞或抑报时观测结果可为未知；没有 USB 分析仪或独立设备计数，就不填硬件率。假输入和无头截图只验证软件时序、计数、格式及渲染；真实 1/4/8 kHz 设备、输入到提交的实机 P99 开销、物理 VRR/扫描和光学时延仍需单独测量。

允许撕裂时默认也不重复提交。显式启用 `--keepalive legacy` 或 `budget` 后，仅在合格的帧间空档尝试提交缓存画面，不消费输入或推进实验；应用侧提交间隙不代表显示器的实际扫描状态。

在「控制台 → 同步与画面 → 干员靶型（CS2 默认）」可切换 **CT (SAS)** / **T (Phoenix)**，同时替换固定靶和移动靶。模型和贴图随可执行文件打包在 `assets/agents/`；加载失败时，该阵营改用程序生成的 3D 人形靶。盲测在开始时锁定靶型，并在 CSV/JSON 中记录 `target_faction`。

### 移动靶视角锁定

- 在「控制台 → 镜头动作」选择「锁移动靶」（或按 `L`），可选近距（5 m）/中距（15 m）目标并调整 `0.25–4.0×` 速度倍率；默认移动速度约为此前的两倍，以 CS2 持 AK-47 跑动速度为参考（各靶峰值 3.30 / 4.05 / 4.80 m/s）。实验布局不提交门后的 40 m 固定靶和移动靶，亦不提供选择；截图对照保留旧布局。
- 锁定角度复用与 HLSL 相同的行向量视图投影矩阵；窗口尺寸或位置改变不会漂移。锁定期间隐藏左缘待机黑块，避免遮挡固定靶；绿色准星保留，仍可手动触发 OSLTT 闪光。
- 开始回放、录制或进入双盲测试前锁定会自动关闭，并把当前锁定视角无跳变地交接给自由瞄准/回放相机。
- 「盲测」页可选择「锁移动靶」作为视角模式，A/B/X 每段均从同一目标相位（时间 0）开始，倍率与目标写入导出元数据。

### CS2 FOV 与固定靶一次定位

- 在「控制台 → 同步与画面」选择 16:9（原生）、16:10、3:2、4:3 或 5:4。基准 FOV 为 90° 时，五种比例的垂直 FOV 均为 73.74°，水平 FOV 从 16:9 的 106.26° 变为 4:3 的 90°。拉伸倍率依据实际窗口尺寸计算：4:3 在 16:9 窗口是 1.33×，在 640×480 窗口是 1.00×。
- 在「控制台 → 镜头动作 → 一次定位」选择近距或中距固定靶，再按 `K` 或点击「开始一次定位」。默认在初始视角停留 0.50 秒，以 3:1 加减速比移动 0.50 秒，再在靶心停留 1.00 秒。定位时长可拖动或直接输入，按 Enter 或失焦提交。演示期间只绘制绿色准星，不闪光、不响应鼠标转向或 `WASD`；结束后恢复控制台并保持视角对准靶心。
- 双盲视角还可选「一次定位」。一次定位的 A/B/X 均从同一初始视角按同一时序播放，不绘制准星或光斑；CSV/JSON 保存开始时选定的视角模式、定位目标和参数，以及 FOV 和画面比例。

### M6.7 盲测、揭盲和统计

- 在「盲测」页预先选定任务、一个显示因素、双侧主要终点和最小关注差，冻结排除规则及停止点。探索 A/B 是固定时长方案而非功效保证；熟悉会话不进入主分析。实验室应另登记招募人数、停止点、设备设置和例外；推荐先做 8–12 人重测估方差。
- 正式刺激使用隐藏变长块：非对照题按 8/9/10 分块，小尾并入末块，分别平衡刺激顺序及 X 指向；相同条件对照与无靶对照单列。每段遮罩 2.5 s、倒计时 3 s；每约 5 分钟在题间休息 60 s，与块无关。作答只见匿名会话与题号，不显示总题数、分块、逐题正误、帧率或实时分数。失焦/取消封存而不重抽，晚帧（应用相邻采样间隔 >100 ms）与设备错误作为无效原因保留。
- 被动 A/B/X 复用内容时间轴；主动 **CoverPeek / Reactive ADAD** 需要前台 PacketQpc。按招募表交替选择族序组，在同深度和侧别下使用不同轨迹成员，将成员相对条件顺序跨人反平衡。CoverPeek 主指标是 1.5 s 内首发命中比例，ADAD 为 On-Head%；流畅度偏好另列。Hitch 预设用独立种子抽取 0、1×24、3×8、1×50 ms，同题共享卡顿档、主动段不复用具体触发时刻；应用最大连续采样间隙与请求注入量分别记录，不当作面板持留时间。
- 完成或安全中止并锁定后才打开结果。在「查看结果」可见配对度量 ECDF、有效数与缺失警告；「导出研究 CSV / JSON」或盲测结果页一次写出 `study-S-<匿名编号>.csv` / `.json`（`vrr.study.v1`）。沿用 `--report-dir`、同卷临时文件先重读核验，两份都通过后再逐文件原子替换（不是跨文件事务；若第二次替换失败会提示重新导出）；CSV 缺值留空、JSON 用 `null`，实得零保留。相同对照分别列 B 选择数、双评分差及答题时长，区分无靶；另列块末与非末描述供顺序敏感性审查。受约束排程不直接声称独立猜测，不对偏好/ABX 套 d′。

离线分析不影响 C++ 应用运行。以 **人** 为统计单元，一个人的多份会话使用同一匿名参与者 ID；应用的 session ID 不能当作 participant。CSV 可带 `participant,block,test,reference`，或给每份报告显式映射 ID。不同终点、任务、设备配置应分开分析。

```powershell
python -m pip install numpy==2.4.3 scipy==1.18.0
python -B tools/analyze_paired.py p01.json p02.json --participant P01 --participant P02 --endpoint mean --method t --seed 6701 -o analysis.json
python -B tools/analyze_paired.py --binomial 17 24 --independent-bernoulli --holm 0.02 0.04 NA
python -B -m unittest discover -s tests -p test_analyze_paired.py
```

预注册 `--method t|wilcoxon|descriptive`（默认仅描述和 bootstrap），`--endpoint mean|median|p95`。输出配对 t、`d_z`、均差 t-CI；或零差剔除、并列均秩的符号秩检验（至多 25 个非零差精确，否则使用正态近似）、配对中位差和 `r`。独立 Bernoulli 前提须另行确认才使用精确二项与 Clopper–Pearson；Holm 保留预注册家族中的 NA。人→整配对块分层重抽 10,000 次，导出种子和 95% 区间。单人、零差、零方差或不可计算量明确列 NA 及原因；每格 P95 少于 20 对为 NA、20–99 对为探索。无 NumPy/SciPy 时 CLI 非零退出，格式测试照跑而科学测试明确跳过。v1 不做符号检验、McNemar、混合 logistic、生存分析或 TOST；不显著不代表等效。

### SDR 灰阶与证据边界

「工作台 → SDR 均匀灰阶」为 **39/63/89 码值演示**；Esc 或失焦退出。在线性目标 L=0.02/0.05/0.10 上应用一次标准 sRGB OETF，再以 `floor(255c + 0.5)` 量化，在 SDR RGBA8 UNORM 后缓冲直接写均匀灰（A=1）。绕过光照、贴图、调暗、混合、MSAA 和 HUD。不具备光学校准时不做物理闪烁结论；未验证的 LFC、鼠标轮询率和真固定对照置灰并提示所缺证据。

| 层级 | 可以报告 | 不等于 |
|---|---|---|
| 软件一致性 | 隐藏窗后缓冲像素、遮罩/路由、输入与 Present 记录、程序合成负载 | 面板实际扫描、光学亮度或实体轮询率 |
| 仪器复测 | 受控背光/输出范围下，线性光电或亮度计实测黑白及灰阶、LFC 阈值/迟滞、扫描时序、输入到光，记录带宽和不确定度 | 真人能辨别或操作表现改善 |
| 人体证据 | 预注册的逐人配对、跨人反平衡、缺失和顺序审查、效应量与区间；无法遮操作员时如实标单盲 | 等效结论或跨硬件普适性 |

无焦点验证：`FPSVRRTestbed.exe --headless --capture-screenshots build/shots-m67-verify`（不加 `--capture-m65-fixtures`）；保留原有截图，另生成 `m67_blind.png`、`m67_vote.png`、`m67_review.png` 及 `m67_gray02.png`、`m67_gray05.png`、`m67_gray10.png`。用 `python -B tests/check_m67_images.py build/shots-m67-verify` 解码并核对中心、多点和全帧码值。

## 内置实测样本

随程序打包 21 份 CS2 样本。2026-12-25 的五份 PresentMon CSV 覆盖 Async 240 / 457、Reflex 457、Reflex 自动 459（VSync）和 NVIDIA 限帧 240，均记录为硬件合成独立翻转。下列三份早期归档均是 RTX 3080、540 Hz 下采集的 CS2 DX11 记录，每份 301 帧（100 FPS 限帧）。

| 样本 | 归档文件 | 平均 FPS | 1% Low：P1 / 均值（FPS） | 帧时间范围（ms） | 帧时间样本标准差（ms） | 极端帧数¹ |
|---|---|---:|---:|---:|---:|---:|
| `Reflex 100 (纯净)` | `samples/cs2_rtss_reflex_100_clean_004128.json` | 100.023 | 86.18 / 86.07 | 8.30–11.63 | 1.0467 | 0 |
| `Async 100 (纯净)` | `samples/cs2_rtss_async_100_clean_004145.json` | 99.997 | 97.51 / 97.41 | 9.71–10.28 | 0.0956 | 0 |
| `Reflex 100 (含传感器)` | `samples/cs2_rtss_reflex_100_235536.json` | 100.052 | 81.33 / 79.95 | 6.43–12.75 | 1.1916 | 8 |

¹ 极端帧：帧时间小于 7.9 ms 或大于 12.0 ms。

**建议在 CapFrameX 录制基准时关闭硬件传感器日志。** 对比两份 Reflex 波形：含传感器样本里约每 250 ms 出现一次的极端毛刺，在关传感器的这次采集中未出现；1% Low 均值从 79.95 提高到 86.07 FPS。纯净 Async 样本中，96.7% 的帧落在 10 ms ± 0.2 ms 内。

- **设定目标帧率**：可拖动或直接输入 30–1000 FPS。**完美**固定每帧间隔；**Async** 和 **Reflex** 用 2026-12-25 CS2 实测波形保序映射至目标帧率，Reflex 保留更宽的快慢端波动。刷新率触顶时可一键降低目标。
- **原样回放实测**：按采集顺序逐帧回放，不重映射、不注入负载。可用 Async 240 / Async 457 / Reflex 457 / NV 240 四个快捷按钮，或从「全部内置实测样本（21 份）」选择和导入本地 CSV/JSON。实时曲线受本机同步和调度影响。搬移程序时请保留可执行文件旁的 `samples/` 子目录。
- **真实波形双盲测试**：在「盲测」勾选「使用当前波形」。每段从该波形首帧开始；实验预设仍决定对照同步、负载和卡顿，非刻意撞顶的映射波形可向下缩放。播放与作答期间不显示来源或条件。

## 帧准入诊断

每档使用一个新进程。先以 `--headless --run-seconds 3 --queue-policy early1 --gpu-load-ms 3.5 --capture-latency-report <文件>` 校准一次，再将报告中的 `gpu_iterations` 原样传给各档 `--gpu-iterations`。CLI 不合法、重复、缺值或互斥会在建窗前报告参数并退出 `2`；运行错误退出 `1`。

报告并排保留应用提交的间隔/flags、DXGI HRESULT 和可空的 PresentMon `pmSyncInterval`；使用 `--presentmon-csv` 才会尝试采集并按 PID、链地址、QPC、顺序关联。缺行或歧义不填 0。队列在途数是 fence 代理，GPU ms 是被时间戳包围的合成工作量，二者都不是显示扫描证据。`fastsync` 只提交 `Present(0,0)`，不请求 tearing，也不是 Mailbox / 原生 Fast Sync。

### M6.5 无焦点验证

- 运行 `FPSVRRTestbed.exe --headless --self-test --sync-mode vsync_off --keepalive budget --msaa 1`；把 `budget` 分别改为 `off`、`legacy` 复查对照。`keepAlive.paced_interval` 单列应用 Present 的尝试、结果、跳过原因及超过刷新周期的间隙统计，和校准/不定频烟测分开。遮挡或不支持 tearing 则报告未验证。
- 运行 `FPSVRRTestbed.exe --headless --capture-screenshots build/shots-m65-verify --capture-m65-fixtures --msaa 4`，随后用 `python tests/check_m65_images.py build/shots-m65-verify`（Pillow / NumPy）计算颜色与 ID 掩码差分。CT 和 T 独立检查，当前均保留 `CULL_MODE_NONE`。
- 如需复跑独立背剔成本对照，设环境变量 `VRR_M65_PROFILE=1` 后运行上述截图命令。`m65_agent_profile.json` 记录每阵营 NONE/BACK 各三组 10,000 帧的干员 pass 时间戳、PS 调用及整场景/CPU 代理；不含 UI、合成负载或物理显示时间。

## PresentMon 和 OSLTT 实测

1. 安装 PresentMon Console 2.4.1（默认查找 `C:\Program Files\Intel\PresentMon\PresentMonConsoleApplication\PresentMon-2.4.1-x64.exe`）。在「测量」启动 5 秒后台采集。若 ETW 权限不足，以具有采集权限的账号运行或由有权限的 PresentMon 独立抓取。原始 CSV、汇总 CSV/JSON 位于报告根目录。
2. 核对采集的是本进程，同时记录刷新率、同步模式、低延迟配置及负载；检查 `Independent Flip` 比例和显示间隔，不以无 UI 直接推断翻转模式。未采得的统计保持空白，不当成零。
3. 将 OSLTT 光电探头对准屏幕左缘光斑，用控制台手动测试位置、大小与冷却，再关闭界面并使用接入 OSLTT 的输入设备重复触发。探头测量的点击到光子时延与 Reflex 的模拟开始到 GPU 渲染结束不同，不可互换。

## 双盲实验

选择 2AFC（二选一判断哪段更顺滑）或 ABX（判断 X 更接近 A 还是 B），并选择含约 20% 相同刺激对照的 24 或 30 轮。程序随机分配条件。每段先显示 2.5 秒纯黑，再以不区分条件的节奏倒计时 3 秒，移动靶固定在最左侧（约 0.20 m）；正式播放从该相位平滑启动。结束后才显示匿名投票，可给 A/B 各打 1–7 分；仅全部完成后出现条件统计。没有逐轮、逐段关联的真实动画误差时不做评分回归。

- **帧率对比**：在共享同步与波动模式下双盲对比两个目标帧率（如 360 与 240 FPS），A/B/X 及投票界面不显示条件身份。
- **追头跟枪**：选近距或中距移动靶，沿用 CS2 鼠标灵敏度。倒计时可预瞄、不计分；正式片段内准星命中头部时变金色，连续命中提高得分倍率。结果汇总比较得分、锁头时间占比与角度 RMS 误差。

| 预设 | 对照因素 |
|---|---|
| Exp-1 | 恒定帧时间，VRR 设定对照固定 VSync。 |
| Exp-2 | 紧凑抖动，VRR 设定对照允许撕裂。 |
| Exp-3 | 宽尾抖动，VRR 设定对照允许撕裂。 |
| Exp-4 | 紧凑抖动加 20 ms 卡顿，VRR 设定对照固定 VSync。 |
| Exp-5 | 宽尾、GPU 工况加 33 ms 卡顿，VRR 设定对照模拟 Fast Sync。 |

预设按连接显示器的刷新率缩放。应用可改变提交和步调，但不能保证切换显示器或驱动的物理 VRR 开关：固定 VSync 的 CPU 步调使用刷新周期模拟，Fast Sync 不等于驱动原生模式。正式测量务必用显卡控制面板及显示器 OSD 核验实际状态。AMD Anti-Lag 2 已集成官方头文件并验证 Mock／非 AMD 回退，尚未在 AMD 实卡上测量。单显示器结果不宜外推到其他面板、驱动或人群。

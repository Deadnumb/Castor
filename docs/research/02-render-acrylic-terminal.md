# Castor 渲染 · 内存 · 终端引擎深水评审报告（Round 1）

> 评审对象：SPEC.md §1.3 / §3.2 / §3.3 / §4 Phase 1 四条红线（≤20MB 空载、GPU 120fps 锁帧、原生真亚克力、0 错位 0 闪烁终端）
> 评审口径：API 级查证 + 逐项量化拆账；所有"实锤"结论附来源，所有"待实测"结论标注为实验假设
> 本机环境：Windows 11 Pro 23H2（Build 22631）、RTX 4060 Laptop + Intel UHD 核显（Optimus 混合显卡）+ 两个虚拟显示器 → 恰好是"混合刷新率/混合显卡"问题的现实样本机

---

## 0. 先把账算清楚：三个口径，否则 20MB 死线是一笔糊涂账

### 0.1 任务管理器"内存"列到底计什么

- 任务管理器"进程"页的**内存列 = Private Working Set（专用工作集）**，只含本进程独享的、当前驻留物理内存的页；共享内存（映射字体文件、系统 DLL 代码页）**不计入**。
- 关键事实：**D3D11 默认纹理/交换链表面在独立显卡上落在 VRAM，不计入 Private Working Set**；在 Intel 核显（UMA 架构）上，VRAM 就是系统内存，表面**会真实计入进程私有 commit/工作集**。这是 20MB 死线成与败的分水岭，必须实测确认（本机 RTX4060 + Intel UHD 恰好两种都有）。
- 任务管理器的"GPU"页有独立的"专用 GPU 内存"列，与 20MB 死线无关，但产品若被用 4K 屏拷问也要有账可报。

### 0.2 "空载"必须白纸黑字定义

SPEC 说"空载 = 不启动 Agent 子进程、未打开懒汉模块"。但窗口尺寸/DPI 缩放/显示器分辨率没定义，而这个变量决定 0~95 MiB 的差距（见 §2）。**建议写入验收口径：空载 = 单窗口、终端网格 100×30 cell @16px（1600×480 客户区）、单 1080p 屏、桌面静止、无 Agent 子进程。** 另设一条独立红线：4K 全屏下 Private Working Set 与 VRAM 各报多少（不硬套 20MB，避免自欺）。

### 0.3 本机实测事实（写报告当天验证）

- `C:\Windows\System32` 下**没有** `conpty.dll`、**没有** `OpenConsole.exe`；本机 ConPTY 宿主是系统 `conhost.exe`，版本 10.0.22621.4745。
- 含义：系统 conhost 的 VT 能力冻结在 23H2 维修级别，**没有 Mode 2026（Synchronized Output）**、没有 1.22 新宿主的高吞吐/高保真 resize。SPEC 担心的"旧版系统 conpty.dll vs 自带新版 OpenConsole 的巨大差异"在本机得到证实，且比想象更严重——系统根本没有独立 conpty.dll 可换，出路是**捆绑官方 MIT 许可的 OpenConsole.exe + conpty.dll 自托管**（WezTerm/Contour/Rio 先例）。

---

## 1. 致命死角（Showstoppers — 不提前解决必翻车）

### S1. 交换链表面是 20MB 死线的最大变量：独显虚惊、核显必爆、4K 必爆

- 3 缓冲 RGBA8 交换链表面：1080p = 23.7 MiB，2K(2560×1440) = 42.2 MiB，4K(3840×2160) = 94.9 MiB。
- **独立显卡（RTX4060）**：表面在 VRAM，私有工作集不受影响 → 20MB 达标；但 **Intel UMA 核显**：表面计入进程私有 → 1080p 三缓冲一开就吃掉 23.7 MiB，**任何工程技巧都救不回 4K 核显全屏**（66.4 MiB@2缓冲 / 94.9 MiB@3缓冲，一个交换链就把死线击穿 3~5 倍）。
- 另一重雷：**Optimus 混合显卡笔记本上选错适配器** → DWM 跨适配器拷贝（CPU 侧 staging 副本计入私有 + 每帧拷贝掉帧）。必须按窗口所在显示器的输出归属选择 `IDXGIAdapter`（本机三个显示器分属三块适配器，正是典型雷区）。
- 结论：死线**可达成，但只在"默认窗口口径 + 窗口尺寸化交换链 + 2 缓冲"的组合下**；必须同时向 SPEC 补充"4K 全屏例外口径"（详见 §2.4）。这是航空航天式的"先在纸上把包线画出来"，避免开发到一半才发现 4K 用户直接击穿。

### S2. DWMWA_SYSTEMBACKDROP_TYPE 的失焦褪色不可关闭 —— 官方 API 的白纸黑字

- MS 官方文档原文：Acrylic"**在窗口失去焦点时，系统会使其褪色并回退为纯色**（by design，无任何开关）；动画类窗口褪色更明显"。这是 DWMWA_SYSTEMBACKDROP_TYPE 全家族（AUTO/MAINWINDOW/TRANSIENTWINDOW/TABBEDWINDOW）的默认行为。
- 后果：Castor 若做多顶层窗口（类似 VSCode 多窗），非活动窗口直接变灰黑；"多窗口都保持真亚克力"无法用官方 API 满足。
- 三选一兜底：① 接受系统动效（单窗口内多面板分屏不受影响，因为面板失焦 ≠ 窗口失焦）；② 切到 `SetWindowCompositionAttribute`（失焦可保持，但另有 S3/S7 的坑）；③ 窗口壳层用 Windows.UI.Composition `HostBackdropBrush` 自绘（失焦完全可控，但自定义模糊开销见 §3.1）。

### S3. ClearType 子像素渲染在透明表面必发虚/绿边 —— 微软官方认定

- ClearType 假设文字下方的背景像素颜色已知且不透明，据此做 RGB 三通道独立覆盖率混合；**画在透明/半透明表面上（亚克力玻璃的典型场景），边缘一定出现彩边/发虚**（微软官方文档确认）。
- 红线：亚克力透明区上的文字**必须用灰度抗锯齿**（DirectWrite `DWRITE_TEXT_ANTIALIAS_MODE_GRAYSCALE` / 图集按 R8 单通道覆盖率生成）；只有"先铺不透明 cell 背景再写字"的区域才允许 ClearType 掩膜图集（R8 三倍宽取样 RGB 三通道）。
- 叠加：**拖拽缩放动画期间字符处于非整数像素位置，ClearType 同样失效发糊**。结论：Phase 1 默认全局灰度 AA（终端场景完全够用，Windows Terminal 同样提供 gray 选项），ClearType 作为"不透明面板+静止+整数像素"的后续可选开关。

### S4. ConPTY 是"重写引擎"不是管道：默认非透传 + 吞吐上限 + 老 conhost 无 2026

- ConPTY 内部维护自己的 VT 状态机并**重新渲染/重写输出流**，第三方终端收到的不是应用原始字节。历史上由此产生序列顺序/截断 bug（微软自己的 issue #4116 等）；**DCS 序列至今不透传**（#17313）。
- 吞吐：2021 年第三方实测系统 conhost ConPTY ≈ 1.8 MiB/s、Windows Terminal 自带 OpenConsole ≈ 2.4 MiB/s（对比 Linux pty 10~20 MiB/s）。Windows Terminal 1.22 的新宿主把**纯文本吞吐提高最多 16 倍、重度 VT 提高约 2 倍**——但**只有捆绑新版 OpenConsole 才拿得到**，系统 conhost 每半年才随 Windows 大版本动一次。
- `ResizePseudoConsole` 异步竞态实锤（微软 #20876：resize 后紧接的首条命令仍看到旧尺寸）；TUI 应用在 alt-screen 下收到 resize 后要自己重绘，**没有 Mode 2026 包裹就必闪**；而 2026 仅 OpenConsole ≥1.23（2025-04）实现，本机 22621 conhost 没有。
- 结论：**必须捆绑自带 OpenConsole（MIT、官方允许，WezTerm/Contour/Rio/VSCode 均为先例）**，并自行实现 2026 检测与转发。这是终端红线的前置条件，不是可选项。

### S5. 混合刷新率 + 混合显卡：120fps 在"本机"上不是白拿的

- Windows 10 2004+ 的 DWM 不再锁最低刷新率；Win11 24H2 起按显示器独立合成调度，但**240Hz+60Hz 组合仍有社区实测卡顿报告**，且**横跨两个显示器的窗口按两屏刷新率的最大公约数合成**（120+60 跨屏 → 60）。
- 本机是 RTX4060+Intel+虚拟显示器三适配器环境，默认适配器选错就是跨适配器拷贝。Phase 1 必须在**同一台验收机上**做：120Hz 单屏主测 + 120/60 混合实测 + 窗口不跨屏的布局约束。

### S6. 内存大头不在 GPU 图集，而在 scrollback 逻辑行

- 常见误判是"字体图集最吃内存"。实测模型（§2）表明：图集在 GPU 侧且可控（分片后 MB 级）；真正计入私有工作集的滚动缓冲才是大头——5000 行 × 200 cell ≈ 2~5 MiB（紧凑编码），全量 cell 网格 16 B/cell 的朴素实现会到 16 MiB 直接出局。**scrollback 必须是"文本 runs + 样式 runs + 惰性 wrap"编码，上限按 cell 数封顶（默认建议 ≤ 8 MiB）**。

### S7. 无边框自绘 + 系统亚克力 + Snap Layout 的三体问题

- `SetWindowCompositionAttribute` 路线的模糊在**首次 DComp Present 后破裂**有实锤（Zed gpui issue #221），说明它与 `CreateSwapChainForComposition` 的合成路线天生相冲；DWMWA_SYSTEMBACKDROP_TYPE 路线没有此问题。
- 无边框窗口若丢掉 `WS_THICKFRAME` 或错处理 `WM_NCHITTEST`，Win11 Snap Layouts/拖拽停靠直接失效；自绘圆角若用 `SetWindowRgn` 裁剪会把系统 backdrop 一起裁掉——必须用 DWM 扩展边框（`DWMWA_BORDER_COLOR` + 扩展 frame）+ 系统圆角（`DWMWA_WINDOW_CORNER_PREFERENCE`），或由合成层做圆角遮罩。

---

## 2. 内存逐项精算表（Private Working Set 口径）

### 2.1 空载基线逐项拆账

| 项目 | 私有内存量级 | 说明 |
| --- | --- | --- |
| EXE 镜像私有页 + CRT/堆 | 1.5 ~ 3.5 MiB | 静态链接 CRT；禁用 iostream/RTTI 膨胀项 |
| 窗口 + GDI/DWM 元数据 | 0.5 ~ 1.5 MiB | 加 `WS_EX_NOREDIRECTIONBITMAP` 免 GDI 重定向位图 |
| D3D11 设备/上下文 + 驱动 UMD 私有 | 2 ~ 10 MiB | 驱动差异巨大；shader 编译缓存另计（首次） |
| DirectComposition 设备 + visual 树 | 0.5 ~ 1.5 MiB | 设备要求 `BGRA_SUPPORT + PREVENT_INTERNAL_THREADING_OPTIMIZATIONS` |
| DXGI 交换链表面 | 见 2.2 | 独显→VRAM 不计私有；UMA 核显→计入私有 |
| DirectWrite 进程内缓存 | 0.5 ~ 2 MiB | 字体文件是共享 section 映射，不计私有 |
| 字形图集 | 见 2.3 | 独显→VRAM；UMA 计入私有 |
| 终端逻辑行 ring + 活动屏网格 | 2 ~ 8 MiB | 活动屏 200×60×8B 仅 96 KiB；scrollback 是大头 |
| 布局树 / 会话索引 / ThemeTokens | < 1 MiB | POD 结构，天然廉价 |
| ConPTY 宿主 | 0（独立进程） | conhost.exe / OpenConsole.exe 不计入主进程 |
| **合计（独显 1080p 默认窗）** | **≈ 7 ~ 24 MiB，预期 P50 ≈ 12 MiB** | 达标但贴近，需 2.4 的纪律守住 |
| **合计（UMA 核显 1080p 默认窗）** | **≈ 13 ~ 30 MiB** | +6 MiB 表面（2 缓冲窗口尺寸化） |
| **合计（UMA 核显 4K 全屏）** | **≈ 70 ~ 120 MiB** | 不可救 → 必须缓冲像素上限策略 |

### 2.2 交换链表面精算（RGBA8，DXGI 3/2 缓冲）

| 尺寸 | 3 缓冲 | 2 缓冲 | 备注 |
| --- | --- | --- | --- |
| 100×30 cell @16px = 1600×480 | 9.2 MiB | 6.1 MiB | 建议的"空载验收窗口" |
| 1080p 全窗 | 23.7 MiB | 15.8 MiB | |
| 2K (2560×1440) | 42.2 MiB | 28.1 MiB | |
| 4K (3840×2160) | 94.9 MiB | 63.3 MiB | 独显落 VRAM；核显必爆 |

### 2.3 字形图集精算（懒加载曲线）

| 阶段 | 内容 | R8 灰度图集 | 备注 |
| --- | --- | --- | --- |
| 冷启 | ASCII 可打印 ~700 字形 @16px | ~0.2 MiB | 256×512 单页 |
| +拉丁扩展/制表符 | ~1200 字形 | ~0.3 MiB | 512×512 页 |
| +CJK 常用 3500 字 @16px | 16×16/字 | ~0.9 MiB | 按需分片 2×1024² |
| +CJK @32px（大字号皮肤） | 32×32/字 | ~3.5 MiB | 7000 字 = 7 MiB |
| +Nerd Font ~9k 字形 @16px | | ~2.3 MiB | 全部按需加载 |
| +彩色 Emoji（COLRv1 光栅缓存） | RGBA 1024² | ~4 MiB/片 | 每字形 32px≈4 KiB；500 个 ≈ 2 MiB |
| 全量最坏情况（全 CJK 70k+全 emoji） | | > 60 MiB | **绝不预加载**；GB18030 全集不驻留 |

图集结论：分片按需 + 空闲回收下，**常驻 < 4 MiB 且主要落 VRAM**；真正要防的是"手滑加载了全量 emoji/CJK"这种一次性大分配。

### 2.4 十条压榨手段（每条写明省什么）

1. **交换链 2 缓冲 + 严格按客户区 `ResizeBuffers`**：核显 1080p 省 7.9 MiB；4K 场景是唯一可行的救法。
2. **BackbufferPixels 上限**（建议 ≤ 1600×900 等价）：超大窗口先拉伸后重栅格，核显 4K 省 50~90 MiB，杜绝 OOM 级分配。
3. **R8 单通道灰度图集 + per-instance 颜色**：文字颜色走实例数据，图集与主题解耦，省掉整套彩色文本缓存；灰度 AA 同时规避 S3。
4. **图集分片（1024² 页）+ 虚拟大页 + 空闲回收**：常驻从"全集 60 MiB"压到"热区 < 4 MiB"。
5. **复用单个 DirectWrite factory/font collection/text format**：避免每会话重建（每次重建 0.5~2 MiB 私有碎片）。
6. **不用 D2D 渲染目标**（只调用 DWrite 光栅化进图集）：省 D2D effect 上下文约 10~20 MiB。
7. **scrollback 紧凑编码 + cell 数封顶**：省 5~15 MiB（S6）。
8. **不初始化 IME/emoji fallback/COLR 渲染路径**，直到首次遇到对应输入：冷启省 1~3 MiB。
9. **静态链接 CRT + 关闭不需要的运行时**：EXE 私有页 3.5→1.5 MiB。
10. **禁用 D3D11 debug layer / 驱动 PIX 标记**：省 2~5 MiB 驱动侧私有。

### 2.5 死线结论（对 SPEC 的修正性建议）

- **独显 + 默认窗口口径：20MB 可达，目标 10~15MB 现实**（P50 约 12 MiB）。
- **核显/混合显卡：必须 1+2 两条手段全上，才在默认窗口口径下达标**。
- **4K 全屏必须单列口径**：独显下私有仍 ≤20MB（表面落 VRAM），核显下物理不可能 → 建议 SPEC 补充"4K 全屏在核显上允许 ≤ 40MB 或启用 BackbufferPixels 上限"的白名单条款，否则这是条注定违约的红线。

---

## 3. 暗坑全清单与最优解法

### 3.1 真亚克力三路线对比与拍板

| 路线 | 官方状态 | 失焦行为 | 拖动/性能 | 驱动差异 | 圆角/Snap | 判定 |
| --- | --- | --- | --- | --- | --- | --- |
| ① `DwmSetWindowAttribute(DWMWA_SYSTEMBACKDROP_TYPE=DWMSBT_TRANSIENTWINDOW)`（Win11 22621+） | 官方文档 | **失焦自动褪成纯色，不可关**（S2） | DWM 实现并缓存模糊，拖动开销低，无 30fps 实报 | 无（DWM 侧统一实现） | 系统圆角自动、Snap 正常 | **Phase 1 主路线** |
| ② `SetWindowCompositionAttribute(ACCENT_ENABLE_ACRYLICBLURBEHIND)`（Win10 1803+） | 未文档化 | 失焦可保持（唯一优势） | 拖动期间模糊失效/变纯色有实报（Riverar/DevExpress） | 22000.100 曾全体失效变不透明；老 iGPU 降级 | 需自绘圆角；与 DComp Present 相冲（gpui #221） | 不进入产品代码，仅作兼容实验 |
| ③ Windows.UI.Composition `HostBackdropBrush` + `GaussianBlurEffect` + `DesktopWindowTarget` | 官方（Win10 1803+） | 完全可控 | 自定义模糊每帧重算，4K 全窗拖动开销高，需自降级 | 无 | 合成层圆角遮罩，Snap 需自处理 | 失焦保持需求的备胎（只做壳层区域） |

拍板：**路线①为主**——零自研代码、驱动无关、DWM 缓存模糊（静止时接近 0 开销）、自动圆角。失焦褪色通过设计消化：单窗口多面板分屏下"面板失焦≠窗口失焦"，主窗口聚焦时所有面板都是真亚克力；窗口级失焦褪色是 Win11 全系统设计语言（所有 UWP 应用一致），可接受。若后续产品坚持"失焦也保持"，对**窗口壳层**（面积小）启用路线③，终端面板保持不透明——既保住失焦视觉，又躲开 4K 全窗模糊开销。

**合成管线配套（API 级清单）**：

- 交换链必须 `DXGI_ALPHA_MODE_PREMULTIPLIED`，Clear 为 `(0,0,0,0)`，亚克力区域保留透明、文字区域先铺半透明/不透明底色，系统 backdrop 才会透出；`DXGI_ALPHA_MODE_IGNORE` 的不透明交换链会把 backdrop 完全盖死。
- `CreateSwapChainForComposition` 强制 `FLIP_SEQUENTIAL + DXGI_SCALING_STRETCH`；设备创建必须带 `D3D11_CREATE_DEVICE_BGRA_SUPPORT`，合成多线程使用时按微软官方示例带 `PREVENT_INTERNAL_THREADING_OPTIMIZATIONS`。
- RDP/省电模式/Windows 10 下 backdrop 会静默禁用或降级——渲染路径必须容忍"没有 backdrop 也正常显示"。

### 3.2 120fps 锁帧、按需渲染与混合刷新率

**管线**：`CreateSwapChainForComposition` + `DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT` + `SetMaximumFrameLatency(2)`。帧循环：等 waitable → 只提交脏单元格实例数据 → `Present(0,0)`。DWM 合成交换链天然无撕裂（vsync 合成），waitable 把排队深度锁在 2 帧内（120Hz 下输入到上屏延迟 ≈ 8~16ms）。

**静止 0% GPU 的真相**：不 Present 就不合成（DWM 只重合成 dirty 区域），GPU 与 DWM 双空闲。按需渲染 = 脏单元格驱动 Present，绝不是"没东西也要 120 帧空转"。

**动画帧节奏（120/144/240 通用）**：

- 用 `DwmGetCompositionTimingInfo` 读 `rateRefresh + qpcVBlank`，推算下一 vblank 时间戳，`CreateWaitableTimerEx(HIGH_RESOLUTION)` 对齐节拍（误差 μs 级）。
- `DwmFlush` 是"等 DWM 画完"的强对齐手段（vblank 后 60~120μs 唤醒），**当校准/遥测用，不放进每帧热路径**（会多一帧延迟）。
- 锁帧策略建议："对齐目标显示器刷新率上限，下限 120"——144Hz 屏跑 144、240Hz 屏跑 240（或 120 的整数因子），不硬编码 120 去和 144Hz 打架。

**混合刷新率**：Win10 2004+ DWM 不锁最低刷新率；24H2 起 per-monitor 调度，但 240+60 组合仍有社区卡顿实报；**跨屏窗口按公约数合成 → 布局上禁止单个窗口跨显示器**。Phase 1 验收机 = 本机（120Hz 屏 + 60Hz 虚拟屏），正好做专项。

**吐字/颜色渐变 0 整屏重绘**：

- 每 cell 一条实例（位置/UV/颜色 RGBA/alpha），动态实例缓冲 `Map(DISCARD)` 只更新脏区间；整屏一次 draw call（图集纹理数组）。
- 颜色过渡：数据模型保持目标色，渲染层对**受影响的 cell** 做 120ms 插值，每帧只写几十字节到实例缓冲——不重新排版、不重新栅格化字形、不触碰其他 cell。
- 字符淡入：per-cell alpha 同样只动实例数据。60wpm 打字 ≈ 每秒 50 cell 变化，开销可忽略；1000 cell 同时动画 ≈ 1000 quad，任何现代 GPU < 0.5ms。

### 3.3 ConPTY 深坑清单与根治方案

| 坑 | 实锤 | 根治 |
| --- | --- | --- |
| 双翻译/重写输出流 | 微软 issue #4116 序列乱序；DCS 不透传 #17313 | 捆绑新版 OpenConsole（1.22 起直接 API→VT 翻译 + passthrough 模式） |
| 吞吐上限 | 老 conhost ≈1.8 MiB/s；新宿主纯文本最高 16× | 自带 OpenConsole + 客户端节流 + 只增量提交可见帧 |
| Resize 异步竞态 | #20876 首条命令见旧尺寸 | resize 防抖（100~200ms 合并）+ 拉伸补偿 + 2026 |
| 无 2026 | 仅 OpenConsole ≥1.23（2025-04）；本机 22621 无 | 捆绑新版；客户端 `DECRQM ?2026$p` 探测并转发放行 |
| TUI 缩放闪烁 | alt-screen 应用 resize 后自绘期间必然闪烁 | 2026 begin/end 包裹帧提交 + 旧 framebuffer 拉伸补偿 + alt-screen 禁止 reflow |
| 版本漂移 | 系统 conhost 随 Windows 大版本半年一更 | 跟随 OpenConsole 月度 release 自更新（安全补丁义务） |

落地细节：自托管方式 = 直接拉起 `OpenConsole.exe --headless` 对接管道（伪 ConPTY），或继续走 `CreatePseudoConsole`（系统 conhost）+ 白名单切换自托管。Phase 1 建议先做自托管 A/B 对照（E5），以实测吞吐/竞态数据决定默认路径。

### 3.4 Reflow 与逻辑行模型（0 错位 0 闪烁的真相）

- **存储与显示分离**：scrollback 存"文本 runs + 样式 runs"（原始逻辑行），显示行是 resize 时惰性 wrap 的产物（Ghostty 同款架构）。**永不改写原始数据 → 结构性消灭"resize 后内容错乱"**。
- **grapheme cluster 是强制门槛**：CJK 宽字符占 2 cell、ZWJ emoji 占 2 cell、组合字符 0 cell 并入前簇。注意 Windows Terminal 直到 1.22 才补上 grapheme cluster 支持——这是本领域公认的高成本死角，自研内核第一天就要按 UAX #29 分段建模。
- 光标锚点：以 cluster 偏移存储，resize 后映射到新 wrap 位置；选区：buffer 坐标锚定 cluster 起止。
- `DECAWM` 边界 pending-wrap、宽字符被截断的半宽占位，是 reflow 的经典 bug 温床，必须入模糊测试矩阵。
- **alt-screen 铁律：不 reflow，只 resize**；配合 2026 + 拉伸补偿（旧 framebuffer 先缩放显示，等应用新帧到达再替换），TUI 疯狂拖分屏才可能 0 闪烁。
- 线程模型：解析线程写逻辑行 arena（单生产者），渲染线程读脏单元格快照；120fps 渲染绝不碰解析锁。

---

## 4. 终端内核选型拍板与 Phase 1 极限压测实验设计

### 4.1 三方案客观对比

| 方案 | VT 兼容性 | scrollback/reflow | 工作量 | 风险 |
| --- | --- | --- | --- | --- |
| 纯 C++26 自研 | 取决于投入：状态机 2~4 周、screen+reflow 4~8 周、兼容打磨 8~16 周，合计 3~6 人月到"不乱排"，之后是长期维护成本 | 需自建（成本最大头） | 最大，但内存/集成 100% 可控，与 arena 设计一体 | 兼容性长尾（DCS/OSC 全家、各终端 60 年积累） |
| `libghostty-vt` 1.0 | C ABI 稳定版（2026-11 发布）、SIMD 解析、JetBrains 12.5M 用户/月活级验证 | **内置** | 最小（只写 ConPTY 接入层 + 渲染消费层） | 构建依赖 Zig（官方预编译 release 可绕开）；ABI 年轻（1.0 刚发布）；不含 ConPTY |
| `libvterm` | 老牌 C89 状态机 | **无** scrollback/reflow/装饰 | 中 | neovim 2025 年已弃用换 libghostty-vt（#33155）——行业已在用脚投票 |

**拍板建议（与 SPEC §3.3 一致的增强版）**：双轨并行——

- **保底轨**：Phase 1 以 `libghostty-vt` 1.0 交付"一定能用的终端"，同时作为 reflow/VT 行为的黄金参照（其测试集开放可用）。
- **自研轨**：纯 C++26 内核按 §3.4 模型同步开发。
- **出口裁决**（硬指标，写入 Phase 1 验收）：自研内核 ① 通过 esctest/vttest 关键子集且通过率 ≥ libghostty-vt；② Claude Code/Codex/PowerShell/bash/vim/tmux/btop 六实测 0 错位；③ 内存低于 libghostty-vt 方案 ≥ 2 MiB。三条全过才在 Phase 2 切自研，否则保留 libghostty-vt——SPEC 已预留接口隔离，切换无成本。
- 风险对冲：`libghostty-vt` 1.0 ABI 刚发布一个月，Phase 1 必须压测其 Windows/ConPTY 路径与内存基线（E5/E6 顺带完成）。

### 4.2 Phase 1 极限压测实验设计（全部在本机跑，数据说话）

**E1 内存记账真相表**（对应红线 1）

- 矩阵：3 分辨率 × 2 适配器（RTX4060 / Intel UHD，显式 `EnumAdapters` 选择）× {2,3} 缓冲 × 图集阶段。
- 工具：`GetProcessMemoryInfo`（PrivateUsage/WorkingSetPrivate，100ms 采样 30s，P50/P99）+ `DXGIQueryVideoMemoryInfo`（VRAM 分列）+ 任务管理器人工核对。
- 出口：默认窗 1080p 独显 P50 ≤ 15 MiB、P99 ≤ 20 MiB；输出"私有 vs VRAM 记账表"作为 SPEC 口径修订依据（§2.5）。

**E2 图集台阶实验**：依次注入 ASCII→拉丁→3500 CJK→NerdFont→1000 emoji，记录内存台阶与分片回收曲线；出口：常驻 < 4 MiB、单阶段分配 < 4 MiB。

**E3 亚克力矩阵**（对应红线 4）：三路线 × {聚焦/失焦/最小化恢复} × {静止桌面/背景播视频+拖动} × {RTX4060/Intel} × {圆角/Snap}；工具：截图对照 + PresentMon 拖动帧率。出口：路线①失焦观感接受 + 拖动 ≥ 100fps + 无驱动差异故障。

**E4 120fps 锁帧**（对应红线 2）：打字喷发/分屏拖拽/颜色渐变三场景，PresentMon 测帧间隔 P95 ≤ 8.9ms（120Hz）；静止 60s Present 计数 = 0、GPU 占用 0%；120+60 混合双屏专项；`DwmGetCompositionTimingInfo` 节拍误差 < 1ms。

**E5 ConPTY 对决**：系统 conhost vs 自带最新 OpenConsole：10MB 纯文本/重度 VT 吞吐、#20876 resize 竞态复现、2026 探测与转发、vim/btop/Codex-TUI 连续随机 resize 闪烁计数。出口：自带版吞吐 ≥ 4× 系统版；2026 开启后闪烁 = 0。

**E6 Reflow 折磨测试**（对应红线 3）：中英混排+表格+ANSI 进度条+ZWJ emoji+组合字符样本，随机宽度 40~200 cell 连续 resize 10k 次，输出与 libghostty-vt 参考逐 cell diff。出口：0 diff、0 行丢失、选区/光标锚点回归通过。

### 4.3 与 SPEC 验收红线的映射与口径修正请求

- 红线 1：按 §0.2 补"空载窗口口径"定义；按 §2.5 补"4K 核显白名单条款"。
- 红线 2：改为"对齐目标显示器刷新率、下限 120"；禁止单窗口跨显示器。
- 红线 3：前置条件 = 自带 OpenConsole + 2026；alt-screen 与主屏分开验收。
- 红线 4：明确"真亚克力 = DWM 系统 backdrop（路线①）"，失焦褪色为系统设计语言。

---

## 附录：核心来源

- MS Learn：`DwmSetWindowAttribute` / `DWMWA_SYSTEMBACKDROP_TYPE`（失焦褪色为系统行为）— learn.microsoft.com/en-us/windows/win32/api/dwmapi
- MS Learn：`CreateSwapChainForComposition`（FLIP_SEQUENTIAL/SCALING_STRETCH 强制、设备创建注意事项）
- MS Learn：`DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT`（支持 composition 交换链）、`SetMaximumFrameLatency`
- MS Learn：DirectWrite 渲染模式与 ClearType（透明表面子像素渲染问题）
- Raymond Chen：ClearType 对透明背景的彩边问题（devblogs.microsoft.com/oldnewthing）
- kichwacoders：Windows 终端吞吐基准（ConPTY vs PTY，2021，github.com/Kichura/kichwacoders）
- Windows Terminal 1.22 release 博客：新 ConPTY 宿主（吞吐最高 16×、resize/reflow 改进）
- microsoft/terminal：#4116、#17313（DCS 不透传）、#20876（resize 竞态）、#18826（Mode 2026 实现）
- microsoft/terminal docs：ConPTY API/`PSEUDOCONSOLE_PASSTHROUGH_MODE`
- Zed gpui issue #221：SetWindowCompositionAttribute 与 DComp Present 相冲
- riverar/win32-acrylic issue #2：Win11 22000.100 accent 全失效
- DevExpress ticket：accent 亚克力拖动时变纯色
- Ghostty 发布博客：libghostty-vt 1.0（C ABI、MIT、JetBrains 12.5M 月活）
- neovim issue #33155：弃用 libvterm、迁移 libghostty-vt
- Microsoft Q&A：WUC HostBackdropBrush + 透明交换链在 Win32 的合成方式
- PCMag 25915：DwmFlush 语义实测；Flaeri 博客：Win11 桌面 GUI 应用开发（DWM 边框/圆角/Snap 细节）

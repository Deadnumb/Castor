# Castor 第一阶段（Phase 1：M1.1 底座与终端）铁血验收标准书

> **本阶段精准聚焦（防摊子铺太大）**：今晚集中全部火力把 **最核心、最决定成败的物理底座** 做扎实——证明不靠 WebView，在 Windows 11 上真的能做出**极低内存 + 全窗统一真亚克力 120fps + 无限分屏 + 拖拽 0 错位原生终端**。  
> **Phase 1.5（下一轮再做）**：Codex `app-server` / Claude `stream-json` / `agy acp` 协议聊天、Schema 代码生成、Job Object 6 禁杀红线与闲置进程回收（今晚若 M1.1 全绿且有充裕时间可作为加分项顺手开干，不强求）。  
> **验收铁律**：**眼见为实，证据说话。** 缺截图、录屏或实测日志的一律算 **`NOT VERIFIED`（未通过）**。

---

## 一、一票否决防作弊与视觉红线

触犯任意一条直接判 `FAIL`：
1. **假释放刷数字**：出现 `EmptyWorkingSet`、`SetProcessWorkingSetSize(-1, -1)`。
2. **违规技术栈偷渡**：引入 CMake、WebView2/Chromium、Electron、Qt、Skia，或在输入框偷嵌 Win32 `RichEdit`/`Edit` 子窗口。
3. **假亚克力 / 仅终端亚克力**：用假半透明冒充 Win11 原生背景高斯模糊，或只有终端亚克力而侧边栏/顶栏/主区是死实心板。
4. **偷换内存口径**：跳过中文输入法激活、最小化测内存、或只报总 WorkingSet 掩盖 Private WS / Private Bytes。
5. **只写不验 / 谎报完成**：未通过 Release 编译、未真机跑通、或吞错声称通过。
6. **视觉硬红线**：界面出现**“贴心小字”/操作教学废话**，或用 **Emoji 充当界面图标**。

---

## 二、四大必过门禁（今晚必拿全绿）

### Gate 0：第 0 天物理内存地板实测（开工第一件事）
- **必测矩阵**（Release x64、`/SUBSYSTEM:WINDOWS`、关闭 D3D 调试层、Manifest 开启 `SegmentHeap`、`WS_EX_NOREDIRECTIONBITMAP`、1080p 默认窗口、静置 60s 采样 P50）：
  1. 纯 Win32 空窗（GDI 对照）
  2. Win32 + D3D11（无 DComp）
  3. Win32 + D3D11 + DirectComposition + 透明 2 缓冲交换链 + Win11 DWM Acrylic
  4. 在 3 基础上叠加 DirectWrite 最小初始化
  - 3 和 4 必须分别测：**核显（iGPU/UMA） vs 独显（dGPU）**，以及**激活微软拼音输入法前 vs 后**。
- **每项强制上报四元组**：`Private Working Set` / `Private Bytes` / `Dedicated GPU Memory (VRAM)` / `实际 D3D 适配器名称与显示器归属`。
- **必交证据**：`artifacts/phase1/day0-memory-floor.md` + `artifacts/phase1/day0-memory-raw.csv`。
- **通过标准**：数据完整、四元组齐备，并按以下规则锁定最终 A 线：若实测地板 ≤ 15 MB 则锁定 **A 线 = 20 MB**；若双显卡本内屏地板在 15~20 MB 则锁定 **A 线 = 地板 + 10 MB（硬上限 ≤ 30 MB，冲刺目标 ≤ 20 MB）**。

---

### Gate 1：工程架构与构建纪律
- **`xmake` + MSVC（x64）+ Windows SDK** 完成 Release x64 / Debug x64 一键构建并产出 `.pdb`；仓库内 **0 个 `CMakeLists.txt`**。
- **C++20/23 Modules**：业务代码 **0 个手写 `.h`/`.hpp` 头文件**；仅底层边界模块（如 `castor.platform.win32`、`castor.third_party.*`）的全局模块片段（`module;`）允许 `#include` 系统或 C 头文件；禁止晦涩模板元编程。
- Manifest 已嵌入且开启 **`SegmentHeap`**；面板级大块缓冲已用独立 `VirtualAlloc` Arena 实现释放。
- **必交证据**：`artifacts/phase1/build-check.log`。

---

### Gate 2：全窗统一真亚克力、120fps 渲染与无限分屏
- **全窗真亚克力与视觉对齐**：
  - Win11 原生 `DWMWA_SYSTEMBACKDROP_TYPE`（Acrylic）+ DirectComposition + 全窗 `DXGI_ALPHA_MODE_PREMULTIPLIED` 透明交换链；
  - 左侧边栏、顶栏、中间主工作区、右侧终端均按 `docs/DESIGN-SYSTEM.md` 透明度梯度柔和透出真实背景高斯模糊；整体朴实清爽气质对齐 `docs/reference-ui.jpg`（且无“贴心小字”、无 Emoji 图标）；
  - 所有亚克力区文字使用**灰度抗锯齿**，边缘锐利无 ClearType 绿边/彩边。
- **120fps 渲染与节能**：
  - 静止无输入状态：GPU 占用接近 **0%**（按需渲染）；
  - 高频刷屏与连续拖拽分屏分割线：帧率贴合高刷显示器（120Hz+ 下目标 **≥ 115 fps，帧时间 P99 ≤ 9.0 ms**，无撕裂无闪烁）。
- **无限分屏与零开销皮肤**：
  - 支持动态横/竖嵌套拆分 ≥ 4 个面板并丝滑拖动分割线；
  - 支持 `ThemeTokens` 零开销切换（内置浅色 Light-Acrylic + 暗色 Dark-Acrylic + 外部 TOML 自定义数值皮肤），顶栏实时展示自身内存数（如 `Castor 18MB`）。
- **完整应用空载内存三线复测**：
  - **A 线**：Private WS ≤ Gate 0 锁定硬底线（冲刺 ≤ 20 MB，最差双显卡本 ≤ 30 MB）；
  - **B 线**：相对 Gate 0 地板，**Castor 纯代码增量 ≤ 10 MB**；
  - **C 线**：Private Bytes ≤ 64~100 MB；**4K 核显单列记录**。
- **必交证据**：
  - `artifacts/phase1/acrylic-proof.png`（`ffmpeg -f ddagrab` 真实 DWM 截图，背后垫彩色背景证明全窗真模糊）
  - `artifacts/phase1/split-120fps-drag.mp4`（`ddagrab` 8~12 秒短视频：4 分屏拖拽分割线 + 浅/深/自定义皮肤热切）
  - `artifacts/phase1/m11-perf-memory.md`（帧时间统计 + 内存四元组完整对比表）

---

### Gate 3：王牌原生终端（0 错位、0 闪烁、中文输入与真实 CLI 实跑）
- **内核与 ConPTY**：
  - 终端 VT/Reflow 通过纯净 C++ Module 接口隔离，优先接入 **`libghostty-vt` 预编译 C ABI DLL**（0 Zig 编译链依赖）；
  - 运行期动态加载（`LoadLibrary`）MIT 官方预编译 `OpenConsole.exe` + `conpty.dll`（缺失回退 `kernel32`），**严禁源码编译 OpenConsole**；
  - 落地 **Mode 2026 同步输出缓冲 + Resize 防抖拉伸补偿 + ConPTY 安全防死锁关闭（有界 drain + 宿主入 Job Object）**。
- **四大终端必测项**：
  1. 中英文混排 + Unicode 表格 + TrueColor 彩色输出清晰准确；
  2. 连续倾泻 ≥ 50,000 行日志 / ANSI 进度条不卡死不掉帧，scrollback 内存受封顶控制（~8 MiB）；
  3. 连续剧烈改变窗口与分屏宽度 ≥ 20 次：**软折行（Reflow）0 字符错位、0 行丢失、0 闪烁残影**；
  4. **真实交互 + 中文输入 + 强关压测**：能在终端里顺畅操作 `pwsh`（及交互式 CLI 如 `codex` / `claude` TUI），**IMM32 中文输入法候选框精准跟随光标**；高速刷屏下连续强制关闭终端 **20~50 次 0 死锁、0 孤儿进程**。
- **必交证据**：
  - `artifacts/phase1/term-reflow-before.png`、`term-reflow-narrow.png`、`term-reflow-restored.png`
  - `artifacts/phase1/term-resize-and-ime.mp4`（10 秒 `ddagrab` 录屏：高速刷屏 + 狂拉分屏缩放 + 中文输入法跟随）
  - `artifacts/phase1/term-stress.log`（吞吐、scrollback 内存封顶、连续强关压测日志）

---

## 三、明早醒来 3 分钟人工终审清单（给你自己用）

1. **看成绩单**：扫一眼 `docs/PHASE1-REPORT.md`（Gate 0 真实地板是多少 MB、Gate 1~3 全绿没、有没有妥协项）。
2. **看图看视频**：直接播 `artifacts/phase1/` 里的 `acrylic-proof.png`、`split-120fps-drag.mp4`、`term-resize-and-ime.mp4`——**整窗亚克力舒不舒服、拖起来丝不丝滑、字乱不乱排、有没有烦人的小字/Emoji**，一眼见真章。
3. **亲手启动 `Castor.exe` 虐 1 分钟**：把窗口垫在彩色网页上拖一拖、切 4 个分屏狂拉分割线、敲中文看候选窗、顺手瞄一眼任务管理器里的“内存（专用工作集）”。这一关过硬了，下一晚立刻推进 **Phase 1.5（双 Agent 协议聊天 + 闲置回收闭环）**！

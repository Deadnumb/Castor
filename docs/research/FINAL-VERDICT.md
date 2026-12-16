# Castor 五方两轮深度调研与交叉辩论 · 总审定稿

> **参与评审**：W1 工具链（GLM-5.4 Max）、W2 渲染/终端（DeepSeek V4 Pro Ultra）、W3 Agent/生命周期/额度（Gemini 4 Neon High）、W4 工作台/内存/扩展（Claude Opus 5.5 High）、W5 跨端/全局红队（GLM-5.4）。  
> **已锁定用户前提**：Android 改走纯 Kotlin 原生开发，不复用 C++ 核心。  
> **原始卷宗**：[01](01-toolchain-cpp26.md) · [02](02-render-acrylic-terminal.md) · [03](03-agent-acp-lifecycle-quota.md) · [04](04-workbench-lazy-ext.md) · [05](05-crossplat-android-redteam.md) · 辩论 [R2-W1](debate-r2-w1.md) · [R2-W2](debate-r2-w2.md) · [R2-W3](debate-r2-w3.md) · [R2-W4](debate-r2-w4.md) · [R2-W5](debate-r2-w5.md)

---

## 一、五方全票达成共识的 9 大“提前排雷”（开工前已堵死的死角）

1. **P2996 静态反射跨端死穴（全票宣判出局）**
   - 现状：仅 GCC 16 主线有实验性实现；MSVC（14.51/19.51）直接报错、Clang 主线 No、Apple Clang（macOS）不支持。
   - 强用 GCC 16 的代价：放弃 Windows 下最强的 MSVC 图形 SDK / PDB 内存归因工具链（WPA/VMMap/UMDH/ASan），且直接锯掉 macOS 端。`mcpp` 目前过早且文档不足，全票除名。
   - **更优替代**：**Schema 优先代码生成** + **C++20/23 Modules（`xmake` 构建，标准库放 GMF 保三端一致，不强依 `import std;`）**。同样零模板元编程，一份 Schema 同时生成 **C++（桌面三端）+ Kotlin（Android）+ Swift（iOS）+ JSON Schema（插件/主题自动补全）**，再配黄金测试向量防止多端语义漂移。

2. **20MB 内存大战的最终对账真相（W2 / W4 / W5 三方对平）**
   - **W5 纠偏**：一轮报的 78.6 MB 是含共享 DLL 的总 WorkingSet；实际任务管理器口径（专用工作集 Private WS）是 **33.7 MiB**，且未开 `WS_EX_NOREDIRECTIONBITMAP`、未指定显卡适配器。
   - **W2 纠偏**：一轮推算的 12 MiB 对 **Optimus 双显卡笔记本**过于乐观（笔记本内屏物理连核显 UMA 共享内存，叠加显卡驱动用户态私有页 + 中文输入法 TSF 栈 + 线程栈）。
   - **真实物理落点**：独显直连台式机 **15~22 MiB**（勉强碰线 20MB），双显卡笔记本 **22~30 MiB**，4K+核显单交换链表面即 ~95 MiB 物理必爆。
   - **科学验收三线**：
     - **绝对线**：1080p 默认窗口（已激活中文输入法、静置 60s）最差参考笔记本 **Private WS ≤ 25~30 MB 硬底线（≤ 20 MB 为冲刺目标，独显机力争 ≤ 20 MB）**，4K 核显单列白名单；
     - **纯增量线**：相对同机空壳窗口，**Castor 自身代码增量 ≤ 10 MB**；
     - **防作弊线**：`Private Bytes ≤ 64~100 MB`（严禁 `EmptyWorkingSet` 骗任务管理器）；
     - **同级主卖点**：**「闲置 Agent 回收后总内存真实回落」** + 顶部「资源账本」透明分列 Castor 外壳与各 Agent 子进程内存。

3. **Windows 真亚克力、字体与 ConPTY 实锤硬伤**
   - Win11 原生 `DWMWA_SYSTEMBACKDROP_TYPE` **窗口失焦后系统强行褪成纯色且不可关闭**；民间未公开 API 在 Win11 屡次失效并与 DComp 冲突 → 拍板走系统 DWM Backdrop + 透明 `DXGI_ALPHA_MODE_PREMULTIPLIED` 交换链。
   - 透明亚克力区域开 **ClearType 必发虚/绿边**（微软官方定论）→ 透明区默认**灰度抗锯齿**。
   - 系统自带 `conhost` 吞吐仅 ~1.8 MiB/s 且缺 Mode 2026 → 随包直接分发微软 MIT **官方预编译** `OpenConsole.exe` + `conpty.dll`（运行期 `LoadLibrary`，不从源码编译所以绝不碰 CMake），并补齐 5 项关闭防死锁/防残影补丁（宿主入 Job、`CancelIoEx` 有界 drain、2026 flush、切视图冻结交叉淡化、drain 与渲染锁解耦）。

4. **打破“唯 ACP 论” + 双视图物理真相**
   - Claude Code（384MB 原生二进制）和 Codex（371MB Rust 二进制）均无原生 ACP，硬套 Node ACP 适配器每个会话白吃 80~150MB + 慢 1~2 秒；且个人版 Gemini CLI 已于 2026-06 停服，转向 Go 版 **Antigravity CLI（原生 `agy acp`）**。
   - 正确接入层级：**Tier 1 直连原生结构化通道（Codex `app-server`、Claude `stream-json`）> Tier 2 原生 ACP（`agy acp`、`opencode acp`）> Tier 3 终端 PTY 兜底**。
   - 同进程实时“聊天↔终端双视图”物理不存在，拆为：**实时工具输出终端 + 基于 `session_id` 的显式模式接力切换**。

5. **上游实时额度查询：封死封号、抢刷 RT 与常驻自爆三大漏洞**
   - 消费级 OAuth 直连面临封号、Client ID 白名单、单次 Refresh Token 抢刷导致原 CLI 掉线三连雷；同时 W3 的 L2 CLI 遥测依赖进程存活，与闲置回收矛盾。
   - **最终三层安全架构**：
     - **L1 公开账单 API**：内置声明式模板（DeepSeek、OpenRouter 等），WinHTTP 懒加载拉取；
     - **L2 一方 CLI 原生遥测**：仅在对应会话活跃时采集（`codex app-server account/rateLimits`、Claude Status Line），会话回收后展示“上次同步时间 + 缓存值”，绝不为查额度强留 400MB 进程；
     - **L3 社区私有端点**：**默认走声明式 HTTP 模板**由 Castor 自己执行，模板语法在结构上**根本不可引用 RT**，彻底杜绝插件抢刷 RT 或偷凭证；零运行时进程，改几 KB 清单即可热更。

6. **真·懒汉内存释放与多 Agent 流式吐字风暴**
   - 默认 `malloc` 不还物理页，且 `mimalloc` 单堆是线程绑定的不能跨线程池共享 → **面板级大块内存使用每模块独立 `VirtualAlloc` Arena（关闭直接 `MEM_RELEASE` 真还物理页）+ 单纹理数组分页图集（关闭空闲时 `Flush + IDXGIDevice3::Trim()`）+ Manifest 启用 `SegmentHeap`**。
   - **多 Agent 并发吐字与 Markdown 防卡死**：`md4c` 非增量，直接重排会 $O(n^2)$ 闪烁；必须引入 **8.3ms VSync 增量合批器** + **已稳定块固化 + 仅尾部活跃块乐观渲染**；120fps 拖拽分屏期间 Markdown 与全屏 TUI 均走“拉伸估算 + 松手精排”。
   - **冷启指标实事求是**：Diff 拉 `git` 本身需 20~100ms，拆为 **首帧骨架 ≤ 30ms + 内容就绪 P95 ≤ 150ms**。

7. **Git / Worktree 与进程生命周期联合防爆**
   - 后台只读 `git` 必须强制带 **`GIT_OPTIONAL_LOCKS=0`**、`-z`、`core.quotepath=false`，防止抢占 `.git/index.lock` 炸掉正在提交的 Agent；Diff 批注锚定到 **blob 快照 + 原文摘录**而非脆弱行号。
   - 终止意图一分为二：**`AutoEvict`** 100% 服从 6 条禁杀红线（活跃轮次、待审批、子进程树活跃、有状态 MCP、不可 Resume、刚失焦宽限），**`ExplicitTeardown`**（用户删 Worktree）经预检确认后走五步清树 + Restart Manager 精准提示占锁进程。
   - 内存水位监控用 `JobObjectNotificationLimitInformation`（真正软通知），严禁误用硬限制 `JOB_OBJECT_LIMIT_JOB_MEMORY` 导致 Agent 随机 `malloc` 崩溃。

8. **全员最初漏掉的两个无 WebView 隐藏大件**
   - **原生中文输入法（IME）**：不用 WebView 且禁止嵌 RichEdit 子窗口（会毁掉 DComp 亚克力），必须自研输入框与终端的 **IMM32（Phase 1，支持现代输入法兼容）→ 完整 TSF（Phase 2）** 组合态渲染与候选窗跟随！
   - **无障碍（UIA `TextPattern`）**：块引擎从第一天预留源码坐标接口，供后续接入读屏与自动化。

9. **统一扩展体系 + 最小自研防烂尾边界**
   - **只 100% 自研 6 件核心护城河**：合成壳、单一 GPU 管线（SDF 圆角矩形 + 灰度字形 + 图片）、分屏树、**聊天/Markdown/Diff 三合一富文本块引擎**、编排与生命周期引擎、规范事件日志存储。其余全部复用零负担系统件或单文件 C 库（DirectWrite、系统 `icu.dll`、WIC、WinHTTP、`md4c`、`yyjson`、`git.exe`）。
   - **砍掉 WASM Component Model**（门槛等于 Zed）。统一为**一套包格式 + 一套 Job Object 宿主 + 一套存储根**：**Tier 0 纯声明式包**（主题/Agent Profile/命令/声明式额度源，0 进程，Android 共用）+ **Tier 1 按需进程外 JSON-RPC 插件**（类 Raycast 声明式 UI / Markdown 视图，手机远控可直接原样渲染！）。
   - **皮肤零开销死线**：**只许改数值**（色板、圆角、间距、亚克力透明度），**禁止**自定义字体回退链、图标包、壁纸、动态着色器。

---

## 二、开工前请拍板的 5 道关键选择题

| 编号 | 核心取舍 | 方案 A | 方案 B（评审团推荐） | 推荐理由 |
| --- | --- | --- | --- | --- |
| **Q1** | **C++ 静态反射 vs 全端编译** | 强用 GCC 16 `-freflection` | **C++20/23 Modules + MSVC（Win）+ `xmake` + Schema 代码生成**（彻底不用 P2996，除名 `mcpp`） | 同样 0 模板元编程；一份 Schema 生成 C++/Kotlin/Swift/JSON Schema；保住 macOS 编译权和 MSVC PDB 内存查漏神器。 |
| **Q2** | **空载内存红线口径** | 死咬所有机器 ≤ 20 MB | **三线口径**：最差双显卡本 **Private WS ≤ 25~30 MB 硬底线（≤20MB 冲刺目标）** + **纯代码增量 ≤ 10 MB** + **Commit ≤ 64~100 MB** + 第 0 天实测锁地板 | 20MB 在双显卡笔记本受限于显卡驱动与内屏 UMA；三线既死守极客纪律又不自欺欺人。 |
| **Q3** | **Phase 1 终端内核** | 从零纯 C++ 自研 VT+Reflow | **先用 `libghostty-vt` 1.0 预编译 DLL（纯 C ABI、0 Zig 依赖）保底交付**，接口隔离，自研可并行对照择优切换 | VT 兼容性是 6~12 个月长尾，自研子集遇 vim/btop/Claude TUI 必翻车；核心壁垒在渲染与分屏，不在重写 VT 解析器。 |
| **Q4** | **Phase 1 交付节奏** | 纯做窗口 + 亚克力 + 分屏 + 终端，Agent 推到 1.5 | **Phase 1 拆两步**：**M1.1**（第 0 天地板实测 + 真亚克力 120fps + 分屏 + 终端）→ **M1.2**（接 Codex `app-server` + Claude `stream-json` 或 `agy acp` 跑通丝滑吐字与闲置回收） | 既避免一步铺太大烂尾，又确保 Phase 1 出闸真正验证“Agent 编排器”闭环。 |
| **Q5** | **Android / iOS 五端统一边界** | 移动端通过 JNI/FFI 共享 C++ 核心 | **纯协议 Schema 统一 + 黄金测试向量三端联跑，渲染与终端 0 共享**；Android 纯 Kotlin 轻量本地 Loop（官方 API Key）+ E2EE 远控桌面完整 Agent | 闭源 Claude/Codex 无 Android 构建且受系统进程/内存双杀；维护面从 5 砍到 2.5，彻底消除 JNI 泥潭。 |

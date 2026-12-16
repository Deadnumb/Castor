# Castor 产品与架构规格说明书（v2.1 正式立项定稿）

> **一句话定位**：对标并全面超越 **Orca** 的全端原生、极致性能 **Agent 编排器**。  
> **核心卖点**：极致性能、丝滑体验、扎实基础功能、真跨端（含 Android 免 Root 本地 Agent 运行时）。  
> **v2.1 立项架构确认**：经过纯 Win32 原型与 **Qt 6.9 Quick (QML + C++20)** PoC 实机对比，桌面端正式拍板采用 **Qt 6 Quick (QML + C++20，LGPLv3 动态链接) + xmake（无 CMake）**：保留全窗体 GPU 120Hz 渲染、Windows 11 原生 DWM 亚克力（左亚克力 / 中纯白 / 右深色亚克力三段式）与自研 2-Draw-Call GPU 场景图终端；桌面端空载内存口径相应务实调整为 **~80~120 MB Private WS**（远轻于 Electron 且开发迭代效率与界面克制感大幅胜出）。Agent 协议分层、Job Object 生命周期回收、上游额度方案与 Android 纯 Kotlin 免 Root 运行时规格沿用下述定稿。  
> **调研归档**：五方两轮深度调研与交叉辩论见 [research/FINAL-VERDICT.md](research/FINAL-VERDICT.md)。

---

## 1. 核心设计铁律

### 1.1 C++ 零开销原则（Zero-Overhead）
- **“你不用的东西，绝不为你付出性能或内存代价。”**
- 所有非核心面板、扩展插件、皮肤配置，在未启用或未打开时对常驻底座的开销必须为 **0**。
- 凡无法做到零运行时开销的花哨自定义特性，一律拒绝引入。

### 1.2 全模块懒汉模式与真·内存回收契约
- **启动常驻极简底座**：仅初始化窗口壳、单一 GPU 管线、基础字形图集 0 号页、分屏布局树与扁平会话索引（50 个会话仅占 ~12 KB）。
- **全懒加载**：Markdown 阅读器、Diff 审阅器、侧边栏文件树、上游额度查询、语法高亮、扩展进程宿主全部做到**首次触发才初始化**。
- **冷启双指标（实事求是）**：
  - 任意懒汉面板点击后**首帧骨架渲染 ≤ 30 ms**；
  - 涉及外部进程/大文件的**内容就绪 P95 ≤ 150 ms**（如调用 `git` 计算 Diff）。
- **真·关闭即释放物理页（破解系统 `malloc` 不还页陷阱）**：
  - 面板级大块数据（排版缓存、块索引、Diff 行模型）分配在**每模块独立的 `VirtualAlloc` Arena**，关闭时直接 `MEM_RELEASE` 100% 归还物理页（严禁跨多线程共享单个 `mimalloc` 线程绑定堆）；
  - 字形图集采用**单纹理数组分页租约**（0 号页内核独占，模块独占独立页），面板关闭且无帧在途时执行 `Release → ClearState + Flush → IDXGIDevice3::Trim()`；
  - Windows Manifest 启用 **SegmentHeap**；**严禁调用 `EmptyWorkingSet` 刷任务管理器假数字**。

### 1.3 性能与视效死线（三线科学考核）
| 维度 | 硬性指标 | 口径说明 |
| --- | --- | --- |
| **A. 空载绝对线** | 最差参考双显卡本 **Private WS ≤ 25~30 MB 硬底线**；**≤ 20 MB 为独显机与冲刺目标** | Release 构建、1080p 默认窗口、**已激活中文输入法**、静置 60s 采样 P50、无 Agent 子进程；**4K + 核显（UMA）单列白名单**。具体数字在 Phase 1 第 0 天实测地板后锁定。 |
| **B. 纯代码增量线** | 相对同机空壳地板窗口，**Castor 自身增量 ≤ 10 MB** | 剥离显卡驱动 UMD 私有页与系统噪音，硬考核自有代码纪律。 |
| **C. 防作弊提交线** | **Private Bytes ≤ 64~100 MB**，面板开关 100 次不单调增长 | 验收强制同时上报四元组：`PrivateWS / PrivateBytes / VRAM / GPU 适配器归属`。 |
| **同级主卖点线** | **闲置 Agent 回收后总内存真实回落** | 顶部状态栏常驻「资源账本」，透明分列 Castor 外壳与各 Agent 子进程占用及休眠省下的内存。 |
| **安装包体积** | 桌面端不设上限（1~2 GB 可接受） | 允许以包体换运行时低占用与零外部依赖（如内置预编译 `OpenConsole`、`libghostty-vt`）。 |
| **渲染与响应** | **GPU 120 fps** 对齐显示器刷新率；**拖拽分屏与终端缩放 0 错位、0 闪烁** | 静止时 0% GPU 占用；多 Agent 并发吐字走 **8.3ms VSync 增量合批**；拖拽分屏期间 Markdown/全屏 TUI 走“拉伸估算 + 松手精排”。 |
| **窗口质感** | **Windows 原生真亚克力磨砂** | 采用 Win11 系统 DWM Backdrop（`DWMWA_SYSTEMBACKDROP_TYPE`）+ 透明 `DXGI_ALPHA_MODE_PREMULTIPLIED` 交换链；接受系统失焦褪纯色特性；透明亚克力区默认**灰度抗锯齿**（禁用 ClearType 避开官方绿边发虚缺陷）。 |

### 1.4 视觉气质
- **桌面端**：扁平化、偏商业化、专业克制、高信息密度。
- **移动端**：精简、克制、专业工具感，不强行绑定偏向消费娱乐的 Material You，待原型敲定。

---

## 2. 信息架构与核心功能规格（全面对标 Orca）

### 2.1 工作区与无限分屏（核心王牌）
- 支持普通目录工作区与 **Git Worktree 隔离**（多 Agent 并行开发互不覆盖）。
- 支持任意横竖嵌套分屏树与网格视图（禁止引入重型通用 CSS/Flex 布局引擎），120fps 丝滑拖拽重排。

### 2.2 多级 Agent 接入与进程生命周期管理
- **打破“唯 ACP 论”，采用四级优先级驱动**（避免为 Claude/Codex 套 Node ACP 桥接白吃 80~150MB 内存与 1~2s 冷启）：
  1. **Tier 1 — 原生结构化通道直连（首选）**：Codex（`codex app-server` JSON-RPC）、Claude Code（`--input-format/output-format stream-json --resume`）；
  2. **Tier 2 — 原生标准 ACP**：支持原生 ACP 的 Agent（如 Go 版 Antigravity CLI `agy acp`、OpenCode `opencode acp` 等）；
  3. **Tier 3 — 社区外部 ACP 适配器**：作为扩展包按需托管，UI 透明标明额外内存税，优先多会话复用单适配进程；
  4. **Tier 4 — 高性能原生终端兜底**：任意非协议 CLI Agent 与日常普通终端。
- **聊天 ↔ 终端双视图的诚实设计**：同进程不存在实时双渲染，明确拆为 **「聊天内嵌实时工具 PTY 输出」+「基于 `session_id` 的显式模式接力切换（旧画面冻结交叉淡化防闪烁）」**。
- **Agent 进程 6 态生命周期管理（防多开卡死）**：
  - 统一事件真相源：每个会话的标准化事件（`CanonicalEvent`）追加落盘为 `sessions/<id>/events.log`，内存仅常驻 12KB 级扁平索引。
  - **严格区分两种终止意图**：
    - **`AutoEvict`（系统自动闲置 / 内存压力回收）**：100% 强制服从 **6 条禁杀红线**（① 活跃输出轮次、② 待用户权限审批、③ 子进程树仍在编译/测试、④ 有状态 MCP 运行中、⑤ Agent 不支持无损 `resume`、⑥ 切走宽限期内）。命中任一条即放弃自动回收；闲置回收通过 Windows **每会话独立 Job Object（`KILL_ON_JOB_CLOSE`）** 清净子进程树，切回时秒展本地历史并后台 `resume`。内存压力监测走真正的软通知 `JobObjectNotificationLimitInformation`（严禁误用硬内存上限把 Agent 干崩）。
    - **`ExplicitTeardown`（用户主动删除 Worktree / 强关）**：先弹出命中风险预检清单，用户确认后走五步清树（关 Agent/终端/文件树与 `cat-file` 句柄 → `TerminateJobObject` + 有界 drain 防 ConPTY 死锁 → 串行 `git worktree remove` → 失败时调 Windows **Restart Manager** 精准报出占锁进程名）。

### 2.3 自研渲染壳 + 工业级原生终端引擎
- 彻底禁用 WebView 与 xterm.js。
- **VT 状态机与 Reflow 底座**：Phase 1 默认采用 **`libghostty-vt` 1.0 官方预编译 DLL（纯 C ABI、MIT、零 Zig 编译链依赖）** 保交付与顶级兼容性；通过纯净 C++ Module 接口彻底隔离，自研纯 C++ 内核并行对照，须同时通过 3 条硬出口标准（`vttest/esctest` ≥ 参照、六大真实 TUI 0 错位、内存低 ≥ 2MiB）才切换。
- **ConPTY 升级与防死锁**：随包分发微软 MIT **官方预编译**的 `OpenConsole.exe` + `conpty.dll`（运行期 `LoadLibrary` 动态加载，失败回退系统 `kernel32`；绝不从源码编译），补齐 5 项关闭补丁（自托管宿主入 Job、`CancelIoEx` + 500ms 有界 drain、Mode 2026 缓冲帧交接前 flush、切视图冻结交叉淡化、drain 与渲染锁解耦）。

### 2.4 共享块级富文本引擎与懒汉工作台（聊天 / Markdown / Diff 三合一）
- **三合一富文本块引擎**：聊天流、Markdown 阅读器、Diff 审阅器共用一套自研块级虚拟化排版引擎（底层复用系统 DirectWrite 整形 + 系统 `icu.dll` 中文分词 + 系统 WIC 图片降采样）。
  - **Markdown 阅读器**：采用 **`md4c`**（纯 C 流式）+ **已稳定块固化 + 仅尾部活跃块乐观增量渲染**（解决流式吐字 $O(n^2)$ 与未闭合代码块闪烁）；代码块高亮先用自研极轻量词法器；明确不做 Mermaid / 任意 HTML / 所见即所得编辑。
  - **原生 Diff 审阅器**：常驻轻量 `git cat-file --batch` + 进程内 Myers/Histogram diff；所有后台只读 `git` 调用强制注入 **`GIT_OPTIONAL_LOCKS=0`**、`-z`、`core.quotepath=false`（严防抢锁炸掉 Agent 的 `git commit`）；行级批注锚定到 **blob 快照 + 原文摘录**而非易错位行号。
  - **侧边栏文件浏览器**：按展开目录懒扫描 + `FILE_SHARE_DELETE` 目录监听。
- **原生中文输入法（IME）与无障碍（显式必做项）**：
  - 禁止嵌 RichEdit 子窗口（破坏 DComp 亚克力）。Phase 1 实现 **IMM32** 组合态与候选窗精准跟随光标（聊天框与终端复用），Phase 2 升级完整 **TSF**；块引擎坐标模型从第一天预留 UIA `TextPattern` 接口。

### 2.5 上游实时额度查询（三层零风控架构）
- 拒绝终端敲 `/usage` 抓屏，同时解决“封号 / Client ID 墙 / 抢刷单次 RT 掉线 / 与闲置回收矛盾”四大坑：
  - **L1 公开账单 API**：内置声明式配置（DeepSeek、OpenRouter 等），WinHTTP 懒加载拉取。
  - **L2 一方 CLI 原生遥测**：仅在对应 Agent 会话活跃时被动接收（如 `codex app-server account/rateLimits`、Claude Status Line JSON）；会话闲置回收后仅展示缓存值与“上次同步于 X 分钟前”，**绝不为查额度强留常驻进程**。
  - **L3 社区私有端点**：**默认走声明式 HTTP 模板**（仅含 URL/Header/JSON 路径映射），由 Castor 自己执行请求并校验域名白名单——**模板语法在结构上完全不可引用 Refresh Token（RT）**，从根源杜绝抢刷 RT 与插件窃密；热更新只需更换几 KB 清单。

### 2.6 零开销主题皮肤与统一扩展体系
- **零开销皮肤红线**：所有外观收口为静态 POD 结构体 **`ThemeTokens`**（由 Schema 生成解析代码，运行时零分支开销）。**红线：只许改数值（调色板、圆角、间距、亚克力透明度），禁止换字体回退链、图标包、壁纸、自定义着色器。**
- **统一扩展架构（砍掉高门槛 WASM Component Model）**：一套包清单 + 一套 Job Object 宿主 + 一套 JSON-RPC 协议 + 一个存储根：
  - **Tier 0 纯声明式包（零进程、零内存、全端通用）**：主题、键位、国产/自定义 Agent Profile（复用内置驱动）、命令、声明式额度源、MCP 配置；
  - **Tier 1 按需进程外 JSON-RPC 插件**：任意语言开发、崩溃隔离、复用闲置生命周期；UI 走类 Raycast 声明式组件 + Markdown 视图（手机远控端可直接原样渲染）。

---

## 3. 锁定的技术架构与全端边界

### 3.1 桌面端工具链（Q1B 拍板锁定）
| 项 | 最终拍板 | 关键原因 |
| --- | --- | --- |
| **语言与模块** | **C++20 / C++23 Modules**（标准库走 GMF `#include`，不强依赖实验性 `import std;`） | 全面放弃当前仅 GCC 16 实验支持的 P2996 静态反射，确保 Windows MSVC、macOS Apple Clang、Linux GCC/Clang 三端 100% 可编；**业务代码依然严禁手写 `.h` 头文件堆砌，严禁晦涩模板元编程**。 |
| **元数据与协议** | **Schema 优先代码生成**（TOML / JSON Schema 单一真相源） | 一份 Schema 同时生成 **桌面 C++ + Android Kotlin + iOS Swift 编解码器 + 供插件/主题作者自动补全的 JSON Schema**，零模板元编程且永不漂移。 |
| **编译器** | **Windows 发布档 = MSVC**（搭配 Windows SDK + PDB 内存剖析工具链 WPA/VMMap/UMDH/ASan）；macOS = Apple Clang；Linux = Clang/GCC | Windows 图形接口（D3D11/DComp/DWrite/ConPTY）与内存归因查漏一等公民。 |
| **构建系统** | **`xmake`**（彻底禁 CMake；除名尚不成熟的 `mcpp`） | 配置极简、原生支持三家编译器的 C++ Modules 扫描、支持跨平台与自定义 HLSL/Schema 生成规则。 |

### 3.2 桌面端防烂尾切分（只 100% 自研 6 件护城河）
- **自研（6 件）**：① 平台合成壳（Win: D3D11+DComp+DWM Acrylic；macOS: Metal+NSVisualEffectView；Linux: Vulkan/Wayland）② 单一 GPU 管线（仅 SDF 圆角矩形 + 灰度字形 + 图片三种图元）③ 分屏树 ④ 聊天/Markdown/Diff 三合一块级富文本引擎 ⑤ Agent 编排与生命周期引擎 ⑥ 追加写 `CanonicalEvent` 存储。
- **零负担复用**：`libghostty-vt`（C ABI 预编译 DLL）、DirectWrite / CoreText / FreeType、系统 `icu.dll`、WIC、WinHTTP、`md4c`、`yyjson`、`git.exe`、Noise+libsodium/monocypher（远控 E2EE）。

### 3.3 全端五端架构（含修正后的 Q5：Android 免 Root 本地运行时）
- **跨端统一靠「Schema + 黄金测试向量（Conformance Vectors）」**：桌面三端共享 C++20/23 核心与渲染；移动端不塞重型 C++ 渲染/JNI 业务泥潭，通过同一套 Schema 生成原生编解码器并共跑 200 条黄金 JSONL 测试向量防漂移。
- **Android（纯 Kotlin 原生界面 + 免 Root 内置完整本地 Agent 运行时 + 远控）**：
  - **免 Root 跑真实 Claude Code / Codex / CLI Agent（脱离 Termux，复刻 Termux 底层机制）**：
    1. **突破 W^X**：本地运行时完整版采用 **`targetSdkVersion = 28`**（走 GitHub Release / F-Droid / 官网 APK 直装分发，不受 Google Play 200MB AAB 与 targetSdk 限制），在 App 私有数据目录内获得与 Termux 同等的合法 `execve()` 执行权限；
    2. **双轨本地执行引擎**：① **Bionic 原生层**（内嵌/按需拉取 Android Bionic 编译的 `node`、`git`、`rg`、Bionic 版 `codex`、`agy` 等，零虚拟化损耗）；② **内置轻量 PRoot + glibc 兼容层**（通过 `nativeLibraryDir` 中的 `libproot.so` + 私有目录极简 ARM64 Linux rootfs，免 Root 无缝跑官方 Linux glibc 版 Claude Code / Codex / 任意 CLI Agent，支持终端与结构化双模）；
    3. **免 Root 操作数据**：运行时与二进制留在内部私有目录执行；通过 **`MANAGE_EXTERNAL_STORAGE`（所有文件访问权限）** 免 Root 读写手机外部 Storage（`/storage/emulated/0`）内的项目与数据；
    4. **后台保活与防误杀**：常驻 Foreground Service + 复用 Castor 闲置进程自动回收压低并发子进程数（对抗 Phantom Process Killer 32 进程限制）+ 设置页引导防杀后台；
    5. **全功能双栖**：手机可离线/本地直接跑真实 Agent 操作本地与 Storage 数据，也可随时 E2EE 远控桌面端重型算力（跨端工具调用带异步租约超时防切后台死锁）。
- **iOS（纯 Swift 原生远控端）**：受系统沙盒硬限制不含本地运行时，专注极致流畅的 E2EE 远控、审批推送与流式查看。

---

## 4. 分期实施路线图（Q4B 拍板锁定）

### Phase 1：硬核可行性实验（Windows 首发 PoC，拆为 M1.1 + M1.2）

#### M1.1 · 底座、质感与王牌终端（先证物理极限）
1. **第 0 天决定性地板实验**：用 MSVC + `xmake` 写出 Release 版最小窗口变体（GDI / D3D11 / D3D11+DComp / +DWrite，分别测核显与独显、中文输入法前后），用 VMMap/WPA 钉死本机真实驱动内存地板与最终 A 线数字。
2. **核心底座**：搭起 Windows D3D11 + DirectComposition 真亚克力 120fps 窗口壳、单套 SDF+灰度字形图集 GPU 管线、无限分屏树、基础 IMM32 中文输入支持、`ThemeTokens` 零开销深/浅/自定义皮肤。
3. **王牌终端**：接入 `libghostty-vt` 1.0 预编译 DLL + 预编译 `OpenConsole`/`conpty.dll`（动态加载）+ Mode 2026 + 拖拽防抖拉伸补偿。

#### M1.2 · 双 Agent 编排与生命周期闭环（证“编排器”成立）
1. **Schema 驱动层**：搭起 JSON Schema → C++20/23 `.cppm` 生成器与追加写 `CanonicalEvent` 日志。
2. **首发双 Agent 实测**：接入 **OpenAI Codex（`codex app-server`）** + **Claude Code（`stream-json --resume`）或 Antigravity CLI（`agy acp`）**，加上 8.3ms VSync 吐字合批与颜色平滑渐变（聊天界面先用等宽+纯文本块顶上），并用原生终端跑 `pwsh`/TUI 做轨道 B 对照。
3. **生命周期与资源账本**：跑通每会话 Job Object + 6 条禁杀红线 + 闲置回收与无损 `resume` + 顶部「资源账本」实时分列内存。

**Phase 1 量化验收红线（全绿才进 Phase 2）**：
- [ ] **内存三线全过**：A 线私有工作集 ≤ 第 0 天锁定的硬底线（目标 ≤20~30MB），B 线 Castor 纯增量 ≤10MB，C 线 Commit ≤64~100MB；4K 核显单列记录。
- [ ] **120fps 与分屏红线**：120Hz 屏下高速吐字与连续剧烈拖拽分屏稳定 120fps，0 撕裂、0 闪烁、0 错位（覆盖中英文/表格/ANSI 进度条/vim/Claude TUI）。
- [ ] **真亚克力红线**：Win11 桌面呈现真实背景高斯模糊 + 清晰灰度字体，无绿边发虚。
- [ ] **生命周期红线**：多会话闲置回收后子进程树 0 孤儿、总内存真实回落、点回无损续聊；高频刷屏强关 ConPTY 50 次 0 死锁。

---

### Phase 2：Windows 完整商用工作台
- **P2a（富文本块引擎 + Markdown）**：补齐虚拟化滚动、跨块选中复制、表格、`md4c` 稳定块+尾部乐观流式渲染、轻量语法高亮；聊天升级至完整块引擎，顺手完成原生 Markdown 阅读器（首帧 ≤30ms，开关 100 次内存归位）。
- **P2b（原生 Diff 审阅器）**：统一视图 + blob 快照/原文摘录批注回传 Agent（只读 git 全加 `GIT_OPTIONAL_LOCKS=0`），并排视图后置。
- **P2c（Worktree + 额度 + 扩展 v1）**：侧边栏懒汉文件树、Git Worktree 五步安全销毁（含 Restart Manager）、L1/L2/L3 声明式安全额度查询、Tier 0 声明包 + Tier 1 进程外声明式 UI 扩展协议 v1、完整 TSF 输入法。

### Phase 3：全端原生扩张
- **macOS / Linux 桌面端**：复用桌面 C++20/23 核心，分别对接 Metal/CoreText 与 Vulkan/Wayland 渲染壳。
- **Android 原生端**：纯 Kotlin 专业工具风界面 + 免 Root 内置本地 Agent 运行时（`targetSdk=28` 侧载分发 + Bionic/PRoot 双轨 + Storage 访问）+ E2EE 桌面远控。
- **iOS 原生端**：纯 Swift 高性能 E2EE 远控、审批推送与流式查看客户端。

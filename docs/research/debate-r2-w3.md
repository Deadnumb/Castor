# Round 2 五方交叉辩论立场书（W3：Agent 接入、生命周期与额度组）

> **交叉阅读对象**：`01-toolchain-cpp26.md`（W1）、`02-render-acrylic-terminal.md`（W2）、`04-workbench-lazy-ext.md`（W4）、`05-crossplat-android-redteam.md`（W5）  
> **最新硬前提**：Android 端已拍板改走**纯 Kotlin 原生开发**，不再强求复用 C++ 核心。  
> **本轮基调**：该认账的立刻修正，该合拢的给出唯一收敛方案，对其他四份报告里脱离 Agent 编排实战的盲区直接开火。

---

## 1. 回应 W5 的两记重锤

### 1.1 Android 端：“纯 Kotlin 轻量 Agent Loop + 远程驱动桌面”我赞同，但补上 4 个编排实战遗漏
W5 实测 `claude.exe`（384.4MB 闭源 PE）和 `codex.exe`（371.4MB Rust 原生）根本无 Android ARM64 构建，叠加 Phantom Process Killer（32 子进程硬顶）和 Android 17 App Memory Limiter，直接判了“手机本地跑桌面 CLI”死刑。结合用户已拍板纯 Kotlin，**我完全赞同 W5 路径 C 的大方向**，但必须补齐 W5 漏掉的 **4 个致命编排死角**：

1. **封死手机端直连消费级 OAuth 的幻想（衔接 W3 一轮红线）**：W5 写纯 Kotlin Loop“直连 OpenAI/Anthropic/Gemini API”，但大量个人开发者手里只有 Claude Pro/Max 或 ChatGPT Plus 订阅，没有高额 API Key。必须写死铁律：**Android 本地 Kotlin Loop 仅允许走官方按量 API Key / OpenRouter / 国产兼容 API Key，绝不为省钱在手机端伪造消费级 OAuth**；订阅制用户一律走 E2EE 远控家里/公司桌面上的官方 Claude/Codex 进程。
2. **“移动执行节点”的双向审批与切后台死锁**：W5 设想桌面 Agent 把工具调用发给手机执行（读手机文件/走手机网络），但漏了两个生死边界：① **安全防失控**：桌面 Agent 处于自治循环时，调用手机敏感能力必须强制回落到手机端 `PermissionRequest` 弹窗审批；② **切后台断连死锁**：Android 切后台断网或被国产 ROM 冻住时，若桌面端同步等工具返回，整个桌面 Agent 会话会挂死。因此跨端工具调用必须做成**带租约超时的异步工单（Async Tool Job + Lease TTL）**，超时立刻返回结构化 `NODE_UNREACHABLE` 让桌面 Agent 降级继续。
3. **杜绝 Kotlin 侧重复造轮子（打通 W1 §S6 与 W5 §4.1 担忧）**：W1 担心“Android 纯 Kotlin 意味着要把 ACP、生命周期、终端状态机全写两遍”。**完全不需要！** 桌面端 Castor 内核已经把所有 Tier 1/2/3/4 异构 Agent 归一化为统一的 **`CanonicalEvent` 流**；Android/iOS 端**只消费 Schema 生成的 `CanonicalEvent` + 远控 RPC（发送 Prompt / 审批 / 中断）**，压根不用在 Kotlin 里实现 ACP 客户端或 VT 状态机，移动端协议代码量直降 70%。
4. **诚实收敛手机本地能力边界**：Android SAF（Storage Access Framework）遍历大仓库极慢，且手机没有 `cargo`/`node`/`gcc` 构建链。纯 Kotlin 本地 Loop 应诚实定位为**“离线问答 + 轻量文档/单文件编辑 + 移动端轻量工具”**，不假装能做手机本地大仓编译重构。

### 1.2 核实 Gemini CLI 生态变动并修正 Phase 1 首发 2-Agent 组合
- **公开核实与认账**：W5 抓得极准！经二次查证，Google 已于 **2026-06-18** 对免费档、Google AI Pro 和 Google AI Ultra **正式停服了 Node.js 版 Gemini CLI**（仅保留企业版与付费 API Key 通道），全面转向 Go 编写的 **Antigravity CLI（`agy`）**；且 `agy` 已原生内置 **`agy acp`**（标准 ACP 服务端）与 `agy -p --output-format stream-json`。
- **正式撤回一轮中“Phase 1 首发接 Gemini CLI”的建议**，重新拍板 **Phase 1 最稳的 2 个首发实测 Agent 组合**：

| 顺位 | 首发实测 Agent | 接入方式 | 选它一箭多雕的理由 |
| :--- | :--- | :--- | :--- |
| **#1（必选）** | **OpenAI Codex** | Tier 1 直连原生 **`codex app-server`**（JSON-RPC 2.0 over stdio） | 本机已确认就绪（371MB Rust 原生）；一步验证 **Schema 生成的 JSON-RPC 2.0 引擎 + 原生 `thread/resume` 无损续聊 + `account/rateLimits/read|updated` 零风控实时额度** + Windows Job Object 清理嵌套子进程（`rg.exe` 等）。 |
| **#2（双选其一，推荐 A）** | **方案 A：Claude Code**<br>*(业务主力压测)* | Tier 1 直连 **`--input-format/output-format stream-json --resume`** | 本机已确认就绪（384MB 原生二进制）；与 Codex 覆盖 80%+ 真实开发主力；同步验证 Claude Status Line JSON 额度管道，并拿 `@agentclientprotocol/claude-agent-acp` 做内存/冷启对照组。 |
| **#2（备选 B）** | **方案 B：Antigravity CLI (`agy`)** 或 **OpenCode** | Tier 2 直连原生 **`agy acp`** / **`opencode acp`** | 若 Phase 1 必须把标准 **ACP 协议栈**真机闭环一起过闸，用 Go 写的 **`agy acp`** 彻底取代已停服个人版的 `gemini --acp`（或用 `opencode acp` 专测高内存 Bun 进程的闲置回收收益）。 |

> **注**：无论选 A 还是 B，轨道 B 对照组保持零协议成本——直接在自研 ConPTY 里跑交互式 `pwsh` / `aider` 即可测完 Reflow 与不可 Resume 防误杀逻辑。

---

## 2. 与 W4 合拢扩展与内存架构：收口为“唯一协议底座 + 模块堆托管”

一轮里我提了“四级 `AgentDriver` + L3 外部额度插件 + 本地 `Canonical Transcript Store`”，W4 提了“三层扩展（声明包 / 进程外 / 暂缓 WASM）+ 模块即堆 + 任务管理器合并子进程内存告警”。两者存在三处潜在重叠/冲突，**合并后的唯一收敛架构如下**：

### 2.1 协议与扩展底座四合一（杜绝维护两套 JSON-RPC）
1. **Tier 0 声明式包（采纳 W4，吸纳 W3 的国产模型与公开额度）**：
   - 零进程、零代码。除 W4 的主题/斜杠命令/MCP 外，把 **① 国产模型接入 Profile**（如 DeepSeek/GLM/Qwen 注入 `ANTHROPIC_BASE_URL` 复用 Claude Code/OpenCode）和 **② L1 官方公开账单 API 描述**（DeepSeek `/user/balance`、OpenRouter `/api/v1/key` 的端点与 JSON 路径映射）全部纳入 Tier 0 清单——**0 运行时开销、改配置即可热更**。
2. **Tier 1 唯一进程外 JSON-RPC 2.0 宿主（合拢 W3 生命周期 + W4 进程外扩展）**：
   - 内核**只写一套** JSON-RPC 2.0 传输层（由 JSON Schema 代码生成，彻底移除 P2996 依赖）和**唯一一套 Job Object 生命周期调度器**，按能力标签统一托管：
     - `driver.native`（内置零适配驱动：Codex `app-server`、Claude `stream-json`、标准 ACP）；
     - `ext.acp`（社区第三方外部 ACP 适配器）；
     - `ext.quota`（W3 的 L3 私有额度插件，如 GLM Coding Plan——**强制短命一次性契约：拉完即杀进程、TTL ≥ 60s、严格只读 AT 永不刷 RT、禁止常驻轮询**，一举解决 W5 矛盾 5“常驻轮询打破零开销”与 W4 的任务管理器常驻膨胀！）；
     - `ext.ui`（W4 的类 Raycast 声明式 UI 插件，Markdown 即界面描述，同样纳入闲置超时回收）。
3. **Tier 2 进程内沙箱（完全赞同 W4）**：砍掉 SPEC 的 `WASM Component Model`（避开 wasmtime/Rust 工具链与 Zed 高门槛），Phase 2 暂缓，未来真有纯数据高亮/Diff 需求再评估 WAMR。

### 2.2 Canonical Transcript Store 严守 W4 的“模块即堆”纪律
- 解决“本地持久化 50 个会话历史会撑爆内核堆”的冲突：
  - **常驻内核层**：仅保留扁平 POD 数组 `SessionIndex`（ID、状态、时间戳、标题、磁盘路径；50 个会话仅占 **~12 KB**）。
  - **会话存储层**：每个会话的 `CanonicalEvent` 单独追加写磁盘（JSONL / SQLite WAL）。
  - **面板渲染层**：打开某会话面板时，在**该面板独占的 mimalloc heap + 文件 mmap 只读窗口**里按可见区域加载事件；面板关闭或切后台超限时，`mi_heap_destroy()` 整堆归还物理页。**50 个挂起会话 = 内核仅增加 ~12 KB 私有内存**。

### 2.3 正面化解 W4 的“任务管理器子进程合并显示”问题
- 绝对**不能**用脱离父子关系、计划任务等黑科技逃避 Windows 任务管理器分组（那会直接破坏 Job Object 崩溃防孤儿，且像恶意软件）。
- **正确打法 = 真实压降 + 透明账本反转卖点**：
  1. 靠“原生直连去 Node 桥接 + ACP 多会话复用 + L3 短命插件 + 闲置回收”把真实总内存压到同类最低；
  2. 采纳并升级 W4 §4.2.2 的内置资源面板：顶部状态栏提供一键**「Castor 资源账本」**，直接分列 `Castor 内核 (xx MB) | Claude Code #1 (360 MB) | Codex #2 (70 MB)`，并高亮展示 **`已自动休眠 8 个闲置会话 · 实时省下 2.3 GB 内存`**——把“任务管理器数字大”变成“Castor 省内存”的最强可视化背书。

---

## 3. 与 W4 合拢 Git Worktree 与生命周期状态机：划死“自动回收”与“主动销毁”边界

W4 §2.3 要求删 Worktree 前一键全杀关联 Job Object，W3 制定了 6 条禁杀红线（G1~G6）。两者根本不矛盾，关键是在状态机入口引入 **`TerminationIntent`（终止意图）** 把两条路径彻底隔离：

| 维度 | 路径 A：`AutoEvict`（系统自动闲置 / 内存压力驱逐） | 路径 B：`ExplicitTeardown`（用户主动删除 Worktree / 强制关工作区） |
| :--- | :--- | :--- |
| **红线约束** | **100% 强制服从全部 6 条红线（G1~G6）**，任一命中即放弃回收，绝不静默杀不可 Resume 会话 | **经用户预检确认后，显式授权覆盖 G1~G5**，保证目录 100% 删得干净 |
| **执行流程** | 检查 `can_evict` → 优雅退出（3s）→ 仍未清零才 `TerminateJobObject` → 落盘转为 `Suspended` | 见下方 **Worktree 五步联合销毁协议** |

### Worktree 五步联合销毁协议（打通 W3 Job Object + W4 文件树/Diff/Restart Manager）
1. **Step 1 · 红线预检清单（Pre-flight Audit）**：扫描绑定该 Worktree 的所有对象，把命中的活跃风险一次性呈报给用户（例如：“1 个 Agent 正在编译 `cargo build` [G3]、1 个审批弹窗未处理 [G2]、1 个不可续聊终端 [G5]、4 个未提交修改”），用户点确认才进入销毁（提供勾选“销毁前自动归档终端文本快照”）。
2. **Step 2 · 并发软排空（限时 3s）**：同时触发三件事——① 向 Agent 发取消并关闭 stdin；② 切离/退出关联终端 CWD；③ **强制关闭 W4 的常驻 `git cat-file --batch` 进程、Diff 句柄与文件树 `ReadDirectoryChangesW` 句柄**（文件树句柄创建时必须按 W4 要求带 `FILE_SHARE_DELETE`，但销毁前仍须显式关闭释放内核引用）。
3. **Step 3 · Job Object 强制清树 + ConPTY 防死锁**：3 秒后未收到 `JOB_OBJECT_MSG_ACTIVE_PROCESS_ZERO` 的所有关联 Job Object，立即调用 **`TerminateJobObject`**，同时保持 ConPTY 读线程 drain 到 EOF 后再在后台线程调 **`ClosePseudoConsole`**，确保 0 孤儿、0 卡死。
4. **Step 4 · 单仓写锁串行删目录 + 私有锁清理**：进入 W4 的单仓库 Git 写队列执行 `git worktree remove --force`。若 Step 3 强杀恰好打断了该 Worktree 内的 git 命令，**仅允许清理该 Worktree 私有目录 `.git/worktrees/<name>/index.lock`**（严禁碰主仓公共锁），避免目录半残。
5. **Step 5 · Restart Manager 兜底**：若因外部进程（用户自己开的 VS Code / 杀软）占用仍失败，立刻调 W4 的 **`RmGetList`** 精准展示占用进程名与 PID，支持一键查杀或稍后重试，收尾执行 `git worktree prune`。

> **给 W4 补一个并发 Git 锁盲区**：W4 §2.3 写“编排器把同一仓库的提交类操作串行化”，但 **Agent 自己在子 Shell 里跑 `git commit` 根本不经过 Castor 的 Git 模块**！除了 W4 要求的只读调用全加 `GIT_OPTIONAL_LOCKS=0` 和给 Agent 注入“遇锁重试勿删锁”提示外，更稳的做法是在 Castor 的 Tier 1/2 **工具调用拦截/Hook 层**，识别出面向同一主仓库的 `git commit / merge / rebase / checkout` 命令并自动按 `repo_root` 排队放行。

---

## 4. 反挑其他 4 份报告的刺（4 个脱离 Agent 编排实战的盲区）

### 刺 1（戳 W2 + W4）：你们算的是“人类打字 120fps”，没算真实 Agent 并发吐字时的“协议风暴与流式排版卡死”
- W2 §3.2 测算吐字开销时拿“60wpm 打字 ≈ 每秒 50 cell”当基准，得出 GPU < 0.5ms 的乐观结论；W4 §S2 提出了 `md4c` 尾部活跃块优化，但只停留在解析层。
- **真实编排地狱**：用户 6 分屏并行跑 Claude + Codex，上游每秒涌入 **100+ 碎块 `TextDelta`**，夹杂瞬间甩出的 50KB `git diff` / `rg` 工具输出。如果每个 2 字节的 JSON delta 都直接唤醒 UI 线程重跑一次 `md4c` 活跃块 + DirectWrite `IDWriteTextLayout` 重排，CPU 会在到达 GPU 之前先被**每帧 10 次的重复排版砸爆**；大量 tool stdout 涌入还会把 JSON 解析堆直接撑穿。
- **必须补上的胶水层**：在 `AgentDriver → 渲染/Markdown` 之间硬塞 **VSync 对齐增量合批器（8.3ms Delta Coalescer）+ 背压截断器**——后台 I/O 线程无锁合并同一帧周期内的所有碎块 delta，每帧最多触发一次尾部块重排与一次脏单元格提交，超长工具输出走环形截断 + 磁盘落盘按需展开。**没有这一层，W2 的 120fps 渲染引擎在真实多 Agent 负载下照样掉成 30fps。**

### 刺 2（戳 W2 + W5）：W2 纸面算 12 MiB vs W5 同机实测 78.6 MiB——别在纸上打架，且 W5 对“低内存价值”的判断太悲观
- W2 §2.1 精算独显空载 P50 ≈ 12 MiB，W5 附录 A 在**同一台机器**实测最小 D3D11+DComp 空窗却是 **78.6 MB 工作集 / 82.4 MB 私有**（大概率因未加 `WS_EX_NOREDIRECTIONBITMAP`、3 缓冲、Optimus 跨适配器拷贝或调试堆所致，而 W2 对 NVIDIA UMD 驱动私有映射也偏乐观）。双方必须在 Phase 1 Day 1 用同一份最小复现代码跑出真相，把红线定在实测地板（如 20~40MB 分档口径），别互相扯皮。
- **反驳 W5 矛盾 2 的悲观论调**：W5 算“编排器从 80MB 压到 20MB 只省 60MB，不如一个 Agent 400MB，用户感知不到”。这忽略了**多会话长驻的口碑与心理锚点**：一个空壳 Electron/WebView 编排器自己先吃 600MB + 每个分屏套一个 WebView 再吃 150MB，开 10 个会话光外壳就吃 2GB；而 Castor 做到**外壳极轻（~20~40MB）+ 面板全懒汉关闭真还页（W4）+ 闲置 Agent 自动回收（W3）+ 资源账本透明公示**，用户看到的不是孤立的“省了 60MB”，而是**“挂着 30 个任务，内存曲线纹丝不动、切屏零卡顿”**的整体降维体验。

### 刺 3（戳 W1）：W1 的“GCC 16 离线反射生成器 + 手写元数据 + CI Diff”对 Agent 协议是纯过度设计
- W1 §3.3 建议用 GCC 16 `-freflection` 写 `tools/refl` 离线生成 C++20 代码，再维护一份手写元数据靠 CI diff 防漂移。
- **实战打脸**：ACP、`codex app-server`、`claude stream-json` 全都是**以 JSON Schema / TypeScript schema 为上游真相源**、每月迭代的外部协议！既然发布档已确定锁定 **MSVC / Apple Clang / GCC 共通的 C++23**（不用 `^^`），最干净的工程方案直接采纳 **W5 的 JSON Schema 代码生成**——从唯一一份 Schema 同时生成桌面 C++23 `.cppm`、Android Kotlin 和 iOS Swift 编解码器！根本不需要为了情怀在 CI 里多养一套“GCC 16 反射工具 + 手写镜像 + 一致性 diff”的三份冗余同步，白白拖慢每次协议升级的响应速度。

### 刺 4（戳 W5 §4.3）：把 Agent 编排整块砍出 Phase 1 推到 Phase 1.5，会让 Phase 1 沦为“假 PoC”
- W5 提议 Phase 1 砍掉全部 ACP 与生命周期，只做窗口和终端。我理解防烂尾的初衷，但**如果 Phase 1 不接入哪怕 1~2 个真实 Agent，至少三个核心假设根本无法验证**：① W2 自带 `OpenConsole` + Mode 2026 是否扛得住真实 Claude/Codex TUI 重绘；② W3 的 `Job Object + ConPTY` 在真实多层子进程树下是否 0 孤儿、0 死锁；③ W5 自己最看重的卖点“多会话闲置回收后 RSS 真回落”完全无从证明。
- **更稳妥的节奏**：Phase 1 切为两段里程碑——**M1.1（前 2~3 周）** 锁死工具链、实测窗口内存地板、跑通真亚克力 120fps 与 `libghostty-vt`/自研终端；**M1.2（后 2~3 周）** 只接 **Codex（`codex app-server`）+ Claude Code（`stream-json`）或 `agy acp`**，跑通 VSync 合批吐字 + Job Object 回收闭环。这样既不贪多烂尾，又确保 Phase 1 出闸证明的是真正的“Agent 编排器”而非单纯的空终端壳。

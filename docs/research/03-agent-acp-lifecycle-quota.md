# Castor 主流 Agent 接入（ACP+终端）、进程生命周期与上游实时额度直查深度审查报告（Round 1）

> **审查对象**：`docs/SPEC.md`（2.2 节双轨 Agent 接入与生命周期、2.5 节上游实时额度查询、4 节 Phase 1 验收红线）  
> **审查角色**：Agent 协议编排、生命周期与上游认证首席审查官  
> **结论定性**：`SPEC.md` 的底层渲染与零开销内核方向极硬核，但在 **ACP 协议栈现实、聊天↔终端双视图定义、闲置进程回收边界、上游 OAuth 实时额度直查** 四个关键环节存在 **5 个足以导致架构返工甚至用户封号的认知错位与致命死角**，必须在 Phase 1 写代码前彻底修正。

---

## 1. 致命死角（Showstoppers — 认知错位或必踩大坑）

### 死角一：“主程序死抠 ≤20MB，却把 ACP 适配器当首选”——套娃 Node/Bun 进程将直接击穿内存与启动体验
- **SPEC 原假设**：首选走 ACP（JSON-RPC over stdio），主流 Agent（含通过适配器接入的 Claude Code、Codex）统一接入。
- **残酷现实**：
  1. **最核心的两大王者并不原生说 ACP**：
     - **Claude Code** 官方本体是 Bun AOT 编译的独立二进制，原生结构化接口是 `--input-format stream-json --output-format stream-json`。若走官方/社区 ACP 适配器（`@agentclientprotocol/claude-agent-acp`，原 `@zed-industries/claude-code-acp`），它是一个 **Node.js/TypeScript 进程**，底层包着 `@anthropic-ai/claude-agent-sdk` 再去 spawn `claude` 子进程——**一聊就起双进程套娃**，白吃 **80~150MB 额外 Node 内存 + 1~2 秒冷启延迟**，且适配器版本天然滞后于 Claude Code 官方新工具/审批协议。
     - **OpenAI Codex** 官方原生协议是 Rust 写的 **`codex app-server`**（JSON-RPC 2.0 over stdio），不仅零适配层内存开销、原生支持 `thread/resume`，还**自带实时额度推送**；而走 `codex-acp`（原 `zed-industries/codex-acp`，现迁至 `agentclientprotocol/codex-acp`）等于在原生 JSON-RPC 外再套一层翻译，反而丢掉了原生额度事件等独有能力。
  2. **原生 ACP Agent 自身也是内存巨兽**：
     - **Gemini CLI (`gemini --acp`)** 基于 Node.js，单实例起步即吃 120~200MB。
     - **OpenCode (`opencode acp`)** 底层已迁移至 Bun + TypeScript，且 `opencode acp` 会另起独立 Server 实例不复用桌面端，单实例常驻内存动辄 300MB~1GB+（叠加上 Bun SQLite `mmap` 与内置 LSP 后更容易失控）。
- **结论**：Castor 主程序压到 15MB 如果换来“开 5 个会话背后藏 5 个 Node 桥接器吃掉 1.5GB 内存”，用户体验上“极致轻量”的卖点会被彻底嘲讽。**绝不能“唯 ACP 论”，必须把“一等公民直连原生结构化协议”放在 ACP 适配器之前，并对支持单进程多会话的运行时启用按工作区复用的会话多路复用（Session Multiplexing）**。

### 死角二：“聊天视图 ↔ 底层原始终端双视图无缝切换”在物理上不存在
- **SPEC 原假设**：轨道 A 提供结构化原生聊天界面，同时支持“聊天视图 ↔ 底层原始终端双视图无缝切换”。
- **拆穿真相**：
  - 走 ACP / `stream-json` / `codex app-server` 启动的进程运行在**无头（Headless）JSON 管道模式**，**压根不绑定 ConPTY，也不渲染任何 TUI 界面**；
  - 走 ConPTY 启动的交互式 TUI Agent 输出的是面向终端字符网格的 VT/ANSI 控制序列，**根本没有可供聊天气泡与工具卡片渲染的结构化事件流**。
  - **同一个存活的 Agent 进程，不可能既吐结构化 JSON 又吐交互式 TUI**。所谓“双视图实时无缝切换”如果不拆解清楚，研发阶段会立刻陷入死胡同。
- **竞品真实做法**：
  - **Orca** 根本不是实时双渲染，而是显式的**会话接力（Session Handoff）**——菜单动作直接就叫 *"Resume in New Native Chat"* / *"Resume in New CLI"*（用同一个 `session_id` 在另一种运行模式下重连续聊）。
  - **Zed** 干脆把 Agent Threads（结构化面板）和 Terminal Threads（独立终端线程）彻底拆开。
  - **Conductor** 的“切终端”是把工具执行流或工作区 Shell 弹成 Big Terminal Mode，而不是把 Claude 聊天进程变成 TUI。
- **架构纠偏**：必须把该需求明确拆成两件独立的事——**① 真并行的“工具执行实时 PTY”（Live Tool Terminal）** 与 **② 显式重启接力的“聊天 ⇄ 原生 TUI 模式接力”（Session Mode Handoff）**。

### 死角三：“首选 Castor 独立 OAuth 直连消费级订阅查额度”直接踩中三大厂商封号与白名单死线
- **SPEC 原假设**：2.5 节把“首选通过上游标准 OAuth 登录直接请求 Claude、OpenAI/ChatGPT、Google 实时 5h/周限额”作为核心路径，次选允许安全复用本地 CLI 凭证。
- **实证打脸（极其危险）**：
  1. **三巨头均无公开稳定的消费级订阅额度 API**：
     - Claude Pro/Max 的 `api.anthropic.com/api/oauth/usage`、ChatGPT/Codex 的 `chatgpt.com/backend-api/wham/usage`、Google Gemini/Antigravity 的 `cloudcode-pa.googleapis.com`（`retrieveUserQuota*`），**全部是未文档化的内部私有端点**。
  2. **第三方桌面端拿不到消费级 OAuth Client ID，硬抄等于违约/封号**：
     - **Anthropic** 已明确更新 Legal/Compliance 政策，严禁第三方工具/包装器使用消费级（Free/Pro/Max）OAuth 凭证，服务端已实装拦截（返回 *"This credential is only authorized for use with Claude Code..."*），且外部高频查询 `/api/oauth/usage` 极易触发持续 HTTP 429。
     - **Google** 已针对第三方工具/切号器复用 Gemini CLI / Antigravity OAuth 凭证查额度或代理调用发动大规模自动化封号（`403 PERMISSION_DENIED: This service has been disabled in this account for violation of Terms of Service`）。
     - **OpenAI** 同样不开放第三方消费级 ChatGPT OAuth Client ID。
  3. **复用本地凭证暗藏单次 RT 轮换“踢下线”致命坑**：
     - `~/.codex/auth.json` 和 `~/.claude/.credentials.json` 均采用**严格单次有效（Single-Use）Refresh Token 轮换机制**。一旦 Castor 和原生 CLI 并发刷新 RT，或 Castor 刷新后未与原生 CLI 的锁/原子写策略完全一致，立刻触发 `refresh_token_reused` / `refresh_token_invalidated`，直接把用户的官方 CLI 踢掉登录，甚至引发风控锁定。
- **正确破局路线**：放弃“Castor 自己拿消费级 OAuth 直打私有端点”的幻想，改走 **“官方公开 API（DeepSeek/OpenRouter/API Key）+ 官方 CLI 进程自吐遥测（`codex app-server` `account/rateLimits`、Claude Code Status Line JSON）”** 为主通道，私有端点直连彻底降级为**默认不内置、严格只读 AT 永不刷 RT 的热更新外部插件**。

### 死角四：盲信 ACP 都能无损 `resume`——协议 `session/load` 与 `session/resume` 严重分裂，乱杀闲置必丢上下文
- **协议碎片现实**：
  - ACP 规范里存在两条分裂路径：**`session/load`**（要求 Agent 恢复上下文并把全量历史通过 `session/update` 逐条重放给客户端）与 **`session/resume`**（仅重新挂载后端上下文句柄，**不重放历史**）。
  - 现实中大量 Agent 并不完整支持跨进程无损恢复：
    - **GitHub Copilot CLI (`copilot --acp`)** 目前 ACP 会话高度进程内局部化（process-local），跨进程重建后的 `session/load` 支持存在明显缺口；
    - **Goose (`goose acp`)** 原生 CLI 支持 `-r`，但 ACP 模式下会话 ID 与本地 SQLite 映射不完整，不支持开箱无损 resume；
    - **Aider** 及所有轨道 B 终端兜底 Agent，内存态会话/交互式 Shell 环境变量一旦进程被杀，**上下文与终端现场永久丢失**。
- **双重大坑**：
  1. 如果 Castor 依赖 Agent 的 `session/load` 回放来渲染聊天界面，切回一个挂起会话不仅要傻等 1~3 秒冷启，碰到只支持 `session/resume` 或不支持重放的 Agent 还会直接打开**空白聊天框**。
  2. 如果闲置回收器对所有会话一视同仁“超时即杀”，会把不可恢复型 Agent（Aider / 交互终端）的工作现场直接毁掉。
- **铁律**：Castor 必须自建**本地规范化事件日志（Canonical Transcript Store）**作为 UI 展示的唯一真相源；且生命周期引擎必须读取每个 Driver 的 `CapabilityFlags::LosslessResume`，**严禁自动静默回收不支持无损恢复的会话**。

### 死角五：Windows 下不按“Job Object 隔离树 + 活跃度守卫 + 软水位预警”做回收，必酿成误杀与孤儿僵尸灾难
- **误杀灾难**：仅凭“UI 面板 15 分钟无鼠标键盘交互”判断闲置，会直接杀掉正在后台跑 `cargo build` / `pytest` / 数据库迁移的 Agent，留下 `.git/index.lock` 锁死 Worktree；或者杀掉正卡在**等待用户点击“允许执行”审批弹窗**的关键任务。
- **孤儿进程灾难**：Windows 上 `TerminateProcess` 杀掉 Agent 父进程或调用 `ClosePseudoConsole`，**完全不会杀死孙子进程**（如 `claude -> pwsh -> node -> vite/chromium`）。这些孤儿进程会继续吃光内存、死锁 Git Worktree 目录导致无法删除分支。
- **硬限制 OOM 灾难**：若在 Windows Job Object 上草率配置硬上限 `JOB_OBJECT_LIMIT_JOB_MEMORY`，超出阈值时操作系统会直接让 Agent 随机分配内存失败崩溃，连 `session_id` 和文件写盘都来不及刷完。必须使用 **`JobObjectNotificationLimitInformation` + IOCP 软水位通知**驱动优雅淘汰。

---

## 2. 主流 Agent 接入协议与 Resume 能力全景矩阵

### 2.1 市面主流 Agent 协议、运行时与续聊能力实测盘点

| Agent | 底层运行时与单实例内存量级 | 原生结构化协议 | ACP 支持现状 | Resume / 历史恢复能力真相 | Castor 推荐接入轨道 |
| :--- | :--- | :--- | :--- | :--- | :--- |
| **Claude Code** | Bun AOT 独立二进制<br>（基线 ~80–180MB，长会话易涨） | **原生支持**：`-p --input-format stream-json --output-format stream-json` | **无原生 ACP**<br>依赖 `@agentclientprotocol/claude-agent-acp`（Node.js + SDK **双进程套娃**，多吃 80–150MB） | **极强**：磁盘持久化在 `~/.claude/projects/`，原生 `--resume <session_id>` 跨进程/跨模式（stream-json ↔ TUI）无损续聊 | **Tier 1 直连原生 `stream-json`**<br>（绕开 Node ACP 适配器！） |
| **OpenAI Codex** | Rust 独立二进制<br>（基线 ~30–80MB，极轻） | **原生支持**：`codex app-server --listen stdio://`（完整 JSON-RPC 2.0） | **无原生 ACP**<br>依赖 `agentclientprotocol/codex-acp`（Rust 桥接层） | **极强**：磁盘持久化在 `~/.codex/sessions/`，原生 `thread/resume`（JSON-RPC）与 `codex resume`（TUI）互通，**且自带实时额度 RPC** | **Tier 1 直连原生 `codex app-server`**<br>（功能最全、内存最低、零风控额度） |
| **Gemini CLI** | Node.js<br>（基线 ~120–220MB） | JSON headless 输出 | **官方原生 ACP**：`gemini --acp`（旧旗标 `--experimental-acp`） | **良好**：握手声明 `loadSession: true`，支持 `session/load` 重放历史；客户端需自行持久化 `sessionId` + `cwd` | **Tier 2 直连原生 ACP** |
| **OpenCode** | Bun / TypeScript（已非纯 Go）<br>（基线 ~300MB–1GB+，重度偏高） | HTTP/SSE Server + ACP | **官方原生 ACP**：`opencode acp`（注意会另起独立 Server 实例） | **良好（需 v2.2+）**：支持 `session/load`，早期版本有 base64 图片/后台 transcript 内存泄漏，须严格配合回收与版本检查 | **Tier 2 直连原生 ACP**（强依赖闲置回收） |
| **Cursor CLI (`agent`)** | 独立发行 CLI（`agent` / `cursor-agent`）<br>（基线 ~100–200MB） | **原生支持**：`agent -p --output-format stream-json --stream-partial-output` | **原生 ACP**：`agent acp`（支持 `loadSession: true`） | **良好**：会话存于 `~/.cursor/chats/`，支持 `--resume <chatId>` / `--continue` 及 ACP `session/load` | **Tier 2 直连原生 ACP**（或 `stream-json` 备选） |
| **GitHub Copilot CLI** | Node.js / 发行包<br>（基线 ~100–180MB） | 交互 CLI + ACP | **官方原生 ACP**：`copilot --acp --stdio` | **存在明显短板**：TUI 支持 `--resume`（存于 `~/.copilot/session-state/`），但 **ACP 模式会话高度进程内局部化**，跨进程/跨模式 `session/load` 不稳定 | **Tier 2 原生 ACP**（回收器标记 `LosslessResume = ProbeRequired/False`，禁止静默强杀） |
| **Kimi CLI** | Python / 发行包<br>（基线 ~80–150MB） | 交互 CLI + ACP | **官方原生 ACP**：`kimi acp` | **中等偏良**：声明 `loadSession: true` 与 `sessionCapabilities.resume`，但部分版本重放同步存在延迟边界，需以 Castor 本地日志渲染为准 | **Tier 2 直连原生 ACP** |
| **Goose (Block)** | Rust 二进制<br>（基线 ~30–70MB） | 交互 CLI + ACP | **官方原生 ACP**：`goose acp` | **短板**：CLI 原生支持 `goose session -r`，但 **ACP 模式下 session ID 与本地 SQLite 映射不完整，开箱 resume 不可靠** | **Tier 2 原生 ACP**（回收器降级保护） |
| **Aider** | Python<br>（基线 ~90–160MB） | 无结构化双向 RPC | **无原生 ACP**<br>仅有社区 Node 包装器 `aider-acp`（不稳定、维护滞后） | **弱（状态耦合 Git + 本地聊天 md）**：无规范 session_id 协议，强杀易丢内存上下文与未落盘状态 | **Tier 4 轨道 B 原生 ConPTY 终端兜底** |
| **GLM / DeepSeek / Qwen 类 CLI** | 生态分化（详见下方拆解） | 极度碎片化 | 多数无独立官方维护的原生 ACP CLI（Qwen Code 衍生自 Gemini CLI 例外） | 取决于所承载的 Harness（宿主框架） | **推荐经“Provider Profile 注入”复用 Claude Code / OpenCode**，专用小众 CLI 走 **轨道 B 终端兜底** |

> **国产模型 CLI（GLM / DeepSeek / Qwen）的真实接入真相**：  
> 市面上绝大多数使用 DeepSeek / GLM / Qwen 做重度编程的开发者，**并不是**在用各家简陋的自研 CLI，而是利用其官方提供的 **Anthropic Messages API 兼容端点**（通过 `ANTHROPIC_BASE_URL` + `ANTHROPIC_API_KEY` 注入给 Claude Code）或直接在 OpenCode / Goose 中切换 Provider。  
> **对 Castor 的设计启示**：Castor 根本不需要为每家国产大模型硬写一套脆弱的专属适配器！只需在 **Profile（启动配置模板）** 层支持环境变量覆写（如一键创建“Claude Code + DeepSeek 后端”、“Claude Code + GLM Coding Plan 后端”），就能瞬间以 **0 额外适配代码** 享有最高级别的原生结构化流式体验与无损 Resume。

### 2.2 Castor 统一 `AgentDriver` 四级分层架构（拒绝被适配器拖垮）

为守住“主程序 ≤20MB + 启动快 + 不被外部适配器版本脱节绑架”的底线，Castor 内核（`castor.core` 纯 C++26 Modules）不直接把 UI 绑死在 ACP 协议上，而是抽象一层极薄的内部规范事件总线 **`CanonicalEvent`**（`TurnStart` / `TextDelta` / `ThinkingDelta` / `ToolCallStart` / `ToolPtyAttach` / `PermissionRequest` / `UsageTelemetry` / `TurnEnd`），向下挂载四级驱动：

```text
                       ┌───────────────────────────────────────────┐
                       │     Castor UI & Session Orchestrator      │
                       │  (Canonical Transcript Store = UI 真相源)  │
                       └─────────────────────┬─────────────────────┘
                                             │ 统一 C++26 概念接口: AgentDriver
          ┌──────────────────┬───────────────┴───────────────┬──────────────────┐
          ▼                  ▼                               ▼                  ▼
 ┌─────────────────┐ ┌──────────────────┐         ┌────────────────────┐ ┌──────────────┐
 │ Tier 1: Native  │ │ Tier 2: Native   │         │ Tier 3: Out-of-Proc│ │ Tier 4: Pure │
 │ Direct Drivers  │ │ ACP Driver       │         │ External Adapters  │ │ ConPTY Track │
 │ (零中间桥接层)    │ │ (内置 C++26 ACP) │         │ (扩展协议按需拉起)  │ │ (终端兜底)    │
 ├─────────────────┤ ├──────────────────┤         ├────────────────────┤ ├──────────────┤
 │• CodexDriver    │ │• Gemini CLI      │         │• 第三方社区 ACP    │ │• Aider       │
 │  (app-server)   │ │• OpenCode        │         │  桥接器（隔离崩溃   │ │• 任意交互CLI │
 │• ClaudeDriver   │ │• Cursor (`agent`)│         │  并标明额外内存税）│ │• 自定义 Shell│
 │  (stream-json)  │ │• Kimi / Copilot  │         │                    │ │              │
 │                 │ │• Goose           │         │                    │ │              │
 └─────────────────┘ └──────────────────┘         └────────────────────┘ └──────────────┘
```

#### 对抗 Node/Bun 适配器内存膨胀的三大硬核手段
1. **一等公民去桥接化**：针对占 80%+ 日活的 **Claude Code** 与 **Codex**，用纯 C++26 反射直连官方原生 JSONL / JSON-RPC，彻底砍掉 `@agentclientprotocol/claude-agent-acp` 的 Node.js 中间层，每个 Claude 会话立省 **80~150MB 内存** 和 **1~2 秒冷启时间**。
2. **单进程多会话多路复用（Process Host Pooling）**：ACP 协议（`session/new`）与 `codex app-server`（`thread/start`）天然支持**一个后台进程同时托管多个会话**。
   - **策略**：在**同一安全上下文/环境变量配置**下，允许把同一个 Agent 类型的多个普通会话复用到 1 个 Host 进程中（例如 8 个 Gemini 会话共用 1 个 `gemini --acp` 进程，内存从 1.4GB 压到 ~250MB）；
   - **安全边界**：当会话绑定了**独立的环境变量 Profile（不同 API Key / Proxy）**或用户开启了“强进程隔离（单会话独立 Job Object）”时，才拆分成独立 Host 进程，并把崩溃爆炸半径限制在单组内。
3. **能力探测驱动（Capability Negotiation）+ 版本防漂移**：
   - 启动时动态检测 CLI 版本与协议能力矩阵（`supports_load_session`、`supports_resume_only`、`supports_rate_limit_telemetry`、`supports_tool_pty_delegation`），不硬编码假设。
   - 对 Tier 3 外部适配器实行**版本清单锁定 + 独立扩展目录按需下载**（复用 `SPEC.md` 2.7 节按需进程外扩展），官方 CLI 升级导致适配器协议破裂时，无需重编 Castor 主程序即可热更新驱动插件。

---

## 3. 进程生命周期（Windows Job Object + 状态机）与双视图真相方案

### 3.1 完整进程生命周期状态机（不止三态，必须细化“防误杀保护态”）

`SPEC.md` 的三态（`Running → Idle → Suspended`）对产品介绍够用，但工程落地必须拆成 **6 个明确状态**，否则无法处理权限审批、后台编译和优雅退出：

```mermaid
stateDiagram-v2
    [*] --> Spawning: 创建会话 / 用户唤醒
    Spawning --> Active: 握手成功 & 拿到 session_id
    Spawning --> Faulted: 启动失败 / 协议不兼容

    state Active {
        [*] --> Streaming: 模型吐字 / 工具调用中
        Streaming --> WaitingApproval: 等待用户权限审批 [禁杀锁]
        WaitingApproval --> Streaming: 用户批准/拒绝
        Streaming --> BgSubprocessBusy: Turn 表面结束但子进程树仍活跃 [禁杀锁]
    }

    Active --> CleanIdle: Turn 终态 + 无审批 + 子进程树静默
    CleanIdle --> Active: 用户发送新消息

    CleanIdle --> Draining: 闲置超阈值 OR 内存软水位驱逐\n(且满足 LosslessResume == true)
    Draining --> Suspended: 优雅退出完成 / 超时强杀 Job Object
    Suspended --> Resuming: 用户切回并输入(或点击唤醒)
    Resuming --> Active: 重新拉起进程 + resume(session_id)

    CleanIdle --> SoftWarnIdle: 闲置超阈值但 LosslessResume == false\n(如 Aider / 交互终端，严禁静默杀！)
    SoftWarnIdle --> Active: 用户继续交互
    SoftWarnIdle --> Suspended: 用户手动确认归档/关闭
```

> **核心交互优化（“零感知冷启”）**：用户点击一个 `Suspended` 状态的旧会话时，Castor **不要立刻拉起子进程**！先 **≤ 5ms 瞬间渲染本地 Canonical Transcript Store 里的完整聊天记录**（满足翻阅需求，0 进程开销）；只有当用户**真正聚焦输入框准备打字（可配置预热）或按下回车发送**时，才触发 `Resuming` 后台拉起进程并调用 `resume`。这能把“只是点开看看历史记录”带来的无谓冷启直接降为 0。

### 3.2 绝对不可自动回收的 6 条“禁杀红线”（Eviction Guard）

生命周期调度器在把任何会话推入 `Draining` 前，必须通过位掩码守卫检查（`can_evict == true` 仅当以下 6 条**全部为假**）：

| 红线编号 | 禁杀场景 | 检测手段（工程落地） | 若误杀的后果 |
| :--- | :--- | :--- | :--- |
| **G1** | **Turn 仍在进行中** | 协议层未收到终态事件（`TurnEnd` / `result` / `stopReason`），或过去 30s 内 stdio/ConPTY 仍有字节吐出 | 截断正在写一半的源码文件，破坏代码库 |
| **G2** | **等待用户审批或输入** | 状态处于 `WaitingApproval`（ACP `session/request_permission` 未回复、工具审批挂起、子 Agent 编排等待回包） | 用户切回来点“同意”，背后进程已死，审批链断裂 |
| **G3** | **子进程树存在活跃后台任务** | 通过 `QueryInformationJobObject(..., JobObjectBasicProcessIdList)` 检查 Job 内进程数 > Host 自身，**或** 采样两次 `JobObjectBasicAccountingInformation` 的 `TotalUserTime + TotalKernelTime` 差值 > CPU 活跃阈值（如 2%） | 杀掉正在跑的 `cargo build` / `npm test` / `pytest`，残留 `.git/index.lock` |
| **G4** | **持有有状态 MCP Server / 显式 Pin** | 会话标记 `user_pinned == true`，或挂载了宣告有持久连接状态的本地 MCP（如 Playwright 浏览器调试、DB 事务会话） | 丢失登录态浏览器或连接上下文，产生僵尸浏览器进程 |
| **G5** | **Driver 不支持无损 Resume** | `CapabilityFlags::LosslessResume == false`（Aider、纯 ConPTY 终端、Copilot ACP 跨进程受限模式、Goose ACP） | **永久丢失用户的对话记忆与终端工作现场**，引发严重信任崩塌 |
| **G6** | **刚失焦的宽限期（Anti-Thrashing）** | 距离上次切走面板不足 `grace_window`（默认 120s），或处于当前可见分屏视口内 | 用户在双分屏间来回对照时反复杀起进程（抖动雪崩） |

#### 不支持无损 Resume 的会话如何优雅处理？
- **绝不静默强杀**，也不造假骗用户“会自动恢复”。
- 当此类会话进入长期闲置（如 30 分钟无活动）或系统内存告警时，状态转为 `SoftWarnIdle`：
  1. 在标签页显示低调的灰琥珀色“闲置耗内存（185 MB · 不可自动续聊）”徽标；
  2. 提供一键操作：**「导出终端文本快照并关闭」**（保存全部 Logical-Line 滚动历史到 Castor 只读归档供日后检索，再干净释放进程）或 **「保持常驻（Pin）」**。

### 3.3 Windows Job Object 硬核防孤儿与 ConPTY 防死锁规范

Windows 上要真正做到“杀得干净、不留孤儿、不锁 Git Worktree、不死锁主程序”，必须严格执行以下 5 条系统编程铁律：

1. **零竞态创建与强制绑树**：
   - 每个独立 Agent 隔离单元创建专属匿名 Job Object：`CreateJobObjectW(nullptr, nullptr)`。
   - 配置基础限制：`JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE`（确保哪怕 Castor 主程序崩溃闪退，Windows 内核也会瞬间清扫整个 Agent 孙子进程树）。
   - **默认严禁设置 `JOB_OBJECT_LIMIT_BREAKAWAY_OK` / `SILENT_BREAKAWAY_OK`**，防止子进程（如某些脚手架工具）擅自通过 `CREATE_BREAKAWAY_FROM_JOB` 逃逸出监管。如果用户确实需要启动长期驻留的 Dev Server，必须通过 Castor 显式的“独立托管终端（`keep-open` 独立 Job）”启动。
   - 启动时序必须为：**`CreateProcessW(..., CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT, ...)` → `AssignProcessToJobObject(hJob, pi.hProcess)` → 关联 IOCP → `ResumeThread(pi.hThread)`**。绝不能等进程跑起来后再 `Assign`，否则进程前 5ms 派生出的子进程会漏网，且早期分配的内存不会被 Job 计账。
2. **嵌套 Job 兼容**：
   - Windows 8+ 原生支持嵌套 Job Object。当 Castor 自身运行在 IDE 调试器、测试运行器或沙箱 Job 内时，直接为子 Agent 创建嵌套 Job 即可，但必须捕获 `AssignProcessToJobObject` 的返回码并在日志中记录宿主 Job 约束，防止外层 Job 限制冲突。
3. **ConPTY + Job Object 优雅退出的严格时序（防 `ClosePseudoConsole` 死锁）**：
   - Windows ConPTY 有个极隐蔽的死锁坑：**如果输出读取管道（`hPipeOut`）没人继续读空，直接调用 `ClosePseudoConsole` 会永久阻塞卡死调用线程**。
   - **标准关闭序列**：
     1. **优雅通知阶段（T = 0s）**：协议轨发送取消/退出指令并关闭子进程 `stdin` 写端；ConPTY 轨向输入端发送优雅退出信号（或 `exit`）并停止写入；
     2. **宽限等待阶段（T = 0~3s）**：在后台 IOCP/等待线程监听 `JOB_OBJECT_MSG_ACTIVE_PROCESS_ZERO`（代表整棵进程树已自然清空）；
     3. **强制清树阶段（T = 3s 超时）**：调用 `TerminateJobObject(hJob, 0)`，一次性终结所有顽固孙子进程；
     4. **ConPTY 排空与释放**：保持 ConPTY 读线程继续 drain 直到收到 `ERROR_BROKEN_PIPE` / EOF，随后在非 UI 线程调用 `ClosePseudoConsole(hPC)`，最后按序关闭 `hJob`、进程/线程句柄与管道句柄。
4. **内存水位主动回收（软通知驱动，严禁用硬 OOM）**：
   - **严禁**给 Agent Job Object 设置硬性 `JOB_OBJECT_LIMIT_JOB_MEMORY`（触发时会直接让子进程 malloc 失败暴毙，写坏正在修改的代码文件）。
   - **正确做法**：
     - **单会话异常膨胀预警**：给每个 Job 配置 **`JobObjectNotificationLimitInformation`**（软阈值，如单个 Agent 树突破 1.5GB 提交内存），挂载到全局 IOCP 接收异步 **`JOB_OBJECT_MSG_NOTIFICATION_LIMIT`** 事件（标记该会话为“内存异常膨胀”，优先进入淘汰队列或弹出告警）。
     - **全局内存压力驱逐（Memory Pressure Eviction）**：订阅 Windows 内核 **`CreateMemoryResourceNotification(LowMemoryResourceNotification)`** 并结合低频采样 `GlobalMemoryStatusEx`（或 Castor 自定总 Agent 内存预算上限，如默认物理内存 40%）。
     - **驱逐打分公式**：仅在满足 `CleanIdle && can_evict == true` 的候选池中计算淘汰优先级（高分先回收）：
       $$\text{EvictScore}(s) = 0.5 \cdot \frac{\text{WorkingSetMB}(s)}{100} + 0.35 \cdot \frac{\text{IdleSeconds}(s)}{60} + 0.15 \cdot \text{IsMultiSessionLeakProne}(s) - 0.4 \cdot \text{FocusRecencyBonus}(s)$$
     - 每次只优雅回收排名第 1 的会话，等待 2 秒复查水位；若候选池为空（全是正在干活的活跃会话）而内存依然紧绷，**只弹系统级内存预警条，绝不替用户盲杀活跃任务**。

### 3.4 “聊天视图 ↔ 终端视图”无歧义落地真相方案

彻底废除“对同一进程双视图无缝切换”的模糊表述，拆成两个清晰、100% 可工程实现的产品能力：

1. **能力 A：Live Tool PTY（工具执行实时终端 —— 真并行，0 进程重启）**
   - 当 Agent 在结构化聊天中调用 Shell 工具（运行构建、测试、脚本）时：
     - 对支持 Client-Side Terminal Delegation 的 ACP Agent（遵循 ACP `terminal/create` 协议），由 Castor 直接在自研 GPU ConPTY 中拉起该命令，把输出实时流式渲染到聊天气泡的折叠终端卡片中，用户随时可点击 **「弹至旁路分屏」** 以 120fps 实时盯着日志甚至接管交互输入。
     - 对内部自己执行 Shell 的 Agent（如 Claude Code `stream-json`），在聊天气泡内复用自研轻量 ANSI 文本段渲染其 `tool_result` 流式片段，不伪造假交互 PTY。
2. **能力 B：Chat ⇄ Native TUI Handoff（会话模式接力 —— 显式切换，基于 `session_id` 续聊）**
   - **UI 文案诚实明确**：按钮命名为 **「转入原生终端续聊」** / **「转回结构化聊天」**（而非含糊的“切换视图”）。
   - **执行状态机**：
     1. 检查当前会话 `Turn` 是否空闲（若正在吐字，提示“等待本轮完成或先中断后再接力”）；
     2. 冻结输入框，落盘当前 `session_id`、工作目录与 Castor 本地 Transcript；
     3. 优雅关闭当前模式进程（等待文件锁与 JSONL 会话日志 flush 完毕——**关键防损坏步骤：必须确认原进程完全退出释放 `~/.claude/` 或 `~/.codex/` 会话文件写锁后，再启动目标模式**！）；
     4. 拉起目标模式：
        - 聊天 → 终端：在自研 ConPTY 中启动 `claude --resume <id>` / `codex resume <id>` / `cursor-agent --resume <id>`；
        - 终端 → 聊天：在对应 Tier 1/2 驱动中拉起进程并传入 `session_id` 执行 `resume`（注意：用户在终端里新增的对话，由 Castor 通过监听会话文件变更或解析 `loadSession` 增量同步回聊天面板）。
   - **不支持双向接力的 Agent**：例如 Aider（仅终端）或 Copilot CLI（ACP 跨进程受限），直接禁用对应方向按钮，Tooltip 明确提示“该 Agent 协议暂不支持跨模式会话接力”。

---

## 4. 上游实时额度直查的风险拆解与稳妥落地架构

### 4.1 六大主流上游真实额度接口与风控全景表

| 上游服务 | 实际额度查询端点 | 接口性质 | 认证方式 | OAuth Client 白名单限制 | RT 轮换竞争风险 | 风控与封号等级 |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| **Anthropic Claude (Pro/Max)** | `api.anthropic.com/api/oauth/usage` | **私有未文档化端点** | 消费级 OAuth Bearer Token | **极严（禁止第三方）**：明确违反消费级 ToS，服务端已拦截非 Claude Code 凭证 | **极高**：与 `~/.claude/.credentials.json` / Keychain 共享单次 RT，并发刷新即掉登录 | **🔴 极高危**（高频 429 + 拦截报错 + 封号风险） |
| **OpenAI ChatGPT / Codex** | `chatgpt.com/backend-api/wham/usage` | **私有未文档化端点** | 消费级 OAuth Bearer Token | **极严（无开放第三方消费级 Client ID）** | **极高**：`~/.codex/auth.json` 为**严格单次有效 RT 轮换**，竞争直接触发 `refresh_token_reused` 踢下线 | **🟠 高危**（易掉登录 + 私有端点随时改版） |
| **Google Gemini / Antigravity** | `cloudcode-pa.googleapis.com` (`/v1internal:retrieveUserQuota*`) | **私有内部端点** | Google 内部 OAuth Token | **极严（明确禁止第三方包装/复用）** | **中~高** | **🔴 极高危**（Google 已发动大规模 `403 PERMISSION_DENIED` 自动化封号潮） |
| **GLM / 智谱 Coding Plan** | `open.bigmodel.cn/api/monitor/usage/quota/limit`（或 Z.AI 对应路径） | **半公开/社区逆向端点**（非正式 SLA 契约） | Coding Plan API Key / 登录凭证 | 无标准 OAuth 限制，但端点路径与 JSON 结构可能随套餐调整变更 | 低（API Key 模式无 RT 轮换） | **🟡 中等**（主要风险是接口漂移失效，而非封号） |
| **DeepSeek** | `GET https://api.deepseek.com/user/balance` | **✅ 官方公开稳定 API** | `Authorization: Bearer <API_Key>` | 无限制 | 无（静态 API Key） | **🟢 安全合规**（返回 `is_available` / `total_balance` / `granted_balance` / `topped_up_balance`） |
| **OpenRouter** | `GET /api/v1/key`（单 Key 限额）<br>`GET /api/v1/credits`（账户总余额） | **✅ 官方公开稳定 API** | `Authorization: Bearer <API_Key>` | 无限制 | 无（静态 API Key） | **🟢 安全合规** |

### 4.2 三大核心风险深度拆解

1. **风险一：OAuth Client ID 与回调限制（彻底否决“Castor 独立消费级 OAuth 登录”）**
   - 消费级订阅制（Claude Pro/Max、ChatGPT Plus/Pro、Google AI Pro/Ultra）的定价依赖“仅限官方第一方低频人类交互客户端使用”的商业假设。因此三家均**绝不会**向第三方开源桌面端发放消费级 OAuth Client ID。
   - 如果 Castor 在开源仓库中硬编码提取自官方 CLI 的 `client_id` 走 PKCE 回调，不仅随时会被上游吊销或 UA/TLS 指纹封杀，更会让 Castor 项目本身面临厂商法务 DMCA/ToS 警告，甚至连累无辜用户被封号。
   - **唯一合法的独立 OAuth / Key 直连**：仅面向 **API 按量计费账户**（DeepSeek、OpenRouter、Anthropic/OpenAI 开发者平台 Billing/Usage API）。

2. **风险二：Refresh Token 轮换竞争（Token Rotation Race）与铁律**
   - 轮换型 RT 的本质是“一票一用”：当原生 CLI 和 Castor 持有同一份 `refresh_token_1`，只要 Castor 抢先发一次刷新拿到 `refresh_token_2`，上游认证服务器会立刻吊销 `refresh_token_1`；随后原生 CLI（尚未感知或正在并发刷新）提交 `refresh_token_1` 时，上游会判定发生 **Token Replay 攻击（令牌重放）**，直接吊销整个令牌家族，把原生 CLI 和 Castor 双双踢回浏览器重新登录！
   - **安全铁律（若保留可选的本地凭证只读模式）**：
     - **铁律 1 — 严格只读 AT，代码层面彻底禁止写回与刷新**：Castor 永远只读取本地凭证里的 `access_token`（并解析 JWT `exp` 字段做本地过期预判）。**绝不允许 Castor 持有或调用任何消费级 `refresh_token` 去请求上游 `/oauth/token` 端点！**
     - **铁律 2 — 过期即静默降级**：一旦检测到 `access_token` 已过期或上游返回 `401`，Castor 立即停止请求，界面温和显示 *“登录态待同步（下次与官方 CLI 交互后自动更新）”*，把刷新权 100% 留给官方 CLI 自己完成；监听凭证文件修改时间戳（`ReadDirectoryChangesW`）在官方 CLI 写回新 AT 后自动重新读取。

3. **风险三：账号风控与接口随时失效 —— 破局架构：三层分轨 + 官方进程被动遥测 + 可热更新插件**

与其顶着封号和 429 风险去逆向直打私有端点，Castor 应当采用更聪明、零封号风险的 **“三层额度采集架构”**：

| 层级 | 采集通道 | 覆盖上游 | 安全性与稳定性 | 落地方式 |
| :--- | :--- | :--- | :--- | :--- |
| **L1：官方公开账单 API（内置默认）** | 标准 HTTPS 直连公开文档端点 | DeepSeek、OpenRouter、标准 OpenAI/Anthropic API Key 账户 | **100% 合规稳定**，零风控、零 RT 竞争 | 内置极简懒汉模块，按需拉取 |
| **L2：官方 CLI 进程原生遥测（消费级首选破局方案！）** | **不碰凭证、不发额外私有 HTTP 请求**，直接订阅正在运行的官方 CLI 自己吐出的结构化限额数据 | • **OpenAI Codex**：通过 `codex app-server` 原生 JSON-RPC 调 **`account/rateLimits/read`** 与监听 **`account/rateLimits/updated`**（直接拿到 `primary` 5h 窗口百分比、`secondary` 周限额百分比、`resetsAt` 与 `planType`！）<br>• **Claude Code**：挂载官方正式支持的 **Status Line JSON 管道**（原生注入 `rate_limit.session.utilization` / `weekly.utilization` / `resets_at`）+ `stream-json` 的 `usage` / `total_cost_usd` 累加 | **极高安全**：所有网络请求、TLS 指纹、OAuth 刷新完全由官方二进制自己完成，**零 RT 竞争、零抓屏、零违规** | 深度集成在 Tier 1 Native Direct Driver 中，随会话自然回传 |
| **L3：独立可热更新 Provider 插件（默认不内置）** | 复用 `SPEC.md` 2.7 节的**进程外 JSON-RPC 扩展协议**（定义 `castor.quota.v1`：`quota/capabilities` + `quota/fetch`） | GLM Coding Plan（`/api/monitor/usage/quota/limit`）及其他社区自维护的私有端点查询器 | **风险与版本彻底隔离**：上游端点改路径或字段时，社区/用户只更新几 KB 的插件脚本，Castor 主程序零发版；涉及只读本地凭证时强制弹风险知情同意并锁死“永不刷新 RT” | 独立外部插件仓库，未安装 = 0 内存 0 风险 |

#### 防 429 与零闲置开销护栏（所有层级强制生效）
- **禁止后台定频轮询**：严格遵守懒汉契约，仅在三个时机触发拉取——① 用户点开额度浮窗（受最小冷却间隔 TTL ≥ 60s 保护）；② 某次 Agent Turn 刚结束时顺带更新（L2 渠道为被动推送，0 额外请求）；③ 用户手动点击刷新按钮（防抖 ≥ 15s）。
- **熔断器（Circuit Breaker）**：任一 Provider 收到 `401 / 403 / 429`，立刻进入指数退避或直接熔断挂起（`403` 永久熔断并弹出红字警告“上游风控拒绝，已自动禁用该插件”），绝不死循环重试害用户吃封禁。

---

## 5. Phase 1 最小验证闭环建议（先接哪 2 个 Agent、测哪些边界）

### 5.1 Phase 1 黄金 2-Agent 选型拍板

`SPEC.md` Phase 1 定位为“硬核技术可行性实验”，时间宝贵，必须选出**信息密度最高、能同时暴露所有核心架构风险的 2 个 Agent**（外加 1 个终端兜底对照）：

1. **首选 Agent #1：`OpenAI Codex`（走 Tier 1 直连原生 `codex app-server` JSON-RPC 2.0）**
   - **为什么必选它**：
     - 完整验证 **C++26 静态反射（`-freflection`）自动编解码 JSON-RPC 2.0** 的工程可行性；
     - 一次性跑通 **原生 `thread/resume` 无损续聊** + **零风控原生额度遥测（`account/rateLimits/read|updated`）**；
     - Rust 二进制自身内存极低，是检验 Castor“低内存高刷流畅吐字”的理想基准标杆。
   - *(注：如果团队主力开发完全重度依赖 Claude 而无 Codex 账号，则把 #1 替换为 **`Claude Code` 直连 `stream-json`**，并拿 `@agentclientprotocol/claude-agent-acp` 做内存与启动耗时对照组，用真机数据证明“去 Node 桥接层”的巨大收益。)*
2. **首选 Agent #2：`Gemini CLI`（走 Tier 2 原生 `gemini --acp`）**
   - **为什么必选它**：
     - 它是 **ACP 官方最早的参考实现之一**，原生支持 `gemini --acp` 与 `loadSession: true`，直接验证 Castor 内置纯 C++26 ACP 协议栈；
     - 它是 **Node.js 运行时**（单进程 120~200MB），天然适合用来实测 **“单进程多会话复用 vs 闲置回收释放内存”** 以及 **Windows Job Object 清杀 Node 子进程树**的真实表现。
3. **轨道 B 对照组（零协议开发量）**：在自研 ConPTY 中直接跑 **`Aider`**（或交互式 `pwsh` 跑构建脚本），验证终端兜底、无损 Reflow 与“不可自动续聊会话的防静默误杀逻辑”。

### 5.2 Phase 1 必须实测的 7 项硬核边界清单（通过标准）

除 `SPEC.md` 原有 5 条验收红线外，建议把以下 **7 项协议与生命周期边界实测** 纳入 Phase 1 出闸检查：

| 序号 | 边界压测场景 | 具体操作方法 | 量化验收标准 |
| :--- | :--- | :--- | :--- |
| **B1** | **主进程内存隔离与适配器成本对比** | 开启 3 个 Agent 会话连续吐字 10 分钟后全部关闭；若接 Claude，对比直连 `stream-json` 与 `@agentclientprotocol/claude-agent-acp` | 关闭所有会话后 Castor 主进程回落至 **≤ 20MB**（无堆碎片常驻泄漏）；记录直连 vs Node 适配器的真实 RSS 差值与冷启耗时差值 |
| **B2** | **无损 Resume + 本地日志瞬时首屏** | 开启长上下文会话（含代码修改与工具调用）→ 触发闲置回收杀掉子进程 → 点击切回该会话并继续追问上一轮变量名 | 切回瞬间 **≤ 10ms** 展示完整本地缓存历史（未触发冷启）；发送追问后后台自动拉起进程并成功 `resume`，Agent 准确记住前文上下文且 UI 无重复气泡 |
| **B3** | **后台长任务禁杀保护锁（G3）** | 让 Agent 执行一条耗时 3 分钟的模拟编译/测试脚本，将闲置超时临时设为 30 秒并切到其他分屏 | 超过 30 秒后 Job Object 检测到子进程树活跃，**绝不误杀**，脚本完整跑完并正常回传结果 |
| **B4** | **权限审批挂起禁杀保护锁（G2）** | 触发一次需要人工批准的 Shell/文件写入操作，停留在审批态不点，超过闲置超时 2 倍时间后再回来点“允许” | 会话保持存活，点击“允许”后任务正常继续，无断管报错 |
| **B5** | **Windows Job Object 防孤儿与防文件锁** | 在 Git Worktree 内让 Agent 派生 3 层嵌套子进程（`pwsh → node → 长驻本地端口进程`），分别测试 ① 优雅回收 ② 任务管理器强杀 Castor 主进程 | 两种场景下 3 秒内目标端口释放、系统进程表 **0 孤儿残留**，且 `git worktree remove` 可立即删除目录无文件占用报错 |
| **B6** | **ConPTY 高频刷屏关闭防死锁** | 让终端子进程以最大速率持续输出彩色中文日志，在刷屏中途连续 50 次强行关闭/回收终端面板 | **0 次 UI 线程卡死**、**0 次 `ClosePseudoConsole` 阻塞**、Windows 句柄数（Handle Count）无单调泄漏 |
| **B7** | **不可 Resume 会话诚实降级测试** | 在轨道 B 跑交互式 Shell 或 Aider，超过闲置阈值并触发模拟内存压力预警 | 调度器识别 `LosslessResume == false`，**绝不静默强杀**，正确转为 `SoftWarnIdle` 并提示用户手动快照关闭或 Pin |

---

### 建议对 `SPEC.md` 做出的 4 处前置修订（供协调者拍板）
1. **2.2 节轨道 A 升级为“原生结构化协议优先 + 原生 ACP 兜底 + 外部适配器插件化”**，明确 Claude Code（`stream-json`）与 Codex（`codex app-server`）不强制套 Node ACP 适配器。
2. **2.2 节明确拆解“聊天 ↔ 终端切换”**：拆为 **Live Tool PTY（工具执行真并行）** 与 **Chat ⇄ Native TUI Handoff（基于 `session_id` 的显式模式接力）**，消除“双视图实时同渲”误导。
3. **2.2 节补齐生命周期硬性约束**：明确写入 **Windows Job Object（`KILL_ON_JOB_CLOSE` + 软水位 IOCP 通知）**、**6 条禁杀红线** 以及 **不可 Resume 会话严禁静默回收**。
4. **2.5 节重写上游额度架构**：删除“首选 Castor 独立 OAuth 直连消费级订阅”的高危表述，改为 **L1 官方公开账单 API + L2 官方 CLI 进程原生遥测（`codex app-server` / Claude Status Line）+ L3 可热更新外部插件（默认不内置、严格只读 AT 永不刷 RT）**。

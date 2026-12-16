# Castor 全端跨平台与 Android 本地运行时红队总审（Round 1）

> 审查对象：`docs/SPEC.md`
> 立场：全局红队 + 全端跨平台架构师。不和解、不和稀泥。
> 证据口径：**实测** / **文档** / **推断**，逐条标注。实测数据来自本机 Windows 11（10.0.22631）+ MSVC 14.51.36231 + RTX 4060 Laptop / Intel UHD 双显卡，2026-12-16。

---

## 0. 执行摘要（先看这一页）

SPEC 的产品判断（对标 Orca、原生 GPU 终端、Agent 编排、真跨端）方向是对的。但**三条“硬指标”里有两条物理上不成立，一条在 Android 上直接判死刑**。按现在这份 SPEC 开工，最可能的结局是：Phase 1 砸 3~6 个月做出一个漂亮但内存 60~80MB 的窗口，红线一条没过，项目以“技术太超前”收场。

**五条致命结论：**

1. **“空载 ≤ 20 MB”在 Windows GPU 合成路径上不可能。** 实测最小 D3D11 + DirectComposition 空窗口（不画任何文字、无布局树、无会话）工作集 **78.6 MB / 私有 82.4 MB**；对照的纯 GDI 空窗口也有 **54.4 MB / 34.8 MB**。这是 Windows 桌面进程的地板，不是代码写得烂。
2. **C++26 静态反射（P2996）把全端架构锁死在 GCC 16 一棵树上。** 实测本机 MSVC 14.51（VS 2026）对 `<meta>` 直接报 C1083 找不到头文件；GCC 16 是当前唯一已发布且能生成目标码的实现。而 macOS 必须用 Apple Clang、iOS 只有 Apple Clang、Android NDK 只有 Clang。**用 P2996 写 `castor.core`，等于亲手锯掉 macOS / iOS / Android 三端。**
3. **Android 本地跑真实 Agent 是死路，但死因不是 SPEC 想的那个。** SPEC 担心的 W^X（`jniLibs` + `lib*.so`）反而是**可解的**；真正的杀手是另外三个：① 主流 Agent 已不是 Node 脚本，而是 370~400MB 的**闭源原生单文件**，Android 上没有构建；② Android 12+ **Phantom Process Killer**（32 个后台子进程上限）+ 国产 ROM 极端杀后台；③ **Android 17 起全 OEM 推行的 App Memory Limiter**（超限先 zRAM 再直接杀）。
4. **“五端各写一套原生 UI”是确定的烂尾路径。** 该 100% 共享的是**协议、状态机、会话模型、远控总线**；UI 只有两条路：桌面共享渲染核心，移动端走**系统原生 + 服务端驱动 UI**。
5. **“1~2GB 安装包无所谓”只对桌面成立。** Google Play 的 AAB base module 压缩后上限 200MB，超出只能走 Play Asset Delivery（且 asset pack 不能放可执行代码）。Android 还叠加了 Android 17 内存上限与 Play 2027 新规。

**一句话总纲：把“极致性能”从“全端同一份 C++”改成“桌面极致 + 移动端务实”，把 Android 从“本地跑 CLI”改成“**纯 Kotlin 轻量 Agent Loop + 远程桌面执行**”，把 P2996 从全端核心降级为桌面端可选优化。**

---

# 1. 全局红队警报：SPEC 中必须立刻正视的 5 个结构性矛盾

## 矛盾 1：C++26 静态反射（仅 GCC 16）vs 五端跨平台 —— **致命，必须现在改**

### 事实核查

| 编译器 | P2996 / `<meta>` 状态 | 证据 |
| --- | --- | --- |
| GCC 16 | 已发布，可生成目标码 | 文档（cppreference C++26 表：Reflection P2996R13 → GCC 16） |
| Clang 上游 | **仅基本类型**，非完整实现 | 文档（arXiv 2611.30250：GCC 16 是唯一已发布且能 emit 目标码的实现） |
| Bloomberg clang-p2996 | 实验分支，未合入上游 | 文档（该 repo issue #189 “Upstream to LLVM”） |
| MSVC 14.51（VS 2026） | **无** | **实测**：`#include <meta>` → `fatal error C1083: 无法打开包括文件: "meta"` |
| Apple Clang | 无（跟随 LLVM 上游） | 推断（P2996 未合入 LLVM 上游） |
| Android NDK（Clang） | 无 | 推断（同上） |

### 矛盾在哪

SPEC §3.1 把 P2996 定为**全项目语言基石**（“用于 ACP JSON-RPC 编解码、配置/主题映射、命令注册”），同时 §3.5 又要求 `castor.core` 被 **Windows / Linux / macOS / Android 四端复用**。这两条**直接互斥**：

- `castor.core` 只要用了 `^T` / `std::meta` / `define_static_array`，就只能在 GCC 上编译。
- macOS 官方唯一工具链是 **Apple Clang**，iOS 只有 Apple Clang，Android NDK 官方只有 Clang。**GCC 不能编译 ObjC++ / Metal 桥接**（Apple 不保证 GCC 的 ObjC ABI），iOS 根本不允许非 Apple Clang 工具链上架，Android NDK 换 GCC 是自找的 ABI 噩梦。**用 P2996 写 core = 三端全废。**
- 反过来，如果为了跨端不用 P2996，SPEC 引以为傲的“禁止手写模板元编程”就落空了，得回到宏 / `boost::pfr` / 手写 SFINAE 那套。

### 唯一解：分层 + 降级

1. **把 P2996 从“核心依赖”降为“桌面端可选编译期糖”。** 协议编解码一律走**代码生成**（从 ACP 的 JSON Schema 生成 C++ 结构体 + 解析器），生成器是一个小脚本，不依赖任何编译器黑魔法。这样 `castor.core` 保持 **C++23**，全端可编。
2. **`castor.core` 语言标准锁 C++23**，工具链矩阵写死：Windows MSVC、macOS/iOS Apple Clang、Android NDK Clang、Linux GCC/Clang 双支持。
3. P2996 只在 **纯 GCC 的 Linux 桌面** 和 **Windows MinGW** 上作为 `#ifdef CASTOR_HAS_REFLECTION` 的加速路径，且**必须有等价的非反射实现**作为基准。做不到这一点的功能，不许依赖反射。
4. **C++ Modules 也要松绑。** 100% Modules（禁止 `.h`）在 MSVC 上已经够痛，在 Apple Clang / NDK 上 Modules + 系统头 + 第三方库的组合仍是 bug 高发区。允许平台边界模块使用传统头文件，其余内部代码用 Modules。

> **红线改写建议**：把“启用 GCC 16 `-freflection`”从“核心设计铁律”移到“Linux 桌面端的实现细节”；Phase 1 验收加一条：`castor.core` 必须能在 **MSVC + Apple Clang + NDK Clang** 三套工具链上无修改编译通过（只用 C++23）。

---

## 矛盾 2：主程序 ≤20MB vs Node Agent 吃 300MB~1GB —— **指标本身是错的，应该换**

### 先算清账

实测（本机，2026-12-16）：

| 场景 | 工作集 | 私有内存 | 线程 | 句柄 |
| --- | --- | --- | --- | --- |
| 最小 D3D11 + DComp 空窗口（1280×800，清屏一次） | **78.6 MB** | **82.4 MB** | 29 | 673 |
| 纯 GDI 空窗口（对照） | 54.4 MB | 34.8 MB | 13 | 496 |

SPEC 承诺的是“**任务管理器专用工作集 ≤ 20 MB**”。**实测比红线高 4 倍，而且这还是“什么都不画”的版本。** 加上 DirectWrite 字形图集、布局树、会话索引、DWM 合成，只会更高。

### 为什么会这样（不是 Castor 的错）

- **GPU 驱动注入**：D3D11 硬件设备一创建，NVIDIA/Intel 驱动会往进程里映射大段 shader cache、常量缓冲、内部堆。这是**厂商代码的内存**，不是你能省的。
- **DWM / DComp 合成**：DirectComposition target + swapchain 会引入 DWM 代理对象、跨进程共享表面。
- **CRT + 系统 DLL 基线**：`/MT` 静态 CRT 已是最省，仍要 1~2MB；`user32/gdi32/d3d11/dcomp/dwmapi` 的数据段加起来又是好几 MB。
- **Windows 本身**：`int main(){}` 的纯控制台进程约 2~4MB，但只要碰 USER32/GPU，地板立刻抬到 30MB+。

### 真正的账：省 2MB 的边际收益是负的

SPEC 的隐含假设是“编排器省内存 = 用户受益”。但真实使用时：

- **Claude Code**：实测本机是 **384.4 MB 原生单文件**（`claude.exe`，PE 格式），不是 Node 脚本。
- **Codex**：实测本机 `codex.exe` **371.4 MB**（Rust 原生），另带 `rg.exe`(3.9MB)、`codex-code-mode-host.exe`(64.8MB) 等。
- 一个 Agent 会话运行时 RSS 轻松 **300MB~1GB**。用户开 5 个会话 = 2~5GB。

**编排器从 80MB 压到 20MB，省 60MB；而一个 Agent 就是 400MB。省下的 60MB 相当于 Agent 内存的 15%，用户完全感知不到。** 但为了这 60MB，你要付出的代价是：自研 RHI、自研文本布局、自研 Markdown、自研 Diff、自研终端……这是 **5 万行级别**的脆弱代码。

### 正确的改法

1. **把红线从“绝对内存”改成“相对内存 + 相对同类产品”。** 建议：
   - 空载工作集 **≤ 60 MB**（GPU 合成路径的现实地板 + 一点余量），且**比同类产品（Orca / VS Code / Zed）低一个数量级**；
   - 或更狠：**空载私有内存 ≤ 40MB，且不随打开的懒汉模块线性增长**。
2. **真正该省的是“闲置 Agent 的内存”**，这件事 SPEC §2.2 已经做对了（三态生命周期 + resume）。**把工程资源从“压编排器 20MB”全部转移到“Agent 闲置回收”**，后者才是用户能感知的 10 倍收益。
3. **“零开销”原则保留，但只对“未启用模块”生效**，不要扩散到“进程基线”。进程基线由平台决定，不由你决定。

> **红线改写建议**：Phase 1 内存红线改为“**空载私有内存 ≤ 40MB 且 Agent 闲置 15 分钟后 RSS 降到启动时 +10MB 以内**”。前者现实可达，后者才是卖点。

---

## 矛盾 3：全自研 UI 栈 vs 单人/小团队研发周期 —— **最可能烂尾的一条**

### 账面上的工作量

SPEC 要求自研：RHI（D3D11/Metal/Vulkan 三套后端）、字形图集与合批、文本布局（含 bidi、emoji、中文、混排）、文本选择、Markdown（CommonMark + GFM）、Diff（统一/并排/行级批注）、VT 终端状态机 + Reflow、ConPTY 桥、ACP 协议栈、Agent 生命周期、远控协议、扩展宿主、主题系统。

参照物：**Zed** 做这一整套用了 **40+ 人 × 4 年**，且他们复用了 GPUI 之外的大量生态（tree-sitter、alacritty_terminal）。**Ghostty** 的 VT + 渲染也是一个人做了数年。**Alacritty** 的终端解析器被业界复用，是因为它单独抽出来、被反复测试。

**一个人 + 5 端原生 UI + 全自研 = 烂尾概率 > 90%。**

### 能守住卖点、少走 80% 弯路的取舍

| 层 | 该自研吗 | 理由 | 建议替代 |
| --- | --- | --- | --- |
| **VT 解析 + 终端状态机** | **是，必须自研** | 这是产品命根子，且 `libghostty-vt` 是 Zig，混入会破坏工具链纯度 | 自研，但**先只做 VT100/VT220 + xterm 常用子集**，用 `libghostty-vt` 的测试集做 conformance |
| **Glyph Atlas + 合批渲染** | **是** | 120fps 与低内存都靠它 | 自研，但**先只做 SDF/灰度两种**，别一上来做彩色 emoji |
| **文本布局（shaping）** | **否** | HarfBuzz 是业界唯一正确实现，自研 = 无底洞 | 平台原生：DirectWrite / CoreText / HarfBuzz |
| **Markdown 解析** | **否** | `md4c` 已经够轻（SPEC 选对了） | `md4c`，保持 |
| **Diff 算法** | **否** | Myers diff 到位即可 | 调用 `git diff --porcelain` 或轻量 Myers，**不要**自研语义 diff |
| **窗口/事件/IME** | **否** | 五端各写 = 五倍维护 | 各端原生薄壳，共享**输入事件语义模型** |
| **布局（Flex/Grid）** | **慎** | 完整 CSS 布局是无底洞 | 只做 **分屏树 + 简单栈/行布局**，不做通用 CSS |
| **远控协议** | **是** | 这是差异化 | 自研，**基于 Noise/QUIC 或 WireGuard**，别自己造加密 |

### 关键判断

**“120fps + 真亚克力 + 无错位终端”是产品卖点，值得自研；“Markdown 阅读器 + Diff 审阅器 + 文件树”不是。** 后三者应该用最保守的方案（`md4c` + 平台文本 + 调用 git），把省下的时间全砸到终端和渲染上。

> **建议**：Phase 1 范围从“四大件”砍到“**两件**”：① 真亚克力 120fps 底座 + 分屏；② 终端内核 + GPU 渲染。ACP 编排放到 Phase 1.5，用**现成 ACP 参考实现**先跑通协议，不要一上来用 C++26 反射手写 JSON-RPC。

---

## 矛盾 4：“1~2GB 安装包无所谓” vs 开源分发与 Android 现实 —— **桌面可以，移动端不行**

- **桌面**：1~2GB 确实无所谓（游戏都 100GB），但**开源用户会抱怨**，且 GitHub Release 单文件 2GB 的下载/校验体验很差。建议桌面 **≤ 300MB**，用压缩 + 按需下载运行时。
- **Android**：Google Play 的 **AAB base module 压缩后上限 200MB**，超出必须 Play Asset Delivery（而 PAD 的 asset pack **不能放可执行代码**，只能放资源）。所以“1~2GB 安装包”在 Android 上**物理不可能**，且**可执行文件必须走 jniLibs**。
- **iOS**：App Store 有 4GB 上限但蜂窝下载限制 200MB（用户可 override），且 **iOS 不能下载可执行代码**（Guideline 2.5.2），所以 iOS 端只能是纯远控，这与 SPEC 的定位一致。

> **建议**：把“安装包不设上限”改成“**桌面 ≤ 300MB，Android ≤ 200MB（base module），iOS 纯远控 ≤ 50MB**”。

---

## 矛盾 5：“零开销扩展体系”vs“任何语言皆可开发” —— **自相矛盾的产品承诺**

SPEC §2.7 同时承诺：
1. “未装插件 = 0 内存 0 初始化”
2. “任何语言皆可开发（Python / Node / Go / Rust / C++）”

这两条**在进程外扩展上成立**（用的时候才 spawn），但 SPEC 又要求扩展覆盖“**新上游额度查询源**”“**工单/PR 平台联动**”——这些是**需要常驻轮询**的能力。常驻轮询 = 常驻进程 = 与“0 常驻”矛盾。

**解法**：扩展分两类，**明示**：
- **一次性/按需扩展**（如“生成 PR 描述”“查询一次额度”）：进程外 spawn，用完即杀，符合零开销。
- **常驻服务型扩展**（如“盯梢 CI 状态”）：必须显式声明，由用户开启，**明确告知会增加内存**，且受 Agent 生命周期引擎统一管理。

不要在宣传上同时承诺“零开销”和“任意常驻扩展”。

---

# 2. Android 脱离 Termux 跑本地运行时的真相与 3 条可行路径对比

## 2.1 先把 SPEC 的 W^X 方案拷问到底：它到底能不能跑？

SPEC §3.5 的方案是：把可执行文件命名成 `lib*.so` 塞进 `jniLibs/<abi>/`，设 `extractNativeLibs="true"`，让系统解压到 `nativeLibraryDir`（只读、可执行），然后 `exec`。

### 结论：**这个机制本身是成立的，SPEC 没有骗人。**

文档证据：
- Android 10（API 29）起，`targetSdk >= 29` 的应用**不能 `execve` 自己可写目录（`/data/data/<pkg>/files`）下的文件**，这是 SELinux 的 `untrusted_app` 策略，W^X。
- 但 `/data/app/.../lib/`（`nativeLibraryDir`）是**系统授予可执行权限的只读目录**，`exec` 是合法的。PackageManager 解压 APK 时**只按后缀过滤 `.so`，不校验内容是不是合法 ELF 共享库**（文档：chaosgoo 的实测文章，以及 Termux issue #1072 的讨论）。
- `jniLibs.useLegacyPackaging = true`（等价于 `extractNativeLibs="true"`）会让 `.so` 被解压成真实文件；否则 Android 6.0+ 默认 `useLegacyPackaging=false`，`.so` 直接 mmap 进 APK，**不能 exec**。

**所以：把一个静态链接的小工具命名成 `libfoo.so` 塞进 jniLibs，在 Android 10~15 上确实能跑。** 这条路是通的。

### 但是——SPEC 的方案在真实 Agent 场景下有 **7 个死穴**：

#### 死穴 ①：真实 CLI Agent 早就不是 Node 脚本了，SPEC 的前提过时

SPEC 的论证隐含“Agent 是 Node 写的，所以要带 node”。**实测本机（2026-12-16）：**

| Agent | 实际形态 | 体积 |
| --- | --- | --- |
| Claude Code | `claude.exe`，**原生 PE 单文件**（非 Node） | **384.4 MB** |
| Codex | `codex.exe`，**Rust 原生二进制** + `rg.exe` + `codex-code-mode-host.exe` | **371.4 MB** + 64.8MB + 3.9MB |
| Gemini CLI | npm 包（仍是 Node/JS） | 较小 |

**关键推论：Claude/Codex 已经是“单文件原生二进制”，但这两个二进制是 `x86_64-pc-windows-msvc` / `aarch64-apple-darwin` 构建的，Android 上没有对应构建。** 而且：
- 它们**动态链接**了平台 libc（MSVC CRT / libSystem），Android 的 bionic libc 不兼容；
- 它们不是为 `lib*.so` 命名而构建的，入口是 `main()` 而非 `JNI_OnLoad`；
- **上游根本不发布 Android 版本**。想跑就得自己交叉编译——但 Claude Code 是**闭源**的（`claude.exe` 是打包产物，源码不公开），**根本无法交叉编译**。

> **这一条单独就足以判“Android 本地跑 Claude/Codex”死刑。** 你连源码都没有，谈何交叉编译？

#### 死穴 ②：`#!/usr/bin/env node` 与动态下载的 `.node` 原生模块

SPEC 提到“脚本首行写着 `#!/usr/bin/env node`（Android 上根本没有 `/usr/bin/env`）”。这是**真问题**，但只对 Gemini CLI 这类仍在用 Node 的 Agent 成立：
- Android 没有 `/usr/bin/env`，`#!/usr/bin/env node` 会直接 `ENOENT`。解法是**运行时改写 shebang 或用 `node script.js` 显式调用**，但前提是你得有 `node`。
- **`npm install -g` 动态更新在 Android 上是死路**：npm 会往可写目录写文件，而 Android 10+ 禁止从可写目录 exec；**`.node` 原生模块需要 `dlopen`，从可写目录加载会被 W^X 拦死**（Android 7+ 的 `dlopen` namespace 限制 + SELinux）。所以任何依赖动态安装原生模块的 Agent 在 Android 上**装不上、跑不了**。
- **`libnode.so` 方案**（nodejs-mobile）确实能把 Node 编成 `.so` 从 `nativeLibraryDir` 加载，但 nodejs-mobile **已停止维护**（文档：JaneaSystems/nodejs-mobile 标注 “no longer being actively maintained”），且它捆绑的 Node 版本老，跑不动现代 Agent（它们要求 Node 22+）。

#### 死穴 ③：Android 12+ Phantom Process Killer —— **比 W^X 更致命**

文档证据（Android 官方 issue tracker 205156966 + Termux 社区）：
- Android 12 起，系统对**后台应用的子进程**施加限制：**最多 32 个**，超过就杀；单个子进程 CPU 用量过高也会被杀。
- 这是**系统级**的，`targetSdk` 降级也躲不掉（它是 `ActivityManager` 的后台进程修剪策略，不是 W^X 那种 SELinux 策略）。
- 一个 ACP Agent 运行时会 spawn：`git`、`rg`、`bash`、`python`、`node`（如果是 Node 版）、MCP server 子进程……**一个会话轻松 10~20 个子进程**。开 2~3 个会话就逼近 32 上限，然后**整棵进程树被 SIGKILL**。
- **国产手机更狠**：小米/华为/OPPO/vivo 的自启管理和后台清理，会杀掉**没有前台服务**的任何后台进程，即使它没超 32 个。用户切到微信回个消息，回来 Agent 就没了。

**唯一缓解**：**前台服务（Foreground Service）+ 常驻通知**。Android 8+ 要求后台执行长时间任务必须有前台服务，Android 14+ 还要求声明 `foregroundServiceType`。前台服务能显著降低被杀概率，但**不能完全免疫**国产 ROM 的激进清理。用户必须手动加白名单，这是产品上必须写进 onboarding 的。

#### 死穴 ④：Android 17 App Memory Limiter —— **2026 年的新雷，SPEC 完全没提**

文档证据（Android Developers Blog 2026-08-19《Preparing your app for broader memory limits》）：
- Android 17 引入**每应用内存上限**，先在 Pixel 上，**2026 年内推广到所有 OEM**（4GB~16GB+ 设备）。
- 机制：超限 → 先 zRAM 压缩（CPU 抖动、卡顿）→ 继续超 → **直接杀进程**。`ApplicationExitInfo` 的 reason 会带 `MemoryLimiter:AnonSwap`。
- **Play 从 2027-02-15 起强制要求**应用符合内存限制。

**推论：一个 400MB 的 Claude 二进制 + 运行时 300MB~1GB RSS，在 Android 上会**：
1. 安装包就 400MB，超 Play 200MB base module 限制；
2. 运行时 RSS 直接触发 Memory Limiter，被 zRAM 慢成狗然后杀掉；
3. 即使侧载，国产 8GB 手机上跑一个就卡死。

**手机本地跑完整 Claude/Codex 在产品上不成立，不是“难”，是“不可能”。**

#### 死穴 ⑤：`lib*.so` trick 的合规与稳定性风险

- **Google Play 政策**：虽然 `jniLibs` + `extractNativeLibs` 是合法机制，Play 政策**禁止“下载可执行代码”**，而 `lib*.so` 是随 APK 分发的，**理论上合规**。但 Play 审核对“把可执行文件伪装成 `.so`”是**灰度地带**，有被拒风险。
- **`android:extractNativeLibs="true"` 的代价**：APK 会变大（`.so` 不压缩存储），且安装时解压占双倍空间。
- **Android 新版本对 `nativeLibraryDir` 的限制在持续收紧**（推断），今天能跑不代表明天能跑。

#### 死穴 ⑥：Android 的 `exec` 语义与桌面不同，多会话架构要重做

Android 的 `fork` 可用，但 zygote 之外的 `fork` 在 Android 上**性能差且内存开销大**；`exec` 后的子进程**不在同一个 process group**，进程树管理和信号传递比 Linux 桌面复杂。SPEC §2.2 的“优雅回收 + resume”在 Android 上需要**完全不同的实现**（`Process.killProcess` + `Service` 绑定，而非 POSIX signal）。

#### 死穴 ⑦：iOS 完全不可能本地跑，SPEC 的“iOS 纯远控”是对的

iOS 沙盒**禁止 fork/exec**（Guideline 2.5.2），所以 iOS 只能远控。这一点 SPEC 判断正确，保留。

---

## 2.2 三条路径的残酷对比

> **重要前提（用户已拍板）**：Android 端改为**纯 Kotlin**，不再死磕 C++。以下评估都基于这个前提。

### 路径 A：proot / 嵌入式容器 / targetSdk=28 降级

| 维度 | 评估 |
| --- | --- |
| 能跑通吗 | **能，但脆**。proot 通过 ptrace 拦截 syscall 模拟根文件系统，能跑完整 Linux rootfs（Debian/Arch），理论上能跑 Linux 版 Agent。 |
| 性能 | **差**。ptrace 拦截让 syscall 慢 5~20 倍，文件 IO 尤其惨。 |
| W^X | proot 自己也要 `exec`，仍然要解决可写目录问题（proot 也要走 `nativeLibraryDir` trick）。 |
| Phantom Killer | **更严重**。proot 下的进程树更深，子进程更多，32 上限更容易爆。 |
| 内存 | **爆炸**。完整 rootfs + glibc + Node + Agent，RSS 轻松 1~2GB。 |
| 合规 | **Google Play 上不了架**。proot 的行为（ptrace、伪装根文件系统）触发 Play 的“设备与网络滥用”政策；且 `targetSdk=28` 已被 Play 禁止（Play 要求 targetSdk 年年提高）。 |
| 维护 | **极高**。要维护 rootfs 的发行版、glibc 版本、ptrace 与新 Android 版本的兼容性（Android 新版本会收紧 ptrace）。 |
| 用户门槛 | **高**。用户要懂 Linux，且要手动关闭电池优化、加白名单。 |
| **判定** | **否决**。技术上可行，产品上不可行。只能作为“极客模式”隐藏选项，且明确标注“不保证可用”。 |

### 路径 B：内嵌轻量原生 Runtime（打包好的 `libnode.so` + `libgit.so` + 纯 JS Agent，禁用动态原生二进制）

| 维度 | 评估 |
| --- | --- |
| 能跑通吗 | **部分能**。`libnode.so` 能从 `nativeLibraryDir` 加载（nodejs-mobile 已验证），纯 JS 的 Agent（如 Gemini CLI）理论上能跑，**但 Claude/Codex 是闭源原生二进制，没有 Android 构建，跑不了**。 |
| 性能 | 中。V8 JIT 在 Android 上受 **W^X 限制**：V8 需要 RWX 页做代码生成，Android 10+ 对普通应用**不允许 RWX**，所以 **V8 在 Android 上只能用解释器模式（`--jitless`）**（推断），性能掉 3~10 倍。 |
| W^X | **自相矛盾**。`libnode.so` 本身是合法 `.so`，但 V8 JIT 需要 RWX，**B 路径解决不了 JIT 问题**。 |
| Phantom Killer | 中。单个 Node 进程 + 少量子进程，比 proot 好，但 MCP server 仍会 spawn 子进程。 |
| 内存 | **高**。Node + V8 本身 50~100MB，加上 Agent 状态 200MB+。在 Android 17 Memory Limiter 下危险。 |
| 合规 | **合规**。随 APK 分发，不下载代码。 |
| 维护 | **高**。nodejs-mobile 已停维护，你得自己维护 Node 的 Android 移植（跟随 Node 上游版本、安全补丁）。**这是一个全职岗位**。 |
| **判定** | **否决**。能用但没人维护得起，且 V8 JIT 问题无解。除非只做“极简 JS 执行器”，但那就不是“跑 Claude”了。 |

### 路径 C：手机端直接内置原生 Agent Loop（不依赖外部 CLI，直接调 LLM API + 本地工具执行）

| 维度 | 评估 |
| --- | --- |
| 能跑通吗 | **能，且是唯一产品级方案**。 |
| 形态 | 纯 Kotlin（用户拍板），内嵌：HTTP/2 客户端（OkHttp）、SSE 流式解析、工具执行（文件读写、git 调用、shell 命令）、MCP client（JSON-RPC over stdio 到本地小工具）。 |
| 性能 | **最好**。无 V8、无 ptrace、无容器，原生 Kotlin，启动 <100ms，内存 20~50MB。 |
| W^X | **无关**。不 exec 大二进制，只调本地小工具（`git` 可用 Android 自带的 `toybox` 或内置 JGit/libgit2）。 |
| Phantom Killer | **可控**。不 spawn 大量子进程；MCP server 如果需要，用**进程内实现**或单个前台服务托管。 |
| 内存 | **最低**。20~50MB，完美符合 Android 17 Memory Limiter 和 Play 新规。 |
| 合规 | **合规**。不下载可执行代码，不 exec 伪装的 `.so`。 |
| 维护 | **最低**。纯 Kotlin，一套 Android 技术栈，无需维护 Node/rootfs/proot。 |
| 缺点 | **功能弱于完整 CLI**：没有 Claude Code 的全部内置工具（只有你自己实现的子集）、没有 ACP 生态、没有 `npm install` 扩展。 |
| **判定** | **唯一推荐**。 |

### 三条路径对比总表

| 维度 | A: proot / 容器 / targetSdk=28 | B: 内嵌 `libnode.so` + 纯 JS | C: 纯 Kotlin 原生 Agent Loop |
| --- | --- | --- | --- |
| 能跑完整 Claude/Codex | 否（闭源 + 无 Android 构建） | 否（同上） | 不适用（不跑 CLI，自己实现） |
| 能跑 Gemini CLI | 勉强 | 是 | 否（自己实现等价物） |
| 性能 | 差（ptrace 5~20x） | 中（V8 jitless 慢 3~10x，推断） | **优** |
| 内存 | 1~2GB | 200MB+ | **20~50MB** |
| Phantom Killer | 严重 | 中 | **可控** |
| Android 17 Memory Limiter | 必死 | 危险 | **安全** |
| Google Play 合规 | 否（上不了架） | 是 | 是 |
| 维护成本 | 极高 | 高（自维护 Node 移植） | **最低** |
| 与“纯 Kotlin”决策的契合 | 否（要 C 工具链） | 否（要 C++ 工具链） | **完全契合** |
| **结论** | **否决** | **否决** | **唯一可行** |

### 路径 C 的具体设计建议（Android 端）

**定位**：Android 端不是“手机上的 Claude Code”，而是“**手机上的轻量 Agent 控制台 + 移动执行节点**”：

1. **本地能力（离线可用）**：
   - 内置 Agent Loop：直连 LLM API（OpenAI / Anthropic / Gemini），SSE 流式，工具调用循环。
   - 本地工具：文件读写（SAF）、`git`（JGit 纯 Java，或 `libgit2` via JNI 若需要性能）、shell（`toybox` 子集）。
   - 本地会话持久化（Room/SQLite）。
2. **远程能力（主战场）**：
   - **远程连接桌面 Castor 运行时**：Android 作为**远控客户端**，通过 E2EE 通道控制桌面端跑真正的 Claude/Codex。
   - **Android 作为“移动执行节点”**：当桌面端 Agent 需要在移动环境执行（如“读手机上的文件”“用手机网络发请求”），Android 端的本地 Agent Loop 接收**结构化工具调用**，本地执行后回传。**这才是移动端真正的差异化价值**，而不是“在手机上跑 400MB 的 CLI”。
3. **纯 Kotlin 技术栈**：
   - UI：Compose（Material 3 但**自定义主题**，符合 SPEC “不强行绑定 Material You”的要求）。
   - 网络：OkHttp + SSE；加密：Conscrypt 或平台 TLS。
   - 并发：Kotlin Coroutines + Flow。
   - **不引入 C++ 工具链**，与用户拍板一致。

> **Android 结论**：**放弃“Android 本地跑完整 Agent”的幻想，走路径 C。** SPEC §3.5 的 W^X 方案本身是对的，但它解决的是“能不能 exec”的问题，而真正的死穴是“**没有 Android 构建的闭源二进制**”和“**系统级进程/内存限制**”，这两个 W^X 方案一个都解决不了。

---

# 3. Linux / macOS / iOS 跨端与远控基础设施暗坑

## 3.1 Linux：Wayland/X11 碎片化与“无统一亚克力”的现实

### 窗口系统碎片化
- **X11**：老旧但兼容性最好，所有合成器都支持。缺点：无混合同步、撕裂、无法做真亚克力（只能靠 `_NET_WM_WINDOW_OPACITY` 假透明）。
- **Wayland**：现代但**碎片化严重**。GNOME（Mutter）**不支持** `wlr-layer-shell`（它用自有协议），KDE（KWin）支持 `layer-shell` 但对模糊有自己实现，Hyprland 支持但配置各异。**没有跨合成器的“背景模糊”协议**。

### 真亚克力在 Linux 上的真相

**Linux 上没有跨合成器的真亚克力 API。** 可选做法：

| 方案 | 效果 | 代价 |
| --- | --- | --- |
| 纯 alpha 透明 + 自绘背景模糊（截屏背景再模糊） | 假亚克力，且**截屏其他窗口涉及隐私**，Wayland 下要用 `xdg-desktop-portal` 的 screenshot 权限，用户体验极差 | 高，且不可靠 |
| 依赖合成器的 blur 协议（KWin 的 `org_kde_kwin_blur`） | 真 blur，但**只对 KDE 有效** | 中，碎片化 |
| 放弃 blur，用**纯色 + 细腻噪点** | 视觉上接近“专业克制”，且**零依赖、零性能开销** | **低，推荐** |

**建议**：Linux 端**明确降级**为“纯色 + 噪点 + 轻微 alpha”，不做背景模糊。在产品文案里写清楚“Linux 因合成器碎片化不支持真亚克力”，**不要承诺做不到的事**。这不丢人，Zed 在 Linux 上也没有真 blur。

### 其他 Linux 暗坑
- **Vulkan 驱动碎片化**：NVIDIA 闭源驱动 / AMD RADV / Intel ANV 行为差异大，`VK_KHR_swapchain` 的 presentation mode 支持不一，120fps 的 `MAILBOX` 模式在很多驱动上不可用。
- **字体**：FreeType + HarfBuzz + Fontconfig 的组合在各个发行版上**字体回退链不同**，中文/emoji 混排容易翻车。建议**自带一套 CJK 字体子集**或明确依赖 Noto CJK。
- **HiDPI**：Wayland 的 `wp_fractional_scale` 支持不全，分数缩放（1.25x/1.5x）下字形模糊是常态。

## 3.2 macOS：Apple Silicon + Metal + CoreText 的暗坑

### 工具链死结（与矛盾 1 呼应）
- **macOS 只能用 Apple Clang**。GCC 能在 macOS 上编译 C++，但**不能编译 ObjC++/Metal 桥接**（Apple 的 ObjC runtime 和 GCC 的 ABI 不保证兼容），且**不能上架 Mac App Store**（要求 Xcode 工具链）。
- 所以 **`castor.core` 用 P2996 写，macOS 端直接死**。必须 C++23 + Apple Clang。
- **C++ Modules 在 Apple Clang 上**：支持但**和系统框架头文件（`<Metal/...>`、`<AppKit/...>`）的组合仍是 bug 高发区**，尤其 `.cppm` 里 `@import` 和 `module;` 混用。建议平台边界用传统头文件。

### 渲染差异
- **Metal 没有 D3D11 那样的“自动 mipmap”便利**，`MTKView` 的 drawable 管理要自己处理；`CAMetalLayer` 的 `presentsWithTransaction` 和 `displaySyncEnabled` 直接影响 120Hz ProMotion。
- **CoreText 的字形索引与 DirectWrite 不一一对应**：`CTFontCreatePathForGlyph` 得到的路径和 DirectWrite 的 `IDWriteFontFace::GetGlyphRunOutline` 在**复合字形（如中文的偏旁）**上行为不同，字形图集的 atlas 布局要做两套。
- **`NSVisualEffectView` 是唯一真亚克力路径**，但它是 **AppKit 层的东西，不能和 Metal 直接混用**——要么把 `NSVisualEffectView` 放在窗口背景、Metal 层叠在上面（**这会导致 Metal 层的 alpha 混合和 blur 顺序问题**），要么用 `CABackdropLayer`（**私有 API，上架风险**）。
- **建议**：macOS 用 `NSVisualEffectView`（`NSVisualEffectMaterialHUDWindow` 等）做背景，Metal 只画**不透明内容**，别指望“Metal 画半透明 + 系统模糊”能完美叠加。真亚克力在 macOS 上是**系统给的**，不是你画的。

### 其他 macOS 暗坑
- **Notarization + Hardened Runtime**：自研终端要 `com.apple.security.cs.allow-unsigned-executable-memory`（如果用 JIT）或 `disable-library-validation`（如果加载第三方 `.dylib`），这些 entitlement 会让审核变严。
- **App Sandbox 与 ConPTY 等价物**：macOS 没有 ConPTY，只有 `openpty` + `forkpty`，沙盒应用**不能 fork 任意进程**（需要 `com.apple.security.temporary-exception.mach-lookup.global-name` 或完全退出沙盒）。**自研终端在 Mac App Store 上架几乎不可能**，只能 Developer ID 直接分发。

## 3.3 iOS 远控：公网穿透、E2EE、后台断连、APNs 的四重坑

### 公网穿透：三条路

| 方案 | 优点 | 缺点 | 建议 |
| --- | --- | --- | --- |
| **自建 Relay 服务器** | 完全可控、可做账号体系 | **成本无底洞**：带宽、服务器、合规（各国数据驻留）、运维。开源项目谁出钱？ | 不建议初期做 |
| **Tailscale/WireGuard** | 免运维、E2EE、NAT 穿透强 | 依赖第三方（Tailscale 的协调服务器）；用户要装 VPN 配置文件，iOS 上 VPN 配置文件的体验很重 | **推荐作为“高级模式”** |
| **局域网直连** | 零成本、低延迟 | 只能同网段，出门就没用 | **推荐作为默认模式** |

**建议**：**默认局域网直连 + 可选 Tailscale**。不要自建 Relay——开源项目养不起，且会变成“谁的服务器谁担责”的法律泥潭。

### E2EE：别自己造加密

- 用 **Noise Protocol Framework**（`XXpsk3` 或 `IK`）做密钥协商，或直接用 **WireGuard**。**绝对不要**自己 XOR/AES 拼一个。
- **密钥交换**：iOS 端用 **QR 码**（桌面端显示 QR，iOS 扫描）交换公钥 + PSK。这是最用户友好的，且离线可用。
- **会话恢复**：iOS 切后台断连后，用**会话票据（session ticket）**恢复，不要每次重新握手（移动网络下握手要 2~3 个 RTT，很慢）。

### iOS 后台断连重连 —— **这是 iOS 远控最大的产品坑**

文档证据（Stack Overflow / Apple Developer Forums / RustDesk discussion #13019）：
- **iOS 把应用切到后台后，网络连接会在 5~30 秒内被杀死**（这是 iOS 的省电设计，无法绕过）。
- 只有以下情况能维持：**VoIP 推送**（需要审核，且只能用于真正的 VoIP）、**Location 服务**（需要持续定位，用户会反感）、**Background Audio**（会被拒）。

**产品现实**：iOS 远控**不可能是“永远在线”的**。正确的产品设计是：
1. **前台时**：WebSocket/QUIC 实时连接，流式输出。
2. **切后台**：立即优雅断开，保存会话状态。
3. **需要通知时**：靠 **APNs 推送**唤醒，用户点通知 → App 唤起 → 重连 → 拉取增量。
4. **UI 明示**：“后台时连接已暂停，点按恢复”，**不要假装一直在线**。

### APNs：开源软件的“谁来维护推送服务器”问题

- APNs 需要 **Apple Developer 账号（$99/年）+ 推送证书/密钥**，且**推送服务器必须由你运营**（APNs 只是 Apple 的投递通道，你要有自己的 server 发送 push）。
- **开源项目的现实**：谁出钱？谁运维？账号是谁的？如果维护者跑路，APNs 证书过期，所有人的通知就废了。
- **建议**：
 1. **初期不做 APNs**，只做“前台实时 + 用户主动打开时拉取”。
 2. 若要做，**用统一的“通知中继”设计**：桌面端 Castor 内置一个小型 push sender，通过用户自己的 Apple 账号发 APNs（需要用户配置），**不依赖项目方服务器**。
 3. 或者直接**用 ntfy/UnifiedPush** 这类开源推送方案（Android 可用 UnifiedPush，iOS 不行）。

> **iOS 结论**：iOS 端定位为“**按需远控**”而非“实时监控”。承诺“实时查看流式输出”只在前台成立，后台必须靠 APNs + 重连，且 APNs 的成本要提前算清。

---

# 4. 防烂尾架构建议：在“极致性能梦想”与“真正做出来”之间

## 4.1 五端 UI 维护灾难的解法：分层共享，不是五套各写

### 哪些层必须 100% 共享

| 层 | 共享方式 | 说明 |
| --- | --- | --- |
| **ACP 协议栈** | `castor.core`（C++23） | 全端同一份，**不用 P2996** |
| **Agent 生命周期状态机** | `castor.core` | Running/Idle/Suspended 的状态迁移逻辑全端一致 |
| **会话模型 / 持久化格式** | `castor.core` + 协议 schema | 跨端 resume 的基础 |
| **远控协议（E2EE 消息总线）** | `castor.core` | 桌面/Android/iOS 共用 |
| **ThemeTokens** | `castor.core`（POD + 生成器解析） | 不用反射，用代码生成 |
| **终端 VT 状态机** | `castor.core` | 桌面自研；移动端不渲染终端，只透传字节流 |
| **Markdown/Diff 逻辑** | `castor.core`（`md4c` + Myers） | 移动端可降级为纯文本 |

### 哪些层薄到极致（每端只写“壳”）

| 端 | 薄壳职责 | 技术栈 |
| --- | --- | --- |
| Windows | 窗口 + D3D11/DComp 合成 + DirectWrite + ConPTY | Win32 + C++ |
| macOS | 窗口 + Metal + CoreText + `NSVisualEffectView` + `openpty` | AppKit + Swift/C++ 混编 |
| Linux | 窗口 + Vulkan + FreeType/HarfBuzz + `openpty` | Wayland/X11 + C++ |
| **Android** | **Compose UI + OkHttp + 本地 Agent Loop** | **纯 Kotlin**（用户拍板） |
| **iOS** | **SwiftUI 远控 UI + E2EE 客户端** | **纯 Swift** |

### 关键原则：**移动端不共享渲染，只共享协议和状态**

- 桌面三端共享 **RHI + Glyph Atlas + 布局**（这是 120fps 的卖点）。
- **Android/iOS 不共享渲染**，它们用系统原生 UI（Compose/SwiftUI），只共享 **ACP 协议 + 会话模型 + 远控协议**（C++/Kotlin/Swift 三份实现，由 schema 生成）。
- **终端在移动端不渲染**：Android/iOS 只显示“Agent 聊天 + 工具调用 + 审批”，原始终端视图**只在桌面提供**（或作为远程桌面流的可选功能）。

> **这样五端从“五套 UI”变成“一套桌面渲染核心 + 两套薄壳 + 两套系统原生移动 UI”，维护面从 5 降到 2.5。**

## 4.2 立刻可执行的 12 条修正建议（按优先级）

### P0（不改就开工即死）

1. **`castor.core` 语言标准降到 C++23，P2996 降级为桌面端可选优化。** 协议编解码改用代码生成。Phase 1 验收加“MSVC + Apple Clang + NDK Clang 三工具链编译通过”。
2. **内存红线从 20MB 改为“空载私有 ≤ 40MB + Agent 闲置后 RSS 回落”。** 实测最小 D3D11+DComp 空窗口已 78.6MB 工作集 / 82.4MB 私有，20MB 物理不可能。
3. **Android 从“本地跑完整 Agent”改为“纯 Kotlin 原生 Agent Loop + 远程执行”。** 三条路径对比：proot/容器 Play 上不了架，`libnode.so` 自维护 Node 是无底洞，只有路径 C 可行。
4. **Phase 1 范围砍到“两件”**：真亚克力 120fps 底座 + 分屏、终端内核 + GPU 渲染。ACP 编排挪到 Phase 1.5，用现成 ACP 参考实现。

### P1（影响架构，必须 Phase 1 内决定）

5. **C++ Modules 松绑**：平台边界模块允许传统头文件，内部代码用 Modules。
6. **Linux 明确降级**：纯色 + 噪点 + 轻微 alpha，不承诺真亚克力；字体自带 CJK 子集或依赖 Noto CJK。
7. **macOS 渲染策略**：`NSVisualEffectView` 做背景，Metal 只画不透明内容；接受“Mac App Store 上不了，只能 Developer ID 分发”（因沙盒禁止 forkpty）。
8. **iOS 定位改为“按需远控”**：前台实时 + 后台 APNs 唤醒 + 重连；不承诺“永远在线”。
9. **远控默认局域网直连 + 可选 Tailscale**，不自建 Relay；E2EE 用 Noise/WireGuard，不自研加密。

### P2（产品与生态）

10. **安装包约束**：桌面 ≤ 300MB，Android ≤ 200MB base module，iOS ≤ 50MB。
11. **扩展体系明示两类**：按需扩展（零开销）与常驻服务型扩展（显式告知内存代价），不同时承诺。
12. **Gemini CLI 依赖问题**：它仍是 Node 包，且公开信息显示 Google 已于 2026-06-18 把免费/个人版 Gemini CLI 转向 Antigravity CLI（**该条为搜索结果，需二次核实**）。SPEC 里的“Gemini CLI 原生支持”需要重新评估，**不要把产品押在一个正在被上游弃用的 CLI 上**。

## 4.3 修正后的分期路线图（建议）

### Phase 1（Windows，PoC）—— 范围砍半
- **只做两件**：① 真亚克力 120fps 窗口 + 无限分屏（D3D11/DComp/DirectWrite）；② 终端内核 + GPU 渲染 + ConPTY。
- **验收**：120fps 稳定、0 错位、真亚克力、**空载私有内存 ≤ 40MB**（不是 20MB）。
- **不做**：ACP、Agent 生命周期、Markdown、Diff、扩展。

### Phase 1.5（Windows，编排闭环）
- ACP 协议栈（**用现成库/参考实现，不用 C++26 反射手写**）+ 至少 2 个 Agent 接入 + 三态生命周期 + resume。
- 验收：多会话闲置回收后 RSS 回落。

### Phase 2（Windows 完整工作台）
- Markdown（`md4c`）+ Diff（调用 git）+ 文件树 + Git Worktree + 额度查询 + 扩展协议 v1。

### Phase 3（全端）
- **macOS/Linux**：复用 `castor.core`（C++23），分别接 Metal/Vulkan 薄壳。
- **Android**：**纯 Kotlin**，Compose UI + 本地 Agent Loop + 远程执行节点。
- **iOS**：**纯 Swift**，SwiftUI 远控 + E2EE + APNs（可选）。

## 4.4 一句话总结

**Castor 的卖点应该是“桌面端极致性能的 Agent 编排器 + 移动端轻量远控/执行节点”，而不是“五端同一份 C++ 跑本地 Claude”。** 前者一个人做得出来，后者是一个 40 人团队 4 年的工程量。把 P2996 从神坛拉下来，把 20MB 改成 40MB，把 Android 从“跑 CLI”改成“跑 Loop”，这个项目才有活下来的可能。

---

## 附录 A：实测数据与环境

| 项目 | 值 |
| --- | --- |
| OS | Windows 11 10.0.22631 |
| 编译器 | MSVC 14.51.36231（VS 2026） |
| GPU | NVIDIA RTX 4060 Laptop + Intel UHD（双显卡） |
| 最小 D3D11+DComp 空窗口 | 工作集 78.6 MB / 私有 82.4 MB / 29 线程 / 673 句柄 |
| 纯 GDI 空窗口 | 工作集 54.4 MB / 私有 34.8 MB / 13 线程 / 496 句柄 |
| MSVC `<meta>` | `fatal error C1083: 无法打开包括文件: "meta"` |
| Claude Code | `claude.exe` 384.4 MB 原生 PE（非 Node） |
| Codex | `codex.exe` 371.4 MB Rust 原生 + `rg.exe` 3.9MB + `codex-code-mode-host.exe` 64.8MB |
| GCC 8.1（本机 MinGW） | 不支持 `-std=c++26` / `-freflection`（实测） |

## 附录 B：关键事实来源

| 事实 | 来源 |
| --- | --- |
| Android 10 W^X | developer.android.com/about/versions/10/behavior-changes-10 |
| `jniLibs` + `lib*.so` 绕过 | chaosgoo.com/en/android-run-executable-binary-bypass；Termux issue #1072 |
| Phantom Process Killer（32 上限） | issuetracker.google.com/issues/205156966 |
| Android 17 App Memory Limiter | android-developers.googleblog.com（2026-08-19） |
| Play 2027 内存/DEX 新规 | Google Play policy（2027-02-15 生效） |
| Play AAB 200MB base module | Google Play Console 文档 |
| P2996 编译器支持 | cppreference C++26 表；arXiv 2611.30250 |
| Bloomberg clang-p2996 未合入 | github.com/bloomberg/clang-p2996 issue #189 |
| nodejs-mobile 停维护 | github.com/JaneaSystems/nodejs-mobile |
| iOS 后台网络 5~30 秒被杀 | Apple Developer Forums；RustDesk discussion #13019 |
| Gemini CLI 2026-06-18 转向 Antigravity | geminicli.com/extensions（搜索结果，待核实） |

## 附录 C：本报告未验证的推断（诚实标注）

以下为推断，未做真机验证，建议 Phase 1 前用一台 Android 真机 + 一台 Mac 追踪验证：

1. **V8 在 Android 10+ 只能 jitless**：基于 Android W^X 对 RWX 页的限制推断，未在真机实测 V8 flags 行为。建议实测 `node --jitless` 在 Android 上的行为。
2. **proot 在 Android 15+ 上仍可用**：基于 Termux 社区实践推断，未实测。
3. **Apple Clang 不支持 P2996**：基于 Apple Clang 跟随 LLVM 上游推断，未在 Mac 上实测。建议实测 Xcode 26 的 `-std=c++26` 是否含 `<meta>`。
4. **`NSVisualEffectView` + Metal 叠加的 alpha 混合问题**：基于 AppKit 合成模型推断，未实测。
5. **Gemini CLI 关停时间线**：来自搜索结果摘要，未打开官方公告逐字核实。

---

**报告完。**

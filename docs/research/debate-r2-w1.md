# Round 2 交叉辩论 · W1（工具链与 C++26 组）

> 辩论对象：`01` 自审、`02` 渲染/终端、`03` ACP/生命周期、`04` 懒汉/内存/扩展、`05` 跨平台红队。
> 本轮纯阅读与思辨，未运行任何编译、脚本或实测。新增判断标注证据等级：**【实测·引用】**（引一轮已测数据）/ **【文档】** / **【推断】**。
> 前提变更：Android 已拍板纯 Kotlin，NDK 退出编译器矩阵。

## 0. 一句话裁决

**P2996 立即出局，连"离线代码生成"这条退路也不必留。** 元数据走"宏 + schema 生成器"，语言基线锁 C++20（库特性可用 C++23），`import std;` 退出关键路径。Windows 发布档 MSVC + xmake，MinGW 降级为可移植性金丝雀，mcpp 除名。

---

## 1. 回应 W5：P2996 终审判决

### 1.1 判决表

| 路线 | 裁决 | 理由 |
| --- | --- | --- |
| **A. 全桌面即时 P2996（`^^` 进 core）** | **死刑** | MSVC 14.51 实测 `^^` → C2275 / C3192、`<meta>` → C1034【实测·引用】；Clang 主线 P2996 = No【文档】；Apple Clang 跟随上游。Phase 1 唯一目标平台是 Windows，而 Windows 官方编译器不认这个语法。 |
| **B. GCC 16 反射 + MinGW 全栈** | **死刑** | 见 §2：DComp/ConPTY/HLSL/PDB 每一项都是绕坑。用最难调试的编译器，换一个只有它半支持的语法。 |
| **C. GCC 16 只做离线反射代码生成** | **淘汰** | 给 CI 加第 4 个编译器，产出物与手写宏等价，却引入 GCC16 Modules + Reflection 同开的无人区风险。收益/复杂度比为负。 |
| **D. C++20 Modules + 显式元数据 + schema 生成** | **采用** | 三编译器零差异，可调试、可 diff、可回滚；20 行宏解决"字段只写一遍"。 |

### 1.2 为什么 D 不是妥协，而是更优解

- SPEC 要 P2996 的真实动机是"禁止手写模板元编程"和"配置/主题/ACP 字段只声明一次"。宏 + 生成器同样满足，且产出物是普通 C++20：IDE 能跳转、编译器能报错、diff 能审。
- 反射的"零开销"优势在 Castor 场景里是伪命题：W4 已指出主题解析只在启动时跑一次，反射省的是样板，不是性能。
- 真正的零开销来自"未启用模块不加载"，与 `^^` 无关。
- **淘汰 B/C 的决定性证据**：P2996 在 GCC 16 仍是 `-freflection` 实验特性（PR120775），GCC 的 Modules 本身也仍是 `-fmodules` 实验特性【文档】。两个实验特性叠加，等于把 Phase 1 的地基放在无人踩过的组合上。

### 1.3 给 W5 的一处修正

W5 的"分层 + 降级"方向正确，但它把 core 改成 **C++23** 却是静默改动，且没回答更硬的问题：**Apple Clang 的 `import std;` 同样是实验性的**【推断，基于 LLVM 上游状态】。把语言从 C++26 降到 C++23 并没让 Modules 变可移植，只是把"反射不可用"换成了"标准库模块不可用"。

正确表述：**core 语言基线 = C++20；C++23 只允许库特性（`std::expected`、`std::string::contains` 等），且必须 MSVC 14.51 / GCC 16 / Apple Clang 三家同时支持才准入；`import std;` 不进 core 关键路径，标准库一律走 GMF `#include`。** 这一条同时解决 Round 1 的 S5（BMI 三家互不通用）与 MSVC `std.ixx` 的 `NOMINMAX` ODR 漂移。

---

## 2. 回应 W2：图形/ConPTY 依赖矩阵

### 2.1 谁最干净

| 依赖 | MSVC + xmake | MinGW + xmake | mcpp |
| --- | --- | --- | --- |
| D3D11 / DXGI / DComp / DWrite / DWM 头与导入库 | **一等公民**，Windows SDK 26100 直接链 | 需 mingw-w64 新版才有 `DCompositionCreateDevice`；本机 2018 版全缺【实测·引用】 | 无证据 |
| 透明 composition 交换链 | 头文件齐全，`DXGI_ALPHA_MODE_PREMULTIPLIED` 可用 | `dxgi1_2.h` 版本旧，常量需核 | 无证据 |
| 系统 ConPTY | `kernel32` 直接链，最干净 | 需 `_WIN32_WINNT >= 0x0A00` 且头文件版本够 | 无证据 |
| HLSL | SDK 自带 `fxc.exe`，xmake 自定义 rule 约 30 行 | MinGW 无 fxc，需手写 SDK 路径探测 | 无证据 |
| 调试 | PDB + WinDbg，最好 | DWARF + gdb，COM/SEH 栈回溯降级 | 未知 |
| **裁决** | **唯一干净路径** | **每步都是绕坑** | **除名** |

### 2.2 OpenConsole 是 W2 自己没看见的 CMake 悖论

W2 把"捆绑 MIT OpenConsole `conpty.dll`"列为终端红线的前置条件。但 `microsoft/terminal` 的上游构建系统就是 **CMake**，而 SPEC 明令禁止 CMake。只剩两条路：

1. **自己编 OpenConsole** → 违反禁 CMake 铁律，且要拖进 C++/WinRT、WIL、ATL 整条依赖链。
2. **vendoring 官方 release 产物**（MIT 允许）→ **推荐**。作为二进制资产随包分发，绝不进构建树。

由此派生一个真实的链接坑：**`conpty.dll` 的导入库不在 Windows SDK 里**【推断】。无论 MSVC 还是 MinGW，都不能 `#pragma comment(lib, "conpty")`。正确做法是**不链导入库**：`LoadLibraryW(L"conpty.dll")` → `GetProcAddress("CreatePseudoConsole")`，失败回退 `kernel32!CreatePseudoConsole`。一次解决"导入库缺失""系统版与捆绑版切换""老系统无此 API"三件事。

**修正 W2 的落地建议**：把"自托管 OpenConsole A/B 对照"从 Phase 1 的实验项降级为 Phase 1.5 的可选优化项。Phase 1 先用系统 ConPTY 把 VT 内核和 GPU 渲染跑通，否则终端红线会被"捆绑宿主的分发/签名/版本漂移"拖住。

### 2.3 `libghostty-vt` 的 ABI 陷阱

W2 推荐"保底轨用 `libghostty-vt` 1.0，官方预编译 release 可绕开 Zig"。方向对，但有一个没点破的 ABI 问题：**Zig 产出的静态库默认是 `x86_64-windows-gnu`（MinGW ABI）**【推断，未核实其 release 产物形态】，直接链进 MSVC 的 `/MD` CRT 会撞上 `FILE*`、`errno`、`malloc` 的运行时差异。**必须用共享库（DLL）形态 + 纯 C ABI，禁止静态链接。** 这条不写进 SPEC，Phase 1 一定在链接期炸。

---

## 3. 回应 W4：xmake + Modules 实现内存约束的死角

### 3.1 "每模块独立 mimalloc 堆"与"共享线程池"直接打架

mimalloc 的 heap **不是线程安全的**（同一 heap 被多线程并发 `mi_malloc` 即数据竞争）【文档】。而 W4 同一段又要求"懒汉模块禁止自建线程，统一走系统线程池"。两条合起来就是：**模块堆被线程池多个 worker 同时写入 → 堆损坏**。

修正方案（按优先级）：
1. **每线程每模块一堆**：`thread_local mi_heap_t*` + 模块代际号，回调进入时 `mi_heap_set_default`，退出还原。
2. 模块堆外包 `std::pmr::memory_resource` + 互斥锁，模块内容器全走 pmr。代价是锁，但模块边界本就该串行。
3. 放弃 mimalloc，用 `VirtualAlloc` 保留区 + arena，模块销毁整块丢弃。最简单、最可预测，代价是内部碎片。

**W4 的"关闭即释放"在方案 1/3 下成立，在原方案（共享堆 + 共享线程池）下不成立。**

### 3.2 SegmentHeap 的 manifest 在 xmake 下是两套机制

- MSVC：`add_ldflags("/MANIFEST:EMBED", "/MANIFESTINPUT:app.manifest")`，或 `mt.exe -manifest` 后处理。
- MinGW：manifest 必须走 `.rc`（`1 24 "app.manifest"`）由 windres 编译，xmake 需 `add_files("app.rc")`。
- 两者**不共用一条配置**。SPEC 若只写"manifest 开启 SegmentHeap"，MinGW 构建会静默不生效，且没有任何报错。
- 另一层：SegmentHeap 只作用于走 NT 堆的分配。若 mimalloc 已接管 `operator new` / `malloc`，它的收益只剩系统 DLL 与 CRT。W4 说对了，但要把"SegmentHeap 不是 mimalloc 的替代品"写进架构条款，否则会有人以为开了 SegmentHeap 就不用做模块堆。

### 3.3 "CI 门禁拦截全局静态初始化器"没有跨编译器开关

- MSVC **没有** `-Wglobal-constructors`；Clang 有；GCC 没有等价警告。门禁只能在**链接后扫二进制**：MSVC 看 `.CRT$XCU` 段，MinGW 看 `.ctors` / `.dtors`，Mach-O 看 `__mod_init_func`。
- **三套段名，一套脚本扫不完**。门禁必须按工具链分支，且需要白名单（CRT 自身的初始化器、`std::ios_base::Init`）。
- 由此推出一条硬约束：**core 禁用 `<iostream>`**（它拉进 `ios_base::Init` 静态初始化器），统一用 `std::format` / `std::print`。这一条同时服务 20MB 和门禁可执行性。

### 3.4 md4c 混编的边界

md4c 是纯 C、无动态分配，混编本身没问题。真正的坑是**位置**：它必须且只能出现在一个 `castor.markdown.md4c` 边界模块的 GMF 里，编译为 `/TC`（MSVC）或 `-x c`（MinGW），**不能**变成 module unit，**不能**把 `md4c.h` 泄漏给 importer。xmake 侧 `add_files("md4c.c")` + 边界模块 `add_files("md4c.cppm")` 是干净组合；一旦有人把 `md4c.h` 放进 `export module` 之外的声明区，BMI 就会被 C 宏污染，且每次改 md4c 都触发全量重编。

---

## 4. 反挑四份报告的刺

### 刺 1（W5 自相矛盾，最硬的一处）

W5 §0 实测"最小 D3D11 + DirectComposition 空窗口工作集 **78.6 MB** / 私有 **82.4 MB**"，据此宣判"20MB 不可能"；同一份报告 §4.3 又把 Phase 1 验收写成"**空载私有内存 ≤ 40MB**"。

**如果地板是 78.6MB，40MB 就是自相矛盾的目标；如果 40MB 可达，78.6MB 的测量就有问题。** 二者必居其一。

我的判断：**W5 的测量大概率混入了未声明变量**——Debug 构建（`/MTd` + 调试堆）、D3D11 调试层（`d3d11_3sdklayers.dll`）、以及最关键的 **NVIDIA 用户态驱动 DLL（独占数十 MB 私有工作集）**。W5 没写明构建配置、是否开调试层、是否走 Optimus 独显路径。这不是"实测"，是"一次未受控的实测"【推断】。

**修正**：20MB 的验收协议必须先定义三件事——① Release 构建且关闭 D3D 调试层；② 空载 = **GPU 尚未初始化**的壳（GDI/DWM 仅窗口）；③ GPU 已初始化的稳态单独报数，不套 20MB。否则 W2 和 W5 会永远吵下去。

### 刺 2（W2 vs W5，谁都没说破的真结论）

W2 §0.1 用"表面在 VRAM 不计私有工作集"论证 20MB 可达；W5 用实测反驳。两边都漏了同一个变量：**即使纹理在 VRAM，D3D11 + DComp + 驱动 UMD 的代码页与堆仍然是进程私有的**。混合显卡笔记本上，NVIDIA UMD 一加载就是几十 MB。

**真结论：20MB 与"启动即 GPU 合成"在物理上互斥。** 唯一自洽的产品定义是"空载 = GPU 未初始化的窗口壳"，首帧/首次绘制再拉起 D3D11。这与 SPEC 的"常驻极简内核：启动时只初始化窗口壳、GPU 合成器"直接冲突——**SPEC 自己把 GPU 合成器写进了启动路径，20MB 就已经死了**。这比"用哪个编译器"更致命，需要协调者当场拍板。

### 刺 3（W5 的语言标准漂移）

W5 一边说"P2996 锁死全端"，一边把 core 改成 **C++23**，却没检查 C++23 Modules 在 Apple Clang 上的可用性。`import std;` 在 libc++ 上是实验性的，在 GCC 16 上也仍是 `-fmodules` 实验【文档/推断】。**把 C++26 降成 C++23，并没有让 Modules 变可移植。**

修正：语言基线 C++20，`import std;` 不进 core 关键路径，标准库走 GMF `#include`。

### 刺 4（W4 的 mimalloc 堆线程安全，见 §3.1）

"模块独立堆" + "共享线程池"是数据竞争。这是 W4 整份报告里唯一一条**会在 Phase 2 直接产生堆损坏**的建议，必须在写进 SPEC 前改掉。

### 刺 5（03 的 Job Object "软水位"其实是硬杀死）

03 建议"Windows Job Object（`KILL_ON_JOB_CLOSE` + 软水位 IOCP 通知）"。但 `JOB_OBJECT_LIMIT_JOB_MEMORY` 是**硬限制**：超限时子进程的 `malloc` 直接返回 NULL，表现为 Agent 随机崩溃，而不是"优雅通知"【文档】。真正的软水位必须用 `JobObjectNotificationLimitInformation`（`JOB_OBJECT_MSG_NOTIFICATION_LIMIT`），且 IOCP 消息必须持续排空，否则通知队列溢出后静默丢失。03 把两者混为一谈，照做会得到"Agent 莫名其妙挂掉"的 bug。

### 刺 6（02 的 OpenConsole CMake 悖论，见 §2.2）

W2 的硬前置条件与 SPEC 的禁 CMake 铁律直接冲突，报告里没有给出解法。

---

## 5. 提交给协调者的 6 条决议

1. **P2996 全面出局**：不进 core、不进发布物、不做离线代码生成。元数据统一 `CASTOR_REFLECT` 宏 + schema 生成器，产出普通 C++20。
2. **语言基线 C++20**，C++23 仅限三编译器都支持的库特性；**`import std;` 退出关键路径**，标准库走 GMF `#include`，业务模块才用 `import`。
3. **Windows 发布档 = MSVC 14.51 + xmake**；MinGW 只做金丝雀；mcpp 除名；Meson/Build2 不进 Phase 1。
4. **`.cppm` 只是逻辑命名**：xmake 为 MSVC 生成 `.ixx` 视图；BMI 按"编译器 × 配置 × 架构"分目录缓存。
5. **OpenConsole 走 vendoring**：二进制资产随包分发，`conpty.dll` 用 `LoadLibrary` + `GetProcAddress`，不链导入库；Phase 1 先用系统 ConPTY，自托管降到 Phase 1.5。
6. **20MB 重新定义**：空载 = GPU 未初始化的窗口壳；GPU 稳态单独报数。同时修正 W4 的模块堆线程模型、W5 的 78.6MB 测量口径、03 的 Job Object 软/硬限制混淆。

## 6. 未核实项

- `conpty.dll` 的导出符号与官方分发形态：**【推断】**，基于 Windows Terminal 1.22+ 架构，未核实。
- mingw-w64 最新版是否已含 `libdcomp.a`：上游头文件已确认有声明，导入库**未确认**。
- Apple Clang 17 对 `import std;` 的具体状态：**【推断】**，未在 Mac 上验证。
- `libghostty-vt` release 产物的 ABI 形态：**【推断】**，未核实。
- mcpp（openxlings 生态）的全部能力：**无任何系统性文档**，未证实即不可押注。

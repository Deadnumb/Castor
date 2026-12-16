# Castor 工具链与构建系统审查报告（Round 1）

> 审查对象：`SPEC.md` 的工具链前提。Windows 首发使用 GCC 16（`-std=c++26 -freflection`）+ C++ Modules + `xmake`，图形栈为 D3D11 + DirectComposition + DirectWrite + DWM Acrylic + ConPTY，空载内存 ≤ 20MB，`castor.core` 跨端复用。
> 审查日期：2026-12-16。
> 证据等级：**【实测】** 本机命令验证；**【官方】** 官方文档或发布说明；**【社区】** 社区 issue 或问答；**【推断】** 基于以上事实推理，未实测。
> 重大前提变更：用户已拍板 **Android 改走纯 Kotlin**，不再强求 C++ 核心编进 NDK `.so`。本报告已按此调整结论，见 S6 与第 3 节。

## 0. 结论速览

- 一句话：**SPEC 的 Windows 工具链选型是“用最难调试的编译器，去换一个只有它半支持的语法”，必须反转。**
- 发布档用 MSVC。GCC 16 只做两件事：反射离线代码生成、可移植性金丝雀。`^^` 永不进入发布编译器必须支持的语法集合。
- `xmake` 可用，但 `.cppm` 只是逻辑命名。MSVC 下必须由构建层生成 `.ixx` 视图，`import std;` 必须按“编译器 × 配置 × 架构”分别产出 BMI。
- 本机今天不可开工：PATH 上的 gcc 是 8.1.0（2018），`-std=c++26` 与 `-freflection` 全部 unrecognized；`gcc16.zip` 确认残缺。
- 本机 MinGW-w64 是 2018 版，DComp、ConPTY、DWM 常量缺失。这不是“GCC 不行”，是“这套 MinGW 太老”。
- 20MB 空载是全项目最大的未测量风险，与 DComp + DWrite + D3D11 的 DLL 工作集正面冲突。Phase 1 第一天就要测最小窗口。
- Android 纯 Kotlin 拆掉了“NDK 无反射”这颗核弹的一半。另一半（macOS / Linux 桌面复用 core）仍在。

## 1. 致命死角（Showstoppers）

### S1. P2996 静态反射是“单编译器实验特性”，不是“C++26 已可用”

| 编译器 | P2996 `^^` / `<meta>` | 证据 |
| --- | --- | --- |
| GCC 16.1（2026-04-30） | `-std=c++26 -freflection` 启用 P2996R13（PR120775），官方标注实验性。同版含 P3394R4 注解、P1306R5 expansion statements、P3491 `define_static_*`、Contracts P2900R14。Modules 仍需 `-fmodules`，默认标准改为 gnu++20。 | 【官方】gcc.gnu.org/gcc-16/changes.html、projects/cxx-status.html |
| MSVC 19.51（VS 2026） | `^^` → **C2275 / C3192**（“^”不是前缀运算符）；`#include <meta>` → **C1034** 找不到。`/std:` 只有 c++14 / 17 / 20 / latest，没有 c++23 / c++26。**无任何 P2996。** | 【实测】 |
| Clang 主线 | P2996R13 = **No**；P3394 / P3293 / P3491 / P3096 / P3598 全 No；P1306 Expansion = Clang 23 **Partial**；Contracts = **No**。唯一实现是 Bloomberg `clang-p2996` fork，自称 experimental、有 crash、内存未优化。LLVM 社区 2025-11 起开 C++26 反射专项会议，上游化进行中，主线未落地。 | 【官方】clang.llvm.org/cxx_status.html（C++2c 表） |
| Android NDK r30 / r31 beta | r30（`30.0.16248370`）changelog（2026-07）写明 “Updated LLVM to clang-r574158b”，含 “Issue 2230: Fixed Clang modules compilation failure involving wchar.h redefinitions”。NDK 只带 Clang，**无 P2996，无官方时间表**。 | 【官方】developer.android.com/ndk/downloads/revision_history |
| Apple Clang | 跟随 LLVM 主线，滞后 1~2 年，无 P2996。 | 【推断】基于上游状态 |

结论：把 `^^` 写进 `castor.core`，等于把整个项目的编译权交给一个实验性 GCC 分支，并永久失去 MSVC、Clang 主线、NDK、Apple Clang。这不是“等一等”，是“没有时间表”。

### S2. 本机 GCC 8.1 + 残缺 gcc16.zip：Phase 1 第一天就开不了工

- PATH 上的 `gcc` 是 **8.1.0（2018）**，`x86_64-posix-seh-rev0`，posix 线程模型。`-std=c++26` → unrecognized（提示 c++2a）；`-freflection` → unrecognized。**【实测】**
- `D:\CppBuilder\mingw64-gcc16\gcc16.zip` = **3,391,488 字节**，`ZipFile.OpenRead` 报 “End of Central Directory record could not be found”。**残缺确认。** **【实测】**
- 结论：`SPEC.md` 第 5 节的“工具链实测阻断点”不是待确认项，是已确认阻断。开工前置条件是获取完整工具链，路径见 3.4。

### S3. 本机 MinGW-w64 头文件与导入库缺口：DComp、ConPTY、Win11 Acrylic 直接编不过

- 存在：`d3d11.h`、`dcomp.h`、`dwrite.h`、`dwmapi.h`、`dxgi1_2.h`、`dxgi1_6.h`、`d3dcompiler.h`、`wrl/client.h`、`d2d1.h`。**【实测】**
- 缺失：`dcomp.h` 里**没有 `DCompositionCreateDevice()` 函数声明**；lib 目录**没有 `libdcomp.a`**（只有 libd3d11 / libdwmapi / libdwrite / libdxgi / libd2d1）。`DWMWA_SYSTEMBACKDROP_TYPE`、`ACCENT_ENABLE_ACRYLICBLURBEHIND`、`DWMTWA`、`CreatePseudoConsole`、`dxgidebug.h` 全部缺失。**【实测】**
- 上游 mingw-w64 master 的 `dcomp.h` **已有** `DCompositionCreateDevice/2/3`、`DCompositionCreateSurfaceHandle`、`IDCompositionDesktopDevice`、`IDCompositionDevice3`。**【官方/上游】** 已用 raw.githubusercontent.com 核验。
- ConPTY：社区确认需 **mingw-w64 v7.0.0+** 并手设 `WINVER` / `_WIN32_WINNT` 才有 `CreatePseudoConsole`。上游 `consoleapi.h` 是否已含该声明未完成核验（抓取失败）。**【社区】**
- 结论：换新版 mingw-w64（winlibs 或 MSYS2）可解 DComp。ConPTY 建议**无条件**用 `GetProcAddress(GetModuleHandleW(L"kernel32"), "CreatePseudoConsole")`，不依赖头文件版本。

### S4. “100% `.cppm`” 与多编译器现实冲突：MSVC 只认 `.ixx`

- MSVC 下 `.cppm` → **D9024**（当作 obj 忽略）；`cl /c /interface hello.ixx` → `hello.ifc`，导入 + 链接运行 `exit=42` 成功。**【实测】**
- `.cppm` 是 GCC / Clang 社区命名，`.ixx` 是 MSVC 命名。两者不是“改个后缀”就能统一，构建层必须做映射。
- 结论：SPEC 的“100% `.cppm` 禁 `.h`”应改写为“业务代码零 `.h`；模块接口统一 `.cppm` 为**逻辑命名**，MSVC 视图由构建层生成 `.ixx`”。

### S5. `import std;` 三家姿势互不兼容，BMI 互不通用

- **MSVC 两步构建**：`cl /c /interface /DNOMINMAX /Fo std.obj "%VCToolsInstallDir%\modules\std.ixx"` → `std.ifc` + `std.obj`（753KB）；再编译 `import std; std::println`，运行输出 “hello 42”。**【实测】**
- **GCC**：需 `-fmodules`，实验性。**Clang**：`-fmodules` + `-std=c++20/2c`；NDK 的 libc++ 不支持 C++20 modules。**【官方】**
- BMI 是编译器私有二进制，跨编译器、跨版本、跨配置、跨架构**不可复用**，不能预编译分发。
- `/scanDependencies` 的 MSVC 正确形式是 `cl /scanDependencies /templateDependencies tf.d a.cpp`；错误写法报 **C1007**。**【实测 + 官方】**
- 结论：`import std;` 可以用，但必须由构建系统按编译器分别产出 BMI，且 `NOMINMAX` 等宏状态必须与 `std.ixx` 的构建完全一致，否则 ODR / BMI 漂移。

### S6. Android 核弹已拆除一半，另一半仍在

- 原前提：`castor.core` 编进 NDK `.so`。NDK r30 / r31 只有 Clang，无 P2996。若 core 硬依赖 `-freflection`，Android 直接判死。**【官方】**
- 用户新决策：**Android 改纯 Kotlin**，NDK 不再是发布目标，核弹拆除一半。
- 但 Phase 3 的 macOS（Apple Clang）与 Linux（发行版 GCC / Clang 版本不可控）仍要复用 core。反射若进 core，仍会锁死这两端。**反射隔离不是可选项。**
- 代价提示：Android 纯 Kotlin 意味着 ACP 协议栈、Agent 生命周期、终端状态机要在 Kotlin 侧二次实现，或以独立进程 + C ABI 边界复用 C++ core。这是产品 / 架构成本，需在 Phase 3 前决策。

### S7. 20MB 空载与 D3D11 + DComp + DWrite 的 DLL 工作集正面冲突

- 一个最小 D3D11 + DComp + DWrite 窗口，映射的 `d3d11.dll` / `dxgi.dll` / `dwrite.dll` / `dcomp.dll` / `dwmapi.dll` + GPU 驱动用户态 DLL，基线工作集通常已在十几 MB 量级。再加 DComp swapchain、字形图集、ConPTY 管道缓冲，20MB 极紧。**【推断】需 Phase 1 实测。**
- 静态链接 `libstdc++` / `libgcc` / `winpthreads` 影响的是**镜像体积**（约 2~4MB），对工作集的影响小于动态库的页映射；但 MinGW CRT / locale 仍会拖工作集。**【推断】**
- 结论：20MB 不是“优化问题”，是“选型问题”。Phase 1 第一周必须先测最小窗口，再决定是否砍 DComp（退回 DWM 直接合成）或延迟初始化 DWrite / DComp。

## 2. 高危暗坑与隐藏代价（Major Traps & Tradeoffs）

### 2.1 MinGW GCC 16 做 Windows 图形的真实代价

| 坑 | 具体表现 | 对策 |
| --- | --- | --- |
| COM / WRL | 本机有 `wrl/client.h`，但版本旧，`ComPtr` 的部分特化与 `MakeAndInitialize` 不可靠。 | 自写 20 行 `ComPtr`，不依赖 WRL。 |
| `DCompositionCreateDevice` | 头文件与导入库双缺。 | `GetProcAddress` + 自造 vtable；即使换新 mingw-w64 也建议动态加载，兼容 Win7 / Win10 老系统。 |
| Win11 Acrylic | `DWMWA_SYSTEMBACKDROP_TYPE` 需 Win11 22000+；Win10 只有未文档化的 `SetWindowCompositionAttribute` + `ACCENT_ENABLE_ACRYLICBLURBEHIND`，拖动 / 缩放闪烁、官方不支持。 | 两套实现 + 运行时探测，别指望一个 API 通吃。 |
| 异常模型 | MinGW GCC 用 SEH（x86_64-posix-seh），但 C++ EH 的 personality 是 GCC 自己的；跨 DLL（dcomp / dwrite 回调）抛 C++ 异常不可靠。 | COM 边界零异常外泄，一律 HRESULT / `expected`。 |
| 调试 | MinGW 产 DWARF（COFF 里的 DWARF），WinDbg / VS 原生只认 CodeView / PDB。栈回溯、变量、源码行全部降级；要装 gdb，且 gdb 对 SEH / COM 支持有限。 | 崩溃转储分析成本显著高于 MSVC。发布档不要用 MinGW。 |
| 运行库静态链接 | `-static` 把 `libstdc++` / `libgcc` / `winpthread` 塞进 exe，镜像 +2~4MB；`libwinpthread` 的 pthread 模型与 Windows 线程池 / ConPTY 线程交互需注意。 | 镜像体积可接受，工作集需实测。 |
| HLSL | 有 `d3dcompiler.h`，但 `libd3dcompiler.a` 未确认；`D3DCompile` 运行时依赖 `d3dcompiler_47.dll`（Win8.1+ 系统自带）；构建期 fxc 需 Windows SDK 的 `fxc.exe`，MinGW 无。 | PoC 用运行时 `D3DCompile`，稳定后再切构建期。 |

结论：MinGW 能做，但每一项都要“绕”，且调试体验最差。它是“能跑”的方案，不是“好维护”的方案。

### 2.2 GMF 放第三方 C 头：慢、脏、脆

- **慢**：GMF 的 `#include` 是每个 TU 重新预处理，不会因为进了 BMI 就只编译一次。50 个模块 × `windows.h`（数十万行）= 编译时间线性爆炸。这是最大的隐藏成本。**【官方语义 + 推断】**
- **脏**：宏不跨模块边界。`MD_FLAG_*`、`min` / `max`、`interface`、`SAFE_RELEASE` 在 importer 里全部消失，必须 re-export 为 `constexpr` 或函数，否则 importer 编译失败或语义漂移。
- **脆**：`#pragma pack`、`NOMINMAX`、`WIN32_LEAN_AND_MEAN`、`_WIN32_WINNT` 的任何变化都会使 BMI 失效并触发全量重编。BMI 的 hash 依赖预处理器状态。
- Windows SDK 头作为 header unit（`import "windows.h";`）在实践中极易碎：include guard、`#pragma`、`interface` 宏、`sal.h` 都会出问题。不要尝试。
- **BMI 膨胀**：MSVC 的 `std.ifc` + `std.obj` 实测 753KB；GCC 的 CMI 对模板重的 std 模块可达数十 MB。BMI 数量 = 模块 × 配置 × 架构 × 编译器，CI 磁盘与缓存策略要提前设计。

正确架构：**一个** `castor.platform.win32` 边界模块，GMF 只包含 Windows SDK 所需头，导出宏无关、异常无关、纯声明的接口。其余模块只 `import` 它，永不 `#include <windows.h>`。md4c 同理：`castor.markdown.md4c` 单一 GMF 模块，导出 `constexpr` 化的 flag 与 C++ 包装。

### 2.3 构建系统真实边界

| 维度 | xmake | mcpp | Meson + Ninja | Build2 |
| --- | --- | --- | --- | --- |
| C++26 Modules 依赖扫描 | 按编译器分支：MSVC `/scanDependencies`、GCC `-fmodules` + 自带扫描器、Clang。GCC 分支历史落后，Phase 1 必测。 | 未见系统文档。 | 标注 experimental，MSVC 分支不完整；Ninja dyndep 对 MSVC 支持弱。 | 模型最成熟（module mapper、BMI 跟踪、header units）。 |
| `-freflection` 透传 | 只是 cflag，无障碍。 | 未知。 | 可加 cflag，但模块扫描与反射同开未验证。 | 可加 cflag。 |
| 混编纯 C（md4c） | `add_files("*.c")` 原生支持，md4c 直接加源文件即可。 | 未知。 | 支持。 | 支持。 |
| Windows 系统图形库 | `add_syslinks("d3d11","dwrite","dwmapi","dxgi","dcomp")`；MinGW 下 `dcomp` 无导入库，需 `GetProcAddress` 或自造 `.a`。 | 未知。 | 支持，需手写。 | 支持，需手写。 |
| Win32 GUI 子系统 | MSVC `/SUBSYSTEM:WINDOWS`、MinGW `-mwindows`，一行 ldflags。 | 未知。 | 需手写 ldflags。 | 需手写。 |
| HLSL | 无一等公民规则，需自定义 rule（fxc / dxc），约 30 行；或运行时 `D3DCompile`。 | 未知。 | 无内置规则。 | 无内置规则。 |
| NDK / macOS / Linux 交叉 | `xmake f -p android` 支持工具链；但 NDK Clang 不支持 libc++ modules。Android 改 Kotlin 后仅作 canary。 | 未知。 | 支持一般。 | 支持一般。 |
| 结论 | **可用，四个里唯一同时覆盖 Windows 图形 + 模块 + 交叉的务实选择。** | **不可押注。** | 不选。 | 只作备胎。 |

mcpp 补充：openxlings 生态的 mcpp 与经典 C 预处理器 mcpp（Matsui）**同名**，搜索结果严重污染。未见 C++26 模块依赖扫描、MSVC / MinGW 双编译器矩阵、Windows GUI 子系统、HLSL、NDK 交叉的任何系统性文档。**未证实即不可押注**，Phase 1 不投入任何时间。

### 2.4 HLSL 与 120fps 的具体坑

- 构建期 fxc：需要 Windows SDK 的 `fxc.exe`（MinGW 无），输出 `.cso` 嵌入。运行时 `D3DCompile` 依赖 `d3dcompiler_47.dll`（系统自带），PoC 阶段最省事。
- 120fps：需要 flip model（`DXGI_SWAP_CHAIN_FLIP_SEQUENTIAL` / `FLIP_DISCARD`）+ waitable swapchain（`DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT`，`SetMaximumFrameLatency(1)`）+ `IDXGIOutput::WaitForVBlank` 或 `DwmFlush` + DComp `Commit()` 同步。DComp 在窗口尺寸变化时可能丢帧。
- DComp + Acrylic：DComp swapchain 必须用 `CreateSwapChainForComposition`，并 `IDCompositionDevice::CreateTargetForHwnd`。Win10 未文档化 Acrylic 与 DComp 的 z-order / alpha 预乘要手工对齐，颜色空间（sRGB vs scRGB）错一次就是灰蒙蒙。
- 结论：120fps 与亚克力不是“开个 flag”，是 5~8 个 API 的精确编排。Phase 1 必须做一个“最小可运行合成器”原型，而不是在业务代码里试。

### 2.5 跨平台编译器代差

- 即便 Android 改 Kotlin，macOS 用 Apple Clang（无 P2996，C++26 支持落后），Linux 发行版 GCC 版本不可控（Debian stable 可能还是 GCC 12 / 14）。
- 结论：core 的语言档位应锁 **C++20 + Modules**。C++26 特性只允许“可降级”的（`if consteval`、`std::expected` 等库特性），`^^` 永不进 core。

## 3. 多方案硬核对比与最终推荐

### 3.1 编译器方案对比

| 方案 | 反射 | DComp / ConPTY / DWrite | 调试 | 20MB | 维护成本 | 结论 |
| --- | --- | --- | --- | --- | --- | --- |
| A. 全 GCC16 MinGW | 可用，实验性 | 需换 mingw-w64 + `GetProcAddress` | DWARF + gdb，差 | 运行库静态 +2~4MB | MinGW 生态碎片化 | 不推荐作为发布档 |
| B. 全 MSVC | **无** | SDK 完整 | PDB / WinDbg 最好 | 最优（LTCG / PGO 可用） | 最低 | **推荐作为 Windows 发布档** |
| C. 双编译器（MSVC 发布 + GCC16 反射代码生成） | 构建期离线生成，发布物无 `^^` | SDK 完整 | PDB / WinDbg 最好 | 最优 | CI 多一份 GCC16 | **推荐** |
| D. 等待 Clang / MSVC 反射 | 无时间表 | SDK 完整 | 好 | 好 | 低 | **否决** |

### 3.2 构建系统对比结论

xmake 主选。Build2 备胎（模块模型最成熟，但生态小、MSVC 二等、无 HLSL）。Meson 出局（模块 experimental、无 HLSL、语法离 CMake 很近却不兼容，学习成本双倍）。mcpp 出局（未证实 + 同名污染）。

### 3.3 最终推荐方案（可落地绕坑设计）

1. **编译档位三层**
   - **T0 发布档**：MSVC `/std:c++latest`（若 ICE 退 `/std:c++20`），`import std;` 由 xmake 产出 BMI。只用 C++20 Modules + 手写元数据，**不用 `^^`**。
   - **T1 反射授权档**：GCC 16.1 `-std=c++26 -freflection`，只跑 `tools/refl`，输出 C++20 `.cppm` 源码。GCC 不链接进发布物。
   - **T2 金丝雀档**：GCC16 Linux / Apple Clang / NDK Clang 只编 T0 产物（无 `^^`），CI 卡 `-Wall -Wextra -pedantic`，确保不夹带编译器私有语法。
2. **模块命名**：仓库逻辑后缀 `.cppm`。xmake 为 MSVC 生成 `.ixx` 视图（copy 或 symlink），或统一用 `.ixx` + 文档说明。“禁止手写 `.h`”仅适用于业务代码。
3. **边界模块**：`castor.platform.win32`（唯一 GMF 含 Windows SDK）、`castor.markdown.md4c`（唯一 GMF 含 `md4c.h`）、`castor.third_party.*`。其余模块只 `import`，不 `#include`。
4. **反射降级**：核心数据结构用 `describe` 式手写元数据（`template <> struct Reflect<T> { static constexpr auto members = std::tuple{...}; }`）或宏生成。`tools/refl` 在 GCC16 下读 `^^` 生成等价 C++20 代码。两套元数据由 CI 做一致性 diff（生成物 vs 手写），防止漂移。
5. **Windows 图形**：MSVC + Windows SDK 26100。DComp 走 `DCompositionCreateDevice3`（SDK 头齐全）；ConPTY 用 `GetProcAddress`；Acrylic 做 Win11 `DWMWA_SYSTEMBACKDROP_TYPE` + Win10 `SetWindowCompositionAttribute` 双路径，运行时探测；HLSL 运行时 `D3DCompile` 起步，稳定后再切构建期 fxc。
6. **Android**：纯 Kotlin。ACP / 生命周期 / 终端状态机 Kotlin 实现。若要复用 C++ core，只能以独立进程 + C ABI 边界，不能共享 C++ 类型。
7. **20MB**：Phase 1 第一天测最小窗口。若超，优先砍 DComp（DWM 直接合成）、延迟 DWrite / DComp 初始化、字形图集按需分配。

### 3.4 获取可靠工具链的实操路径

- **MSVC**：已装 VS 2026（14.51）+ VS 2022（14.41）+ Windows SDK 22000 / 22621 / 26100，**无需下载**。直接调用对应 VS 的 `VsDevCmd.bat -arch=x64 -host_arch=x64`。
- **GCC16**：从 winlibs（winlibs.com，GCC 16.x + MinGW-w64 UCRT）或 MSYS2（`mingw-w64-ucrt-x86_64-gcc`）获取。**不要**用残缺的 `gcc16.zip`。UCRT 运行时比 MSVCRT 更接近 MSVC，减少 `std::filesystem` / locale 坑。
- **gdb**：MSYS2 `mingw-w64-ucrt-x86_64-gdb`（DWARF 调试）。
- **xmake**：官网或 `winget install xmake`。Phase 1 先锁版本，升级需过压测。
- **不需要**：CMake（禁用）、Android NDK（Android 改 Kotlin）、clang（除非要 `clang-p2996` 备胎）。

## 4. Phase 1 第一周最小编译器 / 构建压测清单

按顺序执行，每项给出通过标准，失败即停。

1. **工具链落地**：MSVC 14.51 `cl` 输出 19.51；GCC16 `-std=c++26 -freflection` 编译最小 `^^` 用例通过。记录版本号与 PATH。
2. **Modules 最小闭环**：MSVC `.ixx` + `import` + 链接运行；GCC16 `.cppm` + `-fmodules` + `import std;`；Clang（若有）同例。通过标准：三家各自跑通，BMI 不互通属预期。
3. **反射 + 模块同开（最高优先级）**：GCC16 同一 TU 同时 `-fmodules -freflection` + `import std;` + `^^`。通过标准：无 ICE、无 miscompile，用 `static_assert(^^int::size == sizeof(int))` 验证。这是全项目最高风险点。
4. **`import std;` 稳定性**：MSVC 两步构建 `std.ifc` / `std.obj`；改 `NOMINMAX` 后重编，确认 BMI 失效行为可预测；GCC16 `-fmodules` 下 `import std;` 是否可用。
5. **边界模块**：`castor.platform.win32` GMF 含 `windows.h` / `d3d11.h` / `dcomp.h`，导出 `ComPtr` 与 `DCompositionCreateDevice3` 包装。确认其余模块 0 include。测增量：改一行 SDK 宏，只重编边界模块。
6. **md4c 混编**：xmake `add_files("md4c.c")` + 边界模块 GMF `#include "md4c.h"`。确认 `MD_FLAG_*` re-export 为 `constexpr`，importer 可用。
7. **Win32 GUI 子系统**：MSVC `/SUBSYSTEM:WINDOWS` + MinGW `-mwindows` 各跑一个空窗口，无黑框。
8. **系统库链接**：MSVC `d3d11.lib dwrite.lib dwmapi.lib dxgi.lib dcomp.lib`；MinGW 下 `libdcomp.a` 缺失时 `GetProcAddress` 路径跑通。
9. **ConPTY**：`CreatePseudoConsole` 动态加载，跑 `cmd.exe`，resize 一次，确认无崩溃。记录 resize 丢行行为，为后续“0 错位”设计提供依据。
10. **Acrylic**：Win11 `DWMWA_SYSTEMBACKDROP_TYPE` + DComp swapchain，拖动窗口观察背景跟随；Win10 `SetWindowCompositionAttribute` 对照，记录闪烁。
11. **120fps**：flip model + waitable swapchain + `SetMaximumFrameLatency(1)` + DComp `Commit`，用 PresentMon 测帧时间。通过标准：高速吐字 + 拖拽分屏稳定 120fps。
12. **20MB 基线**：最小 D3D11 + DComp + DWrite 窗口空载工作集（任务管理器专用工作集），记录 DLL 映射明细。通过标准：≤15MB 留余量，否则立即砍 DComp / 延迟初始化。
13. **xmake 交叉**：`xmake f -p android`（若仍要 canary）与 macOS / Linux 原生各编一次 core。通过标准：无 `^^`、无编译器私有语法。
14. **CI 矩阵**：MSVC Debug / Release x64 + GCC16 Release +（可选）Clang。BMI 缓存按编译器 × 配置 × 架构分目录。

## 附录 A：本机实测记录

- `gcc --version` → 8.1.0，`x86_64-posix-seh-rev0`，posix 线程模型。
- `gcc -std=c++26` → unrecognized；`gcc -freflection` → unrecognized。
- `gcc16.zip` → 3,391,488 字节，EOCD 缺失。
- MinGW include 存在 / 缺失清单：见 S3。
- MSVC 19.51.36248（VS 2026，MSVC 14.51.36231）：`/std` 只有 c++14 / 17 / 20 / latest；`^^` → C2275 / C3192；`<meta>` → C1034；`.cppm` → D9024；`.ixx` + `/interface` 成功；`std.ixx` 两步成功，`std.obj` 753KB。
- 其他：Windows SDK 22000 / 22621 / 26100；VS 2022 17.11（MSVC 14.41）；ninja 在 `D:\CppBuilder\ninjia\ninja.exe`；无 clang / xmake / meson / build2 / Android NDK / SDK / gdb；cmake 在 `D:\Cmake`（禁用）。
- 探针文件：`%TEMP%\castor-probe`（仓库外，可删）。

## 附录 B：信息来源

- gcc.gnu.org/gcc-16/changes.html
- gcc.gnu.org/projects/cxx-status.html
- clang.llvm.org/cxx_status.html
- developer.android.com/ndk/downloads/revision_history（r30 / r31）
- github.com/mingw-w64/mingw-w64（`dcomp.h` master）
- StackOverflow：ConPTY 需 mingw-w64 v7.0.0+
- MSVC 文档：`/scanDependencies`、`/interface`、C++ Modules

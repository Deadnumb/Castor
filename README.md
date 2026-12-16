# Castor

Windows 原生高性能 **AI Coding Agent 编排工作台**（零 WebView / 零 Electron），定位为 **Windows 原生版 `cmux` / 非 Electron 版 `Orca`**。

基于 **Qt 6 Quick (QML + C++20)**、**Windows 11 原生 DWM 亚克力** 与 **2-Draw-Call GPU 场景图终端**，全程 **xmake** 构建（无 CMake）。

> **透明说明**：本项目由人类开发者主导架构设计、技术止损与质量门禁，结合 AI 协同编码实现，并配备完整的 **Qt6Test 内置调试桥 + FlaUI.UIA3 黑盒交叉校验 + 沙箱录屏** 自动化验收体系。

## 当前已落地（v0.1 奠基版）

- **三段式原生视觉架构**（对齐 [docs/assets/reference-ui.jpg](docs/assets/reference-ui.jpg)）
  - 左侧：Windows 11 原生 DWM 亚克力侧边栏（轻量化 C++ 矢量图标，无多余小字 / 无 Emoji）
  - 中间：高对比工作区（Markdown 文档区 + 流式 Agent 对话区，完整适配深浅色主题，可拖拽调节比例、可折叠）
  - 右侧：深色亚克力原生 GPU 终端（顶栏实时显示系统真实 Private Working Set 内存与无边框窗口三键）
- **可运行真实 CLI Agent 的 GPU 终端**
  - ConPTY 后端 + Windows Job Object 进程树托管（关页签/退出零僵尸进程残留）
  - 完整 VT500 / xterm-256color / 24-bit TrueColor / 备用屏 (`1049h`) / `DECSTBM` / 同步帧 (`2026h`) / 宽字符 CJK
  - 2 次 GPU 绘制调用（背景/选区/光标合批 + 高分屏物理像素 1:1 对齐字形图集与深底字重增强着色器）
  - 完整按键编码（退格、`Ctrl+C`、`Tab`、方向键、鼠标拖选复制/右键粘贴、中文 IME）与按需新建页签 / 横竖分屏
- **双通道 Agent 自动化验收与实时观测台**（[.agents/skills/verify/SKILL.md](.agents/skills/verify/SKILL.md)）
  - 主通道：内置零常驻开销 `Qt6Test` 本地调试桥（`--debug-port`），支持离屏静默运行与 GPU 截图/录屏
  - 黑盒交叉验证：`.NET 8 + FlaUI.UIA3`（[tests/flaui-probe/](tests/flaui-probe/)）按精确 PID 校验 Windows OS UIA 树
  - 多进程沙箱建档（`manifest.json` + `events.jsonl` + `evidence/*.png` + `demo.mp4`）与中途实时观测台（`python tests/castor_ctl.py watch`）

## 构建与运行（Windows）

依赖：Visual Studio MSVC (x64)、Qt 6.9+ (MSVC 64-bit，LGPLv3 动态链接)、[xmake](https://xmake.io/)。

```powershell
# 1. 配置 Qt 6 路径
xmake f -p windows -a x64 -m release --qt=C:\Qt\6.9.0\msvc2022_64 -y

# 2. 编译（自动通过 qsb 编译着色器并运行 windeployqt6）
xmake build

# 3. 运行
.\build\windows\x64\release\castor.exe
```

## 自动化验证与实时观测

```powershell
# 快速无窗口自检（QML 零报错 + ConPTY 退格/Ctrl+C/CLI 实测）
.\build\windows\x64\release\castor.exe --check-qml
.\build\windows\x64\release\castor.exe --test-terminal

# 沙箱隔离双通道验收（Qt6Test + FlaUI + 截图 + MP4 录屏）
python tests\castor_ctl.py launch --run-id demo
python tests\castor_ctl.py record-start --run-id demo
python tests\castor_ctl.py flaui-inspect --run-id demo
python tests\castor_ctl.py record-stop --run-id demo
python tests\castor_ctl.py teardown --run-id demo

# 启动中途实时观测台（http://127.0.0.1:9440）
python tests\castor_ctl.py watch --port 9440
```

## 目录结构

```text
Castor/
├── AGENTS.md                   # AI 协同编码红线与验收规约
├── .agents/skills/verify/      # 双通道自动化验收技能与用户路径清单
├── .gitignore
├── LICENSE                     # MIT（Qt 6 动态链接遵循 LGPLv3）
├── README.md
├── xmake.lua                   # 构建入口（无 CMake）
├── src/                        # C++20 源码（按领域严格分层）
│   ├── main.cpp                # 入口、沙箱参数与无窗口自检
│   ├── platform/               # OS 平台层：Win11 原生 DWM 亚克力与内存采集
│   ├── terminal/               # 终端引擎层：ConPTY + Job Object、VT500、GPU 场景图终端
│   ├── agents/                 # Agent 协议与调度层
│   ├── ui/                     # UI 桥接层：轻量矢量图标提供器
│   └── testing/                # 零常驻开销 Qt6Test 本地调试桥
├── resources/                  # QML 界面（components / panels）、着色器与 .qrc
├── tests/                      # castor_ctl.py 驱动器 + FlaUI.UIA3 黑盒探针
└── docs/                       # 规格书、设计门禁、视觉参考图与前期调研归档
```

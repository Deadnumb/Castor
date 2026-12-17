# Castor

Windows 原生 AI Coding Agent 编排工作台与 GPU 终端，基于 **Qt 6 Quick (QML + C++20)**、**Windows 11 原生 DWM 亚克力**与 **xmake** 构建。

支持自由嵌套分屏与页签拖拽拆分、ConPTY 终端、本地 Markdown 与代码语法高亮浏览，以及原生 Agent 会话接入。

## 构建与运行

依赖：Visual Studio MSVC (x64)、Qt 6.9+ (MSVC 64-bit，LGPLv3 动态链接)、[xmake](https://xmake.io/)。

```powershell
# 1. 配置 Qt 6 路径
xmake f -p windows -a x64 -m release --qt=C:\Qt\6.9.0\msvc2022_64 -y

# 2. 编译（自动编译着色器并运行 windeployqt6）
xmake build -j 4

# 3. 运行（可选直接打开指定项目目录）
.\build\windows\x64\release\castor.exe
.\build\windows\x64\release\castor.exe --open-dir D:\path\to\project
```

## 检查与验证

```powershell
# 仓库规则门禁与门禁自测
xmake lint
python -m unittest discover -s tests -p "test_lint_*.py"

# 无窗口自检（QML 加载与 ConPTY 终端交互）
.\build\windows\x64\release\castor.exe --check-qml
.\build\windows\x64\release\castor.exe --test-terminal

# 沙箱隔离双通道验收（Qt6Test + FlaUI + 截图 + 录屏）
python tests\castor_ctl.py launch --run-id demo
python tests\castor_ctl.py flaui-inspect --run-id demo
python tests\castor_ctl.py teardown --run-id demo
```

## 许可

代码采用 [MIT](LICENSE) 许可，Qt 6 通过动态链接方式按 LGPLv3 使用。

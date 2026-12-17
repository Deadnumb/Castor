<p align="center">
  <img src="resources/icons/castor.png" width="84" height="84" alt="Castor" />
</p>

<h1 align="center">Castor</h1>

<p align="center">
  Windows 原生 AI Coding Agent 编排工作台与 GPU 终端
</p>

<p align="center">
  <strong>中文</strong> · <a href="README.en.md">English</a>
</p>

---

Castor 是一个面向 Windows 的原生桌面工作台，基于 **Qt 6 Quick (QML + C++20)** 与 **Windows 11 原生 DWM 亚克力**构建，不使用 WebView 或 Electron。

## 特性

- **原生亚克力三皮肤**：支持浅色、深色与纯亚克力三种视觉风格，通过纯数值令牌即时切换。
- **自由分屏与页签工作台**：支持单行顶置页签、任意横竖嵌套分屏、鼠标拖拽页签拆分，分屏重组时运行中的终端不中断。
- **GPU 场景图终端**：基于 ConPTY 与 Windows Job Object 进程树托管，自动继承本机终端字体与 Shell 配置，支持 Powerline 与 Nerd Font 图标。
- **本地阅读与 Agent 对话**：内置基于 `md4c` 的 Markdown 渲染（含图片与多语言代码高亮）、可折叠项目文件树，以及原生 Codex 对话接入。

## 从源码构建

需要 Visual Studio MSVC (x64)、Qt 6.9+ (MSVC 64-bit) 与 [xmake](https://xmake.io/)：

```powershell
xmake f -p windows -a x64 -m release --qt=<QT6_MSVC_DIR> -y
xmake build -j 4
.\build\windows\x64\release\castor.exe
```

也可以在启动时直接打开指定项目目录：

```powershell
.\build\windows\x64\release\castor.exe --open-dir <PROJECT_DIR>
```

## 开源许可

本项目源码采用 [MIT](LICENSE) 许可，Qt 6 通过动态链接方式遵循 LGPLv3 使用。

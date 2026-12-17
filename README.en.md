<p align="center">
  <img src="resources/icons/castor.png" width="84" height="84" alt="Castor" />
</p>

<h1 align="center">Castor</h1>

<p align="center">
  Native Windows AI Coding Agent Workbench &amp; GPU Terminal
</p>

<p align="center">
  <a href="README.md">中文</a> · <strong>English</strong>
</p>

---

Castor is a native Windows desktop workbench built with **Qt 6 Quick (QML + C++20)** and **Windows 11 DWM Acrylic**, with no WebView or Electron.

## Highlights

- **Native Acrylic Skins**: Light, Dark, and Pure Acrylic themes switched instantaneously via pure numeric tokens.
- **Recursive Split Workbench**: Unified top tab strip with arbitrary horizontal/vertical splits and drag-to-split that keeps live terminal processes intact.
- **GPU Scene-Graph Terminal**: ConPTY backend with Windows Job Object process-tree management, host terminal font/shell inheritance, and Powerline / Nerd Font glyph rendering.
- **Local Viewer & Native Agent Chat**: `md4c`-powered Markdown rendering (including images and multi-language syntax highlighting), collapsible project file browser, and native Codex integration.

## Build from Source

Requires Visual Studio MSVC (x64), Qt 6.9+ (MSVC 64-bit), and [xmake](https://xmake.io/):

```powershell
xmake f -p windows -a x64 -m release --qt=<QT6_MSVC_DIR> -y
xmake build -j 4
.\build\windows\x64\release\castor.exe
```

Open a specific project folder on launch:

```powershell
.\build\windows\x64\release\castor.exe --open-dir <PROJECT_DIR>
```

## License

Source code is licensed under [MIT](LICENSE). Qt 6 is dynamically linked under LGPLv3.

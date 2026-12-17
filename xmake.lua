set_project("Castor")
set_version("0.1.0")
set_languages("c++20")

add_rules("mode.release", "mode.debug")
add_rules("plugin.compile_commands.autoupdate", {outputdir = "."})
add_requires("md4c")

target("castor")
    add_rules("qt.quickapp")
    set_kind("binary")

    add_frameworks("QtCore", "QtGui", "QtNetwork", "QtQml", "QtQuick", "QtQuickControls2", "QtQuickLayouts", "QtTest")
    add_packages("md4c")
    add_includedirs("src")

    add_files("src/main.cpp")
    add_files("src/core/syntax_highlighter.h", "src/core/syntax_highlighter.cpp")
    add_files("src/core/markdown_helpers.h", "src/core/markdown_helpers.cpp")
    add_files("src/core/markdown_renderer.h", "src/core/markdown_renderer.cpp")
    add_files("src/core/git_client.h", "src/core/git_client.cpp")
    add_files("src/core/project_store.h", "src/core/project_store.cpp")
    add_files("src/core/session_store.h", "src/core/session_store.cpp")
    add_files("src/core/workspace_layout.h", "src/core/workspace_layout.cpp")
    add_files("src/runtime/agent_runtime.h", "src/runtime/agent_runtime.cpp")
    add_files("src/platform/win_acrylic.h", "src/platform/win_acrylic.cpp")
    add_files("src/terminal/pty_process.h")
    if is_plat("windows") then
        add_files("src/terminal/conpty_process.h", "src/terminal/conpty_process.cpp")
        add_files("resources/castor.rc")
        add_syslinks("dwmapi", "psapi", "user32", "gdi32", "kernel32", "ole32")
    end
    add_files("src/terminal/vt_parser.h", "src/terminal/vt_parser.cpp")
    add_files("src/terminal/terminal_buffer.h", "src/terminal/terminal_buffer.cpp")
    add_files("src/terminal/terminal_profile.h", "src/terminal/terminal_profile.cpp")
    add_files("src/terminal/terminal_sg_node.h", "src/terminal/terminal_sg_node.cpp")
    add_files("src/terminal/terminal_item.h", "src/terminal/terminal_item.cpp")
    add_files("src/agents/codex_driver.h", "src/agents/codex_driver.cpp")
    add_files("src/agents/agent_bridge.h", "src/agents/agent_bridge.cpp")
    add_files("src/testing/debug_server.h", "src/testing/debug_server.cpp")
    add_files("src/ui/icon_provider.h", "src/ui/icon_provider.cpp")
    add_files("resources/resources.qrc")

    add_cxxflags("/utf-8", "/EHsc", "/Zc:__cplusplus", "/permissive-", {tools = "cl"})

    before_build(function (target)
        import("core.project.config")
        local qt_dir = config.get("qt") or os.getenv("QT_DIR")
        assert(qt_dir and os.isdir(qt_dir), "Qt SDK not found: pass --qt=<Qt6Dir> to `xmake f` or set QT_DIR")
        local qsb = path.join(qt_dir, "bin", "qsb.exe")
        local outdir = path.join(os.projectdir(), "build", "shaders")
        os.mkdir(outdir)
        local shaders = {"glyph.vert", "glyph.frag"}
        for _, sh in ipairs(shaders) do
            local src = path.join(os.projectdir(), "resources", "shaders", sh)
            local dst = path.join(outdir, sh .. ".qsb")
            if not os.isfile(dst) or os.mtime(src) > os.mtime(dst) then
                os.execv(qsb, {"--glsl", "100 es,120,150", "--hlsl", "50", "--msl", "12", "-o", dst, src})
            end
        end
    end)

    after_build(function (target)
        import("core.project.config")
        local qt_dir = config.get("qt") or os.getenv("QT_DIR")
        if not qt_dir then return end
        local targetfile = target:targetfile()
        local windeployqt = path.join(qt_dir, "bin", "windeployqt6.exe")
        local targetdir = path.directory(targetfile)
        if not os.isfile(path.join(targetdir, "Qt6Quick.dll")) then
            os.execv(windeployqt, {
                "--qmldir", path.join(os.projectdir(), "resources", "qml"),
                "--no-translations",
                "--no-opengl-sw",
                "--release",
                targetfile
            })
        end
        local qttest_dll = path.join(qt_dir, "bin", "Qt6Test.dll")
        if os.isfile(qttest_dll) and not os.isfile(path.join(targetdir, "Qt6Test.dll")) then
            os.cp(qttest_dll, targetdir)
        end
    end)
target_end()

task("lint")
    set_menu {
        usage = "xmake lint",
        description = "Run Castor mechanical repository guardrails (tests/lint_repo.py)"
    }
    on_run(function ()
        os.execv("python", {path.join(os.projectdir(), "tests", "lint_repo.py")})
    end)
task_end()

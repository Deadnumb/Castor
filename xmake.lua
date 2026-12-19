set_project("Castor")
set_version("0.1.0")
set_languages("c++20")

add_rules("mode.release", "mode.debug")
add_rules("plugin.compile_commands.autoupdate", {outputdir = "."})
add_requires("md4c")

target("castor")
    add_rules("qt.quickapp")
    set_kind("binary")

    add_frameworks("QtCore", "QtGui", "QtNetwork", "QtQml", "QtQuick", "QtQuickControls2", "QtQuickLayouts", "QtSvg", "QtTest")
    add_packages("md4c")
    add_includedirs("src", "build/deps/libghostty-vt/include")
    add_linkdirs("build/deps/libghostty-vt/lib")
    add_links("ghostty-vt")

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
    add_files("src/platform/qt_glyph_rasterizer.h", "src/platform/qt_glyph_rasterizer.cpp")
    add_files("src/terminal/pty_process.h")
    add_files("src/terminal/glyph_rasterizer.h")
    if is_plat("windows") then
        add_files("src/platform/win_dwrite_rasterizer.h", "src/platform/win_dwrite_rasterizer.cpp")
        add_files("src/terminal/conpty_process.h", "src/terminal/conpty_process.cpp")
        add_files("resources/castor.rc")
        add_syslinks("dwmapi", "dwrite", "psapi", "user32", "gdi32", "kernel32", "ole32")
    else
        add_files("src/terminal/posix_pty_process.cpp")
        if is_plat("linux") then
            add_syslinks("util")
        end
    end
    add_files("src/terminal/terminal_buffer.h", "src/terminal/terminal_buffer.cpp")
    add_files("src/terminal/terminal_profile.h", "src/terminal/terminal_profile.cpp")
    add_files("src/terminal/terminal_sg_node.h", "src/terminal/terminal_sg_node.cpp")
    add_files("src/terminal/terminal_item.h", "src/terminal/terminal_item.cpp")
    add_files("src/agents/codex_driver.h", "src/agents/codex_driver.cpp")
    add_files("src/agents/agent_bridge.h", "src/agents/agent_bridge.cpp")
    add_files("src/testing/debug_server.h", "src/testing/debug_server.cpp")
    add_files("src/testing/self_tests.h", "src/testing/self_tests.cpp")
    add_files("src/ui/icon_provider.h", "src/ui/icon_provider.cpp")
    add_files("resources/resources.qrc")

    add_cxxflags("/utf-8", "/EHsc", "/Zc:__cplusplus", "/permissive-", {tools = "cl"})

    before_build(function (target)
        import("core.project.config")
        import("lib.detect.find_tool")

        local fetch_script = path.join(os.projectdir(), "scripts", "fetch_terminal_deps.py")
        local py = find_tool("python") or find_tool("python3")
        assert(py, "Python 3 not found on PATH; required to fetch terminal dependencies")
        os.execv(py.program, {fetch_script})

        local qt_dir = config.get("qt") or os.getenv("QT_DIR")
        assert(qt_dir and os.isdir(qt_dir), "Qt SDK not found: pass --qt=<Qt6Dir> to `xmake f` or set QT_DIR")
        local exe_ext = is_host("windows") and ".exe" or ""
        local qsb = path.join(qt_dir, "bin", "qsb" .. exe_ext)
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
        local targetdir = path.directory(targetfile)
        local proj_dir = os.projectdir()

        if is_plat("windows") then
            local windeployqt = path.join(qt_dir, "bin", "windeployqt6.exe")
            if os.isfile(windeployqt) and not os.isfile(path.join(targetdir, "Qt6Quick.dll")) then
                os.execv(windeployqt, {
                    "--qmldir", path.join(proj_dir, "resources", "qml"),
                    "--no-translations",
                    "--no-opengl-sw",
                    "--release",
                    targetfile
                })
            end
            for _, qt_dll in ipairs({"Qt6Test.dll", "Qt6Svg.dll"}) do
                local src_dll = path.join(qt_dir, "bin", qt_dll)
                local dst_dll = path.join(targetdir, qt_dll)
                if os.isfile(src_dll) and (not os.isfile(dst_dll) or os.mtime(src_dll) > os.mtime(dst_dll)) then
                    os.cp(src_dll, dst_dll)
                end
            end

            -- Copy bundled official ConPTY runtime and libghostty-vt DLL beside castor.exe.
            local runtime_bins = {
                path.join(proj_dir, "build", "deps", "conpty", "conpty.dll"),
                path.join(proj_dir, "build", "deps", "conpty", "OpenConsole.exe"),
                path.join(proj_dir, "build", "deps", "libghostty-vt", "bin", "ghostty-vt.dll"),
                path.join(proj_dir, "build", "deps", "libghostty-vt", "lib", "ghostty-vt.dll"),
            }
            for _, bin in ipairs(runtime_bins) do
                if os.isfile(bin) then
                    local dst = path.join(targetdir, path.filename(bin))
                    if not os.isfile(dst) or os.mtime(bin) > os.mtime(dst) then
                        os.cp(bin, dst)
                    end
                end
            end
        end

        -- Generate Qt QML type metadata and .qmlls.ini for IDE QML language servers.
        local exe_ext = is_host("windows") and ".exe" or ""
        local moc = path.join(qt_dir, "bin", "moc" .. exe_ext)
        local registrar = path.join(qt_dir, "bin", "qmltyperegistrar" .. exe_ext)
        if os.isfile(moc) and os.isfile(registrar) then
            local qml_build_dir = path.join(proj_dir, "build", "qml")
            local mod_dir = path.join(qml_build_dir, "Castor")
            os.mkdir(mod_dir)

            local term_hdr = path.join(proj_dir, "src", "terminal", "terminal_item.h")
            local moc_cpp = path.join(mod_dir, "moc_terminal_item.cpp")
            local moc_json = moc_cpp .. ".json"
            local qmltypes = path.join(mod_dir, "castor.qmltypes")
            local reg_cpp = path.join(mod_dir, "castor_qmltyperegistrations.cpp")

            if not os.isfile(qmltypes) or os.mtime(term_hdr) > os.mtime(qmltypes) then
                os.execv(moc, {
                    "--output-json",
                    "-I", path.join(qt_dir, "include"),
                    "-I", path.join(qt_dir, "include", "QtCore"),
                    "-I", path.join(qt_dir, "include", "QtGui"),
                    "-I", path.join(qt_dir, "include", "QtQml"),
                    "-I", path.join(qt_dir, "include", "QtQuick"),
                    "-I", path.join(proj_dir, "src"),
                    "-o", moc_cpp,
                    term_hdr
                })
                local reg_args = {
                    "--generate-qmltypes=" .. qmltypes,
                    "--import-name=Castor",
                    "--major-version=1",
                    "--minor-version=0",
                    "-o", reg_cpp
                }
                local foreign = {}
                for _, meta_name in ipairs({"qt6quick_metatypes.json", "qt6core_metatypes.json"}) do
                    local mp = path.join(qt_dir, "metatypes", meta_name)
                    if os.isfile(mp) then
                        table.insert(foreign, mp)
                    end
                end
                if #foreign > 0 then
                    table.insert(reg_args, "--foreign-types=" .. table.concat(foreign, ","))
                end
                table.insert(reg_args, moc_json)
                os.execv(registrar, reg_args)
            end

            io.writefile(path.join(mod_dir, "qmldir"),
                "module Castor\n" ..
                "typeinfo castor.qmltypes\n" ..
                "singleton Theme 1.0 ../../../resources/qml/Theme.qml\n")

            local sep = is_host("windows") and ";" or ":"
            local qt_qml = path.join(qt_dir, "qml"):gsub("\\", "/")
            local build_qml_slash = qml_build_dir:gsub("\\", "/")
            local doc_dir = path.join(qt_dir, "doc"):gsub("\\", "/")
            io.writefile(path.join(proj_dir, ".qmlls.ini"),
                "[General]\n" ..
                "buildDir=" .. build_qml_slash .. "\n" ..
                "importPaths=" .. qt_qml .. sep .. build_qml_slash .. "\n" ..
                "docDir=" .. doc_dir .. "\n" ..
                "no-cmake-calls=true\n")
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

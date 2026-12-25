set_project("Castor")
set_version("0.1.0")
set_languages("c++20")

add_rules("mode.release", "mode.debug")
add_rules("plugin.compile_commands.autoupdate", {outputdir = "."})

package("castor_libgit2")
    set_homepage("https://libgit2.org/")
    set_description("In-process C library for native Git repository operations")
    set_license("GPL-2.0-with-GCC-exception")

    add_urls("https://github.com/libgit2/libgit2.git")
    add_versions("1.9.1", "v1.9.1")

    if is_plat("windows") then
        add_syslinks("winhttp", "rpcrt4", "crypt32", "ole32", "ws2_32", "advapi32", "secur32")
    end

    on_install(function (package)
        local configs = {
            "-DBUILD_TESTS=OFF",
            "-DBUILD_CLI=OFF",
            "-DBUILD_EXAMPLES=OFF",
            "-DBUILD_FUZZERS=OFF",
            "-DBUILD_SHARED_LIBS=OFF",
            "-DUSE_BUNDLED_ZLIB=ON",
            "-DREGEX_BACKEND=builtin",
            "-DUSE_HTTP_PARSER=builtin",
            "-DUSE_SSH=OFF",
            "-DUSE_NTLMCLIENT=OFF",
            "-DUSE_GSSAPI=OFF",
            "-DUSE_ICONV=OFF",
            "-DSTATIC_CRT=OFF",
        }
        if package:is_plat("windows") then
            table.insert(configs, "-DUSE_HTTPS=WinHTTP")
        end
        import("package.tools.cmake").install(package, configs)
    end)

    on_test(function (package)
        assert(package:has_cfuncs("git_libgit2_init", {includes = "git2.h"}))
    end)
package_end()

add_requires("xmake::md4c", {alias = "md4c"})
add_requires("xmake::asio 1.36.0", {alias = "asio"})
add_requires("xmake::cli11 v2.5.0", {alias = "cli11", configs = {cmake = false}})
add_requires("xmake::spdlog v1.15.3", {alias = "spdlog", configs = {header_only = true}})
add_requires("xmake::glaze v9.1.0", {alias = "glaze", configs = {ssl = false}})
add_requires("xmake::tree-sitter", {alias = "tree-sitter"})
add_requires("xmake::sqlite3", {alias = "sqlite3"})
add_requireconfs("protobuf-cpp.abseil", {configs = {cxx_standard = "20"}})
add_requires("xmake::abseil 20260107.1", {alias = "abseil", configs = {cxx_standard = "20"}})
add_requires("xmake::protobuf-cpp 36.2", {alias = "protobuf-cpp"})
add_requires("castor_libgit2 1.9.1")

rule("castor.ghostty_vt")
    on_load(function (target)
        target:add("includedirs", "build/deps/libghostty-vt/include")
        target:add("linkdirs", "build/deps/libghostty-vt/lib")
        target:add("links", "ghostty-vt")
    end)
    before_build(function (target)
        import("lib.detect.find_tool")
        local fetch_script = path.join(os.projectdir(), "scripts", "fetch_terminal_deps.py")
        local py = find_tool("python") or find_tool("python3")
        assert(py, "Python 3 not found on PATH; required to fetch terminal dependencies")
        os.execv(py.program, {fetch_script})
    end)
    after_build(function (target)
        if target:is_plat("windows") then
            local targetdir = path.directory(target:targetfile())
            local proj_dir = os.projectdir()
            local bins = {
                path.join(proj_dir, "build", "deps", "libghostty-vt", "bin", "ghostty-vt.dll"),
                path.join(proj_dir, "build", "deps", "libghostty-vt", "lib", "ghostty-vt.dll"),
            }
            for _, bin in ipairs(bins) do
                if os.isfile(bin) then
                    local dst = path.join(targetdir, path.filename(bin))
                    if not os.isfile(dst) or os.mtime(bin) > os.mtime(dst) then
                        os.cp(bin, dst)
                    end
                end
            end
        end
    end)
rule_end()

rule("castor.qml_material")
    on_load(function (target)
        local install_dir = path.join(os.projectdir(), "build", "deps", "qml_material", "install")
        target:add("includedirs", path.join(install_dir, "include"))
        target:add("linkdirs", path.join(install_dir, "lib"))
        target:add("links", "qml_materialplugin", "qml_material_layoutsplugin", "qml_material", "qml_material_layouts", "material_color")
        target:add("defines", "QML_MATERIAL_STATIC_DEFINE")
    end)
    before_build(function (target)
        import("lib.detect.find_tool")
        local fetch_script = path.join(os.projectdir(), "scripts", "fetch_qml_material.py")
        local py = find_tool("python") or find_tool("python3")
        assert(py, "Python 3 not found on PATH; required to fetch QmlMaterial")
        os.execv(py.program, {fetch_script})
    end)
    before_link(function (target)
        if target:is_plat("windows") then
            local init_dir = path.join(os.projectdir(), "build", "deps", "qml_material", "install", "init")
            for _, obj in ipairs(os.files(path.join(init_dir, "*.obj"))) do
                target:add("ldflags", obj, {force = true})
            end
        end
    end)
rule_end()

-- Statically compiled built-in tree-sitter grammar parsers (pure C).
target("castor_ts_grammars")
    set_kind("static")
    set_languages("c11")
    set_policy("build.fence", true)
    add_includedirs("build/g", {public = true})
    add_cflags("/utf-8", "/W0", {tools = "cl"})
    add_files(
        "build/g/c_p.c",
        "build/g/cpp_p.c", "build/g/cpp_s.c",
        "build/g/py_p.c", "build/g/py_s.c",
        "build/g/js_p.c", "build/g/js_s.c",
        "build/g/ts_p.c", "build/g/ts_s.c",
        "build/g/tsx_p.c", "build/g/tsx_s.c",
        "build/g/rs_p.c", "build/g/rs_s.c",
        "build/g/go_p.c",
        "build/g/jsn_p.c",
        "build/g/sh_p.c", "build/g/sh_s.c",
        "build/g/yml_p.c", "build/g/yml_s.c",
        "build/g/css_p.c", "build/g/css_s.c",
        "build/g/tml_p.c", "build/g/tml_s.c",
        {rootdir = "build/g"}
    )
    before_build(function (target)
        import("lib.detect.find_tool")
        local fetch_script = path.join(os.projectdir(), "scripts", "fetch_grammars.py")
        local py = find_tool("python") or find_tool("python3")
        assert(py, "Python 3 not found on PATH; required to fetch tree-sitter grammars")
        os.execv(py.program, {fetch_script})
    end)
target_end()

-- Generated C++ Protobuf control-plane contracts (lite runtime with arena support).
target("castor_contracts")
    set_kind("static")
    add_packages("protobuf-cpp", "abseil", {public = true})
    add_includedirs("gen/cpp", {public = true})
    add_cxxflags("/utf-8", "/EHsc", "/Zc:__cplusplus", "/permissive-", {tools = "cl"})
    add_files("gen/cpp/castor/v1/*.pb.cc")
    on_config(function (target)
        local pkg = target:pkg("protobuf-cpp")
        if pkg then
            if target:is_plat("windows") then
                pkg:set("links", {"libprotobuf-lite", "libutf8_validity"})
            else
                pkg:set("links", {"protobuf-lite", "utf8_validity"})
            end
        end
    end)
target_end()

-- Isolated zero-Qt Glaze JSON codec library.
-- Only this target enables MSVC /Zc:preprocessor and includes <glaze/glaze.hpp>,
-- keeping Win32 SDK and Qt MOC compilation units completely free of it.
target("castor_json")
    set_kind("static")
    set_languages("c++23")
    add_packages("glaze", "spdlog")
    add_includedirs("src", {public = true})
    add_cxxflags("/utf-8", "/EHsc", "/Zc:__cplusplus", "/Zc:preprocessor", "/permissive-", {tools = "cl"})
    add_files(
        "src/core/json/json_value.cpp",
        "src/core/json/storage_codec.cpp",
        "src/core/json/markdown_style_codec.cpp",
        "src/core/json/session_domain_codec.cpp",
        "src/core/json/runtime_codec.cpp",
        "src/core/json/agent_wire.cpp",
        "src/runtime/drivers/codex_protocol.cpp"
    )
target_end()

-- Lazy CEF browser worker targets (castor_browser_contracts, castor_browser_core,
-- castor_browser_tests, and Windows castor_cef_wrapper / castor-browser-worker).
includes("src/browser/xmake.lua")

-- Standalone workspace text/file search and sliced large-file reader targets.
includes("src/core/text/search_xmake.lua")

-- Cross-agent session handoff and context compaction engine targets.
includes("src/runtime/orchestration/handoff_xmake.lua")

-- Core static library shared by runtime, CLI, tests, and desktop app.
target("castor_core")
    set_kind("static")
    add_deps("castor_ts_grammars", "castor_contracts", "castor_json", {public = true})
    add_packages("asio", "cli11", "spdlog", "tree-sitter", "sqlite3", "castor_libgit2", {public = true})
    add_includedirs("src", {public = true})
    add_defines("ASIO_STANDALONE", "ASIO_NO_DEPRECATED", {public = true})
    add_cxxflags("/utf-8", "/EHsc", "/Zc:__cplusplus", "/permissive-", {tools = "cl"})

    add_files(
        "src/core/contracts/proto_wire.cpp",
        "src/core/protocol/protocol_v2.cpp",
        "src/core/storage/async_writer.cpp",
        "src/core/storage/runtime_store.cpp",
        "src/core/storage/session_db.cpp",
        "src/core/git/libgit2_service.cpp",
        "src/core/git/git_graph_layout.cpp",
        "src/core/text/treesitter_highlighter.cpp",
        "src/core/text/transcript_selection.cpp",
        "src/platform/ipc/win_named_pipe.cpp",
        "src/platform/ipc/win_pipe_client.cpp",
        "src/platform/process/win_job_object.cpp",
        "src/platform/pty/win_conpty_raw.cpp",
        "src/runtime/scheduler.cpp",
        "src/runtime/session_registry.cpp",
        "src/runtime/session_terminal_stream.cpp",
        "src/runtime/agent_session_pool.cpp",
        "src/runtime/builtin_rpc.cpp",
        "src/runtime/terminal_rpc.cpp",
        "src/runtime/ipc_server.cpp",
        "src/runtime/drivers/codex_driver.cpp",
        "src/runtime/drivers/claude_protocol.cpp",
        "src/runtime/drivers/claude_driver.cpp",
        "src/runtime/drivers/acp_driver.cpp",
        "src/runtime/drivers/session_scanner.cpp",
        "src/runtime/orchestration/child_worker_registry.cpp",
        "src/runtime/orchestration/orchestrator.cpp",
        "src/runtime/orchestration/orchestrator_rpc.cpp"
    )

    if is_plat("windows") then
        add_files("src/platform/fs/win_atomic_file.cpp")
        add_files("src/platform/fs/win_platform_paths.cpp")
        add_files("src/platform/fs/win_mmap_file.cpp")
        add_files("src/platform/fs/win_dir_watcher.cpp")
        add_files("src/platform/process/win_child_process.cpp")
        add_files("src/platform/process/win_process_info.cpp")
        add_files("src/platform/process/win_scoped_worker.cpp")
        add_defines("_WIN32_WINNT=0x0A00", {public = true})
        add_syslinks("bcrypt", "ws2_32", "mswsock", "advapi32", "kernel32", {public = true})
    else
        add_files("src/platform/fs/posix_atomic_file.cpp")
        add_files("src/platform/fs/posix_platform_paths.cpp")
        add_files("src/platform/fs/posix_mmap_file.cpp")
        add_files("src/platform/fs/posix_dir_watcher.cpp")
        add_files("src/platform/process/posix_child_process.cpp")
        add_files("src/platform/process/posix_process_info.cpp")
        add_files("src/platform/process/posix_scoped_worker.cpp")
    end
target_end()

-- Headless runtime daemon (castor-runtime).
target("castor-runtime")
    set_kind("binary")
    add_deps("castor_core")
    add_cxxflags("/utf-8", "/EHsc", "/Zc:__cplusplus", "/permissive-", {tools = "cl"})
    add_files("src/runtime/main.cpp")
target_end()

-- Native CLI client for orchestration and runtime control (castor-cli).
target("castor-cli")
    set_kind("binary")
    add_deps("castor_core")
    add_cxxflags("/utf-8", "/EHsc", "/Zc:__cplusplus", "/permissive-", {tools = "cl"})
    add_files("src/cli/main.cpp")
target_end()

-- C++20 headless unit test binary.
target("castor_tests")
    set_kind("binary")
    set_default(false)
    add_deps("castor_core")
    add_cxxflags("/utf-8", "/EHsc", "/Zc:__cplusplus", "/permissive-", {tools = "cl"})
    add_files(
        "tests/cpp/main_tests.cpp",
        "tests/cpp/test_contracts_arena.cpp",
        "tests/cpp/test_codex_driver.cpp",
        "tests/cpp/test_claude_driver.cpp",
        "tests/cpp/test_runtime_core.cpp",
        "tests/cpp/test_orchestration.cpp",
        "tests/cpp/test_viewer_treesitter.cpp",
        "tests/cpp/test_glaze_storage.cpp",
        "tests/cpp/test_git_graph.cpp",
        "tests/cpp/test_transcript_selection.cpp",
        "tests/cpp/test_session_db.cpp",
        "tests/cpp/test_acp_and_scanner.cpp"
    )
target_end()

-- Native memory/FPS/throughput local benchmark harness.
target("castor_bench")
    add_rules("qt.console", "castor.ghostty_vt")
    set_kind("binary")
    set_default(false)
    add_deps("castor_core")
    add_frameworks("QtCore", "QtGui")
    add_includedirs("src")
    add_cxxflags("/utf-8", "/EHsc", "/Zc:__cplusplus", "/permissive-", {tools = "cl"})
    add_files("tests/bench/castor_bench.cpp", "tests/bench/serialization_bench.cpp")
    add_files("src/app/terminal/glyph_rasterizer.h")
    add_files("src/app/terminal/shared_glyph_atlas.h", "src/app/terminal/shared_glyph_atlas.cpp")
    add_files("src/app/terminal/terminal_buffer.h", "src/app/terminal/terminal_buffer.cpp")
    add_files("src/platform/desktop/qt_glyph_rasterizer.h", "src/platform/desktop/qt_glyph_rasterizer.cpp")
    if is_plat("windows") then
        add_files("src/platform/desktop/win_dwrite_rasterizer.h", "src/platform/desktop/win_dwrite_rasterizer.cpp")
        add_syslinks("dwrite", "psapi", "user32", "gdi32", "kernel32")
    end
    after_build(function (target)
        import("core.project.config")
        if is_plat("windows") then
            local targetdir = path.directory(target:targetfile())
            local qt_dir = config.get("qt") or os.getenv("QT_DIR")
            if qt_dir then
                local offscreen = path.join(qt_dir, "plugins", "platforms", "qoffscreen.dll")
                if os.isfile(offscreen) then
                    local dst_dir = path.join(targetdir, "platforms")
                    os.mkdir(dst_dir)
                    local dst = path.join(dst_dir, "qoffscreen.dll")
                    if not os.isfile(dst) or os.mtime(offscreen) > os.mtime(dst) then
                        os.cp(offscreen, dst)
                    end
                end
            end
        end
    end)
target_end()

-- Qt 6 Quick native desktop shell (sole target allowed to link Qt 6 LGPLv3 modules).
target("castor")
    add_rules("qt.quickapp", "castor.ghostty_vt", "castor.qml_material")
    set_kind("binary")

    add_deps("castor_core", "castor_browser_core")
    add_frameworks("QtCore", "QtGui", "QtNetwork", "QtQml", "QtQmlModels", "QtQuick", "QtQuickControls2", "QtQuickLayouts", "QtQuickShapes", "QtSvg", "QtTest")
    add_packages("md4c")
    add_includedirs("src")

    add_files("src/app/main.cpp")
    add_files("src/app/app_bootstrap.h", "src/app/app_bootstrap.cpp")
    add_files("src/app/bridge/agent_bridge.h", "src/app/bridge/agent_bridge.cpp", "src/app/bridge/agent_bridge_sessions.cpp")
    add_files("src/app/bridge/agent_cli_registry.h", "src/app/bridge/agent_cli_registry.cpp")
    add_files("src/app/bridge/agent_discovery.h", "src/app/bridge/agent_discovery.cpp")
    add_files("src/app/bridge/chat_message_model.h", "src/app/bridge/chat_message_model.cpp", "src/app/bridge/chat_message_export.cpp")
    add_files("src/app/bridge/desktop_session_adapter.h", "src/app/bridge/desktop_session_adapter.cpp", "src/app/bridge/desktop_session_drivers.cpp")
    add_files("src/app/bridge/git_graph_model.h", "src/app/bridge/git_graph_model.cpp")
    add_files("src/app/browser/browser_worker_client.h", "src/app/browser/browser_worker_client.cpp")
    add_files("src/app/browser/browser_surface_item.h", "src/app/browser/browser_surface_item.cpp")
    add_files("src/app/ui/icon_provider.h", "src/app/ui/icon_provider.cpp")
    add_files("src/app/ui/markdown_rich_decor.h", "src/app/ui/markdown_rich_decor.cpp")
    add_files("src/app/ui/transcript_selection_area.h", "src/app/ui/transcript_unit.cpp", "src/app/ui/transcript_selection_area.cpp", "src/app/ui/transcript_selection_export.cpp")
    add_files("src/app/terminal/glyph_rasterizer.h")
    add_files("src/app/terminal/shared_glyph_atlas.h", "src/app/terminal/shared_glyph_atlas.cpp")
    add_files("src/app/terminal/terminal_buffer.h", "src/app/terminal/terminal_buffer.cpp")
    add_files("src/app/terminal/terminal_profile.h", "src/app/terminal/terminal_profile.cpp")
    add_files("src/app/terminal/terminal_sg_node.h", "src/app/terminal/terminal_sg_node.cpp")
    add_files("src/app/terminal/terminal_item.h", "src/app/terminal/terminal_item.cpp")
    add_files("src/app/terminal/runtime_terminal_transport.h", "src/app/terminal/runtime_terminal_transport.cpp")
    add_files("src/app/viewer/code_document_model.h", "src/app/viewer/code_document_model.cpp")
    add_files("src/core/text/syntax_html.h", "src/core/text/syntax_html.cpp")
    add_files("src/core/text/markdown_style.h", "src/core/text/markdown_style.cpp")
    add_files("src/core/text/markdown_helpers.h", "src/core/text/markdown_helpers.cpp")
    add_files("src/core/text/markdown_renderer.h", "src/core/text/markdown_renderer.cpp")
    add_files("src/core/text/markdown_display_units.h", "src/core/text/markdown_display_units.cpp")
    add_files("src/core/git/git_client.h", "src/core/git/git_client.cpp")
    add_files("src/core/storage/project_store.h", "src/core/storage/project_store.cpp")
    add_files("src/core/storage/session_store.h", "src/core/storage/session_store.cpp")
    add_files("src/core/storage/storage_qt_codec.h", "src/core/storage/storage_qt_codec.cpp")
    add_files("src/core/storage/workspace_layout.h", "src/core/storage/workspace_layout.cpp", "src/core/storage/workspace_layout_sync.cpp")
    add_files("src/platform/pty/pty_process.h")
    add_files("src/platform/desktop/platform_ui.h")
    add_files("src/platform/desktop/window_backdrop.h")
    add_files("src/platform/desktop/system_tray.h")
    add_files("src/platform/desktop/window_host.h", "src/platform/desktop/window_host.cpp")
    add_files("src/platform/desktop/qt_glyph_rasterizer.h", "src/platform/desktop/qt_glyph_rasterizer.cpp")
    if is_plat("windows") then
        add_files("src/platform/desktop/win_platform_ui.cpp")
        add_files("src/platform/desktop/win_backdrop.cpp")
        add_files("src/platform/desktop/win_system_tray.cpp")
        add_files("src/platform/desktop/win_window_host.cpp")
        add_files("src/platform/desktop/win_dwrite_rasterizer.h", "src/platform/desktop/win_dwrite_rasterizer.cpp")
        add_files("src/platform/pty/conpty_process.h", "src/platform/pty/conpty_process.cpp")
        add_files("resources/castor.rc")
        add_syslinks("comctl32", "dwmapi", "dwrite", "psapi", "user32", "gdi32", "kernel32", "ole32", "shell32")
    else
        add_files("src/platform/desktop/posix_desktop_stub.cpp")
        add_files("src/platform/pty/posix_pty_process.cpp")
        if is_plat("linux") then
            add_syslinks("util")
        end
    end
    add_files("src/testing/debug_server.h", "src/testing/debug_server.cpp")
    add_files("src/testing/self_tests.h", "src/testing/self_tests.cpp")
    add_files("resources/resources.qrc")

    add_cxxflags("/utf-8", "/EHsc", "/Zc:__cplusplus", "/permissive-", {tools = "cl"})

    before_build(function (target)
        import("core.project.config")

        local qt_dir = config.get("qt") or os.getenv("QT_DIR")
        assert(qt_dir and os.isdir(qt_dir), "Qt SDK not found: pass --qt=<Qt6Dir> to `xmake f` or set QT_DIR")
        local exe_ext = is_host("windows") and ".exe" or ""
        local qsb = path.join(qt_dir, "bin", "qsb" .. exe_ext)
        local outdir = path.join(os.projectdir(), "build", "shaders")
        os.mkdir(outdir)
        local shaders = {"glyph.vert", "glyph.frag", "ring_spinner.frag", "context_ring.frag", "effort_slider.frag", "text_shimmer.frag", "theme_reveal.frag"}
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
            local effects_deployed = os.isdir(path.join(targetdir, "qml", "QtQuick", "Effects"))
            if os.isfile(windeployqt) and (not os.isfile(path.join(targetdir, "Qt6Quick.dll")) or not effects_deployed) then
                os.execv(windeployqt, {
                    "--qmldir", path.join(proj_dir, "resources", "qml"),
                    "--no-translations",
                    "--no-opengl-sw",
                    "--release",
                    targetfile
                })
            end
            for _, qt_dll in ipairs({"Qt6Test.dll", "Qt6Svg.dll", "Qt6QuickShapes.dll", "Qt6QmlModels.dll"}) do
                local src_dll = path.join(qt_dir, "bin", qt_dll)
                local dst_dll = path.join(targetdir, qt_dll)
                if os.isfile(src_dll) and (not os.isfile(dst_dll) or os.mtime(src_dll) > os.mtime(dst_dll)) then
                    os.cp(src_dll, dst_dll)
                end
            end
            local shapes_src = path.join(qt_dir, "qml", "QtQuick", "Shapes")
            local shapes_dst = path.join(targetdir, "qml", "QtQuick", "Shapes")
            if os.isdir(shapes_src) and not os.isfile(path.join(shapes_dst, "qmldir")) then
                os.mkdir(shapes_dst)
                for _, sf in ipairs({"qmldir", "plugins.qmltypes", "qmlshapesplugin.dll"}) do
                    local sp = path.join(shapes_src, sf)
                    if os.isfile(sp) then os.cp(sp, path.join(shapes_dst, sf)) end
                end
            end

            -- Copy bundled official ConPTY runtime beside castor.exe.
            local runtime_bins = {
                path.join(proj_dir, "build", "deps", "conpty", "conpty.dll"),
                path.join(proj_dir, "build", "deps", "conpty", "OpenConsole.exe"),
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

            local qml_hdrs = {
                {
                    hdr = path.join(proj_dir, "src", "app", "terminal", "terminal_item.h"),
                    moc_cpp = path.join(mod_dir, "moc_terminal_item.cpp"),
                },
                {
                    hdr = path.join(proj_dir, "src", "app", "browser", "browser_surface_item.h"),
                    moc_cpp = path.join(mod_dir, "moc_browser_surface_item.cpp"),
                },
                {
                    hdr = path.join(proj_dir, "src", "app", "ui", "transcript_selection_area.h"),
                    moc_cpp = path.join(mod_dir, "moc_transcript_selection_area.cpp"),
                },
                {
                    hdr = path.join(proj_dir, "src", "app", "ui", "markdown_rich_decor.h"),
                    moc_cpp = path.join(mod_dir, "moc_markdown_rich_decor.cpp"),
                },
            }
            local qmltypes = path.join(mod_dir, "castor.qmltypes")
            local reg_cpp = path.join(mod_dir, "castor_qmltyperegistrations.cpp")
            local qmltypes_mtime = os.isfile(qmltypes) and os.mtime(qmltypes) or 0
            local needs_regen = not os.isfile(qmltypes)
            for _, item in ipairs(qml_hdrs) do
                if os.mtime(item.hdr) > qmltypes_mtime then
                    needs_regen = true
                end
            end

            if needs_regen then
                local moc_jsons = {}
                for _, item in ipairs(qml_hdrs) do
                    os.execv(moc, {
                        "--output-json",
                        "-I", path.join(qt_dir, "include"),
                        "-I", path.join(qt_dir, "include", "QtCore"),
                        "-I", path.join(qt_dir, "include", "QtGui"),
                        "-I", path.join(qt_dir, "include", "QtQml"),
                        "-I", path.join(qt_dir, "include", "QtQuick"),
                        "-I", path.join(proj_dir, "src"),
                        "-o", item.moc_cpp,
                        item.hdr
                    })
                    table.insert(moc_jsons, item.moc_cpp .. ".json")
                end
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
                for _, mj in ipairs(moc_jsons) do
                    table.insert(reg_args, mj)
                end
                os.execv(registrar, reg_args)
            end

            io.writefile(path.join(mod_dir, "qmldir"),
                "module Castor\n" ..
                "typeinfo castor.qmltypes\n" ..
                "singleton Theme 1.0 ../../../resources/qml/Theme.qml\n")

            local sep = is_host("windows") and ";" or ":"
            local qt_qml = path.join(qt_dir, "qml"):gsub("\\", "/")
            local build_qml_slash = qml_build_dir:gsub("\\", "/")
            local qm_qml_slash = path.join(proj_dir, "build", "deps", "qml_material", "install", "qml"):gsub("\\", "/")
            local doc_dir = path.join(qt_dir, "doc"):gsub("\\", "/")
            io.writefile(path.join(proj_dir, ".qmlls.ini"),
                "[General]\n" ..
                "buildDir=" .. build_qml_slash .. "\n" ..
                "importPaths=" .. qt_qml .. sep .. build_qml_slash .. sep .. qm_qml_slash .. "\n" ..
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

task("bench")
    set_menu {
        usage = "xmake bench",
        description = "Build and run Castor native local performance benchmark harness"
    }
    on_run(function ()
        os.execv("xmake", {"build", "-j", "4", "castor_bench"})
        os.execv("xmake", {"run", "castor_bench"})
    end)
task_end()

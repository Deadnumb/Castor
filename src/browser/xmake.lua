-- Build fragment of the lazy CEF browser worker. The root xmake.lua activates it with
-- includes("src/browser/xmake.lua") after castor_contracts and castor_json are defined, because
-- the portable core builds on both. Nothing else in the root file needs to change.

local fragment_dir = os.scriptdir()
local repo_root = path.absolute("..", path.directory(fragment_dir))
local cef_sdk = path.join(repo_root, "build", "deps", "cef", "sdk")

local cef_fetch_script = path.join(repo_root, "scripts", "fetch_cef.py")

-- Generated Protobuf messages of the browser control-plane contract (lite runtime, arenas).
target("castor_browser_contracts")
    set_kind("static")
    add_deps("castor_contracts", {public = true})
    add_cxxflags("/utf-8", "/EHsc", "/Zc:__cplusplus", "/permissive-", {tools = "cl"})
    add_files(path.join(repo_root, "gen", "cpp", "castor", "browser", "v1", "*.pb.cc"))
target_end()

-- Portable worker core: lifecycle, tab registry, frame handoff queue, wire codec, controller,
-- and control-channel server. It links neither the browser engine nor OS libraries, so its unit
-- tests run on any platform; main.cpp and worker_app.cpp bind the core to the platform and
-- belong to the worker executable alone.
target("castor_browser_core")
    set_kind("static")
    set_languages("c++20")
    add_deps("castor_browser_contracts", "castor_json", {public = true})
    add_packages("asio", "spdlog", "cli11", {public = true})
    add_includedirs(path.directory(fragment_dir), {public = true})
    add_defines("ASIO_STANDALONE", "ASIO_NO_DEPRECATED", {public = true})
    add_cxxflags("/utf-8", "/EHsc", "/Zc:__cplusplus", "/permissive-", {tools = "cl"})
    add_files(path.join(fragment_dir, "*.cpp"))
    remove_files(path.join(fragment_dir, "main.cpp"), path.join(fragment_dir, "worker_app.cpp"))
    add_files(path.join(repo_root, "src", "platform", "browser", "frame_surface.cpp"))
    if is_plat("windows") then
        -- The DevTools endpoint probe opens a loopback socket.
        add_syslinks("ws2_32", "mswsock", {public = true})
    end
target_end()

target("castor_browser_tests")
    set_kind("binary")
    set_default(false)
    add_deps("castor_browser_core")
    add_cxxflags("/utf-8", "/EHsc", "/Zc:__cplusplus", "/permissive-", {tools = "cl"})
    add_files(path.join(repo_root, "tests", "cpp", "test_browser_worker.cpp"))
target_end()

if is_plat("windows") then

    -- libcef_dll_wrapper compiled from the sources of the pinned CEF SDK with the macros and
    -- flags of the upstream CMake build (cmake/cef_variables.cmake).
    target("castor_cef_wrapper")
        set_kind("static")
        set_languages("c++20")
        before_build(function (target)
            import("lib.detect.find_tool")
            local py = find_tool("python") or find_tool("python3")
            assert(py, "Python 3 not found on PATH; required to fetch the CEF binary distribution")
            os.execv(py.program, {cef_fetch_script})
        end)
        add_includedirs(cef_sdk, {public = true})
        add_defines("USING_CEF_SHARED", "WRAPPING_CEF_SHARED")
        add_defines("WIN32", "_WIN32", "_WINDOWS", "UNICODE", "_UNICODE")
        add_defines("WINVER=0x0A00", "_WIN32_WINNT=0x0A00", "NTDDI_VERSION=NTDDI_WIN10_FE")
        add_defines("NOMINMAX", "WIN32_LEAN_AND_MEAN", "_HAS_EXCEPTIONS=0")
        add_cxxflags("/MP", "/Gy", "/GF", "/GR-", "/utf-8", "/W0", {tools = "cl"})
        add_linkdirs(path.join(cef_sdk, "Release"), {public = true})
        add_links("libcef", {public = true})
        for _, subdir in ipairs({"", "base", "cpptoc", "cpptoc/test", "cpptoc/views", "ctocpp", "ctocpp/test", "ctocpp/views", "wrapper"}) do
            add_files(path.join(cef_sdk, "libcef_dll", subdir, "*.cc"))
        end
    target_end()

    -- Headless off-screen browser worker process (castor-browser-worker.exe).
    target("castor-browser-worker")
        set_kind("binary")
        set_default(false)
        set_languages("c++20")
        add_deps("castor_browser_core", "castor_cef_wrapper")
        add_defines("UNICODE", "_UNICODE", "_WIN32_WINNT=0x0A00")
        add_cxxflags("/utf-8", "/EHsc", "/Zc:__cplusplus", "/permissive-", {tools = "cl"})
        add_ldflags("/STACK:0x800000")
        add_files(path.join(fragment_dir, "main.cpp"), path.join(fragment_dir, "worker_app.cpp"))
        -- Engine host, input forwarding, and the D3D11 shared-texture bridge.
        add_files(path.join(repo_root, "src", "platform", "browser", "win_cef_host.cpp"))
        add_files(path.join(repo_root, "src", "platform", "browser", "win_cef_tab_client.cpp"))
        add_files(path.join(repo_root, "src", "platform", "browser", "win_cef_input.cpp"))
        add_files(path.join(repo_root, "src", "platform", "browser", "win_shared_texture_bridge.cpp"))
        add_files(path.join(repo_root, "src", "platform", "browser", "win_parent_process.cpp"))
        add_files(path.join(repo_root, "src", "platform", "browser", "win_instance_directory.cpp"))
        add_files(path.join(repo_root, "src", "platform", "browser", "win_child_processes.cpp"))
        -- Platform pieces the worker reuses instead of linking the whole castor_core.
        add_files(path.join(repo_root, "src", "platform", "ipc", "win_named_pipe.cpp"))
        add_files(path.join(repo_root, "src", "platform", "fs", "win_platform_paths.cpp"))
        add_files(path.join(repo_root, "src", "platform", "fs", "win_atomic_file.cpp"))
        add_files(path.join(repo_root, "src", "platform", "process", "win_process_info.cpp"))
        add_syslinks("d3d11", "dxgi", "bcrypt", "ws2_32", "mswsock", "advapi32", "ole32")
        after_build(function (target)
            -- The engine loads its runtime from the directory of the executable.
            local targetdir = path.directory(target:targetfile())
            local function deploy(src)
                if not os.isfile(src) then
                    return
                end
                local dst = path.join(targetdir, path.filename(src))
                if not os.isfile(dst) or os.mtime(src) > os.mtime(dst) then
                    os.cp(src, dst)
                end
            end
            local runtime_files = {
                "libcef.dll", "chrome_elf.dll", "d3dcompiler_47.dll", "dxcompiler.dll",
                "v8_context_snapshot.bin", "vk_swiftshader.dll", "vk_swiftshader_icd.json",
                "vulkan-1.dll",
            }
            for _, name in ipairs(runtime_files) do
                deploy(path.join(cef_sdk, "Release", name))
            end
            local resource_files = {
                "icudtl.dat", "chrome_100_percent.pak", "chrome_200_percent.pak", "resources.pak",
            }
            for _, name in ipairs(resource_files) do
                deploy(path.join(cef_sdk, "Resources", name))
            end
            local locales_src = path.join(cef_sdk, "Resources", "locales")
            local locales_dst = path.join(targetdir, "locales")
            local marker = path.join(locales_src, "en-US.pak")
            if os.isfile(marker) and
                (not os.isfile(path.join(locales_dst, "en-US.pak")) or
                 os.mtime(marker) > os.mtime(path.join(locales_dst, "en-US.pak"))) then
                os.cp(locales_src, targetdir)
            end
        end)
    target_end()

end

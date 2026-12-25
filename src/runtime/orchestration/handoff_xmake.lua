-- Build fragment of the cross-agent session handoff engine. The root xmake.lua activates it with
-- includes("src/runtime/orchestration/handoff_xmake.lua") once castor_json is defined, because the
-- engine builds on the JSON value type. Nothing else in the root file needs to change.

local fragment_dir = os.scriptdir()
local repo_root = path.absolute(path.join("..", "..", ".."), fragment_dir)
local msvc_flags = {"/utf-8", "/EHsc", "/Zc:__cplusplus", "/permissive-"}

-- Pure C++20 library: ledger ingestion, budgeted compaction, and prompt rendering.
target("castor_handoff")
    set_kind("static")
    set_languages("c++20")
    -- Highest practical warning level; package headers stay outside it.
    set_warnings("all", "extra")
    set_policy("package.include_external_headers", true)
    add_deps("castor_json", {public = true})
    add_packages("spdlog", {public = true})
    add_includedirs(path.join(repo_root, "src"), {public = true})
    add_cxxflags(msvc_flags, {tools = "cl"})
    add_files(path.join(fragment_dir, "session_handoff.cpp"))
target_end()

-- Engine unit tests together with the RPC reply path of the pipe client they cover.
target("castor_handoff_tests")
    set_kind("binary")
    set_default(false)
    set_languages("c++20")
    set_warnings("all", "extra")
    set_policy("package.include_external_headers", true)
    add_deps("castor_handoff")
    add_packages("asio", "spdlog")
    add_defines("ASIO_STANDALONE", "ASIO_NO_DEPRECATED")
    add_cxxflags(msvc_flags, {tools = "cl"})
    add_files(path.join(repo_root, "tests", "cpp", "test_session_handoff.cpp"))
    -- The reply-path test drives the real pipe client. These are the platform and protocol
    -- pieces it links, instead of the whole castor_core dependency set.
    add_files(path.join(repo_root, "src", "platform", "ipc", "win_pipe_client.cpp"))
    add_files(path.join(repo_root, "src", "core", "protocol", "protocol_v2.cpp"))
    add_files(path.join(repo_root, "src", "core", "storage", "runtime_store.cpp"))
    add_files(path.join(repo_root, "src", "core", "storage", "async_writer.cpp"))
    if is_plat("windows") then
        add_defines("_WIN32_WINNT=0x0A00")
        add_files(path.join(repo_root, "src", "platform", "fs", "win_atomic_file.cpp"))
        add_files(path.join(repo_root, "src", "platform", "fs", "win_platform_paths.cpp"))
        add_files(path.join(repo_root, "src", "platform", "process", "win_process_info.cpp"))
        add_syslinks("bcrypt", "advapi32")
    else
        add_files(path.join(repo_root, "src", "platform", "fs", "posix_atomic_file.cpp"))
        add_files(path.join(repo_root, "src", "platform", "fs", "posix_platform_paths.cpp"))
        add_files(path.join(repo_root, "src", "platform", "process", "posix_process_info.cpp"))
    end
target_end()

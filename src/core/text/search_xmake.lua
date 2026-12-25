-- Build fragment of the workspace search engine: the swappable compute pool, the parallel text
-- and file search, and the sliced large-file reader.
-- The root xmake.lua activates it with includes("src/core/text/search_xmake.lua"). The including
-- project supplies the language level, the build modes, and the glaze package requirement
-- (add_requires with the alias "glaze"), which the Castor root xmake.lua declares.

local fragment_dir = os.scriptdir()
local repo_root = path.normalize(path.join(fragment_dir, "..", "..", ".."))

local function source(...)
    return path.join(repo_root, ...)
end

-- Static library without a dependency on any other Castor target. It compiles the JSON codec and
-- the platform file reader it needs straight from the tree, so it links as a standalone consumer.
-- Static archive resolution keeps it safe to link next to castor_core, which holds the same objects.
target("castor_search")
    set_kind("static")
    -- json_value.cpp includes glaze, which requires C++23 and the standard conforming preprocessor.
    set_languages("c++23")
    add_packages("glaze")
    add_includedirs(source("src"), {public = true})
    add_cxxflags("/utf-8", "/EHsc", "/Zc:__cplusplus", "/Zc:preprocessor", "/permissive-", {tools = "cl"})
    add_files(source("src/core/text/compute_pool.cpp"))
    add_files(source("src/core/text/workspace_search.cpp"))
    add_files(source("src/core/text/file_slice_reader.cpp"))
    add_files(source("src/core/json/json_value.cpp"))
    if is_plat("windows") then
        add_files(source("src/platform/fs/win_mmap_file.cpp"))
    else
        add_files(source("src/platform/fs/posix_mmap_file.cpp"))
    end
target_end()

-- Standalone headless unit test binary of the search engine.
target("castor_search_tests")
    set_kind("binary")
    set_default(false)
    set_languages("c++20")
    add_deps("castor_search")
    add_cxxflags("/utf-8", "/EHsc", "/Zc:__cplusplus", "/permissive-", {tools = "cl"})
    add_files(source("tests/cpp/test_workspace_search.cpp"))
target_end()

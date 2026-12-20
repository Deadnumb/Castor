#include "core/git/git_graph_layout.h"
#include "platform/win_utf8.h"

#include <git2.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

using castor::core::git_graph::GitGraphCommitInput;
using castor::core::git_graph::GitGraphRow;
using castor::core::git_graph::GitRefLabel;
using castor::core::git_graph::computeGraphLayout;
using castor::core::git_graph::formatRelativeDate;

#define GG_CHECK(cond)                                                         \
    do {                                                                       \
        if (!(cond)) {                                                         \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            return false;                                                      \
        }                                                                      \
    } while (0)

int countSegmentsByKind(const GitGraphRow &row, const char *kind)
{
    int count = 0;
    for (const auto &seg : row.segments) {
        if (seg.kind == kind) ++count;
    }
    return count;
}

bool checkSegmentsInBounds(const std::vector<GitGraphRow> &rows, int maxColumns)
{
    for (const auto &row : rows) {
        if (row.column < 0 || row.column >= maxColumns) return false;
        for (const auto &seg : row.segments) {
            if (seg.fromCol < 0 || seg.fromCol >= maxColumns) return false;
            if (seg.toCol < 0 || seg.toCol >= maxColumns) return false;
        }
    }
    return true;
}

bool testEmptyAndRelativeDate()
{
    const auto empty = computeGraphLayout({});
    GG_CHECK(empty.rows.empty());
    GG_CHECK(empty.maxColumns == 0);

    const std::int64_t now = 1'700'000'000;
    GG_CHECK(formatRelativeDate(now - 10, now) == "just now");
    GG_CHECK(formatRelativeDate(now - 300, now) == "5m ago");
    GG_CHECK(formatRelativeDate(now - 7200, now) == "2h ago");
    GG_CHECK(formatRelativeDate(now - 86400 * 3, now) == "3d ago");
    GG_CHECK(formatRelativeDate(now - 86400 * 90, now) == "3mo ago");
    GG_CHECK(formatRelativeDate(now - 86400 * 400, now) == "1y ago");
    return true;
}

bool testLinearHistory()
{
    const std::int64_t now = 1'700'000'000;
    std::vector<GitGraphCommitInput> commits = {
        {"c3", "c3", {"c2"}, "third", "dev", "dev@x", now - 60, {{"main", "head"}}},
        {"c2", "c2", {"c1"}, "second", "dev", "dev@x", now - 120, {}},
        {"c1", "c1", {}, "first", "dev", "dev@x", now - 180, {}},
    };
    const auto layout = computeGraphLayout(commits, now);
    GG_CHECK(layout.rows.size() == 3);
    GG_CHECK(layout.maxColumns == 1);
    GG_CHECK(checkSegmentsInBounds(layout.rows, layout.maxColumns));

    GG_CHECK(layout.rows[0].column == 0);
    GG_CHECK(layout.rows[0].isHead);
    GG_CHECK(!layout.rows[0].isMerge);
    GG_CHECK(countSegmentsByKind(layout.rows[0], "in") == 0);
    GG_CHECK(countSegmentsByKind(layout.rows[0], "out") == 1);

    GG_CHECK(layout.rows[1].column == 0);
    GG_CHECK(countSegmentsByKind(layout.rows[1], "in") == 1);
    GG_CHECK(countSegmentsByKind(layout.rows[1], "out") == 1);

    GG_CHECK(layout.rows[2].column == 0);
    GG_CHECK(countSegmentsByKind(layout.rows[2], "in") == 1);
    GG_CHECK(countSegmentsByKind(layout.rows[2], "out") == 0);
    GG_CHECK(layout.rows[2].activeLanes.empty());
    return true;
}

bool testDiamondMerge()
{
    std::vector<GitGraphCommitInput> commits = {
        {"m1", "m1", {"a1", "b1"}, "merge feature", "dev", "dev@x", 100, {{"main", "head"}}},
        {"b1", "b1", {"base"}, "feature work", "dev", "dev@x", 90, {{"feature", "local"}}},
        {"a1", "a1", {"base"}, "main work", "dev", "dev@x", 80, {}},
        {"base", "base", {}, "init", "dev", "dev@x", 70, {}},
    };
    const auto layout = computeGraphLayout(commits, 200);
    GG_CHECK(layout.rows.size() == 4);
    GG_CHECK(layout.maxColumns == 2);
    GG_CHECK(checkSegmentsInBounds(layout.rows, layout.maxColumns));

    GG_CHECK(layout.rows[0].isMerge);
    GG_CHECK(layout.rows[0].column == 0);
    GG_CHECK(countSegmentsByKind(layout.rows[0], "out") == 2);

    GG_CHECK(layout.rows[1].column == 1);
    GG_CHECK(countSegmentsByKind(layout.rows[1], "pass") == 1);

    GG_CHECK(layout.rows[2].column == 0);
    GG_CHECK(countSegmentsByKind(layout.rows[2], "pass") == 1);

    GG_CHECK(layout.rows[3].column == 0);
    GG_CHECK(countSegmentsByKind(layout.rows[3], "in") == 2);
    GG_CHECK(countSegmentsByKind(layout.rows[3], "out") == 0);
    GG_CHECK(layout.rows[3].activeLanes.empty());
    return true;
}

bool testOctopusMergeAndLaneReuse()
{
    std::vector<GitGraphCommitInput> commits = {
        {"o1", "o1", {"p1", "p2", "p3"}, "octopus", "dev", "dev@x", 100, {}},
        {"p3", "p3", {"root"}, "branch c", "dev", "dev@x", 90, {}},
        {"p2", "p2", {"root"}, "branch b", "dev", "dev@x", 80, {}},
        {"p1", "p1", {"root"}, "branch a", "dev", "dev@x", 70, {}},
        {"root", "root", {}, "root", "dev", "dev@x", 60, {}},
    };
    const auto layout = computeGraphLayout(commits, 200);
    GG_CHECK(layout.rows.size() == 5);
    GG_CHECK(layout.maxColumns == 3);
    GG_CHECK(checkSegmentsInBounds(layout.rows, layout.maxColumns));
    GG_CHECK(countSegmentsByKind(layout.rows[0], "out") == 3);
    GG_CHECK(countSegmentsByKind(layout.rows[4], "in") == 3);
    GG_CHECK(layout.rows[4].activeLanes.empty());

    // Two disjoint tips should reuse column 0 after the first branch terminates.
    std::vector<GitGraphCommitInput> disjoint = {
        {"t1", "t1", {}, "tip 1", "dev", "dev@x", 20, {}},
        {"t2", "t2", {}, "tip 2", "dev", "dev@x", 10, {}},
    };
    const auto dLayout = computeGraphLayout(disjoint, 100);
    GG_CHECK(dLayout.maxColumns == 1);
    GG_CHECK(dLayout.rows[0].column == 0);
    GG_CHECK(dLayout.rows[1].column == 0);
    return true;
}

std::string commitFiles(git_repository *repo,
                        const std::filesystem::path &workdir,
                        const std::vector<std::pair<std::string, std::string>> &files,
                        const char *message,
                        std::int64_t timestamp)
{
    for (const auto &[rel, content] : files) {
        const auto full = workdir / castor::platform::utf8ToPath(rel);
        std::filesystem::create_directories(full.parent_path());
        std::ofstream ofs(full, std::ios::binary | std::ios::trunc);
        ofs << content;
    }

    git_index *idx = nullptr;
    if (git_repository_index(&idx, repo) != 0) return {};
    git_index_add_all(idx, nullptr, GIT_INDEX_ADD_DEFAULT, nullptr, nullptr);
    git_index_write(idx);

    git_oid treeOid{};
    git_index_write_tree(&treeOid, idx);
    git_index_free(idx);

    git_tree *tree = nullptr;
    if (git_tree_lookup(&tree, repo, &treeOid) != 0) return {};

    git_signature *sig = nullptr;
    git_signature_new(&sig, "Test User", "test@castor.local", static_cast<git_time_t>(timestamp), 0);

    git_commit *parent = nullptr;
    git_oid parentOid{};
    const git_commit *parents[1] = {nullptr};
    std::size_t parentCount = 0;
    if (git_reference_name_to_id(&parentOid, repo, "HEAD") == 0 &&
        git_commit_lookup(&parent, repo, &parentOid) == 0) {
        parents[0] = parent;
        parentCount = 1;
    }

    git_oid commitOid{};
    const int rc = git_commit_create(&commitOid, repo, "HEAD", sig, sig, "UTF-8",
                                     message, tree, parentCount, parents);
    if (parent) git_commit_free(parent);
    git_signature_free(sig);
    git_tree_free(tree);
    if (rc != 0) return {};

    char buf[GIT_OID_HEXSZ + 1] = {};
    git_oid_tostr(buf, sizeof(buf), &commitOid);
    return std::string(buf);
}

bool testLibgit2GraphDiffAndBranchActions()
{
    namespace fs = std::filesystem;
    const fs::path tempDir = fs::temp_directory_path() / "castor_test_git_graph_repo";
    std::error_code ec;
    fs::remove_all(tempDir, ec);
    fs::create_directories(tempDir, ec);

    const std::string repoUtf8 = castor::platform::pathToUtf8(tempDir);
    git_libgit2_init();

    git_repository *repo = nullptr;
    git_repository_init_options initOpts = GIT_REPOSITORY_INIT_OPTIONS_INIT;
    initOpts.flags = GIT_REPOSITORY_INIT_MKPATH;
    initOpts.initial_head = "main";
    const bool opened = (git_repository_init_ext(&repo, repoUtf8.c_str(), &initOpts) == 0 && repo);
    if (!opened) {
        git_libgit2_shutdown();
        fs::remove_all(tempDir, ec);
        GG_CHECK(false);
    }

    const std::string c1 = commitFiles(repo, tempDir, {{"hello.txt", "line1\nline2\n"}}, "init", 1'700'000'000);
    git_repository_free(repo);
    git_libgit2_shutdown();
    GG_CHECK(!c1.empty());

    const auto brRes = castor::core::git_graph::createBranch(repoUtf8, "feature", c1);
    GG_CHECK(brRes.ok);
    GG_CHECK(!castor::core::git_graph::createBranch(repoUtf8, "feature", c1).ok);
    GG_CHECK(!castor::core::git_graph::createBranch(repoUtf8, "bad..name", c1).ok);

    GG_CHECK(castor::core::git_graph::checkoutRef(repoUtf8, "feature").ok);

    git_libgit2_init();
    repo = nullptr;
    GG_CHECK(git_repository_open(&repo, repoUtf8.c_str()) == 0);
    const std::string c2 = commitFiles(repo, tempDir,
                                       {{"hello.txt", "line1\nline2-edited\nline3\n"}, {"feat.txt", "new\n"}},
                                       "feature change", 1'700'000'100);
    git_repository_free(repo);
    git_libgit2_shutdown();
    GG_CHECK(!c2.empty());

    GG_CHECK(castor::core::git_graph::checkoutRef(repoUtf8, "main").ok);
    git_libgit2_init();
    repo = nullptr;
    GG_CHECK(git_repository_open(&repo, repoUtf8.c_str()) == 0);
    const std::string c3 = commitFiles(repo, tempDir, {{"main.txt", "main\n"}}, "main change", 1'700'000'200);
    git_repository_free(repo);
    git_libgit2_shutdown();
    GG_CHECK(!c3.empty());

    const auto snap = castor::core::git_graph::loadCommitGraph(repoUtf8, 50);
    GG_CHECK(snap.ok);
    GG_CHECK(snap.rows.size() == 3);
    GG_CHECK(snap.maxColumns == 2);
    GG_CHECK(snap.headBranch == "main");
    GG_CHECK(checkSegmentsInBounds(snap.rows, snap.maxColumns));

    std::vector<castor::core::git_graph::GitChangedFile> files;
    std::string err;
    GG_CHECK(castor::core::git_graph::commitChangedFiles(repoUtf8, c2, files, err));
    GG_CHECK(files.size() == 2);

    std::vector<castor::core::git_graph::GitDiffLine> diffLines;
    GG_CHECK(castor::core::git_graph::commitFileDiff(repoUtf8, c2, "hello.txt", diffLines, err));
    bool sawHunk = false;
    bool sawAdd = false;
    bool sawDel = false;
    for (const auto &dl : diffLines) {
        if (dl.origin == "@") sawHunk = true;
        if (dl.origin == "+") sawAdd = true;
        if (dl.origin == "-") sawDel = true;
    }
    GG_CHECK(sawHunk && sawAdd && sawDel);

    // Safe checkout must refuse overwriting a dirty conflicting file.
    {
        std::ofstream conflict(tempDir / "feat.txt", std::ios::binary | std::ios::trunc);
        conflict << "untracked local edit\n";
    }
    GG_CHECK(!castor::core::git_graph::checkoutRef(repoUtf8, "feature").ok);

    fs::remove_all(tempDir, ec);
    return true;
}

} // namespace

int runGitGraphTests()
{
    if (!testEmptyAndRelativeDate()) return 1;
    if (!testLinearHistory()) return 1;
    if (!testDiamondMerge()) return 1;
    if (!testOctopusMergeAndLaneReuse()) return 1;
    if (!testLibgit2GraphDiffAndBranchActions()) return 1;
    return 0;
}

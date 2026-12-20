#include "core/git/git_graph_layout.h"

#include <git2.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <memory>
#include <mutex>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace castor::core::git_graph {

namespace {

constexpr std::size_t kDefaultMaxCommits = 300;
constexpr std::size_t kMaxDiffLines = 2500;

template <typename T, void (*FreeFn)(T *)>
struct GitDeleter {
    void operator()(T *p) const noexcept { if (p) FreeFn(p); }
};

using RepoPtr = std::unique_ptr<git_repository, GitDeleter<git_repository, git_repository_free>>;
using RevwalkPtr = std::unique_ptr<git_revwalk, GitDeleter<git_revwalk, git_revwalk_free>>;
using CommitPtr = std::unique_ptr<git_commit, GitDeleter<git_commit, git_commit_free>>;
using TreePtr = std::unique_ptr<git_tree, GitDeleter<git_tree, git_tree_free>>;
using DiffPtr = std::unique_ptr<git_diff, GitDeleter<git_diff, git_diff_free>>;
using PatchPtr = std::unique_ptr<git_patch, GitDeleter<git_patch, git_patch_free>>;
using RefPtr = std::unique_ptr<git_reference, GitDeleter<git_reference, git_reference_free>>;
using RefIterPtr = std::unique_ptr<git_reference_iterator, GitDeleter<git_reference_iterator, git_reference_iterator_free>>;
using ObjectPtr = std::unique_ptr<git_object, GitDeleter<git_object, git_object_free>>;

std::mutex &initMutex()
{
    static std::mutex m;
    return m;
}

struct Libgit2Scope {
    Libgit2Scope()
    {
        std::lock_guard<std::mutex> lock(initMutex());
        git_libgit2_init();
    }
    ~Libgit2Scope()
    {
        std::lock_guard<std::mutex> lock(initMutex());
        git_libgit2_shutdown();
    }
    Libgit2Scope(const Libgit2Scope &) = delete;
    Libgit2Scope &operator=(const Libgit2Scope &) = delete;
};

std::string lastGitError(int code, const char *fallback)
{
    const git_error *err = git_error_last();
    if (err && err->message && err->message[0] != '\0') {
        return std::string(err->message);
    }
    return std::string(fallback) + " (code " + std::to_string(code) + ")";
}

std::string oidToString(const git_oid *oid)
{
    char buf[GIT_OID_HEXSZ + 1] = {};
    git_oid_tostr(buf, sizeof(buf), oid);
    return std::string(buf);
}

std::string normalizeRelPath(std::string path)
{
    std::replace(path.begin(), path.end(), '\\', '/');
    while (path.size() >= 2 && path[0] == '.' && path[1] == '/') {
        path.erase(0, 2);
    }
    return path;
}

std::string stripLineEnding(std::string_view sv)
{
    while (!sv.empty() && (sv.back() == '\n' || sv.back() == '\r')) {
        sv.remove_suffix(1);
    }
    return std::string(sv);
}

std::string deltaStatusCode(git_delta_t status)
{
    switch (status) {
    case GIT_DELTA_ADDED: return "A";
    case GIT_DELTA_DELETED: return "D";
    case GIT_DELTA_RENAMED: return "R";
    case GIT_DELTA_COPIED: return "C";
    case GIT_DELTA_TYPECHANGE: return "T";
    case GIT_DELTA_MODIFIED:
    default:
        return "M";
    }
}

RepoPtr openRepo(const std::string &repoPath, std::string &errorOut)
{
    if (repoPath.empty()) {
        errorOut = "Repository path is empty";
        return nullptr;
    }
    git_repository *raw = nullptr;
    const int rc = git_repository_open_ext(&raw, repoPath.c_str(), 0, nullptr);
    if (rc != 0) {
        errorOut = lastGitError(rc, "Failed to open Git repository");
        return nullptr;
    }
    return RepoPtr(raw);
}

std::string readHeadBranchAndOid(git_repository *repo, std::string &outOid)
{
    outOid.clear();
    git_reference *headRaw = nullptr;
    const int rc = git_repository_head(&headRaw, repo);
    if (rc == GIT_EUNBORNBRANCH || rc == GIT_ENOTFOUND) {
        return "HEAD";
    }
    if (rc != 0) {
        return {};
    }
    RefPtr head(headRaw);
    if (const git_oid *target = git_reference_target(head.get())) {
        outOid = oidToString(target);
    }
    if (git_repository_head_detached(repo) == 1) {
        return outOid.empty() ? "HEAD" : outOid.substr(0, 7);
    }
    const char *shorthand = git_reference_shorthand(head.get());
    return shorthand ? std::string(shorthand) : "HEAD";
}

void collectRefsByOid(git_repository *repo,
                      std::unordered_map<std::string, std::vector<GitRefLabel>> &refMap,
                      const std::string &headOid,
                      const std::string &headBranch)
{
    git_reference_iterator *iterRaw = nullptr;
    if (git_reference_iterator_new(&iterRaw, repo) != 0) {
        return;
    }
    RefIterPtr iter(iterRaw);

    git_reference *refRaw = nullptr;
    while (git_reference_next(&refRaw, iter.get()) == 0) {
        RefPtr ref(refRaw);
        const char *fullNameC = git_reference_name(ref.get());
        if (!fullNameC) continue;
        std::string_view fullName(fullNameC);

        std::string kind;
        std::string label;
        constexpr std::string_view kHeads = "refs/heads/";
        constexpr std::string_view kRemotes = "refs/remotes/";
        constexpr std::string_view kTags = "refs/tags/";

        if (fullName.starts_with(kHeads)) {
            label = std::string(fullName.substr(kHeads.size()));
            kind = (label == headBranch) ? "head" : "local";
        } else if (fullName.starts_with(kRemotes)) {
            label = std::string(fullName.substr(kRemotes.size()));
            if (label.ends_with("/HEAD")) continue;
            kind = "remote";
        } else if (fullName.starts_with(kTags)) {
            label = std::string(fullName.substr(kTags.size()));
            kind = "tag";
        } else {
            continue;
        }

        git_object *peeledRaw = nullptr;
        if (git_reference_peel(&peeledRaw, ref.get(), GIT_OBJECT_COMMIT) != 0) {
            continue;
        }
        ObjectPtr peeled(peeledRaw);
        const git_oid *targetOid = git_object_id(peeled.get());
        if (!targetOid) continue;

        refMap[oidToString(targetOid)].push_back(GitRefLabel{std::move(label), std::move(kind)});
    }

    // Ensure detached HEAD also carries an explicit HEAD badge.
    if (!headOid.empty()) {
        auto &list = refMap[headOid];
        const bool hasHead = std::any_of(list.begin(), list.end(),
                                         [](const GitRefLabel &r) { return r.kind == "head"; });
        if (!hasHead) {
            list.insert(list.begin(), GitRefLabel{"HEAD", "head"});
        }
    }

    for (auto &[oid, list] : refMap) {
        std::sort(list.begin(), list.end(), [](const GitRefLabel &a, const GitRefLabel &b) {
            auto rank = [](const std::string &k) {
                if (k == "head") return 0;
                if (k == "local") return 1;
                if (k == "remote") return 2;
                return 3;
            };
            const int ra = rank(a.kind);
            const int rb = rank(b.kind);
            if (ra != rb) return ra < rb;
            return a.name < b.name;
        });
    }
}

bool openCommitAndParentTrees(git_repository *repo,
                              const std::string &commitHash,
                              CommitPtr &outCommit,
                              TreePtr &outCommitTree,
                              TreePtr &outParentTree,
                              std::string &outError)
{
    git_object *objRaw = nullptr;
    int rc = git_revparse_single(&objRaw, repo, commitHash.c_str());
    if (rc != 0) {
        outError = lastGitError(rc, "Failed to resolve commit");
        return false;
    }
    ObjectPtr obj(objRaw);

    git_object *peeledRaw = nullptr;
    rc = git_object_peel(&peeledRaw, obj.get(), GIT_OBJECT_COMMIT);
    if (rc != 0) {
        outError = lastGitError(rc, "Object is not a commit");
        return false;
    }
    ObjectPtr peeled(peeledRaw);

    git_commit *commitRaw = nullptr;
    rc = git_commit_lookup(&commitRaw, repo, git_object_id(peeled.get()));
    if (rc != 0) {
        outError = lastGitError(rc, "Failed to lookup commit");
        return false;
    }
    outCommit.reset(commitRaw);

    git_tree *treeRaw = nullptr;
    rc = git_commit_tree(&treeRaw, outCommit.get());
    if (rc != 0) {
        outError = lastGitError(rc, "Failed to lookup commit tree");
        return false;
    }
    outCommitTree.reset(treeRaw);

    outParentTree.reset();
    if (git_commit_parentcount(outCommit.get()) > 0) {
        git_commit *parentRaw = nullptr;
        if (git_commit_parent(&parentRaw, outCommit.get(), 0) == 0) {
            CommitPtr parent(parentRaw);
            git_tree *parentTreeRaw = nullptr;
            if (git_commit_tree(&parentTreeRaw, parent.get()) == 0) {
                outParentTree.reset(parentTreeRaw);
            }
        }
    }
    return true;
}

DiffPtr computeCommitDiff(git_repository *repo,
                          const std::string &commitHash,
                          std::string &outError)
{
    CommitPtr commit;
    TreePtr commitTree;
    TreePtr parentTree;
    if (!openCommitAndParentTrees(repo, commitHash, commit, commitTree, parentTree, outError)) {
        return nullptr;
    }

    git_diff_options opts = GIT_DIFF_OPTIONS_INIT;
    opts.context_lines = 3;
    git_diff *diffRaw = nullptr;
    const int rc = git_diff_tree_to_tree(&diffRaw, repo, parentTree.get(), commitTree.get(), &opts);
    if (rc != 0) {
        outError = lastGitError(rc, "Failed to compute commit diff");
        return nullptr;
    }
    DiffPtr diff(diffRaw);

    git_diff_find_options findOpts = GIT_DIFF_FIND_OPTIONS_INIT;
    findOpts.flags = GIT_DIFF_FIND_RENAMES;
    git_diff_find_similar(diff.get(), &findOpts);
    return diff;
}

void trimTrailingEmptyLanes(std::vector<std::string> &lanes, std::vector<int> &colors)
{
    while (!lanes.empty() && lanes.back().empty()) {
        lanes.pop_back();
        colors.pop_back();
    }
}

int findFirstEmptySlot(const std::vector<std::string> &lanes)
{
    for (std::size_t i = 0; i < lanes.size(); ++i) {
        if (lanes[i].empty()) return static_cast<int>(i);
    }
    return static_cast<int>(lanes.size());
}

int findLaneIndex(const std::vector<std::string> &lanes, const std::string &hash)
{
    for (std::size_t i = 0; i < lanes.size(); ++i) {
        if (lanes[i] == hash) return static_cast<int>(i);
    }
    return -1;
}

} // namespace

std::string formatRelativeDate(std::int64_t timestamp, std::int64_t nowUnixSeconds)
{
    if (timestamp <= 0) return {};
    const std::int64_t now = (nowUnixSeconds > 0)
        ? nowUnixSeconds
        : std::chrono::duration_cast<std::chrono::seconds>(
              std::chrono::system_clock::now().time_since_epoch()).count();
    const std::int64_t diff = now > timestamp ? (now - timestamp) : 0;

    if (diff < 60) return "just now";
    if (diff < 3600) return std::to_string(diff / 60) + "m ago";
    if (diff < 86400) return std::to_string(diff / 3600) + "h ago";
    if (diff < 86400 * 30) return std::to_string(diff / 86400) + "d ago";
    if (diff < 86400 * 365) return std::to_string(diff / (86400 * 30)) + "mo ago";
    return std::to_string(diff / (86400 * 365)) + "y ago";
}

GitGraphLayoutResult computeGraphLayout(const std::vector<GitGraphCommitInput> &commits,
                                        std::int64_t nowUnixSeconds)
{
    GitGraphLayoutResult result;
    result.rows.reserve(commits.size());

    std::vector<std::string> lanes;
    std::vector<int> laneColors;
    int nextColor = 0;

    for (const auto &c : commits) {
        GitGraphRow row;
        row.hash = c.hash;
        row.shortHash = c.shortHash.empty() ? c.hash.substr(0, 7) : c.shortHash;
        row.parentHashes = c.parentHashes;
        row.subject = c.subject;
        row.author = c.author;
        row.email = c.email;
        row.timestamp = c.timestamp;
        row.relativeDate = formatRelativeDate(c.timestamp, nowUnixSeconds);
        row.refs = c.refs;
        row.isMerge = c.parentHashes.size() > 1;
        row.isHead = std::any_of(c.refs.begin(), c.refs.end(),
                                 [](const GitRefLabel &r) { return r.kind == "head"; });

        const int prevLaneCount = static_cast<int>(lanes.size());

        std::vector<int> matches;
        for (int i = 0; i < prevLaneCount; ++i) {
            if (lanes[i] == c.hash) {
                matches.push_back(i);
            }
        }

        int commitCol = 0;
        int commitColor = 0;
        if (matches.empty()) {
            commitCol = findFirstEmptySlot(lanes);
            commitColor = nextColor++;
            if (commitCol >= static_cast<int>(lanes.size())) {
                lanes.resize(static_cast<std::size_t>(commitCol + 1));
                laneColors.resize(static_cast<std::size_t>(commitCol + 1), 0);
            }
        } else {
            commitCol = matches.front();
            commitColor = laneColors[commitCol];
            for (int m : matches) {
                row.segments.push_back(GitGraphSegment{m, commitCol, laneColors[m], "in"});
            }
        }

        row.column = commitCol;
        row.colorIndex = commitColor;

        // Track non-matching active lanes as straight vertical pass-through segments.
        std::vector<bool> isMatch(static_cast<std::size_t>(std::max(prevLaneCount, commitCol + 1)), false);
        for (int m : matches) {
            isMatch[static_cast<std::size_t>(m)] = true;
        }
        for (int i = 0; i < prevLaneCount; ++i) {
            if (!isMatch[static_cast<std::size_t>(i)] && !lanes[i].empty()) {
                row.segments.push_back(GitGraphSegment{i, i, laneColors[i], "pass"});
            }
        }

        // Advance lane expectations: clear all matched slots, then place parents.
        for (int m : matches) {
            lanes[static_cast<std::size_t>(m)].clear();
        }
        lanes[static_cast<std::size_t>(commitCol)].clear();

        if (!c.parentHashes.empty()) {
            const std::string &firstParent = c.parentHashes[0];
            const int existingFirst = findLaneIndex(lanes, firstParent);
            if (existingFirst >= 0) {
                row.segments.push_back(GitGraphSegment{commitCol, existingFirst, commitColor, "out"});
            } else {
                lanes[static_cast<std::size_t>(commitCol)] = firstParent;
                laneColors[static_cast<std::size_t>(commitCol)] = commitColor;
                row.segments.push_back(GitGraphSegment{commitCol, commitCol, commitColor, "out"});
            }

            for (std::size_t p = 1; p < c.parentHashes.size(); ++p) {
                const std::string &parentHash = c.parentHashes[p];
                int parentCol = findLaneIndex(lanes, parentHash);
                if (parentCol < 0) {
                    parentCol = findFirstEmptySlot(lanes);
                    const int pColor = nextColor++;
                    if (parentCol >= static_cast<int>(lanes.size())) {
                        lanes.resize(static_cast<std::size_t>(parentCol + 1));
                        laneColors.resize(static_cast<std::size_t>(parentCol + 1), 0);
                    }
                    lanes[static_cast<std::size_t>(parentCol)] = parentHash;
                    laneColors[static_cast<std::size_t>(parentCol)] = pColor;
                }
                row.segments.push_back(GitGraphSegment{commitCol, parentCol, laneColors[parentCol], "out"});
            }
        }

        trimTrailingEmptyLanes(lanes, laneColors);

        for (std::size_t i = 0; i < lanes.size(); ++i) {
            if (!lanes[i].empty()) {
                row.activeLanes.push_back(static_cast<int>(i));
            }
        }

        int rowMax = std::max({commitCol + 1, prevLaneCount, static_cast<int>(lanes.size())});
        for (const auto &seg : row.segments) {
            rowMax = std::max({rowMax, seg.fromCol + 1, seg.toCol + 1});
        }
        result.maxColumns = std::max(result.maxColumns, rowMax);

        result.rows.push_back(std::move(row));
    }

    return result;
}

GitGraphSnapshot loadCommitGraph(const std::string &repoPath, std::size_t maxCommits)
{
    GitGraphSnapshot snap;
    Libgit2Scope scope;

    RepoPtr repo = openRepo(repoPath, snap.error);
    if (!repo) {
        snap.ok = false;
        return snap;
    }

    snap.headBranch = readHeadBranchAndOid(repo.get(), snap.headHash);
    std::unordered_map<std::string, std::vector<GitRefLabel>> refMap;
    collectRefsByOid(repo.get(), refMap, snap.headHash, snap.headBranch);

    git_revwalk *walkRaw = nullptr;
    int rc = git_revwalk_new(&walkRaw, repo.get());
    if (rc != 0) {
        snap.ok = false;
        snap.error = lastGitError(rc, "git_revwalk_new failed");
        return snap;
    }
    RevwalkPtr walk(walkRaw);
    git_revwalk_sorting(walk.get(), GIT_SORT_TOPOLOGICAL | GIT_SORT_TIME);

    bool pushedAny = false;
    pushedAny |= (git_revwalk_push_head(walk.get()) == 0);
    pushedAny |= (git_revwalk_push_glob(walk.get(), "refs/heads/*") == 0);
    pushedAny |= (git_revwalk_push_glob(walk.get(), "refs/remotes/*") == 0);
    pushedAny |= (git_revwalk_push_glob(walk.get(), "refs/tags/*") == 0);

    if (!pushedAny) {
        snap.ok = true;
        return snap;
    }

    const std::size_t limit = maxCommits == 0 ? kDefaultMaxCommits : maxCommits;
    std::vector<GitGraphCommitInput> inputs;
    inputs.reserve(std::min<std::size_t>(limit, 128));

    git_oid oid{};
    while (inputs.size() < limit && git_revwalk_next(&oid, walk.get()) == 0) {
        git_commit *commitRaw = nullptr;
        if (git_commit_lookup(&commitRaw, repo.get(), &oid) != 0) {
            continue;
        }
        CommitPtr commit(commitRaw);

        GitGraphCommitInput item;
        item.hash = oidToString(&oid);
        item.shortHash = item.hash.substr(0, 7);
        const char *summary = git_commit_summary(commit.get());
        item.subject = summary ? summary : "";
        const git_signature *author = git_commit_author(commit.get());
        if (author) {
            item.author = author->name ? author->name : "";
            item.email = author->email ? author->email : "";
            item.timestamp = static_cast<std::int64_t>(author->when.time);
        }
        const unsigned int parentCount = git_commit_parentcount(commit.get());
        item.parentHashes.reserve(parentCount);
        for (unsigned int p = 0; p < parentCount; ++p) {
            if (const git_oid *poid = git_commit_parent_id(commit.get(), p)) {
                item.parentHashes.push_back(oidToString(poid));
            }
        }
        if (auto it = refMap.find(item.hash); it != refMap.end()) {
            item.refs = it->second;
        }
        inputs.push_back(std::move(item));
    }

    GitGraphLayoutResult layout = computeGraphLayout(inputs);
    snap.rows = std::move(layout.rows);
    snap.maxColumns = layout.maxColumns;
    snap.ok = true;
    return snap;
}

bool commitChangedFiles(const std::string &repoPath,
                        const std::string &commitHash,
                        std::vector<GitChangedFile> &outFiles,
                        std::string &outError)
{
    outFiles.clear();
    outError.clear();
    Libgit2Scope scope;

    RepoPtr repo = openRepo(repoPath, outError);
    if (!repo) return false;

    DiffPtr diff = computeCommitDiff(repo.get(), commitHash, outError);
    if (!diff) return false;

    const std::size_t deltaCount = git_diff_num_deltas(diff.get());
    outFiles.reserve(deltaCount);
    for (std::size_t i = 0; i < deltaCount; ++i) {
        const git_diff_delta *delta = git_diff_get_delta(diff.get(), i);
        if (!delta) continue;

        GitChangedFile file;
        file.status = deltaStatusCode(delta->status);
        file.oldPath = delta->old_file.path ? normalizeRelPath(delta->old_file.path) : "";
        file.path = delta->new_file.path ? normalizeRelPath(delta->new_file.path) : file.oldPath;

        git_patch *patchRaw = nullptr;
        if (git_patch_from_diff(&patchRaw, diff.get(), i) == 0 && patchRaw) {
            PatchPtr patch(patchRaw);
            std::size_t ctx = 0;
            std::size_t adds = 0;
            std::size_t dels = 0;
            if (git_patch_line_stats(&ctx, &adds, &dels, patch.get()) == 0) {
                file.additions = static_cast<int>(adds);
                file.deletions = static_cast<int>(dels);
            }
        }
        outFiles.push_back(std::move(file));
    }
    return true;
}

bool commitFileDiff(const std::string &repoPath,
                    const std::string &commitHash,
                    const std::string &filePath,
                    std::vector<GitDiffLine> &outLines,
                    std::string &outError)
{
    outLines.clear();
    outError.clear();
    if (filePath.empty()) return true;

    Libgit2Scope scope;
    RepoPtr repo = openRepo(repoPath, outError);
    if (!repo) return false;

    DiffPtr diff = computeCommitDiff(repo.get(), commitHash, outError);
    if (!diff) return false;

    const std::string targetPath = normalizeRelPath(filePath);
    const std::size_t deltaCount = git_diff_num_deltas(diff.get());
    for (std::size_t i = 0; i < deltaCount; ++i) {
        const git_diff_delta *delta = git_diff_get_delta(diff.get(), i);
        if (!delta) continue;

        const std::string newPath = delta->new_file.path ? normalizeRelPath(delta->new_file.path) : "";
        const std::string oldPath = delta->old_file.path ? normalizeRelPath(delta->old_file.path) : "";
        if (newPath != targetPath && oldPath != targetPath) continue;

        if ((delta->flags & GIT_DIFF_FLAG_BINARY) != 0) {
            outLines.push_back(GitDiffLine{"i", -1, -1, "Binary file changed"});
            return true;
        }

        git_patch *patchRaw = nullptr;
        const int rc = git_patch_from_diff(&patchRaw, diff.get(), i);
        if (rc != 0 || !patchRaw) {
            outError = lastGitError(rc, "Failed to generate file patch");
            return false;
        }
        PatchPtr patch(patchRaw);

        const std::size_t hunkCount = git_patch_num_hunks(patch.get());
        for (std::size_t h = 0; h < hunkCount && outLines.size() < kMaxDiffLines; ++h) {
            const git_diff_hunk *hunk = nullptr;
            std::size_t lineCount = 0;
            if (git_patch_get_hunk(&hunk, &lineCount, patch.get(), h) != 0 || !hunk) {
                continue;
            }
            outLines.push_back(GitDiffLine{
                "@",
                -1,
                -1,
                stripLineEnding(std::string_view(hunk->header, hunk->header_len)),
            });

            for (std::size_t l = 0; l < lineCount && outLines.size() < kMaxDiffLines; ++l) {
                const git_diff_line *line = nullptr;
                if (git_patch_get_line_in_hunk(&line, patch.get(), h, l) != 0 || !line) {
                    continue;
                }
                std::string origin = " ";
                if (line->origin == GIT_DIFF_LINE_ADDITION) origin = "+";
                else if (line->origin == GIT_DIFF_LINE_DELETION) origin = "-";
                else if (line->origin == GIT_DIFF_LINE_CONTEXT) origin = " ";
                else continue;

                outLines.push_back(GitDiffLine{
                    std::move(origin),
                    line->old_lineno,
                    line->new_lineno,
                    line->content ? stripLineEnding(std::string_view(line->content, line->content_len)) : std::string(),
                });
            }
        }
        if (outLines.size() >= kMaxDiffLines) {
            outLines.push_back(GitDiffLine{"i", -1, -1, "Diff truncated"});
        }
        return true;
    }

    return true;
}

GitActionResult checkoutRef(const std::string &repoPath, const std::string &refOrHash)
{
    if (refOrHash.empty()) {
        return {false, "Target ref or commit hash is empty"};
    }
    Libgit2Scope scope;

    std::string err;
    RepoPtr repo = openRepo(repoPath, err);
    if (!repo) return {false, std::move(err)};

    git_checkout_options opts = GIT_CHECKOUT_OPTIONS_INIT;
    opts.checkout_strategy = GIT_CHECKOUT_SAFE;

    const std::string localRefName = refOrHash.starts_with("refs/heads/")
        ? refOrHash
        : ("refs/heads/" + refOrHash);
    git_reference *localRefRaw = nullptr;
    if (git_reference_lookup(&localRefRaw, repo.get(), localRefName.c_str()) == 0) {
        RefPtr localRef(localRefRaw);
        git_object *peeledRaw = nullptr;
        int rc = git_reference_peel(&peeledRaw, localRef.get(), GIT_OBJECT_TREE);
        if (rc != 0) {
            return {false, lastGitError(rc, "Failed to resolve branch tree")};
        }
        ObjectPtr peeled(peeledRaw);
        rc = git_checkout_tree(repo.get(), peeled.get(), &opts);
        if (rc != 0) {
            return {false, lastGitError(rc, "Checkout blocked by local changes")};
        }
        rc = git_repository_set_head(repo.get(), localRefName.c_str());
        if (rc != 0) {
            return {false, lastGitError(rc, "Failed to update HEAD")};
        }
        return {true, {}};
    }

    git_object *targetRaw = nullptr;
    int rc = git_revparse_single(&targetRaw, repo.get(), refOrHash.c_str());
    if (rc != 0) {
        return {false, lastGitError(rc, "Failed to resolve ref or commit")};
    }
    ObjectPtr target(targetRaw);

    git_object *commitObjRaw = nullptr;
    rc = git_object_peel(&commitObjRaw, target.get(), GIT_OBJECT_COMMIT);
    if (rc != 0) {
        return {false, lastGitError(rc, "Target does not resolve to a commit")};
    }
    ObjectPtr commitObj(commitObjRaw);

    rc = git_checkout_tree(repo.get(), commitObj.get(), &opts);
    if (rc != 0) {
        return {false, lastGitError(rc, "Checkout blocked by local changes")};
    }
    rc = git_repository_set_head_detached(repo.get(), git_object_id(commitObj.get()));
    if (rc != 0) {
        return {false, lastGitError(rc, "Failed to detach HEAD")};
    }
    return {true, {}};
}

GitActionResult createBranch(const std::string &repoPath,
                             const std::string &branchName,
                             const std::string &targetHash)
{
    if (branchName.empty() || targetHash.empty()) {
        return {false, "Branch name and target commit are required"};
    }
    Libgit2Scope scope;

    int valid = 0;
    if (git_branch_name_is_valid(&valid, branchName.c_str()) != 0 || valid == 0) {
        return {false, "Invalid branch name"};
    }

    std::string err;
    RepoPtr repo = openRepo(repoPath, err);
    if (!repo) return {false, std::move(err)};

    git_object *targetRaw = nullptr;
    int rc = git_revparse_single(&targetRaw, repo.get(), targetHash.c_str());
    if (rc != 0) {
        return {false, lastGitError(rc, "Failed to resolve target commit")};
    }
    ObjectPtr target(targetRaw);

    git_object *peeledRaw = nullptr;
    rc = git_object_peel(&peeledRaw, target.get(), GIT_OBJECT_COMMIT);
    if (rc != 0) {
        return {false, lastGitError(rc, "Target is not a commit")};
    }
    ObjectPtr peeled(peeledRaw);

    git_commit *commitRaw = nullptr;
    rc = git_commit_lookup(&commitRaw, repo.get(), git_object_id(peeled.get()));
    if (rc != 0) {
        return {false, lastGitError(rc, "Failed to lookup target commit")};
    }
    CommitPtr commit(commitRaw);

    git_reference *createdRaw = nullptr;
    rc = git_branch_create(&createdRaw, repo.get(), branchName.c_str(), commit.get(), 0);
    if (rc != 0) {
        return {false, lastGitError(rc, "Failed to create branch")};
    }
    RefPtr created(createdRaw);
    return {true, {}};
}

} // namespace castor::core::git_graph

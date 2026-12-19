#include "core/git/libgit2_service.h"

#include <git2.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <algorithm>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string_view>
#include <utility>

namespace castor::core {

namespace {

struct RepoDeleter { void operator()(git_repository *p) const noexcept { if (p) git_repository_free(p); } };
struct IndexDeleter { void operator()(git_index *p) const noexcept { if (p) git_index_free(p); } };
struct StatusListDeleter { void operator()(git_status_list *p) const noexcept { if (p) git_status_list_free(p); } };
struct DiffDeleter { void operator()(git_diff *p) const noexcept { if (p) git_diff_free(p); } };
struct RevwalkDeleter { void operator()(git_revwalk *p) const noexcept { if (p) git_revwalk_free(p); } };
struct CommitDeleter { void operator()(git_commit *p) const noexcept { if (p) git_commit_free(p); } };
struct TreeDeleter { void operator()(git_tree *p) const noexcept { if (p) git_tree_free(p); } };
struct RefDeleter { void operator()(git_reference *p) const noexcept { if (p) git_reference_free(p); } };
struct BranchIterDeleter { void operator()(git_branch_iterator *p) const noexcept { if (p) git_branch_iterator_free(p); } };
struct WorktreeDeleter { void operator()(git_worktree *p) const noexcept { if (p) git_worktree_free(p); } };
struct SignatureDeleter { void operator()(git_signature *p) const noexcept { if (p) git_signature_free(p); } };
struct ObjectDeleter { void operator()(git_object *p) const noexcept { if (p) git_object_free(p); } };

using RepoPtr = std::unique_ptr<git_repository, RepoDeleter>;
using IndexPtr = std::unique_ptr<git_index, IndexDeleter>;
using StatusListPtr = std::unique_ptr<git_status_list, StatusListDeleter>;
using DiffPtr = std::unique_ptr<git_diff, DiffDeleter>;
using RevwalkPtr = std::unique_ptr<git_revwalk, RevwalkDeleter>;
using CommitPtr = std::unique_ptr<git_commit, CommitDeleter>;
using TreePtr = std::unique_ptr<git_tree, TreeDeleter>;
using RefPtr = std::unique_ptr<git_reference, RefDeleter>;
using BranchIterPtr = std::unique_ptr<git_branch_iterator, BranchIterDeleter>;
using WorktreePtr = std::unique_ptr<git_worktree, WorktreeDeleter>;
using SignaturePtr = std::unique_ptr<git_signature, SignatureDeleter>;
using ObjectPtr = std::unique_ptr<git_object, ObjectDeleter>;

struct StrArrayGuard {
    git_strarray arr{};
    ~StrArrayGuard() { git_strarray_dispose(&arr); }
};

struct BufGuard {
    git_buf buf = GIT_BUF_INIT;
    ~BufGuard() { git_buf_dispose(&buf); }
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

std::string normalizeRelPath(const std::string &path)
{
    std::string out = path;
    std::replace(out.begin(), out.end(), '\\', '/');
    while (out.size() >= 2 && out[0] == '.' && out[1] == '/') {
        out.erase(0, 2);
    }
    return out;
}

#ifdef _WIN32
std::wstring utf8ToWide(std::string_view utf8)
{
    if (utf8.empty()) {
        return {};
    }
    const int needed = ::MultiByteToWideChar(
        CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (needed <= 0) {
        return {};
    }
    std::wstring wide(static_cast<std::size_t>(needed), L'\0');
    ::MultiByteToWideChar(
        CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), wide.data(), needed);
    return wide;
}
#endif

std::filesystem::path utf8Path(std::string_view utf8)
{
#ifdef _WIN32
    return std::filesystem::path(utf8ToWide(utf8));
#else
    return std::filesystem::path(std::string(utf8));
#endif
}

std::string readBranchName(git_repository *repo)
{
    git_reference *headRaw = nullptr;
    const int rc = git_repository_head(&headRaw, repo);
    if (rc == GIT_EUNBORNBRANCH || rc == GIT_ENOTFOUND) {
        git_reference *symRaw = nullptr;
        if (git_reference_lookup(&symRaw, repo, "HEAD") == 0) {
            RefPtr sym(symRaw);
            if (git_reference_type(sym.get()) == GIT_REFERENCE_SYMBOLIC) {
                const char *target = git_reference_symbolic_target(sym.get());
                if (target) {
                    const std::string prefix = "refs/heads/";
                    std::string t(target);
                    if (t.rfind(prefix, 0) == 0) {
                        return t.substr(prefix.size());
                    }
                    return t;
                }
            }
        }
        return "HEAD";
    }
    if (rc != 0) {
        return {};
    }
    RefPtr head(headRaw);
    if (git_repository_head_detached(repo) == 1) {
        const git_oid *oid = git_reference_target(head.get());
        return oid ? oidToString(oid).substr(0, 7) : "HEAD";
    }
    const char *shorthand = git_reference_shorthand(head.get());
    return shorthand ? std::string(shorthand) : "HEAD";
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

std::string indexCode(unsigned int flags)
{
    if (flags & GIT_STATUS_CONFLICTED) return "U";
    if (flags & GIT_STATUS_INDEX_NEW) return "A";
    if (flags & GIT_STATUS_INDEX_MODIFIED) return "M";
    if (flags & GIT_STATUS_INDEX_DELETED) return "D";
    if (flags & GIT_STATUS_INDEX_RENAMED) return "R";
    if (flags & GIT_STATUS_INDEX_TYPECHANGE) return "T";
    if (flags & GIT_STATUS_WT_NEW) return "?";
    return " ";
}

std::string worktreeCode(unsigned int flags)
{
    if (flags & GIT_STATUS_CONFLICTED) return "U";
    if (flags & GIT_STATUS_WT_NEW) return "?";
    if (flags & GIT_STATUS_WT_MODIFIED) return "M";
    if (flags & GIT_STATUS_WT_DELETED) return "D";
    if (flags & GIT_STATUS_WT_RENAMED) return "R";
    if (flags & GIT_STATUS_WT_TYPECHANGE) return "T";
    return " ";
}

int diffLineCallback(const git_diff_delta * /*delta*/,
                     const git_diff_hunk * /*hunk*/,
                     const git_diff_line *line,
                     void *payload)
{
    auto *out = static_cast<std::string *>(payload);
    if (!out || !line) return 0;
    if (line->origin == GIT_DIFF_LINE_CONTEXT ||
        line->origin == GIT_DIFF_LINE_ADDITION ||
        line->origin == GIT_DIFF_LINE_DELETION) {
        out->push_back(line->origin);
    }
    if (line->content && line->content_len > 0) {
        out->append(line->content, line->content_len);
    }
    return 0;
}

std::mutex &libgit2InitMutex()
{
    static std::mutex m;
    return m;
}

} // namespace

nlohmann::json GitStatusEntry::toJson() const
{
    return {
        {"path", path},
        {"indexStatus", indexStatus},
        {"worktreeStatus", worktreeStatus},
        {"staged", staged},
        {"unstaged", unstaged},
        {"untracked", untracked},
        {"conflicted", conflicted},
    };
}

nlohmann::json GitCommitInfo::toJson() const
{
    return {
        {"oid", oid},
        {"shortOid", shortOid},
        {"author", author},
        {"email", email},
        {"timestamp", timestamp},
        {"summary", summary},
        {"parents", parents},
    };
}

nlohmann::json GitBranchInfo::toJson() const
{
    return {
        {"name", name},
        {"isRemote", isRemote},
        {"isHead", isHead},
        {"targetOid", targetOid},
    };
}

nlohmann::json GitWorktreeInfo::toJson() const
{
    return {
        {"name", name},
        {"path", path},
        {"branch", branch},
        {"isMain", isMain},
        {"isLocked", isLocked},
    };
}

Libgit2Service::Libgit2Service()
{
    std::lock_guard<std::mutex> lock(libgit2InitMutex());
    git_libgit2_init();
}

Libgit2Service::~Libgit2Service()
{
    std::lock_guard<std::mutex> lock(libgit2InitMutex());
    git_libgit2_shutdown();
}

bool Libgit2Service::isGitRepo(const std::string &path) const
{
    if (path.empty()) return false;
    BufGuard buf;
    return git_repository_discover(&buf.buf, path.c_str(), 0, nullptr) == 0;
}

GitResult<std::string> Libgit2Service::currentBranch(const std::string &repoPath) const
{
    std::string err;
    RepoPtr repo = openRepo(repoPath, err);
    if (!repo) return GitResult<std::string>::failure(std::move(err));
    return GitResult<std::string>::success(readBranchName(repo.get()));
}

GitResult<std::vector<GitStatusEntry>> Libgit2Service::status(const std::string &repoPath) const
{
    std::string err;
    RepoPtr repo = openRepo(repoPath, err);
    if (!repo) return GitResult<std::vector<GitStatusEntry>>::failure(std::move(err));

    git_status_options opts = GIT_STATUS_OPTIONS_INIT;
    opts.show = GIT_STATUS_SHOW_INDEX_AND_WORKDIR;
    opts.flags = GIT_STATUS_OPT_INCLUDE_UNTRACKED |
                 GIT_STATUS_OPT_RECURSE_UNTRACKED_DIRS |
                 GIT_STATUS_OPT_RENAMES_HEAD_TO_INDEX;

    git_status_list *listRaw = nullptr;
    const int rc = git_status_list_new(&listRaw, repo.get(), &opts);
    if (rc != 0) {
        return GitResult<std::vector<GitStatusEntry>>::failure(lastGitError(rc, "git_status_list_new failed"));
    }
    StatusListPtr list(listRaw);

    const std::size_t count = git_status_list_entrycount(list.get());
    std::vector<GitStatusEntry> entries;
    entries.reserve(count);

    for (std::size_t i = 0; i < count; ++i) {
        const git_status_entry *e = git_status_byindex(list.get(), i);
        if (!e || e->status == GIT_STATUS_CURRENT) continue;

        const char *path = nullptr;
        if (e->index_to_workdir && e->index_to_workdir->new_file.path) {
            path = e->index_to_workdir->new_file.path;
        } else if (e->head_to_index && e->head_to_index->new_file.path) {
            path = e->head_to_index->new_file.path;
        } else if (e->index_to_workdir && e->index_to_workdir->old_file.path) {
            path = e->index_to_workdir->old_file.path;
        } else if (e->head_to_index && e->head_to_index->old_file.path) {
            path = e->head_to_index->old_file.path;
        }
        if (!path) continue;

        const unsigned int f = e->status;
        GitStatusEntry item;
        item.path = path;
        item.indexStatus = indexCode(f);
        item.worktreeStatus = worktreeCode(f);
        item.conflicted = (f & GIT_STATUS_CONFLICTED) != 0;
        item.untracked = (f & GIT_STATUS_WT_NEW) != 0;
        item.staged = (f & (GIT_STATUS_INDEX_NEW | GIT_STATUS_INDEX_MODIFIED |
                            GIT_STATUS_INDEX_DELETED | GIT_STATUS_INDEX_RENAMED |
                            GIT_STATUS_INDEX_TYPECHANGE)) != 0;
        item.unstaged = (f & (GIT_STATUS_WT_MODIFIED | GIT_STATUS_WT_DELETED |
                              GIT_STATUS_WT_RENAMED | GIT_STATUS_WT_TYPECHANGE)) != 0;
        entries.push_back(std::move(item));
    }

    return GitResult<std::vector<GitStatusEntry>>::success(std::move(entries));
}

GitResult<std::string> Libgit2Service::diff(const std::string &repoPath,
                                            bool staged,
                                            const std::string &pathFilter) const
{
    std::string err;
    RepoPtr repo = openRepo(repoPath, err);
    if (!repo) return GitResult<std::string>::failure(std::move(err));

    git_diff_options opts = GIT_DIFF_OPTIONS_INIT;
    std::string normFilter;
    char *filterPtr = nullptr;
    if (!pathFilter.empty()) {
        normFilter = normalizeRelPath(pathFilter);
        filterPtr = normFilter.data();
        opts.pathspec.strings = &filterPtr;
        opts.pathspec.count = 1;
    }

    git_diff *diffRaw = nullptr;
    int rc = 0;
    if (staged) {
        TreePtr headTree;
        git_object *objRaw = nullptr;
        if (git_revparse_single(&objRaw, repo.get(), "HEAD^{tree}") == 0) {
            ObjectPtr obj(objRaw);
            git_tree *treeRaw = nullptr;
            if (git_tree_lookup(&treeRaw, repo.get(), git_object_id(obj.get())) == 0) {
                headTree.reset(treeRaw);
            }
        }
        rc = git_diff_tree_to_index(&diffRaw, repo.get(), headTree.get(), nullptr, &opts);
    } else {
        rc = git_diff_index_to_workdir(&diffRaw, repo.get(), nullptr, &opts);
    }

    if (rc != 0) {
        return GitResult<std::string>::failure(lastGitError(rc, "Failed to compute diff"));
    }
    DiffPtr diffObj(diffRaw);

    std::string patch;
    rc = git_diff_print(diffObj.get(), GIT_DIFF_FORMAT_PATCH, diffLineCallback, &patch);
    if (rc != 0) {
        return GitResult<std::string>::failure(lastGitError(rc, "git_diff_print failed"));
    }
    return GitResult<std::string>::success(std::move(patch));
}

GitResult<std::vector<GitCommitInfo>> Libgit2Service::log(const std::string &repoPath,
                                                          std::size_t maxCount) const
{
    std::string err;
    RepoPtr repo = openRepo(repoPath, err);
    if (!repo) return GitResult<std::vector<GitCommitInfo>>::failure(std::move(err));

    git_revwalk *walkRaw = nullptr;
    int rc = git_revwalk_new(&walkRaw, repo.get());
    if (rc != 0) {
        return GitResult<std::vector<GitCommitInfo>>::failure(lastGitError(rc, "git_revwalk_new failed"));
    }
    RevwalkPtr walk(walkRaw);
    git_revwalk_sorting(walk.get(), GIT_SORT_TOPOLOGICAL | GIT_SORT_TIME);

    rc = git_revwalk_push_head(walk.get());
    if (rc == GIT_EUNBORNBRANCH || rc == GIT_ENOTFOUND) {
        return GitResult<std::vector<GitCommitInfo>>::success({});
    }
    if (rc != 0) {
        return GitResult<std::vector<GitCommitInfo>>::failure(lastGitError(rc, "git_revwalk_push_head failed"));
    }

    std::vector<GitCommitInfo> commits;
    const std::size_t limit = (maxCount == 0) ? 30 : maxCount;
    commits.reserve(std::min<std::size_t>(limit, 64));

    git_oid oid{};
    while (commits.size() < limit && git_revwalk_next(&oid, walk.get()) == 0) {
        git_commit *commitRaw = nullptr;
        if (git_commit_lookup(&commitRaw, repo.get(), &oid) != 0) {
            continue;
        }
        CommitPtr c(commitRaw);
        GitCommitInfo info;
        info.oid = oidToString(&oid);
        info.shortOid = info.oid.substr(0, 7);
        const git_signature *author = git_commit_author(c.get());
        if (author) {
            info.author = author->name ? author->name : "";
            info.email = author->email ? author->email : "";
            info.timestamp = static_cast<std::int64_t>(author->when.time);
        }
        const char *summary = git_commit_summary(c.get());
        info.summary = summary ? summary : "";
        const unsigned int parentCount = git_commit_parentcount(c.get());
        info.parents.reserve(parentCount);
        for (unsigned int p = 0; p < parentCount; ++p) {
            const git_oid *poid = git_commit_parent_id(c.get(), p);
            if (poid) {
                info.parents.push_back(oidToString(poid));
            }
        }
        commits.push_back(std::move(info));
    }

    return GitResult<std::vector<GitCommitInfo>>::success(std::move(commits));
}

GitResult<std::vector<GitBranchInfo>> Libgit2Service::branches(const std::string &repoPath,
                                                               bool includeRemote) const
{
    std::string err;
    RepoPtr repo = openRepo(repoPath, err);
    if (!repo) return GitResult<std::vector<GitBranchInfo>>::failure(std::move(err));

    const git_branch_t filter = includeRemote ? GIT_BRANCH_ALL : GIT_BRANCH_LOCAL;
    git_branch_iterator *iterRaw = nullptr;
    const int rc = git_branch_iterator_new(&iterRaw, repo.get(), filter);
    if (rc != 0) {
        return GitResult<std::vector<GitBranchInfo>>::failure(lastGitError(rc, "git_branch_iterator_new failed"));
    }
    BranchIterPtr iter(iterRaw);

    std::vector<GitBranchInfo> out;
    git_reference *refRaw = nullptr;
    git_branch_t btype = GIT_BRANCH_LOCAL;
    while (git_branch_next(&refRaw, &btype, iter.get()) == 0) {
        RefPtr ref(refRaw);
        const char *name = nullptr;
        if (git_branch_name(&name, ref.get()) != 0 || !name) {
            continue;
        }
        GitBranchInfo info;
        info.name = name;
        info.isRemote = (btype == GIT_BRANCH_REMOTE);
        info.isHead = (git_branch_is_head(ref.get()) == 1);
        const git_oid *target = git_reference_target(ref.get());
        if (target) {
            info.targetOid = oidToString(target);
        } else {
            RefPtr resolved;
            git_reference *resRaw = nullptr;
            if (git_reference_resolve(&resRaw, ref.get()) == 0) {
                resolved.reset(resRaw);
                if (const git_oid *roid = git_reference_target(resolved.get())) {
                    info.targetOid = oidToString(roid);
                }
            }
        }
        out.push_back(std::move(info));
    }

    return GitResult<std::vector<GitBranchInfo>>::success(std::move(out));
}

GitResult<std::vector<GitWorktreeInfo>> Libgit2Service::worktrees(const std::string &repoPath) const
{
    std::string err;
    RepoPtr repo = openRepo(repoPath, err);
    if (!repo) return GitResult<std::vector<GitWorktreeInfo>>::failure(std::move(err));

    std::vector<GitWorktreeInfo> out;
    if (const char *workdir = git_repository_workdir(repo.get())) {
        GitWorktreeInfo mainWt;
        mainWt.name = "main";
        mainWt.path = workdir;
        mainWt.branch = readBranchName(repo.get());
        mainWt.isMain = true;
        mainWt.isLocked = false;
        out.push_back(std::move(mainWt));
    }

    StrArrayGuard names;
    if (git_worktree_list(&names.arr, repo.get()) == 0) {
        for (std::size_t i = 0; i < names.arr.count; ++i) {
            const char *name = names.arr.strings[i];
            if (!name) continue;
            git_worktree *wtRaw = nullptr;
            if (git_worktree_lookup(&wtRaw, repo.get(), name) != 0) {
                continue;
            }
            WorktreePtr wt(wtRaw);
            GitWorktreeInfo info;
            info.name = name;
            const char *wtPath = git_worktree_path(wt.get());
            info.path = wtPath ? wtPath : "";
            info.isMain = false;
            info.isLocked = (git_worktree_is_locked(nullptr, wt.get()) > 0);
            if (!info.path.empty()) {
                std::string subErr;
                if (RepoPtr wtRepo = openRepo(info.path, subErr)) {
                    info.branch = readBranchName(wtRepo.get());
                }
            }
            out.push_back(std::move(info));
        }
    }

    return GitResult<std::vector<GitWorktreeInfo>>::success(std::move(out));
}

GitResult<std::string> Libgit2Service::addWorktree(const std::string &repoPath,
                                                   const std::string &name,
                                                   const std::string &worktreePath,
                                                   const std::string &branch) const
{
    if (name.empty() || worktreePath.empty()) {
        return GitResult<std::string>::failure("Worktree name and path are required");
    }
    std::string err;
    RepoPtr repo = openRepo(repoPath, err);
    if (!repo) return GitResult<std::string>::failure(std::move(err));

    git_worktree_add_options opts = GIT_WORKTREE_ADD_OPTIONS_INIT;
    RefPtr branchRef;
    if (!branch.empty()) {
        git_reference *rawRef = nullptr;
        const std::string fullRef = branch.rfind("refs/", 0) == 0 ? branch : ("refs/heads/" + branch);
        if (git_reference_lookup(&rawRef, repo.get(), fullRef.c_str()) == 0) {
            branchRef.reset(rawRef);
            opts.ref = branchRef.get();
        }
    }

    git_worktree *wtRaw = nullptr;
    const int rc = git_worktree_add(&wtRaw, repo.get(), name.c_str(), worktreePath.c_str(), &opts);
    if (rc != 0) {
        return GitResult<std::string>::failure(lastGitError(rc, "git_worktree_add failed"));
    }
    WorktreePtr wt(wtRaw);
    const char *createdPath = git_worktree_path(wt.get());
    return GitResult<std::string>::success(createdPath ? std::string(createdPath) : worktreePath);
}

GitResult<bool> Libgit2Service::removeWorktree(const std::string &repoPath,
                                               const std::string &name,
                                               bool force) const
{
    if (name.empty()) {
        return GitResult<bool>::failure("Worktree name is required");
    }
    std::string err;
    RepoPtr repo = openRepo(repoPath, err);
    if (!repo) return GitResult<bool>::failure(std::move(err));

    git_worktree *wtRaw = nullptr;
    int rc = git_worktree_lookup(&wtRaw, repo.get(), name.c_str());
    if (rc != 0) {
        return GitResult<bool>::failure(lastGitError(rc, "git_worktree_lookup failed"));
    }
    WorktreePtr wt(wtRaw);

    std::string wtDir;
    if (const char *p = git_worktree_path(wt.get())) {
        wtDir = p;
    }

    if (!force && !wtDir.empty()) {
        std::string subErr;
        if (RepoPtr wtRepo = openRepo(wtDir, subErr)) {
            git_status_options stOpts = GIT_STATUS_OPTIONS_INIT;
            stOpts.show = GIT_STATUS_SHOW_INDEX_AND_WORKDIR;
            stOpts.flags = GIT_STATUS_OPT_INCLUDE_UNTRACKED |
                           GIT_STATUS_OPT_RECURSE_UNTRACKED_DIRS;
            git_status_list *stRaw = nullptr;
            if (git_status_list_new(&stRaw, wtRepo.get(), &stOpts) == 0) {
                StatusListPtr stList(stRaw);
                if (git_status_list_entrycount(stList.get()) > 0) {
                    return GitResult<bool>::failure(
                        "Worktree has uncommitted changes; pass force=true to remove");
                }
            }
        }
    }

    git_worktree_prune_options opts = GIT_WORKTREE_PRUNE_OPTIONS_INIT;
    opts.flags = GIT_WORKTREE_PRUNE_WORKING_TREE | GIT_WORKTREE_PRUNE_VALID;
    if (force) {
        opts.flags |= GIT_WORKTREE_PRUNE_LOCKED;
    }
    rc = git_worktree_prune(wt.get(), &opts);
    if (rc != 0) {
        return GitResult<bool>::failure(lastGitError(rc, "git_worktree_prune failed"));
    }
    if (force && !wtDir.empty()) {
        std::error_code ec;
        std::filesystem::remove_all(utf8Path(wtDir), ec);
    }
    return GitResult<bool>::success(true);
}

GitResult<bool> Libgit2Service::stageFile(const std::string &repoPath, const std::string &relPath) const
{
    if (relPath.empty()) {
        return GitResult<bool>::failure("File path is required");
    }
    std::string err;
    RepoPtr repo = openRepo(repoPath, err);
    if (!repo) return GitResult<bool>::failure(std::move(err));

    git_index *idxRaw = nullptr;
    int rc = git_repository_index(&idxRaw, repo.get());
    if (rc != 0) {
        return GitResult<bool>::failure(lastGitError(rc, "git_repository_index failed"));
    }
    IndexPtr idx(idxRaw);

    const std::string norm = normalizeRelPath(relPath);
    const char *workdir = git_repository_workdir(repo.get());
    const std::filesystem::path absPath = workdir ? (utf8Path(workdir) / utf8Path(norm)) : utf8Path(norm);
    std::error_code ec;
    const bool exists = std::filesystem::exists(absPath, ec) && !ec;
    unsigned int statusFlags = 0;
    const int statusRc = git_status_file(&statusFlags, repo.get(), norm.c_str());
    const bool wtDeleted = (statusRc == 0) && ((statusFlags & GIT_STATUS_WT_DELETED) != 0);

    if (wtDeleted || (!exists && !ec)) {
        rc = git_index_remove_bypath(idx.get(), norm.c_str());
    } else if (exists || statusRc == 0) {
        rc = git_index_add_bypath(idx.get(), norm.c_str());
    } else {
        return GitResult<bool>::failure("Failed to inspect file path: " + ec.message());
    }
    if (rc != 0) {
        return GitResult<bool>::failure(lastGitError(rc, "Failed to update index for file"));
    }
    rc = git_index_write(idx.get());
    if (rc != 0) {
        return GitResult<bool>::failure(lastGitError(rc, "git_index_write failed"));
    }
    return GitResult<bool>::success(true);
}

GitResult<bool> Libgit2Service::unstageFile(const std::string &repoPath, const std::string &relPath) const
{
    if (relPath.empty()) {
        return GitResult<bool>::failure("File path is required");
    }
    std::string err;
    RepoPtr repo = openRepo(repoPath, err);
    if (!repo) return GitResult<bool>::failure(std::move(err));

    std::string norm = normalizeRelPath(relPath);
    git_object *headObjRaw = nullptr;
    const int headRc = git_revparse_single(&headObjRaw, repo.get(), "HEAD");
    if (headRc == 0) {
        ObjectPtr headObj(headObjRaw);
        char *pathPtr = norm.data();
        git_strarray paths{&pathPtr, 1};
        const int rc = git_reset_default(repo.get(), headObj.get(), &paths);
        if (rc != 0) {
            return GitResult<bool>::failure(lastGitError(rc, "git_reset_default failed"));
        }
        return GitResult<bool>::success(true);
    }

    // Unborn HEAD: remove entry directly from index.
    git_index *idxRaw = nullptr;
    int rc = git_repository_index(&idxRaw, repo.get());
    if (rc != 0) {
        return GitResult<bool>::failure(lastGitError(rc, "git_repository_index failed"));
    }
    IndexPtr idx(idxRaw);
    rc = git_index_remove_bypath(idx.get(), norm.c_str());
    if (rc != 0) {
        return GitResult<bool>::failure(lastGitError(rc, "git_index_remove_bypath failed"));
    }
    rc = git_index_write(idx.get());
    if (rc != 0) {
        return GitResult<bool>::failure(lastGitError(rc, "git_index_write failed"));
    }
    return GitResult<bool>::success(true);
}

GitResult<std::string> Libgit2Service::commit(const std::string &repoPath,
                                              const std::string &message,
                                              const std::string &authorName,
                                              const std::string &authorEmail) const
{
    if (message.empty()) {
        return GitResult<std::string>::failure("Commit message is required");
    }
    std::string err;
    RepoPtr repo = openRepo(repoPath, err);
    if (!repo) return GitResult<std::string>::failure(std::move(err));

    git_index *idxRaw = nullptr;
    int rc = git_repository_index(&idxRaw, repo.get());
    if (rc != 0) {
        return GitResult<std::string>::failure(lastGitError(rc, "git_repository_index failed"));
    }
    IndexPtr idx(idxRaw);

    git_oid treeOid{};
    rc = git_index_write_tree(&treeOid, idx.get());
    if (rc != 0) {
        return GitResult<std::string>::failure(lastGitError(rc, "git_index_write_tree failed"));
    }
    git_tree *treeRaw = nullptr;
    rc = git_tree_lookup(&treeRaw, repo.get(), &treeOid);
    if (rc != 0) {
        return GitResult<std::string>::failure(lastGitError(rc, "git_tree_lookup failed"));
    }
    TreePtr tree(treeRaw);

    SignaturePtr sig;
    git_signature *sigRaw = nullptr;
    if (!authorName.empty() && !authorEmail.empty()) {
        rc = git_signature_now(&sigRaw, authorName.c_str(), authorEmail.c_str());
    } else if (git_signature_default(&sigRaw, repo.get()) == 0) {
        rc = 0;
    } else {
        const std::string name = authorName.empty() ? "Castor" : authorName;
        const std::string email = authorEmail.empty() ? "castor@local" : authorEmail;
        rc = git_signature_now(&sigRaw, name.c_str(), email.c_str());
    }
    if (rc != 0 || !sigRaw) {
        return GitResult<std::string>::failure(lastGitError(rc, "Failed to build commit signature"));
    }
    sig.reset(sigRaw);

    CommitPtr parent;
    git_oid parentOid{};
    const git_commit *parents[1] = {nullptr};
    std::size_t parentCount = 0;
    const int headRc = git_reference_name_to_id(&parentOid, repo.get(), "HEAD");
    if (headRc == 0) {
        git_commit *parentRaw = nullptr;
        if (git_commit_lookup(&parentRaw, repo.get(), &parentOid) == 0) {
            parent.reset(parentRaw);
            parents[0] = parent.get();
            parentCount = 1;

            git_tree *parentTreeRaw = nullptr;
            if (git_commit_tree(&parentTreeRaw, parent.get()) == 0) {
                TreePtr parentTree(parentTreeRaw);
                const git_oid *parentTreeOid = git_tree_id(parentTree.get());
                if (parentTreeOid && git_oid_equal(parentTreeOid, &treeOid)) {
                    return GitResult<std::string>::failure("Nothing to commit (no staged changes)");
                }
            }
        }
    } else if (git_index_entrycount(idx.get()) == 0) {
        return GitResult<std::string>::failure("Nothing to commit (no staged changes)");
    }

    git_oid commitOid{};
    rc = git_commit_create(
        &commitOid,
        repo.get(),
        "HEAD",
        sig.get(),
        sig.get(),
        "UTF-8",
        message.c_str(),
        tree.get(),
        parentCount,
        parents);
    if (rc != 0) {
        return GitResult<std::string>::failure(lastGitError(rc, "git_commit_create failed"));
    }
    return GitResult<std::string>::success(oidToString(&commitOid));
}

} // namespace castor::core

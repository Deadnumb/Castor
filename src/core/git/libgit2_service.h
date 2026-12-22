#pragma once

#include "core/json/json_value.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace castor::core {

template <typename T>
struct GitResult {
    bool ok = false;
    T value{};
    std::string error;

    static GitResult<T> success(T v)
    {
        GitResult<T> r;
        r.ok = true;
        r.value = std::move(v);
        return r;
    }

    static GitResult<T> failure(std::string err)
    {
        GitResult<T> r;
        r.ok = false;
        r.error = std::move(err);
        return r;
    }
};

struct GitStatusEntry {
    std::string path;
    std::string indexStatus;
    std::string worktreeStatus;
    bool staged = false;
    bool unstaged = false;
    bool untracked = false;
    bool conflicted = false;

    castor::json::JsonValue toJson() const;
};

struct GitCommitInfo {
    std::string oid;
    std::string shortOid;
    std::string author;
    std::string email;
    std::int64_t timestamp = 0;
    std::string summary;
    std::vector<std::string> parents;

    castor::json::JsonValue toJson() const;
};

struct GitBranchInfo {
    std::string name;
    bool isRemote = false;
    bool isHead = false;
    std::string targetOid;

    castor::json::JsonValue toJson() const;
};

struct GitWorktreeInfo {
    std::string name;
    std::string path;
    std::string branch;
    bool isMain = false;
    bool isLocked = false;

    castor::json::JsonValue toJson() const;
};

// Pure C++20 in-process libgit2 service for local Git operations without spawning git.exe.
// Thread-safe: each method opens its own libgit2 handles and manages lifecycle via RAII.
class Libgit2Service {
public:
    Libgit2Service();
    ~Libgit2Service();

    Libgit2Service(const Libgit2Service &) = delete;
    Libgit2Service &operator=(const Libgit2Service &) = delete;

    bool isGitRepo(const std::string &path, bool searchParents = true) const;
    GitResult<std::string> currentBranch(const std::string &repoPath) const;
    GitResult<std::vector<GitStatusEntry>> status(const std::string &repoPath) const;
    GitResult<std::string> diff(const std::string &repoPath,
                                bool staged = false,
                                const std::string &pathFilter = {}) const;
    GitResult<std::vector<GitCommitInfo>> log(const std::string &repoPath,
                                              std::size_t maxCount = 30) const;
    GitResult<std::vector<GitBranchInfo>> branches(const std::string &repoPath,
                                                   bool includeRemote = true) const;
    GitResult<std::vector<GitWorktreeInfo>> worktrees(const std::string &repoPath) const;
    GitResult<std::string> addWorktree(const std::string &repoPath,
                                       const std::string &name,
                                       const std::string &worktreePath,
                                       const std::string &branch = {}) const;
    GitResult<bool> removeWorktree(const std::string &repoPath,
                                   const std::string &name,
                                   bool force = false) const;
    GitResult<bool> stageFile(const std::string &repoPath, const std::string &relPath) const;
    GitResult<bool> stageAll(const std::string &repoPath) const;
    GitResult<bool> unstageFile(const std::string &repoPath, const std::string &relPath) const;
    GitResult<std::string> commit(const std::string &repoPath,
                                  const std::string &message,
                                  const std::string &authorName = {},
                                  const std::string &authorEmail = {},
                                  bool stageAllChanges = false) const;
};

} // namespace castor::core

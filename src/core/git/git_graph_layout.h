#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace castor::core::git_graph {

struct GitRefLabel {
    std::string name;
    std::string kind; // "head" | "local" | "remote" | "tag"
};

struct GitGraphCommitInput {
    std::string hash;
    std::string shortHash;
    std::vector<std::string> parentHashes;
    std::string subject;
    std::string author;
    std::string email;
    std::int64_t timestamp = 0;
    std::vector<GitRefLabel> refs;
};

struct GitGraphSegment {
    int fromCol = 0;
    int toCol = 0;
    int colorIndex = 0;
    std::string kind; // "pass" | "in" | "out"
};

struct GitGraphRow {
    std::string hash;
    std::string shortHash;
    std::vector<std::string> parentHashes;
    std::string subject;
    std::string author;
    std::string email;
    std::int64_t timestamp = 0;
    std::string relativeDate;
    std::vector<GitRefLabel> refs;
    int column = 0;
    int colorIndex = 0;
    bool isHead = false;
    bool isMerge = false;
    std::vector<int> activeLanes;
    std::vector<GitGraphSegment> segments;
};

struct GitGraphLayoutResult {
    std::vector<GitGraphRow> rows;
    int maxColumns = 0;
};

struct GitGraphSnapshot {
    std::vector<GitGraphRow> rows;
    int maxColumns = 0;
    std::string headBranch;
    std::string headHash;
    std::string error;
    bool ok = true;
};

struct GitChangedFile {
    std::string path;
    std::string oldPath;
    std::string status; // "A" | "M" | "D" | "R" | "C" | "T"
    int additions = 0;
    int deletions = 0;
};

struct GitDiffLine {
    std::string origin; // "+" | "-" | " " | "@" | "i"
    int oldLineNo = -1;
    int newLineNo = -1;
    std::string text;
};

struct GitActionResult {
    bool ok = false;
    std::string error;
};

// Formats a Unix timestamp relative to `nowUnixSeconds` (0 uses current wall clock).
std::string formatRelativeDate(std::int64_t timestamp, std::int64_t nowUnixSeconds = 0);

// Deterministic multi-branch swimlane topology layout over topologically sorted commits.
// Pure algorithm with zero I/O or libgit2 handles; safe to call on synthetic DAGs.
GitGraphLayoutResult computeGraphLayout(const std::vector<GitGraphCommitInput> &commits,
                                        std::int64_t nowUnixSeconds = 0);

// Walks HEAD, local branches, remote branches, and tags via libgit2 (topological + time sort).
GitGraphSnapshot loadCommitGraph(const std::string &repoPath, std::size_t maxCommits = 300);

// Returns changed files for `commitHash` relative to its first parent (or empty tree for root).
bool commitChangedFiles(const std::string &repoPath,
                        const std::string &commitHash,
                        std::vector<GitChangedFile> &outFiles,
                        std::string &outError);

// Returns structured unified diff hunks and lines for a single file in `commitHash`.
bool commitFileDiff(const std::string &repoPath,
                    const std::string &commitHash,
                    const std::string &filePath,
                    std::vector<GitDiffLine> &outLines,
                    std::string &outError);

// Safely checks out a local branch, remote ref, tag, or commit hash using GIT_CHECKOUT_SAFE.
GitActionResult checkoutRef(const std::string &repoPath, const std::string &refOrHash);

// Creates a new local branch at `targetHash` without overwriting existing branches.
GitActionResult createBranch(const std::string &repoPath,
                             const std::string &branchName,
                             const std::string &targetHash);

} // namespace castor::core::git_graph

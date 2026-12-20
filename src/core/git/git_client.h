#pragma once

#include <QString>
#include <QVariantList>

struct GitStatusSnapshot {
    QString branch;
    int dirtyCount = 0;
    QVariantList changedFiles;
    QVariantList commits;
};

/**
 * In-process native Git repository inspector and commit helper backed by libgit2.
 *
 * Performs local branch, worktree, status, commit history, and commit
 * operations directly inside the process without spawning git subprocesses.
 */
class GitClient {
public:
    static bool isGitRepo(const QString &repoPath);
    static QString readBranchDirect(const QString &repoPath);
    static QVariantList readWorktreesDirect(const QString &repoPath, const QString &mainBranch);
    static QVariantList listWorktreeEntries(const QString &repoPath, const QString &mainBranch);
    static QString ensureWorktree(const QString &repoPath,
                                  const QString &worktreeName,
                                  const QString &worktreesBaseDir,
                                  QString *outWorktreePath,
                                  bool *outCreated = nullptr);
    static GitStatusSnapshot readStatusAndLog(const QString &repoPath, int maxCommits = 15);
    static QString commitAllChanges(const QString &repoPath, const QString &message);
};

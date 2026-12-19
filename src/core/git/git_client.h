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
 * Performs local branch, worktree, status, diff, commit history, and commit
 * operations directly inside the process without spawning git subprocesses.
 */
class GitClient {
public:
    static QString resolveGitDir(const QString &repoPath);
    static QString readBranchDirect(const QString &repoPath);
    static QVariantList readWorktreesDirect(const QString &repoPath, const QString &mainBranch);
    static GitStatusSnapshot readStatusAndLog(const QString &repoPath, int maxCommits = 15);
    static QString readDiff(const QString &repoPath, bool staged = false, const QString &relPath = QString());
    static QString commitAllChanges(const QString &repoPath, const QString &message);
};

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
 * Lightweight native Git repository reader and commit helper using QtCore.
 *
 * Inspects `.git/HEAD` and `.git/worktrees/` directly without spawning child
 * processes, and runs bounded `QProcess` invocations with `GIT_TERMINAL_PROMPT=0`
 * and explicit argument lists (zero shell interpolation) for status, commit
 * history, and commits.
 */
class GitClient {
public:
    static QString resolveGitDir(const QString &repoPath);
    static QString readBranchDirect(const QString &repoPath);
    static QVariantList readWorktreesDirect(const QString &repoPath, const QString &mainBranch);
    static GitStatusSnapshot readStatusAndLog(const QString &repoPath, int maxCommits = 15);
    static QString commitAllChanges(const QString &repoPath, const QString &message);
};

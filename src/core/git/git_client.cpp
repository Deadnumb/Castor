#include "git_client.h"

#include "core/git/libgit2_service.h"

#include <QDir>
#include <QHash>
#include <QStringList>
#include <QVariantMap>
#include <QtGlobal>

namespace {

constexpr int kMaxGitChangedFiles = 200;

castor::core::Libgit2Service &gitService()
{
    static castor::core::Libgit2Service instance;
    return instance;
}

QString mapEntryStatus(const castor::core::GitStatusEntry &entry)
{
    if (entry.untracked) return QStringLiteral("?");
    if (entry.indexStatus == "R" || entry.worktreeStatus == "R") return QStringLiteral("R");
    if (entry.indexStatus == "A" || entry.worktreeStatus == "A") return QStringLiteral("A");
    if (entry.indexStatus == "D" || entry.worktreeStatus == "D") return QStringLiteral("D");
    return QStringLiteral("M");
}

QString sanitizeWorktreeSlug(const QString &raw)
{
    QString out;
    out.reserve(raw.size());
    bool lastDash = false;
    for (const QChar ch : raw.trimmed()) {
        if (ch.isLetterOrNumber() || ch == QLatin1Char('_') || ch == QLatin1Char('.')) {
            out.append(ch.toLower());
            lastDash = false;
        } else if (!lastDash && !out.isEmpty()) {
            out.append(QLatin1Char('-'));
            lastDash = true;
        }
    }
    while (out.endsWith(QLatin1Char('-')) || out.endsWith(QLatin1Char('.'))) {
        out.chop(1);
    }
    return out;
}

} // namespace

bool GitClient::isGitRepo(const QString &repoPath)
{
    return !repoPath.isEmpty() && gitService().isGitRepo(repoPath.toStdString(), false);
}

QString GitClient::readBranchDirect(const QString &repoPath)
{
    if (repoPath.isEmpty()) return QString();
    const auto res = gitService().currentBranch(repoPath.toStdString());
    if (!res.ok) return QString();
    return QString::fromStdString(res.value);
}

QVariantList GitClient::readWorktreesDirect(const QString &repoPath, const QString &mainBranch)
{
    QVariantList result;
    if (!mainBranch.isEmpty()) {
        result.append(mainBranch);
    }
    if (repoPath.isEmpty()) return result;

    const auto res = gitService().worktrees(repoPath.toStdString());
    if (!res.ok) return result;

    for (const auto &wt : res.value) {
        const QString branch = QString::fromStdString(wt.branch.empty() ? wt.name : wt.branch);
        if (!branch.isEmpty() && !result.contains(branch)) {
            result.append(branch);
        }
    }
    return result;
}

QVariantList GitClient::listWorktreeEntries(const QString &repoPath, const QString &mainBranch)
{
    QVariantList result;
    if (repoPath.isEmpty()) {
        return result;
    }

    const std::string repoStd = repoPath.toStdString();
    const auto res = gitService().worktrees(repoStd);
    if (!res.ok) {
        const QString cleanRepo = QDir::cleanPath(repoPath);
        if (!cleanRepo.isEmpty()) {
            const QString br = mainBranch.isEmpty() ? QStringLiteral("main") : mainBranch;
            result.append(QVariantMap{
                {QStringLiteral("name"), br},
                {QStringLiteral("branch"), br},
                {QStringLiteral("path"), cleanRepo},
                {QStringLiteral("isMain"), true},
            });
        }
        return result;
    }

    for (const auto &wt : res.value) {
        const QString wtPath = QDir::cleanPath(QString::fromStdString(wt.path));
        const QString wtBranch = QString::fromStdString(wt.branch);
        const QString wtDirName = QString::fromStdString(wt.name);
        const QString wtName = wt.isMain
            ? (wtBranch.isEmpty() ? (mainBranch.isEmpty() ? QStringLiteral("main") : mainBranch) : wtBranch)
            : (wtBranch.isEmpty() ? wtDirName : wtBranch);
        if (wtName.isEmpty() && wtPath.isEmpty()) continue;
        result.append(QVariantMap{
            {QStringLiteral("name"), wtName},
            {QStringLiteral("dirName"), wtDirName},
            {QStringLiteral("branch"), wtBranch.isEmpty() ? wtName : wtBranch},
            {QStringLiteral("path"), wtPath},
            {QStringLiteral("isMain"), wt.isMain},
        });
    }
    return result;
}

QString GitClient::ensureWorktree(const QString &repoPath,
                                  const QString &worktreeName,
                                  const QString &worktreesBaseDir,
                                  QString *outWorktreePath,
                                  bool *outCreated)
{
    if (outWorktreePath) outWorktreePath->clear();
    if (outCreated) *outCreated = false;

    const QString name = worktreeName.trimmed();
    if (repoPath.isEmpty() || name.isEmpty()) {
        return QStringLiteral("仓库路径和 Worktree 名称不能为空");
    }

    const std::string repoStd = repoPath.toStdString();
    if (!gitService().isGitRepo(repoStd)) {
        return QStringLiteral("当前目录不是 Git 仓库");
    }

    const auto existing = gitService().worktrees(repoStd);
    if (existing.ok) {
        for (const auto &wt : existing.value) {
            const QString wtName = QString::fromStdString(wt.name);
            const QString wtBranch = QString::fromStdString(wt.branch);
            const QString wtPath = QDir::cleanPath(QString::fromStdString(wt.path));
            const bool matched = wtName.compare(name, Qt::CaseInsensitive) == 0
                || wtBranch.compare(name, Qt::CaseInsensitive) == 0;
            if (matched && !wtPath.isEmpty() && QDir(wtPath).exists()) {
                if (outWorktreePath) *outWorktreePath = wtPath;
                if (outCreated) *outCreated = false;
                return QString();
            }
        }
    }

    const QString slug = sanitizeWorktreeSlug(name);
    if (slug.isEmpty()) {
        return QStringLiteral("Worktree 名称无效");
    }
    if (worktreesBaseDir.isEmpty()) {
        return QStringLiteral("Worktree 存储目录无效");
    }

    QDir baseDir(worktreesBaseDir);
    if (!baseDir.exists() && !QDir().mkpath(worktreesBaseDir)) {
        return QStringLiteral("无法创建 Worktree 目录");
    }

    const QString targetPath = QDir::cleanPath(baseDir.filePath(slug));
    const auto addRes = gitService().addWorktree(repoStd, slug.toStdString(), targetPath.toStdString(), name.toStdString());
    if (!addRes.ok) {
        return QString::fromStdString(addRes.error);
    }

    if (outWorktreePath) {
        *outWorktreePath = QDir::cleanPath(QString::fromStdString(addRes.value.empty() ? targetPath.toStdString() : addRes.value));
    }
    if (outCreated) *outCreated = true;
    return QString();
}

GitStatusSnapshot GitClient::readStatusAndLog(const QString &repoPath, int maxCommits)
{
    GitStatusSnapshot snap;
    if (repoPath.isEmpty()) return snap;

    const std::string repoStd = repoPath.toStdString();
    if (!gitService().isGitRepo(repoStd)) {
        return snap;
    }

    if (const auto branchRes = gitService().currentBranch(repoStd); branchRes.ok) {
        snap.branch = QString::fromStdString(branchRes.value);
    }

    if (const auto statusRes = gitService().status(repoStd); statusRes.ok) {
        for (const auto &entry : statusRes.value) {
            QString normPath = QString::fromStdString(entry.path);
            if (normPath.isEmpty()) continue;
            normPath.replace(QLatin1Char('\\'), QLatin1Char('/'));
            const QString trimmedPath = normPath.endsWith(QLatin1Char('/'))
                ? normPath.left(normPath.size() - 1)
                : normPath;
            const qsizetype slash = trimmedPath.lastIndexOf(QLatin1Char('/'));
            const QString name = (slash >= 0) ? trimmedPath.mid(slash + 1) : trimmedPath;
            const QString dir = (slash >= 0) ? trimmedPath.left(slash) : QString();

            ++snap.dirtyCount;
            if (snap.changedFiles.size() < kMaxGitChangedFiles) {
                snap.changedFiles.append(QVariantMap{
                    {QStringLiteral("path"), normPath},
                    {QStringLiteral("name"), name},
                    {QStringLiteral("dir"), dir},
                    {QStringLiteral("status"), mapEntryStatus(entry)},
                });
            }
        }
    }

    QHash<QString, QString> oidToRef;
    QString headOid;
    if (const auto branchList = gitService().branches(repoStd, true); branchList.ok) {
        for (const auto &br : branchList.value) {
            const QString oid = QString::fromStdString(br.targetOid);
            const QString name = QString::fromStdString(br.name);
            if (oid.isEmpty() || name.isEmpty()) continue;
            if (br.isHead) {
                headOid = oid;
                oidToRef.insert(oid, name);
            } else if (!oidToRef.contains(oid)) {
                oidToRef.insert(oid, name);
            }
        }
    }

    const int limit = qBound(1, maxCommits, 50);
    if (const auto logRes = gitService().log(repoStd, static_cast<std::size_t>(limit)); logRes.ok) {
        bool first = true;
        for (const auto &commit : logRes.value) {
            const QString fullOid = QString::fromStdString(commit.oid);
            const QString hash = QString::fromStdString(commit.shortOid);
            if (hash.isEmpty()) continue;

            const bool isHead = (!headOid.isEmpty() && fullOid == headOid) || (headOid.isEmpty() && first);
            first = false;
            QString refName = oidToRef.value(fullOid);
            if (isHead && refName.isEmpty()) {
                refName = snap.branch.isEmpty() ? QStringLiteral("HEAD") : snap.branch;
            }
            const int lane = (!isHead && !refName.isEmpty() && refName != snap.branch) ? 1 : 0;

            snap.commits.append(QVariantMap{
                {QStringLiteral("hash"), hash},
                {QStringLiteral("subject"), QString::fromStdString(commit.summary)},
                {QStringLiteral("refName"), refName},
                {QStringLiteral("isHead"), isHead},
                {QStringLiteral("lane"), lane},
            });
        }
    }

    return snap;
}

QString GitClient::commitAllChanges(const QString &repoPath, const QString &message)
{
    const QString trimmed = message.trimmed();
    if (trimmed.isEmpty()) {
        return QStringLiteral("请输入提交信息");
    }
    const std::string repoStd = repoPath.toStdString();
    if (repoPath.isEmpty() || !gitService().isGitRepo(repoStd)) {
        return QStringLiteral("当前目录不是 Git 仓库");
    }

    const auto commitRes = gitService().commit(repoStd, trimmed.toStdString(), {}, {}, true);
    if (!commitRes.ok) {
        return QString::fromStdString(commitRes.error);
    }
    return QString();
}

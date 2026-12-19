#include "git_client.h"

#include "core/git/libgit2_service.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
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

} // namespace

QString GitClient::resolveGitDir(const QString &repoPath)
{
    if (repoPath.isEmpty()) return QString();
    const QDir dir(repoPath);
    QString gitDirPath = dir.filePath(QStringLiteral(".git"));
    const QFileInfo gi(gitDirPath);
    if (!gi.exists()) return QString();

    if (gi.isFile()) {
        QFile gf(gitDirPath);
        if (gf.open(QIODevice::ReadOnly | QIODevice::Text)) {
            const QString line = QString::fromUtf8(gf.readLine()).trimmed();
            if (line.startsWith(QStringLiteral("gitdir:"))) {
                const QString target = line.mid(7).trimmed();
                gitDirPath = QFileInfo(target).isAbsolute() ? target : dir.filePath(target);
            }
        }
    }
    return QDir::cleanPath(gitDirPath);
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

QString GitClient::readDiff(const QString &repoPath, bool staged, const QString &relPath)
{
    if (repoPath.isEmpty()) return QString();
    const auto res = gitService().diff(repoPath.toStdString(), staged, relPath.toStdString());
    if (!res.ok) return QString();
    return QString::fromStdString(res.value);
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

    const auto statusRes = gitService().status(repoStd);
    if (!statusRes.ok) {
        return QString::fromStdString(statusRes.error);
    }
    for (const auto &entry : statusRes.value) {
        if (entry.path.empty()) continue;
        const auto stageRes = gitService().stageFile(repoStd, entry.path);
        if (!stageRes.ok) {
            return QString::fromStdString(stageRes.error);
        }
    }

    const auto commitRes = gitService().commit(repoStd, trimmed.toStdString());
    if (!commitRes.ok) {
        return QString::fromStdString(commitRes.error);
    }
    return QString();
}

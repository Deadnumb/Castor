#include "git_client.h"

#include "core/git/git_graph_layout.h"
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

QVariantMap GitClient::loadCommitGraph(const QString &repoPath, int maxCommits)
{
    QVariantMap out;
    if (repoPath.isEmpty()) {
        out.insert(QStringLiteral("ok"), false);
        out.insert(QStringLiteral("error"), QStringLiteral("Repository path is empty"));
        return out;
    }

    const int limit = qBound(1, maxCommits, 1000);
    const auto snap = castor::core::git_graph::loadCommitGraph(
        repoPath.toStdString(), static_cast<std::size_t>(limit));

    out.insert(QStringLiteral("ok"), snap.ok);
    out.insert(QStringLiteral("error"), QString::fromStdString(snap.error));
    out.insert(QStringLiteral("maxColumns"), snap.maxColumns);
    out.insert(QStringLiteral("headBranch"), QString::fromStdString(snap.headBranch));
    out.insert(QStringLiteral("headHash"), QString::fromStdString(snap.headHash));

    QVariantList rows;
    rows.reserve(static_cast<qsizetype>(snap.rows.size()));
    for (const auto &row : snap.rows) {
        QVariantList parents;
        parents.reserve(static_cast<qsizetype>(row.parentHashes.size()));
        for (const auto &p : row.parentHashes) {
            parents.append(QString::fromStdString(p));
        }

        QVariantList refs;
        refs.reserve(static_cast<qsizetype>(row.refs.size()));
        for (const auto &ref : row.refs) {
            refs.append(QVariantMap{
                {QStringLiteral("name"), QString::fromStdString(ref.name)},
                {QStringLiteral("kind"), QString::fromStdString(ref.kind)},
            });
        }

        QVariantList activeLanes;
        activeLanes.reserve(static_cast<qsizetype>(row.activeLanes.size()));
        for (int col : row.activeLanes) {
            activeLanes.append(col);
        }

        QVariantList segments;
        segments.reserve(static_cast<qsizetype>(row.segments.size()));
        for (const auto &seg : row.segments) {
            segments.append(QVariantMap{
                {QStringLiteral("fromCol"), seg.fromCol},
                {QStringLiteral("toCol"), seg.toCol},
                {QStringLiteral("colorIndex"), seg.colorIndex},
                {QStringLiteral("kind"), QString::fromStdString(seg.kind)},
            });
        }

        rows.append(QVariantMap{
            {QStringLiteral("commitHash"), QString::fromStdString(row.hash)},
            {QStringLiteral("shortHash"), QString::fromStdString(row.shortHash)},
            {QStringLiteral("parentHashes"), parents},
            {QStringLiteral("subject"), QString::fromStdString(row.subject)},
            {QStringLiteral("author"), QString::fromStdString(row.author)},
            {QStringLiteral("email"), QString::fromStdString(row.email)},
            {QStringLiteral("relativeDate"), QString::fromStdString(row.relativeDate)},
            {QStringLiteral("refs"), refs},
            {QStringLiteral("column"), row.column},
            {QStringLiteral("colorIndex"), row.colorIndex},
            {QStringLiteral("isHead"), row.isHead},
            {QStringLiteral("isMerge"), row.isMerge},
            {QStringLiteral("activeLanes"), activeLanes},
            {QStringLiteral("segments"), segments},
        });
    }
    out.insert(QStringLiteral("rows"), rows);
    return out;
}

QVariantList GitClient::commitChangedFiles(const QString &repoPath, const QString &commitHash, QString *outError)
{
    QVariantList result;
    if (outError) outError->clear();
    if (repoPath.isEmpty() || commitHash.isEmpty()) return result;

    std::vector<castor::core::git_graph::GitChangedFile> files;
    std::string err;
    if (!castor::core::git_graph::commitChangedFiles(repoPath.toStdString(), commitHash.toStdString(), files, err)) {
        if (outError) *outError = QString::fromStdString(err);
        return result;
    }

    result.reserve(static_cast<qsizetype>(files.size()));
    for (const auto &f : files) {
        const QString fullPath = QString::fromStdString(f.path);
        const qsizetype slash = fullPath.lastIndexOf(QLatin1Char('/'));
        const QString fileName = slash >= 0 ? fullPath.mid(slash + 1) : fullPath;
        const QString dirName = slash >= 0 ? fullPath.left(slash) : QString();
        result.append(QVariantMap{
            {QStringLiteral("path"), fullPath},
            {QStringLiteral("oldPath"), QString::fromStdString(f.oldPath)},
            {QStringLiteral("name"), fileName},
            {QStringLiteral("dir"), dirName},
            {QStringLiteral("status"), QString::fromStdString(f.status)},
            {QStringLiteral("additions"), f.additions},
            {QStringLiteral("deletions"), f.deletions},
        });
    }
    return result;
}

QVariantList GitClient::commitFileDiff(const QString &repoPath,
                                       const QString &commitHash,
                                       const QString &filePath,
                                       QString *outError)
{
    QVariantList result;
    if (outError) outError->clear();
    if (repoPath.isEmpty() || commitHash.isEmpty() || filePath.isEmpty()) return result;

    std::vector<castor::core::git_graph::GitDiffLine> lines;
    std::string err;
    if (!castor::core::git_graph::commitFileDiff(
            repoPath.toStdString(), commitHash.toStdString(), filePath.toStdString(), lines, err)) {
        if (outError) *outError = QString::fromStdString(err);
        return result;
    }

    result.reserve(static_cast<qsizetype>(lines.size()));
    for (const auto &line : lines) {
        result.append(QVariantMap{
            {QStringLiteral("origin"), QString::fromStdString(line.origin)},
            {QStringLiteral("oldLineNo"), line.oldLineNo},
            {QStringLiteral("newLineNo"), line.newLineNo},
            {QStringLiteral("text"), QString::fromStdString(line.text)},
        });
    }
    return result;
}

QString GitClient::checkoutRef(const QString &repoPath, const QString &refOrHash)
{
    const auto res = castor::core::git_graph::checkoutRef(repoPath.toStdString(), refOrHash.toStdString());
    return res.ok ? QString() : QString::fromStdString(res.error);
}

QString GitClient::createBranch(const QString &repoPath, const QString &branchName, const QString &targetHash)
{
    const auto res = castor::core::git_graph::createBranch(
        repoPath.toStdString(), branchName.toStdString(), targetHash.toStdString());
    return res.ok ? QString() : QString::fromStdString(res.error);
}

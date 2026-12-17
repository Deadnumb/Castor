#include "git_client.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QProcessEnvironment>
#include <QStringList>
#include <QVariantMap>
#include <QtGlobal>

namespace {

constexpr int kGitReadTimeoutMs = 1500;
constexpr int kGitWriteTimeoutMs = 15000;
constexpr int kMaxGitChangedFiles = 200;

struct GitCmdResult {
    bool ok = false;
    QByteArray stdoutBytes;
    QString stdoutText;
    QString stderrText;
    QString error;
};

GitCmdResult runGitCommand(const QString &workingDir, const QStringList &args, int timeoutMs)
{
    GitCmdResult res;
    if (workingDir.isEmpty() || !QDir(workingDir).exists()) {
        res.error = QStringLiteral("工作区目录不存在");
        return res;
    }

    QProcess proc;
    proc.setWorkingDirectory(workingDir);
    proc.setProgram(QStringLiteral("git"));

    QStringList fullArgs;
    fullArgs.reserve(args.size() + 2);
    fullArgs << QStringLiteral("-c") << QStringLiteral("core.quotepath=false");
    fullArgs.append(args);
    proc.setArguments(fullArgs);

    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("GIT_TERMINAL_PROMPT"), QStringLiteral("0"));
    proc.setProcessEnvironment(env);

    proc.start();
    if (!proc.waitForStarted(qMin(timeoutMs, 500))) {
        res.error = QStringLiteral("无法启动 git");
        return res;
    }
    if (!proc.waitForFinished(timeoutMs)) {
        proc.kill();
        proc.waitForFinished(200);
        res.error = QStringLiteral("Git 命令超时");
        return res;
    }

    res.stdoutBytes = proc.readAllStandardOutput();
    res.stdoutText = QString::fromUtf8(res.stdoutBytes);
    res.stderrText = QString::fromUtf8(proc.readAllStandardError());
    if (proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0) {
        const QString detail = res.stderrText.trimmed().isEmpty()
            ? res.stdoutText.trimmed()
            : res.stderrText.trimmed();
        res.error = detail.isEmpty() ? QStringLiteral("Git 命令执行失败") : detail.left(200);
        return res;
    }

    res.ok = true;
    return res;
}

QString mapPorcelainStatus(QChar x, QChar y)
{
    if (x == QLatin1Char('?') && y == QLatin1Char('?')) return QStringLiteral("?");
    if (x == QLatin1Char('R') || y == QLatin1Char('R')) return QStringLiteral("R");
    if (x == QLatin1Char('A') || y == QLatin1Char('A')) return QStringLiteral("A");
    if (x == QLatin1Char('D') || y == QLatin1Char('D')) return QStringLiteral("D");
    return QStringLiteral("M");
}

QString readHeadBranch(const QString &headFilePath)
{
    QFile headFile(headFilePath);
    if (!headFile.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return QString();
    }
    const QString head = QString::fromUtf8(headFile.readLine()).trimmed();
    const QString prefix = QStringLiteral("ref: refs/heads/");
    if (head.startsWith(prefix)) {
        return head.mid(prefix.size());
    }
    return head.left(7);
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
    const QString gitDirPath = resolveGitDir(repoPath);
    if (gitDirPath.isEmpty()) return QString();
    return readHeadBranch(QDir(gitDirPath).filePath(QStringLiteral("HEAD")));
}

QVariantList GitClient::readWorktreesDirect(const QString &repoPath, const QString &mainBranch)
{
    QVariantList result;
    if (!mainBranch.isEmpty()) {
        result.append(mainBranch);
    }

    const QString gitDirPath = resolveGitDir(repoPath);
    if (gitDirPath.isEmpty()) return result;

    // Linked worktrees store a `commondir` pointer back to the shared `.git` root
    // where sibling worktree metadata lives under `worktrees/`.
    QString commonGitDir = gitDirPath;
    QFile commonFile(QDir(gitDirPath).filePath(QStringLiteral("commondir")));
    if (commonFile.open(QIODevice::ReadOnly | QIODevice::Text)) {
        const QString rel = QString::fromUtf8(commonFile.readLine()).trimmed();
        if (!rel.isEmpty()) {
            commonGitDir = QFileInfo(rel).isAbsolute()
                ? QDir::cleanPath(rel)
                : QDir::cleanPath(QDir(gitDirPath).filePath(rel));
        }
    }

    QDir wtDir(QDir(commonGitDir).filePath(QStringLiteral("worktrees")));
    if (!wtDir.exists()) return result;

    const QStringList entries = wtDir.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QString &name : entries) {
        const QString parsed = readHeadBranch(wtDir.filePath(name + QStringLiteral("/HEAD")));
        const QString branch = parsed.isEmpty() ? name : parsed;
        if (!result.contains(branch)) {
            result.append(branch);
        }
    }
    return result;
}

GitStatusSnapshot GitClient::readStatusAndLog(const QString &repoPath, int maxCommits)
{
    GitStatusSnapshot snap;
    if (repoPath.isEmpty() || resolveGitDir(repoPath).isEmpty()) {
        return snap;
    }

    snap.branch = readBranchDirect(repoPath);

    const GitCmdResult statusRes = runGitCommand(
        repoPath,
        {QStringLiteral("--no-optional-locks"),
         QStringLiteral("status"),
         QStringLiteral("--porcelain=v1"),
         QStringLiteral("-z"),
         QStringLiteral("-uall")},
        kGitReadTimeoutMs);
    if (statusRes.ok) {
        const QList<QByteArray> records = statusRes.stdoutBytes.split('\0');
        for (qsizetype i = 0; i < records.size(); ++i) {
            const QByteArray &rec = records.at(i);
            if (rec.size() < 4) continue;

            const QChar x = QLatin1Char(rec.at(0));
            const QChar y = QLatin1Char(rec.at(1));
            QString normPath = QString::fromUtf8(rec.mid(3));
            // In `-z` porcelain v1, rename/copy entries are followed by an extra NUL-terminated source path.
            if (x == QLatin1Char('R') || x == QLatin1Char('C')
                || y == QLatin1Char('R') || y == QLatin1Char('C')) {
                ++i;
            }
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
                    {QStringLiteral("status"), mapPorcelainStatus(x, y)},
                });
            }
        }
    }

    const int limit = qBound(1, maxCommits, 50);
    const GitCmdResult logRes = runGitCommand(
        repoPath,
        {QStringLiteral("--no-optional-locks"),
         QStringLiteral("log"),
         QStringLiteral("-n"),
         QString::number(limit),
         QStringLiteral("--format=%h%x1f%s%x1f%D")},
        kGitReadTimeoutMs);
    if (logRes.ok) {
        const QStringList lines = logRes.stdoutText.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
        for (QString line : lines) {
            if (line.endsWith(QLatin1Char('\r'))) line.chop(1);
            const QStringList parts = line.split(QChar(0x1f));
            if (parts.isEmpty()) continue;
            const QString hash = parts.value(0).trimmed();
            if (hash.isEmpty()) continue;
            const QString subject = parts.value(1).trimmed();
            const QString refsRaw = parts.value(2).trimmed();

            bool isHead = false;
            QString refName;
            if (!refsRaw.isEmpty()) {
                const QStringList refs = refsRaw.split(QLatin1Char(','), Qt::SkipEmptyParts);
                for (const QString &rawRef : refs) {
                    const QString piece = rawRef.trimmed();
                    if (piece.startsWith(QLatin1String("HEAD -> "))) {
                        isHead = true;
                        refName = piece.mid(8).trimmed();
                    } else if (piece == QLatin1String("HEAD")) {
                        isHead = true;
                        if (refName.isEmpty()) refName = QStringLiteral("HEAD");
                    } else if (refName.isEmpty() && !piece.endsWith(QLatin1String("/HEAD"))) {
                        refName = piece.startsWith(QLatin1String("tag: "))
                            ? piece.mid(5).trimmed()
                            : piece;
                    }
                }
            }

            const int lane = (!isHead && !refName.isEmpty() && refName != snap.branch) ? 1 : 0;
            snap.commits.append(QVariantMap{
                {QStringLiteral("hash"), hash},
                {QStringLiteral("subject"), subject},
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
    if (repoPath.isEmpty() || resolveGitDir(repoPath).isEmpty()) {
        return QStringLiteral("当前目录不是 Git 仓库");
    }

    const GitCmdResult addRes = runGitCommand(
        repoPath,
        {QStringLiteral("add"), QStringLiteral("-A")},
        kGitWriteTimeoutMs);
    if (!addRes.ok) {
        return addRes.error;
    }

    const GitCmdResult commitRes = runGitCommand(
        repoPath,
        {QStringLiteral("commit"), QStringLiteral("-m"), trimmed},
        kGitWriteTimeoutMs);
    if (!commitRes.ok) {
        return commitRes.error;
    }
    return QString();
}

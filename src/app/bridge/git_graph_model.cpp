#include "git_graph_model.h"

#include "core/git/git_client.h"

#include <QClipboard>
#include <QGuiApplication>
#include <QMetaObject>
#include <QPointer>
#include <algorithm>
#include <thread>

namespace {

constexpr int kDefaultMaxGraphCommits = 300;

} // namespace

GitGraphModel::GitGraphModel(QObject *parent)
    : QAbstractListModel(parent)
{
}

GitGraphModel::~GitGraphModel()
{
    m_loadGeneration.fetch_add(1, std::memory_order_relaxed);
    m_diffGeneration.fetch_add(1, std::memory_order_relaxed);
}

int GitGraphModel::rowCount(const QModelIndex &parent) const
{
    if (parent.isValid()) return 0;
    return static_cast<int>(m_rows.size());
}

QVariant GitGraphModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_rows.size()) {
        return QVariant();
    }
    const QVariantMap row = m_rows.at(index.row()).toMap();
    switch (role) {
    case CommitHashRole: return row.value(QStringLiteral("commitHash"));
    case ShortHashRole: return row.value(QStringLiteral("shortHash"));
    case ParentHashesRole: return row.value(QStringLiteral("parentHashes"));
    case SubjectRole: return row.value(QStringLiteral("subject"));
    case AuthorRole: return row.value(QStringLiteral("author"));
    case EmailRole: return row.value(QStringLiteral("email"));
    case RelativeDateRole: return row.value(QStringLiteral("relativeDate"));
    case RefsRole: return row.value(QStringLiteral("refs"));
    case ColumnRole: return row.value(QStringLiteral("column"));
    case ColorIndexRole: return row.value(QStringLiteral("colorIndex"));
    case IsHeadRole: return row.value(QStringLiteral("isHead"));
    case IsMergeRole: return row.value(QStringLiteral("isMerge"));
    case ActiveLanesRole: return row.value(QStringLiteral("activeLanes"));
    case SegmentsRole: return row.value(QStringLiteral("segments"));
    default: return QVariant();
    }
}

QHash<int, QByteArray> GitGraphModel::roleNames() const
{
    return {
        {CommitHashRole, "commitHash"},
        {ShortHashRole, "shortHash"},
        {ParentHashesRole, "parentHashes"},
        {SubjectRole, "subject"},
        {AuthorRole, "author"},
        {EmailRole, "email"},
        {RelativeDateRole, "relativeDate"},
        {RefsRole, "refs"},
        {ColumnRole, "column"},
        {ColorIndexRole, "colorIndex"},
        {IsHeadRole, "isHead"},
        {IsMergeRole, "isMerge"},
        {ActiveLanesRole, "activeLanes"},
        {SegmentsRole, "segments"},
    };
}

void GitGraphModel::setRepoPath(const QString &path)
{
    if (m_repoPath == path) return;
    m_repoPath = path;
    emit repoPathChanged();
    clearSelection();
    clearStatus();
    refresh();
}

void GitGraphModel::setFilterText(const QString &text)
{
    if (m_filterText == text) return;
    m_filterText = text;
    emit filterTextChanged();
    applyFilter();
}

void GitGraphModel::refresh()
{
    const std::uint64_t gen = m_loadGeneration.fetch_add(1, std::memory_order_relaxed) + 1;
    if (m_repoPath.isEmpty()) {
        m_loading = false;
        m_allRows.clear();
        m_headBranch.clear();
        m_maxColumns = 1;
        applyFilter();
        emit loadingChanged();
        emit graphChanged();
        return;
    }

    m_loading = true;
    emit loadingChanged();

    const QString targetRepo = m_repoPath;
    QPointer<GitGraphModel> self(this);
    std::thread([self, targetRepo, gen]() {
        const QVariantMap snap = GitClient::loadCommitGraph(targetRepo, kDefaultMaxGraphCommits);
        if (!self) return;
        QMetaObject::invokeMethod(self, [self, snap, gen]() {
            if (!self || self->m_loadGeneration.load(std::memory_order_relaxed) != gen) {
                return;
            }
            self->m_loading = false;
            emit self->loadingChanged();

            if (!snap.value(QStringLiteral("ok")).toBool()) {
                self->m_allRows.clear();
                self->m_headBranch.clear();
                self->m_maxColumns = 1;
                self->setError(snap.value(QStringLiteral("error")).toString());
            } else {
                self->m_allRows = snap.value(QStringLiteral("rows")).toList();
                self->m_headBranch = snap.value(QStringLiteral("headBranch")).toString();
                self->m_maxColumns = std::max(1, snap.value(QStringLiteral("maxColumns")).toInt());
                if (!self->m_errorMessage.isEmpty()) {
                    self->m_errorMessage.clear();
                    emit self->statusChanged();
                }
            }
            self->applyFilter();
            emit self->graphChanged();
        }, Qt::QueuedConnection);
    }).detach();
}

void GitGraphModel::selectCommit(const QString &commitHash)
{
    if (commitHash.isEmpty()) {
        clearSelection();
        return;
    }

    QVariantMap found;
    for (const QVariant &v : m_allRows) {
        const QVariantMap row = v.toMap();
        if (row.value(QStringLiteral("commitHash")).toString() == commitHash) {
            found = row;
            break;
        }
    }

    m_selectedCommitHash = commitHash;
    m_selectedCommitShortHash = found.value(QStringLiteral("shortHash"), commitHash.left(7)).toString();
    m_selectedCommitSubject = found.value(QStringLiteral("subject")).toString();
    m_selectedCommitAuthor = found.value(QStringLiteral("author")).toString();
    m_selectedCommitDate = found.value(QStringLiteral("relativeDate")).toString();
    m_selectedCommitFiles.clear();
    m_selectedFilePath.clear();
    m_selectedFileDiffLines.clear();
    emit selectionChanged();
    emit diffChanged();

    if (m_repoPath.isEmpty()) return;

    const std::uint64_t gen = m_diffGeneration.fetch_add(1, std::memory_order_relaxed) + 1;
    const QString targetRepo = m_repoPath;
    QPointer<GitGraphModel> self(this);
    std::thread([self, targetRepo, commitHash, gen]() {
        QString err;
        const QVariantList files = GitClient::commitChangedFiles(targetRepo, commitHash, &err);
        QString firstPath;
        QVariantList firstDiff;
        if (!files.isEmpty()) {
            firstPath = files.first().toMap().value(QStringLiteral("path")).toString();
            firstDiff = GitClient::commitFileDiff(targetRepo, commitHash, firstPath, &err);
        }
        if (!self) return;
        QMetaObject::invokeMethod(self, [self, files, firstPath, firstDiff, err, gen]() {
            if (!self || self->m_diffGeneration.load(std::memory_order_relaxed) != gen) {
                return;
            }
            if (!err.isEmpty()) {
                self->setError(err);
            }
            self->m_selectedCommitFiles = files;
            self->m_selectedFilePath = firstPath;
            self->m_selectedFileDiffLines = firstDiff;
            emit self->selectionChanged();
            emit self->diffChanged();
        }, Qt::QueuedConnection);
    }).detach();
}

void GitGraphModel::clearSelection()
{
    m_diffGeneration.fetch_add(1, std::memory_order_relaxed);
    if (m_selectedCommitHash.isEmpty() && m_selectedCommitFiles.isEmpty() && m_selectedFilePath.isEmpty()) {
        return;
    }
    m_selectedCommitHash.clear();
    m_selectedCommitShortHash.clear();
    m_selectedCommitSubject.clear();
    m_selectedCommitAuthor.clear();
    m_selectedCommitDate.clear();
    m_selectedCommitFiles.clear();
    m_selectedFilePath.clear();
    m_selectedFileDiffLines.clear();
    emit selectionChanged();
    emit diffChanged();
}

void GitGraphModel::selectFile(const QString &filePath)
{
    if (m_repoPath.isEmpty() || m_selectedCommitHash.isEmpty() || filePath.isEmpty()) {
        return;
    }
    m_selectedFilePath = filePath;
    m_selectedFileDiffLines.clear();
    emit diffChanged();

    const std::uint64_t gen = m_diffGeneration.fetch_add(1, std::memory_order_relaxed) + 1;
    const QString targetRepo = m_repoPath;
    const QString targetHash = m_selectedCommitHash;
    QPointer<GitGraphModel> self(this);
    std::thread([self, targetRepo, targetHash, filePath, gen]() {
        QString err;
        const QVariantList diff = GitClient::commitFileDiff(targetRepo, targetHash, filePath, &err);
        if (!self) return;
        QMetaObject::invokeMethod(self, [self, filePath, diff, err, gen]() {
            if (!self || self->m_diffGeneration.load(std::memory_order_relaxed) != gen) {
                return;
            }
            if (!err.isEmpty()) {
                self->setError(err);
            }
            self->m_selectedFilePath = filePath;
            self->m_selectedFileDiffLines = diff;
            emit self->diffChanged();
        }, Qt::QueuedConnection);
    }).detach();
}

bool GitGraphModel::checkoutRef(const QString &refOrHash)
{
    const QString target = refOrHash.trimmed();
    if (m_repoPath.isEmpty() || target.isEmpty()) {
        setError(QStringLiteral("Target ref is empty"));
        return false;
    }
    const QString err = GitClient::checkoutRef(m_repoPath, target);
    if (!err.isEmpty()) {
        setError(err);
        return false;
    }
    setStatus(QStringLiteral("Checked out %1").arg(target));
    emit repoMutated();
    refresh();
    return true;
}

QVariantMap GitGraphModel::loadCommitSnapshot(const QString &repoPath, const QString &commitHash) const
{
    const QString targetRepo = repoPath.trimmed().isEmpty() ? m_repoPath : repoPath.trimmed();
    const QString targetHash = commitHash.trimmed();
    QVariantMap out{
        {QStringLiteral("hash"), targetHash},
        {QStringLiteral("shortHash"), targetHash.left(7)},
        {QStringLiteral("subject"), QString()},
        {QStringLiteral("author"), QString()},
        {QStringLiteral("relativeDate"), QString()},
        {QStringLiteral("files"), QVariantList{}},
        {QStringLiteral("firstFilePath"), QString()},
        {QStringLiteral("firstFileDiffLines"), QVariantList{}},
        {QStringLiteral("error"), QString()},
    };
    if (targetRepo.isEmpty() || targetHash.isEmpty()) return out;

    for (const QVariant &v : m_allRows) {
        const QVariantMap row = v.toMap();
        if (row.value(QStringLiteral("commitHash")).toString() == targetHash) {
            out.insert(QStringLiteral("shortHash"), row.value(QStringLiteral("shortHash"), targetHash.left(7)).toString());
            out.insert(QStringLiteral("subject"), row.value(QStringLiteral("subject")).toString());
            out.insert(QStringLiteral("author"), row.value(QStringLiteral("author")).toString());
            out.insert(QStringLiteral("relativeDate"), row.value(QStringLiteral("relativeDate")).toString());
            break;
        }
    }

    QString err;
    const QVariantList files = GitClient::commitChangedFiles(targetRepo, targetHash, &err);
    out.insert(QStringLiteral("files"), files);
    if (!files.isEmpty()) {
        const QString firstPath = files.first().toMap().value(QStringLiteral("path")).toString();
        out.insert(QStringLiteral("firstFilePath"), firstPath);
        out.insert(QStringLiteral("firstFileDiffLines"), GitClient::commitFileDiff(targetRepo, targetHash, firstPath, &err));
    }
    if (!err.isEmpty()) out.insert(QStringLiteral("error"), err);
    return out;
}

QVariantList GitGraphModel::loadCommitFileDiff(const QString &repoPath, const QString &commitHash, const QString &filePath) const
{
    const QString targetRepo = repoPath.trimmed().isEmpty() ? m_repoPath : repoPath.trimmed();
    if (targetRepo.isEmpty() || commitHash.trimmed().isEmpty() || filePath.trimmed().isEmpty()) {
        return {};
    }
    QString err;
    return GitClient::commitFileDiff(targetRepo, commitHash.trimmed(), filePath.trimmed(), &err);
}

bool GitGraphModel::createBranch(const QString &branchName, const QString &targetHash)
{
    const QString name = branchName.trimmed();
    const QString target = targetHash.trimmed();
    if (m_repoPath.isEmpty() || name.isEmpty() || target.isEmpty()) {
        setError(QStringLiteral("Branch name and target commit are required"));
        return false;
    }
    const QString err = GitClient::createBranch(m_repoPath, name, target);
    if (!err.isEmpty()) {
        setError(err);
        return false;
    }
    setStatus(QStringLiteral("Created branch %1").arg(name));
    emit repoMutated();
    refresh();
    return true;
}

void GitGraphModel::copyToClipboard(const QString &text) const
{
    if (QClipboard *cb = QGuiApplication::clipboard()) {
        cb->setText(text);
    }
}

void GitGraphModel::clearStatus()
{
    if (m_errorMessage.isEmpty() && m_statusMessage.isEmpty()) return;
    m_errorMessage.clear();
    m_statusMessage.clear();
    emit statusChanged();
}

void GitGraphModel::applyFilter()
{
    const QString needle = m_filterText.trimmed().toLower();
    QVariantList filtered;
    if (needle.isEmpty()) {
        filtered = m_allRows;
    } else {
        filtered.reserve(m_allRows.size());
        for (const QVariant &v : m_allRows) {
            const QVariantMap row = v.toMap();
            if (matchesFilter(row, needle)) {
                filtered.append(v);
            }
        }
    }

    beginResetModel();
    m_rows = std::move(filtered);
    endResetModel();
    emit countChanged();
}

bool GitGraphModel::matchesFilter(const QVariantMap &row, const QString &needle) const
{
    if (row.value(QStringLiteral("subject")).toString().toLower().contains(needle)) return true;
    if (row.value(QStringLiteral("author")).toString().toLower().contains(needle)) return true;
    if (row.value(QStringLiteral("shortHash")).toString().toLower().contains(needle)) return true;
    if (row.value(QStringLiteral("commitHash")).toString().toLower().contains(needle)) return true;
    const QVariantList refs = row.value(QStringLiteral("refs")).toList();
    for (const QVariant &r : refs) {
        if (r.toMap().value(QStringLiteral("name")).toString().toLower().contains(needle)) {
            return true;
        }
    }
    return false;
}

void GitGraphModel::setError(const QString &err)
{
    m_statusMessage.clear();
    m_errorMessage = err;
    emit statusChanged();
}

void GitGraphModel::setStatus(const QString &msg)
{
    m_errorMessage.clear();
    m_statusMessage = msg;
    emit statusChanged();
}

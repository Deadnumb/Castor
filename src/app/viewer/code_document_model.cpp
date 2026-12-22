#include "app/viewer/code_document_model.h"

#include "platform/fs/atomic_file.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QMetaObject>

#include <algorithm>
#include <filesystem>
#include <limits>
#include <string>
#include <string_view>

namespace {

// Cap full-AST upfront parsing so multi-hundred-megabyte logs open instantaneously.
constexpr std::uint64_t kMaxFullParseBytes = 8ull * 1024ull * 1024ull;
constexpr int kHtmlCacheCapacity = 512;

QString normalizeComparablePath(const QString &path)
{
    return QDir::cleanPath(QDir::fromNativeSeparators(QFileInfo(path).absoluteFilePath())).toLower();
}

} // namespace

CodeDocumentModel::CodeDocumentModel(QObject *parent)
    : QAbstractListModel(parent)
    , m_mmap(castor::fs::createMmapFile())
    , m_watcher(castor::fs::createDirWatcher(80))
    , m_htmlCache(kHtmlCacheCapacity)
{
}

CodeDocumentModel::~CodeDocumentModel()
{
    stopWatcher();
}

int CodeDocumentModel::rowCount(const QModelIndex &parent) const
{
    if (parent.isValid() || m_mmap->isBinary()) {
        return 0;
    }
    return m_cachedLineCount;
}

int CodeDocumentModel::lineCount() const
{
    if (!m_mmap->isOpen() || m_mmap->isBinary()) {
        return 0;
    }
    return m_cachedLineCount;
}

QHash<int, QByteArray> CodeDocumentModel::roleNames() const
{
    return {
        {LineNumberRole, QByteArrayLiteral("lineNumber")},
        {RawTextRole, QByteArrayLiteral("rawText")},
        {HighlightedHtmlRole, QByteArrayLiteral("highlightedHtml")},
        {IsHighlightedLineRole, QByteArrayLiteral("isHighlightedLine")},
    };
}

QVariant CodeDocumentModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || m_mmap->isBinary()) {
        return {};
    }
    const int row = index.row();
    if (row < 0 || row >= m_cachedLineCount) {
        return {};
    }

    switch (role) {
    case LineNumberRole:
        return row + 1;
    case RawTextRole:
        return rawLineText(row);
    case HighlightedHtmlRole: {
        if (const QString *cached = m_htmlCache.object(row)) {
            return *cached;
        }
        const QString rendered = renderLineHtml(row);
        m_htmlCache.insert(row, new QString(rendered));
        return rendered;
    }
    case IsHighlightedLineRole:
        return (m_activeHighlightLine > 0 && m_activeHighlightLine == row + 1);
    default:
        return {};
    }
}

void CodeDocumentModel::setEditable(bool editable)
{
    if (m_editable == editable) {
        return;
    }
    m_editable = editable;
    emit editableChanged();
}

bool CodeDocumentModel::openFile(const QString &path)
{
    if (path.trimmed().isEmpty()) {
        beginResetModel();
        stopWatcher();
        m_mmap->close();
        m_highlighter.clear();
        m_editHighlighter.clear();
        m_edits.clear();
        m_lineBuffer.clear();
        m_useLineBuffer = false;
        m_htmlCache.clear();
        m_filePath.clear();
        m_languageId.clear();
        m_hasHighlightTree = false;
        m_usesCrLf = false;
        m_hasTrailingNewline = false;
        m_cachedLineCount = 0;
        m_activeHighlightLine = 0;
        m_loadedMtimeMs = -1;
        m_loadedFileSize = -1;
        setErrorMessage(QString());
        setExternalConflict(false);
        setEditable(true);
        setDirtyFlag(false);
        endResetModel();
        emit fileChanged();
        emit activeHighlightLineChanged();
        return false;
    }
    return loadInternal(QFileInfo(path).absoluteFilePath(), true);
}

void CodeDocumentModel::reload()
{
    if (m_filePath.isEmpty()) {
        return;
    }
    loadInternal(m_filePath, false);
}

void CodeDocumentModel::clearError()
{
    setErrorMessage(QString());
    setExternalConflict(false);
}

bool CodeDocumentModel::hasExternalModification(const QString &path) const
{
    if (m_loadedMtimeMs < 0) {
        return false;
    }
    QFileInfo cur(path);
    cur.refresh();
    if (!cur.exists()) {
        return false;
    }
    return cur.lastModified().toMSecsSinceEpoch() != m_loadedMtimeMs ||
           cur.size() != m_loadedFileSize;
}

bool CodeDocumentModel::loadInternal(const QString &path, bool restartWatcher)
{
    beginResetModel();
    m_htmlCache.clear();
    m_edits.clear();
    m_lineBuffer.clear();
    m_useLineBuffer = false;
    m_hasHighlightTree = false;
    m_highlighter.clear();
    m_cachedLineCount = 0;
    m_usesCrLf = false;
    m_hasTrailingNewline = false;

    // Record stat metadata before reading so any concurrent write is flagged as a conflict on save.
    QFileInfo statInfo(path);
    statInfo.refresh();
    const qint64 nextMtimeMs = statInfo.exists() ? statInfo.lastModified().toMSecsSinceEpoch() : -1;
    const qint64 nextFileSize = statInfo.exists() ? statInfo.size() : -1;

    std::string err;
    const std::filesystem::path fsPath(path.toStdWString());
    if (!m_mmap->open(fsPath, false, &err)) {
        m_filePath = path;
        m_languageId.clear();
        m_loadedMtimeMs = -1;
        m_loadedFileSize = -1;
        setErrorMessage(QString::fromStdString(err));
        setExternalConflict(false);
        setEditable(false);
        setDirtyFlag(false);
        endResetModel();
        emit fileChanged();
        return false;
    }

    m_filePath = path;
    m_loadedMtimeMs = nextMtimeMs;
    m_loadedFileSize = nextFileSize;
    m_usesCrLf = m_mmap->hasCrLf();
    m_hasTrailingNewline = m_mmap->endsWithNewline();
    m_cachedLineCount = m_mmap->isBinary()
        ? 0
        : static_cast<int>(std::min<std::size_t>(
              m_mmap->lineCount(), static_cast<std::size_t>(std::numeric_limits<int>::max())));

    const std::string detected = castor::text::TreeSitterHighlighter::detectLanguageFromPath(fsPath);
    m_languageId = detected.empty() ? QStringLiteral("text") : QString::fromStdString(detected);
    reparseIfEligible();
    setErrorMessage(QString());
    setExternalConflict(false);
    setEditable(!m_mmap->isBinary());
    setDirtyFlag(false);
    endResetModel();

    if (restartWatcher) {
        startWatcherForFile(path);
    }
    emit fileChanged();
    return true;
}

void CodeDocumentModel::reparseIfEligible()
{
    m_hasHighlightTree = false;
    m_highlighter.clear();
    if (!m_mmap->isOpen() || m_mmap->isBinary() || m_mmap->sizeBytes() == 0) {
        return;
    }
    if (m_mmap->sizeBytes() > kMaxFullParseBytes) {
        return;
    }
    const std::string lang = m_languageId.toStdString();
    if (!castor::text::TreeSitterHighlighter::hasLanguage(lang)) {
        return;
    }
    m_hasHighlightTree = m_highlighter.parse(lang, m_mmap->contentView());
}

void CodeDocumentModel::startWatcherForFile(const QString &path)
{
    const QString dirPath = QFileInfo(path).absolutePath();
    if (dirPath == m_watchedDir && m_watcher->isRunning()) {
        return;
    }
    stopWatcher();
    if (dirPath.isEmpty() || !QDir(dirPath).exists()) {
        return;
    }
    m_watchedDir = dirPath;
    const QString expectedNorm = normalizeComparablePath(path);
    const QString expectedDirNorm = normalizeComparablePath(dirPath);

    m_watcher->setErrorCallback([this](const std::string &errMsg) {
        const QString msg = QString::fromStdString(errMsg);
        QMetaObject::invokeMethod(
            this,
            [this, msg]() {
                setErrorMessage(QStringLiteral("File watcher stopped: %1").arg(msg));
            },
            Qt::QueuedConnection);
    });

    std::string watchErr;
    const bool started = m_watcher->start(
        std::filesystem::path(dirPath.toStdWString()),
        [this, expectedNorm, expectedDirNorm](const std::vector<castor::fs::FileChangeEvent> &events) {
            bool matched = false;
            for (const auto &ev : events) {
                const QString evNorm = normalizeComparablePath(QString::fromStdWString(ev.path.wstring()));
                if (evNorm == expectedNorm || evNorm == expectedDirNorm) {
                    matched = true;
                    break;
                }
            }
            if (!matched) {
                return;
            }
            QMetaObject::invokeMethod(
                this,
                [this]() {
                    if (m_ignoreNextReload) {
                        m_ignoreNextReload = false;
                        return;
                    }
                    if (m_filePath.isEmpty()) {
                        return;
                    }
                    if (!m_dirty) {
                        reload();
                    } else if (hasExternalModification(m_filePath)) {
                        setExternalConflict(true);
                        setErrorMessage(QStringLiteral("File changed on disk. Reload or click Force Save."));
                    }
                },
                Qt::QueuedConnection);
        },
        &watchErr,
        false);
    if (!started && !watchErr.empty()) {
        setErrorMessage(QStringLiteral("File watcher failed to start: %1").arg(QString::fromStdString(watchErr)));
    }
}

void CodeDocumentModel::stopWatcher()
{
    m_watcher->setErrorCallback(nullptr);
    m_watcher->stop();
    m_watchedDir.clear();
}

void CodeDocumentModel::scrollToLine(int line, int col)
{
    const int total = lineCount();
    if (total <= 0) {
        return;
    }
    const int clampedLine = std::clamp(line, 1, total);
    const int prevLine = m_activeHighlightLine;
    m_activeHighlightLine = clampedLine;

    if (prevLine >= 1 && prevLine <= total) {
        const QModelIndex prevIdx = index(prevLine - 1, 0);
        emit dataChanged(prevIdx, prevIdx, {IsHighlightedLineRole});
    }
    const QModelIndex curIdx = index(clampedLine - 1, 0);
    emit dataChanged(curIdx, curIdx, {IsHighlightedLineRole});
    emit activeHighlightLineChanged();
    emit scrollRequested(clampedLine - 1, std::max(0, col));
}

void CodeDocumentModel::clearHighlightLine()
{
    if (m_activeHighlightLine == 0) {
        return;
    }
    const int prevLine = m_activeHighlightLine;
    m_activeHighlightLine = 0;
    const int total = lineCount();
    if (prevLine >= 1 && prevLine <= total) {
        const QModelIndex prevIdx = index(prevLine - 1, 0);
        emit dataChanged(prevIdx, prevIdx, {IsHighlightedLineRole});
    }
    emit activeHighlightLineChanged();
}

void CodeDocumentModel::setLineText(int lineIndex, const QString &text)
{
    if (!m_editable || m_mmap->isBinary() || lineIndex < 0) {
        return;
    }
    const int oldCount = m_cachedLineCount;
    const bool grows = lineIndex >= oldCount;
    if (grows) {
        beginInsertRows(QModelIndex(), oldCount, lineIndex);
    }

    QString sanitized = text;
    sanitized.remove(QLatin1Char('\r'));
    sanitized.remove(QLatin1Char('\n'));

    if (m_useLineBuffer) {
        if (grows) {
            m_lineBuffer.resize(lineIndex + 1);
        }
        m_lineBuffer[lineIndex] = sanitized;
    } else {
        const int origCount = originalLineCount();
        if (lineIndex < origCount) {
            const std::string_view origView = m_mmap->lineView(static_cast<std::size_t>(lineIndex));
            const QString origText = QString::fromUtf8(origView.data(), static_cast<int>(origView.size()));
            if (sanitized == origText) {
                m_edits.remove(lineIndex);
            } else {
                m_edits.insert(lineIndex, sanitized);
            }
        } else {
            m_edits.insert(lineIndex, sanitized);
        }
    }

    m_htmlCache.remove(lineIndex);
    if (grows) {
        m_cachedLineCount = lineIndex + 1;
        endInsertRows();
        emit fileChanged();
    } else {
        const QModelIndex idx = index(lineIndex, 0);
        emit dataChanged(idx, idx, {RawTextRole, HighlightedHtmlRole});
    }
    recomputeDirty();
}

int CodeDocumentModel::insertLineBreak(int lineIndex, int column)
{
    if (!m_editable || m_mmap->isBinary() || !m_mmap->isOpen() || lineIndex < 0 || lineIndex >= m_cachedLineCount) {
        return -1;
    }
    if (!materializeLineBuffer()) {
        return -1;
    }
    const QString current = m_lineBuffer.at(lineIndex);
    const int splitCol = std::clamp(column, 0, static_cast<int>(current.size()));
    const QString left = current.left(splitCol);
    const QString right = current.mid(splitCol);

    m_lineBuffer[lineIndex] = left;
    m_htmlCache.clear();
    const QModelIndex curIdx = index(lineIndex, 0);
    emit dataChanged(curIdx, curIdx, {RawTextRole, HighlightedHtmlRole});

    beginInsertRows(QModelIndex(), lineIndex + 1, lineIndex + 1);
    m_lineBuffer.insert(lineIndex + 1, right);
    m_cachedLineCount = static_cast<int>(m_lineBuffer.size());
    endInsertRows();

    emit fileChanged();
    recomputeDirty();
    return lineIndex + 1;
}

int CodeDocumentModel::joinWithPreviousLine(int lineIndex)
{
    if (!m_editable || m_mmap->isBinary() || !m_mmap->isOpen() || lineIndex <= 0 || lineIndex >= m_cachedLineCount) {
        return -1;
    }
    if (!materializeLineBuffer()) {
        return -1;
    }
    const int prevIndex = lineIndex - 1;
    const int joinColumn = static_cast<int>(m_lineBuffer.at(prevIndex).size());
    const QString merged = m_lineBuffer.at(prevIndex) + m_lineBuffer.at(lineIndex);

    m_htmlCache.clear();
    beginRemoveRows(QModelIndex(), lineIndex, lineIndex);
    m_lineBuffer.removeAt(lineIndex);
    m_cachedLineCount = static_cast<int>(m_lineBuffer.size());
    endRemoveRows();

    m_lineBuffer[prevIndex] = merged;
    const QModelIndex prevIdx = index(prevIndex, 0);
    emit dataChanged(prevIdx, prevIdx, {RawTextRole, HighlightedHtmlRole});

    emit fileChanged();
    recomputeDirty();
    return joinColumn;
}

bool CodeDocumentModel::save(bool force)
{
    if (m_filePath.isEmpty() || m_mmap->isBinary()) {
        return false;
    }
    if (!m_dirty) {
        return true;
    }

    const QString targetPath = m_filePath;
    if (!force && hasExternalModification(targetPath)) {
        setExternalConflict(true);
        setErrorMessage(QStringLiteral("File changed on disk. Reload or click Force Save."));
        return false;
    }

    const int total = m_cachedLineCount;
    const std::filesystem::path targetFsPath(targetPath.toStdWString());
    const bool hadPersistentMapping = m_mmap->hasActiveMapping();
    bool releasedMapping = false;
    std::string ioError;

    const bool ok = castor::platform::writeFileAtomicStream(
        targetFsPath,
        [&](const castor::platform::AtomicWriteSink &writeChunk, std::string &err) -> bool {
            const char *eol = m_usesCrLf ? "\r\n" : "\n";
            const std::size_t eolLen = m_usesCrLf ? 2 : 1;
            for (int i = 0; i < total; ++i) {
                const QByteArray utf8 = rawLineText(i).toUtf8();
                if (!utf8.isEmpty() &&
                    !writeChunk(reinterpret_cast<const std::uint8_t *>(utf8.constData()),
                                static_cast<std::size_t>(utf8.size()),
                                err)) {
                    return false;
                }
                if ((i + 1 < total || m_hasTrailingNewline) &&
                    !writeChunk(reinterpret_cast<const std::uint8_t *>(eol), eolLen, err)) {
                    return false;
                }
            }
            return true;
        },
        [&]() {
            // Release persistent read mappings on large files right before atomic replacement.
            if (hadPersistentMapping) {
                m_mmap->releaseMapping();
                releasedMapping = true;
            }
            m_ignoreNextReload = true;
        },
        ioError);

    if (!ok) {
        m_ignoreNextReload = false;
        if (releasedMapping) {
            std::string reopenErr;
            m_mmap->open(targetFsPath, false, &reopenErr);
        }
        setErrorMessage(QString::fromStdString(ioError));
        return false;
    }

    return loadInternal(targetPath, false);
}

void CodeDocumentModel::setPalette(const QVariantMap &colors)
{
    m_palette = castor::text::SyntaxPalette::fromVariantMap(colors);

    m_htmlCache.clear();
    const int total = m_cachedLineCount;
    if (total > 0) {
        emit dataChanged(index(0, 0), index(total - 1, 0), {HighlightedHtmlRole});
    }
}

QString CodeDocumentModel::rawLineText(int lineIndex) const
{
    if (m_useLineBuffer) {
        if (lineIndex >= 0 && lineIndex < m_lineBuffer.size()) {
            return m_lineBuffer.at(lineIndex);
        }
        return QString();
    }
    const auto it = m_edits.constFind(lineIndex);
    if (it != m_edits.constEnd()) {
        return it.value();
    }
    const std::string_view sv = m_mmap->lineView(static_cast<std::size_t>(lineIndex));
    return QString::fromUtf8(sv.data(), static_cast<int>(sv.size()));
}

int CodeDocumentModel::originalLineCount() const
{
    if (!m_mmap->isOpen() || m_mmap->isBinary()) {
        return 0;
    }
    return static_cast<int>(std::min<std::size_t>(
        m_mmap->lineCount(), static_cast<std::size_t>(std::numeric_limits<int>::max())));
}

bool CodeDocumentModel::materializeLineBuffer()
{
    if (m_useLineBuffer) {
        return true;
    }
    if (m_mmap->sizeBytes() > kMaxFullParseBytes) {
        return false;
    }
    m_lineBuffer.clear();
    m_lineBuffer.reserve(m_cachedLineCount);
    for (int i = 0; i < m_cachedLineCount; ++i) {
        m_lineBuffer.append(rawLineText(i));
    }
    m_edits.clear();
    m_useLineBuffer = true;
    return true;
}

void CodeDocumentModel::recomputeDirty()
{
    const int origCount = originalLineCount();
    if (!m_useLineBuffer) {
        setDirtyFlag(!m_edits.isEmpty() || m_cachedLineCount != origCount);
        return;
    }
    if (m_cachedLineCount != origCount) {
        setDirtyFlag(true);
        return;
    }
    for (int i = 0; i < origCount; ++i) {
        const std::string_view origView = m_mmap->lineView(static_cast<std::size_t>(i));
        if (m_lineBuffer.at(i) != QString::fromUtf8(origView.data(), static_cast<int>(origView.size()))) {
            setDirtyFlag(true);
            return;
        }
    }
    setDirtyFlag(false);
}

QString CodeDocumentModel::renderLineHtml(int lineIndex) const
{
    static constexpr castor::text::SyntaxHtmlOptions kLineOpts{true, true};
    auto highlightDynamicLine = [this](const QString &text) -> QString {
        const QByteArray utf8 = text.toUtf8();
        const std::string_view line(utf8.constData(), static_cast<std::size_t>(utf8.size()));
        if (line.empty()) {
            return QString();
        }
        const std::string lang = m_languageId.toStdString();
        if (!castor::text::TreeSitterHighlighter::hasLanguage(lang) ||
            !m_editHighlighter.parse(lang, line)) {
            return castor::text::formatHighlightedLineHtml(line, {}, m_palette, kLineOpts);
        }
        return castor::text::formatHighlightedLineHtml(
            line, m_editHighlighter.highlightLine(0, line.size()), m_palette, kLineOpts);
    };

    if (m_useLineBuffer) {
        return highlightDynamicLine(rawLineText(lineIndex));
    }
    const auto editIt = m_edits.constFind(lineIndex);
    if (editIt != m_edits.constEnd()) {
        return highlightDynamicLine(editIt.value());
    }

    const std::string_view line = m_mmap->lineView(static_cast<std::size_t>(lineIndex));
    if (line.empty()) {
        return QString();
    }
    if (!m_hasHighlightTree) {
        return castor::text::formatHighlightedLineHtml(line, {}, m_palette, kLineOpts);
    }
    return castor::text::formatHighlightedLineHtml(
        line, m_highlighter.highlightLine(static_cast<std::size_t>(lineIndex), line.size()),
        m_palette, kLineOpts);
}

void CodeDocumentModel::setDirtyFlag(bool dirty)
{
    if (m_dirty == dirty) {
        return;
    }
    m_dirty = dirty;
    emit dirtyChanged();
}

void CodeDocumentModel::setErrorMessage(const QString &message)
{
    if (m_errorMessage == message) {
        return;
    }
    m_errorMessage = message;
    emit errorMessageChanged();
}

void CodeDocumentModel::setExternalConflict(bool conflict)
{
    if (m_externalConflict == conflict) {
        return;
    }
    m_externalConflict = conflict;
    emit externalConflictChanged();
}

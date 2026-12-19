#include "app/viewer/code_document_model.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMetaObject>
#include <QSaveFile>

#include <algorithm>
#include <filesystem>
#include <limits>
#include <string>
#include <string_view>

namespace {

// Cap full-AST upfront parsing so multi-hundred-megabyte logs open instantaneously.
constexpr std::uint64_t kMaxFullParseBytes = 8ull * 1024ull * 1024ull;
constexpr int kHtmlCacheCapacity = 512;

QString escapeUtf8Slice(std::string_view slice)
{
    if (slice.empty()) return QString();
    return QString::fromUtf8(slice.data(), static_cast<int>(slice.size())).toHtmlEscaped();
}

QString normalizeComparablePath(const QString &path)
{
    return QDir::cleanPath(QDir::fromNativeSeparators(QFileInfo(path).absoluteFilePath())).toLower();
}

} // namespace

CodeDocumentModel::CodeDocumentModel(QObject *parent)
    : QAbstractListModel(parent)
    , m_watcher(80)
    , m_htmlCache(kHtmlCacheCapacity)
{
}

CodeDocumentModel::~CodeDocumentModel()
{
    stopWatcher();
}

int CodeDocumentModel::rowCount(const QModelIndex &parent) const
{
    if (parent.isValid() || m_mmap.isBinary()) {
        return 0;
    }
    return lineCount();
}

int CodeDocumentModel::lineCount() const
{
    if (!m_mmap.isOpen() || m_mmap.isBinary()) {
        return 0;
    }
    const std::size_t baseCount = m_mmap.lineCount();
    int maxEdit = -1;
    for (auto it = m_edits.constBegin(); it != m_edits.constEnd(); ++it) {
        if (it.key() > maxEdit) maxEdit = it.key();
    }
    const std::size_t total = std::max(baseCount, static_cast<std::size_t>(maxEdit + 1));
    return static_cast<int>(std::min<std::size_t>(total, static_cast<std::size_t>(std::numeric_limits<int>::max())));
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
    if (!index.isValid() || m_mmap.isBinary()) {
        return {};
    }
    const int row = index.row();
    if (row < 0 || row >= lineCount()) {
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
        m_mmap.close();
        m_highlighter.clear();
        m_edits.clear();
        m_htmlCache.clear();
        m_filePath.clear();
        m_languageId.clear();
        m_errorMessage.clear();
        m_hasHighlightTree = false;
        m_activeHighlightLine = 0;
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

bool CodeDocumentModel::loadInternal(const QString &path, bool restartWatcher)
{
    beginResetModel();
    m_htmlCache.clear();
    m_edits.clear();
    m_errorMessage.clear();
    m_hasHighlightTree = false;
    m_highlighter.clear();

    std::string err;
    const std::filesystem::path fsPath(path.toStdWString());
    if (!m_mmap.open(fsPath, &err)) {
        m_filePath = path;
        m_languageId.clear();
        m_errorMessage = QString::fromStdString(err);
        setDirtyFlag(false);
        endResetModel();
        emit fileChanged();
        return false;
    }

    m_filePath = path;
    const std::string detected = castor::text::TreeSitterHighlighter::detectLanguageFromPath(fsPath);
    m_languageId = detected.empty() ? QStringLiteral("text") : QString::fromStdString(detected);
    reparseIfEligible();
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
    if (!m_mmap.isOpen() || m_mmap.isBinary() || m_mmap.sizeBytes() == 0) {
        return;
    }
    if (m_mmap.sizeBytes() > kMaxFullParseBytes) {
        return;
    }
    const std::string lang = m_languageId.toStdString();
    if (!castor::text::TreeSitterHighlighter::hasLanguage(lang)) {
        return;
    }
    m_hasHighlightTree = m_highlighter.parse(lang, m_mmap.contentView());
}

void CodeDocumentModel::startWatcherForFile(const QString &path)
{
    const QString dirPath = QFileInfo(path).absolutePath();
    if (dirPath == m_watchedDir && m_watcher.isRunning()) {
        return;
    }
    stopWatcher();
    if (dirPath.isEmpty() || !QDir(dirPath).exists()) {
        return;
    }
    m_watchedDir = dirPath;
    const QString expectedNorm = normalizeComparablePath(path);

    m_watcher.start(
        std::filesystem::path(dirPath.toStdWString()),
        [this, expectedNorm](const std::vector<castor::fs::FileChangeEvent> &events) {
            bool matched = false;
            for (const auto &ev : events) {
                const QString evPath = QString::fromStdWString(ev.path.wstring());
                if (normalizeComparablePath(evPath) == expectedNorm) {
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
                    if (!m_dirty && !m_filePath.isEmpty()) {
                        reload();
                    }
                },
                Qt::QueuedConnection);
        });
}

void CodeDocumentModel::stopWatcher()
{
    m_watcher.stop();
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
    if (!m_editable || m_mmap.isBinary() || lineIndex < 0) {
        return;
    }
    const int oldCount = lineCount();
    const bool grows = lineIndex >= oldCount;
    if (grows) {
        beginInsertRows(QModelIndex(), oldCount, lineIndex);
    }

    QString sanitized = text;
    sanitized.remove(QLatin1Char('\r'));
    sanitized.remove(QLatin1Char('\n'));
    m_edits.insert(lineIndex, sanitized);
    m_htmlCache.remove(lineIndex);

    if (grows) {
        endInsertRows();
        emit fileChanged();
    } else {
        const QModelIndex idx = index(lineIndex, 0);
        emit dataChanged(idx, idx, {RawTextRole, HighlightedHtmlRole});
    }
    setDirtyFlag(true);
}

bool CodeDocumentModel::save()
{
    if (m_filePath.isEmpty() || m_mmap.isBinary()) {
        return false;
    }
    if (!m_dirty) {
        return true;
    }

    const int total = lineCount();
    const QString targetPath = m_filePath;
    const QString tempPath = targetPath + QStringLiteral(".castor.tmp");

    QFile out(tempPath);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        m_errorMessage = out.errorString();
        emit fileChanged();
        return false;
    }

    for (int i = 0; i < total; ++i) {
        const QByteArray utf8 = rawLineText(i).toUtf8();
        if (!utf8.isEmpty()) {
            out.write(utf8);
        }
        if (i + 1 < total) {
            out.write("\n", 1);
        }
    }
    out.flush();
    out.close();

    // Release read mapping before atomic replacement so Windows allows overwriting targetPath.
    m_ignoreNextReload = true;
    m_mmap.close();

    QFile::remove(targetPath);
    const bool renamed = QFile::rename(tempPath, targetPath);
    if (!renamed) {
        QFile::remove(tempPath);
        m_ignoreNextReload = false;
        m_errorMessage = QStringLiteral("Failed to replace file during atomic save");
        loadInternal(targetPath, false);
        return false;
    }

    return loadInternal(targetPath, false);
}

void CodeDocumentModel::setPalette(const QVariantMap &colors)
{
    auto readColor = [&](const char *key) -> QString {
        const auto it = colors.constFind(QLatin1String(key));
        return (it != colors.constEnd()) ? it.value().toString() : QString();
    };
    m_palette.text = readColor("text");
    m_palette.keyword = readColor("keyword");
    m_palette.type = readColor("type");
    m_palette.string = readColor("string");
    m_palette.number = readColor("number");
    m_palette.comment = readColor("comment");
    m_palette.function = readColor("function");
    m_palette.op = readColor("operator");
    m_palette.property = readColor("property");
    m_palette.constant = readColor("constant");
    m_palette.punctuation = readColor("punctuation");

    m_htmlCache.clear();
    const int total = lineCount();
    if (total > 0) {
        emit dataChanged(index(0, 0), index(total - 1, 0), {HighlightedHtmlRole});
    }
}

QString CodeDocumentModel::colorFor(castor::text::TokenKind kind) const
{
    switch (kind) {
    case castor::text::TokenKind::Keyword: return m_palette.keyword;
    case castor::text::TokenKind::Type: return m_palette.type;
    case castor::text::TokenKind::String: return m_palette.string;
    case castor::text::TokenKind::Number: return m_palette.number;
    case castor::text::TokenKind::Comment: return m_palette.comment;
    case castor::text::TokenKind::Function: return m_palette.function;
    case castor::text::TokenKind::Operator: return m_palette.op;
    case castor::text::TokenKind::Property: return m_palette.property;
    case castor::text::TokenKind::Constant: return m_palette.constant;
    case castor::text::TokenKind::Punctuation: return m_palette.punctuation;
    case castor::text::TokenKind::Plain:
    default: return m_palette.text;
    }
}

QString CodeDocumentModel::rawLineText(int lineIndex) const
{
    const auto it = m_edits.constFind(lineIndex);
    if (it != m_edits.constEnd()) {
        return it.value();
    }
    const std::string_view sv = m_mmap.lineView(static_cast<std::size_t>(lineIndex));
    return QString::fromUtf8(sv.data(), static_cast<int>(sv.size()));
}

QString CodeDocumentModel::renderLineHtml(int lineIndex) const
{
    const auto editIt = m_edits.constFind(lineIndex);
    if (editIt != m_edits.constEnd()) {
        const QByteArray utf8 = editIt.value().toUtf8();
        const std::string_view line(utf8.constData(), static_cast<std::size_t>(utf8.size()));
        const std::string lang = m_languageId.toStdString();
        if (!castor::text::TreeSitterHighlighter::hasLanguage(lang)) {
            return editIt.value().toHtmlEscaped();
        }
        castor::text::TreeSitterHighlighter singleLine;
        if (!singleLine.parse(lang, line)) {
            return editIt.value().toHtmlEscaped();
        }
        const auto spans = singleLine.highlightLine(0, line.size());
        QString out;
        std::size_t cursor = 0;
        for (const auto &span : spans) {
            if (span.startCol > line.size()) break;
            const std::size_t s = span.startCol;
            const std::size_t e = std::min(span.endCol, line.size());
            if (e <= s) continue;
            if (s > cursor) out += escapeUtf8Slice(line.substr(cursor, s - cursor));
            const QString col = colorFor(span.kind);
            const QString esc = escapeUtf8Slice(line.substr(s, e - s));
            if (col.isEmpty()) {
                out += esc;
            } else if (span.kind == castor::text::TokenKind::Comment) {
                out += QStringLiteral("<span style=\"color:%1;font-style:italic;\">%2</span>").arg(col, esc);
            } else {
                out += QStringLiteral("<span style=\"color:%1;\">%2</span>").arg(col, esc);
            }
            cursor = e;
        }
        if (cursor < line.size()) out += escapeUtf8Slice(line.substr(cursor));
        return out;
    }

    const std::string_view line = m_mmap.lineView(static_cast<std::size_t>(lineIndex));
    if (line.empty()) {
        return QString();
    }
    if (!m_hasHighlightTree) {
        return escapeUtf8Slice(line);
    }

    const auto spans = m_highlighter.highlightLine(static_cast<std::size_t>(lineIndex), line.size());
    if (spans.empty()) {
        return escapeUtf8Slice(line);
    }

    QString out;
    out.reserve(static_cast<qsizetype>(line.size() * 2));
    std::size_t cursor = 0;
    for (const auto &span : spans) {
        if (span.startCol > line.size()) break;
        const std::size_t s = span.startCol;
        const std::size_t e = std::min(span.endCol, line.size());
        if (e <= s) continue;
        if (s > cursor) {
            out += escapeUtf8Slice(line.substr(cursor, s - cursor));
        }
        const QString col = colorFor(span.kind);
        const QString esc = escapeUtf8Slice(line.substr(s, e - s));
        if (col.isEmpty()) {
            out += esc;
        } else if (span.kind == castor::text::TokenKind::Comment) {
            out += QStringLiteral("<span style=\"color:%1;font-style:italic;\">%2</span>").arg(col, esc);
        } else {
            out += QStringLiteral("<span style=\"color:%1;\">%2</span>").arg(col, esc);
        }
        cursor = e;
    }
    if (cursor < line.size()) {
        out += escapeUtf8Slice(line.substr(cursor));
    }
    return out;
}

void CodeDocumentModel::setDirtyFlag(bool dirty)
{
    if (m_dirty == dirty) {
        return;
    }
    m_dirty = dirty;
    emit dirtyChanged();
}

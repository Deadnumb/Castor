#include "app/viewer/code_document_model.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QMetaObject>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <limits>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

// Cap full-AST upfront parsing so multi-hundred-megabyte logs open instantaneously.
constexpr std::uint64_t kMaxFullParseBytes = 8ull * 1024ull * 1024ull;
constexpr int kHtmlCacheCapacity = 512;
constexpr std::size_t kWriteBufferBytes = 64u * 1024u;

void appendEscapedWithTabs(QString &out, std::string_view slice)
{
    if (slice.empty()) {
        return;
    }
    const QString decoded = QString::fromUtf8(slice.data(), static_cast<int>(slice.size()));
    out.reserve(out.size() + decoded.size());
    for (const QChar ch : decoded) {
        switch (ch.unicode()) {
        case '&':
            out += QStringLiteral("&amp;");
            break;
        case '<':
            out += QStringLiteral("&lt;");
            break;
        case '>':
            out += QStringLiteral("&gt;");
            break;
        case '"':
            out += QStringLiteral("&quot;");
            break;
        case '\t':
            out += QStringLiteral("    ");
            break;
        default:
            out += ch;
            break;
        }
    }
}

QString wrapPreHtml(const QString &inner)
{
    if (inner.isEmpty()) {
        return QString();
    }
    return QStringLiteral("<span style=\"white-space:pre;\">%1</span>").arg(inner);
}

QString normalizeComparablePath(const QString &path)
{
    return QDir::cleanPath(QDir::fromNativeSeparators(QFileInfo(path).absoluteFilePath())).toLower();
}

#ifdef _WIN32
QString formatWin32ErrorMessage(DWORD code, const char *op)
{
    char *msgBuf = nullptr;
    const DWORD len = ::FormatMessageA(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr,
        code,
        MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
        reinterpret_cast<LPSTR>(&msgBuf),
        0,
        nullptr);
    QString result = QString::fromLatin1(op) + QStringLiteral(" failed (err=%1)").arg(code);
    if (len > 0 && msgBuf) {
        QString sysMsg = QString::fromLocal8Bit(msgBuf, static_cast<int>(len)).trimmed();
        if (!sysMsg.isEmpty()) {
            result += QStringLiteral(": ") + sysMsg;
        }
        ::LocalFree(msgBuf);
    }
    return result;
}

class BufferedWinWriter {
public:
    explicit BufferedWinWriter(HANDLE handle)
        : m_handle(handle)
    {
        m_buf.reserve(kWriteBufferBytes);
    }

    bool write(const char *data, std::size_t size, QString &errorOut)
    {
        std::size_t offset = 0;
        while (offset < size) {
            if (m_buf.size() == kWriteBufferBytes && !flush(errorOut)) {
                return false;
            }
            const std::size_t space = kWriteBufferBytes - m_buf.size();
            const std::size_t take = std::min(space, size - offset);
            m_buf.insert(m_buf.end(), data + offset, data + offset + take);
            offset += take;
        }
        return true;
    }

    bool flush(QString &errorOut)
    {
        std::size_t offset = 0;
        while (offset < m_buf.size()) {
            const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(m_buf.size() - offset, 1u << 24));
            DWORD written = 0;
            if (!::WriteFile(m_handle, m_buf.data() + offset, chunk, &written, nullptr) || written == 0) {
                errorOut = formatWin32ErrorMessage(::GetLastError(), "WriteFile");
                return false;
            }
            offset += written;
        }
        m_buf.clear();
        return true;
    }

private:
    HANDLE m_handle = INVALID_HANDLE_VALUE;
    std::vector<char> m_buf;
};
#endif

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
    return m_cachedLineCount;
}

int CodeDocumentModel::lineCount() const
{
    if (!m_mmap.isOpen() || m_mmap.isBinary()) {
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
    if (!index.isValid() || m_mmap.isBinary()) {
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
        m_mmap.close();
        m_highlighter.clear();
        m_editHighlighter.clear();
        m_edits.clear();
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
    if (!m_mmap.open(fsPath, false, &err)) {
        m_filePath = path;
        m_languageId.clear();
        m_loadedMtimeMs = -1;
        m_loadedFileSize = -1;
        setErrorMessage(QString::fromStdString(err));
        setExternalConflict(false);
        setDirtyFlag(false);
        endResetModel();
        emit fileChanged();
        return false;
    }

    m_filePath = path;
    m_loadedMtimeMs = nextMtimeMs;
    m_loadedFileSize = nextFileSize;
    m_usesCrLf = m_mmap.hasCrLf();
    m_hasTrailingNewline = m_mmap.endsWithNewline();
    m_cachedLineCount = m_mmap.isBinary()
        ? 0
        : static_cast<int>(std::min<std::size_t>(
              m_mmap.lineCount(), static_cast<std::size_t>(std::numeric_limits<int>::max())));

    const std::string detected = castor::text::TreeSitterHighlighter::detectLanguageFromPath(fsPath);
    m_languageId = detected.empty() ? QStringLiteral("text") : QString::fromStdString(detected);
    reparseIfEligible();
    setErrorMessage(QString());
    setExternalConflict(false);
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
    const QString expectedDirNorm = normalizeComparablePath(dirPath);

    m_watcher.setErrorCallback([this](const std::string &errMsg) {
        const QString msg = QString::fromStdString(errMsg);
        QMetaObject::invokeMethod(
            this,
            [this, msg]() {
                setErrorMessage(QStringLiteral("File watcher stopped: %1").arg(msg));
            },
            Qt::QueuedConnection);
    });

    std::string watchErr;
    const bool started = m_watcher.start(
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
    m_watcher.setErrorCallback(nullptr);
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
    const int oldCount = m_cachedLineCount;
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
        m_cachedLineCount = lineIndex + 1;
        endInsertRows();
        emit fileChanged();
    } else {
        const QModelIndex idx = index(lineIndex, 0);
        emit dataChanged(idx, idx, {RawTextRole, HighlightedHtmlRole});
    }
    setDirtyFlag(true);
}

bool CodeDocumentModel::save(bool force)
{
    if (m_filePath.isEmpty() || m_mmap.isBinary()) {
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
    const QString tempPath =
        targetPath + QStringLiteral(".castor.tmp.") + QString::number(QCoreApplication::applicationPid());

#ifdef _WIN32
    const std::wstring targetW = targetPath.toStdWString();
    const std::wstring tempW = tempPath.toStdWString();

    HANDLE hTemp = ::CreateFileW(
        tempW.c_str(),
        GENERIC_WRITE,
        FILE_SHARE_READ,
        nullptr,
        CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (hTemp == INVALID_HANDLE_VALUE) {
        setErrorMessage(formatWin32ErrorMessage(::GetLastError(), "CreateFileW"));
        return false;
    }

    BufferedWinWriter writer(hTemp);
    QString ioError;
    bool writeOk = true;
    const char *eol = m_usesCrLf ? "\r\n" : "\n";
    const std::size_t eolLen = m_usesCrLf ? 2 : 1;

    for (int i = 0; i < total; ++i) {
        const QByteArray utf8 = rawLineText(i).toUtf8();
        if (!utf8.isEmpty() && !writer.write(utf8.constData(), static_cast<std::size_t>(utf8.size()), ioError)) {
            writeOk = false;
            break;
        }
        if ((i + 1 < total || m_hasTrailingNewline) && !writer.write(eol, eolLen, ioError)) {
            writeOk = false;
            break;
        }
    }

    if (writeOk && !writer.flush(ioError)) {
        writeOk = false;
    }
    if (writeOk && !::FlushFileBuffers(hTemp)) {
        ioError = formatWin32ErrorMessage(::GetLastError(), "FlushFileBuffers");
        writeOk = false;
    }
    ::CloseHandle(hTemp);

    if (!writeOk) {
        ::DeleteFileW(tempW.c_str());
        setErrorMessage(ioError);
        return false;
    }

    // Files over 32 MiB hold a read mapping that must be released before ReplaceFileW on Windows.
    const bool hadPersistentMapping = m_mmap.hasActiveMapping();
    if (hadPersistentMapping) {
        m_mmap.releaseMapping();
    }

    m_ignoreNextReload = true;
    bool replaced = false;
    DWORD lastErr = 0;
    for (int attempt = 0; attempt < 6; ++attempt) {
        if (::ReplaceFileW(targetW.c_str(), tempW.c_str(), nullptr, REPLACEFILE_IGNORE_MERGE_ERRORS, nullptr, nullptr)) {
            replaced = true;
            break;
        }
        lastErr = ::GetLastError();
        if (lastErr == ERROR_FILE_NOT_FOUND) {
            if (::MoveFileExW(tempW.c_str(), targetW.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
                replaced = true;
                break;
            }
            lastErr = ::GetLastError();
        }
        if (lastErr != ERROR_SHARING_VIOLATION &&
            lastErr != ERROR_ACCESS_DENIED &&
            lastErr != ERROR_UNABLE_TO_REMOVE_REPLACED) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2 + attempt * 2));
    }

    if (!replaced) {
        ::DeleteFileW(tempW.c_str());
        m_ignoreNextReload = false;
        if (hadPersistentMapping) {
            std::string reopenErr;
            m_mmap.open(std::filesystem::path(targetW), false, &reopenErr);
        }
        setErrorMessage(formatWin32ErrorMessage(lastErr, "ReplaceFileW"));
        return false;
    }

    return loadInternal(targetPath, false);
#else
    (void)total;
    (void)tempPath;
    setErrorMessage(QStringLiteral("Atomic save is only implemented on Windows"));
    return false;
#endif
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
    const int total = m_cachedLineCount;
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

QString CodeDocumentModel::formatSpannedHtml(
    std::string_view line,
    const std::vector<castor::text::HighlightSpan> &spans) const
{
    if (line.empty()) {
        return QString();
    }
    QString inner;
    inner.reserve(static_cast<qsizetype>(line.size() * 2));
    if (spans.empty()) {
        appendEscapedWithTabs(inner, line);
        return wrapPreHtml(inner);
    }

    std::size_t cursor = 0;
    for (const auto &span : spans) {
        if (span.startCol > line.size()) break;
        const std::size_t s = span.startCol;
        const std::size_t e = std::min(span.endCol, line.size());
        if (e <= s) continue;
        if (s > cursor) {
            appendEscapedWithTabs(inner, line.substr(cursor, s - cursor));
        }
        const QString col = colorFor(span.kind);
        QString esc;
        appendEscapedWithTabs(esc, line.substr(s, e - s));
        if (col.isEmpty()) {
            inner += esc;
        } else if (span.kind == castor::text::TokenKind::Comment) {
            inner += QStringLiteral("<span style=\"color:%1;font-style:italic;\">%2</span>").arg(col, esc);
        } else {
            inner += QStringLiteral("<span style=\"color:%1;\">%2</span>").arg(col, esc);
        }
        cursor = e;
    }
    if (cursor < line.size()) {
        appendEscapedWithTabs(inner, line.substr(cursor));
    }
    return wrapPreHtml(inner);
}

QString CodeDocumentModel::renderLineHtml(int lineIndex) const
{
    const auto editIt = m_edits.constFind(lineIndex);
    if (editIt != m_edits.constEnd()) {
        const QByteArray utf8 = editIt.value().toUtf8();
        const std::string_view line(utf8.constData(), static_cast<std::size_t>(utf8.size()));
        if (line.empty()) {
            return QString();
        }
        const std::string lang = m_languageId.toStdString();
        if (!castor::text::TreeSitterHighlighter::hasLanguage(lang) ||
            !m_editHighlighter.parse(lang, line)) {
            return formatSpannedHtml(line, {});
        }
        return formatSpannedHtml(line, m_editHighlighter.highlightLine(0, line.size()));
    }

    const std::string_view line = m_mmap.lineView(static_cast<std::size_t>(lineIndex));
    if (line.empty()) {
        return QString();
    }
    if (!m_hasHighlightTree) {
        return formatSpannedHtml(line, {});
    }
    return formatSpannedHtml(line, m_highlighter.highlightLine(static_cast<std::size_t>(lineIndex), line.size()));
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

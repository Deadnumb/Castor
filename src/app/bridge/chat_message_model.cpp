#include "app/bridge/chat_message_model.h"

#include "core/text/markdown_renderer.h"

#include <QRegularExpression>
#include <algorithm>
#include <cmath>
#include <limits>

namespace {

constexpr int kHeavyTailThresholdChars = 1400;
constexpr int kSoftListCommitThresholdChars = 900;
constexpr int kMaxNoticesPerRow = 12;

bool looksLikeBlockStart(const QString &line)
{
    const QString t = line.trimmed();
    if (t.isEmpty()) return false;
    if (t.startsWith(QLatin1String("# ")) || t.startsWith(QLatin1String("## "))
        || t.startsWith(QLatin1String("### ")) || t.startsWith(QLatin1String("#### "))) {
        return true;
    }
    if (t.startsWith(QLatin1String("- ")) || t.startsWith(QLatin1String("* "))
        || t.startsWith(QLatin1String("+ "))) {
        return true;
    }
    int d = 0;
    while (d < t.size() && d < 4 && t.at(d).isDigit()) ++d;
    return d > 0 && d + 1 < t.size() && (t.at(d) == QLatin1Char('.') || t.at(d) == QLatin1Char(')'))
        && t.at(d + 1) == QLatin1Char(' ');
}

QString escapeStreamingCodeHtml(const QString &code)
{
    QString out;
    out.reserve(code.size() + 32);
    for (const QChar ch : code) {
        switch (ch.unicode()) {
        case '&': out += QLatin1String("&amp;"); break;
        case '<': out += QLatin1String("&lt;"); break;
        case '>': out += QLatin1String("&gt;"); break;
        default: out += ch; break;
        }
    }
    return out;
}

bool isPlaceholderText(const QString &text)
{
    const QString trimmed = text.trimmed();
    return trimmed.isEmpty()
        || trimmed == QLatin1String("codex app-server")
        || trimmed == QLatin1String("codex app-server error")
        || trimmed.startsWith(QStringLiteral("codex app-server \u00B7"))
        || trimmed.startsWith(QStringLiteral("codex \u00B7"))
        || trimmed.startsWith(QLatin1String("codex retry:"))
        || trimmed.startsWith(QLatin1String("codex error:"))
        || trimmed.startsWith(QLatin1String("codex request:"));
}

QString resolveReasoningText(const QVariantMap &raw)
{
    const QString explicitReasoning = raw.value(QStringLiteral("reasoningText")).toString();
    if (!explicitReasoning.isEmpty()) return explicitReasoning;
    const QString legacyTrace = raw.value(QStringLiteral("traceText")).toString();
    return isPlaceholderText(legacyTrace) ? QString() : legacyTrace;
}

bool isFenceLine(const QString &line, QChar &fenceChar, int &fenceLen)
{
    int i = 0;
    const int n = static_cast<int>(line.size());
    while (i < n && i < 3 && line.at(i) == QLatin1Char(' ')) ++i;
    if (i >= n) return false;
    const QChar ch = line.at(i);
    if (ch != QLatin1Char('`') && ch != QLatin1Char('~')) return false;
    int run = 0;
    while (i + run < n && line.at(i + run) == ch) ++run;
    if (run < 3) return false;
    fenceChar = ch;
    fenceLen = run;
    return true;
}

bool isClosingFence(const QString &line, QChar openChar, int openLen)
{
    int i = 0;
    const int n = static_cast<int>(line.size());
    while (i < n && i < 3 && line.at(i) == QLatin1Char(' ')) ++i;
    int run = 0;
    while (i + run < n && line.at(i + run) == openChar) ++run;
    if (run < openLen) return false;
    for (int k = i + run; k < n; ++k) {
        if (!line.at(k).isSpace()) return false;
    }
    return true;
}

bool splitUnclosedTrailingFence(const QString &tail,
                                QString &prefixOut,
                                QString &langOut,
                                QString &codeOut)
{
    bool inFence = false;
    QChar fenceChar;
    int fenceLen = 0;
    int openLineStart = -1;
    int codeBodyStart = -1;
    QString openLang;
    int pos = 0;
    const int n = static_cast<int>(tail.size());

    while (pos < n) {
        const int lineEnd = tail.indexOf(QLatin1Char('\n'), pos);
        const int end = (lineEnd >= 0) ? lineEnd : n;
        const QString line = tail.mid(pos, end - pos);
        const int nextPos = (lineEnd >= 0) ? (lineEnd + 1) : n;

        if (!inFence) {
            QChar fc;
            int fl = 0;
            if (isFenceLine(line, fc, fl)) {
                inFence = true;
                fenceChar = fc;
                fenceLen = fl;
                openLineStart = pos;
                codeBodyStart = nextPos;
                int i = 0;
                while (i < line.size() && line.at(i) == QLatin1Char(' ')) ++i;
                i += fl;
                openLang = line.mid(i).trimmed().section(QLatin1Char(' '), 0, 0);
            }
        } else if (isClosingFence(line, fenceChar, fenceLen)) {
            inFence = false;
            openLineStart = -1;
            codeBodyStart = -1;
            openLang.clear();
        }
        if (lineEnd < 0) break;
        pos = nextPos;
    }

    if (!inFence || openLineStart < 0) return false;
    prefixOut = tail.left(openLineStart);
    langOut = openLang.isEmpty() ? QStringLiteral("text") : openLang;
    codeOut = (codeBodyStart >= 0 && codeBodyStart <= n) ? tail.mid(codeBodyStart) : QString();
    return true;
}

} // namespace

ChatMessageModel::ChatMessageModel(QObject *parent)
    : QAbstractListModel(parent)
{
}

int ChatMessageModel::rowCount(const QModelIndex &parent) const
{
    if (parent.isValid()) return 0;
    return static_cast<int>(m_entries.size());
}

QHash<int, QByteArray> ChatMessageModel::roleNames() const
{
    return {
        {RoleType, "role"},
        {KindRole, "kind"},
        {TextRole, "text"},
        {TraceIconRole, "traceIcon"},
        {TraceTextRole, "traceText"},
        {TraceDurationRole, "traceDuration"},
        {ReasoningTextRole, "reasoningText"},
        {HasReasoningRole, "hasReasoning"},
        {NoticesRole, "notices"},
        {ToolCallsRole, "toolCalls"},
        {CommittedModelRole, "committedModel"},
        {TailModelRole, "tailModel"},
        {TailBlocksRole, "tailBlocks"},
        {StreamingRole, "streaming"},
        {MessageSeqRole, "messageSeq"},
    };
}

QVariant ChatMessageModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= static_cast<int>(m_entries.size())) {
        return {};
    }
    const Entry &e = m_entries[static_cast<std::size_t>(index.row())];
    switch (role) {
    case RoleType:
        return e.raw.value(QStringLiteral("role")).toString();
    case KindRole:
        return e.raw.value(QStringLiteral("kind")).toString();
    case TextRole:
        return e.raw.value(QStringLiteral("text")).toString();
    case TraceIconRole:
        return e.raw.value(QStringLiteral("traceIcon")).toString();
    case TraceTextRole:
        return e.raw.value(QStringLiteral("traceText")).toString();
    case TraceDurationRole: {
        const QString explicitDur = e.raw.value(QStringLiteral("traceDuration")).toString();
        if (!explicitDur.isEmpty()) return explicitDur;
        return normalizeDurationLabel(e.raw.value(QStringLiteral("traceMs")).toString());
    }
    case ReasoningTextRole:
        return resolveReasoningText(e.raw);
    case HasReasoningRole:
        return !resolveReasoningText(e.raw).trimmed().isEmpty();
    case NoticesRole:
        return e.raw.value(QStringLiteral("notices")).toList();
    case ToolCallsRole:
        return e.raw.value(QStringLiteral("toolCalls")).toList();
    case CommittedModelRole:
        if (!e.blocksReady && e.raw.value(QStringLiteral("role")).toString() != QLatin1String("user")) {
            ensureBlocksParsed(const_cast<Entry &>(e));
        }
        return QVariant::fromValue<QObject *>(ensureCommittedModel(const_cast<Entry &>(e)));
    case TailModelRole:
        return QVariant::fromValue<QObject *>(ensureTailModel(const_cast<Entry &>(e)));
    case TailBlocksRole:
        return e.tailBlocks;
    case StreamingRole:
        return e.streaming;
    case MessageSeqRole:
        return static_cast<qint64>(e.messageSeq);
    default:
        return {};
    }
}

void ChatMessageModel::setRenderContext(bool darkMode, const QString &baseDir)
{
    if (m_darkMode == darkMode && m_baseDir == baseDir) return;
    m_darkMode = darkMode;
    m_baseDir = baseDir;
    rebuildAllParsedBlocks();
}

void ChatMessageModel::refreshMarkdownStyle()
{
    rebuildAllParsedBlocks();
}

void ChatMessageModel::clear()
{
    if (m_entries.empty()) return;
    beginResetModel();
    m_entries.clear();
    endResetModel();
    emit countChanged();
}

void ChatMessageModel::resetFromMessages(const QVariantList &messages)
{
    beginResetModel();
    m_entries.clear();
    m_entries.reserve(static_cast<std::size_t>(messages.size()));
    for (const QVariant &mv : messages) {
        Entry entry;
        entry.raw = mv.toMap();
        const QString normalizedDur = normalizeDurationLabel(
            entry.raw.contains(QStringLiteral("traceDuration"))
                ? entry.raw.value(QStringLiteral("traceDuration")).toString()
                : entry.raw.value(QStringLiteral("traceMs")).toString());
        if (!normalizedDur.isEmpty()) {
            entry.raw.insert(QStringLiteral("traceDuration"), normalizedDur);
        }
        entry.messageSeq = m_nextMessageSeq++;
        entry.committedSourceCount = 0;
        entry.streaming = false;
        entry.blocksReady = false;
        m_entries.push_back(std::move(entry));
    }
    endResetModel();
    emit countChanged();
}

int ChatMessageModel::appendMessage(const QVariantMap &msg, bool streaming)
{
    const int row = static_cast<int>(m_entries.size());
    beginInsertRows(QModelIndex(), row, row);
    Entry entry;
    entry.raw = msg;
    entry.committedModel = std::make_unique<MarkdownBlockModel>(this);
    entry.tailModel = std::make_unique<MarkdownBlockModel>(this);
    entry.messageSeq = m_nextMessageSeq++;
    entry.committedSourceCount = 0;
    entry.streaming = streaming;
    if (streaming) {
        entry.blocksReady = true;
    } else if (entry.raw.value(QStringLiteral("role")).toString() != QLatin1String("user")) {
        ensureBlocksParsed(entry);
    } else {
        entry.blocksReady = true;
    }
    m_entries.push_back(std::move(entry));
    endInsertRows();
    emit countChanged();
    return row;
}

void ChatMessageModel::removeLastMessage()
{
    if (m_entries.empty()) return;
    const int row = static_cast<int>(m_entries.size()) - 1;
    beginRemoveRows(QModelIndex(), row, row);
    m_entries.pop_back();
    endRemoveRows();
    emit countChanged();
}

bool ChatMessageModel::appendAssistantDelta(const QString &delta, bool allowHeavyTailParse)
{
    if (delta.isEmpty() || m_entries.empty()) return false;
    Entry &e = m_entries.back();
    if (e.raw.value(QStringLiteral("role")).toString() != QLatin1String("assistant")) return false;

    const int prevCommittedSourceCount = e.committedSourceCount;
    QString text = e.raw.value(QStringLiteral("text")).toString();
    text.append(delta);
    e.raw.insert(QStringLiteral("text"), text);
    const bool deferred = refreshStreamingBlocks(e, allowHeavyTailParse);

    const QModelIndex idx = index(static_cast<int>(m_entries.size()) - 1);
    emit dataChanged(idx, idx, {TextRole, TailBlocksRole});
    emit messageContentMutated(static_cast<qint64>(e.messageSeq),
                               1000 + prevCommittedSourceCount,
                               std::numeric_limits<int>::max(),
                               false);
    return deferred;
}

void ChatMessageModel::flushDeferredTail()
{
    if (m_entries.empty()) return;
    Entry &e = m_entries.back();
    if (!e.streaming || !e.tailParseDeferred) return;
    const int prevCommittedSourceCount = e.committedSourceCount;
    refreshStreamingBlocks(e, true);
    const QModelIndex idx = index(static_cast<int>(m_entries.size()) - 1);
    emit dataChanged(idx, idx, {TailBlocksRole});
    emit messageContentMutated(static_cast<qint64>(e.messageSeq),
                               1000 + prevCommittedSourceCount,
                               std::numeric_limits<int>::max(),
                               false);
}

void ChatMessageModel::appendReasoningDelta(const QString &delta)
{
    if (delta.isEmpty() || m_entries.empty()) return;
    Entry &e = m_entries.back();
    if (e.raw.value(QStringLiteral("role")).toString() != QLatin1String("assistant")) return;

    QString reasoning = e.raw.value(QStringLiteral("reasoningText")).toString();
    reasoning.append(delta);
    if (reasoning.size() > 32768) {
        reasoning = reasoning.right(32768);
    }
    e.raw.insert(QStringLiteral("reasoningText"), reasoning);
    e.raw.insert(QStringLiteral("traceIcon"), QStringLiteral("brain"));
    e.raw.insert(QStringLiteral("traceText"), reasoning);

    const QModelIndex idx = index(static_cast<int>(m_entries.size()) - 1);
    emit dataChanged(idx, idx, {TraceIconRole, TraceTextRole, ReasoningTextRole, HasReasoningRole});
    emit messageContentMutated(static_cast<qint64>(e.messageSeq), 100, 100, false);
}

void ChatMessageModel::appendNotice(const QVariantMap &notice)
{
    if (m_entries.empty()) return;
    const QString text = notice.value(QStringLiteral("text")).toString().trimmed();
    if (text.isEmpty()) return;

    Entry &e = m_entries.back();
    if (e.raw.value(QStringLiteral("role")).toString() != QLatin1String("assistant")) return;

    const QString severity = notice.value(QStringLiteral("severity")).toString().trimmed().isEmpty()
        ? QStringLiteral("info")
        : notice.value(QStringLiteral("severity")).toString().trimmed().toLower();
    const bool willRetry = notice.value(QStringLiteral("willRetry")).toBool();

    QVariantList notices = e.raw.value(QStringLiteral("notices")).toList();
    for (const QVariant &nv : notices) {
        const QVariantMap existing = nv.toMap();
        if (existing.value(QStringLiteral("severity")).toString() == severity
            && existing.value(QStringLiteral("text")).toString() == text
            && existing.value(QStringLiteral("willRetry")).toBool() == willRetry) {
            return;
        }
    }
    if (notices.size() >= kMaxNoticesPerRow) {
        notices.removeFirst();
    }
    QVariantMap entryMap{
        {QStringLiteral("severity"), severity},
        {QStringLiteral("text"), text},
    };
    if (willRetry) {
        entryMap.insert(QStringLiteral("willRetry"), true);
    }
    notices.append(entryMap);
    e.raw.insert(QStringLiteral("notices"), notices);

    const QModelIndex idx = index(static_cast<int>(m_entries.size()) - 1);
    emit dataChanged(idx, idx, {NoticesRole});
    emit messageContentMutated(static_cast<qint64>(e.messageSeq), 200, 299, false);
}

void ChatMessageModel::updateTrace(const QString &icon, const QString &text, const QString &durationText)
{
    if (m_entries.empty()) return;
    Entry &e = m_entries.back();
    if (e.raw.value(QStringLiteral("role")).toString() != QLatin1String("assistant")) return;

    QList<int> roles;
    if (!icon.isEmpty() && e.raw.value(QStringLiteral("traceIcon")).toString() != icon) {
        e.raw.insert(QStringLiteral("traceIcon"), icon);
        roles.append(TraceIconRole);
    }
    const QString existingTrace = e.raw.value(QStringLiteral("traceText")).toString();
    if (!text.isEmpty() && existingTrace != text
        && (isPlaceholderText(existingTrace) || !isPlaceholderText(text))) {
        e.raw.insert(QStringLiteral("traceText"), text);
        roles.append(TraceTextRole);
    }
    const QString normDur = normalizeDurationLabel(durationText);
    if (!normDur.isEmpty() && e.raw.value(QStringLiteral("traceDuration")).toString() != normDur) {
        e.raw.insert(QStringLiteral("traceDuration"), normDur);
        e.raw.insert(QStringLiteral("traceMs"), normDur);
        roles.append(TraceDurationRole);
    }
    if (!roles.isEmpty()) {
        const QModelIndex idx = index(static_cast<int>(m_entries.size()) - 1);
        emit dataChanged(idx, idx, roles);
    }
}

void ChatMessageModel::updateLiveDuration(const QString &durationText)
{
    if (m_entries.empty()) return;
    Entry &e = m_entries.back();
    if (!e.streaming) return;
    if (e.raw.value(QStringLiteral("traceDuration")).toString() == durationText) return;
    e.raw.insert(QStringLiteral("traceDuration"), durationText);
    e.raw.insert(QStringLiteral("traceMs"), durationText);
    const QModelIndex idx = index(static_cast<int>(m_entries.size()) - 1);
    emit dataChanged(idx, idx, {TraceDurationRole});
}

void ChatMessageModel::upsertToolCall(const QVariantMap &toolCall)
{
    if (m_entries.empty()) return;
    Entry &e = m_entries.back();
    if (e.raw.value(QStringLiteral("role")).toString() != QLatin1String("assistant")) return;

    const QString id = toolCall.value(QStringLiteral("id")).toString();
    QVariantList calls = e.raw.value(QStringLiteral("toolCalls")).toList();
    bool updated = false;
    if (!id.isEmpty()) {
        for (int i = 0; i < calls.size(); ++i) {
            QVariantMap existing = calls[i].toMap();
            if (existing.value(QStringLiteral("id")).toString() == id) {
                for (auto it = toolCall.constBegin(); it != toolCall.constEnd(); ++it) {
                    if (it.key() == QLatin1String("outputDelta")) {
                        QString out = existing.value(QStringLiteral("output")).toString();
                        out.append(it.value().toString());
                        if (out.size() > 16384) out = out.right(16384);
                        existing.insert(QStringLiteral("output"), out);
                    } else if (!it.value().toString().isEmpty() || it.key() == QLatin1String("exitCode")) {
                        existing.insert(it.key(), it.value());
                    }
                }
                calls[i] = existing;
                updated = true;
                break;
            }
        }
    }
    if (!updated) {
        QVariantMap fresh = toolCall;
        if (fresh.contains(QStringLiteral("outputDelta"))) {
            fresh.insert(QStringLiteral("output"), fresh.take(QStringLiteral("outputDelta")));
        }
        calls.append(fresh);
    }

    e.raw.insert(QStringLiteral("toolCalls"), calls);
    const QModelIndex idx = index(static_cast<int>(m_entries.size()) - 1);
    emit dataChanged(idx, idx, {ToolCallsRole});
    emit messageContentMutated(static_cast<qint64>(e.messageSeq), 299, 999, false);
}

void ChatMessageModel::finalizeStreamingRow(const QVariantMap &finalFields)
{
    if (m_entries.empty()) return;
    Entry &e = m_entries.back();
    if (e.raw.value(QStringLiteral("role")).toString() != QLatin1String("assistant")) return;

    for (auto it = finalFields.constBegin(); it != finalFields.constEnd(); ++it) {
        e.raw.insert(it.key(), it.value());
    }
    e.streaming = false;

    const QString fullText = e.raw.value(QStringLiteral("text")).toString();
    const QVariantList fullRawBlocks = fullText.isEmpty()
        ? QVariantList{}
        : MarkdownRenderer::parseMarkdownBlocks(fullText, m_darkMode, m_baseDir);
    const QVariantList displayUnits = fullRawBlocks.isEmpty()
        ? QVariantList{}
        : MarkdownRenderer::buildDisplayUnits(fullRawBlocks, true, m_darkMode, 1000);
    ensureCommittedModel(e)->syncBlocks(displayUnits);
    e.committedSourceCount = static_cast<int>(fullRawBlocks.size());
    e.committedOffset = static_cast<int>(fullText.size());
    e.tailBlocks.clear();
    if (e.tailModel) {
        e.tailModel->clear();
    }
    e.blocksReady = true;

    const QModelIndex idx = index(static_cast<int>(m_entries.size()) - 1);
    emit dataChanged(idx, idx, {
        KindRole, TextRole, TraceIconRole, TraceTextRole, TraceDurationRole,
        ReasoningTextRole, HasReasoningRole, NoticesRole,
        ToolCallsRole, TailBlocksRole, StreamingRole,
    });
    emit messageContentMutated(static_cast<qint64>(e.messageSeq),
                               1000,
                               std::numeric_limits<int>::max(),
                               true);
}

QVariantList ChatMessageModel::toVariantList() const
{
    QVariantList out;
    out.reserve(static_cast<qsizetype>(m_entries.size()));
    for (const Entry &e : m_entries) {
        out.append(e.raw);
    }
    return out;
}

QVariantMap ChatMessageModel::messageAt(int row) const
{
    if (row < 0 || row >= static_cast<int>(m_entries.size())) return {};
    return m_entries[static_cast<std::size_t>(row)].raw;
}

QString ChatMessageModel::formatDurationSeconds(std::int64_t ms)
{
    if (ms <= 0) return QString();
    if (ms < 60000) {
        const double sec = std::max(0.1, static_cast<double>(ms) / 1000.0);
        return QString::number(sec, 'f', 1) + QStringLiteral("s");
    }
    const std::int64_t totalSec = ms / 1000;
    const std::int64_t mins = totalSec / 60;
    const std::int64_t remSec = totalSec % 60;
    return QStringLiteral("%1m %2s").arg(mins).arg(remSec);
}

QString ChatMessageModel::normalizeDurationLabel(const QString &raw)
{
    const QString trimmed = raw.trimmed();
    if (trimmed.isEmpty()) return QString();
    static const QRegularExpression kMsRe(QStringLiteral("^(\\d+)\\s*ms$"), QRegularExpression::CaseInsensitiveOption);
    const QRegularExpressionMatch m = kMsRe.match(trimmed);
    if (m.hasMatch()) {
        const std::int64_t ms = m.captured(1).toLongLong();
        return formatDurationSeconds(ms);
    }
    if (trimmed == QLatin1String("0s") || trimmed == QLatin1String("0.0s")) {
        return QString();
    }
    return trimmed;
}

bool ChatMessageModel::isPlaceholderTraceText(const QString &text)
{
    return isPlaceholderText(text);
}

int ChatMessageModel::findSafeCommitBoundary(const QString &markdown, int fromOffset)
{
    const int n = static_cast<int>(markdown.size());
    if (fromOffset >= n) return fromOffset;

    bool inFence = false;
    QChar fenceChar;
    int fenceLen = 0;
    int safeBoundary = fromOffset;
    int pos = fromOffset;
    bool prevBlank = false;

    while (pos < n) {
        int lineEnd = markdown.indexOf(QLatin1Char('\n'), pos);
        const bool hasNewline = (lineEnd >= 0);
        if (!hasNewline) break;

        const QString line = markdown.mid(pos, lineEnd - pos);
        const int nextPos = lineEnd + 1;

        if (inFence) {
            if (isClosingFence(line, fenceChar, fenceLen)) {
                inFence = false;
                // Closing a fenced code block at newline is immediately commit-safe.
                safeBoundary = nextPos;
            }
            prevBlank = false;
        } else {
            QChar fc;
            int fl = 0;
            if (isFenceLine(line, fc, fl)) {
                inFence = true;
                fenceChar = fc;
                fenceLen = fl;
                prevBlank = false;
            } else if (line.trimmed().isEmpty()) {
                if (!prevBlank && nextPos > fromOffset) {
                    safeBoundary = nextPos;
                }
                prevBlank = true;
            } else {
                // Keep long blank-line-free lists or headings from piling up in the streaming tail.
                if (pos - safeBoundary >= kSoftListCommitThresholdChars
                    && !line.trimmed().startsWith(QLatin1Char('|'))
                    && looksLikeBlockStart(line)) {
                    safeBoundary = pos;
                }
                prevBlank = false;
            }
        }
        pos = nextPos;
    }

    return safeBoundary;
}

MarkdownBlockModel *ChatMessageModel::ensureCommittedModel(Entry &entry) const
{
    if (!entry.committedModel) {
        entry.committedModel = std::make_unique<MarkdownBlockModel>(
            const_cast<ChatMessageModel *>(this));
    }
    return entry.committedModel.get();
}

MarkdownBlockModel *ChatMessageModel::ensureTailModel(Entry &entry) const
{
    if (!entry.tailModel) {
        entry.tailModel = std::make_unique<MarkdownBlockModel>(
            const_cast<ChatMessageModel *>(this));
    }
    return entry.tailModel.get();
}

void ChatMessageModel::ensureBlocksParsed(Entry &entry) const
{
    if (entry.blocksReady) return;
    const QString text = entry.raw.value(QStringLiteral("text")).toString();
    const QVariantList rawBlocks = text.isEmpty()
        ? QVariantList{}
        : MarkdownRenderer::parseMarkdownBlocks(text, m_darkMode, m_baseDir);
    const QVariantList displayUnits = rawBlocks.isEmpty()
        ? QVariantList{}
        : MarkdownRenderer::buildDisplayUnits(rawBlocks, true, m_darkMode, 1000);
    ensureCommittedModel(entry)->resetBlocks(displayUnits);
    entry.committedSourceCount = static_cast<int>(rawBlocks.size());
    entry.tailBlocks.clear();
    if (entry.tailModel) {
        entry.tailModel->clear();
    }
    entry.committedOffset = static_cast<int>(text.size());
    entry.blocksReady = true;
}

bool ChatMessageModel::refreshStreamingBlocks(Entry &entry, bool allowHeavyTailParse)
{
    const QString text = entry.raw.value(QStringLiteral("text")).toString();
    const int safeCut = findSafeCommitBoundary(text, entry.committedOffset);
    if (safeCut > entry.committedOffset) {
        const QString newlyFinished = text.mid(entry.committedOffset, safeCut - entry.committedOffset);
        const QVariantList newRawBlocks = MarkdownRenderer::parseMarkdownBlocks(newlyFinished, m_darkMode, m_baseDir);
        const QVariantList newUnits = MarkdownRenderer::buildDisplayUnits(
            newRawBlocks, true, m_darkMode, 1000 + entry.committedSourceCount);
        ensureCommittedModel(entry)->appendBlocks(newUnits);
        entry.committedSourceCount += static_cast<int>(newRawBlocks.size());
        entry.committedOffset = safeCut;
    }

    const QString tail = text.mid(entry.committedOffset);
    if (tail.trimmed().isEmpty()) {
        entry.tailParseDeferred = false;
        entry.tailBlocks.clear();
        ensureTailModel(entry)->clear();
        return false;
    }

    // Fast-path unclosed streaming code fences without running full tree-sitter on every tick.
    QString fencePrefix, fenceLang, fenceCode;
    if (splitUnclosedTrailingFence(tail, fencePrefix, fenceLang, fenceCode)) {
        QVariantList units;
        int nextUnitId = 1000 + entry.committedSourceCount;
        if (!fencePrefix.trimmed().isEmpty()) {
            const QVariantList preRaw = MarkdownRenderer::parseMarkdownBlocks(fencePrefix, m_darkMode, m_baseDir);
            units = MarkdownRenderer::buildDisplayUnits(preRaw, true, m_darkMode, nextUnitId);
            nextUnitId += static_cast<int>(preRaw.size());
        }
        units.append(QVariantMap{
            {QStringLiteral("kind"), QStringLiteral("code")},
            {QStringLiteral("language"), fenceLang},
            {QStringLiteral("rawCode"), fenceCode},
            {QStringLiteral("html"), escapeStreamingCodeHtml(fenceCode)},
            {QStringLiteral("plainText"), fenceCode},
            {QStringLiteral("unitId"), nextUnitId},
        });
        entry.tailParseDeferred = false;
        entry.tailBlocks = units;
        ensureTailModel(entry)->syncBlocks(entry.tailBlocks);
        return false;
    }

    const bool isHeavyStructuredTail = tail.size() > kHeavyTailThresholdChars
        || tail.contains(QLatin1String("\n|"));
    if (!allowHeavyTailParse && isHeavyStructuredTail) {
        entry.tailParseDeferred = true;
        return true;
    }
    entry.tailParseDeferred = false;
    const QVariantList tailRaw = MarkdownRenderer::parseMarkdownBlocks(tail, m_darkMode, m_baseDir);
    entry.tailBlocks = MarkdownRenderer::buildDisplayUnits(
        tailRaw, true, m_darkMode, 1000 + entry.committedSourceCount);
    ensureTailModel(entry)->syncBlocks(entry.tailBlocks);
    return false;
}

void ChatMessageModel::rebuildAllParsedBlocks()
{
    if (m_entries.empty()) return;
    for (Entry &entry : m_entries) {
        if (entry.raw.value(QStringLiteral("role")).toString() == QLatin1String("user")) continue;
        if (entry.committedModel) {
            entry.committedModel->clear();
        }
        entry.tailBlocks.clear();
        if (entry.tailModel) {
            entry.tailModel->clear();
        }
        entry.committedOffset = 0;
        entry.committedSourceCount = 0;
        if (entry.streaming) {
            refreshStreamingBlocks(entry, true);
        } else {
            entry.blocksReady = false;
            ensureBlocksParsed(entry);
        }
    }
    emit dataChanged(index(0), index(static_cast<int>(m_entries.size()) - 1),
                     {TailBlocksRole});
}

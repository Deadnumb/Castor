#include "app/bridge/chat_message_model.h"

#include "core/text/markdown_renderer.h"
#include "core/text/transcript_selection.h"

#include <QRegularExpression>
#include <algorithm>
#include <cmath>

namespace {

constexpr int kHeavyTailThresholdChars = 1400;
constexpr int kMaxNoticesPerRow = 12;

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

struct ExportUnitRecord {
    castor::text::UnitKey key;
    int pieceKind = 0;
    QString text;
    QString language;
    int tableRow = -1;
    int tableCol = -1;
};

void appendDisplayUnitRecords(std::uint64_t messageSeq, const QVariantMap &blk, std::vector<ExportUnitRecord> &out)
{
    const auto unitId = static_cast<std::uint32_t>(std::max(0, blk.value(QStringLiteral("unitId"), 1000).toInt()));
    const QString kind = blk.value(QStringLiteral("kind")).toString();
    const auto push = [&](std::uint32_t sub, castor::text::PieceKind pk, const QString &text, const QString &lang = {}, int row = -1, int col = -1) {
        out.push_back({{messageSeq, unitId, sub}, static_cast<int>(pk), text, lang, row, col});
    };
    if (kind == QLatin1String("prose") || kind == QLatin1String("heading") || kind == QLatin1String("paragraph")
        || kind == QLatin1String("list") || kind == QLatin1String("quote")) {
        push(0, castor::text::PieceKind::Prose, blk.value(QStringLiteral("plainText")).toString());
    } else if (kind == QLatin1String("rule")) {
        push(0, castor::text::PieceKind::Prose, QStringLiteral("---"));
    } else if (kind == QLatin1String("image")) {
        push(0, castor::text::PieceKind::AtomicCard, blk.value(QStringLiteral("plainText")).toString());
    } else if (kind == QLatin1String("code")) {
        push(0, castor::text::PieceKind::Code, blk.value(QStringLiteral("rawCode")).toString(), blk.value(QStringLiteral("language")).toString());
    } else if (kind == QLatin1String("diff")) {
        const QVariantList lines = blk.value(QStringLiteral("diffLines")).toList();
        const QString lang = blk.value(QStringLiteral("language")).toString();
        for (int l = 0; l < lines.size(); ++l) push(static_cast<std::uint32_t>(l), castor::text::PieceKind::Diff, lines[l].toMap().value(QStringLiteral("text")).toString(), lang);
    } else if (kind == QLatin1String("table")) {
        const QVariantList headers = blk.value(QStringLiteral("headers")).toList();
        const QStringList hPlain = blk.value(QStringLiteral("headerPlainTexts")).toStringList();
        const QVariantList rows = blk.value(QStringLiteral("rows")).toList();
        const QVariantList rPlains = blk.value(QStringLiteral("rowPlainTexts")).toList();
        const int hCols = static_cast<int>(std::max(headers.size(), hPlain.size()));
        const int rCount = static_cast<int>(std::max(rows.size(), rPlains.size()));
        int colCount = std::max(1, hCols);
        for (int r = 0; r < rCount; ++r)
            colCount = std::max(colCount, static_cast<int>(std::max(r < rows.size() ? rows[r].toList().size() : 0, r < rPlains.size() ? rPlains[r].toStringList().size() : 0)));
        for (int c = 0; c < hCols; ++c) push(static_cast<std::uint32_t>(c), castor::text::PieceKind::TableCell, c < hPlain.size() ? hPlain[c] : QString(), {}, 0, c);
        for (int r = 0; r < rCount; ++r) {
            const QStringList rp = (r < rPlains.size()) ? rPlains[r].toStringList() : QStringList{};
            const int rc = static_cast<int>(std::max(rp.size(), r < rows.size() ? rows[r].toList().size() : 0));
            for (int c = 0; c < rc; ++c) push(static_cast<std::uint32_t>((r + 1) * colCount + c), castor::text::PieceKind::TableCell, c < rp.size() ? rp[c] : QString(), {}, r + 1, c);
        }
    }
}

void collectEntryExportUnits(std::uint64_t messageSeq, const QVariantMap &raw, const MarkdownBlockModel *committed, const QVariantList &tailBlocks, std::vector<ExportUnitRecord> &out)
{
    const QVariantList notices = raw.value(QStringLiteral("notices")).toList();
    for (int i = 0; i < notices.size(); ++i) {
        out.push_back({{messageSeq, static_cast<std::uint32_t>(200 + i), 0}, static_cast<int>(castor::text::PieceKind::AtomicCard), notices[i].toMap().value(QStringLiteral("text")).toString(), {}, -1, -1});
    }
    const QVariantList calls = raw.value(QStringLiteral("toolCalls")).toList();
    for (int i = 0; i < calls.size(); ++i) {
        const QVariantMap m = calls[i].toMap();
        const QString title = m.value(QStringLiteral("title")).toString();
        const QString detail = m.value(QStringLiteral("detail")).toString();
        const QString summary = (!detail.isEmpty() && detail != title) ? (title + QStringLiteral(": ") + detail) : title;
        out.push_back({{messageSeq, static_cast<std::uint32_t>(300 + i * 2), 0}, static_cast<int>(castor::text::PieceKind::AtomicCard), summary, {}, -1, -1});
    }
    if (raw.value(QStringLiteral("role")).toString() == QLatin1String("user")) {
        const QString text = raw.value(QStringLiteral("text")).toString();
        if (!text.isEmpty()) out.push_back({{messageSeq, 1000, 0}, static_cast<int>(castor::text::PieceKind::Prose), text, {}, -1, -1});
        return;
    }
    if (committed) {
        for (const QVariant &bv : committed->blocks()) appendDisplayUnitRecords(messageSeq, bv.toMap(), out);
    }
    for (const QVariant &bv : tailBlocks) appendDisplayUnitRecords(messageSeq, bv.toMap(), out);
}

QVariantMap unitKeyToMap(const castor::text::UnitKey &key)
{
    if (!key.isValid()) return {};
    return QVariantMap{
        {QStringLiteral("messageSeq"), static_cast<qint64>(key.messageSeq)},
        {QStringLiteral("unitId"), static_cast<int>(key.unitId)},
        {QStringLiteral("sub"), static_cast<int>(key.sub)},
    };
}

} // namespace

MarkdownBlockModel::MarkdownBlockModel(QObject *parent)
    : QAbstractListModel(parent)
{
}

int MarkdownBlockModel::rowCount(const QModelIndex &parent) const
{
    if (parent.isValid()) return 0;
    return static_cast<int>(m_blocks.size());
}

QVariant MarkdownBlockModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_blocks.size()) {
        return {};
    }
    if (role == BlockDataRole) {
        return m_blocks.at(index.row());
    }
    return {};
}

QHash<int, QByteArray> MarkdownBlockModel::roleNames() const
{
    return {{BlockDataRole, "blockData"}};
}

void MarkdownBlockModel::appendBlocks(const QVariantList &blocks)
{
    if (blocks.isEmpty()) return;
    const int first = static_cast<int>(m_blocks.size());
    const int last = first + static_cast<int>(blocks.size()) - 1;
    beginInsertRows(QModelIndex(), first, last);
    for (const QVariant &blk : blocks) {
        m_blocks.append(blk);
    }
    endInsertRows();
    emit countChanged();
}

void MarkdownBlockModel::resetBlocks(const QVariantList &blocks)
{
    beginResetModel();
    m_blocks = blocks;
    endResetModel();
    emit countChanged();
}

void MarkdownBlockModel::clear()
{
    if (m_blocks.isEmpty()) return;
    beginResetModel();
    m_blocks.clear();
    endResetModel();
    emit countChanged();
}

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

void ChatMessageModel::appendAssistantDelta(const QString &delta, bool allowHeavyTailParse)
{
    if (delta.isEmpty() || m_entries.empty()) return;
    Entry &e = m_entries.back();
    if (e.raw.value(QStringLiteral("role")).toString() != QLatin1String("assistant")) return;

    QString text = e.raw.value(QStringLiteral("text")).toString();
    text.append(delta);
    e.raw.insert(QStringLiteral("text"), text);
    refreshStreamingBlocks(e, allowHeavyTailParse);

    const QModelIndex idx = index(static_cast<int>(m_entries.size()) - 1);
    emit dataChanged(idx, idx, {TextRole, TailBlocksRole});
    emit messageContentMutated(static_cast<qint64>(e.messageSeq), false);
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
    emit messageContentMutated(static_cast<qint64>(e.messageSeq), false);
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
    emit messageContentMutated(static_cast<qint64>(e.messageSeq), false);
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
    emit messageContentMutated(static_cast<qint64>(e.messageSeq), false);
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
    ensureCommittedModel(e)->resetBlocks(displayUnits);
    e.committedSourceCount = static_cast<int>(fullRawBlocks.size());
    e.committedOffset = static_cast<int>(fullText.size());
    e.tailBlocks.clear();
    e.blocksReady = true;

    const QModelIndex idx = index(static_cast<int>(m_entries.size()) - 1);
    emit dataChanged(idx, idx, {
        KindRole, TextRole, TraceIconRole, TraceTextRole, TraceDurationRole,
        ReasoningTextRole, HasReasoningRole, NoticesRole,
        ToolCallsRole, TailBlocksRole, StreamingRole,
    });
    emit messageContentMutated(static_cast<qint64>(e.messageSeq), true);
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

QVariantMap ChatMessageModel::firstUnitKeyMap() const
{
    std::vector<ExportUnitRecord> units;
    for (const Entry &e : m_entries) {
        units.clear();
        if (!e.blocksReady && e.raw.value(QStringLiteral("role")).toString() != QLatin1String("user")) {
            ensureBlocksParsed(const_cast<Entry &>(e));
        }
        collectEntryExportUnits(e.messageSeq, e.raw, e.committedModel.get(), e.tailBlocks, units);
        if (!units.empty()) return unitKeyToMap(units.front().key);
    }
    return {};
}

QVariantMap ChatMessageModel::lastUnitKeyMap() const
{
    std::vector<ExportUnitRecord> units;
    for (auto it = m_entries.rbegin(); it != m_entries.rend(); ++it) {
        const Entry &e = *it;
        units.clear();
        if (!e.blocksReady && e.raw.value(QStringLiteral("role")).toString() != QLatin1String("user")) {
            ensureBlocksParsed(const_cast<Entry &>(e));
        }
        collectEntryExportUnits(e.messageSeq, e.raw, e.committedModel.get(), e.tailBlocks, units);
        if (!units.empty()) return unitKeyToMap(units.back().key);
    }
    return {};
}

QVariantList ChatMessageModel::exportUnitsInRange(
    qint64 startSeq, int startUnitId, int startSub, qint64 endSeq, int endUnitId, int endSub) const
{
    castor::text::UnitKey startKey{static_cast<std::uint64_t>(std::max<qint64>(0, startSeq)),
                                   static_cast<std::uint32_t>(std::max(0, startUnitId)),
                                   static_cast<std::uint32_t>(std::max(0, startSub))};
    castor::text::UnitKey endKey{static_cast<std::uint64_t>(std::max<qint64>(0, endSeq)),
                                 static_cast<std::uint32_t>(std::max(0, endUnitId)),
                                 static_cast<std::uint32_t>(std::max(0, endSub))};
    if (endKey < startKey) std::swap(startKey, endKey);
    QVariantList result;
    std::vector<ExportUnitRecord> units;
    for (const Entry &e : m_entries) {
        if (e.messageSeq < startKey.messageSeq || e.messageSeq > endKey.messageSeq) continue;
        units.clear();
        if (!e.blocksReady && e.raw.value(QStringLiteral("role")).toString() != QLatin1String("user"))
            ensureBlocksParsed(const_cast<Entry &>(e));
        collectEntryExportUnits(e.messageSeq, e.raw, e.committedModel.get(), e.tailBlocks, units);
        for (const ExportUnitRecord &u : units) {
            if (u.key < startKey || u.key > endKey) continue;
            result.append(QVariantMap{
                {QStringLiteral("messageSeq"), static_cast<qint64>(u.key.messageSeq)},
                {QStringLiteral("unitId"), static_cast<int>(u.key.unitId)}, {QStringLiteral("sub"), static_cast<int>(u.key.sub)},
                {QStringLiteral("pieceKind"), u.pieceKind}, {QStringLiteral("text"), u.text}, {QStringLiteral("language"), u.language},
                {QStringLiteral("tableRow"), u.tableRow}, {QStringLiteral("tableCol"), u.tableCol}, {QStringLiteral("fullUnit"), true},
            });
        }
    }
    return result;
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
    entry.committedOffset = static_cast<int>(text.size());
    entry.blocksReady = true;
}

void ChatMessageModel::refreshStreamingBlocks(Entry &entry, bool allowHeavyTailParse)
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
        entry.tailBlocks.clear();
        return;
    }
    const bool isHeavyStructuredTail = tail.size() > kHeavyTailThresholdChars
        || tail.contains(QLatin1String("\n|"))
        || tail.contains(QLatin1String("```"));
    if (!allowHeavyTailParse && isHeavyStructuredTail) {
        return;
    }
    const QVariantList tailRaw = MarkdownRenderer::parseMarkdownBlocks(tail, m_darkMode, m_baseDir);
    entry.tailBlocks = MarkdownRenderer::buildDisplayUnits(
        tailRaw, true, m_darkMode, 1000 + entry.committedSourceCount);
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

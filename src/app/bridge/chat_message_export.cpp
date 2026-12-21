#include "app/bridge/chat_message_model.h"

#include "core/text/transcript_selection.h"

#include <algorithm>
#include <vector>

namespace {

struct ExportUnitRecord {
    castor::text::UnitKey key;
    int pieceKind = 0;
    QString text;
    QString language;
    int tableRow = -1;
    int tableCol = -1;
};

void appendDisplayUnitRecords(std::uint64_t messageSeq,
                              const QVariantMap &blk,
                              std::vector<ExportUnitRecord> &out)
{
    const auto unitId = static_cast<std::uint32_t>(
        std::max(0, blk.value(QStringLiteral("unitId"), 1000).toInt()));
    const QString kind = blk.value(QStringLiteral("kind")).toString();
    const auto push = [&](std::uint32_t sub,
                          castor::text::PieceKind pk,
                          const QString &text,
                          const QString &lang = {},
                          int row = -1,
                          int col = -1) {
        out.push_back({{messageSeq, unitId, sub}, static_cast<int>(pk), text, lang, row, col});
    };
    if (kind == QLatin1String("prose") || kind == QLatin1String("heading")
        || kind == QLatin1String("paragraph") || kind == QLatin1String("list")
        || kind == QLatin1String("quote")) {
        push(0, castor::text::PieceKind::Prose, blk.value(QStringLiteral("plainText")).toString());
    } else if (kind == QLatin1String("rule")) {
        push(0, castor::text::PieceKind::Prose, QStringLiteral("---"));
    } else if (kind == QLatin1String("image")) {
        push(0, castor::text::PieceKind::AtomicCard,
             blk.value(QStringLiteral("plainText")).toString());
    } else if (kind == QLatin1String("code")) {
        push(0, castor::text::PieceKind::Code, blk.value(QStringLiteral("rawCode")).toString(),
             blk.value(QStringLiteral("language")).toString());
    } else if (kind == QLatin1String("diff")) {
        const QVariantList lines = blk.value(QStringLiteral("diffLines")).toList();
        const QString lang = blk.value(QStringLiteral("language")).toString();
        for (int l = 0; l < lines.size(); ++l) {
            push(static_cast<std::uint32_t>(l), castor::text::PieceKind::Diff,
                 lines[l].toMap().value(QStringLiteral("text")).toString(), lang);
        }
    } else if (kind == QLatin1String("table")) {
        const QVariantList headers = blk.value(QStringLiteral("headers")).toList();
        const QStringList hPlain = blk.value(QStringLiteral("headerPlainTexts")).toStringList();
        const QVariantList rows = blk.value(QStringLiteral("rows")).toList();
        const QVariantList rPlains = blk.value(QStringLiteral("rowPlainTexts")).toList();
        const int hCols = static_cast<int>(std::max(headers.size(), hPlain.size()));
        const int rCount = static_cast<int>(std::max(rows.size(), rPlains.size()));
        int colCount = std::max(1, hCols);
        for (int r = 0; r < rCount; ++r) {
            colCount = std::max(colCount,
                                static_cast<int>(std::max(
                                    r < rows.size() ? rows[r].toList().size() : 0,
                                    r < rPlains.size() ? rPlains[r].toStringList().size() : 0)));
        }
        for (int c = 0; c < hCols; ++c) {
            push(static_cast<std::uint32_t>(c), castor::text::PieceKind::TableCell,
                 c < hPlain.size() ? hPlain[c] : QString(), {}, 0, c);
        }
        for (int r = 0; r < rCount; ++r) {
            const QStringList rp = (r < rPlains.size()) ? rPlains[r].toStringList() : QStringList{};
            const int rc = static_cast<int>(
                std::max(rp.size(), r < rows.size() ? rows[r].toList().size() : 0));
            for (int c = 0; c < rc; ++c) {
                push(static_cast<std::uint32_t>((r + 1) * colCount + c),
                     castor::text::PieceKind::TableCell,
                     c < rp.size() ? rp[c] : QString(), {}, r + 1, c);
            }
        }
    }
}

void collectEntryExportUnits(std::uint64_t messageSeq,
                             const QVariantMap &raw,
                             const MarkdownBlockModel *committed,
                             const QVariantList &tailBlocks,
                             std::vector<ExportUnitRecord> &out)
{
    const QVariantList notices = raw.value(QStringLiteral("notices")).toList();
    for (int i = 0; i < notices.size(); ++i) {
        out.push_back({{messageSeq, static_cast<std::uint32_t>(200 + i), 0},
                       static_cast<int>(castor::text::PieceKind::AtomicCard),
                       notices[i].toMap().value(QStringLiteral("text")).toString(), {}, -1, -1});
    }
    const QVariantList calls = raw.value(QStringLiteral("toolCalls")).toList();
    for (int i = 0; i < calls.size(); ++i) {
        const QVariantMap m = calls[i].toMap();
        const QString title = m.value(QStringLiteral("title")).toString();
        const QString detail = m.value(QStringLiteral("detail")).toString();
        const QString summary = (!detail.isEmpty() && detail != title)
            ? (title + QStringLiteral(": ") + detail)
            : title;
        out.push_back({{messageSeq, static_cast<std::uint32_t>(300 + i * 2), 0},
                       static_cast<int>(castor::text::PieceKind::AtomicCard),
                       summary, {}, -1, -1});
    }
    if (raw.value(QStringLiteral("role")).toString() == QLatin1String("user")) {
        const QString text = raw.value(QStringLiteral("text")).toString();
        if (!text.isEmpty()) {
            out.push_back({{messageSeq, 1000, 0},
                           static_cast<int>(castor::text::PieceKind::Prose), text, {}, -1, -1});
        }
        return;
    }
    if (committed) {
        for (const QVariant &bv : committed->blocks()) {
            appendDisplayUnitRecords(messageSeq, bv.toMap(), out);
        }
    }
    for (const QVariant &bv : tailBlocks) {
        appendDisplayUnitRecords(messageSeq, bv.toMap(), out);
    }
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

void MarkdownBlockModel::syncBlocks(const QVariantList &blocks)
{
    if (blocks.isEmpty()) {
        clear();
        return;
    }
    const auto sameSlotIdentity = [](const QVariant &a, const QVariant &b) {
        const QVariantMap ma = a.toMap();
        const QVariantMap mb = b.toMap();
        return ma.value(QStringLiteral("kind")).toString() == mb.value(QStringLiteral("kind")).toString()
            && ma.value(QStringLiteral("unitId")).toInt() == mb.value(QStringLiteral("unitId")).toInt();
    };

    const int oldCount = static_cast<int>(m_blocks.size());
    const int newCount = static_cast<int>(blocks.size());
    const int sharedCount = std::min(oldCount, newCount);
    for (int i = 0; i < sharedCount; ++i) {
        if (!sameSlotIdentity(m_blocks.at(i), blocks.at(i))) {
            resetBlocks(blocks);
            return;
        }
    }

    for (int i = 0; i < sharedCount; ++i) {
        if (m_blocks.at(i) != blocks.at(i)) {
            m_blocks[i] = blocks.at(i);
            const QModelIndex idx = index(i);
            emit dataChanged(idx, idx, {BlockDataRole});
        }
    }

    if (newCount > oldCount) {
        beginInsertRows(QModelIndex(), oldCount, newCount - 1);
        for (int i = oldCount; i < newCount; ++i) {
            m_blocks.append(blocks.at(i));
        }
        endInsertRows();
        emit countChanged();
    } else if (newCount < oldCount) {
        beginRemoveRows(QModelIndex(), newCount, oldCount - 1);
        while (m_blocks.size() > newCount) {
            m_blocks.removeLast();
        }
        endRemoveRows();
        emit countChanged();
    }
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
        if (!e.blocksReady && e.raw.value(QStringLiteral("role")).toString() != QLatin1String("user")) {
            ensureBlocksParsed(const_cast<Entry &>(e));
        }
        collectEntryExportUnits(e.messageSeq, e.raw, e.committedModel.get(), e.tailBlocks, units);
        for (const ExportUnitRecord &u : units) {
            if (u.key < startKey || u.key > endKey) continue;
            result.append(QVariantMap{
                {QStringLiteral("messageSeq"), static_cast<qint64>(u.key.messageSeq)},
                {QStringLiteral("unitId"), static_cast<int>(u.key.unitId)},
                {QStringLiteral("sub"), static_cast<int>(u.key.sub)},
                {QStringLiteral("pieceKind"), u.pieceKind},
                {QStringLiteral("text"), u.text},
                {QStringLiteral("language"), u.language},
                {QStringLiteral("tableRow"), u.tableRow},
                {QStringLiteral("tableCol"), u.tableCol},
                {QStringLiteral("fullUnit"), true},
            });
        }
    }
    return result;
}

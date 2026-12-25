#pragma once

#include <QAbstractListModel>
#include <QString>
#include <QVariantList>
#include <QVariantMap>
#include <cstdint>
#include <memory>
#include <vector>

/**
 * Append-only list model for committed Markdown blocks within a single chat row.
 * Emits rowsInserted on commit so mounted tables and code blocks stay alive
 * without teardown when subsequent blocks finish streaming.
 */
class MarkdownBlockModel : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(int count READ count NOTIFY countChanged)

public:
    enum Roles {
        BlockDataRole = Qt::UserRole + 1,
    };

    explicit MarkdownBlockModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QHash<int, QByteArray> roleNames() const override;

    int count() const { return static_cast<int>(m_blocks.size()); }
    const QVariantList &blocks() const { return m_blocks; }
    void appendBlocks(const QVariantList &blocks);
    void syncBlocks(const QVariantList &blocks);
    void resetBlocks(const QVariantList &blocks);
    void clear();

signals:
    void countChanged();

private:
    QVariantList m_blocks;
};

/**
 * Incremental QAbstractListModel backing the desktop chat transcript.
 *
 * Historical messages and completed top-level Markdown blocks of the active
 * streaming message stay frozen in memory; streaming deltas only re-parse the
 * tiny trailing unfinished block so high-throughput streams never stall the GUI.
 */
class ChatMessageModel : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(int count READ count NOTIFY countChanged)

public:
    enum Roles {
        RoleType = Qt::UserRole + 1,
        KindRole,
        TextRole,
        TraceIconRole,
        TraceTextRole,
        TraceDurationRole,
        ReasoningTextRole,
        HasReasoningRole,
        NoticesRole,
        ToolCallsRole,
        CommittedModelRole,
        TailModelRole,
        TailBlocksRole,
        StreamingRole,
        MessageSeqRole,
    };

    explicit ChatMessageModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QHash<int, QByteArray> roleNames() const override;

    int count() const { return static_cast<int>(m_entries.size()); }

    void setRenderContext(bool darkMode, const QString &baseDir);
    void refreshMarkdownStyle();
    void clear();
    void resetFromMessages(const QVariantList &messages);
    int appendMessage(const QVariantMap &msg, bool streaming = false);
    void removeLastMessage();

    // Incremental updates targeting the active streaming assistant row (last row).
    // Returns true when heavy tail parsing was deferred and needs a catch-up flush.
    bool appendAssistantDelta(const QString &delta, bool allowHeavyTailParse);
    void flushDeferredTail();
    void appendReasoningDelta(const QString &delta);
    void appendNotice(const QVariantMap &notice);
    void updateTrace(const QString &icon, const QString &text, const QString &durationText);
    void updateLiveDuration(const QString &durationText);
    void upsertToolCall(const QVariantMap &toolCall);
    void finalizeStreamingRow(const QVariantMap &finalFields);

    QVariantList toVariantList() const;
    QVariantMap messageAt(int row) const;

    Q_INVOKABLE QVariantMap firstUnitKeyMap() const;
    Q_INVOKABLE QVariantMap lastUnitKeyMap() const;
    Q_INVOKABLE QVariantList exportUnitsInRange(qint64 startSeq,
                                                int startUnitId,
                                                int startSub,
                                                qint64 endSeq,
                                                int endUnitId,
                                                int endSub) const;

    static QString formatDurationSeconds(std::int64_t ms);
    static QString normalizeDurationLabel(const QString &raw);
    static bool isPlaceholderTraceText(const QString &text);
    static int findSafeCommitBoundary(const QString &markdown, int fromOffset);

signals:
    void countChanged();
    void messageContentMutated(qint64 messageSeq,
                               int minUnitId,
                               int maxUnitId,
                               bool fullMessageReset);

private:
    struct Entry {
        QVariantMap raw;
        std::unique_ptr<MarkdownBlockModel> committedModel;
        std::unique_ptr<MarkdownBlockModel> tailModel;
        QVariantList tailBlocks;
        std::uint64_t messageSeq = 0;
        int committedOffset = 0;
        int committedSourceCount = 0;
        bool streaming = false;
        bool blocksReady = false;
        bool tailParseDeferred = false;
    };

    MarkdownBlockModel *ensureCommittedModel(Entry &entry) const;
    MarkdownBlockModel *ensureTailModel(Entry &entry) const;
    void ensureBlocksParsed(Entry &entry) const;
    bool refreshStreamingBlocks(Entry &entry, bool allowHeavyTailParse);
    void rebuildAllParsedBlocks();

    std::vector<Entry> m_entries;
    std::uint64_t m_nextMessageSeq = 1;
    bool m_darkMode = false;
    QString m_baseDir;
};

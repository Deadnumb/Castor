#pragma once

#include "core/text/treesitter_highlighter.h"
#include "platform/fs/win_dir_watcher.h"
#include "platform/fs/win_mmap_file.h"

#include <QAbstractListModel>
#include <QCache>
#include <QHash>
#include <QString>
#include <QVariantMap>

/**
 * Virtualized line-based document model backed by WinMmapFile, TreeSitterHighlighter,
 * and WinDirWatcher live reload. Edits live in a sparse line overlay so large files
 * can be browsed and patched without duplicating untouched lines in memory.
 */
class CodeDocumentModel : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(QString filePath READ filePath NOTIFY fileChanged)
    Q_PROPERTY(QString languageId READ languageId NOTIFY fileChanged)
    Q_PROPERTY(int lineCount READ lineCount NOTIFY fileChanged)
    Q_PROPERTY(qint64 fileSizeBytes READ fileSizeBytes NOTIFY fileChanged)
    Q_PROPERTY(bool isBinary READ isBinary NOTIFY fileChanged)
    Q_PROPERTY(bool dirty READ dirty NOTIFY dirtyChanged)
    Q_PROPERTY(bool editable READ editable WRITE setEditable NOTIFY editableChanged)
    Q_PROPERTY(int activeHighlightLine READ activeHighlightLine NOTIFY activeHighlightLineChanged)
    Q_PROPERTY(QString errorMessage READ errorMessage NOTIFY errorMessageChanged)
    Q_PROPERTY(bool externalConflict READ externalConflict NOTIFY externalConflictChanged)

public:
    enum Roles {
        LineNumberRole = Qt::UserRole + 1,
        RawTextRole,
        HighlightedHtmlRole,
        IsHighlightedLineRole,
    };

    explicit CodeDocumentModel(QObject *parent = nullptr);
    ~CodeDocumentModel() override;

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QHash<int, QByteArray> roleNames() const override;

    QString filePath() const { return m_filePath; }
    QString languageId() const { return m_languageId; }
    int lineCount() const;
    qint64 fileSizeBytes() const { return static_cast<qint64>(m_mmap.sizeBytes()); }
    bool isBinary() const { return m_mmap.isBinary(); }
    bool dirty() const { return m_dirty; }
    bool editable() const { return m_editable; }
    int activeHighlightLine() const { return m_activeHighlightLine; }
    QString errorMessage() const { return m_errorMessage; }
    bool externalConflict() const { return m_externalConflict; }

    void setEditable(bool editable);

    Q_INVOKABLE bool openFile(const QString &path);
    Q_INVOKABLE void reload();
    Q_INVOKABLE void scrollToLine(int line, int col = 0);
    Q_INVOKABLE void clearHighlightLine();
    Q_INVOKABLE void clearError();
    Q_INVOKABLE void setLineText(int lineIndex, const QString &text);
    Q_INVOKABLE bool save(bool force = false);
    Q_INVOKABLE void setPalette(const QVariantMap &colors);

signals:
    void fileChanged();
    void dirtyChanged();
    void editableChanged();
    void activeHighlightLineChanged();
    void errorMessageChanged();
    void externalConflictChanged();
    void scrollRequested(int lineIndex, int column);

private:
    struct Palette {
        QString text;
        QString keyword;
        QString type;
        QString string;
        QString number;
        QString comment;
        QString function;
        QString op;
        QString property;
        QString constant;
        QString punctuation;
    };

    bool loadInternal(const QString &path, bool restartWatcher);
    void startWatcherForFile(const QString &path);
    void stopWatcher();
    void reparseIfEligible();
    bool hasExternalModification(const QString &path) const;
    QString colorFor(castor::text::TokenKind kind) const;
    QString formatSpannedHtml(std::string_view line, const std::vector<castor::text::HighlightSpan> &spans) const;
    QString renderLineHtml(int lineIndex) const;
    QString rawLineText(int lineIndex) const;
    void setDirtyFlag(bool dirty);
    void setErrorMessage(const QString &message);
    void setExternalConflict(bool conflict);

    QString m_filePath;
    QString m_languageId;
    QString m_errorMessage;
    QString m_watchedDir;
    bool m_dirty = false;
    bool m_editable = false;
    bool m_ignoreNextReload = false;
    bool m_hasHighlightTree = false;
    bool m_externalConflict = false;
    bool m_usesCrLf = false;
    bool m_hasTrailingNewline = false;
    int m_cachedLineCount = 0;
    int m_activeHighlightLine = 0;
    qint64 m_loadedMtimeMs = -1;
    qint64 m_loadedFileSize = -1;

    castor::fs::WinMmapFile m_mmap;
    castor::text::TreeSitterHighlighter m_highlighter;
    mutable castor::text::TreeSitterHighlighter m_editHighlighter;
    castor::fs::WinDirWatcher m_watcher;

    QHash<int, QString> m_edits;
    mutable QCache<int, QString> m_htmlCache;
    Palette m_palette;
};

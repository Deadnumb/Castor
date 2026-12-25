#pragma once

#include <QAbstractListModel>
#include <QString>
#include <QVariantList>
#include <QVariantMap>
#include <atomic>
#include <cstdint>

/**
 * Virtualized QAbstractListModel exposing computed Git commit graph rows,
 * selected-commit file changes/diffs, and safe libgit2 branch/checkout actions.
 */
class GitGraphModel : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(QString repoPath READ repoPath WRITE setRepoPath NOTIFY repoPathChanged)
    Q_PROPERTY(QString filterText READ filterText WRITE setFilterText NOTIFY filterTextChanged)
    Q_PROPERTY(int count READ count NOTIFY countChanged)
    Q_PROPERTY(int maxColumns READ maxColumns NOTIFY graphChanged)
    Q_PROPERTY(bool loading READ loading NOTIFY loadingChanged)
    Q_PROPERTY(QString headBranch READ headBranch NOTIFY graphChanged)
    Q_PROPERTY(QString errorMessage READ errorMessage NOTIFY statusChanged)
    Q_PROPERTY(QString statusMessage READ statusMessage NOTIFY statusChanged)
    Q_PROPERTY(QString selectedCommitHash READ selectedCommitHash NOTIFY selectionChanged)
    Q_PROPERTY(QString selectedCommitShortHash READ selectedCommitShortHash NOTIFY selectionChanged)
    Q_PROPERTY(QString selectedCommitSubject READ selectedCommitSubject NOTIFY selectionChanged)
    Q_PROPERTY(QString selectedCommitAuthor READ selectedCommitAuthor NOTIFY selectionChanged)
    Q_PROPERTY(QString selectedCommitDate READ selectedCommitDate NOTIFY selectionChanged)
    Q_PROPERTY(QVariantList selectedCommitFiles READ selectedCommitFiles NOTIFY selectionChanged)
    Q_PROPERTY(QString selectedFilePath READ selectedFilePath NOTIFY diffChanged)
    Q_PROPERTY(QVariantList selectedFileDiffLines READ selectedFileDiffLines NOTIFY diffChanged)

public:
    enum Roles {
        CommitHashRole = Qt::UserRole + 1,
        ShortHashRole,
        ParentHashesRole,
        SubjectRole,
        AuthorRole,
        EmailRole,
        RelativeDateRole,
        RefsRole,
        ColumnRole,
        ColorIndexRole,
        IsHeadRole,
        IsMergeRole,
        ActiveLanesRole,
        SegmentsRole,
    };

    explicit GitGraphModel(QObject *parent = nullptr);
    ~GitGraphModel() override;

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QHash<int, QByteArray> roleNames() const override;

    QString repoPath() const { return m_repoPath; }
    void setRepoPath(const QString &path);

    QString filterText() const { return m_filterText; }
    void setFilterText(const QString &text);

    int count() const { return static_cast<int>(m_rows.size()); }
    int maxColumns() const { return m_maxColumns; }
    bool loading() const { return m_loading; }
    QString headBranch() const { return m_headBranch; }
    QString errorMessage() const { return m_errorMessage; }
    QString statusMessage() const { return m_statusMessage; }

    QString selectedCommitHash() const { return m_selectedCommitHash; }
    QString selectedCommitShortHash() const { return m_selectedCommitShortHash; }
    QString selectedCommitSubject() const { return m_selectedCommitSubject; }
    QString selectedCommitAuthor() const { return m_selectedCommitAuthor; }
    QString selectedCommitDate() const { return m_selectedCommitDate; }
    QVariantList selectedCommitFiles() const { return m_selectedCommitFiles; }
    QString selectedFilePath() const { return m_selectedFilePath; }
    QVariantList selectedFileDiffLines() const { return m_selectedFileDiffLines; }

    Q_INVOKABLE void refresh();
    Q_INVOKABLE void selectCommit(const QString &commitHash);
    Q_INVOKABLE void clearSelection();
    Q_INVOKABLE void selectFile(const QString &filePath);
    // Stateless per-tab commit inspection so multiple pinned commit diff tabs stay independent.
    Q_INVOKABLE QVariantMap loadCommitSnapshot(const QString &repoPath, const QString &commitHash) const;
    Q_INVOKABLE QVariantList loadCommitFileDiff(const QString &repoPath, const QString &commitHash, const QString &filePath) const;
    Q_INVOKABLE bool checkoutRef(const QString &refOrHash);
    Q_INVOKABLE bool createBranch(const QString &branchName, const QString &targetHash);
    Q_INVOKABLE void copyToClipboard(const QString &text) const;
    Q_INVOKABLE void clearStatus();

signals:
    void repoPathChanged();
    void filterTextChanged();
    void countChanged();
    void graphChanged();
    void loadingChanged();
    void statusChanged();
    void selectionChanged();
    void diffChanged();
    void repoMutated();

private:
    void applyFilter();
    bool matchesFilter(const QVariantMap &row, const QString &needle) const;
    void setError(const QString &err);
    void setStatus(const QString &msg);

    QString m_repoPath;
    QString m_filterText;
    QVariantList m_allRows;
    QVariantList m_rows;
    int m_maxColumns = 1;
    bool m_loading = false;
    QString m_headBranch;
    QString m_errorMessage;
    QString m_statusMessage;

    QString m_selectedCommitHash;
    QString m_selectedCommitShortHash;
    QString m_selectedCommitSubject;
    QString m_selectedCommitAuthor;
    QString m_selectedCommitDate;
    QVariantList m_selectedCommitFiles;
    QString m_selectedFilePath;
    QVariantList m_selectedFileDiffLines;

    std::atomic<std::uint64_t> m_loadGeneration{0};
    std::atomic<std::uint64_t> m_diffGeneration{0};
};

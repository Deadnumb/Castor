#pragma once

#include <QFont>
#include <QHash>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>

// Recursive binary tab-group split tree paired with a flat live-tab metadata pool,
// isolated per workspace id inside layoutsByWorkspace[workspaceId].
// Layout-only mutations (splitting, dragging tabs across groups, or switching active tabs)
// emit layoutChanged() without allTabsChanged(), keeping live terminals and chats alive.
class WorkspaceLayoutStore : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString skin READ skin WRITE setSkin NOTIFY skinChanged)
    Q_PROPERTY(QString terminalTheme READ terminalTheme WRITE setTerminalTheme NOTIFY terminalThemeChanged)
    Q_PROPERTY(QString uiFont READ uiFont WRITE setUiFont NOTIFY uiFontChanged)
    Q_PROPERTY(QString resolvedUiFont READ resolvedUiFont NOTIFY uiFontChanged)
    Q_PROPERTY(QString resolvedCodeFont READ resolvedCodeFont CONSTANT)
    Q_PROPERTY(QStringList availableUiFonts READ availableUiFonts CONSTANT)
    Q_PROPERTY(double uiScale READ uiScale WRITE setUiScale NOTIFY uiScaleChanged)
    Q_PROPERTY(double terminalScale READ terminalScale WRITE setTerminalScale NOTIFY categoryScalesChanged)
    Q_PROPERTY(double chatScale READ chatScale WRITE setChatScale NOTIFY categoryScalesChanged)
    Q_PROPERTY(double markdownScale READ markdownScale WRITE setMarkdownScale NOTIFY categoryScalesChanged)
    Q_PROPERTY(double codeScale READ codeScale WRITE setCodeScale NOTIFY categoryScalesChanged)
    Q_PROPERTY(double sidebarScale READ sidebarScale WRITE setSidebarScale NOTIFY categoryScalesChanged)
    Q_PROPERTY(QVariantMap categoryScales READ categoryScales NOTIFY categoryScalesChanged)
    Q_PROPERTY(bool sidebarCollapsed READ sidebarCollapsed WRITE setSidebarCollapsed NOTIFY sidebarChanged)
    Q_PROPERTY(int sidebarWidth READ sidebarWidth WRITE setSidebarWidth NOTIFY sidebarChanged)
    Q_PROPERTY(bool rightSidebarOpen READ rightSidebarOpen WRITE setRightSidebarOpen NOTIFY sidebarChanged)
    Q_PROPERTY(int rightSidebarWidth READ rightSidebarWidth WRITE setRightSidebarWidth NOTIFY sidebarChanged)
    Q_PROPERTY(QStringList leftPanels READ leftPanels NOTIFY sidebarChanged)
    Q_PROPERTY(QStringList rightPanels READ rightPanels NOTIFY sidebarChanged)
    Q_PROPERTY(QString activeLeftPanel READ activeLeftPanel WRITE setActiveLeftPanel NOTIFY sidebarChanged)
    Q_PROPERTY(QString activeRightPanel READ activeRightPanel WRITE setActiveRightPanel NOTIFY sidebarChanged)
    Q_PROPERTY(bool worktreesEnabled READ worktreesEnabled WRITE setWorktreesEnabled NOTIFY sidebarChanged)
    Q_PROPERTY(QVariantMap rootNode READ rootNode NOTIFY layoutChanged)
    Q_PROPERTY(QVariantList allTabs READ allTabs NOTIFY allTabsChanged)
    Q_PROPERTY(QString activeWorkspaceId READ activeWorkspaceId NOTIFY activeWorkspaceChanged)
    Q_PROPERTY(QString activeGroupId READ activeGroupId WRITE setActiveGroupId NOTIFY layoutChanged)
    Q_PROPERTY(QString zoomedGroupId READ zoomedGroupId NOTIFY zoomedGroupChanged)
    Q_PROPERTY(bool isGroupZoomed READ isGroupZoomed NOTIFY zoomedGroupChanged)
    Q_PROPERTY(QString activeTabId READ activeTabId NOTIFY layoutChanged)
    Q_PROPERTY(int groupCount READ groupCount NOTIFY layoutChanged)
    Q_PROPERTY(int layoutRevision READ layoutRevision NOTIFY layoutChanged)
    Q_PROPERTY(int dirtyRevision READ dirtyRevision NOTIFY dirtyTabsChanged)

public:
    explicit WorkspaceLayoutStore(const QString &dataDir = QString(), QObject *parent = nullptr);
    ~WorkspaceLayoutStore() override;

    QString skin() const { return m_skin; }
    void setSkin(const QString &skin);

    QString terminalTheme() const { return m_terminalTheme; }
    void setTerminalTheme(const QString &theme);

    QString uiFont() const { return m_uiFont; }
    void setUiFont(const QString &font);
    QString resolvedUiFont() const;
    QString resolvedCodeFont() const { return m_defaultCodeFont; }
    Q_INVOKABLE QFont codeEditorFont(int pixelSize) const;
    QStringList availableUiFonts() const { return m_availableUiFonts; }

    double uiScale() const { return m_uiScale; }
    void setUiScale(double scale);

    double terminalScale() const { return m_terminalScale; }
    void setTerminalScale(double scale);
    double chatScale() const { return m_chatScale; }
    void setChatScale(double scale);
    double markdownScale() const { return m_markdownScale; }
    void setMarkdownScale(double scale);
    double codeScale() const { return m_codeScale; }
    void setCodeScale(double scale);
    double sidebarScale() const { return m_sidebarScale; }
    void setSidebarScale(double scale);
    QVariantMap categoryScales() const;

    bool sidebarCollapsed() const { return m_sidebarCollapsed; }
    void setSidebarCollapsed(bool collapsed);

    int sidebarWidth() const { return m_sidebarWidth; }
    void setSidebarWidth(int width);

    bool rightSidebarOpen() const { return m_rightSidebarOpen; }
    void setRightSidebarOpen(bool open);

    int rightSidebarWidth() const { return m_rightSidebarWidth; }
    void setRightSidebarWidth(int width);

    QStringList leftPanels() const { return m_leftPanels; }
    QStringList rightPanels() const { return m_rightPanels; }
    QString activeLeftPanel() const { return m_activeLeftPanel; }
    void setActiveLeftPanel(const QString &panelId);
    QString activeRightPanel() const { return m_activeRightPanel; }
    void setActiveRightPanel(const QString &panelId);
    Q_INVOKABLE void movePanel(const QString &panelId, const QString &targetSide, int targetIndex = -1);
    Q_INVOKABLE void focusPanel(const QString &panelId);

    bool worktreesEnabled() const { return m_worktreesEnabled; }
    void setWorktreesEnabled(bool enabled);

    QVariantMap rootNode() const { return m_rootNode; }
    QVariantList allTabs() const { return m_allTabs; }
    QString activeWorkspaceId() const { return m_activeWorkspaceId; }
    QString activeGroupId() const { return m_activeGroupId; }
    void setActiveGroupId(const QString &groupId);
    QString zoomedGroupId() const { return m_zoomedGroupId; }
    bool isGroupZoomed() const { return !m_zoomedGroupId.isEmpty(); }
    QString activeTabId() const;
    int groupCount() const;
    int layoutRevision() const { return m_layoutRevision; }
    int dirtyRevision() const { return m_dirtyRevision; }
    Q_INVOKABLE void setTabDirty(const QString &tabId, bool dirty);
    Q_INVOKABLE bool isTabDirty(const QString &tabId) const;
    Q_INVOKABLE QStringList dirtyTabIds() const;

    Q_INVOKABLE void cycleSkin();
    Q_INVOKABLE void zoomIn();
    Q_INVOKABLE void zoomOut();
    Q_INVOKABLE void resetZoom();
    Q_INVOKABLE void adjustZoom(int steps);
    Q_INVOKABLE double categoryScale(const QString &category) const;
    Q_INVOKABLE void setCategoryScale(const QString &category, double scale);
    Q_INVOKABLE void adjustCategoryZoom(const QString &category, int steps);
    Q_INVOKABLE void resetCategoryZoom(const QString &category);

    Q_INVOKABLE bool switchWorkspace(const QString &workspaceId);
    Q_INVOKABLE QStringList knownWorkspaceIds() const;
    Q_INVOKABLE bool removeWorkspaceLayout(const QString &workspaceId);
    Q_INVOKABLE void toggleZoomGroup(const QString &groupId = QString());
    Q_INVOKABLE QString openFileTab(const QString &filePath,
                                    const QString &title = QString(),
                                    const QString &groupId = QString(),
                                    bool preview = true,
                                    const QString &projectPath = QString());
    // Unified preview/pinned inspection tab opener shared by files, Git Graph, and commit diffs.
    // Single-click preview replaces the group's single italic preview slot in place; double-click
    // or drag promotes the tab to pinned so multiple diffs/files can be compared side by side.
    Q_INVOKABLE QString openPreviewTab(const QString &kind,
                                       const QString &resourceKey,
                                       const QString &title,
                                       const QString &groupId = QString(),
                                       bool preview = true,
                                       const QString &projectPath = QString(),
                                       const QString &icon = QString());
    Q_INVOKABLE bool promotePreviewTab(const QString &tabId);
    Q_INVOKABLE QString findOrFocusSessionTab(const QString &sessionId);

    Q_INVOKABLE QString openTab(const QString &kind,
                                const QString &title = QString(),
                                const QString &filePath = QString(),
                                const QString &sessionId = QString(),
                                const QString &projectPath = QString(),
                                const QString &targetGroupId = QString());
    Q_INVOKABLE void activateTab(const QString &groupId, const QString &tabId);
    Q_INVOKABLE void closeTab(const QString &tabId);
    Q_INVOKABLE void closeGroup(const QString &groupId);
    Q_INVOKABLE void moveOrSplitTab(const QString &tabId, const QString &targetGroupId, const QString &zone);
    Q_INVOKABLE void moveTabToGroup(const QString &tabId, const QString &targetGroupId, int insertIndex = -1);
    Q_INVOKABLE bool swapGroup(const QString &groupId, const QString &directionOrTarget);
    Q_INVOKABLE QString ensureSessionTab(const QString &sessionId,
                                         const QString &title,
                                         const QString &projectPath,
                                         const QString &targetGroupId = QString());
    Q_INVOKABLE QString splitOrMoveSessionTab(const QString &sessionId,
                                              const QString &title,
                                              const QString &projectPath,
                                              const QString &zone = QStringLiteral("right"));
    Q_INVOKABLE bool resetWorkspaceLayout(const QString &workspaceId = QString());
    Q_INVOKABLE void closeSessionTabs(const QString &sessionId);
    // Reconciles chat tabs in workspaceId 1:1 with the workspace's agent sessions
    // while leaving non-chat tabs (terminal, files, git) and split geometry intact.
    Q_INVOKABLE void syncWorkspaceSessionTabs(const QString &workspaceId, const QVariantList &sessions);
    Q_INVOKABLE bool bindTabSession(const QString &tabId,
                                    const QString &sessionId,
                                    const QString &title = QString());
    Q_INVOKABLE QString splitGroupNewTab(const QString &groupId,
                                         const QString &orientation,
                                         const QString &kind,
                                         const QString &projectPath = QString());
    Q_INVOKABLE void setSplitRatio(const QString &splitId, double ratio);
    Q_INVOKABLE void updateTabTitle(const QString &tabId, const QString &title);
    Q_INVOKABLE QVariantMap tabInfo(const QString &tabId) const;
    Q_INVOKABLE QString groupIdForTab(const QString &tabId) const;
    Q_INVOKABLE bool isTabActiveInItsGroup(const QString &tabId) const;
    Q_INVOKABLE void saveNow();

signals:
    void skinChanged();
    void terminalThemeChanged();
    void uiFontChanged();
    void uiScaleChanged();
    void categoryScalesChanged();
    void sidebarChanged();
    void activeWorkspaceChanged();
    void zoomedGroupChanged();
    void allTabsChanged();
    void layoutChanged();
    void dirtyTabsChanged();

private:
    struct WorkspaceSplitState {
        QVariantMap rootNode;
        QVariantList allTabs;
        QString activeGroupId = QStringLiteral("grp-1");
        QString zoomedGroupId;
    };

    QString storagePath() const;
    void scheduleSave();
    void loadOrInit();
    void initEmptyLayout();
    void stashActiveWorkspaceState();
    void sanitizeZoomedGroup();
    bool promotePreviewTabInternal(const QString &tabId, bool emitAndSave);

    QString m_dataDir;
    QString m_skin = QStringLiteral("dark");
    QString m_terminalTheme = QStringLiteral("dark");
    QString m_uiFont;
    QString m_defaultUiFont;
    QString m_defaultCodeFont;
    QStringList m_availableUiFonts;
    double m_uiScale = 1.0;
    double m_terminalScale = 1.0;
    double m_chatScale = 1.0;
    double m_markdownScale = 1.0;
    double m_codeScale = 1.0;
    double m_sidebarScale = 1.0;
    bool m_sidebarCollapsed = false;
    int m_sidebarWidth = 252;
    bool m_rightSidebarOpen = true;
    int m_rightSidebarWidth = 284;
    QStringList m_leftPanels{QStringLiteral("sessions")};
    QStringList m_rightPanels{QStringLiteral("git"), QStringLiteral("files")};
    QString m_activeLeftPanel = QStringLiteral("sessions");
    QString m_activeRightPanel = QStringLiteral("git");
    bool m_worktreesEnabled = false;
    QTimer m_saveTimer;
    QString m_activeWorkspaceId = QStringLiteral("default");
    QHash<QString, WorkspaceSplitState> m_layoutsByWorkspace;
    QVariantMap m_rootNode;
    QVariantList m_allTabs;
    QString m_activeGroupId = QStringLiteral("grp-1");
    QString m_zoomedGroupId;
    int m_nextId = 20;
    int m_layoutRevision = 1;
    QSet<QString> m_dirtyTabs;
    int m_dirtyRevision = 0;
};

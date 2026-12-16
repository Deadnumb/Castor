#pragma once

#include <QObject>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

class WorkspaceLayoutStore : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString skin READ skin WRITE setSkin NOTIFY skinChanged)
    Q_PROPERTY(bool sidebarCollapsed READ sidebarCollapsed WRITE setSidebarCollapsed NOTIFY sidebarChanged)
    Q_PROPERTY(bool worktreesEnabled READ worktreesEnabled WRITE setWorktreesEnabled NOTIFY sidebarChanged)
    Q_PROPERTY(QString activeTabId READ activeTabId WRITE setActiveTabId NOTIFY tabsChanged)
    Q_PROPERTY(QString focusedPaneId READ focusedPaneId WRITE setFocusedPaneId NOTIFY focusedPaneChanged)
    Q_PROPERTY(QVariantList tabs READ tabs NOTIFY tabsChanged)
    Q_PROPERTY(QVariantMap activeTabRoot READ activeTabRoot NOTIFY tabsChanged)
    Q_PROPERTY(int revision READ revision NOTIFY tabsChanged)

public:
    explicit WorkspaceLayoutStore(const QString &dataDir = QString(), QObject *parent = nullptr);

    QString skin() const { return m_skin; }
    void setSkin(const QString &skin);

    bool sidebarCollapsed() const { return m_sidebarCollapsed; }
    void setSidebarCollapsed(bool collapsed);

    bool worktreesEnabled() const { return m_worktreesEnabled; }
    void setWorktreesEnabled(bool enabled);

    QString activeTabId() const { return m_activeTabId; }
    void setActiveTabId(const QString &tabId);

    QString focusedPaneId() const { return m_focusedPaneId; }
    void setFocusedPaneId(const QString &paneId);

    QVariantList tabs() const { return m_tabs; }
    QVariantMap activeTabRoot() const;
    int revision() const { return m_revision; }

    Q_INVOKABLE void cycleSkin();
    Q_INVOKABLE QString addTab(const QString &kind, const QString &title = QString());
    Q_INVOKABLE void closeTab(const QString &tabId);
    Q_INVOKABLE void splitPane(const QString &paneId, const QString &orientation, const QString &newKind = QStringLiteral("terminal"));
    Q_INVOKABLE void closePane(const QString &paneId);
    Q_INVOKABLE void resetDefaultLayout();
    Q_INVOKABLE void saveNow();

signals:
    void skinChanged();
    void sidebarChanged();
    void tabsChanged();
    void focusedPaneChanged();

private:
    QString storagePath() const;
    void loadOrSeed();
    void seedDefaultLayout();
    QVariantMap splitNodeRec(const QVariantMap &node, const QString &targetId, const QString &orientation, const QString &newKind, bool &didSplit);
    QVariantMap removeNodeRec(const QVariantMap &node, const QString &targetId, bool &removed);
    QString firstPaneId(const QVariantMap &node) const;

    QString m_dataDir;
    QString m_skin = QStringLiteral("light");
    bool m_sidebarCollapsed = false;
    bool m_worktreesEnabled = false;
    QString m_activeTabId = QStringLiteral("tab-main");
    QString m_focusedPaneId = QStringLiteral("term_primary_0");
    QVariantList m_tabs;
    int m_nextId = 10;
    int m_revision = 1;
};

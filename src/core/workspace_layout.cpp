#include "workspace_layout.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>

namespace {

QString normalizeSkin(const QString &raw)
{
    const QString s = raw.trimmed().toLower();
    if (s == QLatin1String("dark") || s == QLatin1String("pure")) {
        return s;
    }
    return QStringLiteral("light");
}

QVariantMap makePane(const QString &id, const QString &kind, const QString &title)
{
    return QVariantMap{
        {QStringLiteral("type"), QStringLiteral("pane")},
        {QStringLiteral("id"), id},
        {QStringLiteral("kind"), kind},
        {QStringLiteral("title"), title},
    };
}

QVariantMap makeSplit(const QString &orientation, double ratio, const QVariantMap &first, const QVariantMap &second)
{
    return QVariantMap{
        {QStringLiteral("type"), QStringLiteral("split")},
        {QStringLiteral("orientation"), orientation},
        {QStringLiteral("ratio"), ratio},
        {QStringLiteral("first"), first},
        {QStringLiteral("second"), second},
    };
}

} // namespace

WorkspaceLayoutStore::WorkspaceLayoutStore(const QString &dataDir, QObject *parent)
    : QObject(parent)
    , m_dataDir(dataDir)
{
    loadOrSeed();
}

QString WorkspaceLayoutStore::storagePath() const
{
    const QString base = m_dataDir.isEmpty()
        ? QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
        : m_dataDir;
    return QDir(base).filePath(QStringLiteral("workspace-layout.json"));
}

void WorkspaceLayoutStore::seedDefaultLayout()
{
    m_tabs.clear();

    // Matches verified Radix-v3 prototype: Chat on left (46%), Markdown (48%) + GPU Terminal (52%) stacked on right.
    const QVariantMap mainRoot = makeSplit(
        QStringLiteral("horizontal"),
        0.46,
        makePane(QStringLiteral("chat_pane"), QStringLiteral("chat"), QStringLiteral("Codex · app-server")),
        makeSplit(
            QStringLiteral("vertical"),
            0.48,
            makePane(QStringLiteral("markdown_pane"), QStringLiteral("markdown"), QStringLiteral("README.md")),
            makePane(QStringLiteral("term_primary_0"), QStringLiteral("terminal"), QStringLiteral("pwsh 7"))));

    m_tabs.append(QVariantMap{
        {QStringLiteral("id"), QStringLiteral("tab-main")},
        {QStringLiteral("title"), QStringLiteral("Workspace")},
        {QStringLiteral("icon"), QStringLiteral("layoutGrid")},
        {QStringLiteral("root"), mainRoot},
    });
    m_tabs.append(QVariantMap{
        {QStringLiteral("id"), QStringLiteral("tab-term")},
        {QStringLiteral("title"), QStringLiteral("pwsh 7")},
        {QStringLiteral("icon"), QStringLiteral("terminal")},
        {QStringLiteral("root"), makePane(QStringLiteral("term_full_1"), QStringLiteral("terminal"), QStringLiteral("pwsh 7"))},
    });
    m_tabs.append(QVariantMap{
        {QStringLiteral("id"), QStringLiteral("tab-md")},
        {QStringLiteral("title"), QStringLiteral("README.md")},
        {QStringLiteral("icon"), QStringLiteral("doc")},
        {QStringLiteral("root"), makePane(QStringLiteral("md_full_1"), QStringLiteral("markdown"), QStringLiteral("README.md"))},
    });

    m_activeTabId = QStringLiteral("tab-main");
    m_focusedPaneId = QStringLiteral("term_primary_0");
}

void WorkspaceLayoutStore::loadOrSeed()
{
    QFile f(storagePath());
    if (f.exists() && f.open(QIODevice::ReadOnly)) {
        const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
        if (doc.isObject()) {
            const QJsonObject obj = doc.object();
            const QVariantList loadedTabs = obj.value(QStringLiteral("tabs")).toArray().toVariantList();
            if (!loadedTabs.isEmpty()) {
                m_skin = normalizeSkin(obj.value(QStringLiteral("skin")).toString());
                m_sidebarCollapsed = obj.value(QStringLiteral("sidebarCollapsed")).toBool(false);
                m_worktreesEnabled = obj.value(QStringLiteral("worktreesEnabled")).toBool(false);
                m_tabs = loadedTabs;
                m_activeTabId = obj.value(QStringLiteral("activeTabId")).toString();
                bool foundActive = false;
                for (const QVariant &t : m_tabs) {
                    if (t.toMap().value(QStringLiteral("id")).toString() == m_activeTabId) {
                        foundActive = true;
                        break;
                    }
                }
                if (!foundActive) {
                    m_activeTabId = m_tabs.first().toMap().value(QStringLiteral("id")).toString();
                }
                m_focusedPaneId = firstPaneId(activeTabRoot());
                return;
            }
        }
    }
    seedDefaultLayout();
}

void WorkspaceLayoutStore::saveNow()
{
    const QString path = storagePath();
    QDir().mkpath(QFileInfo(path).absolutePath());

    QJsonObject obj;
    obj.insert(QStringLiteral("version"), 1);
    obj.insert(QStringLiteral("skin"), m_skin);
    obj.insert(QStringLiteral("sidebarCollapsed"), m_sidebarCollapsed);
    obj.insert(QStringLiteral("worktreesEnabled"), m_worktreesEnabled);
    obj.insert(QStringLiteral("activeTabId"), m_activeTabId);
    obj.insert(QStringLiteral("tabs"), QJsonArray::fromVariantList(m_tabs));

    QFile f(path);
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        f.write(QJsonDocument(obj).toJson(QJsonDocument::Indented));
    }
}

void WorkspaceLayoutStore::setSkin(const QString &skin)
{
    const QString norm = normalizeSkin(skin);
    if (m_skin == norm) return;
    m_skin = norm;
    saveNow();
    emit skinChanged();
}

void WorkspaceLayoutStore::cycleSkin()
{
    if (m_skin == QLatin1String("light")) setSkin(QStringLiteral("dark"));
    else if (m_skin == QLatin1String("dark")) setSkin(QStringLiteral("pure"));
    else setSkin(QStringLiteral("light"));
}

void WorkspaceLayoutStore::setSidebarCollapsed(bool collapsed)
{
    if (m_sidebarCollapsed == collapsed) return;
    m_sidebarCollapsed = collapsed;
    saveNow();
    emit sidebarChanged();
}

void WorkspaceLayoutStore::setWorktreesEnabled(bool enabled)
{
    if (m_worktreesEnabled == enabled) return;
    m_worktreesEnabled = enabled;
    saveNow();
    emit sidebarChanged();
}

void WorkspaceLayoutStore::setActiveTabId(const QString &tabId)
{
    if (m_activeTabId == tabId) return;
    for (const QVariant &t : m_tabs) {
        if (t.toMap().value(QStringLiteral("id")).toString() == tabId) {
            m_activeTabId = tabId;
            m_focusedPaneId = firstPaneId(t.toMap().value(QStringLiteral("root")).toMap());
            ++m_revision;
            saveNow();
            emit tabsChanged();
            emit focusedPaneChanged();
            return;
        }
    }
}

void WorkspaceLayoutStore::setFocusedPaneId(const QString &paneId)
{
    if (m_focusedPaneId == paneId || paneId.isEmpty()) return;
    m_focusedPaneId = paneId;
    emit focusedPaneChanged();
}

QVariantMap WorkspaceLayoutStore::activeTabRoot() const
{
    for (const QVariant &t : m_tabs) {
        const QVariantMap map = t.toMap();
        if (map.value(QStringLiteral("id")).toString() == m_activeTabId) {
            return map.value(QStringLiteral("root")).toMap();
        }
    }
    return m_tabs.isEmpty() ? QVariantMap{} : m_tabs.first().toMap().value(QStringLiteral("root")).toMap();
}

QString WorkspaceLayoutStore::firstPaneId(const QVariantMap &node) const
{
    if (node.value(QStringLiteral("type")).toString() == QLatin1String("pane")) {
        return node.value(QStringLiteral("id")).toString();
    }
    const QString a = firstPaneId(node.value(QStringLiteral("first")).toMap());
    return a.isEmpty() ? firstPaneId(node.value(QStringLiteral("second")).toMap()) : a;
}

QString WorkspaceLayoutStore::addTab(const QString &kind, const QString &title)
{
    const int n = ++m_nextId;
    const QString tabId = QStringLiteral("tab-%1").arg(n);
    const QString paneId = QStringLiteral("pane_%1_%2").arg(kind).arg(n);
    const QString icon = (kind == QLatin1String("terminal"))
        ? QStringLiteral("terminal")
        : (kind == QLatin1String("markdown") ? QStringLiteral("doc") : QStringLiteral("messageSquare"));
    const QString label = !title.trimmed().isEmpty()
        ? title.trimmed()
        : (kind == QLatin1String("terminal")
               ? QStringLiteral("pwsh 7")
               : (kind == QLatin1String("markdown") ? QStringLiteral("README.md") : QStringLiteral("Codex")));

    m_tabs.append(QVariantMap{
        {QStringLiteral("id"), tabId},
        {QStringLiteral("title"), label},
        {QStringLiteral("icon"), icon},
        {QStringLiteral("root"), makePane(paneId, kind, label)},
    });
    m_activeTabId = tabId;
    m_focusedPaneId = paneId;
    ++m_revision;
    saveNow();
    emit tabsChanged();
    emit focusedPaneChanged();
    return tabId;
}

void WorkspaceLayoutStore::closeTab(const QString &tabId)
{
    if (m_tabs.size() <= 1) return;
    for (int i = 0; i < m_tabs.size(); ++i) {
        if (m_tabs[i].toMap().value(QStringLiteral("id")).toString() == tabId) {
            m_tabs.removeAt(i);
            if (m_activeTabId == tabId) {
                const int nextIdx = qMax(0, i - 1);
                m_activeTabId = m_tabs[nextIdx].toMap().value(QStringLiteral("id")).toString();
                m_focusedPaneId = firstPaneId(activeTabRoot());
            }
            ++m_revision;
            saveNow();
            emit tabsChanged();
            emit focusedPaneChanged();
            return;
        }
    }
}

QVariantMap WorkspaceLayoutStore::splitNodeRec(const QVariantMap &node,
                                               const QString &targetId,
                                               const QString &orientation,
                                               const QString &newKind,
                                               bool &didSplit)
{
    if (node.value(QStringLiteral("type")).toString() == QLatin1String("pane")) {
        if (node.value(QStringLiteral("id")).toString() != targetId) {
            return node;
        }
        didSplit = true;
        const int n = ++m_nextId;
        const QString newId = (newKind == QLatin1String("terminal"))
            ? QStringLiteral("term_split_%1").arg(n)
            : QStringLiteral("pane_%1_%2").arg(newKind).arg(n);
        const QString title = (newKind == QLatin1String("terminal"))
            ? QStringLiteral("pwsh 7")
            : (newKind == QLatin1String("markdown") ? QStringLiteral("README.md") : QStringLiteral("Codex"));
        m_focusedPaneId = newId;
        return makeSplit(orientation, 0.5, node, makePane(newId, newKind, title));
    }

    QVariantMap copy = node;
    copy.insert(QStringLiteral("first"), splitNodeRec(node.value(QStringLiteral("first")).toMap(), targetId, orientation, newKind, didSplit));
    if (!didSplit) {
        copy.insert(QStringLiteral("second"), splitNodeRec(node.value(QStringLiteral("second")).toMap(), targetId, orientation, newKind, didSplit));
    }
    return copy;
}

void WorkspaceLayoutStore::splitPane(const QString &paneId, const QString &orientation, const QString &newKind)
{
    const QString target = paneId.isEmpty() ? m_focusedPaneId : paneId;
    const QString orient = (orientation == QLatin1String("vertical")) ? QStringLiteral("vertical") : QStringLiteral("horizontal");
    for (int i = 0; i < m_tabs.size(); ++i) {
        QVariantMap tab = m_tabs[i].toMap();
        if (tab.value(QStringLiteral("id")).toString() != m_activeTabId) continue;
        bool didSplit = false;
        const QVariantMap nextRoot = splitNodeRec(tab.value(QStringLiteral("root")).toMap(), target, orient, newKind, didSplit);
        if (!didSplit) {
            const QString fallback = firstPaneId(tab.value(QStringLiteral("root")).toMap());
            const QVariantMap retryRoot = splitNodeRec(tab.value(QStringLiteral("root")).toMap(), fallback, orient, newKind, didSplit);
            if (!didSplit) return;
            tab.insert(QStringLiteral("root"), retryRoot);
        } else {
            tab.insert(QStringLiteral("root"), nextRoot);
        }
        m_tabs[i] = tab;
        ++m_revision;
        saveNow();
        emit tabsChanged();
        emit focusedPaneChanged();
        return;
    }
}

QVariantMap WorkspaceLayoutStore::removeNodeRec(const QVariantMap &node, const QString &targetId, bool &removed)
{
    if (node.value(QStringLiteral("type")).toString() == QLatin1String("pane")) {
        if (node.value(QStringLiteral("id")).toString() == targetId) {
            removed = true;
            return QVariantMap{};
        }
        return node;
    }

    bool remFirst = false;
    const QVariantMap a = removeNodeRec(node.value(QStringLiteral("first")).toMap(), targetId, remFirst);
    if (remFirst) {
        removed = true;
        if (a.isEmpty()) return node.value(QStringLiteral("second")).toMap();
        QVariantMap copy = node;
        copy.insert(QStringLiteral("first"), a);
        return copy;
    }

    bool remSecond = false;
    const QVariantMap b = removeNodeRec(node.value(QStringLiteral("second")).toMap(), targetId, remSecond);
    if (remSecond) {
        removed = true;
        if (b.isEmpty()) return node.value(QStringLiteral("first")).toMap();
        QVariantMap copy = node;
        copy.insert(QStringLiteral("second"), b);
        return copy;
    }
    return node;
}

void WorkspaceLayoutStore::closePane(const QString &paneId)
{
    for (int i = 0; i < m_tabs.size(); ++i) {
        QVariantMap tab = m_tabs[i].toMap();
        if (tab.value(QStringLiteral("id")).toString() != m_activeTabId) continue;
        bool removed = false;
        const QVariantMap nextRoot = removeNodeRec(tab.value(QStringLiteral("root")).toMap(), paneId, removed);
        if (!removed || nextRoot.isEmpty()) return; // Keep at least 1 pane per tab
        tab.insert(QStringLiteral("root"), nextRoot);
        m_tabs[i] = tab;
        m_focusedPaneId = firstPaneId(nextRoot);
        ++m_revision;
        saveNow();
        emit tabsChanged();
        emit focusedPaneChanged();
        return;
    }
}

void WorkspaceLayoutStore::resetDefaultLayout()
{
    seedDefaultLayout();
    ++m_revision;
    saveNow();
    emit tabsChanged();
    emit focusedPaneChanged();
}

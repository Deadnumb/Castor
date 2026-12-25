#include "workspace_layout.h"

#include "core/storage/storage_qt_codec.h"

#include <QHash>
#include <QSet>
#include <QStringList>

namespace {

QVariantMap makeGroup(const QString &id, const QVariantList &tabIds, const QString &activeTabId) {
    return castor::storage::makeLayoutGroup(id, tabIds, activeTabId);
}

// Appends tabId to groupId without stealing activeTabId when the group already has an active tab.
QVariantMap appendTabPreservingActive(const QVariantMap &node, const QString &groupId,
                                      const QString &tabId, bool &added) {
    if (node.value(QStringLiteral("type")).toString() == QLatin1String("group")) {
        if (node.value(QStringLiteral("id")).toString() != groupId) return node;
        QVariantMap copy = node;
        QVariantList ids = copy.value(QStringLiteral("tabIds")).toList();
        if (!ids.contains(tabId)) ids.append(tabId);
        copy.insert(QStringLiteral("tabIds"), ids);
        if (copy.value(QStringLiteral("activeTabId")).toString().isEmpty()) {
            copy.insert(QStringLiteral("activeTabId"), tabId);
        }
        added = true;
        return copy;
    }
    if (node.value(QStringLiteral("type")).toString() != QLatin1String("split")) return node;
    QVariantMap copy = node;
    copy.insert(QStringLiteral("first"),
                appendTabPreservingActive(node.value(QStringLiteral("first")).toMap(), groupId, tabId, added));
    if (!added) {
        copy.insert(QStringLiteral("second"),
                    appendTabPreservingActive(node.value(QStringLiteral("second")).toMap(), groupId, tabId, added));
    }
    return copy;
}

// Removes a leaf group from the split tree and promotes its surviving sibling.
QVariantMap removeGroupFromTree(const QVariantMap &node, const QString &groupId, bool &removed) {
    const QString type = node.value(QStringLiteral("type")).toString();
    if (type == QLatin1String("group")) {
        if (node.value(QStringLiteral("id")).toString() != groupId) return node;
        removed = true;
        return QVariantMap{};
    }
    if (type != QLatin1String("split")) return node;
    bool remFirst = false;
    const QVariantMap nextFirst = removeGroupFromTree(node.value(QStringLiteral("first")).toMap(), groupId, remFirst);
    if (remFirst) {
        removed = true;
        if (nextFirst.isEmpty()) return node.value(QStringLiteral("second")).toMap();
        QVariantMap copy = node;
        copy.insert(QStringLiteral("first"), nextFirst);
        return copy;
    }
    bool remSecond = false;
    const QVariantMap nextSecond = removeGroupFromTree(node.value(QStringLiteral("second")).toMap(), groupId, remSecond);
    if (remSecond) {
        removed = true;
        if (nextSecond.isEmpty()) return node.value(QStringLiteral("first")).toMap();
        QVariantMap copy = node;
        copy.insert(QStringLiteral("second"), nextSecond);
        return copy;
    }
    return node;
}

struct SessionSpec {
    QString id;
    QString title;
    QString projectPath;
    QString vendor;
};

QString preferredChatGroupId(const QVariantMap &rootNode, const QVariantList &allTabs, const QString &activeGroupId) {
    for (const QVariant &v : allTabs) {
        const QVariantMap m = v.toMap();
        if (m.value(QStringLiteral("kind")).toString() != QLatin1String("chat")) continue;
        const QString gid = castor::storage::findLayoutGroupContainingTab(rootNode, m.value(QStringLiteral("id")).toString());
        if (!gid.isEmpty()) return gid;
    }
    if (!activeGroupId.isEmpty() && castor::storage::layoutHasGroup(rootNode, activeGroupId)) {
        return activeGroupId;
    }
    const QString first = castor::storage::firstLayoutGroupId(rootNode);
    return first.isEmpty() ? QStringLiteral("grp-1") : first;
}

} // namespace

// Closes a split pane while migrating any 1:1 agent chat tabs inside it into a
// surviving group so collapsing a split never destroys workspace sessions.
void WorkspaceLayoutStore::closeGroup(const QString &groupId) {
    const QString target = groupId.trimmed();
    if (target.isEmpty() || !castor::storage::layoutHasGroup(m_rootNode, target)) return;

    const QVariantList grpTabIds = castor::storage::findLayoutGroup(m_rootNode, target)
                                       .value(QStringLiteral("tabIds"))
                                       .toList();
    QStringList chatTabIds;
    QSet<QString> disposableIds;
    for (const QVariant &v : grpTabIds) {
        const QString tid = v.toString();
        const QVariantMap info = tabInfo(tid);
        if (info.value(QStringLiteral("kind")).toString() == QLatin1String("chat")
            && !info.value(QStringLiteral("sessionId")).toString().isEmpty()) {
            chatTabIds.append(tid);
        } else {
            disposableIds.insert(tid);
        }
    }

    bool removed = false;
    QVariantMap nextRoot = removeGroupFromTree(m_rootNode, target, removed);
    if (!removed) return;

    if (nextRoot.isEmpty()) {
        QVariantList preserved;
        for (const QString &cid : chatTabIds) preserved.append(cid);
        nextRoot = makeGroup(QStringLiteral("grp-1"), preserved,
                             chatTabIds.isEmpty() ? QString() : chatTabIds.first());
    } else if (!chatTabIds.isEmpty()) {
        const QString destGroup = castor::storage::firstLayoutGroupId(nextRoot);
        if (!destGroup.isEmpty()) {
            for (const QString &cid : chatTabIds) {
                bool added = false;
                nextRoot = appendTabPreservingActive(nextRoot, destGroup, cid, added);
            }
        }
    }

    m_rootNode = nextRoot;
    for (int i = m_allTabs.size() - 1; i >= 0; --i) {
        if (disposableIds.contains(m_allTabs[i].toMap().value(QStringLiteral("id")).toString())) {
            m_allTabs.removeAt(i);
        }
    }
    if (!castor::storage::layoutHasGroup(m_rootNode, m_activeGroupId)) {
        m_activeGroupId = castor::storage::firstLayoutGroupId(m_rootNode);
    }
    sanitizeZoomedGroup();
    const bool clearedDirty = !disposableIds.isEmpty() && m_dirtyTabs.intersects(disposableIds);
    if (clearedDirty) {
        m_dirtyTabs.subtract(disposableIds);
        ++m_dirtyRevision;
    }
    ++m_layoutRevision;
    saveNow();
    if (clearedDirty) emit dirtyTabsChanged();
    if (!disposableIds.isEmpty()) emit allTabsChanged();
    emit layoutChanged();
}

void WorkspaceLayoutStore::syncWorkspaceSessionTabs(const QString &workspaceId, const QVariantList &sessions) {
    const QString targetWs = workspaceId.trimmed();
    if (targetWs.isEmpty()) return;

    QList<SessionSpec> ordered;
    QHash<QString, SessionSpec> byId;
    ordered.reserve(sessions.size());
    for (const QVariant &sv : sessions) {
        const QVariantMap m = sv.toMap();
        const QString sid = m.value(QStringLiteral("id")).toString().trimmed();
        if (sid.isEmpty() || byId.contains(sid)) continue;
        const QString title = m.value(QStringLiteral("title")).toString().trimmed();
        SessionSpec spec{
            sid,
            title.isEmpty() ? QStringLiteral("新对话") : title,
            m.value(QStringLiteral("projectPath")).toString(),
            m.value(QStringLiteral("vendor")).toString(),
        };
        ordered.append(spec);
        byId.insert(sid, spec);
    }

    const bool isActiveWs = (targetWs == m_activeWorkspaceId);
    if (!isActiveWs && !m_layoutsByWorkspace.contains(targetWs)) {
        m_layoutsByWorkspace.insert(
            targetWs,
            WorkspaceSplitState{makeGroup(QStringLiteral("grp-1"), QVariantList{}, QString()),
                                QVariantList{}, QStringLiteral("grp-1"), QString()});
    }

    QVariantMap &rootNode = isActiveWs ? m_rootNode : m_layoutsByWorkspace[targetWs].rootNode;
    QVariantList &allTabs = isActiveWs ? m_allTabs : m_layoutsByWorkspace[targetWs].allTabs;
    QString &activeGroupId = isActiveWs ? m_activeGroupId : m_layoutsByWorkspace[targetWs].activeGroupId;
    QString &zoomedGroupId = isActiveWs ? m_zoomedGroupId : m_layoutsByWorkspace[targetWs].zoomedGroupId;

    bool tabsMutated = false;
    bool layoutMutated = false;
    bool dirtyMutated = false;
    QSet<QString> seenSessionIds;
    QStringList staleTabIds;

    // 1. Keep every non-chat tab untouched; prune stale, empty-session, or duplicate chat tabs,
    // and sync title/vendor on surviving 1:1 session tabs.
    for (int i = 0; i < allTabs.size(); ++i) {
        QVariantMap tab = allTabs[i].toMap();
        if (tab.value(QStringLiteral("kind")).toString() != QLatin1String("chat")) continue;
        const QString tid = tab.value(QStringLiteral("id")).toString();
        const QString sid = tab.value(QStringLiteral("sessionId")).toString().trimmed();
        const bool mounted = !castor::storage::findLayoutGroupContainingTab(rootNode, tid).isEmpty();
        if (sid.isEmpty() || !byId.contains(sid) || seenSessionIds.contains(sid) || !mounted) {
            staleTabIds.append(tid);
            continue;
        }
        seenSessionIds.insert(sid);
        const SessionSpec &spec = byId[sid];
        bool entryChanged = false;
        if (tab.value(QStringLiteral("title")).toString() != spec.title) {
            tab.insert(QStringLiteral("title"), spec.title);
            entryChanged = true;
        }
        if (!spec.vendor.isEmpty() && tab.value(QStringLiteral("vendor")).toString() != spec.vendor) {
            tab.insert(QStringLiteral("vendor"), spec.vendor);
            entryChanged = true;
        }
        if (!spec.projectPath.isEmpty() && tab.value(QStringLiteral("projectPath")).toString() != spec.projectPath) {
            tab.insert(QStringLiteral("projectPath"), spec.projectPath);
            entryChanged = true;
        }
        if (entryChanged) {
            allTabs[i] = tab;
            tabsMutated = true;
        }
    }

    if (!staleTabIds.isEmpty()) {
        const QSet<QString> staleSet(staleTabIds.cbegin(), staleTabIds.cend());
        for (const QString &tid : staleTabIds) {
            const bool isSplit = (rootNode.value(QStringLiteral("type")).toString() == QLatin1String("split"));
            bool removed = false;
            const QVariantMap nextRoot = castor::storage::removeTabFromLayoutTree(rootNode, tid, isSplit, removed);
            if (removed) {
                rootNode = nextRoot.isEmpty() ? makeGroup(QStringLiteral("grp-1"), QVariantList{}, QString()) : nextRoot;
                layoutMutated = true;
            }
            if (m_dirtyTabs.remove(tid)) dirtyMutated = true;
        }
        for (int i = allTabs.size() - 1; i >= 0; --i) {
            if (staleSet.contains(allTabs[i].toMap().value(QStringLiteral("id")).toString())) {
                allTabs.removeAt(i);
                tabsMutated = true;
            }
        }
    }

    // 2. Materialize 1:1 tabs for any workspace session not yet present in this layout.
    QString destGroup = preferredChatGroupId(rootNode, allTabs, activeGroupId);
    for (const SessionSpec &spec : ordered) {
        if (seenSessionIds.contains(spec.id)) continue;
        const QString tabId = QStringLiteral("tab_chat_%1").arg(++m_nextId);
        allTabs.append(QVariantMap{
            {QStringLiteral("id"), tabId},
            {QStringLiteral("kind"), QStringLiteral("chat")},
            {QStringLiteral("title"), spec.title},
            {QStringLiteral("icon"), QStringLiteral("messageSquare")},
            {QStringLiteral("filePath"), QString()},
            {QStringLiteral("sessionId"), spec.id},
            {QStringLiteral("projectPath"), spec.projectPath},
            {QStringLiteral("vendor"), spec.vendor},
            {QStringLiteral("isPreview"), false},
        });
        if (!castor::storage::layoutHasGroup(rootNode, destGroup)) {
            rootNode = makeGroup(QStringLiteral("grp-1"), QVariantList{tabId}, tabId);
            destGroup = QStringLiteral("grp-1");
        } else {
            bool added = false;
            rootNode = appendTabPreservingActive(rootNode, destGroup, tabId, added);
        }
        seenSessionIds.insert(spec.id);
        tabsMutated = true;
        layoutMutated = true;
    }

    if (!tabsMutated && !layoutMutated && !dirtyMutated) return;

    if (!castor::storage::layoutHasGroup(rootNode, activeGroupId)) {
        activeGroupId = castor::storage::firstLayoutGroupId(rootNode);
        if (activeGroupId.isEmpty()) {
            rootNode = makeGroup(QStringLiteral("grp-1"), QVariantList{}, QString());
            activeGroupId = QStringLiteral("grp-1");
        }
    }
    const bool zoomCleared = !zoomedGroupId.isEmpty() && !castor::storage::layoutHasGroup(rootNode, zoomedGroupId);
    if (zoomCleared) zoomedGroupId.clear();

    if (dirtyMutated) ++m_dirtyRevision;
    if (isActiveWs) ++m_layoutRevision;
    saveNow();

    if (dirtyMutated) emit dirtyTabsChanged();
    if (isActiveWs) {
        if (zoomCleared) emit zoomedGroupChanged();
        if (tabsMutated) emit allTabsChanged();
        emit layoutChanged();
    }
}

bool WorkspaceLayoutStore::bindTabSession(const QString &tabId, const QString &sessionId, const QString &title) {
    const QString tid = tabId.trimmed();
    const QString sid = sessionId.trimmed();
    if (tid.isEmpty() || sid.isEmpty()) return false;
    for (int i = 0; i < m_allTabs.size(); ++i) {
        QVariantMap m = m_allTabs[i].toMap();
        if (m.value(QStringLiteral("id")).toString() != tid) continue;
        m.insert(QStringLiteral("sessionId"), sid);
        if (!title.trimmed().isEmpty()) m.insert(QStringLiteral("title"), title.trimmed());
        m_allTabs[i] = m;
        ++m_layoutRevision;
        saveNow();
        emit allTabsChanged();
        emit layoutChanged();
        return true;
    }
    return false;
}

QString WorkspaceLayoutStore::openPreviewTab(const QString &kind,
                                             const QString &resourceKey,
                                             const QString &title,
                                             const QString &groupId,
                                             bool preview,
                                             const QString &projectPath,
                                             const QString &icon) {
    const QString normKind = kind.trimmed();
    const QString normKey = resourceKey.trimmed();
    if (normKind.isEmpty() || normKey.isEmpty()) return QString();

    // 1. Focus existing tab matching (kind, resourceKey) instead of opening duplicates.
    for (int i = 0; i < m_allTabs.size(); ++i) {
        QVariantMap m = m_allTabs[i].toMap();
        if (m.value(QStringLiteral("kind")).toString() != normKind) continue;
        if (m.value(QStringLiteral("filePath")).toString() != normKey) continue;
        const QString existingId = m.value(QStringLiteral("id")).toString();
        const QString existingGrp = castor::storage::findLayoutGroupContainingTab(m_rootNode, existingId);
        if (existingGrp.isEmpty()) continue;
        bool metaChanged = false;
        if (!title.trimmed().isEmpty() && m.value(QStringLiteral("title")).toString() != title.trimmed()) {
            m.insert(QStringLiteral("title"), title.trimmed());
            m_allTabs[i] = m;
            metaChanged = true;
        }
        const bool promoted = !preview && promotePreviewTabInternal(existingId, false);
        if (!m_zoomedGroupId.isEmpty() && m_zoomedGroupId != existingGrp) {
            m_zoomedGroupId.clear();
            emit zoomedGroupChanged();
        }
        activateTab(existingGrp, existingId);
        if (promoted || metaChanged) emit allTabsChanged();
        return existingId;
    }

    QString destGrp = groupId.trimmed().isEmpty() ? m_activeGroupId : groupId.trimmed();
    if (destGrp.isEmpty() || !castor::storage::layoutHasGroup(m_rootNode, destGrp)) {
        destGrp = castor::storage::firstLayoutGroupId(m_rootNode);
    }

    const QString label = title.trimmed().isEmpty() ? normKey : title.trimmed();
    const QString resolvedIcon = !icon.trimmed().isEmpty()
        ? icon.trimmed()
        : ((normKind == QLatin1String("git-graph") || normKind == QLatin1String("git-diff"))
               ? QStringLiteral("gitBrand")
               : QStringLiteral("doc"));
    const QString tabId = QStringLiteral("tab_%1_%2").arg(normKind).arg(++m_nextId);
    const QVariantMap tabMeta{
        {QStringLiteral("id"), tabId},
        {QStringLiteral("kind"), normKind},
        {QStringLiteral("title"), label},
        {QStringLiteral("icon"), resolvedIcon},
        {QStringLiteral("filePath"), normKey},
        {QStringLiteral("sessionId"), QString()},
        {QStringLiteral("projectPath"), projectPath},
        {QStringLiteral("isPreview"), preview},
    };

    // 2. Single-click preview replaces the target group's single italic preview tab in place.
    if (preview && !destGrp.isEmpty()) {
        const QVariantList grpTabIds = castor::storage::findLayoutGroup(m_rootNode, destGrp)
                                           .value(QStringLiteral("tabIds"))
                                           .toList();
        for (const QVariant &tv : grpTabIds) {
            const QString candId = tv.toString();
            const QVariantMap cand = tabInfo(candId);
            if (!cand.value(QStringLiteral("isPreview")).toBool()) continue;
            if (cand.value(QStringLiteral("kind")).toString() == QLatin1String("chat")) continue;
            bool replaced = false;
            m_rootNode = castor::storage::replaceTabIdInLayoutGroup(m_rootNode, destGrp, candId, tabId, replaced);
            if (!replaced) continue;
            for (int i = 0; i < m_allTabs.size(); ++i) {
                if (m_allTabs[i].toMap().value(QStringLiteral("id")).toString() == candId) {
                    m_allTabs.removeAt(i);
                    break;
                }
            }
            const bool clearedDirty = m_dirtyTabs.remove(candId);
            if (clearedDirty) ++m_dirtyRevision;
            m_allTabs.append(tabMeta);
            m_activeGroupId = destGrp;
            ++m_layoutRevision;
            saveNow();
            if (clearedDirty) emit dirtyTabsChanged();
            emit allTabsChanged();
            emit layoutChanged();
            return tabId;
        }
    }

    // 3. Otherwise append as either a new preview slot or a pinned tab.
    m_allTabs.append(tabMeta);
    if (destGrp.isEmpty()) {
        m_rootNode = makeGroup(QStringLiteral("grp-1"), QVariantList{tabId}, tabId);
        destGrp = QStringLiteral("grp-1");
    } else {
        bool added = false;
        m_rootNode = castor::storage::addTabToLayoutGroup(m_rootNode, destGrp, tabId, added);
    }
    m_activeGroupId = destGrp;
    ++m_layoutRevision;
    saveNow();
    emit allTabsChanged();
    emit layoutChanged();
    return tabId;
}

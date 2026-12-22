#include "core/storage/storage_qt_codec.h"

#include "core/storage/async_writer.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <algorithm>
#include <filesystem>

namespace castor::storage {

namespace {

QString inferVendorFromHint(const QString &hint)
{
    const QString s = hint.trimmed().toLower();
    if (s.isEmpty()) return QString();
    if (s.contains(QLatin1String("claude")) || s.contains(QLatin1String("anthropic"))) {
        return QStringLiteral("claude");
    }
    if (s.contains(QLatin1String("antigravity")) || s.contains(QLatin1String("agy"))
        || s.contains(QLatin1String("gemini")) || s.contains(QLatin1String("google"))) {
        return QStringLiteral("antigravity");
    }
    if (s.contains(QLatin1String("openai")) || s.contains(QLatin1String("codex")) || s.contains(QLatin1String("gpt"))) {
        return QStringLiteral("openai");
    }
    return QString();
}

QString inferVendorForSession(const QVariantMap &sess)
{
    const QString fromVendor = inferVendorFromHint(sess.value(QStringLiteral("vendor")).toString());
    if (!fromVendor.isEmpty()) return fromVendor;
    const QString fromProvider = inferVendorFromHint(sess.value(QStringLiteral("provider")).toString());
    if (!fromProvider.isEmpty()) return fromProvider;
    const QString fromModel = inferVendorFromHint(sess.value(QStringLiteral("model")).toString());
    if (!fromModel.isEmpty()) return fromModel;
    return QStringLiteral("openai");
}

QString schemaProviderForSession(const QVariantMap &sess, const QString &fallback)
{
    const QString p = sess.value(QStringLiteral("provider")).toString().trimmed().toLower();
    if (p == QLatin1String("codex")
        || p == QLatin1String("claude")
        || p == QLatin1String("antigravity")
        || p == QLatin1String("acp")
        || p == QLatin1String("terminal")) {
        return p;
    }
    if (p == QLatin1String("gemini")) return QStringLiteral("antigravity");
    const QString v = sess.value(QStringLiteral("vendor")).toString().trimmed().toLower();
    if (v == QLatin1String("claude")) return QStringLiteral("claude");
    if (v == QLatin1String("antigravity") || v == QLatin1String("gemini")) return QStringLiteral("antigravity");
    if (v == QLatin1String("openai")) return QStringLiteral("codex");
    return fallback;
}

QString monogramLetter(const QString &name)
{
    const QString clean = name.trimmed();
    for (const QChar ch : clean) {
        if (ch.isLetterOrNumber()) {
            return QString(ch.toUpper());
        }
    }
    return clean.isEmpty() ? QStringLiteral("?") : clean.left(1).toUpper();
}

} // namespace

bool loadProjectsDoc(const QString &filePath, castor::json::ProjectRegistryDoc &out)
{
    QFile f(filePath);
    if (!f.exists() || !f.open(QIODevice::ReadOnly)) {
        return false;
    }
    const QByteArray raw = f.readAll();
    return castor::json::decodeProjectsJson(
        std::string_view(raw.constData(), static_cast<std::size_t>(raw.size())), out).ok;
}

void saveProjectsDoc(const QString &filePath, const castor::json::ProjectRegistryDoc &doc)
{
    QDir().mkpath(QFileInfo(filePath).absolutePath());
    const std::string payload = castor::json::encodeProjectsJson(doc, true);
    if (payload.empty()) {
        return;
    }
    castor::core::sharedAsyncFileWriter().enqueue(std::filesystem::path(filePath.toStdWString()), payload);
}

castor::json::ProjectDoc projectMapToDoc(const QVariantMap &proj, const QString &schemaProviderFallback)
{
    castor::json::ProjectDoc doc;
    doc.id = proj.value(QStringLiteral("id")).toString().toStdString();
    doc.name = proj.value(QStringLiteral("name")).toString().toStdString();
    doc.path = proj.value(QStringLiteral("path")).toString().toStdString();
    doc.colorIndex = std::clamp(proj.value(QStringLiteral("colorIndex")).toInt(), 0, 7);

    const QString badgeLetter = proj.value(QStringLiteral("badgeLetter")).toString();
    if (!badgeLetter.isEmpty()) doc.badgeLetter = badgeLetter.toStdString();
    if (proj.contains(QStringLiteral("icon"))) {
        const QString icon = proj.value(QStringLiteral("icon")).toString();
        if (!icon.isEmpty()) doc.icon = icon.toStdString();
    }
    if (proj.contains(QStringLiteral("iconName"))) {
        doc.iconName = proj.value(QStringLiteral("iconName")).toString().toStdString();
    }
    if (proj.contains(QStringLiteral("branch"))) {
        doc.branch = proj.value(QStringLiteral("branch")).toString().toStdString();
    }
    if (proj.contains(QStringLiteral("worktrees"))) {
        std::vector<std::string> wts;
        for (const QVariant &wv : proj.value(QStringLiteral("worktrees")).toList()) {
            wts.push_back(wv.toString().toStdString());
        }
        doc.worktrees = std::move(wts);
    }
    if (proj.contains(QStringLiteral("workspaces"))) {
        std::vector<castor::json::ProjectWorkspaceDoc> wsList;
        const QVariantList rawWs = proj.value(QStringLiteral("workspaces")).toList();
        wsList.reserve(static_cast<std::size_t>(rawWs.size()));
        for (const QVariant &wv : rawWs) {
            const QVariantMap wm = wv.toMap();
            castor::json::ProjectWorkspaceDoc wsDoc;
            wsDoc.id = wm.value(QStringLiteral("id")).toString().toStdString();
            wsDoc.name = wm.value(QStringLiteral("name")).toString().toStdString();
            wsDoc.path = wm.value(QStringLiteral("path")).toString().toStdString();
            if (wm.contains(QStringLiteral("worktree"))) {
                wsDoc.worktree = wm.value(QStringLiteral("worktree")).toString().toStdString();
            }
            if (wm.contains(QStringLiteral("branch"))) {
                wsDoc.branch = wm.value(QStringLiteral("branch")).toString().toStdString();
            }
            const QString wsIcon = wm.value(QStringLiteral("iconName")).toString();
            if (!wsIcon.isEmpty()) {
                wsDoc.iconName = wsIcon.toStdString();
            }
            wsDoc.isDefault = wm.value(QStringLiteral("isDefault")).toBool();
            if (!wsDoc.id.empty() && !wsDoc.path.empty()) {
                wsList.push_back(std::move(wsDoc));
            }
        }
        if (!wsList.empty()) {
            doc.workspaces = std::move(wsList);
        }
    }

    const QVariantList sessions = proj.value(QStringLiteral("sessions")).toList();
    doc.sessions.reserve(static_cast<std::size_t>(sessions.size()));
    for (const QVariant &sv : sessions) {
        const QVariantMap sess = sv.toMap();
        castor::json::ProjectSessionDoc sessDoc;
        sessDoc.id = sess.value(QStringLiteral("id")).toString().toStdString();
        sessDoc.title = sess.value(QStringLiteral("title")).toString().toStdString();
        if (sess.contains(QStringLiteral("worktree"))) {
            sessDoc.worktree = sess.value(QStringLiteral("worktree")).toString().toStdString();
        }
        if (sess.contains(QStringLiteral("live"))) {
            sessDoc.live = sess.value(QStringLiteral("live")).toBool();
        }
        if (sess.contains(QStringLiteral("updatedAt"))) {
            sessDoc.updatedAt = sess.value(QStringLiteral("updatedAt")).toString().toStdString();
        }
        const QString provider = schemaProviderForSession(sess, schemaProviderFallback);
        if (!provider.isEmpty()) {
            sessDoc.provider = provider.toStdString();
        }
        const QString threadId = sess.value(QStringLiteral("threadId")).toString();
        if (!threadId.isEmpty()) {
            sessDoc.threadId = threadId.toStdString();
        }
        const QString sessWsId = sess.value(QStringLiteral("workspaceId")).toString();
        if (!sessWsId.isEmpty()) {
            sessDoc.workspaceId = sessWsId.toStdString();
        }
        doc.sessions.push_back(std::move(sessDoc));
    }
    return doc;
}

QVariantMap projectDocToMap(const castor::json::ProjectDoc &projDoc)
{
    const QString projName = QString::fromStdString(projDoc.name);
    QVariantMap proj{
        {QStringLiteral("id"), QString::fromStdString(projDoc.id)},
        {QStringLiteral("name"), projName},
        {QStringLiteral("path"), QString::fromStdString(projDoc.path)},
        {QStringLiteral("colorIndex"), std::clamp(projDoc.colorIndex, 0, 7)},
    };
    if (projDoc.badgeLetter.has_value() && !projDoc.badgeLetter->empty()) {
        proj.insert(QStringLiteral("badgeLetter"), QString::fromStdString(*projDoc.badgeLetter));
    } else {
        proj.insert(QStringLiteral("badgeLetter"), monogramLetter(projName));
    }
    if (projDoc.icon.has_value()) {
        proj.insert(QStringLiteral("icon"), QString::fromStdString(*projDoc.icon));
    }
    if (projDoc.iconName.has_value()) {
        proj.insert(QStringLiteral("iconName"), QString::fromStdString(*projDoc.iconName));
    }

    QVariantList workspaces;
    if (projDoc.workspaces.has_value()) {
        workspaces.reserve(static_cast<qsizetype>(projDoc.workspaces->size()));
        for (const auto &wsDoc : *projDoc.workspaces) {
            if (wsDoc.id.empty() || wsDoc.path.empty()) continue;
            QVariantMap ws{
                {QStringLiteral("id"), QString::fromStdString(wsDoc.id)},
                {QStringLiteral("name"), QString::fromStdString(wsDoc.name.empty() ? "Main" : wsDoc.name)},
                {QStringLiteral("path"), QString::fromStdString(wsDoc.path)},
                {QStringLiteral("worktree"), QString::fromStdString(wsDoc.worktree.value_or(""))},
                {QStringLiteral("branch"), QString::fromStdString(wsDoc.branch.value_or(""))},
                {QStringLiteral("iconName"), QString::fromStdString(wsDoc.iconName.value_or(""))},
                {QStringLiteral("isDefault"), wsDoc.isDefault},
            };
            workspaces.append(ws);
        }
    }
    proj.insert(QStringLiteral("workspaces"), workspaces);

    QVariantList sessions;
    sessions.reserve(static_cast<qsizetype>(projDoc.sessions.size()));
    for (const auto &sessDoc : projDoc.sessions) {
        QVariantMap s{
            {QStringLiteral("id"), QString::fromStdString(sessDoc.id)},
            {QStringLiteral("title"), QString::fromStdString(sessDoc.title)},
            {QStringLiteral("live"), false},
        };
        if (sessDoc.worktree.has_value()) {
            s.insert(QStringLiteral("worktree"), QString::fromStdString(*sessDoc.worktree));
        }
        if (sessDoc.updatedAt.has_value()) {
            s.insert(QStringLiteral("updatedAt"), QString::fromStdString(*sessDoc.updatedAt));
        }
        if (sessDoc.provider.has_value()) {
            s.insert(QStringLiteral("provider"), QString::fromStdString(*sessDoc.provider));
        }
        if (sessDoc.threadId.has_value()) {
            s.insert(QStringLiteral("threadId"), QString::fromStdString(*sessDoc.threadId));
        }
        if (sessDoc.workspaceId.has_value() && !sessDoc.workspaceId->empty()) {
            s.insert(QStringLiteral("workspaceId"), QString::fromStdString(*sessDoc.workspaceId));
        }
        s.insert(QStringLiteral("vendor"), inferVendorForSession(s));
        s.insert(QStringLiteral("status"), QStringLiteral("idle"));
        sessions.append(s);
    }
    proj.insert(QStringLiteral("sessions"), sessions);
    return proj;
}

castor::json::LayoutNodeDoc layoutNodeFromMap(const QVariantMap &node)
{
    castor::json::LayoutNodeDoc doc;
    doc.type = node.value(QStringLiteral("type")).toString().toStdString();
    doc.id = node.value(QStringLiteral("id")).toString().toStdString();
    if (doc.type == "split") {
        doc.orientation = node.value(QStringLiteral("orientation")).toString().toStdString();
        bool okRatio = false;
        const double rawRatio = node.value(QStringLiteral("ratio")).toDouble(&okRatio);
        doc.ratio = std::clamp(okRatio ? rawRatio : 0.5, 0.1, 0.9);
        doc.first = std::make_shared<castor::json::LayoutNodeDoc>(
            layoutNodeFromMap(node.value(QStringLiteral("first")).toMap()));
        doc.second = std::make_shared<castor::json::LayoutNodeDoc>(
            layoutNodeFromMap(node.value(QStringLiteral("second")).toMap()));
    } else {
        doc.type = "group";
        std::vector<std::string> ids;
        for (const QVariant &v : node.value(QStringLiteral("tabIds")).toList()) {
            ids.push_back(v.toString().toStdString());
        }
        doc.tabIds = std::move(ids);
        doc.activeTabId = node.value(QStringLiteral("activeTabId")).toString().toStdString();
    }
    return doc;
}

QVariantMap layoutNodeToMap(const castor::json::LayoutNodeDoc &node)
{
    if (node.type == "split" && node.first && node.second) {
        return makeLayoutSplit(
            QString::fromStdString(node.id),
            QString::fromStdString(node.orientation.value_or("horizontal")),
            std::clamp(node.ratio.value_or(0.5), 0.1, 0.9),
            layoutNodeToMap(*node.first),
            layoutNodeToMap(*node.second));
    }
    QVariantList ids;
    if (node.tabIds.has_value()) {
        ids.reserve(static_cast<qsizetype>(node.tabIds->size()));
        for (const auto &tid : *node.tabIds) {
            ids.append(QString::fromStdString(tid));
        }
    }
    return makeLayoutGroup(
        QString::fromStdString(node.id),
        ids,
        QString::fromStdString(node.activeTabId.value_or("")));
}

castor::json::TabDoc tabDocFromMap(const QVariantMap &tab)
{
    castor::json::TabDoc doc;
    doc.id = tab.value(QStringLiteral("id")).toString().toStdString();
    doc.kind = tab.value(QStringLiteral("kind")).toString().toStdString();
    doc.title = tab.value(QStringLiteral("title")).toString().toStdString();
    if (tab.contains(QStringLiteral("icon"))) {
        doc.icon = tab.value(QStringLiteral("icon")).toString().toStdString();
    }
    if (tab.contains(QStringLiteral("filePath"))) {
        doc.filePath = tab.value(QStringLiteral("filePath")).toString().toStdString();
    }
    if (tab.contains(QStringLiteral("sessionId"))) {
        doc.sessionId = tab.value(QStringLiteral("sessionId")).toString().toStdString();
    }
    if (tab.contains(QStringLiteral("projectPath"))) {
        doc.projectPath = tab.value(QStringLiteral("projectPath")).toString().toStdString();
    }
    if (tab.contains(QStringLiteral("isPreview")) && tab.value(QStringLiteral("isPreview")).toBool()) {
        doc.isPreview = true;
    }
    return doc;
}

QVariantMap tabDocToMap(const castor::json::TabDoc &tab)
{
    return QVariantMap{
        {QStringLiteral("id"), QString::fromStdString(tab.id)},
        {QStringLiteral("kind"), QString::fromStdString(tab.kind)},
        {QStringLiteral("title"), QString::fromStdString(tab.title)},
        {QStringLiteral("icon"), QString::fromStdString(tab.icon.value_or(""))},
        {QStringLiteral("filePath"), QString::fromStdString(tab.filePath.value_or(""))},
        {QStringLiteral("sessionId"), QString::fromStdString(tab.sessionId.value_or(""))},
        {QStringLiteral("projectPath"), QString::fromStdString(tab.projectPath.value_or(""))},
        {QStringLiteral("isPreview"), tab.isPreview.value_or(false)},
    };
}

castor::json::WorkspaceSplitLayoutDoc splitLayoutFromMap(const QVariantMap &rootNode,
                                                         const QVariantList &allTabs,
                                                         const QString &activeGroupId,
                                                         const QString &zoomedGroupId)
{
    castor::json::WorkspaceSplitLayoutDoc entry;
    entry.activeGroupId = activeGroupId.toStdString();
    if (!zoomedGroupId.isEmpty()) entry.zoomedGroupId = zoomedGroupId.toStdString();
    entry.rootNode = layoutNodeFromMap(rootNode);
    entry.allTabs.reserve(static_cast<std::size_t>(allTabs.size()));
    for (const QVariant &tv : allTabs) entry.allTabs.push_back(tabDocFromMap(tv.toMap()));
    return entry;
}

QVariantMap splitLayoutDocToMap(const castor::json::LayoutNodeDoc &node,
                                const std::vector<castor::json::TabDoc> &tabs,
                                const std::string &activeGroupId,
                                const std::optional<std::string> &zoomedGroupId)
{
    QVariantMap root = node.type.empty()
        ? makeLayoutGroup(QStringLiteral("grp-1"), QVariantList{}, QString())
        : layoutNodeToMap(node);
    QVariantList allTabs;
    allTabs.reserve(static_cast<qsizetype>(tabs.size()));
    for (const auto &tab : tabs) allTabs.append(tabDocToMap(tab));
    QString ag = QString::fromStdString(activeGroupId);
    if (ag.isEmpty() || !layoutHasGroup(root, ag)) ag = firstLayoutGroupId(root);
    if (ag.isEmpty()) {
        root = makeLayoutGroup(QStringLiteral("grp-1"), QVariantList{}, QString());
        ag = QStringLiteral("grp-1");
    }
    QString zg = QString::fromStdString(zoomedGroupId.value_or(""));
    if (!zg.isEmpty() && !layoutHasGroup(root, zg)) zg.clear();
    return QVariantMap{
        {QStringLiteral("rootNode"), root},
        {QStringLiteral("allTabs"), allTabs},
        {QStringLiteral("activeGroupId"), ag},
        {QStringLiteral("zoomedGroupId"), zg},
    };
}

bool loadWorkspaceLayoutDoc(const QString &filePath, castor::json::WorkspaceLayoutDoc &out)
{
    QFile f(filePath);
    if (!f.exists() || !f.open(QIODevice::ReadOnly)) {
        return false;
    }
    const QByteArray raw = f.readAll();
    return castor::json::decodeWorkspaceLayoutJson(
        std::string_view(raw.constData(), static_cast<std::size_t>(raw.size())), out).ok;
}

void saveWorkspaceLayoutDoc(const QString &filePath, const castor::json::WorkspaceLayoutDoc &doc)
{
    QDir().mkpath(QFileInfo(filePath).absolutePath());
    const std::string payload = castor::json::encodeWorkspaceLayoutJson(doc, true);
    if (payload.empty()) {
        return;
    }
    castor::core::sharedAsyncFileWriter().enqueue(std::filesystem::path(filePath.toStdWString()), payload);
}

int countLayoutGroups(const QVariantMap &node)
{
    const QString type = node.value(QStringLiteral("type")).toString();
    if (type == QLatin1String("group")) return 1;
    if (type == QLatin1String("split")) {
        return countLayoutGroups(node.value(QStringLiteral("first")).toMap())
             + countLayoutGroups(node.value(QStringLiteral("second")).toMap());
    }
    return 0;
}

bool layoutHasGroup(const QVariantMap &node, const QString &groupId)
{
    if (node.value(QStringLiteral("type")).toString() == QLatin1String("group")) {
        return node.value(QStringLiteral("id")).toString() == groupId;
    }
    return layoutHasGroup(node.value(QStringLiteral("first")).toMap(), groupId)
        || layoutHasGroup(node.value(QStringLiteral("second")).toMap(), groupId);
}

QString firstLayoutGroupId(const QVariantMap &node)
{
    if (node.value(QStringLiteral("type")).toString() == QLatin1String("group")) {
        return node.value(QStringLiteral("id")).toString();
    }
    const QString a = firstLayoutGroupId(node.value(QStringLiteral("first")).toMap());
    return a.isEmpty() ? firstLayoutGroupId(node.value(QStringLiteral("second")).toMap()) : a;
}

QVariantMap findLayoutGroup(const QVariantMap &node, const QString &groupId)
{
    if (node.value(QStringLiteral("type")).toString() == QLatin1String("group")) {
        return (node.value(QStringLiteral("id")).toString() == groupId) ? node : QVariantMap{};
    }
    const QVariantMap a = findLayoutGroup(node.value(QStringLiteral("first")).toMap(), groupId);
    return a.isEmpty() ? findLayoutGroup(node.value(QStringLiteral("second")).toMap(), groupId) : a;
}

QString findLayoutGroupContainingTab(const QVariantMap &node, const QString &tabId)
{
    if (node.value(QStringLiteral("type")).toString() == QLatin1String("group")) {
        for (const QVariant &v : node.value(QStringLiteral("tabIds")).toList()) {
            if (v.toString() == tabId) {
                return node.value(QStringLiteral("id")).toString();
            }
        }
        return QString();
    }
    const QString a = findLayoutGroupContainingTab(node.value(QStringLiteral("first")).toMap(), tabId);
    return a.isEmpty() ? findLayoutGroupContainingTab(node.value(QStringLiteral("second")).toMap(), tabId) : a;
}

QVariantMap makeLayoutGroup(const QString &id, const QVariantList &tabIds, const QString &activeTabId)
{
    return QVariantMap{
        {QStringLiteral("type"), QStringLiteral("group")},
        {QStringLiteral("id"), id},
        {QStringLiteral("tabIds"), tabIds},
        {QStringLiteral("activeTabId"), activeTabId},
    };
}

QVariantMap makeLayoutSplit(const QString &id,
                            const QString &orientation,
                            double ratio,
                            const QVariantMap &first,
                            const QVariantMap &second)
{
    return QVariantMap{
        {QStringLiteral("type"), QStringLiteral("split")},
        {QStringLiteral("id"), id},
        {QStringLiteral("orientation"), orientation},
        {QStringLiteral("ratio"), ratio},
        {QStringLiteral("first"), first},
        {QStringLiteral("second"), second},
    };
}

QVariantMap addTabToLayoutGroup(const QVariantMap &node, const QString &groupId, const QString &tabId, bool &added)
{
    if (node.value(QStringLiteral("type")).toString() == QLatin1String("group")) {
        if (node.value(QStringLiteral("id")).toString() != groupId) return node;
        QVariantMap copy = node;
        QVariantList ids = copy.value(QStringLiteral("tabIds")).toList();
        if (!ids.contains(tabId)) ids.append(tabId);
        copy.insert(QStringLiteral("tabIds"), ids);
        copy.insert(QStringLiteral("activeTabId"), tabId);
        added = true;
        return copy;
    }
    QVariantMap copy = node;
    copy.insert(QStringLiteral("first"), addTabToLayoutGroup(node.value(QStringLiteral("first")).toMap(), groupId, tabId, added));
    if (!added) {
        copy.insert(QStringLiteral("second"), addTabToLayoutGroup(node.value(QStringLiteral("second")).toMap(), groupId, tabId, added));
    }
    return copy;
}

QVariantMap setLayoutGroupActiveTab(const QVariantMap &node, const QString &groupId, const QString &tabId)
{
    if (node.value(QStringLiteral("type")).toString() == QLatin1String("group")) {
        if (node.value(QStringLiteral("id")).toString() != groupId) return node;
        QVariantMap copy = node;
        copy.insert(QStringLiteral("activeTabId"), tabId);
        return copy;
    }
    QVariantMap copy = node;
    copy.insert(QStringLiteral("first"), setLayoutGroupActiveTab(node.value(QStringLiteral("first")).toMap(), groupId, tabId));
    copy.insert(QStringLiteral("second"), setLayoutGroupActiveTab(node.value(QStringLiteral("second")).toMap(), groupId, tabId));
    return copy;
}

QVariantMap removeTabFromLayoutTree(const QVariantMap &node, const QString &tabId, bool collapseEmpty, bool &removed)
{
    if (node.value(QStringLiteral("type")).toString() == QLatin1String("group")) {
        QVariantList ids = node.value(QStringLiteral("tabIds")).toList();
        int idx = -1;
        for (int i = 0; i < ids.size(); ++i) {
            if (ids[i].toString() == tabId) {
                idx = i;
                break;
            }
        }
        if (idx < 0) return node;

        removed = true;
        ids.removeAt(idx);
        if (ids.isEmpty() && collapseEmpty) return QVariantMap{};

        QVariantMap copy = node;
        copy.insert(QStringLiteral("tabIds"), ids);
        if (copy.value(QStringLiteral("activeTabId")).toString() == tabId) {
            copy.insert(QStringLiteral("activeTabId"), ids.isEmpty() ? QString() : ids[qMax(0, idx - 1)].toString());
        }
        return copy;
    }

    bool remA = false;
    const QVariantMap a = removeTabFromLayoutTree(node.value(QStringLiteral("first")).toMap(), tabId, collapseEmpty, remA);
    if (remA) {
        removed = true;
        if (a.isEmpty()) return node.value(QStringLiteral("second")).toMap();
        QVariantMap copy = node;
        copy.insert(QStringLiteral("first"), a);
        return copy;
    }

    bool remB = false;
    const QVariantMap b = removeTabFromLayoutTree(node.value(QStringLiteral("second")).toMap(), tabId, collapseEmpty, remB);
    if (remB) {
        removed = true;
        if (b.isEmpty()) return node.value(QStringLiteral("first")).toMap();
        QVariantMap copy = node;
        copy.insert(QStringLiteral("second"), b);
        return copy;
    }
    return node;
}

QVariantMap wrapLayoutGroupInSplit(const QVariantMap &node,
                                   const QString &targetGroupId,
                                   const QString &orientation,
                                   bool placeFirst,
                                   const QVariantMap &newGroup,
                                   int &nextId,
                                   bool &wrapped)
{
    if (node.value(QStringLiteral("type")).toString() == QLatin1String("group")) {
        if (node.value(QStringLiteral("id")).toString() != targetGroupId) return node;
        wrapped = true;
        const QString splitId = QStringLiteral("spl-%1").arg(++nextId);
        return placeFirst
            ? makeLayoutSplit(splitId, orientation, 0.5, newGroup, node)
            : makeLayoutSplit(splitId, orientation, 0.5, node, newGroup);
    }

    QVariantMap copy = node;
    copy.insert(QStringLiteral("first"),
                wrapLayoutGroupInSplit(node.value(QStringLiteral("first")).toMap(), targetGroupId, orientation, placeFirst, newGroup, nextId, wrapped));
    if (!wrapped) {
        copy.insert(QStringLiteral("second"),
                    wrapLayoutGroupInSplit(node.value(QStringLiteral("second")).toMap(), targetGroupId, orientation, placeFirst, newGroup, nextId, wrapped));
    }
    return copy;
}

QVariantMap replaceTabIdInLayoutGroup(const QVariantMap &node,
                                      const QString &groupId,
                                      const QString &oldTabId,
                                      const QString &newTabId,
                                      bool &replaced)
{
    if (node.value(QStringLiteral("type")).toString() == QLatin1String("group")) {
        if (node.value(QStringLiteral("id")).toString() != groupId) return node;
        QVariantMap copy = node;
        QVariantList ids = copy.value(QStringLiteral("tabIds")).toList();
        for (int i = 0; i < ids.size(); ++i) {
            if (ids[i].toString() == oldTabId) {
                ids[i] = newTabId;
                replaced = true;
                break;
            }
        }
        if (!replaced) {
            return node;
        }
        copy.insert(QStringLiteral("tabIds"), ids);
        copy.insert(QStringLiteral("activeTabId"), newTabId);
        return copy;
    }
    QVariantMap copy = node;
    copy.insert(QStringLiteral("first"),
                replaceTabIdInLayoutGroup(node.value(QStringLiteral("first")).toMap(), groupId, oldTabId, newTabId, replaced));
    if (!replaced) {
        copy.insert(QStringLiteral("second"),
                    replaceTabIdInLayoutGroup(node.value(QStringLiteral("second")).toMap(), groupId, oldTabId, newTabId, replaced));
    }
    return copy;
}

QVariantMap updateLayoutSplitRatio(const QVariantMap &node, const QString &splitId, double ratio)
{
    if (node.value(QStringLiteral("type")).toString() != QLatin1String("split")) return node;
    QVariantMap copy = node;
    if (copy.value(QStringLiteral("id")).toString() == splitId) {
        copy.insert(QStringLiteral("ratio"), std::clamp(ratio, 0.15, 0.85));
        return copy;
    }
    copy.insert(QStringLiteral("first"), updateLayoutSplitRatio(node.value(QStringLiteral("first")).toMap(), splitId, ratio));
    copy.insert(QStringLiteral("second"), updateLayoutSplitRatio(node.value(QStringLiteral("second")).toMap(), splitId, ratio));
    return copy;
}

QString defaultWorkspaceIdForProject(const QString &projectId)
{
    return QStringLiteral("ws-%1-main").arg(projectId);
}

void ensureProjectDefaultWorkspace(QVariantMap &proj)
{
    const QString projectId = proj.value(QStringLiteral("id")).toString();
    const QString projectPath = proj.value(QStringLiteral("path")).toString();
    const QString branch = proj.value(QStringLiteral("branch")).toString();
    if (projectId.isEmpty() || projectPath.isEmpty()) return;

    // Workspace ids are stable identities: existing entries are never re-keyed,
    // otherwise a deleted default workspace would reappear on the next launch.
    QVariantList workspaces = proj.value(QStringLiteral("workspaces")).toList();
    int defaultIdx = -1;
    for (int i = 0; i < workspaces.size(); ++i) {
        QVariantMap ws = workspaces[i].toMap();
        if (defaultIdx < 0 && ws.value(QStringLiteral("isDefault")).toBool()) {
            ws.insert(QStringLiteral("path"), projectPath);
            ws.insert(QStringLiteral("branch"), branch);
            if (ws.value(QStringLiteral("name")).toString().trimmed().isEmpty()) {
                ws.insert(QStringLiteral("name"), QStringLiteral("Main"));
            }
            defaultIdx = i;
        } else if (ws.value(QStringLiteral("iconName")).toString().isEmpty()) {
            ws.insert(QStringLiteral("iconName"), QStringLiteral("layers"));
        }
        workspaces[i] = ws;
    }
    if (defaultIdx < 0) {
        if (workspaces.isEmpty()) {
            workspaces.append(QVariantMap{
                {QStringLiteral("id"), defaultWorkspaceIdForProject(projectId)},
                {QStringLiteral("name"), QStringLiteral("Main")},
                {QStringLiteral("path"), projectPath},
                {QStringLiteral("worktree"), QString()},
                {QStringLiteral("branch"), branch},
                {QStringLiteral("iconName"), QStringLiteral("layers")},
                {QStringLiteral("isDefault"), true},
            });
        } else {
            QVariantMap first = workspaces[0].toMap();
            first.insert(QStringLiteral("isDefault"), true);
            if (first.value(QStringLiteral("name")).toString().trimmed().isEmpty()) {
                first.insert(QStringLiteral("name"), QStringLiteral("Main"));
            }
            workspaces[0] = first;
        }
    }
    proj.insert(QStringLiteral("workspaces"), workspaces);
}

QString inferProjectVendorHint(const QString &hint)
{
    const QString s = hint.trimmed().toLower();
    if (s.isEmpty()) return QString();
    if (s.contains(QLatin1String("claude")) || s.contains(QLatin1String("anthropic"))) return QStringLiteral("claude");
    if (s.contains(QLatin1String("antigravity")) || s.contains(QLatin1String("agy"))
        || s.contains(QLatin1String("gemini")) || s.contains(QLatin1String("google"))) return QStringLiteral("antigravity");
    if (s.contains(QLatin1String("opencode"))) return QStringLiteral("opencode");
    if (s.contains(QLatin1String("cursor"))) return QStringLiteral("cursor");
    if (s.contains(QLatin1String("openai")) || s.contains(QLatin1String("codex")) || s.contains(QLatin1String("gpt"))) return QStringLiteral("openai");
    return QString();
}

QString inferProjectSessionVendor(const QVariantMap &sess, const QString &fallbackHint)
{
    for (const QString &key : {QStringLiteral("vendor"), QStringLiteral("provider"), QStringLiteral("model")}) {
        const QString v = inferProjectVendorHint(sess.value(key).toString());
        if (!v.isEmpty()) return v;
    }
    const QString fb = inferProjectVendorHint(fallbackHint);
    return fb.isEmpty() ? QStringLiteral("openai") : fb;
}

QString normalizeProjectSessionStatus(const QString &raw, bool liveFallback)
{
    const QString s = raw.trimmed().toLower();
    if (s == QLatin1String("running") || s == QLatin1String("completed")
        || s == QLatin1String("waiting") || s == QLatin1String("failed")
        || s == QLatin1String("idle")) {
        return s;
    }
    return liveFallback ? QStringLiteral("running") : QStringLiteral("idle");
}

QString projectMonogramLetter(const QString &name)
{
    return monogramLetter(name);
}

} // namespace castor::storage

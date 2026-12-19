#include "workspace_layout.h"

#include "core/storage/async_writer.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>
#include <algorithm>
#include <cmath>
#include <filesystem>

namespace {

QString normalizeSkin(const QString &raw)
{
    const QString s = raw.trimmed().toLower();
    if (s == QLatin1String("light") || s == QLatin1String("dark") || s == QLatin1String("pure")) {
        return s;
    }
    return QStringLiteral("light");
}

QString normalizeTerminalTheme(const QString &raw)
{
    const QString s = raw.trimmed().toLower();
    if (s == QLatin1String("dark") || s == QLatin1String("follow")) {
        return s;
    }
    return QStringLiteral("dark");
}

double clampScale(double v)
{
    const double clamped = std::clamp(v, 0.8, 1.75);
    return std::round(clamped * 20.0) / 20.0; // clean 5% steps
}

double clampCategoryScale(double v)
{
    const double clamped = std::clamp(v, 0.75, 2.0);
    return std::round(clamped * 20.0) / 20.0; // clean 5% steps
}

QVariantMap makeGroup(const QString &id, const QVariantList &tabIds, const QString &activeTabId)
{
    return QVariantMap{
        {QStringLiteral("type"), QStringLiteral("group")},
        {QStringLiteral("id"), id},
        {QStringLiteral("tabIds"), tabIds},
        {QStringLiteral("activeTabId"), activeTabId},
    };
}

QVariantMap makeSplit(const QString &id, const QString &orientation, double ratio, const QVariantMap &first, const QVariantMap &second)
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

QString iconForTab(const QString &kind, const QString &filePath)
{
    if (kind == QLatin1String("terminal")) return QStringLiteral("terminal");
    if (kind == QLatin1String("chat")) return QStringLiteral("messageSquare");
    const QString ext = QFileInfo(filePath).suffix().toLower();
    if (ext == QLatin1String("md") || ext == QLatin1String("markdown") || ext == QLatin1String("txt")) {
        return QStringLiteral("doc");
    }
    return QStringLiteral("code");
}

QString detectPlatformDefaultUiFont()
{
#ifdef Q_OS_WIN
    return QStringLiteral("Microsoft YaHei UI");
#else
    const QString fam = QGuiApplication::font().family().trimmed();
    return fam.isEmpty() ? QStringLiteral("Sans Serif") : fam;
#endif
}

QStringList collectAvailableUiFonts()
{
    QStringList result;
    result.append(QString()); // Empty string represents the system default font.

    const QStringList candidates = {
        QStringLiteral("Microsoft YaHei UI"),
        QStringLiteral("Segoe UI Variable Text"),
        QStringLiteral("Segoe UI"),
        QStringLiteral("PingFang SC"),
        QStringLiteral("Noto Sans CJK SC"),
        QStringLiteral("Sarasa UI SC"),
        QStringLiteral("MiSans"),
        QStringLiteral("HarmonyOS Sans SC"),
        QStringLiteral("DengXian"),
        QStringLiteral("SimHei"),
    };
    const QStringList installed = QFontDatabase::families();
    for (const QString &cand : candidates) {
        for (const QString &fam : installed) {
            if (fam.compare(cand, Qt::CaseInsensitive) == 0 && !result.contains(fam)) {
                result.append(fam);
                break;
            }
        }
    }
    return result;
}

} // namespace

WorkspaceLayoutStore::WorkspaceLayoutStore(const QString &dataDir, QObject *parent)
    : QObject(parent)
    , m_dataDir(dataDir)
    , m_defaultUiFont(detectPlatformDefaultUiFont())
    , m_availableUiFonts(collectAvailableUiFonts())
{
    m_saveTimer.setSingleShot(true);
    m_saveTimer.setInterval(350);
    connect(&m_saveTimer, &QTimer::timeout, this, &WorkspaceLayoutStore::saveNow);
    loadOrInit();
}

WorkspaceLayoutStore::~WorkspaceLayoutStore()
{
    if (m_saveTimer.isActive()) {
        m_saveTimer.stop();
        saveNow();
    }
    castor::core::sharedAsyncFileWriter().flush();
}

void WorkspaceLayoutStore::scheduleSave()
{
    m_saveTimer.start();
}

QString WorkspaceLayoutStore::storagePath() const
{
    const QString base = m_dataDir.isEmpty()
        ? QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
        : m_dataDir;
    return QDir(base).filePath(QStringLiteral("workspace-layout.json"));
}

void WorkspaceLayoutStore::initEmptyLayout()
{
    m_allTabs.clear();
    m_rootNode = makeGroup(QStringLiteral("grp-1"), QVariantList{}, QString());
    m_activeGroupId = QStringLiteral("grp-1");
}

void WorkspaceLayoutStore::loadOrInit()
{
    QFile f(storagePath());
    if (f.exists() && f.open(QIODevice::ReadOnly)) {
        const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
        if (doc.isObject()) {
            const QJsonObject obj = doc.object();
            m_skin = normalizeSkin(obj.value(QStringLiteral("skin")).toString(QStringLiteral("light")));
            m_terminalTheme = normalizeTerminalTheme(obj.value(QStringLiteral("terminalTheme")).toString(QStringLiteral("dark")));
            m_uiFont = obj.value(QStringLiteral("uiFont")).toString().trimmed();
            m_uiScale = clampScale(obj.value(QStringLiteral("uiScale")).toDouble(1.0));
            const QJsonObject catObj = obj.value(QStringLiteral("categoryScales")).toObject();
            m_terminalScale = clampCategoryScale(catObj.value(QStringLiteral("terminal")).toDouble(1.0));
            m_chatScale = clampCategoryScale(catObj.value(QStringLiteral("chat")).toDouble(1.0));
            m_markdownScale = clampCategoryScale(catObj.value(QStringLiteral("markdown")).toDouble(1.0));
            m_codeScale = clampCategoryScale(catObj.value(QStringLiteral("code")).toDouble(1.0));
            m_sidebarScale = clampCategoryScale(catObj.value(QStringLiteral("sidebar")).toDouble(1.0));
            m_sidebarCollapsed = obj.value(QStringLiteral("sidebarCollapsed")).toBool(false);
            m_sidebarWidth = std::clamp(obj.value(QStringLiteral("sidebarWidth")).toInt(252), 190, 420);
            m_rightSidebarOpen = obj.value(QStringLiteral("rightSidebarOpen")).toBool(true);
            m_rightSidebarWidth = std::clamp(obj.value(QStringLiteral("rightSidebarWidth")).toInt(272), 228, 480);
            m_worktreesEnabled = obj.value(QStringLiteral("worktreesEnabled")).toBool(false);

            // Layout v2 persists the recursive tab-group split tree and flat allTabs metadata pool.
            if (obj.value(QStringLiteral("version")).toInt() >= 2 && obj.value(QStringLiteral("rootNode")).isObject()) {
                m_rootNode = obj.value(QStringLiteral("rootNode")).toObject().toVariantMap();
                m_allTabs = obj.value(QStringLiteral("allTabs")).toArray().toVariantList();
                m_nextId = qMax(20, obj.value(QStringLiteral("nextId")).toInt(20));
                m_activeGroupId = obj.value(QStringLiteral("activeGroupId")).toString();
                if (m_activeGroupId.isEmpty() || !hasGroup(m_rootNode, m_activeGroupId)) {
                    m_activeGroupId = firstGroupId(m_rootNode);
                }
                if (m_activeGroupId.isEmpty()) {
                    initEmptyLayout();
                }
                return;
            }
        }
    }
    initEmptyLayout();
}

void WorkspaceLayoutStore::saveNow()
{
    m_saveTimer.stop();
    const QString path = storagePath();
    QDir().mkpath(QFileInfo(path).absolutePath());

    QJsonObject obj;
    obj.insert(QStringLiteral("version"), 2);
    obj.insert(QStringLiteral("skin"), m_skin);
    obj.insert(QStringLiteral("terminalTheme"), m_terminalTheme);
    obj.insert(QStringLiteral("uiFont"), m_uiFont);
    obj.insert(QStringLiteral("uiScale"), m_uiScale);
    QJsonObject catObj;
    catObj.insert(QStringLiteral("terminal"), m_terminalScale);
    catObj.insert(QStringLiteral("chat"), m_chatScale);
    catObj.insert(QStringLiteral("markdown"), m_markdownScale);
    catObj.insert(QStringLiteral("code"), m_codeScale);
    catObj.insert(QStringLiteral("sidebar"), m_sidebarScale);
    obj.insert(QStringLiteral("categoryScales"), catObj);
    obj.insert(QStringLiteral("sidebarCollapsed"), m_sidebarCollapsed);
    obj.insert(QStringLiteral("sidebarWidth"), m_sidebarWidth);
    obj.insert(QStringLiteral("rightSidebarOpen"), m_rightSidebarOpen);
    obj.insert(QStringLiteral("rightSidebarWidth"), m_rightSidebarWidth);
    obj.insert(QStringLiteral("worktreesEnabled"), m_worktreesEnabled);
    obj.insert(QStringLiteral("activeGroupId"), m_activeGroupId);
    obj.insert(QStringLiteral("nextId"), m_nextId);
    obj.insert(QStringLiteral("rootNode"), QJsonObject::fromVariantMap(m_rootNode));
    obj.insert(QStringLiteral("allTabs"), QJsonArray::fromVariantList(m_allTabs));

    const QByteArray payload = QJsonDocument(obj).toJson(QJsonDocument::Indented);
    const std::filesystem::path targetPath(path.toStdWString());
    castor::core::sharedAsyncFileWriter().enqueue(
        targetPath,
        std::string_view(payload.constData(), static_cast<std::size_t>(payload.size())));
}

void WorkspaceLayoutStore::setSkin(const QString &skin)
{
    const QString norm = normalizeSkin(skin);
    if (m_skin == norm) return;
    m_skin = norm;
    saveNow();
    emit skinChanged();
}

void WorkspaceLayoutStore::setTerminalTheme(const QString &theme)
{
    const QString norm = normalizeTerminalTheme(theme);
    if (m_terminalTheme == norm) return;
    m_terminalTheme = norm;
    saveNow();
    emit terminalThemeChanged();
}

void WorkspaceLayoutStore::setUiFont(const QString &font)
{
    const QString trimmed = font.trimmed();
    if (m_uiFont == trimmed) return;
    m_uiFont = trimmed;
    saveNow();
    emit uiFontChanged();
}

QString WorkspaceLayoutStore::resolvedUiFont() const
{
    const QString wanted = m_uiFont.trimmed();
    if (!wanted.isEmpty()) {
        const QStringList installed = QFontDatabase::families();
        for (const QString &fam : installed) {
            if (fam.compare(wanted, Qt::CaseInsensitive) == 0) {
                return fam;
            }
        }
    }
    return m_defaultUiFont;
}

void WorkspaceLayoutStore::cycleSkin()
{
    if (m_skin == QLatin1String("light")) setSkin(QStringLiteral("dark"));
    else if (m_skin == QLatin1String("dark")) setSkin(QStringLiteral("pure"));
    else setSkin(QStringLiteral("light"));
}

void WorkspaceLayoutStore::setUiScale(double scale)
{
    const double next = clampScale(scale);
    if (std::abs(m_uiScale - next) < 0.001) return;
    m_uiScale = next;
    scheduleSave();
    emit uiScaleChanged();
}

void WorkspaceLayoutStore::zoomIn() { setUiScale(m_uiScale + 0.1); }
void WorkspaceLayoutStore::zoomOut() { setUiScale(m_uiScale - 0.1); }
void WorkspaceLayoutStore::resetZoom() { setUiScale(1.0); }
void WorkspaceLayoutStore::adjustZoom(int steps) { setUiScale(m_uiScale + steps * 0.1); }

QVariantMap WorkspaceLayoutStore::categoryScales() const
{
    return QVariantMap{
        {QStringLiteral("terminal"), m_terminalScale},
        {QStringLiteral("chat"), m_chatScale},
        {QStringLiteral("markdown"), m_markdownScale},
        {QStringLiteral("code"), m_codeScale},
        {QStringLiteral("sidebar"), m_sidebarScale},
    };
}

void WorkspaceLayoutStore::setTerminalScale(double scale)
{
    const double next = clampCategoryScale(scale);
    if (std::abs(m_terminalScale - next) < 0.001) return;
    m_terminalScale = next;
    scheduleSave();
    emit categoryScalesChanged();
}

void WorkspaceLayoutStore::setChatScale(double scale)
{
    const double next = clampCategoryScale(scale);
    if (std::abs(m_chatScale - next) < 0.001) return;
    m_chatScale = next;
    scheduleSave();
    emit categoryScalesChanged();
}

void WorkspaceLayoutStore::setMarkdownScale(double scale)
{
    const double next = clampCategoryScale(scale);
    if (std::abs(m_markdownScale - next) < 0.001) return;
    m_markdownScale = next;
    scheduleSave();
    emit categoryScalesChanged();
}

void WorkspaceLayoutStore::setCodeScale(double scale)
{
    const double next = clampCategoryScale(scale);
    if (std::abs(m_codeScale - next) < 0.001) return;
    m_codeScale = next;
    scheduleSave();
    emit categoryScalesChanged();
}

void WorkspaceLayoutStore::setSidebarScale(double scale)
{
    const double next = clampCategoryScale(scale);
    if (std::abs(m_sidebarScale - next) < 0.001) return;
    m_sidebarScale = next;
    scheduleSave();
    emit categoryScalesChanged();
}

double WorkspaceLayoutStore::categoryScale(const QString &category) const
{
    const QString key = category.trimmed().toLower();
    if (key == QLatin1String("terminal")) return m_terminalScale;
    if (key == QLatin1String("chat")) return m_chatScale;
    if (key == QLatin1String("markdown")) return m_markdownScale;
    if (key == QLatin1String("code")) return m_codeScale;
    if (key == QLatin1String("sidebar")) return m_sidebarScale;
    return 1.0;
}

void WorkspaceLayoutStore::setCategoryScale(const QString &category, double scale)
{
    const QString key = category.trimmed().toLower();
    if (key == QLatin1String("terminal")) setTerminalScale(scale);
    else if (key == QLatin1String("chat")) setChatScale(scale);
    else if (key == QLatin1String("markdown")) setMarkdownScale(scale);
    else if (key == QLatin1String("code")) setCodeScale(scale);
    else if (key == QLatin1String("sidebar")) setSidebarScale(scale);
}

void WorkspaceLayoutStore::adjustCategoryZoom(const QString &category, int steps)
{
    if (steps == 0) return;
    setCategoryScale(category, categoryScale(category) + steps * 0.1);
}

void WorkspaceLayoutStore::resetCategoryZoom(const QString &category)
{
    setCategoryScale(category, 1.0);
}

void WorkspaceLayoutStore::setSidebarCollapsed(bool collapsed)
{
    if (m_sidebarCollapsed == collapsed) return;
    m_sidebarCollapsed = collapsed;
    saveNow();
    emit sidebarChanged();
}

void WorkspaceLayoutStore::setSidebarWidth(int width)
{
    const int clamped = std::clamp(width, 190, 420);
    if (m_sidebarWidth == clamped) return;
    m_sidebarWidth = clamped;
    scheduleSave();
    emit sidebarChanged();
}

void WorkspaceLayoutStore::setRightSidebarOpen(bool open)
{
    if (m_rightSidebarOpen == open) return;
    m_rightSidebarOpen = open;
    saveNow();
    emit sidebarChanged();
}

void WorkspaceLayoutStore::setRightSidebarWidth(int width)
{
    const int clamped = std::clamp(width, 228, 480);
    if (m_rightSidebarWidth == clamped) return;
    m_rightSidebarWidth = clamped;
    scheduleSave();
    emit sidebarChanged();
}

void WorkspaceLayoutStore::setWorktreesEnabled(bool enabled)
{
    if (m_worktreesEnabled == enabled) return;
    m_worktreesEnabled = enabled;
    saveNow();
    emit sidebarChanged();
}

void WorkspaceLayoutStore::setActiveGroupId(const QString &groupId)
{
    if (groupId.isEmpty() || m_activeGroupId == groupId || !hasGroup(m_rootNode, groupId)) return;
    m_activeGroupId = groupId;
    ++m_layoutRevision;
    saveNow();
    emit layoutChanged();
}

QString WorkspaceLayoutStore::activeTabId() const
{
    const QVariantMap grp = findGroup(m_rootNode, m_activeGroupId);
    return grp.value(QStringLiteral("activeTabId")).toString();
}

int WorkspaceLayoutStore::groupCount() const
{
    return countGroups(m_rootNode);
}

int WorkspaceLayoutStore::countGroups(const QVariantMap &node) const
{
    const QString type = node.value(QStringLiteral("type")).toString();
    if (type == QLatin1String("group")) {
        return 1;
    }
    if (type == QLatin1String("split")) {
        return countGroups(node.value(QStringLiteral("first")).toMap())
             + countGroups(node.value(QStringLiteral("second")).toMap());
    }
    return 0;
}

bool WorkspaceLayoutStore::hasGroup(const QVariantMap &node, const QString &groupId) const
{
    if (node.value(QStringLiteral("type")).toString() == QLatin1String("group")) {
        return node.value(QStringLiteral("id")).toString() == groupId;
    }
    return hasGroup(node.value(QStringLiteral("first")).toMap(), groupId) ||
           hasGroup(node.value(QStringLiteral("second")).toMap(), groupId);
}

QString WorkspaceLayoutStore::firstGroupId(const QVariantMap &node) const
{
    if (node.value(QStringLiteral("type")).toString() == QLatin1String("group")) {
        return node.value(QStringLiteral("id")).toString();
    }
    const QString a = firstGroupId(node.value(QStringLiteral("first")).toMap());
    return a.isEmpty() ? firstGroupId(node.value(QStringLiteral("second")).toMap()) : a;
}

QVariantMap WorkspaceLayoutStore::findGroup(const QVariantMap &node, const QString &groupId) const
{
    if (node.value(QStringLiteral("type")).toString() == QLatin1String("group")) {
        return (node.value(QStringLiteral("id")).toString() == groupId) ? node : QVariantMap{};
    }
    const QVariantMap a = findGroup(node.value(QStringLiteral("first")).toMap(), groupId);
    return a.isEmpty() ? findGroup(node.value(QStringLiteral("second")).toMap(), groupId) : a;
}

QString WorkspaceLayoutStore::findGroupContainingTab(const QVariantMap &node, const QString &tabId) const
{
    if (node.value(QStringLiteral("type")).toString() == QLatin1String("group")) {
        const QVariantList ids = node.value(QStringLiteral("tabIds")).toList();
        for (const QVariant &v : ids) {
            if (v.toString() == tabId) {
                return node.value(QStringLiteral("id")).toString();
            }
        }
        return QString();
    }
    const QString a = findGroupContainingTab(node.value(QStringLiteral("first")).toMap(), tabId);
    return a.isEmpty() ? findGroupContainingTab(node.value(QStringLiteral("second")).toMap(), tabId) : a;
}

QVariantMap WorkspaceLayoutStore::tabInfo(const QString &tabId) const
{
    for (const QVariant &v : m_allTabs) {
        const QVariantMap m = v.toMap();
        if (m.value(QStringLiteral("id")).toString() == tabId) {
            return m;
        }
    }
    return QVariantMap{};
}

QString WorkspaceLayoutStore::groupIdForTab(const QString &tabId) const
{
    return findGroupContainingTab(m_rootNode, tabId);
}

bool WorkspaceLayoutStore::isTabActiveInItsGroup(const QString &tabId) const
{
    const QString gid = findGroupContainingTab(m_rootNode, tabId);
    if (gid.isEmpty()) return false;
    const QVariantMap grp = findGroup(m_rootNode, gid);
    return grp.value(QStringLiteral("activeTabId")).toString() == tabId;
}

QVariantMap WorkspaceLayoutStore::addTabToGroupRec(const QVariantMap &node, const QString &groupId, const QString &tabId, bool &added)
{
    if (node.value(QStringLiteral("type")).toString() == QLatin1String("group")) {
        if (node.value(QStringLiteral("id")).toString() != groupId) return node;
        QVariantMap copy = node;
        QVariantList ids = copy.value(QStringLiteral("tabIds")).toList();
        if (!ids.contains(tabId)) {
            ids.append(tabId);
        }
        copy.insert(QStringLiteral("tabIds"), ids);
        copy.insert(QStringLiteral("activeTabId"), tabId);
        added = true;
        return copy;
    }
    QVariantMap copy = node;
    copy.insert(QStringLiteral("first"), addTabToGroupRec(node.value(QStringLiteral("first")).toMap(), groupId, tabId, added));
    if (!added) {
        copy.insert(QStringLiteral("second"), addTabToGroupRec(node.value(QStringLiteral("second")).toMap(), groupId, tabId, added));
    }
    return copy;
}

QVariantMap WorkspaceLayoutStore::setGroupActiveTabRec(const QVariantMap &node, const QString &groupId, const QString &tabId)
{
    if (node.value(QStringLiteral("type")).toString() == QLatin1String("group")) {
        if (node.value(QStringLiteral("id")).toString() != groupId) return node;
        QVariantMap copy = node;
        copy.insert(QStringLiteral("activeTabId"), tabId);
        return copy;
    }
    QVariantMap copy = node;
    copy.insert(QStringLiteral("first"), setGroupActiveTabRec(node.value(QStringLiteral("first")).toMap(), groupId, tabId));
    copy.insert(QStringLiteral("second"), setGroupActiveTabRec(node.value(QStringLiteral("second")).toMap(), groupId, tabId));
    return copy;
}

QVariantMap WorkspaceLayoutStore::removeTabFromTreeRec(const QVariantMap &node, const QString &tabId, bool collapseEmpty, bool &removed)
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
        if (ids.isEmpty() && collapseEmpty) {
            return QVariantMap{};
        }

        QVariantMap copy = node;
        copy.insert(QStringLiteral("tabIds"), ids);
        if (copy.value(QStringLiteral("activeTabId")).toString() == tabId) {
            const QString nextActive = ids.isEmpty() ? QString() : ids[qMax(0, idx - 1)].toString();
            copy.insert(QStringLiteral("activeTabId"), nextActive);
        }
        return copy;
    }

    bool remA = false;
    const QVariantMap a = removeTabFromTreeRec(node.value(QStringLiteral("first")).toMap(), tabId, collapseEmpty, remA);
    if (remA) {
        removed = true;
        if (a.isEmpty()) return node.value(QStringLiteral("second")).toMap();
        QVariantMap copy = node;
        copy.insert(QStringLiteral("first"), a);
        return copy;
    }

    bool remB = false;
    const QVariantMap b = removeTabFromTreeRec(node.value(QStringLiteral("second")).toMap(), tabId, collapseEmpty, remB);
    if (remB) {
        removed = true;
        if (b.isEmpty()) return node.value(QStringLiteral("first")).toMap();
        QVariantMap copy = node;
        copy.insert(QStringLiteral("second"), b);
        return copy;
    }
    return node;
}

QVariantMap WorkspaceLayoutStore::wrapGroupInSplitRec(const QVariantMap &node,
                                                      const QString &targetGroupId,
                                                      const QString &orientation,
                                                      bool placeFirst,
                                                      const QVariantMap &newGroup,
                                                      bool &wrapped)
{
    if (node.value(QStringLiteral("type")).toString() == QLatin1String("group")) {
        if (node.value(QStringLiteral("id")).toString() != targetGroupId) return node;
        wrapped = true;
        const QString splitId = QStringLiteral("spl-%1").arg(++m_nextId);
        return placeFirst
            ? makeSplit(splitId, orientation, 0.5, newGroup, node)
            : makeSplit(splitId, orientation, 0.5, node, newGroup);
    }

    QVariantMap copy = node;
    copy.insert(QStringLiteral("first"),
                wrapGroupInSplitRec(node.value(QStringLiteral("first")).toMap(), targetGroupId, orientation, placeFirst, newGroup, wrapped));
    if (!wrapped) {
        copy.insert(QStringLiteral("second"),
                    wrapGroupInSplitRec(node.value(QStringLiteral("second")).toMap(), targetGroupId, orientation, placeFirst, newGroup, wrapped));
    }
    return copy;
}

QVariantMap WorkspaceLayoutStore::updateSplitRatioRec(const QVariantMap &node, const QString &splitId, double ratio)
{
    if (node.value(QStringLiteral("type")).toString() != QLatin1String("split")) return node;
    QVariantMap copy = node;
    if (copy.value(QStringLiteral("id")).toString() == splitId) {
        copy.insert(QStringLiteral("ratio"), std::clamp(ratio, 0.15, 0.85));
        return copy;
    }
    copy.insert(QStringLiteral("first"), updateSplitRatioRec(node.value(QStringLiteral("first")).toMap(), splitId, ratio));
    copy.insert(QStringLiteral("second"), updateSplitRatioRec(node.value(QStringLiteral("second")).toMap(), splitId, ratio));
    return copy;
}

QString WorkspaceLayoutStore::openTab(const QString &kind,
                                      const QString &title,
                                      const QString &filePath,
                                      const QString &sessionId,
                                      const QString &projectPath,
                                      const QString &targetGroupId)
{
    const QString normPath = filePath.isEmpty() ? QString() : QDir::cleanPath(filePath);

    // Reuse already-open file tab cleanly instead of opening duplicates
    if (!normPath.isEmpty()) {
        for (const QVariant &v : m_allTabs) {
            const QVariantMap m = v.toMap();
            if (m.value(QStringLiteral("filePath")).toString() == normPath) {
                const QString existingId = m.value(QStringLiteral("id")).toString();
                const QString existingGrp = findGroupContainingTab(m_rootNode, existingId);
                if (!existingGrp.isEmpty()) {
                    activateTab(existingGrp, existingId);
                    return existingId;
                }
            }
        }
    }

    // Reuse already-open chat tab for the same sessionId
    if (kind == QLatin1String("chat") && !sessionId.isEmpty()) {
        for (const QVariant &v : m_allTabs) {
            const QVariantMap m = v.toMap();
            if (m.value(QStringLiteral("kind")).toString() == QLatin1String("chat") &&
                m.value(QStringLiteral("sessionId")).toString() == sessionId) {
                const QString existingId = m.value(QStringLiteral("id")).toString();
                const QString existingGrp = findGroupContainingTab(m_rootNode, existingId);
                if (!existingGrp.isEmpty()) {
                    activateTab(existingGrp, existingId);
                    return existingId;
                }
            }
        }
    }

    const int n = ++m_nextId;
    const QString tabId = (kind == QLatin1String("terminal"))
        ? QStringLiteral("term_%1").arg(n)
        : QStringLiteral("tab_%1_%2").arg(kind).arg(n);

    QString label = title.trimmed();
    if (label.isEmpty()) {
        if (!normPath.isEmpty()) label = QFileInfo(normPath).fileName();
        else if (kind == QLatin1String("terminal")) label = QStringLiteral("pwsh 7");
        else if (kind == QLatin1String("chat")) label = QStringLiteral("Codex");
        else label = QStringLiteral("Untitled");
    }

    QVariantMap tabMeta{
        {QStringLiteral("id"), tabId},
        {QStringLiteral("kind"), kind},
        {QStringLiteral("title"), label},
        {QStringLiteral("icon"), iconForTab(kind, normPath)},
        {QStringLiteral("filePath"), normPath},
        {QStringLiteral("sessionId"), sessionId},
        {QStringLiteral("projectPath"), projectPath},
    };
    m_allTabs.append(tabMeta);

    QString destGrp = targetGroupId.isEmpty() ? m_activeGroupId : targetGroupId;
    if (destGrp.isEmpty() || !hasGroup(m_rootNode, destGrp)) {
        destGrp = firstGroupId(m_rootNode);
    }
    if (destGrp.isEmpty()) {
        m_rootNode = makeGroup(QStringLiteral("grp-1"), QVariantList{tabId}, tabId);
        destGrp = QStringLiteral("grp-1");
    } else {
        bool added = false;
        m_rootNode = addTabToGroupRec(m_rootNode, destGrp, tabId, added);
    }

    m_activeGroupId = destGrp;
    ++m_layoutRevision;
    saveNow();
    emit allTabsChanged();
    emit layoutChanged();
    return tabId;
}

void WorkspaceLayoutStore::activateTab(const QString &groupId, const QString &tabId)
{
    if (groupId.isEmpty() || tabId.isEmpty() || !hasGroup(m_rootNode, groupId)) return;
    m_rootNode = setGroupActiveTabRec(m_rootNode, groupId, tabId);
    m_activeGroupId = groupId;
    ++m_layoutRevision;
    saveNow();
    emit layoutChanged();
}

void WorkspaceLayoutStore::closeTab(const QString &tabId)
{
    if (tabId.isEmpty()) return;
    const bool isSplit = (m_rootNode.value(QStringLiteral("type")).toString() == QLatin1String("split"));
    bool removed = false;
    QVariantMap nextRoot = removeTabFromTreeRec(m_rootNode, tabId, isSplit, removed);
    if (!removed) return;

    if (nextRoot.isEmpty()) {
        nextRoot = makeGroup(QStringLiteral("grp-1"), QVariantList{}, QString());
    }
    m_rootNode = nextRoot;

    for (int i = 0; i < m_allTabs.size(); ++i) {
        if (m_allTabs[i].toMap().value(QStringLiteral("id")).toString() == tabId) {
            m_allTabs.removeAt(i);
            break;
        }
    }

    if (!hasGroup(m_rootNode, m_activeGroupId)) {
        m_activeGroupId = firstGroupId(m_rootNode);
    }

    ++m_layoutRevision;
    saveNow();
    emit allTabsChanged();
    emit layoutChanged();
}

void WorkspaceLayoutStore::moveOrSplitTab(const QString &tabId, const QString &targetGroupId, const QString &zone)
{
    if (tabId.isEmpty() || targetGroupId.isEmpty() || !hasGroup(m_rootNode, targetGroupId)) return;
    const QString sourceGroupId = findGroupContainingTab(m_rootNode, tabId);
    if (sourceGroupId.isEmpty()) return;

    const QVariantMap sourceGrp = findGroup(m_rootNode, sourceGroupId);
    const int sourceTabCount = sourceGrp.value(QStringLiteral("tabIds")).toList().size();

    if (zone == QLatin1String("center")) {
        if (sourceGroupId == targetGroupId) {
            activateTab(targetGroupId, tabId);
            return;
        }
        bool removed = false;
        QVariantMap nextRoot = removeTabFromTreeRec(m_rootNode, tabId, true, removed);
        if (!removed) return;
        if (nextRoot.isEmpty()) {
            nextRoot = makeGroup(targetGroupId, QVariantList{tabId}, tabId);
        } else {
            bool added = false;
            nextRoot = addTabToGroupRec(nextRoot, targetGroupId, tabId, added);
            if (!added) return;
        }
        m_rootNode = nextRoot;
        m_activeGroupId = targetGroupId;
        ++m_layoutRevision;
        saveNow();
        // Omit allTabsChanged() so existing terminal and chat panes remain mounted.
        emit layoutChanged();
        return;
    }

    // Directional split: left / right / top / bottom
    if (sourceGroupId == targetGroupId && sourceTabCount <= 1) {
        return; // Cannot split a single-tab group with itself
    }

    const QString orientation = (zone == QLatin1String("top") || zone == QLatin1String("bottom"))
        ? QStringLiteral("vertical")
        : QStringLiteral("horizontal");
    const bool placeFirst = (zone == QLatin1String("left") || zone == QLatin1String("top"));

    bool removed = false;
    QVariantMap withoutTab = removeTabFromTreeRec(m_rootNode, tabId, true, removed);
    if (!removed || withoutTab.isEmpty()) return;

    const QString newGroupId = QStringLiteral("grp-%1").arg(++m_nextId);
    const QVariantMap newGroup = makeGroup(newGroupId, QVariantList{tabId}, tabId);

    bool wrapped = false;
    QVariantMap nextRoot = wrapGroupInSplitRec(withoutTab, targetGroupId, orientation, placeFirst, newGroup, wrapped);
    if (!wrapped) {
        // Fallback if targetGroupId collapsed: split the root directly
        const QString splitId = QStringLiteral("spl-%1").arg(++m_nextId);
        nextRoot = placeFirst
            ? makeSplit(splitId, orientation, 0.5, newGroup, withoutTab)
            : makeSplit(splitId, orientation, 0.5, withoutTab, newGroup);
    }

    m_rootNode = nextRoot;
    m_activeGroupId = newGroupId;
    ++m_layoutRevision;
    saveNow();
    // Omit allTabsChanged() so the dragged terminal or chat pane stays alive.
    emit layoutChanged();
}

QString WorkspaceLayoutStore::splitGroupNewTab(const QString &groupId,
                                               const QString &orientation,
                                               const QString &kind,
                                               const QString &projectPath)
{
    QString targetGrp = groupId.isEmpty() ? m_activeGroupId : groupId;
    if (targetGrp.isEmpty() || !hasGroup(m_rootNode, targetGrp)) {
        targetGrp = firstGroupId(m_rootNode);
    }

    const QVariantMap existingGrp = findGroup(m_rootNode, targetGrp);
    if (existingGrp.value(QStringLiteral("tabIds")).toList().isEmpty()) {
        return openTab(kind, QString(), QString(), QString(), projectPath, targetGrp);
    }

    const int n = ++m_nextId;
    const QString tabId = (kind == QLatin1String("terminal"))
        ? QStringLiteral("term_%1").arg(n)
        : QStringLiteral("tab_%1_%2").arg(kind).arg(n);
    const QString label = (kind == QLatin1String("terminal")) ? QStringLiteral("pwsh 7") : QStringLiteral("Codex");

    m_allTabs.append(QVariantMap{
        {QStringLiteral("id"), tabId},
        {QStringLiteral("kind"), kind},
        {QStringLiteral("title"), label},
        {QStringLiteral("icon"), iconForTab(kind, QString())},
        {QStringLiteral("filePath"), QString()},
        {QStringLiteral("sessionId"), QString()},
        {QStringLiteral("projectPath"), projectPath},
    });

    const QString newGroupId = QStringLiteral("grp-%1").arg(++m_nextId);
    const QVariantMap newGroup = makeGroup(newGroupId, QVariantList{tabId}, tabId);
    const QString orient = (orientation == QLatin1String("vertical")) ? QStringLiteral("vertical") : QStringLiteral("horizontal");

    bool wrapped = false;
    m_rootNode = wrapGroupInSplitRec(m_rootNode, targetGrp, orient, false, newGroup, wrapped);
    m_activeGroupId = newGroupId;
    ++m_layoutRevision;
    saveNow();
    emit allTabsChanged();
    emit layoutChanged();
    return tabId;
}

void WorkspaceLayoutStore::setSplitRatio(const QString &splitId, double ratio)
{
    if (splitId.isEmpty()) return;
    m_rootNode = updateSplitRatioRec(m_rootNode, splitId, ratio);
    scheduleSave();
}

void WorkspaceLayoutStore::updateTabTitle(const QString &tabId, const QString &title)
{
    if (tabId.isEmpty() || title.trimmed().isEmpty()) return;
    for (int i = 0; i < m_allTabs.size(); ++i) {
        QVariantMap m = m_allTabs[i].toMap();
        if (m.value(QStringLiteral("id")).toString() == tabId) {
            if (m.value(QStringLiteral("title")).toString() == title.trimmed()) return;
            m.insert(QStringLiteral("title"), title.trimmed());
            m_allTabs[i] = m;
            saveNow();
            emit allTabsChanged();
            emit layoutChanged();
            return;
        }
    }
}

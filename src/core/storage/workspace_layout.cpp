#include "workspace_layout.h"

#include "core/storage/async_writer.h"
#include "core/storage/storage_qt_codec.h"

#include <QDir>
#include <QFileInfo>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QStandardPaths>
#include <algorithm>
#include <cmath>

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
    return castor::storage::makeLayoutGroup(id, tabIds, activeTabId);
}

QVariantMap makeSplit(const QString &id, const QString &orientation, double ratio, const QVariantMap &first, const QVariantMap &second)
{
    return castor::storage::makeLayoutSplit(id, orientation, ratio, first, second);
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

QString detectDefaultCodeFont()
{
    const QStringList families = QFontDatabase::families();
    const QStringList preferred = {
        QStringLiteral("JetBrains Mono"), QStringLiteral("Cascadia Mono"), QStringLiteral("SF Mono"),
        QStringLiteral("Roboto Mono"), QStringLiteral("Source Code Pro"), QStringLiteral("Fira Mono"),
        QStringLiteral("Consolas"), QStringLiteral("Courier New"),
    };
    for (const QString &cand : preferred) {
        if (families.contains(cand, Qt::CaseInsensitive)) return cand;
    }
    return QStringLiteral("Consolas");
}

QStringList collectAvailableUiFonts()
{
    QStringList result{QString()}; // Empty string represents the system default font.
    const QStringList candidates = {
        QStringLiteral("Microsoft YaHei UI"), QStringLiteral("Segoe UI Variable Text"),
        QStringLiteral("Segoe UI"), QStringLiteral("PingFang SC"),
        QStringLiteral("Noto Sans CJK SC"), QStringLiteral("Sarasa UI SC"),
        QStringLiteral("MiSans"), QStringLiteral("HarmonyOS Sans SC"),
        QStringLiteral("DengXian"), QStringLiteral("SimHei"),
    };
    for (const QString &cand : candidates) {
        if (QFontDatabase::hasFamily(cand) && !result.contains(cand)) result.append(cand);
    }
    return result;
}

} // namespace

WorkspaceLayoutStore::WorkspaceLayoutStore(const QString &dataDir, QObject *parent)
    : QObject(parent)
    , m_dataDir(dataDir)
    , m_defaultUiFont(detectPlatformDefaultUiFont())
    , m_defaultCodeFont(detectDefaultCodeFont())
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
    castor::json::WorkspaceLayoutDoc doc;
    if (castor::storage::loadWorkspaceLayoutDoc(storagePath(), doc)) {
        m_skin = normalizeSkin(QString::fromStdString(doc.skin));
        m_terminalTheme = normalizeTerminalTheme(QString::fromStdString(doc.terminalTheme.value_or("dark")));
        m_uiFont = QString::fromStdString(doc.uiFont.value_or("")).trimmed();
        m_uiScale = clampScale(doc.uiScale);
        const castor::json::CategoryScalesDoc cat = doc.categoryScales.value_or(castor::json::CategoryScalesDoc{});
        m_terminalScale = clampCategoryScale(cat.terminal.value_or(1.0));
        m_chatScale = clampCategoryScale(cat.chat.value_or(1.0));
        m_markdownScale = clampCategoryScale(cat.markdown.value_or(1.0));
        m_codeScale = clampCategoryScale(cat.code.value_or(1.0));
        m_sidebarScale = clampCategoryScale(cat.sidebar.value_or(1.0));
        m_sidebarCollapsed = doc.sidebarCollapsed;
        m_sidebarWidth = std::clamp(doc.sidebarWidth.value_or(252), 190, 420);
        m_rightSidebarOpen = doc.rightSidebarOpen;
        m_rightSidebarWidth = std::clamp(doc.rightSidebarWidth.value_or(272), 228, 480);
        m_worktreesEnabled = doc.worktreesEnabled;

        // Layout v2 persists the recursive tab-group split tree and flat allTabs metadata pool.
        if (doc.version >= 2 && !doc.rootNode.type.empty()) {
            m_rootNode = castor::storage::layoutNodeToMap(doc.rootNode);
            m_allTabs.clear();
            m_allTabs.reserve(static_cast<qsizetype>(doc.allTabs.size()));
            for (const auto &tab : doc.allTabs) {
                m_allTabs.append(castor::storage::tabDocToMap(tab));
            }
            m_nextId = qMax(20, doc.nextId.value_or(20));
            m_activeGroupId = QString::fromStdString(doc.activeGroupId);
            if (m_activeGroupId.isEmpty() || !hasGroup(m_rootNode, m_activeGroupId)) {
                m_activeGroupId = firstGroupId(m_rootNode);
            }
            if (m_activeGroupId.isEmpty()) {
                initEmptyLayout();
            }
            return;
        }
    }
    initEmptyLayout();
}

void WorkspaceLayoutStore::saveNow()
{
    m_saveTimer.stop();
    castor::json::WorkspaceLayoutDoc doc;
    doc.version = 2;
    doc.skin = m_skin.toStdString();
    doc.terminalTheme = m_terminalTheme.toStdString();
    doc.uiFont = m_uiFont.toStdString();
    doc.uiScale = m_uiScale;
    doc.categoryScales = castor::json::CategoryScalesDoc{
        m_terminalScale,
        m_chatScale,
        m_markdownScale,
        m_codeScale,
        m_sidebarScale,
    };
    doc.sidebarCollapsed = m_sidebarCollapsed;
    doc.sidebarWidth = m_sidebarWidth;
    doc.rightSidebarOpen = m_rightSidebarOpen;
    doc.rightSidebarWidth = m_rightSidebarWidth;
    doc.worktreesEnabled = m_worktreesEnabled;
    doc.activeGroupId = m_activeGroupId.toStdString();
    doc.nextId = qMax(1, m_nextId);
    doc.rootNode = castor::storage::layoutNodeFromMap(m_rootNode);
    doc.allTabs.reserve(static_cast<std::size_t>(m_allTabs.size()));
    for (const QVariant &v : m_allTabs) {
        doc.allTabs.push_back(castor::storage::tabDocFromMap(v.toMap()));
    }
    castor::storage::saveWorkspaceLayoutDoc(storagePath(), doc);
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
    if (!wanted.isEmpty() && QFontDatabase::hasFamily(wanted)) return wanted;
    return m_defaultUiFont;
}

QFont WorkspaceLayoutStore::codeEditorFont(int pixelSize) const
{
    QFont font(m_defaultCodeFont);
    font.setPixelSize(std::max(1, pixelSize));
    font.setStyleHint(QFont::Monospace);
    font.setFixedPitch(true);
    font.setFeature(QFont::Tag("calt"), 0);
    font.setFeature(QFont::Tag("liga"), 0);
    font.setFeature(QFont::Tag("dlig"), 0);
    font.setFeature(QFont::Tag("clig"), 0);
    return font;
}

void WorkspaceLayoutStore::setTabDirty(const QString &tabId, bool dirty)
{
    if (tabId.isEmpty()) return;
    const bool changed = dirty ? (!m_dirtyTabs.contains(tabId) && (m_dirtyTabs.insert(tabId), true))
                               : m_dirtyTabs.remove(tabId);
    if (!changed) return;
    ++m_dirtyRevision;
    emit dirtyTabsChanged();
}

bool WorkspaceLayoutStore::isTabDirty(const QString &tabId) const
{
    return !tabId.isEmpty() && m_dirtyTabs.contains(tabId);
}

QStringList WorkspaceLayoutStore::dirtyTabIds() const
{
    return QStringList(m_dirtyTabs.cbegin(), m_dirtyTabs.cend());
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

void WorkspaceLayoutStore::setTerminalScale(double scale) {
    const double next = clampCategoryScale(scale);
    if (std::abs(m_terminalScale - next) < 0.001) return;
    m_terminalScale = next; scheduleSave(); emit categoryScalesChanged();
}
void WorkspaceLayoutStore::setChatScale(double scale) {
    const double next = clampCategoryScale(scale);
    if (std::abs(m_chatScale - next) < 0.001) return;
    m_chatScale = next; scheduleSave(); emit categoryScalesChanged();
}
void WorkspaceLayoutStore::setMarkdownScale(double scale) {
    const double next = clampCategoryScale(scale);
    if (std::abs(m_markdownScale - next) < 0.001) return;
    m_markdownScale = next; scheduleSave(); emit categoryScalesChanged();
}
void WorkspaceLayoutStore::setCodeScale(double scale) {
    const double next = clampCategoryScale(scale);
    if (std::abs(m_codeScale - next) < 0.001) return;
    m_codeScale = next; scheduleSave(); emit categoryScalesChanged();
}
void WorkspaceLayoutStore::setSidebarScale(double scale) {
    const double next = clampCategoryScale(scale);
    if (std::abs(m_sidebarScale - next) < 0.001) return;
    m_sidebarScale = next; scheduleSave(); emit categoryScalesChanged();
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
    return castor::storage::countLayoutGroups(node);
}

bool WorkspaceLayoutStore::hasGroup(const QVariantMap &node, const QString &groupId) const
{
    return castor::storage::layoutHasGroup(node, groupId);
}

QString WorkspaceLayoutStore::firstGroupId(const QVariantMap &node) const
{
    return castor::storage::firstLayoutGroupId(node);
}

QVariantMap WorkspaceLayoutStore::findGroup(const QVariantMap &node, const QString &groupId) const
{
    return castor::storage::findLayoutGroup(node, groupId);
}

QString WorkspaceLayoutStore::findGroupContainingTab(const QVariantMap &node, const QString &tabId) const
{
    return castor::storage::findLayoutGroupContainingTab(node, tabId);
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
    return castor::storage::addTabToLayoutGroup(node, groupId, tabId, added);
}

QVariantMap WorkspaceLayoutStore::setGroupActiveTabRec(const QVariantMap &node, const QString &groupId, const QString &tabId)
{
    return castor::storage::setLayoutGroupActiveTab(node, groupId, tabId);
}

QVariantMap WorkspaceLayoutStore::removeTabFromTreeRec(const QVariantMap &node, const QString &tabId, bool collapseEmpty, bool &removed)
{
    return castor::storage::removeTabFromLayoutTree(node, tabId, collapseEmpty, removed);
}

QVariantMap WorkspaceLayoutStore::wrapGroupInSplitRec(const QVariantMap &node,
                                                      const QString &targetGroupId,
                                                      const QString &orientation,
                                                      bool placeFirst,
                                                      const QVariantMap &newGroup,
                                                      bool &wrapped)
{
    return castor::storage::wrapLayoutGroupInSplit(node, targetGroupId, orientation, placeFirst, newGroup, m_nextId, wrapped);
}

QVariantMap WorkspaceLayoutStore::updateSplitRatioRec(const QVariantMap &node, const QString &splitId, double ratio)
{
    return castor::storage::updateLayoutSplitRatio(node, splitId, ratio);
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

    const bool clearedDirty = m_dirtyTabs.remove(tabId);
    if (clearedDirty) {
        ++m_dirtyRevision;
    }

    ++m_layoutRevision;
    saveNow();
    if (clearedDirty) emit dirtyTabsChanged();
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

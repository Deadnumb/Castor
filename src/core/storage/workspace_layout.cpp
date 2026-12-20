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
#include <map>

namespace {

QString normalizeSkin(const QString &raw) {
    const QString s = raw.trimmed().toLower();
    return (s == QLatin1String("light") || s == QLatin1String("dark") || s == QLatin1String("pure")) ? s : QStringLiteral("light");
}
QString normalizeTerminalTheme(const QString &raw) {
    return raw.trimmed().toLower() == QLatin1String("follow") ? QStringLiteral("follow") : QStringLiteral("dark");
}
double clampScale(double v) { return std::round(std::clamp(v, 0.8, 1.75) * 20.0) / 20.0; }
double clampCategoryScale(double v) { return std::round(std::clamp(v, 0.75, 2.0) * 20.0) / 20.0; }
QVariantMap makeGroup(const QString &id, const QVariantList &tabIds, const QString &activeTabId) {
    return castor::storage::makeLayoutGroup(id, tabIds, activeTabId);
}
QVariantMap makeSplit(const QString &id, const QString &orientation, double ratio, const QVariantMap &first, const QVariantMap &second) {
    return castor::storage::makeLayoutSplit(id, orientation, ratio, first, second);
}
QString iconForTab(const QString &kind, const QString &filePath) {
    if (kind == QLatin1String("terminal")) return QStringLiteral("terminal");
    if (kind == QLatin1String("chat")) return QStringLiteral("messageSquare");
    const QString ext = QFileInfo(filePath).suffix().toLower();
    return (ext == QLatin1String("md") || ext == QLatin1String("markdown") || ext == QLatin1String("txt"))
        ? QStringLiteral("doc") : QStringLiteral("code");
}
bool isValidPanelId(const QString &id) {
    return id == QLatin1String("sessions") || id == QLatin1String("files") || id == QLatin1String("git");
}
QStringList sanitizePanelList(const std::optional<std::vector<std::string>> &raw, QSet<QString> &seen) {
    QStringList out;
    if (!raw.has_value()) return out;
    for (const auto &s : *raw) {
        const QString id = QString::fromStdString(s).trimmed().toLower();
        if (isValidPanelId(id) && !seen.contains(id)) { seen.insert(id); out.append(id); }
    }
    return out;
}
std::vector<std::string> toStdStrings(const QStringList &list) {
    std::vector<std::string> out;
    out.reserve(static_cast<std::size_t>(list.size()));
    for (const QString &s : list) out.push_back(s.toStdString());
    return out;
}
QString detectPlatformDefaultUiFont() {
#ifdef Q_OS_WIN
    return QStringLiteral("Microsoft YaHei UI");
#else
    const QString fam = QGuiApplication::font().family().trimmed();
    return fam.isEmpty() ? QStringLiteral("Sans Serif") : fam;
#endif
}
QString detectDefaultCodeFont() {
    const QStringList families = QFontDatabase::families();
    for (const QString &cand : {
        QStringLiteral("Cascadia Mono"), QStringLiteral("JetBrains Mono"), QStringLiteral("Consolas"),
        QStringLiteral("Cascadia Code"), QStringLiteral("SF Mono"), QStringLiteral("Fira Code"),
        QStringLiteral("Roboto Mono"), QStringLiteral("Source Code Pro"), QStringLiteral("Courier New"),
    }) {
        if (families.contains(cand, Qt::CaseInsensitive)) return cand;
    }
    return QStringLiteral("Consolas");
}
bool isExcludedUiFont(const QString &fam) {
    if (fam.isEmpty() || fam.startsWith(QLatin1Char('@')) || QFontDatabase::isPrivateFamily(fam)) return true;
    static const QStringList kSkip = {
        QStringLiteral("Segoe MDL2 Assets"), QStringLiteral("Segoe Fluent Icons"), QStringLiteral("HoloLens MDL2 Assets"),
        QStringLiteral("Wingdings"), QStringLiteral("Wingdings 2"), QStringLiteral("Wingdings 3"),
        QStringLiteral("Webdings"), QStringLiteral("Symbol"), QStringLiteral("Marlett"), QStringLiteral("MT Extra"),
        QStringLiteral("Bookshelf Symbol 7"), QStringLiteral("MS Outlook"), QStringLiteral("MS Reference Specialty"),
    };
    return kSkip.contains(fam, Qt::CaseInsensitive);
}
QStringList collectAvailableUiFonts() {
    const QStringList all = QFontDatabase::families();
    QStringList result{QString()}, rest;
    for (const QString &cand : {
        QStringLiteral("Microsoft YaHei UI"), QStringLiteral("Segoe UI Variable Text"), QStringLiteral("Segoe UI"),
        QStringLiteral("Noto Sans SC"), QStringLiteral("Inter"), QStringLiteral("Geist"),
        QStringLiteral("HarmonyOS Sans SC"), QStringLiteral("MiSans"), QStringLiteral("PingFang SC"),
    }) {
        for (const QString &f : all)
            if (f.compare(cand, Qt::CaseInsensitive) == 0 && !result.contains(f, Qt::CaseInsensitive)) { result.append(f); break; }
    }
    for (const QString &f : all)
        if (!isExcludedUiFont(f) && QFontDatabase::isScalable(f) && !result.contains(f, Qt::CaseInsensitive) && !rest.contains(f, Qt::CaseInsensitive))
            rest.append(f);
    std::sort(rest.begin(), rest.end(), [](const QString &a, const QString &b) { return a.compare(b, Qt::CaseInsensitive) < 0; });
    result.append(rest);
    return result;
}

} // namespace

WorkspaceLayoutStore::WorkspaceLayoutStore(const QString &dataDir, QObject *parent)
    : QObject(parent), m_dataDir(dataDir), m_defaultUiFont(detectPlatformDefaultUiFont())
    , m_defaultCodeFont(detectDefaultCodeFont()), m_availableUiFonts(collectAvailableUiFonts()) {
    m_saveTimer.setSingleShot(true);
    m_saveTimer.setInterval(350);
    connect(&m_saveTimer, &QTimer::timeout, this, &WorkspaceLayoutStore::saveNow);
    loadOrInit();
}
WorkspaceLayoutStore::~WorkspaceLayoutStore() {
    if (m_saveTimer.isActive()) { m_saveTimer.stop(); saveNow(); }
    castor::core::sharedAsyncFileWriter().flush();
}
void WorkspaceLayoutStore::scheduleSave() { m_saveTimer.start(); }
QString WorkspaceLayoutStore::storagePath() const {
    const QString base = m_dataDir.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) : m_dataDir;
    return QDir(base).filePath(QStringLiteral("workspace-layout.json"));
}
void WorkspaceLayoutStore::initEmptyLayout() {
    m_allTabs.clear();
    m_rootNode = makeGroup(QStringLiteral("grp-1"), QVariantList{}, QString());
    m_activeGroupId = QStringLiteral("grp-1");
    m_zoomedGroupId.clear();
}
void WorkspaceLayoutStore::stashActiveWorkspaceState() {
    if (m_activeWorkspaceId.isEmpty()) m_activeWorkspaceId = QStringLiteral("default");
    m_layoutsByWorkspace.insert(m_activeWorkspaceId, WorkspaceSplitState{m_rootNode, m_allTabs, m_activeGroupId, m_zoomedGroupId});
}
void WorkspaceLayoutStore::sanitizeZoomedGroup() {
    if (!m_zoomedGroupId.isEmpty() && !castor::storage::layoutHasGroup(m_rootNode, m_zoomedGroupId)) {
        m_zoomedGroupId.clear();
        emit zoomedGroupChanged();
    }
}

void WorkspaceLayoutStore::loadOrInit()
{
    m_layoutsByWorkspace.clear();
    m_activeWorkspaceId = QStringLiteral("default");
    m_zoomedGroupId.clear();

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
        if (doc.leftPanels.has_value() || doc.rightPanels.has_value()) {
            QSet<QString> seen;
            m_leftPanels = sanitizePanelList(doc.leftPanels, seen);
            m_rightPanels = sanitizePanelList(doc.rightPanels, seen);
            for (const QString &defId : {QStringLiteral("sessions"), QStringLiteral("files"), QStringLiteral("git")}) {
                if (!seen.contains(defId)) {
                    (defId == QLatin1String("sessions") ? m_leftPanels : m_rightPanels).append(defId);
                }
            }
            const QString savedL = QString::fromStdString(doc.activeLeftPanel.value_or("")).trimmed().toLower();
            const QString savedR = QString::fromStdString(doc.activeRightPanel.value_or("")).trimmed().toLower();
            m_activeLeftPanel = m_leftPanels.contains(savedL) ? savedL : (m_leftPanels.isEmpty() ? QString() : m_leftPanels.first());
            m_activeRightPanel = m_rightPanels.contains(savedR) ? savedR : (m_rightPanels.isEmpty() ? QString() : m_rightPanels.first());
        } else {
            m_leftPanels = {QStringLiteral("sessions")};
            m_rightPanels = {QStringLiteral("files"), QStringLiteral("git")};
            m_activeLeftPanel = QStringLiteral("sessions");
            m_activeRightPanel = QStringLiteral("files");
        }
        m_worktreesEnabled = doc.worktreesEnabled;
        m_nextId = qMax(20, doc.nextId.value_or(20));

        const QString savedWsId = QString::fromStdString(doc.activeWorkspaceId.value_or("")).trimmed();
        if (!savedWsId.isEmpty()) m_activeWorkspaceId = savedWsId;

        auto toState = [](const QVariantMap &m) {
            return WorkspaceSplitState{
                m.value(QStringLiteral("rootNode")).toMap(),
                m.value(QStringLiteral("allTabs")).toList(),
                m.value(QStringLiteral("activeGroupId")).toString(),
                m.value(QStringLiteral("zoomedGroupId")).toString(),
            };
        };

        if (doc.layoutsByWorkspace.has_value() && !doc.layoutsByWorkspace->empty()) {
            for (const auto &[wsKey, wsLayout] : *doc.layoutsByWorkspace) {
                const QString qKey = QString::fromStdString(wsKey).trimmed();
                if (qKey.isEmpty()) continue;
                m_layoutsByWorkspace.insert(qKey, toState(castor::storage::splitLayoutDocToMap(
                    wsLayout.rootNode, wsLayout.allTabs, wsLayout.activeGroupId, wsLayout.zoomedGroupId)));
            }
            if (!m_layoutsByWorkspace.contains(m_activeWorkspaceId)) {
                m_activeWorkspaceId = m_layoutsByWorkspace.constBegin().key();
            }
            const WorkspaceSplitState &active = m_layoutsByWorkspace[m_activeWorkspaceId];
            m_rootNode = active.rootNode; m_allTabs = active.allTabs;
            m_activeGroupId = active.activeGroupId; m_zoomedGroupId = active.zoomedGroupId;
            return;
        }
        // Legacy single-tree workspace-layout.json migrates into the active workspace entry.
        if (doc.version >= 2 && !doc.rootNode.type.empty()) {
            const WorkspaceSplitState migrated = toState(castor::storage::splitLayoutDocToMap(
                doc.rootNode, doc.allTabs, doc.activeGroupId, doc.zoomedGroupId));
            m_rootNode = migrated.rootNode; m_allTabs = migrated.allTabs;
            m_activeGroupId = migrated.activeGroupId; m_zoomedGroupId = migrated.zoomedGroupId;
            stashActiveWorkspaceState();
            return;
        }
    }
    initEmptyLayout();
    stashActiveWorkspaceState();
}

void WorkspaceLayoutStore::saveNow()
{
    m_saveTimer.stop();
    stashActiveWorkspaceState();

    castor::json::WorkspaceLayoutDoc doc;
    doc.version = 2;
    doc.skin = m_skin.toStdString();
    doc.terminalTheme = m_terminalTheme.toStdString();
    doc.uiFont = m_uiFont.toStdString();
    doc.uiScale = m_uiScale;
    doc.categoryScales = castor::json::CategoryScalesDoc{
        m_terminalScale, m_chatScale, m_markdownScale, m_codeScale, m_sidebarScale,
    };
    doc.sidebarCollapsed = m_sidebarCollapsed;
    doc.sidebarWidth = m_sidebarWidth;
    doc.rightSidebarOpen = m_rightSidebarOpen;
    doc.rightSidebarWidth = m_rightSidebarWidth;
    doc.leftPanels = toStdStrings(m_leftPanels);
    doc.rightPanels = toStdStrings(m_rightPanels);
    doc.activeLeftPanel = m_activeLeftPanel.toStdString();
    doc.activeRightPanel = m_activeRightPanel.toStdString();
    doc.worktreesEnabled = m_worktreesEnabled;
    doc.activeGroupId = m_activeGroupId.toStdString();
    doc.activeWorkspaceId = m_activeWorkspaceId.toStdString();
    if (!m_zoomedGroupId.isEmpty()) doc.zoomedGroupId = m_zoomedGroupId.toStdString();
    doc.nextId = qMax(1, m_nextId);
    const auto activeSnap = castor::storage::splitLayoutFromMap(m_rootNode, m_allTabs, m_activeGroupId, m_zoomedGroupId);
    doc.rootNode = activeSnap.rootNode;
    doc.allTabs = activeSnap.allTabs;

    std::map<std::string, castor::json::WorkspaceSplitLayoutDoc> mapOut;
    for (auto it = m_layoutsByWorkspace.cbegin(); it != m_layoutsByWorkspace.cend(); ++it) {
        mapOut.emplace(it.key().toStdString(), castor::storage::splitLayoutFromMap(
            it.value().rootNode, it.value().allTabs, it.value().activeGroupId, it.value().zoomedGroupId));
    }
    doc.layoutsByWorkspace = std::move(mapOut);
    castor::storage::saveWorkspaceLayoutDoc(storagePath(), doc);
}

void WorkspaceLayoutStore::setSkin(const QString &skin) {
    const QString norm = normalizeSkin(skin);
    if (m_skin == norm) return;
    m_skin = norm; saveNow(); emit skinChanged();
}
void WorkspaceLayoutStore::setTerminalTheme(const QString &theme) {
    const QString norm = normalizeTerminalTheme(theme);
    if (m_terminalTheme == norm) return;
    m_terminalTheme = norm; saveNow(); emit terminalThemeChanged();
}
void WorkspaceLayoutStore::setUiFont(const QString &font) {
    const QString trimmed = font.trimmed();
    if (m_uiFont == trimmed) return;
    m_uiFont = trimmed; saveNow(); emit uiFontChanged();
}
QString WorkspaceLayoutStore::resolvedUiFont() const {
    const QString wanted = m_uiFont.trimmed();
    return (!wanted.isEmpty() && QFontDatabase::hasFamily(wanted)) ? wanted : m_defaultUiFont;
}
QFont WorkspaceLayoutStore::codeEditorFont(int pixelSize) const {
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
    const bool promoted = dirty && promotePreviewTabInternal(tabId, false);
    const bool changed = dirty ? (!m_dirtyTabs.contains(tabId) && (m_dirtyTabs.insert(tabId), true))
                               : m_dirtyTabs.remove(tabId);
    if (!changed && !promoted) return;
    if (changed) {
        ++m_dirtyRevision;
        emit dirtyTabsChanged();
    }
    if (promoted) {
        ++m_layoutRevision;
        saveNow();
        emit allTabsChanged();
        emit layoutChanged();
    }
}

bool WorkspaceLayoutStore::isTabDirty(const QString &tabId) const { return !tabId.isEmpty() && m_dirtyTabs.contains(tabId); }
QStringList WorkspaceLayoutStore::dirtyTabIds() const { return QStringList(m_dirtyTabs.cbegin(), m_dirtyTabs.cend()); }
void WorkspaceLayoutStore::cycleSkin() {
    if (m_skin == QLatin1String("light")) setSkin(QStringLiteral("dark"));
    else if (m_skin == QLatin1String("dark")) setSkin(QStringLiteral("pure"));
    else setSkin(QStringLiteral("light"));
}
void WorkspaceLayoutStore::setUiScale(double scale) {
    const double next = clampScale(scale);
    if (std::abs(m_uiScale - next) < 0.001) return;
    m_uiScale = next; scheduleSave(); emit uiScaleChanged();
}
void WorkspaceLayoutStore::zoomIn() { setUiScale(m_uiScale + 0.1); }
void WorkspaceLayoutStore::zoomOut() { setUiScale(m_uiScale - 0.1); }
void WorkspaceLayoutStore::resetZoom() { setUiScale(1.0); }
void WorkspaceLayoutStore::adjustZoom(int steps) { setUiScale(m_uiScale + steps * 0.1); }
QVariantMap WorkspaceLayoutStore::categoryScales() const {
    return {{QStringLiteral("terminal"), m_terminalScale}, {QStringLiteral("chat"), m_chatScale},
            {QStringLiteral("markdown"), m_markdownScale}, {QStringLiteral("code"), m_codeScale},
            {QStringLiteral("sidebar"), m_sidebarScale}};
}
#define CASTOR_CAT_SCALE_SETTER(Name, Field)                                       \
    void WorkspaceLayoutStore::Name(double scale) {                                \
        const double n = clampCategoryScale(scale);                                \
        if (std::abs(Field - n) < 0.001) return;                                   \
        Field = n; scheduleSave(); emit categoryScalesChanged();                   \
    }
CASTOR_CAT_SCALE_SETTER(setTerminalScale, m_terminalScale)
CASTOR_CAT_SCALE_SETTER(setChatScale, m_chatScale)
CASTOR_CAT_SCALE_SETTER(setMarkdownScale, m_markdownScale)
CASTOR_CAT_SCALE_SETTER(setCodeScale, m_codeScale)
CASTOR_CAT_SCALE_SETTER(setSidebarScale, m_sidebarScale)
#undef CASTOR_CAT_SCALE_SETTER
double WorkspaceLayoutStore::categoryScale(const QString &category) const {
    const QString k = category.trimmed().toLower();
    if (k == QLatin1String("terminal")) return m_terminalScale;
    if (k == QLatin1String("chat")) return m_chatScale;
    if (k == QLatin1String("markdown")) return m_markdownScale;
    if (k == QLatin1String("code")) return m_codeScale;
    return (k == QLatin1String("sidebar")) ? m_sidebarScale : 1.0;
}
void WorkspaceLayoutStore::setCategoryScale(const QString &category, double scale) {
    const QString k = category.trimmed().toLower();
    if (k == QLatin1String("terminal")) setTerminalScale(scale);
    else if (k == QLatin1String("chat")) setChatScale(scale);
    else if (k == QLatin1String("markdown")) setMarkdownScale(scale);
    else if (k == QLatin1String("code")) setCodeScale(scale);
    else if (k == QLatin1String("sidebar")) setSidebarScale(scale);
}
void WorkspaceLayoutStore::adjustCategoryZoom(const QString &category, int steps) {
    if (steps != 0) setCategoryScale(category, categoryScale(category) + steps * 0.1);
}
void WorkspaceLayoutStore::resetCategoryZoom(const QString &category) { setCategoryScale(category, 1.0); }
void WorkspaceLayoutStore::setSidebarCollapsed(bool c) { if (m_sidebarCollapsed != c) { m_sidebarCollapsed = c; saveNow(); emit sidebarChanged(); } }
void WorkspaceLayoutStore::setSidebarWidth(int w) { const int c = std::clamp(w, 190, 420); if (m_sidebarWidth != c) { m_sidebarWidth = c; scheduleSave(); emit sidebarChanged(); } }
void WorkspaceLayoutStore::setRightSidebarOpen(bool o) { if (m_rightSidebarOpen != o) { m_rightSidebarOpen = o; saveNow(); emit sidebarChanged(); } }
void WorkspaceLayoutStore::setRightSidebarWidth(int w) { const int c = std::clamp(w, 228, 480); if (m_rightSidebarWidth != c) { m_rightSidebarWidth = c; scheduleSave(); emit sidebarChanged(); } }
void WorkspaceLayoutStore::setWorktreesEnabled(bool e) { if (m_worktreesEnabled != e) { m_worktreesEnabled = e; saveNow(); emit sidebarChanged(); } }
void WorkspaceLayoutStore::setActiveLeftPanel(const QString &panelId) {
    const QString id = panelId.trimmed().toLower();
    if (!m_leftPanels.contains(id) || m_activeLeftPanel == id) return;
    m_activeLeftPanel = id; saveNow(); emit sidebarChanged();
}
void WorkspaceLayoutStore::setActiveRightPanel(const QString &panelId) {
    const QString id = panelId.trimmed().toLower();
    if (!m_rightPanels.contains(id) || m_activeRightPanel == id) return;
    m_activeRightPanel = id; saveNow(); emit sidebarChanged();
}
void WorkspaceLayoutStore::movePanel(const QString &panelId, const QString &targetSide, int targetIndex) {
    const QString id = panelId.trimmed().toLower();
    const QString side = targetSide.trimmed().toLower();
    if (!isValidPanelId(id) || (side != QLatin1String("left") && side != QLatin1String("right"))) return;
    m_leftPanels.removeAll(id);
    m_rightPanels.removeAll(id);
    QStringList &dst = (side == QLatin1String("left")) ? m_leftPanels : m_rightPanels;
    const int idx = (targetIndex < 0 || targetIndex > dst.size()) ? dst.size() : targetIndex;
    dst.insert(idx, id);
    if (side == QLatin1String("left")) { m_activeLeftPanel = id; m_sidebarCollapsed = false; }
    else { m_activeRightPanel = id; m_rightSidebarOpen = true; }
    if (!m_leftPanels.contains(m_activeLeftPanel)) m_activeLeftPanel = m_leftPanels.isEmpty() ? QString() : m_leftPanels.first();
    if (!m_rightPanels.contains(m_activeRightPanel)) m_activeRightPanel = m_rightPanels.isEmpty() ? QString() : m_rightPanels.first();
    if (m_leftPanels.isEmpty()) m_sidebarCollapsed = true;
    if (m_rightPanels.isEmpty()) m_rightSidebarOpen = false;
    saveNow();
    emit sidebarChanged();
}
void WorkspaceLayoutStore::focusPanel(const QString &panelId) {
    const QString id = panelId.trimmed().toLower();
    if (!isValidPanelId(id)) return;
    if (m_leftPanels.contains(id)) { m_activeLeftPanel = id; m_sidebarCollapsed = false; }
    else if (m_rightPanels.contains(id)) { m_activeRightPanel = id; m_rightSidebarOpen = true; }
    else return;
    saveNow();
    emit sidebarChanged();
}

void WorkspaceLayoutStore::setActiveGroupId(const QString &groupId) {
    if (groupId.isEmpty() || m_activeGroupId == groupId || !castor::storage::layoutHasGroup(m_rootNode, groupId)) return;
    m_activeGroupId = groupId; ++m_layoutRevision; saveNow(); emit layoutChanged();
}
QString WorkspaceLayoutStore::activeTabId() const {
    return castor::storage::findLayoutGroup(m_rootNode, m_activeGroupId).value(QStringLiteral("activeTabId")).toString();
}
int WorkspaceLayoutStore::groupCount() const { return castor::storage::countLayoutGroups(m_rootNode); }
QVariantMap WorkspaceLayoutStore::tabInfo(const QString &tabId) const {
    for (const QVariant &v : m_allTabs) {
        const QVariantMap m = v.toMap();
        if (m.value(QStringLiteral("id")).toString() == tabId) return m;
    }
    return QVariantMap{};
}
QString WorkspaceLayoutStore::groupIdForTab(const QString &tabId) const { return castor::storage::findLayoutGroupContainingTab(m_rootNode, tabId); }
bool WorkspaceLayoutStore::isTabActiveInItsGroup(const QString &tabId) const {
    const QString gid = castor::storage::findLayoutGroupContainingTab(m_rootNode, tabId);
    return !gid.isEmpty() && castor::storage::findLayoutGroup(m_rootNode, gid).value(QStringLiteral("activeTabId")).toString() == tabId;
}
bool WorkspaceLayoutStore::switchWorkspace(const QString &workspaceId) {
    const QString target = workspaceId.trimmed();
    if (target.isEmpty()) return false;
    if (target == m_activeWorkspaceId) return true;

    stashActiveWorkspaceState();
    const QString prevZoom = m_zoomedGroupId;
    m_activeWorkspaceId = target;
    if (m_layoutsByWorkspace.contains(target)) {
        const WorkspaceSplitState &st = m_layoutsByWorkspace[target];
        m_rootNode = st.rootNode;
        m_allTabs = st.allTabs;
        m_activeGroupId = st.activeGroupId;
        m_zoomedGroupId = st.zoomedGroupId;
        if (m_activeGroupId.isEmpty() || !castor::storage::layoutHasGroup(m_rootNode, m_activeGroupId)) {
            m_activeGroupId = castor::storage::firstLayoutGroupId(m_rootNode);
        }
        if (m_activeGroupId.isEmpty()) initEmptyLayout();
        if (!m_zoomedGroupId.isEmpty() && !castor::storage::layoutHasGroup(m_rootNode, m_zoomedGroupId)) m_zoomedGroupId.clear();
    } else {
        initEmptyLayout();
        stashActiveWorkspaceState();
    }
    ++m_layoutRevision;
    saveNow();
    emit activeWorkspaceChanged();
    if (prevZoom != m_zoomedGroupId) emit zoomedGroupChanged();
    emit allTabsChanged();
    emit layoutChanged();
    return true;
}

QStringList WorkspaceLayoutStore::knownWorkspaceIds() const { return m_layoutsByWorkspace.keys(); }
bool WorkspaceLayoutStore::removeWorkspaceLayout(const QString &workspaceId) {
    if (workspaceId.isEmpty() || workspaceId == m_activeWorkspaceId || m_layoutsByWorkspace.remove(workspaceId) == 0) return false;
    saveNow();
    return true;
}
void WorkspaceLayoutStore::toggleZoomGroup(const QString &groupId) {
    const QString target = groupId.trimmed().isEmpty() ? m_activeGroupId : groupId.trimmed();
    if (target.isEmpty()) return;
    if (m_zoomedGroupId == target) m_zoomedGroupId.clear();
    else if (castor::storage::layoutHasGroup(m_rootNode, target)) { m_zoomedGroupId = target; m_activeGroupId = target; }
    else return;
    ++m_layoutRevision; saveNow(); emit zoomedGroupChanged(); emit layoutChanged();
}
bool WorkspaceLayoutStore::promotePreviewTabInternal(const QString &tabId, bool emitAndSave) {
    if (tabId.isEmpty()) return false;
    for (int i = 0; i < m_allTabs.size(); ++i) {
        QVariantMap m = m_allTabs[i].toMap();
        if (m.value(QStringLiteral("id")).toString() != tabId) continue;
        if (!m.value(QStringLiteral("isPreview")).toBool()) return false;
        m.insert(QStringLiteral("isPreview"), false); m_allTabs[i] = m;
        if (emitAndSave) { ++m_layoutRevision; saveNow(); emit allTabsChanged(); emit layoutChanged(); }
        return true;
    }
    return false;
}
bool WorkspaceLayoutStore::promotePreviewTab(const QString &tabId) { return promotePreviewTabInternal(tabId, true); }

QString WorkspaceLayoutStore::openFileTab(const QString &filePath, const QString &title, const QString &groupId, bool preview, const QString &projectPath)
{
    const QString normPath = filePath.isEmpty() ? QString() : QDir::cleanPath(filePath);
    if (normPath.isEmpty()) return QString();
    for (const QVariant &v : m_allTabs) {
        const QVariantMap m = v.toMap();
        if (m.value(QStringLiteral("filePath")).toString() != normPath) continue;
        const QString existingId = m.value(QStringLiteral("id")).toString();
        const QString existingGrp = castor::storage::findLayoutGroupContainingTab(m_rootNode, existingId);
        if (!existingGrp.isEmpty()) {
            const bool promoted = !preview && promotePreviewTabInternal(existingId, false);
            activateTab(existingGrp, existingId);
            if (promoted) emit allTabsChanged();
            return existingId;
        }
    }
    QString destGrp = groupId.isEmpty() ? m_activeGroupId : groupId;
    if (destGrp.isEmpty() || !castor::storage::layoutHasGroup(m_rootNode, destGrp)) destGrp = castor::storage::firstLayoutGroupId(m_rootNode);
    const QString label = title.trimmed().isEmpty() ? QFileInfo(normPath).fileName() : title.trimmed();
    const QString tabId = QStringLiteral("tab_file_%1").arg(++m_nextId);
    const QVariantMap tabMeta{
        {QStringLiteral("id"), tabId}, {QStringLiteral("kind"), QStringLiteral("file")},
        {QStringLiteral("title"), label}, {QStringLiteral("icon"), iconForTab(QStringLiteral("file"), normPath)},
        {QStringLiteral("filePath"), normPath}, {QStringLiteral("sessionId"), QString()},
        {QStringLiteral("projectPath"), projectPath}, {QStringLiteral("isPreview"), preview},
    };
    if (preview && !destGrp.isEmpty()) {
        const QVariantList grpTabIds = castor::storage::findLayoutGroup(m_rootNode, destGrp).value(QStringLiteral("tabIds")).toList();
        for (const QVariant &tv : grpTabIds) {
            const QString candId = tv.toString();
            if (!tabInfo(candId).value(QStringLiteral("isPreview")).toBool()) continue;
            bool replaced = false;
            m_rootNode = castor::storage::replaceTabIdInLayoutGroup(m_rootNode, destGrp, candId, tabId, replaced);
            if (!replaced) continue;
            for (int i = 0; i < m_allTabs.size(); ++i) {
                if (m_allTabs[i].toMap().value(QStringLiteral("id")).toString() == candId) { m_allTabs.removeAt(i); break; }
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
    m_allTabs.append(tabMeta);
    if (destGrp.isEmpty()) { m_rootNode = makeGroup(QStringLiteral("grp-1"), QVariantList{tabId}, tabId); destGrp = QStringLiteral("grp-1"); }
    else { bool added = false; m_rootNode = castor::storage::addTabToLayoutGroup(m_rootNode, destGrp, tabId, added); }
    m_activeGroupId = destGrp;
    ++m_layoutRevision;
    saveNow();
    emit allTabsChanged();
    emit layoutChanged();
    return tabId;
}

QString WorkspaceLayoutStore::findOrFocusSessionTab(const QString &sessionId)
{
    if (sessionId.isEmpty()) return QString();
    for (const QVariant &v : m_allTabs) {
        const QVariantMap m = v.toMap();
        if (m.value(QStringLiteral("sessionId")).toString() != sessionId) continue;
        const QString existingId = m.value(QStringLiteral("id")).toString();
        const QString existingGrp = castor::storage::findLayoutGroupContainingTab(m_rootNode, existingId);
        if (!existingGrp.isEmpty()) {
            if (!m_zoomedGroupId.isEmpty() && m_zoomedGroupId != existingGrp) {
                m_zoomedGroupId.clear();
                emit zoomedGroupChanged();
            }
            activateTab(existingGrp, existingId);
            return existingId;
        }
    }
    return QString();
}

QString WorkspaceLayoutStore::openTab(const QString &kind,
                                      const QString &title,
                                      const QString &filePath,
                                      const QString &sessionId,
                                      const QString &projectPath,
                                      const QString &targetGroupId)
{
    const QString normPath = filePath.isEmpty() ? QString() : QDir::cleanPath(filePath);
    if (!normPath.isEmpty()) return openFileTab(normPath, title, targetGroupId, false, projectPath);
    if (kind == QLatin1String("chat") && !sessionId.isEmpty()) {
        const QString existing = findOrFocusSessionTab(sessionId);
        if (!existing.isEmpty()) return existing;
    }
    const int n = ++m_nextId;
    const QString tabId = (kind == QLatin1String("terminal"))
        ? QStringLiteral("term_%1").arg(n)
        : QStringLiteral("tab_%1_%2").arg(kind).arg(n);
    QString label = title.trimmed();
    if (label.isEmpty()) {
        label = (kind == QLatin1String("terminal")) ? QStringLiteral("pwsh 7")
              : (kind == QLatin1String("chat")) ? QStringLiteral("Codex")
              : QStringLiteral("Untitled");
    }
    m_allTabs.append(QVariantMap{
        {QStringLiteral("id"), tabId}, {QStringLiteral("kind"), kind}, {QStringLiteral("title"), label},
        {QStringLiteral("icon"), iconForTab(kind, normPath)}, {QStringLiteral("filePath"), normPath},
        {QStringLiteral("sessionId"), sessionId}, {QStringLiteral("projectPath"), projectPath},
        {QStringLiteral("isPreview"), false},
    });
    QString destGrp = targetGroupId.isEmpty() ? m_activeGroupId : targetGroupId;
    if (destGrp.isEmpty() || !castor::storage::layoutHasGroup(m_rootNode, destGrp)) {
        destGrp = castor::storage::firstLayoutGroupId(m_rootNode);
    }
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

void WorkspaceLayoutStore::activateTab(const QString &groupId, const QString &tabId) {
    if (groupId.isEmpty() || tabId.isEmpty() || !castor::storage::layoutHasGroup(m_rootNode, groupId)) return;
    m_rootNode = castor::storage::setLayoutGroupActiveTab(m_rootNode, groupId, tabId);
    m_activeGroupId = groupId; ++m_layoutRevision; saveNow(); emit layoutChanged();
}
void WorkspaceLayoutStore::closeTab(const QString &tabId) {
    if (tabId.isEmpty()) return;
    const bool isSplit = (m_rootNode.value(QStringLiteral("type")).toString() == QLatin1String("split"));
    bool removed = false;
    QVariantMap nextRoot = castor::storage::removeTabFromLayoutTree(m_rootNode, tabId, isSplit, removed);
    if (!removed) return;
    m_rootNode = nextRoot.isEmpty() ? makeGroup(QStringLiteral("grp-1"), QVariantList{}, QString()) : nextRoot;
    for (int i = 0; i < m_allTabs.size(); ++i) {
        if (m_allTabs[i].toMap().value(QStringLiteral("id")).toString() == tabId) { m_allTabs.removeAt(i); break; }
    }
    if (!castor::storage::layoutHasGroup(m_rootNode, m_activeGroupId)) m_activeGroupId = castor::storage::firstLayoutGroupId(m_rootNode);
    sanitizeZoomedGroup();
    const bool clearedDirty = m_dirtyTabs.remove(tabId);
    if (clearedDirty) ++m_dirtyRevision;
    ++m_layoutRevision; saveNow();
    if (clearedDirty) emit dirtyTabsChanged();
    emit allTabsChanged(); emit layoutChanged();
}

void WorkspaceLayoutStore::moveOrSplitTab(const QString &tabId, const QString &targetGroupId, const QString &zone)
{
    if (tabId.isEmpty() || targetGroupId.isEmpty() || !castor::storage::layoutHasGroup(m_rootNode, targetGroupId)) return;
    const QString sourceGroupId = castor::storage::findLayoutGroupContainingTab(m_rootNode, tabId);
    if (sourceGroupId.isEmpty()) return;
    const int sourceTabCount = castor::storage::findLayoutGroup(m_rootNode, sourceGroupId).value(QStringLiteral("tabIds")).toList().size();
    if (zone == QLatin1String("center")) {
        if (sourceGroupId == targetGroupId) { activateTab(targetGroupId, tabId); return; }
        bool removed = false;
        QVariantMap nextRoot = castor::storage::removeTabFromLayoutTree(m_rootNode, tabId, true, removed);
        if (!removed) return;
        if (nextRoot.isEmpty()) nextRoot = makeGroup(targetGroupId, QVariantList{tabId}, tabId);
        else {
            bool added = false;
            nextRoot = castor::storage::addTabToLayoutGroup(nextRoot, targetGroupId, tabId, added);
            if (!added) return;
        }
        m_rootNode = nextRoot;
        m_activeGroupId = targetGroupId;
        sanitizeZoomedGroup();
        ++m_layoutRevision;
        saveNow();
        emit layoutChanged();
        return;
    }
    if (sourceGroupId == targetGroupId && sourceTabCount <= 1) return;
    const QString orientation = (zone == QLatin1String("top") || zone == QLatin1String("bottom"))
        ? QStringLiteral("vertical") : QStringLiteral("horizontal");
    const bool placeFirst = (zone == QLatin1String("left") || zone == QLatin1String("top"));
    bool removed = false;
    QVariantMap withoutTab = castor::storage::removeTabFromLayoutTree(m_rootNode, tabId, true, removed);
    if (!removed || withoutTab.isEmpty()) return;
    const QString newGroupId = QStringLiteral("grp-%1").arg(++m_nextId);
    const QVariantMap newGroup = makeGroup(newGroupId, QVariantList{tabId}, tabId);
    bool wrapped = false;
    QVariantMap nextRoot = castor::storage::wrapLayoutGroupInSplit(withoutTab, targetGroupId, orientation, placeFirst, newGroup, m_nextId, wrapped);
    if (!wrapped) {
        const QString splitId = QStringLiteral("spl-%1").arg(++m_nextId);
        nextRoot = placeFirst ? makeSplit(splitId, orientation, 0.5, newGroup, withoutTab)
                              : makeSplit(splitId, orientation, 0.5, withoutTab, newGroup);
    }
    m_rootNode = nextRoot;
    m_activeGroupId = newGroupId;
    sanitizeZoomedGroup();
    ++m_layoutRevision;
    saveNow();
    emit layoutChanged();
}

QString WorkspaceLayoutStore::splitGroupNewTab(const QString &groupId,
                                               const QString &orientation,
                                               const QString &kind,
                                               const QString &projectPath)
{
    QString targetGrp = groupId.isEmpty() ? m_activeGroupId : groupId;
    if (targetGrp.isEmpty() || !castor::storage::layoutHasGroup(m_rootNode, targetGrp)) {
        targetGrp = castor::storage::firstLayoutGroupId(m_rootNode);
    }
    if (castor::storage::findLayoutGroup(m_rootNode, targetGrp).value(QStringLiteral("tabIds")).toList().isEmpty()) {
        return openTab(kind, QString(), QString(), QString(), projectPath, targetGrp);
    }
    const int n = ++m_nextId;
    const QString tabId = (kind == QLatin1String("terminal"))
        ? QStringLiteral("term_%1").arg(n) : QStringLiteral("tab_%1_%2").arg(kind).arg(n);
    const QString label = (kind == QLatin1String("terminal")) ? QStringLiteral("pwsh 7") : QStringLiteral("Codex");
    m_allTabs.append(QVariantMap{
        {QStringLiteral("id"), tabId}, {QStringLiteral("kind"), kind}, {QStringLiteral("title"), label},
        {QStringLiteral("icon"), iconForTab(kind, QString())}, {QStringLiteral("filePath"), QString()},
        {QStringLiteral("sessionId"), QString()}, {QStringLiteral("projectPath"), projectPath},
        {QStringLiteral("isPreview"), false},
    });
    const QString newGroupId = QStringLiteral("grp-%1").arg(++m_nextId);
    const QVariantMap newGroup = makeGroup(newGroupId, QVariantList{tabId}, tabId);
    const QString orient = (orientation == QLatin1String("vertical")) ? QStringLiteral("vertical") : QStringLiteral("horizontal");
    bool wrapped = false;
    m_rootNode = castor::storage::wrapLayoutGroupInSplit(m_rootNode, targetGrp, orient, false, newGroup, m_nextId, wrapped);
    m_activeGroupId = newGroupId;
    ++m_layoutRevision;
    saveNow();
    emit allTabsChanged();
    emit layoutChanged();
    return tabId;
}

void WorkspaceLayoutStore::setSplitRatio(const QString &splitId, double ratio) {
    if (splitId.isEmpty()) return;
    m_rootNode = castor::storage::updateLayoutSplitRatio(m_rootNode, splitId, ratio);
    scheduleSave();
}
void WorkspaceLayoutStore::updateTabTitle(const QString &tabId, const QString &title) {
    if (tabId.isEmpty() || title.trimmed().isEmpty()) return;
    for (int i = 0; i < m_allTabs.size(); ++i) {
        QVariantMap m = m_allTabs[i].toMap();
        if (m.value(QStringLiteral("id")).toString() != tabId) continue;
        if (m.value(QStringLiteral("title")).toString() == title.trimmed()) return;
        m.insert(QStringLiteral("title"), title.trimmed());
        m_allTabs[i] = m; saveNow(); emit allTabsChanged(); emit layoutChanged();
        return;
    }
}

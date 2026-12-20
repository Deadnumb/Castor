// Qt-level unit tests for ProjectStore v1->v2 migration and WorkspaceLayoutStore
// multi-workspace isolation, preview tab replacement/promotion, and group zoom.
#include "core/storage/project_store.h"
#include "core/storage/workspace_layout.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <cstdio>

#define WS_CHECK(cond)                                                           \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            return 1;                                                            \
        }                                                                        \
    } while (0)

int runWorkspaceCoreQtTests()
{
    QTemporaryDir tempDir;
    WS_CHECK(tempDir.isValid());
    const QString dataDir = tempDir.path();
    const QString repoDir = QDir(dataDir).filePath(QStringLiteral("repo"));
    WS_CHECK(QDir().mkpath(repoDir));

    // 1. ProjectStore v1 -> v2 migration auto-ensures ws-<projectId>-main.
    QFile pf(QDir(dataDir).filePath(QStringLiteral("projects.json")));
    WS_CHECK(pf.open(QIODevice::WriteOnly | QIODevice::Truncate));
    const QByteArray v1Json = QStringLiteral(
        "{\n"
        "  \"version\": 1,\n"
        "  \"activeProjectId\": \"proj_demo\",\n"
        "  \"activeSessionId\": \"\",\n"
        "  \"projects\": [\n"
        "    { \"id\": \"proj_demo\", \"name\": \"Demo\", \"path\": \"%1\", \"colorIndex\": 0, \"sessions\": [] }\n"
        "  ]\n"
        "}\n")
        .arg(repoDir)
        .toUtf8();
    pf.write(v1Json);
    pf.close();

    ProjectStore projects(dataDir);
    projects.load();
    const QString mainWsId = QStringLiteral("ws-proj_demo-main");
    WS_CHECK(projects.activeProjectId() == QLatin1String("proj_demo"));
    WS_CHECK(projects.activeWorkspaceId() == mainWsId);
    WS_CHECK(projects.projectWorkspaces(QStringLiteral("proj_demo")).size() == 1);
    WS_CHECK(projects.findWorkspace(mainWsId).value(QStringLiteral("isDefault")).toBool());
    WS_CHECK(!projects.removeWorkspace(mainWsId));

    const QString featWsId = projects.createWorkspace(QStringLiteral("proj_demo"), QStringLiteral("feat/ws"), repoDir, QStringLiteral("feat/ws"));
    WS_CHECK(!featWsId.isEmpty());
    WS_CHECK(projects.projectWorkspaces(QStringLiteral("proj_demo")).size() == 2);
    WS_CHECK(projects.setActiveWorkspace(featWsId));
    WS_CHECK(projects.activeWorkspaceId() == featWsId);
    WS_CHECK(projects.removeWorkspace(featWsId));
    WS_CHECK(projects.activeWorkspaceId() == mainWsId);

    // 2. Legacy single-tree workspace-layout.json migrates cleanly.
    QFile lf(QDir(dataDir).filePath(QStringLiteral("workspace-layout.json")));
    WS_CHECK(lf.open(QIODevice::WriteOnly | QIODevice::Truncate));
    lf.write(
        "{\n"
        "  \"version\": 2,\n"
        "  \"skin\": \"dark\",\n"
        "  \"uiScale\": 1.0,\n"
        "  \"sidebarCollapsed\": false,\n"
        "  \"rightSidebarOpen\": true,\n"
        "  \"worktreesEnabled\": false,\n"
        "  \"activeGroupId\": \"grp-1\",\n"
        "  \"rootNode\": { \"type\": \"group\", \"id\": \"grp-1\", \"tabIds\": [\"tab_chat_21\"], \"activeTabId\": \"tab_chat_21\" },\n"
        "  \"allTabs\": [\n"
        "    { \"id\": \"tab_chat_21\", \"kind\": \"chat\", \"title\": \"Migrated\", \"sessionId\": \"sess_mig\" }\n"
        "  ]\n"
        "}\n");
    lf.close();

    WorkspaceLayoutStore layout(dataDir);
    WS_CHECK(layout.allTabs().size() == 1);
    WS_CHECK(layout.findOrFocusSessionTab(QStringLiteral("sess_mig")) == QLatin1String("tab_chat_21"));

    // 3. Per-workspace layout isolation and round-trip switch.
    WS_CHECK(layout.switchWorkspace(QStringLiteral("ws-a")));
    const QString tabA = layout.openTab(QStringLiteral("terminal"), QStringLiteral("A-Term"));
    WS_CHECK(layout.allTabs().size() == 1);

    WS_CHECK(layout.switchWorkspace(QStringLiteral("ws-b")));
    WS_CHECK(layout.allTabs().isEmpty());
    const QString tabB = layout.openTab(QStringLiteral("chat"), QStringLiteral("B-Chat"), QString(), QStringLiteral("sess_b"));
    WS_CHECK(layout.allTabs().size() == 1);
    WS_CHECK(layout.findOrFocusSessionTab(QStringLiteral("sess_b")) == tabB);

    WS_CHECK(layout.switchWorkspace(QStringLiteral("ws-a")));
    WS_CHECK(layout.allTabs().size() == 1);
    WS_CHECK(layout.allTabs().first().toMap().value(QStringLiteral("id")).toString() == tabA);

    // 4. Preview tab replacement, promotion, and dirty-edit auto-promotion.
    const QString p1 = layout.openFileTab(QDir(repoDir).filePath(QStringLiteral("one.cpp")), QStringLiteral("one.cpp"), QString(), true, repoDir);
    WS_CHECK(layout.tabInfo(p1).value(QStringLiteral("isPreview")).toBool());
    const QString p2 = layout.openFileTab(QDir(repoDir).filePath(QStringLiteral("two.cpp")), QStringLiteral("two.cpp"), QString(), true, repoDir);
    WS_CHECK(p2 != p1);
    WS_CHECK(layout.tabInfo(p1).isEmpty());
    WS_CHECK(layout.tabInfo(p2).value(QStringLiteral("isPreview")).toBool());
    WS_CHECK(layout.promotePreviewTab(p2));
    WS_CHECK(!layout.tabInfo(p2).value(QStringLiteral("isPreview")).toBool());

    const QString p3 = layout.openFileTab(QDir(repoDir).filePath(QStringLiteral("three.cpp")), QStringLiteral("three.cpp"), QString(), true, repoDir);
    WS_CHECK(layout.tabInfo(p3).value(QStringLiteral("isPreview")).toBool());
    layout.setTabDirty(p3, true);
    WS_CHECK(!layout.tabInfo(p3).value(QStringLiteral("isPreview")).toBool());

    // 5. Group zoom toggle.
    const QString grp = layout.activeGroupId();
    WS_CHECK(layout.zoomedGroupId().isEmpty());
    layout.toggleZoomGroup(grp);
    WS_CHECK(layout.zoomedGroupId() == grp);
    WS_CHECK(layout.isGroupZoomed());
    layout.toggleZoomGroup(grp);
    WS_CHECK(layout.zoomedGroupId().isEmpty());
    WS_CHECK(!layout.isGroupZoomed());

    // 6. Atomic panel moves, empty-side auto-collapse, focusPanel, and reload persistence.
    WS_CHECK(layout.leftPanels() == QStringList({QStringLiteral("sessions")}));
    WS_CHECK(layout.rightPanels() == QStringList({QStringLiteral("files"), QStringLiteral("git")}));
    layout.movePanel(QStringLiteral("sessions"), QStringLiteral("right"), 0);
    WS_CHECK(layout.leftPanels().isEmpty());
    WS_CHECK(layout.sidebarCollapsed());
    WS_CHECK(layout.activeLeftPanel().isEmpty());
    WS_CHECK(layout.rightPanels() == QStringList({QStringLiteral("sessions"), QStringLiteral("files"), QStringLiteral("git")}));
    WS_CHECK(layout.activeRightPanel() == QLatin1String("sessions"));
    WS_CHECK(layout.rightSidebarOpen());

    layout.focusPanel(QStringLiteral("git"));
    WS_CHECK(layout.activeRightPanel() == QLatin1String("git"));

    layout.movePanel(QStringLiteral("files"), QStringLiteral("left"), -1);
    WS_CHECK(layout.leftPanels() == QStringList({QStringLiteral("files")}));
    WS_CHECK(layout.activeLeftPanel() == QLatin1String("files"));
    WS_CHECK(!layout.sidebarCollapsed());
    layout.saveNow();

    WorkspaceLayoutStore reloaded(dataDir);
    WS_CHECK(reloaded.leftPanels() == QStringList({QStringLiteral("files")}));
    WS_CHECK(reloaded.activeLeftPanel() == QLatin1String("files"));
    WS_CHECK(reloaded.rightPanels() == QStringList({QStringLiteral("sessions"), QStringLiteral("git")}));
    WS_CHECK(reloaded.activeRightPanel() == QLatin1String("git"));

    return 0;
}

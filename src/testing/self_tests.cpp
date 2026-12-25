#include "self_tests.h"

#include "core/storage/async_writer.h"
#include "core/storage/project_store.h"
#include "core/storage/workspace_layout.h"
#include "runtime/drivers/codex_driver.h"
#include "platform/pty/pty_process.h"
#include "app/terminal/terminal_buffer.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QTemporaryDir>
#include <QTextStream>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace castor::testing {

int runHeadlessTerminalSelfTest()
{
    TerminalBuffer buf(100, 30);
    auto pty = createPlatformPty();

    buf.setReplyCallback([&pty](const std::string &r) {
        pty->write(r.data(), r.size());
    });

    auto dumpText = [&buf]() {
        return buf.extractText(0, 0, 99, 29);
    };

    auto waitFor = [&](const QString &needle, int timeoutMs) -> bool {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        while (std::chrono::steady_clock::now() < deadline) {
            if (dumpText().contains(needle)) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        return false;
    };

    if (!pty->start(QString(), QDir::currentPath(), 100, 30,
                    [&buf](const char *d, size_t n) { buf.feed(d, n); },
                    [](int) {})) {
        std::fprintf(stderr, "FAIL: PtyProcess::start failed\n");
        return 1;
    }

    // Wait for the login shell prompt to settle before sending test commands.
    std::this_thread::sleep_for(std::chrono::milliseconds(1800));

    // Verify typing + 3x Backspace (\x7f) + Enter (\r).
    const char *cmd1 = "echo \"CASTOR_BS_OK\"XXX\x7f\x7f\x7f\r";
    pty->write(cmd1, std::strlen(cmd1));
    const bool bsOk = waitFor(QStringLiteral("CASTOR_BS_OK"), 4000) &&
                      !dumpText().contains(QStringLiteral("CASTOR_BS_OKXXX"));

    // Verify Ctrl+C (\x03) interrupts a blocking command cleanly.
    const char *cmd2 = "ping -t 127.0.0.1\r";
    pty->write(cmd2, std::strlen(cmd2));
    std::this_thread::sleep_for(std::chrono::milliseconds(1000));
    pty->sendInterrupt();
    std::this_thread::sleep_for(std::chrono::milliseconds(700));
    const char *cmd3 = "echo \"CASTOR_CTRLC_OK\"\r";
    pty->write(cmd3, std::strlen(cmd3));
    const bool ctrlCOk = waitFor(QStringLiteral("CASTOR_CTRLC_OK"), 4000);

    // Probe installed agent CLIs inside the PTY.
    const char *cmd4 = "codex --version; claude --version\r";
    pty->write(cmd4, std::strlen(cmd4));
    const bool cliOk = waitFor(QStringLiteral("codex-cli"), 5000) ||
                       waitFor(QStringLiteral("Claude Code"), 5000);

    pty->stop();

    QFile f(QDir::temp().filePath(QStringLiteral("castor_selftest_result.txt")));
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
        QTextStream ts(&f);
        ts << "BACKSPACE_TEST=" << (bsOk ? "PASS" : "FAIL") << "\n";
        ts << "CTRL_C_TEST=" << (ctrlCOk ? "PASS" : "FAIL") << "\n";
        ts << "AGENT_CLI_TEST=" << (cliOk ? "PASS" : "FAIL") << "\n";
        ts << "=== SCREEN SNAPSHOT ===\n";
        ts << dumpText() << "\n";
    }

    return (bsOk && ctrlCOk) ? 0 : 2;
}

int runCodexHandshakeSelfTest(const QString &workingDir)
{
    std::string program;
    std::vector<std::string> prefixArgs;
    if (!CodexDriver::resolveCodexInvocation(program, prefixArgs)) {
        std::fprintf(stderr, "FAIL: codex binary not found\n");
        return 1;
    }

    CodexDriver driver;
    std::mutex mu;
    std::condition_variable cv;
    bool done = false;
    bool ok = false;
    std::string tid;
    std::string model;
    std::string errMsg;

    driver.onThreadOpened = [&](const std::string &t, const std::string &m) {
        std::lock_guard<std::mutex> lock(mu);
        if (!done) {
            ok = !t.empty();
            tid = t;
            model = m;
            done = true;
            cv.notify_one();
        }
    };
    driver.onErrorOccurred = [&](const std::string &e) {
        std::lock_guard<std::mutex> lock(mu);
        if (!done) {
            errMsg = e;
            done = true;
            cv.notify_one();
        }
    };

    const QByteArray cwdUtf8 = workingDir.toUtf8();
    if (driver.ensureStarted(std::string(cwdUtf8.constData(), static_cast<std::size_t>(cwdUtf8.size())))) {
        std::unique_lock<std::mutex> lock(mu);
        if (!cv.wait_for(lock, std::chrono::seconds(12), [&]() { return done; })) {
            errMsg = "handshake timed out (12s)";
        }
    }
    driver.stop();

    QByteArray joinedPrefix;
    for (std::size_t i = 0; i < prefixArgs.size(); ++i) {
        if (i > 0) joinedPrefix += ' ';
        joinedPrefix += QByteArray(prefixArgs[i].data(), static_cast<qsizetype>(prefixArgs[i].size()));
    }

    QFile out(QDir::temp().filePath(QStringLiteral("castor_codex_handshake.txt")));
    if (out.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
        QByteArray report;
        report += "OK=" + QByteArray(ok ? "true" : "false") + "\n";
        report += "PROGRAM=" + QByteArray(program.data(), static_cast<qsizetype>(program.size())) + "\n";
        report += "PREFIX_ARGS=" + joinedPrefix + "\n";
        report += "THREAD_ID=" + QByteArray(tid.data(), static_cast<qsizetype>(tid.size())) + "\n";
        report += "MODEL=" + QByteArray(model.data(), static_cast<qsizetype>(model.size())) + "\n";
        report += "ERROR=" + QByteArray(errMsg.data(), static_cast<qsizetype>(errMsg.size())) + "\n";
        out.write(report);
    }

    return ok ? 0 : 2;
}

int runHeadlessQmlCheck(QQmlApplicationEngine &engine, const QUrl &qmlUrl, const QString &logDir)
{
    auto appendLog = [&logDir](const QString &line) {
        QDir().mkpath(logDir);
        QFile f(QDir(logDir).filePath(QStringLiteral("castor_qml.log")));
        if (f.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
            QTextStream ts(&f);
            ts << line << "\n";
        }
    };

    QQmlComponent comp(&engine, qmlUrl);
    if (comp.isError()) {
        for (const auto &err : comp.errors()) {
            appendLog(err.toString());
        }
        return 2;
    }

    QObject *rootObj = comp.create();
    if (!rootObj || comp.isError()) {
        for (const auto &err : comp.errors()) {
            appendLog(err.toString());
        }
        delete rootObj;
        return 3;
    }

    delete rootObj;
    return 0;
}

namespace {

QVariantMap findSessionEntry(const ProjectStore &store, const QString &sessionId)
{
    for (const QVariant &pv : store.projects()) {
        const QVariantMap proj = pv.toMap();
        for (const QVariant &sv : proj.value(QStringLiteral("sessions")).toList()) {
            const QVariantMap sess = sv.toMap();
            if (sess.value(QStringLiteral("id")).toString() == sessionId) return sess;
        }
    }
    return {};
}

} // namespace

// End-to-end exercise of the pure-layout workspace/session registry and the
// split-tree tab APIs. Returns 0 when every invariant holds.
int runWorkspaceLifecycleSelfTest()
{
#define WS_LIFECYCLE_CHECK(cond)                                                           \
    do {                                                                                   \
        if (!(cond)) {                                                                     \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);           \
            return 2;                                                                      \
        }                                                                                  \
    } while (0)

    std::unique_ptr<QCoreApplication> appGuard;
    if (!QCoreApplication::instance()) {
        static int selfTestArgc = 0;
        appGuard = std::make_unique<QCoreApplication>(selfTestArgc, nullptr);
    }

    QTemporaryDir tempDir;
    WS_LIFECYCLE_CHECK(tempDir.isValid());
    const QString dataDir = tempDir.path();
    const QString repoDir = QDir(dataDir).filePath(QStringLiteral("repo"));
    WS_LIFECYCLE_CHECK(QDir().mkpath(repoDir));

    ProjectStore store(dataDir);
    store.load();
    const QString projId = store.openProjectFolder(repoDir);
    WS_LIFECYCLE_CHECK(!projId.isEmpty());
    const QString mainWs = ProjectStore::defaultWorkspaceId(projId);
    WS_LIFECYCLE_CHECK(store.activeWorkspaceId() == mainWs);
    WS_LIFECYCLE_CHECK(store.findWorkspace(mainWs).value(QStringLiteral("isDefault")).toBool());

    // Workspace create: pure layout inheriting the project path, default icon.
    const QString wsA = store.createWorkspace(projId, QStringLiteral("Feature A"));
    WS_LIFECYCLE_CHECK(!wsA.isEmpty() && wsA != mainWs);
    QVariantMap wsMap = store.findWorkspace(wsA);
    WS_LIFECYCLE_CHECK(wsMap.value(QStringLiteral("path")).toString() == repoDir);
    WS_LIFECYCLE_CHECK(wsMap.value(QStringLiteral("iconName")).toString() == QLatin1String("layers"));
    WS_LIFECYCLE_CHECK(!wsMap.value(QStringLiteral("isDefault")).toBool());

    // Workspace rename/settings on any workspace, blank names rejected.
    WS_LIFECYCLE_CHECK(store.renameWorkspace(wsA, QStringLiteral("Feature A2")));
    WS_LIFECYCLE_CHECK(store.findWorkspace(wsA).value(QStringLiteral("name")).toString() == QLatin1String("Feature A2"));
    WS_LIFECYCLE_CHECK(!store.renameWorkspace(wsA, QStringLiteral("   ")));
    WS_LIFECYCLE_CHECK(!store.updateWorkspaceSettings(wsA, QStringLiteral(" "), QString()));
    WS_LIFECYCLE_CHECK(store.updateWorkspaceSettings(wsA, QStringLiteral("Feature A3"), QStringLiteral("rocket")));
    wsMap = store.findWorkspace(wsA);
    WS_LIFECYCLE_CHECK(wsMap.value(QStringLiteral("name")).toString() == QLatin1String("Feature A3"));
    WS_LIFECYCLE_CHECK(wsMap.value(QStringLiteral("iconName")).toString() == QLatin1String("rocket"));
    WS_LIFECYCLE_CHECK(store.renameWorkspace(mainWs, QStringLiteral("Main renamed")));
    WS_LIFECYCLE_CHECK(store.findWorkspace(mainWs).value(QStringLiteral("name")).toString() == QLatin1String("Main renamed"));

    // Session ownership: new sessions bind to the active workspace of their project.
    const ProjectSessionInfo s1 = store.createSession(projId);
    WS_LIFECYCLE_CHECK(!s1.sessionId.isEmpty());
    WS_LIFECYCLE_CHECK(findSessionEntry(store, s1.sessionId).value(QStringLiteral("workspaceId")).toString() == mainWs);
    WS_LIFECYCLE_CHECK(store.setActiveWorkspace(wsA));
    const ProjectSessionInfo s2 = store.createSession(projId);
    WS_LIFECYCLE_CHECK(!s2.sessionId.isEmpty());
    WS_LIFECYCLE_CHECK(findSessionEntry(store, s2.sessionId).value(QStringLiteral("workspaceId")).toString() == wsA);

    // Session rename/move.
    WS_LIFECYCLE_CHECK(store.renameSession(s2.sessionId, QStringLiteral("Review layout")));
    WS_LIFECYCLE_CHECK(findSessionEntry(store, s2.sessionId).value(QStringLiteral("title")).toString() == QLatin1String("Review layout"));
    WS_LIFECYCLE_CHECK(!store.renameSession(s2.sessionId, QStringLiteral("  ")));
    WS_LIFECYCLE_CHECK(store.moveSessionToWorkspace(s1.sessionId, wsA));
    WS_LIFECYCLE_CHECK(findSessionEntry(store, s1.sessionId).value(QStringLiteral("workspaceId")).toString() == wsA);
    WS_LIFECYCLE_CHECK(!store.moveSessionToWorkspace(s1.sessionId, QStringLiteral("ws-missing-x")));

    // Deleting the default workspace promotes the survivor and keeps sessions owned.
    WS_LIFECYCLE_CHECK(store.removeWorkspace(mainWs));
    WS_LIFECYCLE_CHECK(store.projectWorkspaces(projId).size() == 1);
    WS_LIFECYCLE_CHECK(store.activeWorkspaceId() == wsA);
    WS_LIFECYCLE_CHECK(store.findWorkspace(wsA).value(QStringLiteral("isDefault")).toBool());
    WS_LIFECYCLE_CHECK(findSessionEntry(store, s1.sessionId).value(QStringLiteral("workspaceId")).toString() == wsA);

    // Deleting a workspace with deleteSessions removes its sessions outright.
    const QString wsB = store.createWorkspace(projId, QStringLiteral("Feature B"));
    WS_LIFECYCLE_CHECK(!wsB.isEmpty());
    WS_LIFECYCLE_CHECK(store.removeWorkspace(wsA, /*deleteSessions=*/true));
    WS_LIFECYCLE_CHECK(!store.findSession(s1.sessionId).found);
    WS_LIFECYCLE_CHECK(!store.findSession(s2.sessionId).found);
    WS_LIFECYCLE_CHECK(store.activeWorkspaceId() == wsB);
    WS_LIFECYCLE_CHECK(store.projectWorkspaces(projId).size() == 1);

    // Deleting the last workspace yields a fresh default; the old id never returns.
    WS_LIFECYCLE_CHECK(store.removeWorkspace(wsB));
    const QVariantList remaining = store.projectWorkspaces(projId);
    WS_LIFECYCLE_CHECK(remaining.size() == 1);
    const QVariantMap fresh = remaining.first().toMap();
    const QString freshId = fresh.value(QStringLiteral("id")).toString();
    WS_LIFECYCLE_CHECK(freshId != wsB && freshId != wsA && freshId != mainWs);
    WS_LIFECYCLE_CHECK(fresh.value(QStringLiteral("name")).toString() == QStringLiteral("默认工作区"));
    WS_LIFECYCLE_CHECK(fresh.value(QStringLiteral("iconName")).toString() == QLatin1String("layers"));
    WS_LIFECYCLE_CHECK(fresh.value(QStringLiteral("isDefault")).toBool());
    WS_LIFECYCLE_CHECK(store.activeWorkspaceId() == freshId);

    // Persistence reload keeps exactly the surviving workspace, zero resurrection.
    store.save();
    castor::core::sharedAsyncFileWriter().flush();
    ProjectStore reloaded(dataDir);
    reloaded.load();
    const QVariantList after = reloaded.projectWorkspaces(projId);
    WS_LIFECYCLE_CHECK(after.size() == 1);
    WS_LIFECYCLE_CHECK(after.first().toMap().value(QStringLiteral("id")).toString() == freshId);
    WS_LIFECYCLE_CHECK(reloaded.activeWorkspaceId() == freshId);
    const ProjectSessionInfo s3 = reloaded.createSession(projId);
    WS_LIFECYCLE_CHECK(!s3.sessionId.isEmpty());
    WS_LIFECYCLE_CHECK(findSessionEntry(reloaded, s3.sessionId).value(QStringLiteral("workspaceId")).toString() == freshId);

    // Session delete closes the lifecycle.
    WS_LIFECYCLE_CHECK(reloaded.deleteSession(s3.sessionId));
    WS_LIFECYCLE_CHECK(!reloaded.findSession(s3.sessionId).found);
    WS_LIFECYCLE_CHECK(reloaded.activeSessionId().isEmpty());

    // Layout store: strict 1:1 session-tab binding in the active workspace.
    WorkspaceLayoutStore layout(dataDir);
    const QString tab1 = layout.ensureSessionTab(QStringLiteral("sess_1"), QStringLiteral("One"), repoDir);
    WS_LIFECYCLE_CHECK(!tab1.isEmpty());
    WS_LIFECYCLE_CHECK(layout.ensureSessionTab(QStringLiteral("sess_1"), QStringLiteral("One"), repoDir) == tab1);
    WS_LIFECYCLE_CHECK(layout.allTabs().size() == 1);
    const QString grp1 = layout.activeGroupId();

    // Split/move keeps a single tab per session and yields a dedicated group.
    const QString tab2 = layout.splitOrMoveSessionTab(QStringLiteral("sess_2"), QStringLiteral("Two"), repoDir, QStringLiteral("right"));
    WS_LIFECYCLE_CHECK(!tab2.isEmpty() && tab2 != tab1);
    WS_LIFECYCLE_CHECK(layout.allTabs().size() == 2);
    WS_LIFECYCLE_CHECK(layout.splitOrMoveSessionTab(QStringLiteral("sess_2"), QString(), repoDir) == tab2);
    WS_LIFECYCLE_CHECK(layout.allTabs().size() == 2);
    const QString grp2 = layout.groupIdForTab(tab2);
    WS_LIFECYCLE_CHECK(!grp2.isEmpty() && grp2 != grp1);

    // Directional swap exchanges payloads and moves focus with the payload.
    WS_LIFECYCLE_CHECK(layout.swapGroup(grp1, QStringLiteral("right")));
    WS_LIFECYCLE_CHECK(layout.groupIdForTab(tab1) == grp2);
    WS_LIFECYCLE_CHECK(layout.groupIdForTab(tab2) == grp1);
    WS_LIFECYCLE_CHECK(layout.activeGroupId() == grp1);
    // Direct swap by target id restores the original arrangement.
    WS_LIFECYCLE_CHECK(layout.swapGroup(grp1, grp2));
    WS_LIFECYCLE_CHECK(layout.groupIdForTab(tab1) == grp1);
    WS_LIFECYCLE_CHECK(layout.groupIdForTab(tab2) == grp2);
    WS_LIFECYCLE_CHECK(!layout.swapGroup(grp1, QStringLiteral("up")));
    WS_LIFECYCLE_CHECK(!layout.swapGroup(QStringLiteral("grp-nonexistent"), QStringLiteral("right")));

    // Reset collapses the active workspace to one empty leaf group and clears zoom.
    layout.toggleZoomGroup(layout.activeGroupId());
    WS_LIFECYCLE_CHECK(layout.isGroupZoomed());
    WS_LIFECYCLE_CHECK(layout.resetWorkspaceLayout());
    WS_LIFECYCLE_CHECK(layout.allTabs().isEmpty());
    WS_LIFECYCLE_CHECK(layout.rootNode().value(QStringLiteral("type")).toString() == QLatin1String("group"));
    WS_LIFECYCLE_CHECK(layout.rootNode().value(QStringLiteral("id")).toString() == QLatin1String("grp-1"));
    WS_LIFECYCLE_CHECK(layout.zoomedGroupId().isEmpty());

    // closeSessionTabs scrubs the active workspace and stashed workspace layouts.
    layout.switchWorkspace(QStringLiteral("ws-x"));
    WS_LIFECYCLE_CHECK(!layout.ensureSessionTab(QStringLiteral("sess_3"), QStringLiteral("Three"), repoDir).isEmpty());
    layout.switchWorkspace(QStringLiteral("ws-y"));
    layout.closeSessionTabs(QStringLiteral("sess_3"));
    layout.switchWorkspace(QStringLiteral("ws-x"));
    WS_LIFECYCLE_CHECK(layout.findOrFocusSessionTab(QStringLiteral("sess_3")).isEmpty());
    WS_LIFECYCLE_CHECK(layout.allTabs().isEmpty());
    WS_LIFECYCLE_CHECK(!layout.ensureSessionTab(QStringLiteral("sess_4"), QStringLiteral("Four"), repoDir).isEmpty());
    layout.closeSessionTabs(QStringLiteral("sess_4"));
    WS_LIFECYCLE_CHECK(layout.allTabs().isEmpty());

    // Strict 1:1 workspace session sync: materializes missing sessions, prunes stale/duplicates,
    // updates titles in place, preserves terminals, and migrates chat tabs when closing a split.
    layout.switchWorkspace(QStringLiteral("ws-sync"));
    const QString termTab = layout.openTab(QStringLiteral("terminal"), QStringLiteral("pwsh 7"), QString(), QString(), repoDir);
    WS_LIFECYCLE_CHECK(!termTab.isEmpty());
    const QVariantList wsSessions = {
        QVariantMap{{QStringLiteral("id"), QStringLiteral("sa")}, {QStringLiteral("title"), QStringLiteral("Alpha")}, {QStringLiteral("projectPath"), repoDir}, {QStringLiteral("vendor"), QStringLiteral("openai")}},
        QVariantMap{{QStringLiteral("id"), QStringLiteral("sb")}, {QStringLiteral("title"), QStringLiteral("Beta")}, {QStringLiteral("projectPath"), repoDir}, {QStringLiteral("vendor"), QStringLiteral("anthropic")}},
    };
    layout.syncWorkspaceSessionTabs(QStringLiteral("ws-sync"), wsSessions);
    WS_LIFECYCLE_CHECK(layout.allTabs().size() == 3);
    WS_LIFECYCLE_CHECK(layout.activeTabId() == termTab); // does not steal focus from active terminal
    // Idempotent re-sync produces zero duplicates.
    layout.syncWorkspaceSessionTabs(QStringLiteral("ws-sync"), wsSessions);
    WS_LIFECYCLE_CHECK(layout.allTabs().size() == 3);
    // Title rename & session removal keep non-chat terminal intact.
    const QVariantList renamedSessions = {
        QVariantMap{{QStringLiteral("id"), QStringLiteral("sa")}, {QStringLiteral("title"), QStringLiteral("Alpha Renamed")}, {QStringLiteral("projectPath"), repoDir}, {QStringLiteral("vendor"), QStringLiteral("openai")}},
    };
    layout.syncWorkspaceSessionTabs(QStringLiteral("ws-sync"), renamedSessions);
    WS_LIFECYCLE_CHECK(layout.allTabs().size() == 2);
    const QString saTab = layout.findOrFocusSessionTab(QStringLiteral("sa"));
    WS_LIFECYCLE_CHECK(!saTab.isEmpty());
    WS_LIFECYCLE_CHECK(layout.tabInfo(saTab).value(QStringLiteral("title")).toString() == QLatin1String("Alpha Renamed"));
    // Closing a split pane migrates its 1:1 chat tab back to the surviving pane.
    layout.moveOrSplitTab(saTab, layout.activeGroupId(), QStringLiteral("right"));
    const QString rightGrp = layout.groupIdForTab(saTab);
    WS_LIFECYCLE_CHECK(layout.groupCount() == 2 && !rightGrp.isEmpty());
    layout.closeGroup(rightGrp);
    WS_LIFECYCLE_CHECK(layout.groupCount() == 1);
    WS_LIFECYCLE_CHECK(!layout.findOrFocusSessionTab(QStringLiteral("sa")).isEmpty());

    // Unified preview tab ("dummy tab") across files and Git commit diffs:
    // single-click replaces in place; double-click or drag promotes so two diffs coexist side by side.
    layout.switchWorkspace(QStringLiteral("ws-preview"));
    const QString diffA = layout.openPreviewTab(QStringLiteral("git-diff"), QStringLiteral("sha_aaa"), QStringLiteral("aaa · First"), QString(), true, repoDir);
    WS_LIFECYCLE_CHECK(!diffA.isEmpty() && layout.tabInfo(diffA).value(QStringLiteral("isPreview")).toBool());
    const QString diffB = layout.openPreviewTab(QStringLiteral("git-diff"), QStringLiteral("sha_bbb"), QStringLiteral("bbb · Second"), QString(), true, repoDir);
    WS_LIFECYCLE_CHECK(diffB != diffA && layout.allTabs().size() == 1);
    // Double-click promotes diffB to pinned; next single-click diffC opens alongside it.
    WS_LIFECYCLE_CHECK(layout.openPreviewTab(QStringLiteral("git-diff"), QStringLiteral("sha_bbb"), QStringLiteral("bbb · Second"), QString(), false, repoDir) == diffB);
    WS_LIFECYCLE_CHECK(!layout.tabInfo(diffB).value(QStringLiteral("isPreview")).toBool());
    const QString diffC = layout.openPreviewTab(QStringLiteral("git-diff"), QStringLiteral("sha_ccc"), QStringLiteral("ccc · Third"), QString(), true, repoDir);
    WS_LIFECYCLE_CHECK(layout.allTabs().size() == 2 && layout.tabInfo(diffC).value(QStringLiteral("isPreview")).toBool());
    // Dragging a preview tab into a split automatically promotes it to pinned.
    layout.moveOrSplitTab(diffC, layout.activeGroupId(), QStringLiteral("right"));
    WS_LIFECYCLE_CHECK(layout.groupCount() == 2 && !layout.tabInfo(diffC).value(QStringLiteral("isPreview")).toBool());
    // Singleton git-graph deduplicates by repo key.
    const QString gg1 = layout.openPreviewTab(QStringLiteral("git-graph"), repoDir, QStringLiteral("Git Graph"), QString(), false, repoDir);
    const QString gg2 = layout.openPreviewTab(QStringLiteral("git-graph"), repoDir, QStringLiteral("Git Graph"), QString(), true, repoDir);
    WS_LIFECYCLE_CHECK(!gg1.isEmpty() && gg1 == gg2);

    std::fprintf(stdout, "PASS workspace lifecycle suite (workspace/session CRUD + 1:1 sync + preview tabs + swap/ensure/split/reset tabs)\n");
    return 0;
#undef WS_LIFECYCLE_CHECK
}

} // namespace castor::testing

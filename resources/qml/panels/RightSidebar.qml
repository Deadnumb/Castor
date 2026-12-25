import QtQuick
import QtQuick.Layouts
import Castor 1.0
import "../components"
import "../ui"

// Collapsible Secondary Right Sidebar shell mirroring Sidebar.qml horizontally:
// 44px workspace context header (reserving trailing space for window captions) + 36px ActivityPanelStrip.
Rectangle {
    id: rightBar
    objectName: "right_sidebar"
    color: Theme.rightSidebarBg
    clip: true

    property int targetWidth: Theme.rightSidebarWidth
    property var themeRevealHost: null
    property var contextMenuHost: null
    property var panelDragHost: null
    property string activeView: "files"
    property string _fallbackActivePanel: "files"
    property bool _syncingActiveView: false
    property bool _ready: false
    property int workspacesRevision: 0

    readonly property var panelIds: (layoutStore && layoutStore.rightPanels !== undefined)
        ? layoutStore.rightPanels
        : ["files", "git"]
    readonly property string rawActivePanel: (layoutStore && layoutStore.activeRightPanel !== undefined)
        ? layoutStore.activeRightPanel
        : _fallbackActivePanel
    readonly property string activePanelId: {
        const ids = panelIds
        if (!ids || ids.length === 0) return ""
        if (hasPanel(rawActivePanel)) return rawActivePanel
        return String(ids[0])
    }
    readonly property real openProgress: targetWidth > 0 ? Math.max(0.0, Math.min(1.0, width / targetWidth)) : 0.0

    readonly property var activeContext: {
        void rightBar.workspacesRevision
        const projs = agentBridge.projects || []
        const activeProjId = agentBridge.activeProjectId || ""
        const activeWsId = agentBridge.activeWorkspaceId || ""
        let proj = projs.length > 0 ? projs[0] : null
        for (let i = 0; i < projs.length; ++i) {
            if (projs[i] && projs[i].id === activeProjId) {
                proj = projs[i]
                break
            }
        }
        let wsName = "Main"
        let wsIcon = "workspaces"
        if (proj) {
            const wsList = (typeof agentBridge.projectWorkspaces === "function")
                ? agentBridge.projectWorkspaces(proj.id)
                : (proj.workspaces || [])
            if (wsList && wsList.length > 0) {
                let ws = wsList[0]
                for (let j = 0; j < wsList.length; ++j) {
                    if (wsList[j] && wsList[j].id === activeWsId) {
                        ws = wsList[j]
                        break
                    }
                }
                if (ws) {
                    wsName = ws.name || ws.id || wsName
                    wsIcon = ws.iconName || wsIcon
                }
            }
        }
        return {
            projectName: proj ? (proj.name || "Castor") : "Castor",
            workspaceName: wsName,
            iconName: wsIcon
        }
    }

    signal openFolderRequested()
    signal openSessionRequested(string sessionId, string title)
    signal requestCreateWorkspace()
    signal requestCreateWorkspaceInProject(string projectId)
    signal requestNewSession(string projectId)
    signal requestWorkspaceSettings(var projectObj, var wsObj, int sessionCount)
    signal requestDeleteWorkspace(var projectObj, var wsObj, int sessionCount)
    signal openSettingsRequested()
    signal workspaceSelected(string workspaceId)
    signal fileActivated(string title, string filePath)
    signal fileDoubleClicked(string title, string filePath)
    signal openGitGraphRequested()
    signal commitActivated(string commitHash, string shortHash, string subject)
    signal commitDoubleClicked(string commitHash, string shortHash, string subject)
    signal commitSplitRight(string commitHash, string shortHash, string subject)

    Connections {
        target: agentBridge
        ignoreUnknownSignals: true
        function onWorkspacesChanged() { rightBar.workspacesRevision += 1 }
    }

    Component.onCompleted: {
        _syncingActiveView = true
        activeView = activePanelId
        _syncingActiveView = false
        _ready = true
    }

    onActivePanelIdChanged: {
        if (!_ready || activeView === activePanelId) return
        _syncingActiveView = true
        activeView = activePanelId
        _syncingActiveView = false
    }

    onActiveViewChanged: {
        if (!_ready || _syncingActiveView || activeView.length === 0) return
        if (activeView !== activePanelId) {
            activatePanel(activeView)
        }
    }

    function hasPanel(panelId) {
        const ids = panelIds
        if (!ids || !panelId) return false
        for (let i = 0; i < ids.length; ++i) {
            if (String(ids[i]) === panelId) return true
        }
        return false
    }

    function activatePanel(panelId) {
        _fallbackActivePanel = panelId
        if (!_syncingActiveView && activeView !== panelId) {
            _syncingActiveView = true
            activeView = panelId
            _syncingActiveView = false
        }
        if (layoutStore && typeof layoutStore.focusPanel === "function") {
            layoutStore.focusPanel(panelId)
        } else if (layoutStore && layoutStore.activeRightPanel !== undefined) {
            layoutStore.activeRightPanel = panelId
        }
    }

    function movePanelTo(panelId, targetSide, targetIndex) {
        if (layoutStore && typeof layoutStore.movePanel === "function") {
            layoutStore.movePanel(panelId, targetSide, targetIndex)
        }
    }

    // static-divider: resized interactively by SidebarResizeSash (rightSash) in Main.qml
    CastorDivider {
        vertical: true
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        anchors.left: parent.left
    }

    ColumnLayout {
        id: innerRail
        y: 0
        x: 1 + Math.round(16 * (1.0 - rightBar.openProgress))
        width: Math.max(rightBar.targetWidth, rightBar.width) - 1
        height: rightBar.height
        opacity: Math.max(0.0, Math.min(1.0, rightBar.openProgress * 1.35 - 0.15))
        spacing: 0

        // Row 1: 44px mirror header showing active workspace context (no bottom divider).
        Item {
            Layout.fillWidth: true
            Layout.preferredHeight: Theme.topBarHeight

            MouseArea {
                anchors.fill: parent
                z: -1
                onPressed: windowHost.startSystemMove()
                onDoubleClicked: windowHost.toggleMaximizeWindow()
            }

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: Math.round(10 * Theme.uiScale)
                // Reserve clean trailing clearance for pinned CastorWindowCaptions (toggle + Win11 controls).
                anchors.rightMargin: Math.round(148 * Theme.uiScale)
                spacing: Math.round(6 * Theme.uiScale)

                VectorIcon {
                    Layout.preferredWidth: Math.round(14 * Theme.uiScale)
                    Layout.preferredHeight: Math.round(14 * Theme.uiScale)
                    Layout.alignment: Qt.AlignVCenter
                    name: rightBar.activeContext.iconName
                    color: Theme.textSecondary
                }

                Text {
                    objectName: "right_sidebar_workspace_label"
                    Layout.fillWidth: true
                    Layout.alignment: Qt.AlignVCenter
                    text: rightBar.activeContext.projectName + " / " + rightBar.activeContext.workspaceName
                    font.family: Theme.uiFont
                    font.pixelSize: Theme.fontSm
                    font.weight: Font.Medium
                    color: Theme.textSecondary
                    elide: Text.ElideRight
                    maximumLineCount: 1
                    renderType: Text.NativeRendering
                }
            }
        }

        // Row 2: 36px M3 fixed icon strip (bottom hairline aligned pixel-for-pixel at y = 80px).
        ActivityPanelStrip {
            objectName: "right_activity_bar"
            Layout.fillWidth: true
            side: "right"
            panelIds: rightBar.panelIds
            activePanelId: rightBar.activePanelId
            panelDragHost: rightBar.panelDragHost
            contextMenuHost: rightBar.contextMenuHost
            onPanelActivated: function(panelId) { rightBar.activatePanel(panelId) }
            onMovePanelRequested: function(panelId, targetSide, targetIndex) {
                rightBar.movePanelTo(panelId, targetSide, targetIndex)
            }
        }

        // Atomic Panel Container: only panels currently assigned to the right side are mounted.
        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true

            Loader {
                id: sessionsLoader
                anchors.fill: parent
                active: rightBar.hasPanel("sessions")
                visible: active && rightBar.activePanelId === "sessions"
                source: "SidebarSessionsPanel.qml"
                onLoaded: if (item) item.contextMenuHost = Qt.binding(function() { return rightBar.contextMenuHost })
            }

            Connections {
                target: sessionsLoader.item
                ignoreUnknownSignals: true
                function onOpenFolderRequested() { rightBar.openFolderRequested() }
                function onOpenSessionRequested(sessionId, title) { rightBar.openSessionRequested(sessionId, title) }
                function onRequestCreateWorkspace() { rightBar.requestCreateWorkspace() }
                function onRequestCreateWorkspaceInProject(projectId) { rightBar.requestCreateWorkspaceInProject(projectId) }
                function onRequestNewSession(projectId) { rightBar.requestNewSession(projectId) }
                function onRequestWorkspaceSettings(projectObj, wsObj, sessionCount) { rightBar.requestWorkspaceSettings(projectObj, wsObj, sessionCount) }
                function onRequestDeleteWorkspace(projectObj, wsObj, sessionCount) { rightBar.requestDeleteWorkspace(projectObj, wsObj, sessionCount) }
                function onWorkspaceSelected(workspaceId) { rightBar.workspaceSelected(workspaceId) }
            }

            Loader {
                id: filesLoader
                anchors.fill: parent
                active: rightBar.hasPanel("files")
                visible: active && rightBar.activePanelId === "files"
                source: "SidebarFilesPanel.qml"
                onLoaded: if (item) item.contextMenuHost = Qt.binding(function() { return rightBar.contextMenuHost })
            }

            Connections {
                target: filesLoader.item
                ignoreUnknownSignals: true
                function onFileActivated(title, filePath) { rightBar.fileActivated(title, filePath) }
                function onFileDoubleClicked(title, filePath) { rightBar.fileDoubleClicked(title, filePath) }
            }

            Loader {
                id: gitLoader
                anchors.fill: parent
                active: rightBar.hasPanel("git")
                visible: active && rightBar.activePanelId === "git"
                source: "SidebarGitPanel.qml"
                onLoaded: if (item) item.contextMenuHost = Qt.binding(function() { return rightBar.contextMenuHost })
            }

            Connections {
                target: gitLoader.item
                ignoreUnknownSignals: true
                function onFileActivated(title, filePath) { rightBar.fileActivated(title, filePath) }
                function onFileDoubleClicked(title, filePath) { rightBar.fileDoubleClicked(title, filePath) }
                function onOpenGitGraphRequested() { rightBar.openGitGraphRequested() }
                function onCommitActivated(commitHash, shortHash, subject) { rightBar.commitActivated(commitHash, shortHash, subject) }
                function onCommitDoubleClicked(commitHash, shortHash, subject) { rightBar.commitDoubleClicked(commitHash, shortHash, subject) }
                function onCommitSplitRight(commitHash, shortHash, subject) { rightBar.commitSplitRight(commitHash, shortHash, subject) }
                function onFocusFilesRequested() { rightBar.activatePanel("files") }
            }
        }
    }
}

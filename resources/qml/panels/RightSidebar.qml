import QtQuick
import QtQuick.Layouts
import Castor 1.0
import "../ui"

// Collapsible Secondary Right Sidebar shell hosting ActivityPanelStrip and atomic movable panels.
// Inner content keeps targetWidth fixed during width transitions so labels never wrap or jitter.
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

        // Row 1: Right TitleBar drag surface aligned at y = 40px with center TabBar.
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: Theme.topBarHeight
            color: Theme.topBarBg

            MouseArea {
                anchors.fill: parent
                onPressed: windowHost.startSystemMove()
                onDoubleClicked: windowHost.toggleMaximizeWindow()
            }

            CastorDivider {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
            }
        }

        // Row 2: Shared ActivityBar strip matching Left ActivityBar height with draggable atomic icons.
        ActivityPanelStrip {
            objectName: "right_activity_bar"
            Layout.fillWidth: true
            side: "right"
            panelIds: rightBar.panelIds
            activePanelId: rightBar.activePanelId
            showPlaceholders: false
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
                function onFocusFilesRequested() { rightBar.activatePanel("files") }
            }
        }
    }
}

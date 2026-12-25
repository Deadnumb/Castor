import QtQuick
import QtQuick.Layouts
import Castor 1.0
import "../components"
import "../ui"

// Primary Left Sidebar shell owning the brand lockup header, ActivityPanelStrip,
// atomic movable panels, and compact footer. Collapses smoothly as one unit with zero text reflow.
Rectangle {
    id: sidebar
    objectName: "sidebar"
    color: Theme.sidebarBg
    clip: true

    property int targetWidth: Theme.sidebarWidth
    property var themeRevealHost: null
    property var contextMenuHost: null
    property var panelDragHost: null
    property string activeActivity: "sessions"
    property string _fallbackActivePanel: "sessions"
    property bool _ready: false

    readonly property var panelIds: (layoutStore && layoutStore.leftPanels !== undefined)
        ? layoutStore.leftPanels
        : ["sessions"]
    readonly property string rawActivePanel: (layoutStore && layoutStore.activeLeftPanel !== undefined)
        ? layoutStore.activeLeftPanel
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
    signal commitActivated(string commitHash, string shortHash, string subject)
    signal commitDoubleClicked(string commitHash, string shortHash, string subject)
    signal commitSplitRight(string commitHash, string shortHash, string subject)

    Component.onCompleted: _ready = true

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
        activeActivity = panelId
        if (layoutStore && typeof layoutStore.focusPanel === "function") {
            layoutStore.focusPanel(panelId)
        } else if (layoutStore && layoutStore.activeLeftPanel !== undefined) {
            layoutStore.activeLeftPanel = panelId
        }
    }

    function movePanelTo(panelId, targetSide, targetIndex) {
        if (layoutStore && typeof layoutStore.movePanel === "function") {
            layoutStore.movePanel(panelId, targetSide, targetIndex)
        }
    }

    ColumnLayout {
        id: innerRail
        y: 0
        x: Math.round(-16 * (1.0 - sidebar.openProgress))
        width: Math.max(sidebar.targetWidth, sidebar.width)
        height: sidebar.height
        opacity: Math.max(0.0, Math.min(1.0, sidebar.openProgress * 1.35 - 0.15))
        spacing: 0

        // Row 1: 44px brand lockup + collapse trigger (no bottom divider; flows straight into ActivityPanelStrip).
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
                anchors.leftMargin: Math.round(14 * Theme.uiScale)
                anchors.rightMargin: Math.round(6 * Theme.uiScale)
                spacing: Math.round(8 * Theme.uiScale)

                Row {
                    objectName: "brand_logo_icon"
                    Accessible.role: Accessible.Graphic
                    Accessible.name: "Castor"
                    Layout.alignment: Qt.AlignVCenter
                    spacing: Math.round(7 * Theme.uiScale)

                    VectorIcon {
                        width: Math.round(31 * Theme.uiScale)
                        height: Math.round(18 * Theme.uiScale)
                        anchors.verticalCenter: parent.verticalCenter
                        name: "beaverMark"
                        color: Theme.textPrimary
                    }

                    Text {
                        anchors.verticalCenter: parent.verticalCenter
                        text: "Castor"
                        font.family: Theme.uiFont
                        font.pixelSize: Math.round(16 * Theme.uiScale)
                        font.weight: Font.Bold
                        font.letterSpacing: -0.35
                        color: Theme.textPrimary
                        renderType: Text.NativeRendering
                    }
                }

                Item { Layout.fillWidth: true }

                CastorIconButton {
                    objectName: "btn_collapse_sidebar"
                    accessibleName: "Collapse Sidebar"
                    tooltipText: "收起侧栏"
                    tooltipShortcut: "Ctrl+B"
                    iconName: "menuOpen"
                    iconSize: Math.round(17 * Theme.uiScale)
                    implicitWidth: Math.round(28 * Theme.uiScale)
                    implicitHeight: Math.round(28 * Theme.uiScale)
                    Layout.alignment: Qt.AlignVCenter
                    onClicked: layoutStore.sidebarCollapsed = true
                }
            }
        }

        // Row 2: 36px M3 fixed icon strip (bottom hairline aligned at y = 80px with RightSidebar).
        ActivityPanelStrip {
            objectName: "left_activity_bar"
            Layout.fillWidth: true
            side: "left"
            panelIds: sidebar.panelIds
            activePanelId: sidebar.activePanelId
            panelDragHost: sidebar.panelDragHost
            contextMenuHost: sidebar.contextMenuHost
            onPanelActivated: function(panelId) { sidebar.activatePanel(panelId) }
            onMovePanelRequested: function(panelId, targetSide, targetIndex) {
                sidebar.movePanelTo(panelId, targetSide, targetIndex)
            }
        }

        // Atomic Panel Container: only panels currently assigned to the left side are mounted.
        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true

            Loader {
                id: sessionsLoader
                anchors.fill: parent
                active: sidebar.hasPanel("sessions")
                visible: active && sidebar.activePanelId === "sessions"
                source: "SidebarSessionsPanel.qml"
                onLoaded: if (item) item.contextMenuHost = Qt.binding(function() { return sidebar.contextMenuHost })
            }

            Connections {
                target: sessionsLoader.item
                ignoreUnknownSignals: true
                function onOpenFolderRequested() { sidebar.openFolderRequested() }
                function onOpenSessionRequested(sessionId, title) { sidebar.openSessionRequested(sessionId, title) }
                function onRequestCreateWorkspace() { sidebar.requestCreateWorkspace() }
                function onRequestCreateWorkspaceInProject(projectId) { sidebar.requestCreateWorkspaceInProject(projectId) }
                function onRequestNewSession(projectId) { sidebar.requestNewSession(projectId) }
                function onRequestWorkspaceSettings(projectObj, wsObj, sessionCount) { sidebar.requestWorkspaceSettings(projectObj, wsObj, sessionCount) }
                function onRequestDeleteWorkspace(projectObj, wsObj, sessionCount) { sidebar.requestDeleteWorkspace(projectObj, wsObj, sessionCount) }
                function onWorkspaceSelected(workspaceId) { sidebar.workspaceSelected(workspaceId) }
            }

            Loader {
                id: filesLoader
                anchors.fill: parent
                active: sidebar.hasPanel("files")
                visible: active && sidebar.activePanelId === "files"
                source: "SidebarFilesPanel.qml"
                onLoaded: if (item) item.contextMenuHost = Qt.binding(function() { return sidebar.contextMenuHost })
            }

            Connections {
                target: filesLoader.item
                ignoreUnknownSignals: true
                function onFileActivated(title, filePath) { sidebar.fileActivated(title, filePath) }
                function onFileDoubleClicked(title, filePath) { sidebar.fileDoubleClicked(title, filePath) }
            }

            Loader {
                id: gitLoader
                anchors.fill: parent
                active: sidebar.hasPanel("git")
                visible: active && sidebar.activePanelId === "git"
                source: "SidebarGitPanel.qml"
                onLoaded: if (item) item.contextMenuHost = Qt.binding(function() { return sidebar.contextMenuHost })
            }

            Connections {
                target: gitLoader.item
                ignoreUnknownSignals: true
                function onFileActivated(title, filePath) { sidebar.fileActivated(title, filePath) }
                function onFileDoubleClicked(title, filePath) { sidebar.fileDoubleClicked(title, filePath) }
                function onOpenGitGraphRequested() { sidebar.openGitGraphRequested() }
                function onCommitActivated(commitHash, shortHash, subject) { sidebar.commitActivated(commitHash, shortHash, subject) }
                function onCommitDoubleClicked(commitHash, shortHash, subject) { sidebar.commitDoubleClicked(commitHash, shortHash, subject) }
                function onCommitSplitRight(commitHash, shortHash, subject) { sidebar.commitSplitRight(commitHash, shortHash, subject) }
                function onFocusFilesRequested() { sidebar.activatePanel("files") }
            }
        }

        // static-divider: fixed 38px sidebar action footer strip
        CastorDivider { Layout.fillWidth: true; soft: true }

        // SidebarFooter: compact settings gear + circular-ripple theme toggle.
        Item {
            Layout.fillWidth: true
            Layout.preferredHeight: Math.round(38 * Theme.uiScale)

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: Math.round(8 * Theme.uiScale)
                anchors.rightMargin: Math.round(8 * Theme.uiScale)
                spacing: Math.round(4 * Theme.uiScale)

                CastorIconButton {
                    objectName: "btn_open_settings"
                    accessibleName: "Preferences"
                    tooltipText: "设置"
                    iconName: "settings"
                    onClicked: sidebar.openSettingsRequested()
                }

                CastorIconButton {
                    id: skinToggleBtn
                    objectName: "btn_theme_cycle"
                    accessibleName: "Toggle Skin"
                    tooltipText: "切换深浅主题"
                    tooltipShortcut: "Ctrl+T"
                    iconName: Theme.dark ? "sun" : "moon"
                    onClicked: {
                        const nextSkin = Theme.dark ? "light" : "dark"
                        if (sidebar.themeRevealHost && sidebar.themeRevealHost.overlayRoot) {
                            const pt = skinToggleBtn.mapToItem(sidebar.themeRevealHost.overlayRoot, skinToggleBtn.width * 0.5, skinToggleBtn.height * 0.5)
                            sidebar.themeRevealHost.requestSkinChange(nextSkin, pt.x, pt.y)
                        } else {
                            layoutStore.skin = nextSkin
                        }
                    }
                }

                Item { Layout.fillWidth: true }
            }
        }
    }

    // static-divider: resized interactively by SidebarResizeSash (leftSash) in Main.qml
    CastorDivider {
        vertical: true
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        anchors.right: parent.right
    }
}

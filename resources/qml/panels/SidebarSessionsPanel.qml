import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Castor 1.0
import "../components"
import "../ui"

// Reusable Project -> Workspace -> Agent Session navigation tree mountable in either sidebar.
// Every workspace owns an expandable session subtree and exposes inline rename, settings,
// and deletion through its context menu.
Item {
    id: panel
    objectName: "panel_sessions_view"

    property var contextMenuHost: null
    property bool projectsExpanded: true
    property var collapsedProjects: ({})
    property var expandedWorkspaces: ({})
    property string renamingWsId: ""
    property string renamingSessionId: ""
    property int workspacesRevision: 0

    signal openFolderRequested()
    signal openSessionRequested(string sessionId, string title)
    signal requestCreateWorkspace()
    signal requestCreateWorkspaceInProject(string projectId)
    signal requestNewSession(string projectId)
    signal requestWorkspaceSettings(var projectObj, var wsObj, int sessionCount)
    signal requestDeleteWorkspace(var projectObj, var wsObj, int sessionCount)
    signal workspaceSelected(string workspaceId)

    Connections {
        target: agentBridge
        ignoreUnknownSignals: true
        function onWorkspacesChanged() { panel.workspacesRevision += 1 }
    }

    function isProjectCollapsed(projectId) {
        return Boolean(collapsedProjects[projectId])
    }

    function toggleProjectCollapsed(projectId) {
        const next = Object.assign({}, collapsedProjects)
        next[projectId] = !next[projectId]
        collapsedProjects = next
    }

    function isWsExpanded(wsId) {
        if (expandedWorkspaces[wsId] !== undefined) return Boolean(expandedWorkspaces[wsId])
        return agentBridge.activeWorkspaceId === wsId
    }

    function setWsExpanded(wsId, on) {
        const next = Object.assign({}, expandedWorkspaces)
        next[wsId] = on
        expandedWorkspaces = next
    }

    function toggleWsExpanded(wsId) {
        panel.setWsExpanded(wsId, !panel.isWsExpanded(wsId))
    }

    function activateWorkspace(wsId) {
        agentBridge.setActiveWorkspace(wsId)
        panel.workspaceSelected(wsId)
    }

    function workspacesForProject(proj) {
        // Touch workspacesRevision so Q_INVOKABLE results refresh whenever workspaces change.
        void panel.workspacesRevision
        if (!proj || !proj.id) return []
        if (typeof agentBridge.projectWorkspaces === "function") {
            const list = agentBridge.projectWorkspaces(proj.id)
            if (list && list.length !== undefined) return list
        }
        return proj.workspaces ? proj.workspaces : []
    }

    // Sessions bind to a workspace by explicit id; untagged sessions stay attached to the default one.
    function sessionBelongsToWorkspace(sess, wsObj, projectWorkspaces) {
        if (!sess || !wsObj) return false
        const sessWsId = (sess.workspaceId || "").trim()
        if (sessWsId.length > 0) return sessWsId === wsObj.id
        return Boolean(wsObj.isDefault)
    }

    function sessionsForWorkspace(proj, wsObj, projectWorkspaces) {
        void panel.workspacesRevision
        const raw = (proj && proj.sessions) ? proj.sessions : []
        const out = []
        for (let i = 0; i < raw.length; ++i) {
            if (panel.sessionBelongsToWorkspace(raw[i], wsObj, projectWorkspaces)) out.push(raw[i])
        }
        return out
    }

    function sessionStatusKind(sess) {
        if (!sess) return ""
        if (sess.live && agentBridge.streaming && agentBridge.activeSessionId === sess.id) {
            return "running"
        }
        const st = (sess.status || "").toLowerCase()
        if (st === "running" || st === "completed" || st === "waiting" || st === "failed") {
            return st
        }
        return ""
    }

    ColumnLayout {
        visible: agentBridge.projects.length === 0
        anchors.centerIn: parent
        width: parent.width - Math.round(28 * Theme.uiScale)
        spacing: Math.round(10 * Theme.uiScale)

        CastorButton {
            objectName: "btn_empty_open_folder"
            Layout.alignment: Qt.AlignHCenter
            text: "打开本地文件夹"
            iconName: "folderPlus"
            variant: "surface"
            onClicked: panel.openFolderRequested()
        }
    }

    Flickable {
        visible: agentBridge.projects.length > 0
        anchors.fill: parent
        clip: true
        contentWidth: width
        contentHeight: treeContainer.implicitHeight + Math.round(18 * Theme.uiScale)
        boundsBehavior: Flickable.StopAtBounds

        ScrollBar.vertical: CastorScrollBar {}

        ColumnLayout {
            id: treeContainer
            x: Math.round(6 * Theme.uiScale)
            y: Math.round(6 * Theme.uiScale)
            width: parent.width - Math.round(12 * Theme.uiScale)
            spacing: Math.round(6 * Theme.uiScale)

            // Full-row click collapses or expands the projects list; '+' stays independent.
            CastorSectionHeader {
                toggleObjectName: "section_projects"
                accessibleName: "Toggle Projects Section"
                Layout.fillWidth: true
                implicitHeight: Math.round(24 * Theme.uiScale)
                expanded: panel.projectsExpanded
                title: "项目"
                titlePixelSize: Theme.fontXs
                titleColor: Theme.textMuted
                chevronSize: Math.round(10 * Theme.uiScale)
                leftMargin: 0
                rightMargin: 0
                innerPadding: Math.round(6 * Theme.uiScale)
                onToggled: panel.projectsExpanded = !panel.projectsExpanded

                CastorIconButton {
                    objectName: "btn_add_project"
                    accessibleName: "Create Workspace"
                    tooltipText: "新建工作区"
                    iconName: "plus"
                    iconSize: Math.round(12 * Theme.uiScale)
                    implicitWidth: Math.round(22 * Theme.uiScale)
                    implicitHeight: Math.round(22 * Theme.uiScale)
                    onClicked: panel.requestCreateWorkspace()
                }
            }

            ColumnLayout {
                visible: panel.projectsExpanded
                Layout.fillWidth: true
                spacing: Math.round(4 * Theme.uiScale)

                Repeater {
                    model: agentBridge.projects
                    delegate: ColumnLayout {
                        id: projGroup
                        required property var modelData
                        readonly property bool isCurrentProj: agentBridge.activeProjectId === modelData.id
                        readonly property bool isCollapsed: panel.isProjectCollapsed(modelData.id)
                        readonly property var projectWorkspaces: panel.workspacesForProject(modelData)
                        readonly property string projectPath: modelData.path || ""

                        Layout.fillWidth: true
                        spacing: 2

                        // Clicking anywhere on the project row collapses/expands it; '+' creates a workspace.
                        Rectangle {
                            objectName: "proj_" + projGroup.modelData.id
                            Layout.fillWidth: true
                            implicitHeight: Theme.rowHeight
                            radius: Theme.radiusControl
                            color: projHover.hovered ? Theme.sidebarHover : "transparent"

                            Behavior on color { ColorAnimation { duration: Theme.motionInstantMs } }

                            Accessible.role: Accessible.ListItem
                            Accessible.name: projGroup.modelData.name

                            HoverHandler {
                                id: projHover
                            }

                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: Math.round(4 * Theme.uiScale)
                                anchors.rightMargin: Math.round(6 * Theme.uiScale)
                                spacing: Math.round(6 * Theme.uiScale)

                                Rectangle {
                                    objectName: "btn_toggle_proj_" + projGroup.modelData.id
                                    Accessible.role: Accessible.Button
                                    Accessible.name: "Toggle Project " + projGroup.modelData.name
                                    Layout.preferredWidth: Math.round(18 * Theme.uiScale)
                                    Layout.preferredHeight: Math.round(18 * Theme.uiScale)
                                    radius: Theme.radiusSm
                                    color: projToggleMa.containsMouse ? Theme.btnHover : "transparent"

                                    VectorIcon {
                                        anchors.centerIn: parent
                                        width: Math.round(10 * Theme.uiScale)
                                        height: Math.round(10 * Theme.uiScale)
                                        name: "chevronRight"
                                        color: Theme.textMuted
                                        rotation: projGroup.isCollapsed ? 0 : 90

                                        Behavior on rotation {
                                            enabled: Theme.motionScale > 0
                                            SpringAnimation {
                                                spring: Theme.springSpatialFast
                                                damping: Theme.springDampingSpatialFast
                                                epsilon: 0.25
                                            }
                                        }
                                    }

                                    MouseArea {
                                        id: projToggleMa
                                        anchors.fill: parent
                                        hoverEnabled: true
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: {
                                            agentBridge.selectProject(projGroup.modelData.id)
                                            panel.toggleProjectCollapsed(projGroup.modelData.id)
                                        }
                                    }
                                }

                                Rectangle {
                                    objectName: "badge_" + projGroup.modelData.id
                                    readonly property int badgeSz: Math.round(20 * Theme.uiScale)
                                    Layout.preferredWidth: badgeSz
                                    Layout.preferredHeight: badgeSz
                                    radius: Theme.radiusSm
                                    color: Theme.projectBadgeBg

                                    Text {
                                        visible: !(projGroup.modelData.iconName && projGroup.modelData.iconName.length > 0)
                                        anchors.centerIn: parent
                                        text: projGroup.modelData.badgeLetter || "?"
                                        font.family: Theme.uiFont
                                        font.pixelSize: Theme.fontXs
                                        font.weight: Font.DemiBold
                                        color: Theme.projectBadgeFg
                                        renderType: Text.NativeRendering
                                    }

                                    VectorIcon {
                                        visible: Boolean(projGroup.modelData.iconName && projGroup.modelData.iconName.length > 0)
                                        anchors.centerIn: parent
                                        width: Math.round(12 * Theme.uiScale)
                                        height: Math.round(12 * Theme.uiScale)
                                        name: projGroup.modelData.iconName || ""
                                        color: Theme.projectBadgeFg
                                        strokeWidth: 1.8
                                    }
                                }

                                Text {
                                    Layout.fillWidth: true
                                    text: projGroup.modelData.name
                                    font.family: Theme.uiFont
                                    font.pixelSize: Theme.fontSm
                                    font.weight: projGroup.isCurrentProj ? Font.DemiBold : Font.Medium
                                    color: projGroup.isCurrentProj ? Theme.textPrimary : Theme.textSecondary
                                    elide: Text.ElideRight
                                    renderType: Text.NativeRendering
                                }

                                CastorIconButton {
                                    objectName: "btn_new_ws_" + projGroup.modelData.id
                                    accessibleName: "New Workspace in " + projGroup.modelData.name
                                    tooltipText: "新建工作区"
                                    iconName: "plus"
                                    iconSize: Math.round(12 * Theme.uiScale)
                                    implicitWidth: Math.round(20 * Theme.uiScale)
                                    implicitHeight: Math.round(20 * Theme.uiScale)
                                    opacity: projHover.hovered ? 1.0 : 0.45
                                    Behavior on opacity { NumberAnimation { duration: Theme.motionInstantMs } }
                                    onClicked: panel.requestCreateWorkspaceInProject(projGroup.modelData.id)
                                }
                            }

                            MouseArea {
                                id: projRowMa
                                anchors.fill: parent
                                z: -1
                                acceptedButtons: Qt.LeftButton | Qt.RightButton
                                cursorShape: Qt.PointingHandCursor
                                onClicked: function(mouse) {
                                    if (mouse.button === Qt.RightButton) {
                                        if (!panel.contextMenuHost) return
                                        const pid = projGroup.modelData.id
                                        const ppath = projGroup.projectPath
                                        const collapsed = projGroup.isCollapsed
                                        panel.contextMenuHost.openContextMenu(projRowMa, mouse.x, mouse.y, [
                                            { id: "proj_new_ws", label: "新建工作区", icon: "plus", action: function() { panel.requestCreateWorkspaceInProject(pid) } },
                                            { id: "proj_new_sess", label: "新建会话", icon: "messageSquare", action: function() { panel.requestNewSession(pid) } },
                                            { id: "proj_open_term", label: "在此目录打开终端", icon: "terminal", enabled: ppath.length > 0, action: function() { layoutStore.openTab("terminal", "pwsh 7", "", "", ppath) } },
                                            { separator: true },
                                            { id: "proj_copy_path", label: "复制项目路径", icon: "copy", enabled: ppath.length > 0, action: function() { agentBridge.copyToClipboard(ppath) } },
                                            { id: "proj_toggle", label: collapsed ? "展开项目" : "折叠项目", icon: "layers", action: function() { panel.toggleProjectCollapsed(pid) } },
                                            { separator: true },
                                            { id: "proj_remove", label: "从列表移除项目", icon: "close", danger: true, action: function() { agentBridge.removeProject(pid) } }
                                        ])
                                        return
                                    }
                                    agentBridge.selectProject(projGroup.modelData.id)
                                    panel.toggleProjectCollapsed(projGroup.modelData.id)
                                }
                            }
                        }

                        // Expanded project subtree: one interactive, expandable workspace per row.
                        ColumnLayout {
                            visible: !projGroup.isCollapsed
                            Layout.fillWidth: true
                            spacing: 2

                            Repeater {
                                model: projGroup.projectWorkspaces
                                delegate: ColumnLayout {
                                    id: wsWrap
                                    required property var modelData
                                    readonly property string wsId: modelData.id || ""
                                    readonly property string wsName: modelData.name || wsId
                                    readonly property string wsPath: modelData.path || projGroup.projectPath
                                    readonly property bool wsActive: agentBridge.activeWorkspaceId === wsWrap.wsId
                                    readonly property bool wsExpanded: panel.isWsExpanded(wsWrap.wsId)
                                    readonly property bool isRenaming: panel.renamingWsId === wsWrap.wsId
                                    readonly property var wsSessions: panel.sessionsForWorkspace(projGroup.modelData, wsWrap.modelData, projGroup.projectWorkspaces)
                                    readonly property int sessCount: wsWrap.wsSessions.length

                                    Layout.fillWidth: true
                                    spacing: 1

                                    Rectangle {
                                        id: wsRow
                                        objectName: "ws_" + wsWrap.wsId
                                        Accessible.role: Accessible.ListItem
                                        Accessible.name: wsWrap.wsName
                                        Layout.fillWidth: true
                                        implicitHeight: Theme.rowHeight
                                        radius: Theme.radiusControl
                                        color: wsWrap.wsActive ? Theme.sidebarActiveBg : (wsHover.hovered ? Theme.sidebarHover : "transparent")
                                        border.width: wsWrap.wsActive ? 1 : 0
                                        border.color: Theme.sidebarActiveBorder

                                        Behavior on color { ColorAnimation { duration: Theme.motionInstantMs } }

                                        HoverHandler {
                                            id: wsHover
                                        }

                                        RowLayout {
                                            anchors.fill: parent
                                            anchors.leftMargin: Math.round(6 * Theme.uiScale)
                                            anchors.rightMargin: Math.round(6 * Theme.uiScale)
                                            spacing: Math.round(6 * Theme.uiScale)

                                            Rectangle {
                                                objectName: "btn_toggle_ws_" + wsWrap.wsId
                                                Accessible.role: Accessible.Button
                                                Accessible.name: wsWrap.wsExpanded ? "Collapse Workspace " + wsWrap.wsName : "Expand Workspace " + wsWrap.wsName
                                                Layout.preferredWidth: Math.round(18 * Theme.uiScale)
                                                Layout.preferredHeight: Math.round(18 * Theme.uiScale)
                                                radius: Theme.radiusSm
                                                color: toggleMa.containsMouse ? Theme.btnHover : "transparent"

                                                Behavior on color { ColorAnimation { duration: Theme.motionInstantMs } }

                                                VectorIcon {
                                                    anchors.centerIn: parent
                                                    width: Math.round(11 * Theme.uiScale)
                                                    height: Math.round(11 * Theme.uiScale)
                                                    name: "chevronRight"
                                                    color: Theme.textMuted
                                                    rotation: wsWrap.wsExpanded ? 90 : 0

                                                    Behavior on rotation {
                                                        enabled: Theme.motionScale > 0
                                                        SpringAnimation {
                                                            spring: Theme.springSpatialFast
                                                            damping: Theme.springDampingSpatialFast
                                                            epsilon: 0.25
                                                        }
                                                    }
                                                }

                                                MouseArea {
                                                    id: toggleMa
                                                    anchors.fill: parent
                                                    hoverEnabled: true
                                                    cursorShape: Qt.PointingHandCursor
                                                    onClicked: panel.toggleWsExpanded(wsWrap.wsId)
                                                }
                                            }

                                            VectorIcon {
                                                Layout.preferredWidth: Math.round(14 * Theme.uiScale)
                                                Layout.preferredHeight: Math.round(14 * Theme.uiScale)
                                                name: wsWrap.modelData.iconName || "layers"
                                                color: wsWrap.wsActive ? Theme.textPrimary : Theme.textSecondary
                                            }

                                            Text {
                                                objectName: "ws_label_" + wsWrap.wsId
                                                visible: !wsWrap.isRenaming
                                                Layout.fillWidth: true
                                                Layout.rightMargin: wsHover.hovered ? Math.round(44 * Theme.uiScale) : 0
                                                text: wsWrap.wsName
                                                font.family: Theme.uiFont
                                                font.pixelSize: Theme.fontSm
                                                font.weight: wsWrap.wsActive ? Font.DemiBold : Font.Medium
                                                color: wsWrap.wsActive ? Theme.textPrimary : Theme.textSecondary
                                                elide: Text.ElideRight
                                                renderType: Text.NativeRendering
                                            }

                                            Rectangle {
                                                id: wsRenameBox
                                                visible: wsWrap.isRenaming
                                                Layout.fillWidth: true
                                                implicitHeight: Math.round(24 * Theme.uiScale)
                                                radius: Theme.radiusSm
                                                color: Theme.inputBg
                                                border.width: 1
                                                border.color: wsRenameInput.activeFocus ? Theme.borderStrong : Theme.border

                                                TextInput {
                                                    id: wsRenameInput
                                                    objectName: "ws_rename_input_" + wsWrap.wsId
                                                    Accessible.role: Accessible.EditableText
                                                    Accessible.name: "Rename Workspace"
                                                    anchors.fill: parent
                                                    anchors.leftMargin: Math.round(6 * Theme.uiScale)
                                                    anchors.rightMargin: Math.round(6 * Theme.uiScale)
                                                    verticalAlignment: TextInput.AlignVCenter
                                                    font.family: Theme.uiFont
                                                    font.pixelSize: Theme.fontSm
                                                    color: Theme.textPrimary
                                                    selectionColor: Theme.accentSelection
                                                    selectedTextColor: Theme.textPrimary
                                                    clip: true
                                                    property bool canceled: false
                                                    text: wsWrap.wsName

                                                    onVisibleChanged: {
                                                        if (visible) {
                                                            canceled = false
                                                            wsRenameInput.text = wsWrap.wsName
                                                            wsRenameInput.selectAll()
                                                            wsRenameInput.forceActiveFocus()
                                                        }
                                                    }
                                                    onActiveFocusChanged: {
                                                        if (!activeFocus && wsWrap.isRenaming) {
                                                            if (canceled) panel.renamingWsId = ""
                                                            else wsRenameInput.commitRename()
                                                        }
                                                    }
                                                    onAccepted: wsRenameInput.commitRename()
                                                    Keys.onEscapePressed: function(event) {
                                                        event.accepted = true
                                                        canceled = true
                                                        panel.renamingWsId = ""
                                                    }

                                                    function commitRename() {
                                                        const trimmed = wsRenameInput.text.trim()
                                                        if (trimmed.length > 0 && trimmed !== wsWrap.wsName) {
                                                            agentBridge.renameWorkspace(wsWrap.wsId, trimmed)
                                                        }
                                                        panel.renamingWsId = ""
                                                    }
                                                }
                                            }

                                            Rectangle {
                                                visible: wsWrap.sessCount > 0 && !wsWrap.isRenaming
                                                opacity: wsHover.hovered ? 0.0 : 1.0
                                                Behavior on opacity { NumberAnimation { duration: Theme.motionInstantMs } }
                                                readonly property int pillH: Math.round(16 * Theme.uiScale)
                                                Layout.preferredHeight: pillH
                                                Layout.preferredWidth: Math.max(pillH, wsCountText.implicitWidth + Math.round(10 * Theme.uiScale))
                                                radius: pillH / 2
                                                color: Theme.sidebarActiveBg

                                                Text {
                                                    id: wsCountText
                                                    anchors.centerIn: parent
                                                    text: String(wsWrap.sessCount)
                                                    font.family: Theme.uiFont
                                                    font.pixelSize: Math.max(10, Theme.fontXs - 1)
                                                    font.weight: Font.Medium
                                                    color: Theme.textSecondary
                                                    renderType: Text.NativeRendering
                                                }
                                            }
                                        }

                                        // Right-pinned hover actions keep constant geometry (no RowLayout reflow or click-steal).
                                        Row {
                                            anchors.right: parent.right
                                            anchors.rightMargin: Math.round(6 * Theme.uiScale)
                                            anchors.verticalCenter: parent.verticalCenter
                                            spacing: Math.round(4 * Theme.uiScale)
                                            visible: !wsWrap.isRenaming
                                            enabled: wsHover.hovered && !wsWrap.isRenaming
                                            opacity: wsHover.hovered ? 1.0 : 0.0
                                            Behavior on opacity { NumberAnimation { duration: Theme.motionInstantMs } }

                                            CastorIconButton {
                                                objectName: "btn_ws_new_sess_" + wsWrap.wsId
                                                accessibleName: "New Session in " + wsWrap.wsName
                                                tooltipText: "新建会话"
                                                iconName: "plus"
                                                iconSize: Math.round(12 * Theme.uiScale)
                                                implicitWidth: Math.round(20 * Theme.uiScale)
                                                implicitHeight: Math.round(20 * Theme.uiScale)
                                                onClicked: {
                                                    panel.activateWorkspace(wsWrap.wsId)
                                                    panel.requestNewSession(projGroup.modelData.id)
                                                }
                                            }

                                            CastorIconButton {
                                                objectName: "btn_ws_settings_" + wsWrap.wsId
                                                accessibleName: "Workspace Settings for " + wsWrap.wsName
                                                tooltipText: "工作区设置"
                                                iconName: "settings"
                                                iconSize: Math.round(12 * Theme.uiScale)
                                                implicitWidth: Math.round(20 * Theme.uiScale)
                                                implicitHeight: Math.round(20 * Theme.uiScale)
                                                onClicked: panel.requestWorkspaceSettings(projGroup.modelData, wsWrap.modelData, wsWrap.sessCount)
                                            }
                                        }

                                        MouseArea {
                                            id: wsRowMa
                                            anchors.fill: parent
                                            z: -1
                                            acceptedButtons: Qt.LeftButton | Qt.RightButton
                                            cursorShape: Qt.PointingHandCursor
                                            onClicked: function(mouse) {
                                                if (mouse.button === Qt.RightButton) {
                                                    if (!panel.contextMenuHost) return
                                                    const wid = wsWrap.wsId
                                                    const wpath = wsWrap.wsPath
                                                    const sessCount = wsWrap.sessCount
                                                    const projObj = projGroup.modelData
                                                    const wsObj = wsWrap.modelData
                                                    const items = [
                                                        { id: "ws_switch", label: "切换工作区", icon: "layers", action: function() { panel.activateWorkspace(wid) } },
                                                        { id: "ws_new_sess", label: "新建会话", icon: "messageSquare", action: function() {
                                                            panel.activateWorkspace(wid)
                                                            panel.requestNewSession(projObj.id)
                                                        } },
                                                        { id: "ws_rename", label: "重命名工作区", icon: "doc", action: function() { panel.renamingWsId = wid } },
                                                        { id: "ws_settings", label: "工作区设置…", icon: "settings", action: function() { panel.requestWorkspaceSettings(projObj, wsObj, sessCount) } },
                                                        { id: "ws_open_term", label: "在此目录打开终端", icon: "terminal", enabled: wpath.length > 0, action: function() { layoutStore.openTab("terminal", "pwsh 7", "", "", wpath) } }
                                                    ]
                                                    items.push({ separator: true })
                                                    items.push({ id: "ws_delete", label: "删除工作区", icon: "close", danger: true, action: function() {
                                                        panel.requestDeleteWorkspace(projObj, wsObj, sessCount)
                                                    } })
                                                    panel.contextMenuHost.openContextMenu(wsRow, mouse.x, mouse.y, items)
                                                    return
                                                }
                                                if (agentBridge.activeWorkspaceId === wsWrap.wsId) {
                                                    panel.toggleWsExpanded(wsWrap.wsId)
                                                } else {
                                                    panel.activateWorkspace(wsWrap.wsId)
                                                    panel.setWsExpanded(wsWrap.wsId, true)
                                                }
                                            }
                                        }
                                    }

                                    // Smoothly clipped session subtree owned by this workspace.
                                    CastorExpandable {
                                        expanded: wsWrap.wsExpanded
                                        Layout.fillWidth: true

                                        ColumnLayout {
                                            width: parent.width
                                            spacing: 1

                                            Repeater {
                                                model: wsWrap.wsSessions
                                                delegate: ColumnLayout {
                                                    id: sessWrap
                                                    required property var modelData
                                                    readonly property string sid: modelData.id || ""
                                                    readonly property string sessTitle: modelData.title || sid
                                                    readonly property bool isRenaming: panel.renamingSessionId === sessWrap.sid

                                                    Layout.fillWidth: true
                                                    spacing: 1

                                                    CastorTreeRow {
                                                        id: sessRow
                                                        visible: !sessWrap.isRenaming
                                                        readonly property var vendor: Theme.vendorMeta(sessWrap.modelData.vendor)
                                                        objectName: "sess_" + sessWrap.sid
                                                        Layout.fillWidth: true
                                                        leftIndent: 44
                                                        iconName: vendor.icon
                                                        iconColor: vendor.color
                                                        statusKind: panel.sessionStatusKind(sessWrap.modelData)
                                                        label: sessWrap.sessTitle
                                                        meta: sessWrap.modelData.updatedAt || ""
                                                        accessibleName: sessWrap.sessTitle
                                                        active: agentBridge.activeSessionId === sessWrap.sid
                                                        onClicked: {
                                                            if (agentBridge.activeWorkspaceId !== wsWrap.wsId) {
                                                                panel.activateWorkspace(wsWrap.wsId)
                                                            }
                                                            agentBridge.selectSession(sessWrap.sid)
                                                            panel.openSessionRequested(sessWrap.sid, sessWrap.sessTitle)
                                                        }
                                                        onContextMenuRequested: function(mx, my) {
                                                            if (!panel.contextMenuHost) return
                                                            const sid = sessWrap.sid
                                                            const title = sessWrap.sessTitle
                                                            const ppath = wsWrap.wsPath.length > 0 ? wsWrap.wsPath : projGroup.projectPath
                                                            const wss = projGroup.projectWorkspaces || []
                                                            const menuItems = [
                                                                { id: "sess_open", label: "打开会话", icon: "messageSquare", action: function() {
                                                                    panel.activateWorkspace(wsWrap.wsId)
                                                                    agentBridge.selectSession(sid)
                                                                    panel.openSessionRequested(sid, title)
                                                                } },
                                                                { id: "sess_split_right", label: "在右侧分屏打开", icon: "splitV", action: function() {
                                                                    panel.activateWorkspace(wsWrap.wsId)
                                                                    layoutStore.splitOrMoveSessionTab(sid, title, ppath, "right")
                                                                } },
                                                                { id: "sess_rename", label: "重命名会话", icon: "doc", action: function() { panel.renamingSessionId = sid } }
                                                            ]
                                                            if (wss.length >= 2) {
                                                                for (let i = 0; i < wss.length; ++i) {
                                                                    const otherWs = wss[i]
                                                                    if (!otherWs || !otherWs.id || otherWs.id === wsWrap.wsId) continue
                                                                    menuItems.push({ id: "sess_move_" + otherWs.id, label: "移至 " + (otherWs.name || ""), icon: "layers", action: function() {
                                                                        agentBridge.moveSessionToWorkspace(sid, otherWs.id)
                                                                    } })
                                                                }
                                                            }
                                                            menuItems.push({ separator: true })
                                                            menuItems.push({ id: "sess_delete", label: "删除会话", icon: "close", danger: true, action: function() {
                                                                layoutStore.closeSessionTabs(sid)
                                                                agentBridge.deleteSession(sid)
                                                            } })
                                                            panel.contextMenuHost.openContextMenu(sessRow, mx, my, menuItems)
                                                        }
                                                    }

                                                    Rectangle {
                                                        id: sessRenameBox
                                                        visible: sessWrap.isRenaming
                                                        Layout.fillWidth: true
                                                        Layout.leftMargin: Math.round(44 * Theme.uiScale)
                                                        Layout.rightMargin: Math.round(8 * Theme.uiScale)
                                                        implicitHeight: Math.round(24 * Theme.uiScale)
                                                        radius: Theme.radiusSm
                                                        color: Theme.inputBg
                                                        border.width: 1
                                                        border.color: sessRenameInput.activeFocus ? Theme.borderStrong : Theme.border

                                                        TextInput {
                                                            id: sessRenameInput
                                                            objectName: "sess_rename_input_" + sessWrap.sid
                                                            Accessible.role: Accessible.EditableText
                                                            Accessible.name: "Rename Session"
                                                            anchors.fill: parent
                                                            anchors.leftMargin: Math.round(6 * Theme.uiScale)
                                                            anchors.rightMargin: Math.round(6 * Theme.uiScale)
                                                            verticalAlignment: TextInput.AlignVCenter
                                                            font.family: Theme.uiFont
                                                            font.pixelSize: Theme.fontSm
                                                            color: Theme.textPrimary
                                                            selectionColor: Theme.accentSelection
                                                            selectedTextColor: Theme.textPrimary
                                                            clip: true
                                                            property bool canceled: false
                                                            text: sessWrap.sessTitle

                                                            onVisibleChanged: {
                                                                if (visible) {
                                                                    canceled = false
                                                                    sessRenameInput.text = sessWrap.sessTitle
                                                                    sessRenameInput.selectAll()
                                                                    sessRenameInput.forceActiveFocus()
                                                                }
                                                            }
                                                            onActiveFocusChanged: {
                                                                if (!activeFocus && sessWrap.isRenaming) {
                                                                    if (canceled) panel.renamingSessionId = ""
                                                                    else sessRenameInput.commitRename()
                                                                }
                                                            }
                                                            onAccepted: sessRenameInput.commitRename()
                                                            Keys.onEscapePressed: function(event) {
                                                                event.accepted = true
                                                                canceled = true
                                                                panel.renamingSessionId = ""
                                                            }

                                                            function commitRename() {
                                                                const trimmed = sessRenameInput.text.trim()
                                                                if (trimmed.length > 0 && trimmed !== sessWrap.sessTitle) {
                                                                    agentBridge.renameSession(sessWrap.sid, trimmed)
                                                                }
                                                                panel.renamingSessionId = ""
                                                            }
                                                        }
                                                    }
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}

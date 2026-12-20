import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Castor 1.0
import "../components"
import "../ui"

// Reusable Project -> Workspace -> Session navigation tree panel mountable in either sidebar.
Item {
    id: panel
    objectName: "panel_sessions_view"

    property var contextMenuHost: null
    property bool projectsExpanded: true
    property var collapsedProjects: ({})
    property int workspacesRevision: 0

    signal openFolderRequested()
    signal openSessionRequested(string sessionId, string title)
    signal requestCreateWorkspace()
    signal requestNewSession(string projectId)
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

    function isNonMainWorktree(worktreeName, projectBranch) {
        const wt = (worktreeName || "").trim()
        if (wt.length === 0) return false
        if (wt === "main" || wt === "master") return false
        if (projectBranch && projectBranch.length > 0 && wt === projectBranch) return false
        return true
    }

    function orderedSessions(proj) {
        const raw = (proj && proj.sessions) ? proj.sessions : []
        const branch = (proj && proj.branch) ? proj.branch : ""
        const mainList = []
        const wtBuckets = ({})
        const wtOrder = []

        for (let i = 0; i < raw.length; ++i) {
            const s = raw[i]
            const wt = (s.worktree || "").trim()
            if (isNonMainWorktree(wt, branch)) {
                if (!wtBuckets[wt]) {
                    wtBuckets[wt] = []
                    wtOrder.push(wt)
                }
                wtBuckets[wt].push(s)
            } else {
                mainList.push(s)
            }
        }

        const result = mainList.slice()
        for (let j = 0; j < wtOrder.length; ++j) {
            const group = wtBuckets[wtOrder[j]]
            for (let k = 0; k < group.length; ++k) {
                result.push(group[k])
            }
        }
        return result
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
                    tooltipText: "创建工作区"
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
                spacing: Math.round(8 * Theme.uiScale)

                Repeater {
                    model: agentBridge.projects
                    delegate: ColumnLayout {
                        id: projGroup
                        required property var modelData
                        readonly property bool isCurrentProj: agentBridge.activeProjectId === modelData.id
                        readonly property bool isCollapsed: panel.isProjectCollapsed(modelData.id)
                        readonly property var projectWorkspaces: panel.workspacesForProject(modelData)
                        readonly property var visibleSessions: panel.orderedSessions(modelData)

                        Layout.fillWidth: true
                        spacing: 2

                        // Clicking anywhere on the project row collapses/expands it; '+' opens New Session.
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

                                CastorIconButton {
                                    objectName: "btn_toggle_proj_" + projGroup.modelData.id
                                    accessibleName: "Toggle Project " + projGroup.modelData.name
                                    iconName: projGroup.isCollapsed ? "chevronRight" : "chevronDown"
                                    iconSize: Math.round(10 * Theme.uiScale)
                                    implicitWidth: Math.round(18 * Theme.uiScale)
                                    implicitHeight: Math.round(18 * Theme.uiScale)
                                    onClicked: {
                                        agentBridge.selectProject(projGroup.modelData.id)
                                        panel.toggleProjectCollapsed(projGroup.modelData.id)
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
                                    objectName: "btn_new_sess_" + projGroup.modelData.id
                                    accessibleName: "New Session in " + projGroup.modelData.name
                                    tooltipText: "新建会话"
                                    iconName: "plus"
                                    iconSize: Math.round(12 * Theme.uiScale)
                                    implicitWidth: Math.round(20 * Theme.uiScale)
                                    implicitHeight: Math.round(20 * Theme.uiScale)
                                    opacity: projHover.hovered ? 1.0 : 0.45
                                    Behavior on opacity { NumberAnimation { duration: Theme.motionInstantMs } }
                                    onClicked: panel.requestNewSession(projGroup.modelData.id)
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
                                        const ppath = projGroup.modelData.path || ""
                                        const collapsed = projGroup.isCollapsed
                                        panel.contextMenuHost.openContextMenu(projRowMa, mouse.x, mouse.y, [
                                            { id: "proj_new_sess", label: "新建会话", icon: "plus", action: function() { panel.requestNewSession(pid) } },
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

                        // Expanded subtree: Workspaces first, then Sessions underneath.
                        ColumnLayout {
                            visible: !projGroup.isCollapsed
                            Layout.fillWidth: true
                            spacing: 2

                            Repeater {
                                model: projGroup.projectWorkspaces
                                delegate: CastorTreeRow {
                                    id: wsRow
                                    required property var modelData
                                    readonly property string wsId: modelData.id || ""
                                    readonly property string wsName: modelData.name || wsId
                                    readonly property string wsPath: modelData.path || projGroup.modelData.path || ""
                                    readonly property string wsBranch: (modelData.branch || "").trim()
                                    readonly property bool isWorktree: Boolean(modelData.worktree && modelData.worktree.length > 0)

                                    objectName: "ws_" + wsId
                                    Layout.fillWidth: true
                                    leftIndent: 22
                                    iconName: isWorktree ? "branch" : "layers"
                                    label: wsName
                                    meta: (wsBranch.length > 0 && wsBranch !== wsName) ? wsBranch : ""
                                    active: agentBridge.activeWorkspaceId === wsId
                                    onClicked: {
                                        agentBridge.setActiveWorkspace(wsRow.wsId)
                                        panel.workspaceSelected(wsRow.wsId)
                                    }
                                    onContextMenuRequested: function(mx, my) {
                                        if (!panel.contextMenuHost) return
                                        const wid = wsRow.wsId
                                        const wpath = wsRow.wsPath
                                        const isDefault = Boolean(wsRow.modelData.isDefault)
                                        const items = [
                                            { id: "ws_switch", label: "切换工作区", icon: "layers", action: function() {
                                                agentBridge.setActiveWorkspace(wid)
                                                panel.workspaceSelected(wid)
                                            } },
                                            { id: "ws_open_term", label: "在此目录打开终端", icon: "terminal", enabled: wpath.length > 0, action: function() { layoutStore.openTab("terminal", "pwsh 7", "", "", wpath) } },
                                            { id: "ws_copy_path", label: "复制工作区路径", icon: "copy", enabled: wpath.length > 0, action: function() { agentBridge.copyToClipboard(wpath) } }
                                        ]
                                        if (!isDefault) {
                                            items.push({ separator: true })
                                            items.push({ id: "ws_remove", label: "移除工作区", icon: "close", danger: true, action: function() { agentBridge.removeWorkspace(wid) } })
                                        }
                                        panel.contextMenuHost.openContextMenu(wsRow, mx, my, items)
                                    }
                                }
                            }

                            Repeater {
                                model: projGroup.visibleSessions
                                delegate: ColumnLayout {
                                    id: sessWrap
                                    required property var modelData
                                    required property int index
                                    readonly property string wtName: (modelData.worktree || "").trim()
                                    readonly property bool isNonMainWt: panel.isNonMainWorktree(wtName, projGroup.modelData.branch || "")
                                    readonly property bool showWtHeader: {
                                        if (!isNonMainWt) return false
                                        if (sessWrap.index === 0) return true
                                        const prev = projGroup.visibleSessions[sessWrap.index - 1]
                                        return ((prev && prev.worktree) ? prev.worktree.trim() : "") !== wtName
                                    }

                                    Layout.fillWidth: true
                                    spacing: 1

                                    RowLayout {
                                        visible: sessWrap.showWtHeader
                                        Layout.fillWidth: true
                                        Layout.leftMargin: Math.round(22 * Theme.uiScale)
                                        Layout.topMargin: sessWrap.index > 0 ? 5 : 2
                                        Layout.bottomMargin: 1
                                        spacing: 5

                                        VectorIcon {
                                            Layout.preferredWidth: Math.round(11 * Theme.uiScale)
                                            Layout.preferredHeight: Math.round(11 * Theme.uiScale)
                                            name: "branch"
                                            color: Theme.textMuted
                                        }

                                        Text {
                                            Layout.fillWidth: true
                                            text: sessWrap.wtName
                                            font.family: Theme.monoFont
                                            font.pixelSize: Theme.fontXs
                                            color: Theme.textSecondary
                                            elide: Text.ElideRight
                                            renderType: Text.NativeRendering
                                        }
                                    }

                                    CastorTreeRow {
                                        id: sessRow
                                        readonly property var vendor: Theme.vendorMeta(sessWrap.modelData.vendor)
                                        objectName: "sess_" + sessWrap.modelData.id
                                        Layout.fillWidth: true
                                        leftIndent: sessWrap.isNonMainWt ? 34 : 26
                                        iconName: vendor.icon
                                        iconColor: vendor.color
                                        statusKind: panel.sessionStatusKind(sessWrap.modelData)
                                        label: sessWrap.modelData.title
                                        meta: sessWrap.modelData.updatedAt || ""
                                        active: agentBridge.activeSessionId === sessWrap.modelData.id
                                        onClicked: {
                                            agentBridge.selectSession(sessWrap.modelData.id)
                                            panel.openSessionRequested(sessWrap.modelData.id, sessWrap.modelData.title)
                                        }
                                        onContextMenuRequested: function(mx, my) {
                                            if (!panel.contextMenuHost) return
                                            const sid = sessWrap.modelData.id
                                            const title = sessWrap.modelData.title || sid
                                            const pid = projGroup.modelData.id
                                            const ppath = projGroup.modelData.path || agentBridge.workspacePath
                                            panel.contextMenuHost.openContextMenu(sessRow, mx, my, [
                                                { id: "sess_open", label: "打开会话", icon: "messageSquare", action: function() {
                                                    agentBridge.selectSession(sid)
                                                    panel.openSessionRequested(sid, title)
                                                } },
                                                { id: "sess_split_right", label: "在右侧分屏打开", icon: "splitV", action: function() {
                                                    agentBridge.selectSession(sid)
                                                    const tid = layoutStore.openTab("chat", title, "", sid, ppath)
                                                    const gid = layoutStore.groupIdForTab(tid)
                                                    if (gid) layoutStore.moveOrSplitTab(tid, gid, "right")
                                                } },
                                                { separator: true },
                                                { id: "sess_copy_id", label: "复制会话 ID", icon: "copy", action: function() { agentBridge.copyToClipboard(sid) } },
                                                { id: "sess_copy_title", label: "复制会话标题", icon: "doc", action: function() { agentBridge.copyToClipboard(title) } },
                                                { separator: true },
                                                { id: "sess_new_here", label: "在此项目新建会话", icon: "plus", action: function() { panel.requestNewSession(pid) } }
                                            ])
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

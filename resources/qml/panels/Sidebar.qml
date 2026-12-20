import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Castor 1.0
import "../components"
import "../ui"

// Primary Sidebar hosting project/session navigation, inline search filtering, and compact preferences.
// Inner content keeps a fixed targetWidth while the outer box animates width for zero text-reflow glide.
Rectangle {
    id: sidebar
    objectName: "sidebar"
    color: Theme.sidebarBg
    clip: true

    property int targetWidth: Theme.sidebarWidth
    property var themeRevealHost: null
    property var contextMenuHost: null
    property bool showPrefsPopup: false
    property string activeActivity: "sessions" // "sessions" | "search" | "automations"
    property string searchQuery: ""
    property bool projectsExpanded: true
    property var collapsedProjects: ({})

    readonly property bool searchOpen: activeActivity === "search"
    readonly property real openProgress: targetWidth > 0 ? Math.max(0.0, Math.min(1.0, width / targetWidth)) : 0.0

    signal openFolderRequested()
    signal openSessionRequested(string sessionId, string title)
    signal requestCreateWorkspace()
    signal requestNewSession(string projectId)

    function isProjectCollapsed(projectId) {
        return Boolean(collapsedProjects[projectId])
    }

    function toggleProjectCollapsed(projectId) {
        const next = Object.assign({}, collapsedProjects)
        next[projectId] = !next[projectId]
        collapsedProjects = next
    }

    function isNonMainWorktree(worktreeName, projectBranch) {
        const wt = (worktreeName || "").trim()
        if (wt.length === 0) return false
        if (wt === "main" || wt === "master") return false
        if (projectBranch && projectBranch.length > 0 && wt === projectBranch) return false
        return true
    }

    function orderedFilteredSessions(proj) {
        const raw = (proj && proj.sessions) ? proj.sessions : []
        const q = searchQuery.trim().toLowerCase()
        const projNameHit = q.length === 0 || ((proj.name || "").toLowerCase().indexOf(q) >= 0)
        const branch = (proj && proj.branch) ? proj.branch : ""
        const mainList = []
        const wtBuckets = ({})
        const wtOrder = []

        for (let i = 0; i < raw.length; ++i) {
            const s = raw[i]
            if (!projNameHit) {
                const titleHit = (s.title || "").toLowerCase().indexOf(q) >= 0
                const wtHit = (s.worktree || "").toLowerCase().indexOf(q) >= 0
                if (!titleHit && !wtHit) continue
            }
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

    function projectMatchesFilter(proj) {
        const q = searchQuery.trim().toLowerCase()
        if (q.length === 0) return true
        if ((proj.name || "").toLowerCase().indexOf(q) >= 0) return true
        return orderedFilteredSessions(proj).length > 0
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
        id: innerRail
        y: 0
        x: Math.round(-16 * (1.0 - sidebar.openProgress))
        width: Math.max(sidebar.targetWidth, sidebar.width)
        height: sidebar.height
        opacity: Math.max(0.0, Math.min(1.0, sidebar.openProgress * 1.35 - 0.15))
        spacing: 0

        // Row 1: Top drag strip aligned at y = 40px with center TabBar and right TitleBar.
        // Brand logo + sidebar toggle float pinned above this row in Main.qml for zero-jump collapse.
        Item {
            Layout.fillWidth: true
            Layout.preferredHeight: Theme.topBarHeight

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

        // Row 2: Enlarged 40px Left ActivityBar with 1px vertical button dividers.
        Item {
            objectName: "left_activity_bar"
            Layout.fillWidth: true
            Layout.preferredHeight: Theme.activityBarHeight

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: Math.round(8 * Theme.uiScale)
                anchors.rightMargin: Math.round(8 * Theme.uiScale)
                spacing: Math.round(4 * Theme.uiScale)

                CastorIconButton {
                    objectName: "btn_act_sessions"
                    accessibleName: "Sessions View"
                    tooltipText: "项目与会话"
                    iconName: "messageSquare"
                    iconSize: Math.round(16 * Theme.uiScale)
                    implicitWidth: Math.round(36 * Theme.uiScale)
                    implicitHeight: Math.round(32 * Theme.uiScale)
                    active: sidebar.activeActivity === "sessions"
                    onClicked: {
                        sidebar.activeActivity = "sessions"
                        sidebar.searchQuery = ""
                        searchInput.text = ""
                    }
                }

                CastorDivider {
                    vertical: true
                    soft: true
                    Layout.preferredHeight: Math.round(18 * Theme.uiScale)
                    Layout.alignment: Qt.AlignVCenter
                }

                CastorIconButton {
                    objectName: "btn_act_search"
                    accessibleName: "Search Projects and Sessions"
                    tooltipText: "搜索项目或会话"
                    iconName: "search"
                    iconSize: Math.round(16 * Theme.uiScale)
                    implicitWidth: Math.round(36 * Theme.uiScale)
                    implicitHeight: Math.round(32 * Theme.uiScale)
                    active: sidebar.activeActivity === "search"
                    onClicked: {
                        if (sidebar.activeActivity === "search") {
                            sidebar.activeActivity = "sessions"
                            sidebar.searchQuery = ""
                            searchInput.text = ""
                        } else {
                            sidebar.activeActivity = "search"
                            searchInput.focusInput()
                        }
                    }
                }

                CastorDivider {
                    vertical: true
                    soft: true
                    Layout.preferredHeight: Math.round(18 * Theme.uiScale)
                    Layout.alignment: Qt.AlignVCenter
                }

                CastorIconButton {
                    objectName: "btn_new_task"
                    accessibleName: "New Task"
                    tooltipText: "创建工作区"
                    iconName: "zap"
                    iconSize: Math.round(16 * Theme.uiScale)
                    implicitWidth: Math.round(36 * Theme.uiScale)
                    implicitHeight: Math.round(32 * Theme.uiScale)
                    onClicked: sidebar.requestCreateWorkspace()
                }

                Item { Layout.fillWidth: true }
            }

            CastorDivider {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                soft: true
            }
        }

        // Inline live search filter box toggled by btn_act_search
        CastorTextField {
            id: searchInput
            visible: sidebar.searchOpen
            Layout.fillWidth: true
            Layout.leftMargin: Math.round(10 * Theme.uiScale)
            Layout.rightMargin: Math.round(10 * Theme.uiScale)
            Layout.topMargin: Math.round(6 * Theme.uiScale)
            Layout.bottomMargin: Math.round(4 * Theme.uiScale)
            implicitHeight: Math.round(28 * Theme.uiScale)
            inputObjectName: "sidebar_search_input"
            leadingIcon: "search"
            placeholderText: "筛选项目或会话..."
            accessibleName: "Filter Projects and Sessions"
            onTextChanged: sidebar.searchQuery = text
        }

        // Projects & Sessions TreeView (or minimal open-folder button when empty)
        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true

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
                    onClicked: sidebar.openFolderRequested()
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

                    // Collapsible "项目" section header with '+' to create a workspace
                    CastorSectionHeader {
                        toggleObjectName: "section_projects"
                        accessibleName: "Toggle Projects Section"
                        Layout.fillWidth: true
                        implicitHeight: Math.round(24 * Theme.uiScale)
                        expanded: sidebar.projectsExpanded
                        title: "项目"
                        titlePixelSize: Theme.fontXs
                        titleColor: Theme.textMuted
                        chevronSize: Math.round(10 * Theme.uiScale)
                        leftMargin: 0
                        rightMargin: 0
                        innerPadding: Math.round(6 * Theme.uiScale)
                        onToggled: sidebar.projectsExpanded = !sidebar.projectsExpanded

                        CastorIconButton {
                            objectName: "btn_add_project"
                            accessibleName: "Create Workspace"
                            tooltipText: "创建工作区"
                            iconName: "plus"
                            iconSize: Math.round(12 * Theme.uiScale)
                            implicitWidth: Math.round(22 * Theme.uiScale)
                            implicitHeight: Math.round(22 * Theme.uiScale)
                            onClicked: sidebar.requestCreateWorkspace()
                        }
                    }

                    ColumnLayout {
                        visible: sidebar.projectsExpanded
                        Layout.fillWidth: true
                        spacing: Math.round(8 * Theme.uiScale)

                        Repeater {
                            model: agentBridge.projects
                            delegate: ColumnLayout {
                                id: projGroup
                                required property var modelData
                                readonly property bool isCurrentProj: agentBridge.activeProjectId === modelData.id
                                readonly property bool isCollapsed: sidebar.isProjectCollapsed(modelData.id)
                                readonly property var visibleSessions: sidebar.orderedFilteredSessions(modelData)

                                visible: sidebar.projectMatchesFilter(modelData)
                                Layout.fillWidth: true
                                spacing: 2

                                // Clean transparent project row with monochrome monogram badge and '+' new-session action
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
                                            onClicked: sidebar.toggleProjectCollapsed(projGroup.modelData.id)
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
                                            onClicked: sidebar.requestNewSession(projGroup.modelData.id)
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
                                                if (sidebar.contextMenuHost) {
                                                    const pid = projGroup.modelData.id
                                                    const ppath = projGroup.modelData.path || ""
                                                    const collapsed = projGroup.isCollapsed
                                                    sidebar.contextMenuHost.openContextMenu(projRowMa, mouse.x, mouse.y, [
                                                        { id: "proj_new_sess", label: "新建会话", icon: "plus", action: function() { sidebar.requestNewSession(pid) } },
                                                        { id: "proj_open_term", label: "在此目录打开终端", icon: "terminal", enabled: ppath.length > 0, action: function() { layoutStore.openTab("terminal", "pwsh 7", "", "", ppath) } },
                                                        { separator: true },
                                                        { id: "proj_copy_path", label: "复制项目路径", icon: "copy", enabled: ppath.length > 0, action: function() { agentBridge.copyToClipboard(ppath) } },
                                                        { id: "proj_toggle", label: collapsed ? "展开项目" : "折叠项目", icon: "layers", action: function() { sidebar.toggleProjectCollapsed(pid) } },
                                                        { separator: true },
                                                        { id: "proj_remove", label: "从列表移除项目", icon: "close", danger: true, action: function() { agentBridge.removeProject(pid) } }
                                                    ])
                                                }
                                                return
                                            }
                                            agentBridge.selectProject(projGroup.modelData.id)
                                        }
                                        onDoubleClicked: sidebar.toggleProjectCollapsed(projGroup.modelData.id)
                                    }
                                }

                                // Sessions under this project
                                ColumnLayout {
                                    visible: !projGroup.isCollapsed
                                    Layout.fillWidth: true
                                    spacing: 2

                                    Repeater {
                                        model: projGroup.visibleSessions
                                        delegate: ColumnLayout {
                                            id: sessWrap
                                            required property var modelData
                                            required property int index
                                            readonly property string wtName: (modelData.worktree || "").trim()
                                            readonly property bool isNonMainWt: sidebar.isNonMainWorktree(wtName, projGroup.modelData.branch || "")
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
                                                leftIndent: sessWrap.isNonMainWt ? 30 : 22
                                                iconName: vendor.icon
                                                iconColor: vendor.color
                                                statusKind: sidebar.sessionStatusKind(sessWrap.modelData)
                                                label: sessWrap.modelData.title
                                                meta: sessWrap.modelData.updatedAt || ""
                                                active: agentBridge.activeSessionId === sessWrap.modelData.id
                                                onClicked: {
                                                    agentBridge.selectSession(sessWrap.modelData.id)
                                                    sidebar.openSessionRequested(sessWrap.modelData.id, sessWrap.modelData.title)
                                                }
                                                onContextMenuRequested: function(mx, my) {
                                                    if (!sidebar.contextMenuHost) return
                                                    const sid = sessWrap.modelData.id
                                                    const title = sessWrap.modelData.title || sid
                                                    const pid = projGroup.modelData.id
                                                    const ppath = projGroup.modelData.path || agentBridge.workspacePath
                                                    sidebar.contextMenuHost.openContextMenu(sessRow, mx, my, [
                                                        { id: "sess_open", label: "打开会话", icon: "messageSquare", action: function() {
                                                            agentBridge.selectSession(sid)
                                                            sidebar.openSessionRequested(sid, title)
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
                                                        { id: "sess_new_here", label: "在此项目新建会话", icon: "plus", action: function() { sidebar.requestNewSession(pid) } }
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

        SidebarPrefsDrawer {
            visible: sidebar.showPrefsPopup
            themeRevealHost: sidebar.themeRevealHost
            Layout.fillWidth: true
            Layout.margins: Math.round(6 * Theme.uiScale)
        }

        CastorDivider { Layout.fillWidth: true }

        // SidebarFooter: bottom-left aligned settings gear + circular-ripple theme toggle
        Item {
            Layout.fillWidth: true
            Layout.preferredHeight: Math.round(38 * Theme.uiScale)

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: Math.round(8 * Theme.uiScale)
                anchors.rightMargin: Math.round(8 * Theme.uiScale)
                spacing: Math.round(4 * Theme.uiScale)

                CastorIconButton {
                    objectName: "btn_prefs"
                    accessibleName: "Preferences"
                    tooltipText: "外观与偏好设置"
                    iconName: "settings"
                    active: sidebar.showPrefsPopup
                    onClicked: sidebar.showPrefsPopup = !sidebar.showPrefsPopup
                }

                CastorIconButton {
                    id: skinToggleBtn
                    objectName: "btn_toggle_skin"
                    accessibleName: "Toggle Skin"
                    tooltipText: "切换深浅主题"
                    tooltipShortcut: "Ctrl+T"
                    iconName: Theme.dark ? "sun" : "moon"
                    onClicked: {
                        if (sidebar.themeRevealHost && sidebar.themeRevealHost.overlayRoot) {
                            const pt = skinToggleBtn.mapToItem(sidebar.themeRevealHost.overlayRoot, skinToggleBtn.width * 0.5, skinToggleBtn.height * 0.5)
                            sidebar.themeRevealHost.requestCycleSkin(pt.x, pt.y)
                        } else {
                            layoutStore.cycleSkin()
                        }
                    }
                }

                Item { Layout.fillWidth: true }
            }
        }
    }

    CastorDivider {
        vertical: true
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        anchors.right: parent.right
    }
}

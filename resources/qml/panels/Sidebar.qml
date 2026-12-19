import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Castor 1.0
import "../components"
import "../ui"

// Primary Sidebar hosting project/session navigation, inline search filtering, and compact preferences.
Rectangle {
    id: sidebar
    objectName: "sidebar"
    color: Theme.sidebarBg
    clip: true

    property bool showPrefsPopup: false
    property bool searchOpen: false
    property string searchQuery: ""
    property bool projectsExpanded: true
    property var collapsedProjects: ({})
    property string editingIconProjectId: ""

    signal toggleCollapseRequested()
    signal openFolderRequested()
    signal openSessionRequested(string sessionId, string title)
    signal requestNewSession(string projectId)

    readonly property var iconChoices: ["", "code", "terminal", "layers", "cpu", "globe", "box", "spark"]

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

    function vendorIconName(vendor) {
        const v = (vendor || "").toLowerCase()
        if (v === "claude" || v === "anthropic") return "claude"
        if (v === "gemini" || v === "google") return "gemini"
        return "openai"
    }

    function vendorIconColor(vendor) {
        const v = (vendor || "").toLowerCase()
        if (v === "claude" || v === "anthropic") return Theme.vendorClaude
        if (v === "gemini" || v === "google") return Theme.vendorGemini
        return Theme.vendorOpenAI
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

    function setTerminalThemeMode(mode) {
        if (layoutStore.terminalTheme !== undefined) {
            layoutStore.terminalTheme = mode
        }
        Theme.terminalTheme = mode
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // Row 1: Left Title Bar (brand beaver mark + collapse primary sidebar toggle)
        Item {
            Layout.fillWidth: true
            Layout.preferredHeight: Theme.topBarHeight

            MouseArea {
                anchors.fill: parent
                onPressed: windowHost.startSystemMove()
                onDoubleClicked: windowHost.toggleMaximizeWindow()
            }

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: Math.round(12 * Theme.uiScale)
                anchors.rightMargin: Math.round(8 * Theme.uiScale)
                spacing: Math.round(6 * Theme.uiScale)

                Image {
                    objectName: "brand_logo_icon"
                    Layout.preferredWidth: Math.round(20 * Theme.uiScale)
                    Layout.preferredHeight: Math.round(20 * Theme.uiScale)
                    source: "qrc:/icons/castor.png"
                    sourceSize.width: 64
                    sourceSize.height: 64
                    fillMode: Image.PreserveAspectFit
                    smooth: true
                    mipmap: true
                    Accessible.role: Accessible.Graphic
                    Accessible.name: "Castor Logo"
                }

                Item { Layout.fillWidth: true }

                CastorIconButton {
                    objectName: "btn_collapse_sidebar"
                    accessibleName: "Collapse Sidebar"
                    iconName: "panelLeftClose"
                    onClicked: sidebar.toggleCollapseRequested()
                }
            }
        }

        // Row 2: Left Activity Bar (view switchers on left, open folder & new task on right)
        Item {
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
                    iconName: "messageSquare"
                    active: !sidebar.searchOpen
                    onClicked: {
                        sidebar.searchOpen = false
                        sidebar.searchQuery = ""
                        searchInput.text = ""
                    }
                }

                CastorIconButton {
                    objectName: "btn_act_search"
                    accessibleName: "Search Projects and Sessions"
                    iconName: "search"
                    active: sidebar.searchOpen
                    onClicked: {
                        sidebar.searchOpen = !sidebar.searchOpen
                        if (sidebar.searchOpen) {
                            searchInput.forceActiveFocus()
                        } else {
                            sidebar.searchQuery = ""
                            searchInput.text = ""
                        }
                    }
                }

                Item { Layout.fillWidth: true }

                CastorIconButton {
                    objectName: "btn_new_task"
                    accessibleName: "New Task"
                    iconName: "plus"
                    onClicked: sidebar.requestNewSession("")
                }
            }
        }

        // Inline live search filter box toggled by btn_act_search
        Rectangle {
            visible: sidebar.searchOpen
            Layout.fillWidth: true
            Layout.leftMargin: Math.round(10 * Theme.uiScale)
            Layout.rightMargin: Math.round(10 * Theme.uiScale)
            Layout.topMargin: Math.round(2 * Theme.uiScale)
            Layout.bottomMargin: Math.round(6 * Theme.uiScale)
            implicitHeight: Math.round(28 * Theme.uiScale)
            radius: Theme.radiusControl
            color: Theme.inputBg
            border.width: 1
            border.color: searchInput.activeFocus ? Theme.accent : Theme.borderStrong

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: Math.round(8 * Theme.uiScale)
                anchors.rightMargin: Math.round(4 * Theme.uiScale)
                spacing: Math.round(6 * Theme.uiScale)

                VectorIcon {
                    width: Math.round(12 * Theme.uiScale)
                    height: Math.round(12 * Theme.uiScale)
                    name: "search"
                    color: Theme.textMuted
                }

                TextField {
                    id: searchInput
                    objectName: "sidebar_search_input"
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    placeholderText: "筛选项目或会话..."
                    placeholderTextColor: Theme.textMuted
                    color: Theme.textPrimary
                    font.family: Theme.uiFont
                    font.pixelSize: Theme.fontXs
                    verticalAlignment: TextInput.AlignVCenter
                    leftPadding: 0
                    rightPadding: 0
                    topPadding: 0
                    bottomPadding: 0
                    background: Item {}
                    Accessible.role: Accessible.EditableText
                    Accessible.name: "Filter Projects and Sessions"
                    onTextChanged: sidebar.searchQuery = text
                }

                CastorIconButton {
                    visible: sidebar.searchQuery.length > 0
                    objectName: "btn_clear_search"
                    accessibleName: "Clear Search"
                    iconName: "close"
                    iconSize: Math.round(10 * Theme.uiScale)
                    implicitWidth: Math.round(20 * Theme.uiScale)
                    implicitHeight: Math.round(20 * Theme.uiScale)
                    onClicked: {
                        searchInput.text = ""
                        sidebar.searchQuery = ""
                    }
                }
            }
        }

        // Projects & Sessions TreeView (or minimal action button when empty)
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

                ColumnLayout {
                    id: treeContainer
                    x: Math.round(6 * Theme.uiScale)
                    y: Math.round(6 * Theme.uiScale)
                    width: parent.width - Math.round(12 * Theme.uiScale)
                    spacing: Math.round(6 * Theme.uiScale)

                    // Collapsible "项目" section header with permanent '+' add-project action on right
                    Item {
                        Layout.fillWidth: true
                        implicitHeight: Math.round(24 * Theme.uiScale)

                        RowLayout {
                            anchors.fill: parent
                            spacing: Math.round(4 * Theme.uiScale)

                            Rectangle {
                                objectName: "section_projects"
                                Layout.fillWidth: true
                                Layout.fillHeight: true
                                radius: Theme.radiusControl
                                color: secMa.containsMouse ? Theme.sidebarHover : "transparent"

                                Accessible.role: Accessible.Button
                                Accessible.name: "Toggle Projects Section"

                                RowLayout {
                                    anchors.fill: parent
                                    anchors.leftMargin: Math.round(6 * Theme.uiScale)
                                    anchors.rightMargin: Math.round(6 * Theme.uiScale)
                                    spacing: Math.round(5 * Theme.uiScale)

                                    VectorIcon {
                                        width: Math.round(10 * Theme.uiScale)
                                        height: Math.round(10 * Theme.uiScale)
                                        name: sidebar.projectsExpanded ? "chevronDown" : "chevronRight"
                                        color: Theme.textMuted
                                    }

                                    Text {
                                        Layout.fillWidth: true
                                        text: "项目"
                                        font.family: Theme.uiFont
                                        font.pixelSize: Theme.fontXs
                                        font.weight: Font.DemiBold
                                        color: Theme.textMuted
                                        renderType: Text.NativeRendering
                                    }
                                }

                                MouseArea {
                                    id: secMa
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: sidebar.projectsExpanded = !sidebar.projectsExpanded
                                }
                            }

                            CastorIconButton {
                                objectName: "btn_add_project"
                                accessibleName: "Add Project Folder"
                                iconName: "plus"
                                iconSize: Math.round(12 * Theme.uiScale)
                                implicitWidth: Math.round(22 * Theme.uiScale)
                                implicitHeight: Math.round(22 * Theme.uiScale)
                                onClicked: sidebar.openFolderRequested()
                            }
                        }
                    }

                    // Project groups separated by clean vertical breathing room (no horizontal rules)
                    ColumnLayout {
                        id: treeCol
                        visible: sidebar.projectsExpanded
                        Layout.fillWidth: true
                        spacing: Math.round(10 * Theme.uiScale)

                        Repeater {
                            model: agentBridge.projects
                            delegate: ColumnLayout {
                                id: projGroup
                                required property var modelData
                                readonly property bool isCurrentProj: agentBridge.activeProjectId === modelData.id
                                readonly property bool isCollapsed: sidebar.isProjectCollapsed(modelData.id)
                                readonly property bool isEditingBadge: sidebar.editingIconProjectId === modelData.id
                                readonly property var visibleSessions: sidebar.orderedFilteredSessions(modelData)

                                visible: sidebar.projectMatchesFilter(modelData)
                                Layout.fillWidth: true
                                spacing: 2

                                // Project row: chevron, colored monogram/icon badge, name, hover-revealed '+' button
                                Rectangle {
                                    objectName: "proj_" + projGroup.modelData.id
                                    Layout.fillWidth: true
                                    implicitHeight: Theme.rowHeight
                                    radius: Theme.radiusControl
                                    color: projHover.hovered ? Theme.sidebarHover : "transparent"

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

                                        // Clickable project monogram / icon badge
                                        Rectangle {
                                            id: badgeBox
                                            objectName: "badge_" + projGroup.modelData.id
                                            width: Math.round(20 * Theme.uiScale)
                                            height: Math.round(20 * Theme.uiScale)
                                            radius: Math.round(5 * Theme.uiScale)
                                            color: Theme.projectBadgeColor(projGroup.modelData.colorIndex)

                                            Accessible.role: Accessible.Button
                                            Accessible.name: "Customize Project Icon " + projGroup.modelData.name

                                            Text {
                                                visible: !(projGroup.modelData.iconName && projGroup.modelData.iconName.length > 0)
                                                anchors.centerIn: parent
                                                text: projGroup.modelData.badgeLetter || "?"
                                                font.family: Theme.uiFont
                                                font.pixelSize: Theme.fontXs
                                                font.weight: Font.Bold
                                                color: Theme.accentForeground
                                                renderType: Text.NativeRendering
                                            }

                                            VectorIcon {
                                                visible: Boolean(projGroup.modelData.iconName && projGroup.modelData.iconName.length > 0)
                                                anchors.centerIn: parent
                                                width: Math.round(12 * Theme.uiScale)
                                                height: Math.round(12 * Theme.uiScale)
                                                name: projGroup.modelData.iconName || ""
                                                color: Theme.accentForeground
                                                strokeWidth: 1.8
                                            }

                                            MouseArea {
                                                anchors.fill: parent
                                                cursorShape: Qt.PointingHandCursor
                                                onClicked: {
                                                    sidebar.editingIconProjectId =
                                                        (sidebar.editingIconProjectId === projGroup.modelData.id)
                                                        ? "" : projGroup.modelData.id
                                                }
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
                                            iconName: "plus"
                                            iconSize: Math.round(11 * Theme.uiScale)
                                            implicitWidth: Math.round(20 * Theme.uiScale)
                                            implicitHeight: Math.round(20 * Theme.uiScale)
                                            opacity: projHover.hovered ? 1.0 : 0.0
                                            Behavior on opacity { NumberAnimation { duration: 130 } }
                                            onClicked: sidebar.requestNewSession(projGroup.modelData.id)
                                        }
                                    }

                                    MouseArea {
                                        id: projMa
                                        anchors.fill: parent
                                        z: -1
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: agentBridge.selectProject(projGroup.modelData.id)
                                        onDoubleClicked: sidebar.toggleProjectCollapsed(projGroup.modelData.id)
                                    }
                                }

                                // Inline badge icon and color customizer (shown when clicking the project badge)
                                Rectangle {
                                    visible: projGroup.isEditingBadge
                                    Layout.fillWidth: true
                                    Layout.leftMargin: Math.round(6 * Theme.uiScale)
                                    Layout.rightMargin: Math.round(4 * Theme.uiScale)
                                    implicitHeight: badgePickerCol.implicitHeight + Math.round(14 * Theme.uiScale)
                                    radius: Theme.radiusCard
                                    color: Theme.popoverBg
                                    border.width: 1
                                    border.color: Theme.borderStrong

                                    ColumnLayout {
                                        id: badgePickerCol
                                        anchors.fill: parent
                                        anchors.margins: Math.round(7 * Theme.uiScale)
                                        spacing: Math.round(6 * Theme.uiScale)

                                        RowLayout {
                                            Layout.fillWidth: true
                                            spacing: 3
                                            Repeater {
                                                model: sidebar.iconChoices
                                                delegate: Rectangle {
                                                    required property string modelData
                                                    readonly property bool selected: (projGroup.modelData.iconName || "") === modelData
                                                    objectName: "pick_icon_" + (modelData.length > 0 ? modelData : "letter")
                                                    width: Math.round(22 * Theme.uiScale)
                                                    height: Math.round(22 * Theme.uiScale)
                                                    radius: Theme.radiusControl
                                                    color: selected ? Theme.sidebarActiveBg : (icMa.containsMouse ? Theme.btnHover : "transparent")
                                                    border.width: selected ? 1 : 0
                                                    border.color: Theme.accent

                                                    Accessible.role: Accessible.Button
                                                    Accessible.name: "Icon " + (modelData.length > 0 ? modelData : "Initial")

                                                    Text {
                                                        visible: modelData.length === 0
                                                        anchors.centerIn: parent
                                                        text: projGroup.modelData.badgeLetter || "A"
                                                        font.family: Theme.uiFont
                                                        font.pixelSize: Theme.fontXs
                                                        font.weight: Font.Bold
                                                        color: Theme.textPrimary
                                                        renderType: Text.NativeRendering
                                                    }
                                                    VectorIcon {
                                                        visible: modelData.length > 0
                                                        anchors.centerIn: parent
                                                        width: Math.round(12 * Theme.uiScale)
                                                        height: Math.round(12 * Theme.uiScale)
                                                        name: modelData
                                                        color: Theme.textPrimary
                                                    }
                                                    MouseArea {
                                                        id: icMa
                                                        anchors.fill: parent
                                                        hoverEnabled: true
                                                        cursorShape: Qt.PointingHandCursor
                                                        onClicked: agentBridge.setProjectAppearance(projGroup.modelData.id, modelData, -1)
                                                    }
                                                }
                                            }
                                        }

                                        RowLayout {
                                            Layout.fillWidth: true
                                            spacing: 5
                                            Repeater {
                                                model: 8
                                                delegate: Rectangle {
                                                    required property int index
                                                    objectName: "pick_color_" + index
                                                    width: Math.round(16 * Theme.uiScale)
                                                    height: Math.round(16 * Theme.uiScale)
                                                    radius: width / 2
                                                    color: Theme.projectBadgeColor(index)
                                                    border.width: (projGroup.modelData.colorIndex === index) ? 2 : 0
                                                    border.color: Theme.textPrimary

                                                    Accessible.role: Accessible.Button
                                                    Accessible.name: "Color " + index

                                                    MouseArea {
                                                        anchors.fill: parent
                                                        cursorShape: Qt.PointingHandCursor
                                                        onClicked: agentBridge.setProjectAppearance(projGroup.modelData.id, projGroup.modelData.iconName || "", index)
                                                    }
                                                }
                                            }
                                        }
                                    }
                                }

                                // Sessions under this project: MainWorkspace sessions list directly; non-main worktrees show an on-demand sub-header.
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
                                                    width: Math.round(11 * Theme.uiScale)
                                                    height: Math.round(11 * Theme.uiScale)
                                                    name: "branch"
                                                    color: Theme.textMuted
                                                }

                                                Text {
                                                    Layout.fillWidth: true
                                                    text: sessWrap.wtName
                                                    font.family: terminalPrefs.fontFamily
                                                    font.pixelSize: Theme.fontXs
                                                    color: Theme.textSecondary
                                                    elide: Text.ElideRight
                                                    renderType: Text.NativeRendering
                                                }
                                            }

                                            CastorTreeRow {
                                                objectName: "sess_" + sessWrap.modelData.id
                                                Layout.fillWidth: true
                                                leftIndent: sessWrap.isNonMainWt ? 30 : 22
                                                iconName: sidebar.vendorIconName(sessWrap.modelData.vendor)
                                                iconColor: sidebar.vendorIconColor(sessWrap.modelData.vendor)
                                                statusKind: sidebar.sessionStatusKind(sessWrap.modelData)
                                                label: sessWrap.modelData.title
                                                meta: sessWrap.modelData.updatedAt || ""
                                                active: agentBridge.activeSessionId === sessWrap.modelData.id
                                                onClicked: {
                                                    agentBridge.selectSession(sessWrap.modelData.id)
                                                    sidebar.openSessionRequested(sessWrap.modelData.id, sessWrap.modelData.title)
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

        // Inline compact settings drawer
        Rectangle {
            visible: sidebar.showPrefsPopup
            Layout.fillWidth: true
            Layout.margins: Math.round(6 * Theme.uiScale)
            implicitHeight: prefsCol.implicitHeight + Math.round(16 * Theme.uiScale)
            radius: Theme.radiusCard
            color: Theme.popoverBg
            border.width: 1
            border.color: Theme.borderStrong

            ColumnLayout {
                id: prefsCol
                anchors.fill: parent
                anchors.margins: Math.round(8 * Theme.uiScale)
                spacing: Math.round(8 * Theme.uiScale)

                RowLayout {
                    Layout.fillWidth: true
                    Text {
                        text: "皮肤"
                        font.family: Theme.uiFont
                        font.pixelSize: Theme.fontXs
                        color: Theme.textSecondary
                        renderType: Text.NativeRendering
                    }
                    Item { Layout.fillWidth: true }
                    CastorButton {
                        objectName: "btn_skin_light"
                        text: "浅"
                        variant: Theme.skin === "light" ? "accent" : "ghost"
                        implicitHeight: Math.round(24 * Theme.uiScale)
                        implicitWidth: Math.round(30 * Theme.uiScale)
                        onClicked: layoutStore.skin = "light"
                    }
                    CastorButton {
                        objectName: "btn_skin_dark"
                        text: "深"
                        variant: Theme.skin === "dark" ? "accent" : "ghost"
                        implicitHeight: Math.round(24 * Theme.uiScale)
                        implicitWidth: Math.round(30 * Theme.uiScale)
                        onClicked: layoutStore.skin = "dark"
                    }
                    CastorButton {
                        objectName: "btn_skin_pure"
                        text: "透"
                        variant: Theme.skin === "pure" ? "accent" : "ghost"
                        implicitHeight: Math.round(24 * Theme.uiScale)
                        implicitWidth: Math.round(30 * Theme.uiScale)
                        onClicked: layoutStore.skin = "pure"
                    }
                }

                RowLayout {
                    Layout.fillWidth: true
                    Text {
                        text: "缩放"
                        font.family: Theme.uiFont
                        font.pixelSize: Theme.fontXs
                        color: Theme.textSecondary
                        renderType: Text.NativeRendering
                    }
                    Item { Layout.fillWidth: true }
                    CastorButton {
                        objectName: "btn_zoom_out"
                        text: "-"
                        variant: "surface"
                        implicitHeight: Math.round(24 * Theme.uiScale)
                        implicitWidth: Math.round(26 * Theme.uiScale)
                        onClicked: layoutStore.zoomOut()
                    }
                    CastorButton {
                        objectName: "btn_zoom_reset"
                        text: Math.round(layoutStore.uiScale * 100) + "%"
                        variant: "ghost"
                        implicitHeight: Math.round(24 * Theme.uiScale)
                        onClicked: layoutStore.resetZoom()
                    }
                    CastorButton {
                        objectName: "btn_zoom_in"
                        text: "+"
                        variant: "surface"
                        implicitHeight: Math.round(24 * Theme.uiScale)
                        implicitWidth: Math.round(26 * Theme.uiScale)
                        onClicked: layoutStore.zoomIn()
                    }
                }

                RowLayout {
                    Layout.fillWidth: true
                    Text {
                        text: "界面字体"
                        font.family: Theme.uiFont
                        font.pixelSize: Theme.fontXs
                        color: Theme.textSecondary
                        renderType: Text.NativeRendering
                    }
                    Item { Layout.fillWidth: true }
                    CastorButton {
                        objectName: "btn_cycle_ui_font"
                        accessibleName: "Cycle UI Font"
                        text: layoutStore.uiFont.length === 0
                              ? "默认"
                              : (layoutStore.uiFont.length > 14 ? layoutStore.uiFont.slice(0, 13) + "…" : layoutStore.uiFont)
                        variant: "surface"
                        implicitHeight: Math.round(24 * Theme.uiScale)
                        onClicked: {
                            const list = layoutStore.availableUiFonts
                            if (list.length > 0) {
                                const idx = list.indexOf(layoutStore.uiFont)
                                layoutStore.uiFont = list[(idx + 1) % list.length]
                            }
                        }
                    }
                }

                RowLayout {
                    Layout.fillWidth: true
                    Text {
                        text: "终端字体"
                        font.family: Theme.uiFont
                        font.pixelSize: Theme.fontXs
                        color: Theme.textSecondary
                        renderType: Text.NativeRendering
                    }
                    Item { Layout.fillWidth: true }
                    CastorButton {
                        objectName: "btn_cycle_font"
                        accessibleName: "Cycle Terminal Font"
                        text: terminalPrefs.fontFamily.slice(0, 14)
                        variant: "surface"
                        implicitHeight: Math.round(24 * Theme.uiScale)
                        onClicked: {
                            const list = terminalPrefs.availableMonoFonts
                            if (list.length > 0) {
                                const idx = list.indexOf(terminalPrefs.fontFamily)
                                terminalPrefs.fontFamily = list[(idx + 1) % list.length]
                            }
                        }
                    }
                }

                RowLayout {
                    Layout.fillWidth: true
                    Text {
                        text: "终端"
                        font.family: Theme.uiFont
                        font.pixelSize: Theme.fontXs
                        color: Theme.textSecondary
                        renderType: Text.NativeRendering
                    }
                    Item { Layout.fillWidth: true }
                    CastorButton {
                        objectName: "btn_term_theme_dark"
                        text: "深色"
                        variant: Theme.terminalTheme !== "follow" ? "accent" : "ghost"
                        implicitHeight: Math.round(24 * Theme.uiScale)
                        implicitWidth: Math.round(42 * Theme.uiScale)
                        onClicked: sidebar.setTerminalThemeMode("dark")
                    }
                    CastorButton {
                        objectName: "btn_term_theme_follow"
                        text: "跟随"
                        variant: Theme.terminalTheme === "follow" ? "accent" : "ghost"
                        implicitHeight: Math.round(24 * Theme.uiScale)
                        implicitWidth: Math.round(42 * Theme.uiScale)
                        onClicked: sidebar.setTerminalThemeMode("follow")
                    }
                }

                RowLayout {
                    Layout.fillWidth: true
                    Text {
                        text: "Worktree"
                        font.family: Theme.uiFont
                        font.pixelSize: Theme.fontXs
                        color: Theme.textSecondary
                        renderType: Text.NativeRendering
                    }
                    Item { Layout.fillWidth: true }
                    CastorButton {
                        objectName: "btn_toggle_worktree"
                        text: layoutStore.worktreesEnabled ? "开" : "关"
                        variant: layoutStore.worktreesEnabled ? "accent" : "surface"
                        implicitHeight: Math.round(24 * Theme.uiScale)
                        implicitWidth: Math.round(38 * Theme.uiScale)
                        onClicked: layoutStore.worktreesEnabled = !layoutStore.worktreesEnabled
                    }
                }
            }
        }

        CastorDivider { Layout.fillWidth: true }

        // SidebarFooter: bottom-left aligned settings gear + theme toggle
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
                    iconName: "settings"
                    active: sidebar.showPrefsPopup
                    onClicked: sidebar.showPrefsPopup = !sidebar.showPrefsPopup
                }

                CastorIconButton {
                    objectName: "btn_toggle_theme"
                    accessibleName: "Toggle Theme"
                    iconName: Theme.dark ? "sun" : "moon"
                    onClicked: layoutStore.cycleSkin()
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

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Castor 1.0
import "../ui"

// Collapsible SecondarySidebar hosting mutually exclusive Files and Git views.
// Inner content keeps targetWidth fixed during width transitions so labels never wrap or jitter.
Rectangle {
    id: rightBar
    objectName: "right_sidebar"
    color: Theme.rightSidebarBg
    clip: true

    property int targetWidth: Theme.rightSidebarWidth
    property var contextMenuHost: null
    property string activeView: "files" // "files" | "git"
    property bool filesExpanded: true
    property bool changesExpanded: true
    property bool graphExpanded: true
    property string gitFeedback: ""

    readonly property real openProgress: targetWidth > 0 ? Math.max(0.0, Math.min(1.0, width / targetWidth)) : 0.0

    signal fileActivated(string title, string filePath)
    signal openGitGraphRequested()

    function statusColorFor(code) {
        if (code === "A" || code === "?") return Theme.statusGreen
        if (code === "D") return Theme.statusFailed
        if (code === "R") return Theme.textSecondary
        return Theme.statusAmber
    }

    function submitGitCommit() {
        const msg = gitCommitInput.text.trim()
        if (msg.length === 0) {
            rightBar.gitFeedback = "请输入提交信息"
            return
        }
        const err = agentBridge.commitAllChanges(msg)
        if (err && err.length > 0) {
            rightBar.gitFeedback = err
        } else {
            gitCommitInput.text = ""
            rightBar.gitFeedback = ""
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
        // Pinned top-right layout/window captions float cleanly above this row in Main.qml.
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

        // Row 2: Enlarged 40px Right ActivityBar matching Left ActivityBar height + 1px divider
        Item {
            objectName: "right_activity_bar"
            Layout.fillWidth: true
            Layout.preferredHeight: Theme.activityBarHeight

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: Math.round(8 * Theme.uiScale)
                anchors.rightMargin: Math.round(8 * Theme.uiScale)
                spacing: Math.round(4 * Theme.uiScale)

                CastorIconButton {
                    objectName: "btn_right_act_files"
                    accessibleName: "Files View"
                    tooltipText: "项目文件"
                    iconName: "projects"
                    iconSize: Math.round(16 * Theme.uiScale)
                    implicitWidth: Math.round(36 * Theme.uiScale)
                    implicitHeight: Math.round(32 * Theme.uiScale)
                    active: rightBar.activeView === "files"
                    onClicked: rightBar.activeView = "files"
                }

                CastorDivider {
                    vertical: true
                    soft: true
                    Layout.preferredHeight: Math.round(18 * Theme.uiScale)
                    Layout.alignment: Qt.AlignVCenter
                }

                CastorIconButton {
                    objectName: "btn_right_act_git"
                    accessibleName: "Git View"
                    tooltipText: "源代码管理"
                    iconName: "branch"
                    iconSize: Math.round(16 * Theme.uiScale)
                    implicitWidth: Math.round(36 * Theme.uiScale)
                    implicitHeight: Math.round(32 * Theme.uiScale)
                    active: rightBar.activeView === "git"
                    onClicked: {
                        rightBar.activeView = "git"
                        agentBridge.refreshGitStatus()
                    }

                    Rectangle {
                        objectName: "badge_git_dirty"
                        visible: agentBridge.gitDirtyCount > 0
                        anchors.right: parent.right
                        anchors.bottom: parent.bottom
                        anchors.rightMargin: 2
                        anchors.bottomMargin: 2
                        z: 2
                        height: Math.round(13 * Theme.uiScale)
                        width: Math.max(height, gitBadgeCountText.implicitWidth + Math.round(5 * Theme.uiScale))
                        radius: height / 2
                        color: Theme.accent

                        Text {
                            id: gitBadgeCountText
                            anchors.centerIn: parent
                            text: agentBridge.gitDirtyCount > 99 ? "99+" : String(agentBridge.gitDirtyCount)
                            font.family: Theme.uiFont
                            font.pixelSize: Math.max(8, Math.round(9 * Theme.uiScale))
                            font.weight: Font.Bold
                            color: Theme.accentForeground
                            renderType: Text.NativeRendering
                        }
                    }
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

        // View 1: Project Files ViewContainer
        ColumnLayout {
            objectName: "right_files_view"
            visible: rightBar.activeView === "files"
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0

            CastorSectionHeader {
                toggleObjectName: "btn_files_section_toggle"
                accessibleName: "Toggle Project Files"
                Layout.fillWidth: true
                expanded: rightBar.filesExpanded
                title: agentBridge.fileBrowserRelPath.length > 0
                       ? agentBridge.fileBrowserRelPath
                       : (agentBridge.workspaceName.length > 0 ? agentBridge.workspaceName : "文件")
                titleElide: Text.ElideLeft
                onToggled: rightBar.filesExpanded = !rightBar.filesExpanded

                CastorIconButton {
                    visible: agentBridge.fileBrowserRelPath.length > 0
                    objectName: "btn_files_up"
                    accessibleName: "Parent Directory"
                    iconName: "back"
                    iconSize: Math.round(12 * Theme.uiScale)
                    implicitWidth: Math.round(24 * Theme.uiScale)
                    implicitHeight: Math.round(24 * Theme.uiScale)
                    onClicked: agentBridge.browseProjectUp()
                }

                CastorIconButton {
                    objectName: "btn_files_refresh"
                    accessibleName: "Refresh Files"
                    iconName: "refresh"
                    iconSize: Math.round(12 * Theme.uiScale)
                    implicitWidth: Math.round(24 * Theme.uiScale)
                    implicitHeight: Math.round(24 * Theme.uiScale)
                    onClicked: agentBridge.refreshProjectFiles()
                }
            }

            ListView {
                id: fileList
                objectName: "right_file_list"
                visible: rightBar.filesExpanded
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                topMargin: Math.round(4 * Theme.uiScale)
                bottomMargin: Math.round(8 * Theme.uiScale)
                leftMargin: Math.round(6 * Theme.uiScale)
                rightMargin: Math.round(6 * Theme.uiScale)
                spacing: 2
                boundsBehavior: Flickable.StopAtBounds
                model: agentBridge.projectFiles

                ScrollBar.vertical: CastorScrollBar {}

                delegate: CastorTreeRow {
                    id: fileRow
                    required property var modelData
                    objectName: "file_" + modelData.name
                    width: fileList.width - Math.round(12 * Theme.uiScale)
                    leftIndent: 8
                    iconName: modelData.isDir ? "projects" : (modelData.isMarkdown ? "doc" : "code")
                    label: modelData.name
                    onClicked: {
                        if (modelData.isDir) {
                            agentBridge.browseProjectSubdir(modelData.relPath)
                        } else {
                            rightBar.fileActivated(modelData.name, modelData.path)
                        }
                    }
                    onContextMenuRequested: function(mx, my) {
                        if (!rightBar.contextMenuHost) return
                        const isDir = Boolean(fileRow.modelData.isDir)
                        const fName = fileRow.modelData.name || ""
                        const fPath = fileRow.modelData.path || ""
                        const relPath = fileRow.modelData.relPath || fName
                        if (isDir) {
                            rightBar.contextMenuHost.openContextMenu(fileRow, mx, my, [
                                { id: "dir_enter", label: "进入文件夹", icon: "projects", action: function() { agentBridge.browseProjectSubdir(relPath) } },
                                { id: "dir_open_term", label: "在此目录打开终端", icon: "terminal", enabled: fPath.length > 0, action: function() { layoutStore.openTab("terminal", "pwsh 7", "", "", fPath) } },
                                { separator: true },
                                { id: "dir_copy_path", label: "复制路径", icon: "copy", enabled: fPath.length > 0, action: function() { agentBridge.copyToClipboard(fPath) } },
                                { id: "dir_refresh", label: "刷新文件列表", icon: "refresh", action: function() { agentBridge.refreshProjectFiles() } }
                            ])
                        } else {
                            rightBar.contextMenuHost.openContextMenu(fileRow, mx, my, [
                                { id: "file_open", label: "打开文件", icon: "code", action: function() { rightBar.fileActivated(fName, fPath) } },
                                { id: "file_split_right", label: "在右侧分屏打开", icon: "splitV", action: function() {
                                    const tid = layoutStore.openTab("file", fName, fPath, "", agentBridge.workspacePath)
                                    const gid = layoutStore.groupIdForTab(tid)
                                    if (gid) layoutStore.moveOrSplitTab(tid, gid, "right")
                                } },
                                { separator: true },
                                { id: "file_copy_abs", label: "复制绝对路径", icon: "copy", enabled: fPath.length > 0, action: function() { agentBridge.copyToClipboard(fPath) } },
                                { id: "file_copy_rel", label: "复制相对路径", icon: "doc", enabled: relPath.length > 0, action: function() { agentBridge.copyToClipboard(relPath) } },
                                { separator: true },
                                { id: "file_refresh", label: "刷新文件列表", icon: "refresh", action: function() { agentBridge.refreshProjectFiles() } }
                            ])
                        }
                    }
                }
            }

            Item {
                visible: !rightBar.filesExpanded
                Layout.fillHeight: true
            }
        }

        // View 2: Git Source Control ViewContainer (Changes + Commit Graph)
        ColumnLayout {
            objectName: "right_git_view"
            visible: rightBar.activeView === "git"
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0

            CastorSectionHeader {
                toggleObjectName: "btn_git_changes_toggle"
                accessibleName: "Toggle Changes Section"
                Layout.fillWidth: true
                rightMargin: Math.round(8 * Theme.uiScale)
                expanded: rightBar.changesExpanded
                title: "更改"
                badgeCount: agentBridge.gitDirtyCount
                trailingMeta: agentBridge.gitBranch
                onToggled: rightBar.changesExpanded = !rightBar.changesExpanded
            }

            ColumnLayout {
                visible: rightBar.changesExpanded
                Layout.fillWidth: true
                Layout.fillHeight: !rightBar.graphExpanded
                Layout.preferredHeight: rightBar.graphExpanded
                    ? Math.min(Math.round(rightBar.height * 0.44),
                               Math.round((118 + Math.max(1, gitChangesList.count) * 27) * Theme.uiScale))
                    : 100
                spacing: Math.round(6 * Theme.uiScale)

                Rectangle {
                    Layout.fillWidth: true
                    Layout.leftMargin: Math.round(10 * Theme.uiScale)
                    Layout.rightMargin: Math.round(10 * Theme.uiScale)
                    Layout.topMargin: Math.round(4 * Theme.uiScale)
                    Layout.preferredHeight: Math.round(56 * Theme.uiScale)
                    radius: Theme.radiusControl
                    color: Theme.inputBg
                    border.width: 1
                    border.color: gitCommitInput.activeFocus ? Theme.borderStrong : Theme.border

                    ScrollView {
                        anchors.fill: parent
                        anchors.margins: Math.round(6 * Theme.uiScale)
                        clip: true
                        ScrollBar.horizontal.policy: ScrollBar.AlwaysOff

                        TextArea {
                            id: gitCommitInput
                            objectName: "git_commit_input"
                            Accessible.role: Accessible.EditableText
                            Accessible.name: "Commit Message"
                            placeholderText: "提交说明"
                            placeholderTextColor: Theme.textMuted
                            color: Theme.textPrimary
                            font.family: Theme.uiFont
                            font.pixelSize: Theme.fontSm
                            wrapMode: TextArea.Wrap
                            renderType: Text.NativeRendering
                            selectionColor: Theme.accentSelection
                            selectedTextColor: Theme.textPrimary
                            background: Item {}
                            padding: 0

                            Keys.onPressed: function(event) {
                                if ((event.modifiers & Qt.ControlModifier)
                                        && (event.key === Qt.Key_Return || event.key === Qt.Key_Enter)) {
                                    event.accepted = true
                                    rightBar.submitGitCommit()
                                }
                            }
                        }
                    }
                }

                CastorButton {
                    objectName: "btn_git_commit"
                    accessibleName: "Commit Changes"
                    variant: "accent"
                    text: "提交"
                    iconName: "check"
                    Layout.fillWidth: true
                    Layout.leftMargin: Math.round(10 * Theme.uiScale)
                    Layout.rightMargin: Math.round(10 * Theme.uiScale)
                    onClicked: rightBar.submitGitCommit()
                }

                Text {
                    visible: rightBar.gitFeedback.length > 0
                    Layout.fillWidth: true
                    Layout.leftMargin: Math.round(10 * Theme.uiScale)
                    Layout.rightMargin: Math.round(10 * Theme.uiScale)
                    text: rightBar.gitFeedback
                    font.family: Theme.uiFont
                    font.pixelSize: Theme.fontXs
                    color: Theme.statusFailed
                    wrapMode: Text.WordWrap
                    renderType: Text.NativeRendering
                }

                Item {
                    Layout.fillWidth: true
                    Layout.fillHeight: true

                    ListView {
                        id: gitChangesList
                        objectName: "git_changes_list"
                        anchors.fill: parent
                        clip: true
                        topMargin: Math.round(2 * Theme.uiScale)
                        bottomMargin: Math.round(6 * Theme.uiScale)
                        leftMargin: Math.round(6 * Theme.uiScale)
                        rightMargin: Math.round(6 * Theme.uiScale)
                        spacing: 1
                        boundsBehavior: Flickable.StopAtBounds
                        model: agentBridge.gitChangedFiles

                        ScrollBar.vertical: CastorScrollBar {}

                        delegate: Rectangle {
                            required property var modelData
                            required property int index
                            objectName: "git_change_" + index
                            Accessible.role: Accessible.ListItem
                            Accessible.name: modelData.name + " " + modelData.status
                            width: gitChangesList.width - Math.round(12 * Theme.uiScale)
                            height: Math.round(26 * Theme.uiScale)
                            radius: Theme.radiusControl
                            color: changeRowMa.containsMouse ? Theme.sidebarHover : "transparent"

                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: Math.round(8 * Theme.uiScale)
                                anchors.rightMargin: Math.round(8 * Theme.uiScale)
                                spacing: Math.round(6 * Theme.uiScale)

                                Text {
                                    text: modelData.name
                                    font.family: Theme.uiFont
                                    font.pixelSize: Theme.fontSm
                                    color: Theme.textPrimary
                                    elide: Text.ElideRight
                                    Layout.maximumWidth: Math.round(148 * Theme.uiScale)
                                    renderType: Text.NativeRendering
                                }

                                Text {
                                    visible: modelData.dir && modelData.dir.length > 0
                                    Layout.fillWidth: true
                                    text: modelData.dir
                                    font.family: Theme.uiFont
                                    font.pixelSize: Theme.fontXs
                                    color: Theme.textMuted
                                    elide: Text.ElideMiddle
                                    renderType: Text.NativeRendering
                                }

                                Item {
                                    visible: !(modelData.dir && modelData.dir.length > 0)
                                    Layout.fillWidth: true
                                }

                                Text {
                                    text: modelData.status
                                    font.family: Theme.monoFont
                                    font.pixelSize: Theme.fontXs
                                    font.weight: Font.DemiBold
                                    color: rightBar.statusColorFor(modelData.status)
                                    renderType: Text.NativeRendering
                                }
                            }

                            MouseArea {
                                id: changeRowMa
                                anchors.fill: parent
                                acceptedButtons: Qt.LeftButton | Qt.RightButton
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: function(mouse) {
                                    if (mouse.button === Qt.RightButton) {
                                        if (!rightBar.contextMenuHost) return
                                        const rel = modelData.path || ""
                                        const abs = (agentBridge.workspacePath.length > 0 && rel.length > 0)
                                                    ? (agentBridge.workspacePath + "/" + rel) : ""
                                        const canOpen = modelData.status !== "D" && abs.length > 0 && !rel.endsWith("/")
                                        rightBar.contextMenuHost.openContextMenu(changeRowMa, mouse.x, mouse.y, [
                                            { id: "git_open_file", label: "打开文件", icon: "code", enabled: canOpen, action: function() { rightBar.fileActivated(modelData.name, abs) } },
                                            { id: "git_copy_rel", label: "复制相对路径", icon: "copy", enabled: rel.length > 0, action: function() { agentBridge.copyToClipboard(rel) } },
                                            { separator: true },
                                            { id: "git_refresh_ctx", label: "刷新 Git 状态", icon: "refresh", action: function() { agentBridge.refreshGitStatus() } }
                                        ])
                                        return
                                    }
                                    if (modelData.status !== "D" && agentBridge.workspacePath.length > 0) {
                                        if (modelData.path && modelData.path.endsWith("/")) {
                                            agentBridge.browseProjectSubdir(modelData.path.slice(0, -1))
                                            rightBar.activeView = "files"
                                        } else {
                                            rightBar.fileActivated(modelData.name, agentBridge.workspacePath + "/" + modelData.path)
                                        }
                                    }
                                }
                            }
                        }
                    }

                    Text {
                        visible: gitChangesList.count === 0
                        anchors.centerIn: parent
                        text: agentBridge.gitBranch.length > 0 ? "无未提交更改" : "当前目录未初始化 Git"
                        font.family: Theme.uiFont
                        font.pixelSize: Theme.fontXs
                        color: Theme.textMuted
                        renderType: Text.NativeRendering
                    }
                }
            }

            CastorDivider { Layout.fillWidth: true }

            CastorSectionHeader {
                toggleObjectName: "btn_git_graph_toggle"
                accessibleName: "Toggle Commit Graph Section"
                Layout.fillWidth: true
                expanded: rightBar.graphExpanded
                title: "提交图"
                onToggled: rightBar.graphExpanded = !rightBar.graphExpanded

                CastorIconButton {
                    objectName: "btn_open_git_graph"
                    accessibleName: "Open Git Graph Tab"
                    tooltipText: "打开提交图标签页"
                    iconName: "gitBrand"
                    iconSize: Math.round(12 * Theme.uiScale)
                    implicitWidth: Math.round(24 * Theme.uiScale)
                    implicitHeight: Math.round(24 * Theme.uiScale)
                    onClicked: rightBar.openGitGraphRequested()
                }

                CastorIconButton {
                    objectName: "btn_git_refresh"
                    accessibleName: "Refresh Git"
                    iconName: "refresh"
                    iconSize: Math.round(12 * Theme.uiScale)
                    implicitWidth: Math.round(24 * Theme.uiScale)
                    implicitHeight: Math.round(24 * Theme.uiScale)
                    onClicked: {
                        rightBar.gitFeedback = ""
                        agentBridge.refreshGitStatus()
                    }
                }
            }

            Item {
                visible: rightBar.graphExpanded
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.preferredHeight: rightBar.changesExpanded ? 54 : 100

                ListView {
                    id: gitGraphList
                    objectName: "git_graph_list"
                    anchors.fill: parent
                    clip: true
                    topMargin: Math.round(2 * Theme.uiScale)
                    bottomMargin: Math.round(8 * Theme.uiScale)
                    spacing: 0
                    boundsBehavior: Flickable.StopAtBounds
                    model: agentBridge.gitCommits

                    ScrollBar.vertical: CastorScrollBar {}

                    delegate: Item {
                        id: commitRow
                        required property var modelData
                        required property int index
                        objectName: "git_commit_" + index
                        width: gitGraphList.width
                        height: Math.round(28 * Theme.uiScale)

                        TapHandler {
                            acceptedButtons: Qt.RightButton
                            onTapped: function(eventPoint) {
                                if (!rightBar.contextMenuHost) return
                                const sha = commitRow.modelData.hash || commitRow.modelData.shortHash || ""
                                const subj = commitRow.modelData.subject || ""
                                rightBar.contextMenuHost.openContextMenu(commitRow, eventPoint.position.x, eventPoint.position.y, [
                                    { id: "commit_copy_sha", label: "复制提交哈希", icon: "copy", enabled: sha.length > 0, action: function() { agentBridge.copyToClipboard(sha) } },
                                    { id: "commit_copy_msg", label: "复制提交说明", icon: "doc", enabled: subj.length > 0, action: function() { agentBridge.copyToClipboard(subj) } },
                                    { separator: true },
                                    { id: "commit_refresh", label: "刷新提交图", icon: "refresh", action: function() { agentBridge.refreshGitStatus() } }
                                ])
                            }
                        }

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: Math.round(6 * Theme.uiScale)
                            anchors.rightMargin: Math.round(10 * Theme.uiScale)
                            spacing: Math.round(6 * Theme.uiScale)

                            Item {
                                Layout.preferredWidth: Math.round(20 * Theme.uiScale)
                                Layout.fillHeight: true

                                Rectangle {
                                    visible: index > 0
                                    width: 2
                                    anchors.horizontalCenter: parent.horizontalCenter
                                    anchors.top: parent.top
                                    anchors.bottom: commitDot.verticalCenter
                                    color: Theme.gitRailLine
                                }

                                Rectangle {
                                    visible: index < gitGraphList.count - 1
                                    width: 2
                                    anchors.horizontalCenter: parent.horizontalCenter
                                    anchors.top: commitDot.verticalCenter
                                    anchors.bottom: parent.bottom
                                    color: Theme.gitRailLine
                                }

                                Rectangle {
                                    id: commitDot
                                    anchors.centerIn: parent
                                    width: modelData.isHead ? Math.round(10 * Theme.uiScale) : Math.round(8 * Theme.uiScale)
                                    height: width
                                    radius: width / 2
                                    color: modelData.isHead
                                           ? Theme.rightSidebarBg
                                           : (modelData.lane === 1 ? Theme.gitLaneBranch : Theme.gitLaneMain)
                                    border.width: modelData.isHead ? 2 : 0
                                    border.color: Theme.gitLaneMain
                                }
                            }

                            Text {
                                Layout.fillWidth: true
                                text: modelData.subject
                                font.family: Theme.uiFont
                                font.pixelSize: Theme.fontSm
                                font.weight: modelData.isHead ? Font.Medium : Font.Normal
                                color: modelData.isHead ? Theme.textPrimary : Theme.textSecondary
                                elide: Text.ElideRight
                                maximumLineCount: 1
                                renderType: Text.NativeRendering
                            }

                            Rectangle {
                                visible: modelData.refName && modelData.refName.length > 0
                                readonly property int pillH: Math.round(17 * Theme.uiScale)
                                Layout.preferredHeight: pillH
                                Layout.preferredWidth: Math.min(Math.round(82 * Theme.uiScale), refPillText.implicitWidth + Math.round(10 * Theme.uiScale))
                                radius: pillH / 2
                                color: modelData.isHead ? Theme.accent : Theme.sidebarActiveBg

                                Text {
                                    id: refPillText
                                    anchors.fill: parent
                                    anchors.leftMargin: Math.round(5 * Theme.uiScale)
                                    anchors.rightMargin: Math.round(5 * Theme.uiScale)
                                    verticalAlignment: Text.AlignVCenter
                                    horizontalAlignment: Text.AlignHCenter
                                    text: modelData.refName || ""
                                    font.family: Theme.uiFont
                                    font.pixelSize: Math.max(9, Math.round(10 * Theme.uiScale))
                                    font.weight: Font.Medium
                                    color: modelData.isHead ? Theme.accentForeground : Theme.textSecondary
                                    elide: Text.ElideRight
                                    renderType: Text.NativeRendering
                                }
                            }

                            Text {
                                visible: !(modelData.refName && modelData.refName.length > 0)
                                text: modelData.hash
                                font.family: Theme.monoFont
                                font.pixelSize: Theme.fontXs
                                color: Theme.textMuted
                                renderType: Text.NativeRendering
                            }
                        }
                    }
                }

                Text {
                    visible: gitGraphList.count === 0
                    anchors.centerIn: parent
                    text: "暂无提交记录"
                    font.family: Theme.uiFont
                    font.pixelSize: Theme.fontXs
                    color: Theme.textMuted
                    renderType: Text.NativeRendering
                }
            }
        }
    }
}

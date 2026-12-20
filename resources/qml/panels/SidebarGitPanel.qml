import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Castor 1.0
import "../ui"

// Reusable Git Source Control panel (Changes + Commit Graph) mountable in either sidebar.
ColumnLayout {
    id: panel
    objectName: "right_git_view"

    property var contextMenuHost: null
    property bool changesExpanded: true
    property bool graphExpanded: true
    property string gitFeedback: ""

    signal fileActivated(string title, string filePath)
    signal fileDoubleClicked(string title, string filePath)
    signal openGitGraphRequested()
    signal focusFilesRequested()

    spacing: 0

    function statusColorFor(code) {
        if (code === "A" || code === "?") return Theme.statusGreen
        if (code === "D") return Theme.statusFailed
        if (code === "R") return Theme.textSecondary
        return Theme.statusAmber
    }

    function submitGitCommit() {
        const msg = gitCommitInput.text.trim()
        if (msg.length === 0) {
            panel.gitFeedback = "请输入提交信息"
            return
        }
        const err = agentBridge.commitAllChanges(msg)
        if (err && err.length > 0) {
            panel.gitFeedback = err
        } else {
            gitCommitInput.text = ""
            panel.gitFeedback = ""
        }
    }

    CastorSectionHeader {
        toggleObjectName: "btn_git_changes_toggle"
        accessibleName: "Toggle Changes Section"
        Layout.fillWidth: true
        rightMargin: Math.round(8 * Theme.uiScale)
        expanded: panel.changesExpanded
        title: "更改"
        badgeCount: agentBridge.gitDirtyCount
        trailingMeta: agentBridge.gitBranch
        onToggled: panel.changesExpanded = !panel.changesExpanded
    }

    ColumnLayout {
        visible: panel.changesExpanded
        Layout.fillWidth: true
        Layout.fillHeight: !panel.graphExpanded
        Layout.preferredHeight: panel.graphExpanded
            ? Math.min(Math.round(panel.height * 0.44),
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
                            panel.submitGitCommit()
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
            onClicked: panel.submitGitCommit()
        }

        Text {
            visible: panel.gitFeedback.length > 0
            Layout.fillWidth: true
            Layout.leftMargin: Math.round(10 * Theme.uiScale)
            Layout.rightMargin: Math.round(10 * Theme.uiScale)
            text: panel.gitFeedback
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
                            color: panel.statusColorFor(modelData.status)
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
                                if (!panel.contextMenuHost) return
                                const rel = modelData.path || ""
                                const abs = (agentBridge.workspacePath.length > 0 && rel.length > 0)
                                            ? (agentBridge.workspacePath + "/" + rel) : ""
                                const canOpen = modelData.status !== "D" && abs.length > 0 && !rel.endsWith("/")
                                panel.contextMenuHost.openContextMenu(changeRowMa, mouse.x, mouse.y, [
                                    { id: "git_open_file", label: "打开文件", icon: "code", enabled: canOpen, action: function() { panel.fileDoubleClicked(modelData.name, abs) } },
                                    { id: "git_copy_rel", label: "复制相对路径", icon: "copy", enabled: rel.length > 0, action: function() { agentBridge.copyToClipboard(rel) } },
                                    { separator: true },
                                    { id: "git_refresh_ctx", label: "刷新 Git 状态", icon: "refresh", action: function() { agentBridge.refreshGitStatus() } }
                                ])
                                return
                            }
                            if (modelData.status !== "D" && agentBridge.workspacePath.length > 0) {
                                if (modelData.path && modelData.path.endsWith("/")) {
                                    agentBridge.browseProjectSubdir(modelData.path.slice(0, -1))
                                    panel.focusFilesRequested()
                                } else {
                                    panel.fileActivated(modelData.name, agentBridge.workspacePath + "/" + modelData.path)
                                }
                            }
                        }
                        onDoubleClicked: function(mouse) {
                            if (mouse.button !== Qt.LeftButton) return
                            if (modelData.status !== "D" && agentBridge.workspacePath.length > 0 && !(modelData.path && modelData.path.endsWith("/"))) {
                                panel.fileDoubleClicked(modelData.name, agentBridge.workspacePath + "/" + modelData.path)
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
        expanded: panel.graphExpanded
        title: "提交图"
        onToggled: panel.graphExpanded = !panel.graphExpanded

        CastorIconButton {
            objectName: "btn_open_git_graph"
            accessibleName: "Open Git Graph Tab"
            tooltipText: "打开提交图标签页"
            iconName: "gitBrand"
            iconSize: Math.round(12 * Theme.uiScale)
            implicitWidth: Math.round(24 * Theme.uiScale)
            implicitHeight: Math.round(24 * Theme.uiScale)
            onClicked: panel.openGitGraphRequested()
        }

        CastorIconButton {
            objectName: "btn_git_refresh"
            accessibleName: "Refresh Git"
            iconName: "refresh"
            iconSize: Math.round(12 * Theme.uiScale)
            implicitWidth: Math.round(24 * Theme.uiScale)
            implicitHeight: Math.round(24 * Theme.uiScale)
            onClicked: {
                panel.gitFeedback = ""
                agentBridge.refreshGitStatus()
            }
        }
    }

    Item {
        visible: panel.graphExpanded
        Layout.fillWidth: true
        Layout.fillHeight: true
        Layout.preferredHeight: panel.changesExpanded ? 54 : 100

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
                        if (!panel.contextMenuHost) return
                        const sha = commitRow.modelData.hash || commitRow.modelData.shortHash || ""
                        const subj = commitRow.modelData.subject || ""
                        panel.contextMenuHost.openContextMenu(commitRow, eventPoint.position.x, eventPoint.position.y, [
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

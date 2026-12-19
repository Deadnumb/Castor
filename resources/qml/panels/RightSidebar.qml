import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Castor 1.0
import "../components"
import "../ui"

// Collapsible SecondarySidebar hosting mutually exclusive Files and Git views.
Rectangle {
    id: rightBar
    objectName: "right_sidebar"
    color: Theme.rightSidebarBg
    clip: true

    property string activeView: "files" // "files" | "git"
    property bool filesExpanded: true
    property bool changesExpanded: true
    property bool graphExpanded: true
    property string gitFeedback: ""

    signal fileActivated(string title, string filePath)
    signal closeRequested()

    function statusColorFor(code) {
        if (code === "A" || code === "?") return Theme.statusGreen
        if (code === "D") return Theme.calloutDangerAccent
        if (code === "R") return Theme.statusBlue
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
        anchors.fill: parent
        anchors.leftMargin: 1
        spacing: 0

        // Row 1: Right TitleBar aligned seamlessly with the top TabBar strip
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: Theme.topBarHeight
            color: Theme.topBarBg

            MouseArea {
                anchors.fill: parent
                onPressed: windowHost.startSystemMove()
                onDoubleClicked: windowHost.toggleMaximizeWindow()
            }

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: Math.round(6 * Theme.uiScale)
                anchors.rightMargin: 0
                spacing: 0

                Item { Layout.fillWidth: true }

                Loader {
                    active: layoutStore.rightSidebarOpen
                    visible: active
                    Layout.fillHeight: true
                    source: "qrc:/qml/ui/CastorWindowCaptions.qml"
                }
            }
        }

        // Row 2: Right ActivityBar with mutually exclusive [Files | Git] icon switcher
        Item {
            objectName: "right_activity_bar"
            Layout.fillWidth: true
            Layout.preferredHeight: Theme.activityBarHeight

            CastorDivider {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
            }

            RowLayout {
                anchors.fill: parent
                anchors.topMargin: 1
                anchors.leftMargin: Math.round(8 * Theme.uiScale)
                anchors.rightMargin: Math.round(8 * Theme.uiScale)
                spacing: Math.round(4 * Theme.uiScale)

                CastorIconButton {
                    objectName: "btn_right_act_files"
                    accessibleName: "Files View"
                    iconName: "projects"
                    iconSize: Math.round(14 * Theme.uiScale)
                    implicitWidth: Math.round(28 * Theme.uiScale)
                    implicitHeight: Math.round(26 * Theme.uiScale)
                    active: rightBar.activeView === "files"
                    onClicked: rightBar.activeView = "files"
                }

                CastorIconButton {
                    objectName: "btn_right_act_git"
                    accessibleName: "Git View"
                    iconName: "branch"
                    iconSize: Math.round(14 * Theme.uiScale)
                    implicitWidth: Math.round(28 * Theme.uiScale)
                    implicitHeight: Math.round(26 * Theme.uiScale)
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
                        anchors.rightMargin: 1
                        anchors.bottomMargin: 1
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
        }

        // View 1: Project Files ViewContainer
        ColumnLayout {
            objectName: "right_files_view"
            visible: rightBar.activeView === "files"
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0

            // Collapsible project files section header
            Item {
                Layout.fillWidth: true
                Layout.preferredHeight: Theme.paneHeaderHeight

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: Math.round(8 * Theme.uiScale)
                    anchors.rightMargin: Math.round(6 * Theme.uiScale)
                    spacing: Math.round(4 * Theme.uiScale)

                    Rectangle {
                        objectName: "btn_files_section_toggle"
                        Accessible.role: Accessible.Button
                        Accessible.name: "Toggle Project Files"
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        radius: Theme.radiusControl
                        color: filesHeaderMa.containsMouse ? Theme.sidebarHover : "transparent"

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: Math.round(4 * Theme.uiScale)
                            anchors.rightMargin: Math.round(4 * Theme.uiScale)
                            spacing: Math.round(5 * Theme.uiScale)

                            VectorIcon {
                                width: Math.round(11 * Theme.uiScale)
                                height: Math.round(11 * Theme.uiScale)
                                name: rightBar.filesExpanded ? "chevronDown" : "chevronRight"
                                color: Theme.textMuted
                            }

                            Text {
                                Layout.fillWidth: true
                                text: agentBridge.fileBrowserRelPath.length > 0
                                      ? agentBridge.fileBrowserRelPath
                                      : (agentBridge.workspaceName.length > 0 ? agentBridge.workspaceName : "文件")
                                font.family: Theme.uiFont
                                font.pixelSize: Theme.fontSm
                                font.weight: Font.DemiBold
                                color: Theme.textPrimary
                                elide: Text.ElideLeft
                                renderType: Text.NativeRendering
                            }
                        }

                        MouseArea {
                            id: filesHeaderMa
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: rightBar.filesExpanded = !rightBar.filesExpanded
                        }
                    }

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

                ScrollBar.vertical: ScrollBar {
                    policy: ScrollBar.AsNeeded
                    width: 6
                }

                delegate: CastorTreeRow {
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

            // CollapsibleSection 1: Changes
            Item {
                Layout.fillWidth: true
                Layout.preferredHeight: Theme.paneHeaderHeight

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: Math.round(8 * Theme.uiScale)
                    anchors.rightMargin: Math.round(8 * Theme.uiScale)
                    spacing: Math.round(4 * Theme.uiScale)

                    Rectangle {
                        objectName: "btn_git_changes_toggle"
                        Accessible.role: Accessible.Button
                        Accessible.name: "Toggle Changes Section"
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        radius: Theme.radiusControl
                        color: changesHeaderMa.containsMouse ? Theme.sidebarHover : "transparent"

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: Math.round(4 * Theme.uiScale)
                            anchors.rightMargin: Math.round(4 * Theme.uiScale)
                            spacing: Math.round(6 * Theme.uiScale)

                            VectorIcon {
                                width: Math.round(11 * Theme.uiScale)
                                height: Math.round(11 * Theme.uiScale)
                                name: rightBar.changesExpanded ? "chevronDown" : "chevronRight"
                                color: Theme.textMuted
                            }

                            Text {
                                text: "更改"
                                font.family: Theme.uiFont
                                font.pixelSize: Theme.fontSm
                                font.weight: Font.DemiBold
                                color: Theme.textPrimary
                                renderType: Text.NativeRendering
                            }

                            Rectangle {
                                visible: agentBridge.gitDirtyCount > 0
                                height: Math.round(16 * Theme.uiScale)
                                width: Math.max(height, changesCountText.implicitWidth + Math.round(10 * Theme.uiScale))
                                radius: height / 2
                                color: Theme.sidebarActiveBg

                                Text {
                                    id: changesCountText
                                    anchors.centerIn: parent
                                    text: String(agentBridge.gitDirtyCount)
                                    font.family: Theme.uiFont
                                    font.pixelSize: Math.max(10, Theme.fontXs - 1)
                                    font.weight: Font.Medium
                                    color: Theme.textSecondary
                                    renderType: Text.NativeRendering
                                }
                            }

                            Item { Layout.fillWidth: true }

                            Text {
                                visible: agentBridge.gitBranch.length > 0
                                Layout.maximumWidth: Math.round(96 * Theme.uiScale)
                                text: agentBridge.gitBranch
                                font.family: terminalPrefs.fontFamily
                                font.pixelSize: Theme.fontXs
                                color: Theme.textMuted
                                elide: Text.ElideRight
                                renderType: Text.NativeRendering
                            }
                        }

                        MouseArea {
                            id: changesHeaderMa
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: rightBar.changesExpanded = !rightBar.changesExpanded
                        }
                    }
                }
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
                    border.color: gitCommitInput.activeFocus ? Theme.accent : Theme.borderStrong

                    Flickable {
                        id: commitFlick
                        anchors.fill: parent
                        anchors.margins: Math.round(6 * Theme.uiScale)
                        clip: true
                        contentWidth: width
                        contentHeight: gitCommitInput.implicitHeight
                        boundsBehavior: Flickable.StopAtBounds

                        TextArea {
                            id: gitCommitInput
                            objectName: "git_commit_input"
                            width: commitFlick.width
                            height: Math.max(commitFlick.height, implicitHeight)
                            Accessible.role: Accessible.EditableText
                            Accessible.name: "Commit Message"
                            placeholderText: "消息（Ctrl+Enter 提交）"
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
                    color: Theme.calloutDangerAccent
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

                        ScrollBar.vertical: ScrollBar {
                            policy: ScrollBar.AsNeeded
                            width: 6
                        }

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
                                    font.family: terminalPrefs.fontFamily
                                    font.pixelSize: Theme.fontXs
                                    font.weight: Font.DemiBold
                                    color: rightBar.statusColorFor(modelData.status)
                                    renderType: Text.NativeRendering
                                }
                            }

                            MouseArea {
                                id: changeRowMa
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: {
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

            CastorDivider {
                Layout.fillWidth: true
            }

            // CollapsibleSection 2: Commit Graph
            Item {
                Layout.fillWidth: true
                Layout.preferredHeight: Theme.paneHeaderHeight

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: Math.round(8 * Theme.uiScale)
                    anchors.rightMargin: Math.round(6 * Theme.uiScale)
                    spacing: Math.round(4 * Theme.uiScale)

                    Rectangle {
                        objectName: "btn_git_graph_toggle"
                        Accessible.role: Accessible.Button
                        Accessible.name: "Toggle Commit Graph Section"
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        radius: Theme.radiusControl
                        color: graphHeaderMa.containsMouse ? Theme.sidebarHover : "transparent"

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: Math.round(4 * Theme.uiScale)
                            anchors.rightMargin: Math.round(4 * Theme.uiScale)
                            spacing: Math.round(6 * Theme.uiScale)

                            VectorIcon {
                                width: Math.round(11 * Theme.uiScale)
                                height: Math.round(11 * Theme.uiScale)
                                name: rightBar.graphExpanded ? "chevronDown" : "chevronRight"
                                color: Theme.textMuted
                            }

                            Text {
                                Layout.fillWidth: true
                                text: "提交图"
                                font.family: Theme.uiFont
                                font.pixelSize: Theme.fontSm
                                font.weight: Font.DemiBold
                                color: Theme.textPrimary
                                renderType: Text.NativeRendering
                            }
                        }

                        MouseArea {
                            id: graphHeaderMa
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: rightBar.graphExpanded = !rightBar.graphExpanded
                        }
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

                    ScrollBar.vertical: ScrollBar {
                        policy: ScrollBar.AsNeeded
                        width: 6
                    }

                    delegate: Item {
                        required property var modelData
                        required property int index
                        objectName: "git_commit_" + index
                        width: gitGraphList.width
                        height: Math.round(28 * Theme.uiScale)

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: Math.round(6 * Theme.uiScale)
                            anchors.rightMargin: Math.round(10 * Theme.uiScale)
                            spacing: Math.round(6 * Theme.uiScale)

                            // Vertical commit rail line + HEAD hollow ring / commit dot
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
                                height: Math.round(17 * Theme.uiScale)
                                width: Math.min(Math.round(82 * Theme.uiScale), refPillText.implicitWidth + Math.round(10 * Theme.uiScale))
                                radius: height / 2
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
                                font.family: terminalPrefs.fontFamily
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
                    text: "无提交记录"
                    font.family: Theme.uiFont
                    font.pixelSize: Theme.fontXs
                    color: Theme.textMuted
                    renderType: Text.NativeRendering
                }
            }

            Item {
                visible: !rightBar.changesExpanded && !rightBar.graphExpanded
                Layout.fillHeight: true
            }
        }
    }
}

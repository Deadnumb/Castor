import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Castor 1.0
import "../ui"

// Reusable Git Source Control panel (Changes + multi-lane Commit Graph) mountable in either sidebar.
ColumnLayout {
    id: panel
    objectName: "right_git_view"

    property var contextMenuHost: null
    property bool changesExpanded: agentBridge.gitDirtyCount > 0
    property bool graphExpanded: true
    property real changesHeightRatio: 0.36
    property string gitFeedback: ""

    readonly property int laneWidthPx: Math.round(13 * Theme.uiScale)
    readonly property int graphRowHeightPx: Math.round(29 * Theme.uiScale)
    readonly property int graphCanvasWidthPx: Math.max(
        Math.round(24 * Theme.uiScale),
        Math.min(Math.round(78 * Theme.uiScale), (gitGraphModel.maxColumns + 1) * laneWidthPx + Math.round(10 * Theme.uiScale))
    )
    readonly property var lanePalette: [
        Theme.gitLane0, Theme.gitLane1, Theme.gitLane2, Theme.gitLane3
    ]

    signal fileActivated(string title, string filePath)
    signal fileDoubleClicked(string title, string filePath)
    signal openGitGraphRequested()
    signal commitActivated(string commitHash, string shortHash, string subject)
    signal commitDoubleClicked(string commitHash, string shortHash, string subject)
    signal commitSplitRight(string commitHash, string shortHash, string subject)
    signal focusFilesRequested()

    spacing: 0

    function laneColor(idx) {
        return lanePalette[Math.abs(Number(idx || 0)) % lanePalette.length]
    }

    function statusColorFor(code) {
        if (code === "A" || code === "?") return Theme.statusGreen
        if (code === "D") return Theme.statusFailed
        if (code === "R") return Theme.textSecondary
        return Theme.statusAmber
    }

    function syncGraphRepo() {
        if (agentBridge.workspacePath.length > 0 && gitGraphModel.repoPath !== agentBridge.workspacePath) {
            gitGraphModel.repoPath = agentBridge.workspacePath
        }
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
            gitGraphModel.refresh()
        }
    }

    Component.onCompleted: syncGraphRepo()

    Connections {
        target: agentBridge
        ignoreUnknownSignals: true
        function onWorkspacePathChanged() { panel.syncGraphRepo() }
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
            ? Math.max(Math.round(112 * Theme.uiScale),
                       Math.min(Math.round(panel.height * 0.72), Math.round(panel.height * panel.changesHeightRatio)))
            : 100
        spacing: Math.round(6 * Theme.uiScale)

        Rectangle {
            Layout.fillWidth: true
            Layout.leftMargin: Math.round(10 * Theme.uiScale)
            Layout.rightMargin: Math.round(10 * Theme.uiScale)
            Layout.topMargin: Math.round(4 * Theme.uiScale)
            Layout.preferredHeight: Math.round(52 * Theme.uiScale)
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
            variant: gitCommitInput.text.trim().length > 0 ? "accent" : "surface"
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
                                    { id: "git_refresh_ctx", label: "刷新 Git 状态", icon: "refresh", action: function() { agentBridge.refreshGitStatus(); gitGraphModel.refresh() } }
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

    CastorSplitSash {
        objectName: "sash_sidebar_git_split"
        accessibleLabel: "Resize Changes and Commit Graph"
        Layout.fillWidth: true
        soft: true
        enabled: panel.changesExpanded && panel.graphExpanded
        onDragDelta: function(delta) {
            const avail = Math.max(200, panel.height)
            panel.changesHeightRatio = Math.max(0.16, Math.min(0.72, panel.changesHeightRatio + delta / avail))
        }
    }

    CastorSectionHeader {
        toggleObjectName: "btn_git_graph_toggle"
        accessibleName: "Toggle Commit Graph Section"
        Layout.fillWidth: true
        expanded: panel.graphExpanded
        title: "提交图谱"
        trailingMeta: gitGraphModel.headBranch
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
            tooltipText: "刷新"
            iconName: "refresh"
            iconSize: Math.round(12 * Theme.uiScale)
            implicitWidth: Math.round(24 * Theme.uiScale)
            implicitHeight: Math.round(24 * Theme.uiScale)
            onClicked: {
                panel.gitFeedback = ""
                agentBridge.refreshGitStatus()
                gitGraphModel.refresh()
            }
        }
    }

    ColumnLayout {
        visible: panel.graphExpanded
        Layout.fillWidth: true
        Layout.fillHeight: true
        Layout.preferredHeight: panel.changesExpanded ? 84 : 140
        spacing: Math.round(6 * Theme.uiScale)

        CastorTextField {
            id: graphFilterField
            objectName: "sidebar_git_graph_filter"
            inputObjectName: "sidebar_git_graph_filter_input"
            accessibleName: "Filter Sidebar Git Commits"
            leadingIcon: "search"
            placeholderText: "搜索提交信息 / SHA..."
            Layout.fillWidth: true
            Layout.leftMargin: Math.round(10 * Theme.uiScale)
            Layout.rightMargin: Math.round(10 * Theme.uiScale)
            Layout.topMargin: Math.round(2 * Theme.uiScale)
            implicitHeight: Math.round(28 * Theme.uiScale)
            onTextChanged: gitGraphModel.filterText = text
        }

        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true

            ListView {
                id: gitGraphList
                objectName: "git_graph_list"
                anchors.fill: parent
                clip: true
                topMargin: Math.round(2 * Theme.uiScale)
                bottomMargin: Math.round(10 * Theme.uiScale)
                spacing: 0
                boundsBehavior: Flickable.StopAtBounds
                model: gitGraphModel

                ScrollBar.vertical: CastorScrollBar {}

                delegate: Rectangle {
                    id: commitRow
                    required property int index
                    required property string commitHash
                    required property string shortHash
                    required property string subject
                    required property var refs
                    required property int column
                    required property int colorIndex
                    required property bool isHead
                    required property bool isMerge
                    required property var segments

                    readonly property bool isSelected: gitGraphModel.selectedCommitHash === commitHash

                    objectName: "git_commit_" + index
                    Accessible.role: Accessible.ListItem
                    Accessible.name: shortHash + " " + subject
                    width: gitGraphList.width
                    height: panel.graphRowHeightPx
                    color: isSelected ? Theme.sidebarActiveBg : (commitMa.containsMouse ? Theme.sidebarHover : "transparent")

                    RowLayout {
                        anchors.fill: parent
                        anchors.rightMargin: Math.round(8 * Theme.uiScale)
                        spacing: Math.round(4 * Theme.uiScale)

                        // Multi-lane colored vertical rails, Bezier merge curves, and commit nodes.
                        Canvas {
                            id: laneCanvas
                            Layout.preferredWidth: panel.graphCanvasWidthPx
                            Layout.fillHeight: true
                            antialiasing: true
                            renderTarget: Canvas.FramebufferObject
                            property color _themeAnchor: Theme.textPrimary

                            on_ThemeAnchorChanged: requestPaint()
                            onWidthChanged: requestPaint()
                            onHeightChanged: requestPaint()
                            Component.onCompleted: requestPaint()

                            Connections {
                                target: commitRow
                                function onSegmentsChanged() { laneCanvas.requestPaint() }
                                function onColumnChanged() { laneCanvas.requestPaint() }
                                function onColorIndexChanged() { laneCanvas.requestPaint() }
                                function onIsHeadChanged() { laneCanvas.requestPaint() }
                                function onIsMergeChanged() { laneCanvas.requestPaint() }
                            }

                            onPaint: {
                                const ctx = getContext("2d")
                                if (!ctx) return
                                ctx.clearRect(0, 0, width, height)

                                const lw = panel.laneWidthPx
                                const xOffset = Math.round(lw * 0.5) + Math.round(5 * Theme.uiScale)
                                const midY = height * 0.5
                                const segs = commitRow.segments || []

                                ctx.lineWidth = Math.max(1.4, 1.6 * Theme.uiScale)
                                ctx.lineCap = "round"

                                for (let i = 0; i < segs.length; ++i) {
                                    const s = segs[i]
                                    const x1 = xOffset + s.fromCol * lw
                                    const x2 = xOffset + s.toCol * lw
                                    ctx.strokeStyle = panel.laneColor(s.colorIndex).toString()
                                    ctx.beginPath()
                                    if (s.kind === "pass") {
                                        ctx.moveTo(x1, 0)
                                        ctx.lineTo(x1, height)
                                    } else if (s.kind === "in") {
                                        ctx.moveTo(x1, 0)
                                        if (s.fromCol === s.toCol) ctx.lineTo(x2, midY)
                                        else ctx.bezierCurveTo(x1, midY * 0.55, x2, midY * 0.45, x2, midY)
                                    } else if (s.kind === "out") {
                                        ctx.moveTo(x1, midY)
                                        if (s.fromCol === s.toCol) ctx.lineTo(x2, height)
                                        else ctx.bezierCurveTo(x1, midY + (height - midY) * 0.45, x2, midY + (height - midY) * 0.55, x2, height)
                                    }
                                    ctx.stroke()
                                }

                                const cx = xOffset + commitRow.column * lw
                                const dotColor = panel.laneColor(commitRow.colorIndex).toString()
                                const r = commitRow.isHead
                                    ? Math.round(4.2 * Theme.uiScale)
                                    : (commitRow.isMerge ? Math.round(4.0 * Theme.uiScale) : Math.round(3.3 * Theme.uiScale))

                                ctx.beginPath()
                                ctx.arc(cx, midY, r, 0, Math.PI * 2, false)
                                if (commitRow.isHead) {
                                    ctx.fillStyle = Theme.rightSidebarBg.toString()
                                    ctx.fill()
                                    ctx.lineWidth = Math.max(1.6, 1.8 * Theme.uiScale)
                                    ctx.strokeStyle = dotColor
                                    ctx.stroke()
                                } else {
                                    ctx.fillStyle = dotColor
                                    ctx.fill()
                                    if (commitRow.isMerge) {
                                        ctx.lineWidth = 1.2
                                        ctx.strokeStyle = Theme.rightSidebarBg.toString()
                                        ctx.stroke()
                                    }
                                }
                            }
                        }

                        Text {
                            Layout.fillWidth: true
                            text: commitRow.subject
                            font.family: Theme.uiFont
                            font.pixelSize: Theme.fontXs
                            font.weight: commitRow.isHead ? Font.Medium : Font.Normal
                            color: commitRow.isHead ? Theme.textPrimary : Theme.textSecondary
                            elide: Text.ElideRight
                            maximumLineCount: 1
                            renderType: Text.NativeRendering
                        }

                        Rectangle {
                            id: refPill
                            visible: commitRow.refs && commitRow.refs.length > 0
                            readonly property var primaryRef: (commitRow.refs && commitRow.refs.length > 0) ? commitRow.refs[0] : null
                            readonly property bool isHeadRef: Boolean(primaryRef && primaryRef.kind === "head")
                            readonly property int pillH: Math.round(16 * Theme.uiScale)
                            Layout.preferredHeight: pillH
                            Layout.preferredWidth: Math.min(Math.round(74 * Theme.uiScale), refPillText.implicitWidth + Math.round(10 * Theme.uiScale))
                            radius: Theme.radiusSm
                            color: isHeadRef ? Theme.m3PrimarySoft : Theme.sidebarActiveBg
                            border.width: 1
                            border.color: isHeadRef ? Theme.m3Primary : Theme.borderSoft

                            Text {
                                id: refPillText
                                anchors.fill: parent
                                anchors.leftMargin: Math.round(4 * Theme.uiScale)
                                anchors.rightMargin: Math.round(4 * Theme.uiScale)
                                verticalAlignment: Text.AlignVCenter
                                horizontalAlignment: Text.AlignHCenter
                                text: refPill.primaryRef ? String(refPill.primaryRef.name || "") : ""
                                font.family: Theme.monoFont
                                font.pixelSize: Math.max(9, Math.round(10 * Theme.uiScale))
                                font.weight: refPill.isHeadRef ? Font.DemiBold : Font.Medium
                                color: refPill.isHeadRef ? Theme.m3Primary : Theme.textSecondary
                                elide: Text.ElideRight
                                renderType: Text.NativeRendering
                            }
                        }
                    }

                    MouseArea {
                        id: commitMa
                        anchors.fill: parent
                        acceptedButtons: Qt.LeftButton | Qt.RightButton
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: function(mouse) {
                            if (mouse.button === Qt.RightButton) {
                                if (!panel.contextMenuHost) return
                                const fullSha = commitRow.commitHash || ""
                                const shortSha = commitRow.shortHash || ""
                                const subj = commitRow.subject || ""
                                panel.contextMenuHost.openContextMenu(commitMa, mouse.x, mouse.y, [
                                    { id: "commit_preview_diff", label: "预览提交 Diff", icon: "gitBrand", action: function() { gitGraphModel.selectCommit(fullSha); panel.commitActivated(fullSha, shortSha, subj) } },
                                    { id: "commit_pin_diff", label: "固定打开提交 Diff", icon: "check", action: function() { gitGraphModel.selectCommit(fullSha); panel.commitDoubleClicked(fullSha, shortSha, subj) } },
                                    { id: "commit_split_diff", label: "在右侧分屏对比 Diff", icon: "splitV", action: function() { gitGraphModel.selectCommit(fullSha); panel.commitSplitRight(fullSha, shortSha, subj) } },
                                    { separator: true },
                                    { id: "commit_copy_short", label: "复制短 SHA (" + shortSha + ")", icon: "copy", enabled: shortSha.length > 0, action: function() { gitGraphModel.copyToClipboard(shortSha) } },
                                    { id: "commit_copy_sha", label: "复制完整 SHA", icon: "copy", enabled: fullSha.length > 0, action: function() { gitGraphModel.copyToClipboard(fullSha) } },
                                    { id: "commit_copy_msg", label: "复制提交说明", icon: "doc", enabled: subj.length > 0, action: function() { gitGraphModel.copyToClipboard(subj) } },
                                    { separator: true },
                                    { id: "commit_refresh", label: "刷新提交图", icon: "refresh", action: function() { gitGraphModel.refresh() } }
                                ])
                                return
                            }
                            gitGraphModel.selectCommit(commitRow.commitHash)
                            panel.commitActivated(commitRow.commitHash, commitRow.shortHash, commitRow.subject)
                        }
                        onDoubleClicked: function(mouse) {
                            if (mouse.button !== Qt.LeftButton) return
                            gitGraphModel.selectCommit(commitRow.commitHash)
                            panel.commitDoubleClicked(commitRow.commitHash, commitRow.shortHash, commitRow.subject)
                        }
                    }
                }
            }

            Text {
                visible: gitGraphList.count === 0 && !gitGraphModel.loading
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

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Castor 1.0
import "../components"
import "../ui"

// Interactive Git commit graph tab with virtualized swimlane rendering,
// ref filtering, context-menu branch/checkout actions, and inline commit diff inspector.
Rectangle {
    id: pane
    objectName: "git_graph_pane"
    color: Theme.centerBg

    property string paneId: ""
    property string repoPath: ""
    property string zoomCategory: "code"
    property bool isActivePane: true
    property int cornerActionsInset: 0
    property var contextMenuHost: null
    signal paneActivated()

    onActiveFocusChanged: if (activeFocus) paneActivated()

    PointHandler {
        acceptedButtons: Qt.LeftButton | Qt.RightButton
        onActiveChanged: if (active) pane.paneActivated()
    }

    property string branchDialogTargetHash: ""
    property string branchDialogTargetShort: ""

    readonly property string effectiveRepoPath: repoPath.length > 0 ? repoPath : agentBridge.workspacePath
    readonly property int laneWidthPx: Math.round(14 * Theme.uiScale)
    readonly property int graphRowHeightPx: Math.round(28 * Theme.uiScale)
    readonly property int graphCanvasWidthPx: Math.max(
        Math.round(28 * Theme.uiScale),
        Math.min(Math.round(260 * Theme.uiScale), (gitGraphModel.maxColumns + 1) * laneWidthPx + Math.round(10 * Theme.uiScale))
    )
    readonly property var lanePalette: [
        Theme.effortGrad0, Theme.effortGrad1, Theme.effortGrad2, Theme.effortGrad3,
        Theme.gitLaneBranch, Theme.syntaxNumber, Theme.syntaxType, Theme.vendorClaude
    ]

    function laneColor(idx) {
        return lanePalette[Math.abs(Number(idx || 0)) % lanePalette.length]
    }

    function fileStatusColor(code) {
        if (code === "A" || code === "C") return Theme.statusGreen
        if (code === "D") return Theme.statusFailed
        if (code === "R" || code === "T") return Theme.syntaxType
        return Theme.statusAmber
    }

    function primaryRefForCheckout(refs, fallbackHash) {
        if (!refs || refs.length === 0) return fallbackHash
        for (let i = 0; i < refs.length; ++i) {
            if (refs[i].kind === "local") return refs[i].name
        }
        for (let j = 0; j < refs.length; ++j) {
            if (refs[j].kind === "tag") return refs[j].name
        }
        return fallbackHash
    }

    function syncRepo() {
        if (effectiveRepoPath.length > 0 && gitGraphModel.repoPath !== effectiveRepoPath) {
            gitGraphModel.repoPath = effectiveRepoPath
        }
    }

    function openCreateBranchDialog(commitHash, shortHash) {
        branchDialogTargetHash = commitHash
        branchDialogTargetShort = shortHash || commitHash.slice(0, 7)
        newBranchInput.text = ""
        createBranchPopup.open()
        Qt.callLater(function() { newBranchInput.focusInput() })
    }

    function submitCreateBranch() {
        const name = newBranchInput.text.trim()
        if (name.length === 0 || branchDialogTargetHash.length === 0) return
        if (gitGraphModel.createBranch(name, branchDialogTargetHash)) {
            createBranchPopup.close()
        }
    }

    Component.onCompleted: syncRepo()
    onEffectiveRepoPathChanged: syncRepo()
    onIsActivePaneChanged: { if (isActivePane) syncRepo() }

    Connections {
        target: gitGraphModel
        function onRepoMutated() { agentBridge.refreshGitStatus() }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // Top compact toolbar
        Rectangle {
            objectName: "git_graph_toolbar"
            Layout.fillWidth: true
            Layout.preferredHeight: Math.round(42 * Theme.uiScale)
            color: Theme.paneHeaderBg

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: Math.round(10 * Theme.uiScale)
                anchors.rightMargin: Math.round(10 * Theme.uiScale) + pane.cornerActionsInset
                spacing: Math.round(8 * Theme.uiScale)

                CastorTextField {
                    id: filterField
                    objectName: "git_graph_filter"
                    inputObjectName: "git_graph_filter_input"
                    accessibleName: "Filter Git Commits and Branches"
                    leadingIcon: "search"
                    placeholderText: "Filter branch, subject, author, SHA"
                    Layout.fillWidth: true
                    Layout.maximumWidth: Math.round(360 * Theme.uiScale)
                    implicitHeight: Math.round(28 * Theme.uiScale)
                    onTextChanged: gitGraphModel.filterText = text
                }

                Rectangle {
                    visible: gitGraphModel.headBranch.length > 0
                    Layout.preferredHeight: Math.round(22 * Theme.uiScale)
                    Layout.preferredWidth: headBranchLabel.implicitWidth + Math.round(14 * Theme.uiScale)
                    radius: height / 2
                    color: Theme.sidebarActiveBg
                    border.width: 1
                    border.color: Theme.borderSoft

                    RowLayout {
                        anchors.centerIn: parent
                        spacing: Math.round(4 * Theme.uiScale)
                        VectorIcon {
                            Layout.preferredWidth: Math.round(11 * Theme.uiScale)
                            Layout.preferredHeight: Math.round(11 * Theme.uiScale)
                            name: "branch"
                            color: Theme.textPrimary
                        }
                        Text {
                            id: headBranchLabel
                            text: gitGraphModel.headBranch
                            font.family: Theme.monoFont
                            font.pixelSize: Theme.fontXs
                            font.weight: Font.Medium
                            color: Theme.textPrimary
                            renderType: Text.NativeRendering
                        }
                    }
                }

                Item { Layout.fillWidth: true }

                Text {
                    visible: gitGraphModel.count > 0
                    text: String(gitGraphModel.count)
                    font.family: Theme.monoFont
                    font.pixelSize: Theme.fontXs
                    color: Theme.textMuted
                    renderType: Text.NativeRendering
                }

                CastorIconButton {
                    objectName: "btn_git_graph_refresh"
                    accessibleName: "Refresh Git Graph"
                    tooltipText: "刷新"
                    iconName: "refresh"
                    iconSize: Math.round(13 * Theme.uiScale)
                    implicitWidth: Math.round(26 * Theme.uiScale)
                    implicitHeight: Math.round(26 * Theme.uiScale)
                    onClicked: {
                        gitGraphModel.clearStatus()
                        gitGraphModel.refresh()
                    }
                }
            }

            CastorDivider { anchors { left: parent.left; right: parent.right; bottom: parent.bottom } }
        }

        // Inline status/error banner when checkout or branch actions report feedback
        Rectangle {
            visible: gitGraphModel.errorMessage.length > 0 || gitGraphModel.statusMessage.length > 0
            Layout.fillWidth: true
            Layout.preferredHeight: Math.round(26 * Theme.uiScale)
            color: gitGraphModel.errorMessage.length > 0 ? Theme.diffDelBg : Theme.centerSubtleBg

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: Math.round(10 * Theme.uiScale)
                anchors.rightMargin: Math.round(6 * Theme.uiScale)
                spacing: Math.round(6 * Theme.uiScale)

                Text {
                    Layout.fillWidth: true
                    text: gitGraphModel.errorMessage.length > 0 ? gitGraphModel.errorMessage : gitGraphModel.statusMessage
                    font.family: Theme.uiFont
                    font.pixelSize: Theme.fontXs
                    color: gitGraphModel.errorMessage.length > 0 ? Theme.diffDelFg : Theme.textSecondary
                    elide: Text.ElideRight
                    renderType: Text.NativeRendering
                }

                CastorIconButton {
                    objectName: "btn_git_graph_dismiss_status"
                    accessibleName: "Dismiss Status"
                    iconName: "close"
                    iconSize: Math.round(10 * Theme.uiScale)
                    implicitWidth: Math.round(20 * Theme.uiScale)
                    implicitHeight: Math.round(20 * Theme.uiScale)
                    onClicked: gitGraphModel.clearStatus()
                }
            }

            CastorDivider { anchors { left: parent.left; right: parent.right; bottom: parent.bottom } soft: true }
        }

        // Main virtualized commit graph list
        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumHeight: Math.round(120 * Theme.uiScale)

            ListView {
                id: graphListView
                objectName: "git_graph_commit_list"
                anchors.fill: parent
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                model: gitGraphModel
                ScrollBar.vertical: CastorScrollBar {}

                delegate: Rectangle {
                    id: commitRow
                    required property int index
                    required property string commitHash
                    required property string shortHash
                    required property string subject
                    required property string author
                    required property string relativeDate
                    required property var refs
                    required property int column
                    required property int colorIndex
                    required property bool isHead
                    required property bool isMerge
                    required property var segments

                    readonly property bool isSelected: gitGraphModel.selectedCommitHash === commitHash

                    objectName: "git_graph_row_" + index
                    Accessible.role: Accessible.ListItem
                    Accessible.name: shortHash + " " + subject
                    width: graphListView.width
                    height: pane.graphRowHeightPx
                    color: isSelected ? Theme.sidebarActiveBg : (rowMa.containsMouse ? Theme.sidebarHover : "transparent")

                    RowLayout {
                        anchors.fill: parent
                        anchors.rightMargin: Math.round(12 * Theme.uiScale)
                        spacing: Math.round(8 * Theme.uiScale)

                        // Lightweight per-row swimlane canvas (zero QtQuick.Shapes)
                        Canvas {
                            id: laneCanvas
                            Layout.preferredWidth: pane.graphCanvasWidthPx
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

                                const lw = pane.laneWidthPx
                                const xOffset = Math.round(lw * 0.5) + Math.round(4 * Theme.uiScale)
                                const midY = height * 0.5
                                const segs = commitRow.segments || []

                                ctx.lineWidth = Math.max(1.5, 1.7 * Theme.uiScale)
                                ctx.lineCap = "round"

                                for (let i = 0; i < segs.length; ++i) {
                                    const s = segs[i]
                                    const x1 = xOffset + s.fromCol * lw
                                    const x2 = xOffset + s.toCol * lw
                                    ctx.strokeStyle = pane.laneColor(s.colorIndex).toString()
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
                                const dotColor = pane.laneColor(commitRow.colorIndex).toString()
                                const r = commitRow.isHead
                                    ? Math.round(4.6 * Theme.uiScale)
                                    : (commitRow.isMerge ? Math.round(4.2 * Theme.uiScale) : Math.round(3.4 * Theme.uiScale))

                                ctx.beginPath()
                                ctx.arc(cx, midY, r, 0, Math.PI * 2, false)
                                if (commitRow.isHead) {
                                    ctx.fillStyle = Theme.centerBg.toString()
                                    ctx.fill()
                                    ctx.lineWidth = Math.max(1.8, 2.0 * Theme.uiScale)
                                    ctx.strokeStyle = dotColor
                                    ctx.stroke()
                                } else {
                                    ctx.fillStyle = dotColor
                                    ctx.fill()
                                    if (commitRow.isMerge) {
                                        ctx.lineWidth = 1.2
                                        ctx.strokeStyle = Theme.centerBg.toString()
                                        ctx.stroke()
                                    }
                                }
                            }
                        }

                        // Inline branch / remote / tag / HEAD badges
                        Row {
                            visible: commitRow.refs && commitRow.refs.length > 0
                            spacing: Math.round(4 * Theme.uiScale)
                            Layout.alignment: Qt.AlignVCenter

                            Repeater {
                                model: commitRow.refs ? commitRow.refs.slice(0, 4) : []
                                delegate: Rectangle {
                                    required property var modelData
                                    readonly property bool isHeadBadge: modelData.kind === "head"
                                    readonly property bool isTagBadge: modelData.kind === "tag"
                                    readonly property bool isRemoteBadge: modelData.kind === "remote"
                                    height: Math.round(17 * Theme.uiScale)
                                    width: Math.min(Math.round(116 * Theme.uiScale), refText.implicitWidth + Math.round(10 * Theme.uiScale))
                                    radius: Theme.radiusSm
                                    color: isHeadBadge ? Theme.accent
                                                       : (isTagBadge ? Theme.diffHunkBg : (isRemoteBadge ? Theme.centerSubtleBg : Theme.sidebarActiveBg))
                                    border.width: isHeadBadge ? 0 : 1
                                    border.color: Theme.borderSoft

                                    Text {
                                        id: refText
                                        anchors.fill: parent
                                        anchors.leftMargin: Math.round(5 * Theme.uiScale)
                                        anchors.rightMargin: Math.round(5 * Theme.uiScale)
                                        verticalAlignment: Text.AlignVCenter
                                        horizontalAlignment: Text.AlignHCenter
                                        text: modelData.name || ""
                                        font.family: Theme.monoFont
                                        font.pixelSize: Math.max(9, Math.round(10 * Theme.uiScale))
                                        font.weight: isHeadBadge ? Font.DemiBold : Font.Medium
                                        color: isHeadBadge ? Theme.accentForeground : (isTagBadge ? Theme.syntaxNumber : Theme.textSecondary)
                                        elide: Text.ElideRight
                                        renderType: Text.NativeRendering
                                    }
                                }
                            }
                        }

                        Text {
                            Layout.fillWidth: true
                            text: commitRow.subject
                            font.family: Theme.uiFont
                            font.pixelSize: Theme.fontSm
                            font.weight: commitRow.isHead ? Font.Medium : Font.Normal
                            color: commitRow.isHead ? Theme.textPrimary : Theme.textSecondary
                            elide: Text.ElideRight
                            maximumLineCount: 1
                            renderType: Text.NativeRendering
                        }

                        Text {
                            Layout.preferredWidth: Math.round(110 * Theme.uiScale)
                            text: commitRow.author
                            font.family: Theme.uiFont
                            font.pixelSize: Theme.fontXs
                            color: Theme.textMuted
                            elide: Text.ElideRight
                            horizontalAlignment: Text.AlignRight
                            maximumLineCount: 1
                            renderType: Text.NativeRendering
                        }

                        Text {
                            Layout.preferredWidth: Math.round(64 * Theme.uiScale)
                            text: commitRow.relativeDate
                            font.family: Theme.uiFont
                            font.pixelSize: Theme.fontXs
                            color: Theme.textMuted
                            horizontalAlignment: Text.AlignRight
                            maximumLineCount: 1
                            renderType: Text.NativeRendering
                        }

                        Text {
                            Layout.preferredWidth: Math.round(58 * Theme.uiScale)
                            text: commitRow.shortHash
                            font.family: Theme.monoFont
                            font.pixelSize: Theme.fontXs
                            color: Theme.textMuted
                            horizontalAlignment: Text.AlignRight
                            renderType: Text.NativeRendering
                        }
                    }

                    MouseArea {
                        id: rowMa
                        objectName: "git_graph_row_ma_" + commitRow.index
                        Accessible.role: Accessible.ListItem
                        Accessible.name: "Select commit " + commitRow.shortHash
                        anchors.fill: parent
                        acceptedButtons: Qt.LeftButton | Qt.RightButton
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: function(mouse) {
                            if (mouse.button === Qt.RightButton) {
                                if (!pane.contextMenuHost) return
                                const hash = commitRow.commitHash
                                const shortSha = commitRow.shortHash
                                const subj = commitRow.subject
                                const target = pane.primaryRefForCheckout(commitRow.refs, hash)
                                pane.contextMenuHost.openContextMenu(rowMa, mouse.x, mouse.y, [
                                    { id: "gg_copy_sha", label: "复制 SHA", icon: "copy", action: function() { gitGraphModel.copyToClipboard(hash) } },
                                    { id: "gg_copy_subj", label: "复制提交说明", icon: "doc", enabled: subj.length > 0, action: function() { gitGraphModel.copyToClipboard(subj) } },
                                    { separator: true },
                                    { id: "gg_checkout", label: "检出 " + (target === hash ? shortSha : target), icon: "branch", action: function() { gitGraphModel.checkoutRef(target) } },
                                    { id: "gg_create_branch", label: "在此创建分支...", icon: "plus", action: function() { pane.openCreateBranchDialog(hash, shortSha) } },
                                    { separator: true },
                                    { id: "gg_refresh", label: "刷新", icon: "refresh", action: function() { gitGraphModel.refresh() } }
                                ])
                                return
                            }
                            gitGraphModel.selectCommit(commitRow.commitHash)
                        }
                    }
                }
            }

            Text {
                visible: graphListView.count === 0 && !gitGraphModel.loading
                anchors.centerIn: parent
                text: pane.effectiveRepoPath.length === 0 ? "未打开仓库" : "无匹配提交"
                font.family: Theme.uiFont
                font.pixelSize: Theme.fontSm
                color: Theme.textMuted
                renderType: Text.NativeRendering
            }
        }

        // Collapsible bottom commit inspector split (changed files + unified diff)
        Rectangle {
            objectName: "git_graph_inspector"
            visible: gitGraphModel.selectedCommitHash.length > 0
            Layout.fillWidth: true
            Layout.preferredHeight: Math.max(Math.round(180 * Theme.uiScale), Math.round(pane.height * 0.40))
            color: Theme.rightSidebarBg

            CastorDivider { anchors { left: parent.left; right: parent.right; top: parent.top } }

            ColumnLayout {
                anchors.fill: parent
                anchors.topMargin: 1
                spacing: 0

                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: Math.round(32 * Theme.uiScale)
                    color: Theme.paneHeaderBg

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: Math.round(10 * Theme.uiScale)
                        anchors.rightMargin: Math.round(8 * Theme.uiScale)
                        spacing: Math.round(8 * Theme.uiScale)

                        Text {
                            text: gitGraphModel.selectedCommitShortHash
                            font.family: Theme.monoFont
                            font.pixelSize: Theme.fontXs
                            font.weight: Font.DemiBold
                            color: Theme.textPrimary
                            renderType: Text.NativeRendering
                        }
                        Text {
                            Layout.fillWidth: true
                            text: gitGraphModel.selectedCommitSubject
                            font.family: Theme.uiFont
                            font.pixelSize: Theme.fontSm
                            color: Theme.textPrimary
                            elide: Text.ElideRight
                            renderType: Text.NativeRendering
                        }
                        Text {
                            text: gitGraphModel.selectedCommitAuthor
                            font.family: Theme.uiFont
                            font.pixelSize: Theme.fontXs
                            color: Theme.textSecondary
                            renderType: Text.NativeRendering
                        }
                        Text {
                            text: gitGraphModel.selectedCommitDate
                            font.family: Theme.uiFont
                            font.pixelSize: Theme.fontXs
                            color: Theme.textMuted
                            renderType: Text.NativeRendering
                        }
                        CastorIconButton {
                            objectName: "btn_git_inspector_close"
                            accessibleName: "Close Commit Inspector"
                            iconName: "close"
                            iconSize: Math.round(12 * Theme.uiScale)
                            implicitWidth: Math.round(24 * Theme.uiScale)
                            implicitHeight: Math.round(24 * Theme.uiScale)
                            onClicked: gitGraphModel.clearSelection()
                        }
                    }

                    CastorDivider { anchors { left: parent.left; right: parent.right; bottom: parent.bottom } soft: true }
                }

                RowLayout {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    spacing: 0

                    ListView {
                        id: changedFilesList
                        objectName: "git_graph_changed_files"
                        Layout.preferredWidth: Math.min(Math.round(280 * Theme.uiScale), Math.round(pane.width * 0.34))
                        Layout.fillHeight: true
                        clip: true
                        boundsBehavior: Flickable.StopAtBounds
                        model: gitGraphModel.selectedCommitFiles
                        ScrollBar.vertical: CastorScrollBar {}

                        delegate: Rectangle {
                            id: fileRow
                            required property var modelData
                            required property int index
                            readonly property bool isSelectedFile: gitGraphModel.selectedFilePath === modelData.path
                            objectName: "git_graph_file_" + index
                            Accessible.role: Accessible.ListItem
                            Accessible.name: modelData.path || ""
                            width: changedFilesList.width
                            height: Math.round(26 * Theme.uiScale)
                            color: isSelectedFile ? Theme.sidebarActiveBg : (fileRowMa.containsMouse ? Theme.sidebarHover : "transparent")

                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: Math.round(10 * Theme.uiScale)
                                anchors.rightMargin: Math.round(8 * Theme.uiScale)
                                spacing: Math.round(6 * Theme.uiScale)

                                Text {
                                    Layout.preferredWidth: Math.round(12 * Theme.uiScale)
                                    text: modelData.status || "M"
                                    font.family: Theme.monoFont
                                    font.pixelSize: Theme.fontXs
                                    font.weight: Font.DemiBold
                                    color: pane.fileStatusColor(modelData.status)
                                    renderType: Text.NativeRendering
                                }
                                Text {
                                    Layout.fillWidth: true
                                    text: modelData.name || modelData.path || ""
                                    font.family: Theme.uiFont
                                    font.pixelSize: Theme.fontXs
                                    color: isSelectedFile ? Theme.textPrimary : Theme.textSecondary
                                    elide: Text.ElideRight
                                    renderType: Text.NativeRendering
                                }
                                Text {
                                    visible: (modelData.additions || 0) > 0
                                    text: "+" + modelData.additions
                                    font.family: Theme.monoFont
                                    font.pixelSize: Theme.fontXs
                                    color: Theme.diffAddFg
                                    renderType: Text.NativeRendering
                                }
                                Text {
                                    visible: (modelData.deletions || 0) > 0
                                    text: "-" + modelData.deletions
                                    font.family: Theme.monoFont
                                    font.pixelSize: Theme.fontXs
                                    color: Theme.diffDelFg
                                    renderType: Text.NativeRendering
                                }
                            }

                            MouseArea {
                                id: fileRowMa
                                objectName: "git_graph_file_ma_" + fileRow.index
                                Accessible.role: Accessible.ListItem
                                Accessible.name: "Inspect file " + (fileRow.modelData.path || "")
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: gitGraphModel.selectFile(fileRow.modelData.path)
                            }
                        }
                    }

                    CastorDivider { vertical: true; Layout.fillHeight: true; soft: true }

                    Rectangle {
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        color: Theme.centerBg

                        ListView {
                            id: diffListView
                            objectName: "git_graph_diff_list"
                            anchors.fill: parent
                            clip: true
                            boundsBehavior: Flickable.StopAtBounds
                            model: gitGraphModel.selectedFileDiffLines
                            ScrollBar.vertical: CastorScrollBar {}

                            delegate: Rectangle {
                                required property var modelData
                                readonly property string origin: modelData.origin || " "
                                width: diffListView.width
                                height: Math.round(20 * Theme.uiScale)
                                color: origin === "+" ? Theme.diffAddBg
                                                      : (origin === "-" ? Theme.diffDelBg
                                                                        : (origin === "@" ? Theme.diffHunkBg : "transparent"))

                                RowLayout {
                                    anchors.fill: parent
                                    anchors.leftMargin: Math.round(6 * Theme.uiScale)
                                    anchors.rightMargin: Math.round(8 * Theme.uiScale)
                                    spacing: Math.round(6 * Theme.uiScale)

                                    Text {
                                        visible: origin !== "@" && origin !== "i"
                                        Layout.preferredWidth: Math.round(32 * Theme.uiScale)
                                        text: modelData.oldLineNo > 0 ? String(modelData.oldLineNo) : ""
                                        font.family: Theme.monoFont
                                        font.pixelSize: Math.max(10, Theme.fontXs - 1)
                                        color: Theme.gutterText
                                        horizontalAlignment: Text.AlignRight
                                        renderType: Text.NativeRendering
                                    }
                                    Text {
                                        visible: origin !== "@" && origin !== "i"
                                        Layout.preferredWidth: Math.round(32 * Theme.uiScale)
                                        text: modelData.newLineNo > 0 ? String(modelData.newLineNo) : ""
                                        font.family: Theme.monoFont
                                        font.pixelSize: Math.max(10, Theme.fontXs - 1)
                                        color: Theme.gutterText
                                        horizontalAlignment: Text.AlignRight
                                        renderType: Text.NativeRendering
                                    }
                                    Text {
                                        visible: origin !== "@" && origin !== "i"
                                        Layout.preferredWidth: Math.round(12 * Theme.uiScale)
                                        text: origin
                                        font.family: Theme.monoFont
                                        font.pixelSize: Theme.fontXs
                                        color: origin === "+" ? Theme.diffAddFg : (origin === "-" ? Theme.diffDelFg : Theme.textMuted)
                                        horizontalAlignment: Text.AlignHCenter
                                        renderType: Text.NativeRendering
                                    }
                                    Text {
                                        Layout.fillWidth: true
                                        text: modelData.text || ""
                                        font.family: Theme.monoFont
                                        font.pixelSize: Theme.fontXs
                                        color: origin === "+" ? Theme.diffAddFg
                                                              : (origin === "-" ? Theme.diffDelFg
                                                                                : (origin === "@" ? Theme.diffHunkFg
                                                                                                  : (origin === "i" ? Theme.textMuted : Theme.codeText)))
                                        elide: Text.ElideRight
                                        maximumLineCount: 1
                                        renderType: Text.NativeRendering
                                    }
                                }
                            }
                        }

                        Text {
                            visible: diffListView.count === 0
                            anchors.centerIn: parent
                            text: gitGraphModel.selectedCommitFiles.length === 0 ? "无文件改动" : "选择文件查看 diff"
                            font.family: Theme.uiFont
                            font.pixelSize: Theme.fontXs
                            color: Theme.textMuted
                            renderType: Text.NativeRendering
                        }
                    }
                }
            }
        }
    }

    // Compact modal dialog to create a new branch at the selected commit
    CastorPopup {
        id: createBranchPopup
        objectName: "git_graph_create_branch_popup"
        modal: true
        anchors.centerIn: Overlay.overlay
        width: Math.round(340 * Theme.uiScale)
        padding: Math.round(16 * Theme.uiScale)

        contentItem: ColumnLayout {
            spacing: Math.round(12 * Theme.uiScale)

            Text {
                text: "创建分支 · " + pane.branchDialogTargetShort
                font.family: Theme.uiFont
                font.pixelSize: Theme.fontMd
                font.weight: Font.Medium
                color: Theme.textPrimary
                renderType: Text.NativeRendering
            }

            CastorTextField {
                id: newBranchInput
                objectName: "git_graph_new_branch_field"
                inputObjectName: "git_graph_new_branch_input"
                accessibleName: "New Branch Name"
                leadingIcon: "branch"
                placeholderText: "feature/my-branch"
                Layout.fillWidth: true
                onAccepted: pane.submitCreateBranch()
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: Math.round(8 * Theme.uiScale)
                Item { Layout.fillWidth: true }

                CastorButton {
                    objectName: "btn_git_branch_cancel"
                    accessibleName: "Cancel Branch Creation"
                    variant: "surface"
                    text: "取消"
                    onClicked: createBranchPopup.close()
                }
                CastorButton {
                    objectName: "btn_git_branch_confirm"
                    accessibleName: "Create Branch"
                    variant: "accent"
                    text: "创建"
                    onClicked: pane.submitCreateBranch()
                }
            }
        }
    }
}

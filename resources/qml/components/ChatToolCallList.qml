import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Castor 1.0
import "../ui"

// Calm collapsible tool-call timeline. Groups 2+ calls behind a quiet summary
// row (keeping live running calls visible) and strips shell-wrapper noise from titles.
ColumnLayout {
    id: toolList
    property int rowIndex: 0
    property real messageSeq: 0
    property var toolCalls: []
    property bool groupExpanded: false
    spacing: Math.round(3 * Theme.uiScale)

    readonly property var safeCalls: toolCalls || []
    readonly property int totalCount: safeCalls.length
    readonly property bool shouldGroup: totalCount >= 2

    readonly property var groupStats: {
        let running = 0
        let failed = 0
        let commands = 0
        for (let i = 0; i < safeCalls.length; ++i) {
            const c = safeCalls[i]
            if (!c) continue
            const st = String(c.status || "running")
            if (st === "running") ++running
            else if (st === "failed") ++failed
            if (String(c.kind || "") === "command") ++commands
        }
        return { running: running, failed: failed, commands: commands }
    }

    readonly property bool allCommands: totalCount > 0 && groupStats.commands === totalCount
    readonly property string groupSummaryText: {
        const done = totalCount - groupStats.running
        if (groupStats.running > 0) {
            return (allCommands ? "正在运行命令 (" : "正在执行操作 (") + done + "/" + totalCount + ")"
        }
        const base = allCommands
            ? ("已运行 " + totalCount + " 条命令")
            : ("已完成 " + totalCount + " 项操作")
        return groupStats.failed > 0 ? (base + " · " + groupStats.failed + " 个失败") : base
    }

    function iconForKind(kind) {
        if (kind === "command") return "terminal"
        if (kind === "file") return "code"
        if (kind === "search") return "search"
        return "tools"
    }

    function kindLabel(kind) {
        if (kind === "command") return "运行命令"
        if (kind === "file") return "修改文件"
        if (kind === "search") return "检索"
        return "工具调用"
    }

    function cleanCommandTitle(rawTitle, kind) {
        let s = String(rawTitle || "").trim()
        if (kind !== "command" || s.length === 0) return s
        const shellRe = /^(?:"[^"]*(?:pwsh|powershell|cmd|bash|sh|zsh)(?:\.exe)?"|'[^']*(?:pwsh|powershell|cmd|bash|sh|zsh)(?:\.exe)?'|\S*(?:pwsh|powershell|cmd|bash|sh|zsh)(?:\.exe)?)\s+(?:(?:-\w+|\/\w+)(?:\s+(?![-/"'])\S+)?\s+)*(?:-Command|-c|\/c|\/k|-lc|-cl)\s+([\s\S]+)$/i
        const m = s.match(shellRe)
        if (m && m[1]) {
            s = m[1].trim()
            if (s.length >= 2 && ((s.charAt(0) === '"' && s.charAt(s.length - 1) === '"')
                                  || (s.charAt(0) === "'" && s.charAt(s.length - 1) === "'"))) {
                s = s.slice(1, -1).trim()
            }
        }
        return s.replace(/\s+/g, " ")
    }

    // Grouped summary row shown whenever 2+ tool calls belong to one turn
    Rectangle {
        id: groupSummaryRow
        visible: toolList.shouldGroup
        readonly property bool isUnitSelected: TranscriptUnit.selected
        Layout.minimumWidth: 0
        Layout.maximumWidth: Math.max(40, toolList.width)
        Layout.preferredWidth: Math.min(Math.max(40, toolList.width),
                                        groupSummaryContent.implicitWidth + Math.round(14 * Theme.uiScale))
        implicitHeight: Math.round(26 * Theme.uiScale)
        radius: Theme.radiusControl
        color: isUnitSelected
            ? Theme.accentSelection
            : (groupMa.containsMouse ? Theme.sidebarHover : "transparent")
        border.width: isUnitSelected ? 1 : 0
        border.color: isUnitSelected ? Theme.linkColor : "transparent"

        Behavior on color { ColorAnimation { duration: Theme.motionInstantMs } }
        Behavior on border.color { ColorAnimation { duration: Theme.motionInstantMs } }

        TranscriptUnit.messageSeq: (toolList.shouldGroup && !toolList.groupExpanded) ? toolList.messageSeq : 0
        TranscriptUnit.unitId: 299
        TranscriptUnit.sub: 0
        TranscriptUnit.role: TranscriptUnit.Atomic
        TranscriptUnit.pieceKind: TranscriptUnit.AtomicCard
        TranscriptUnit.exportText: toolList.groupSummaryText

        RowLayout {
            id: groupSummaryContent
            anchors.verticalCenter: parent.verticalCenter
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.leftMargin: Math.round(4 * Theme.uiScale)
            anchors.rightMargin: Math.round(6 * Theme.uiScale)
            spacing: Math.round(6 * Theme.uiScale)

            CastorRingSpinner {
                visible: toolList.groupStats.running > 0
                running: visible
                Layout.preferredWidth: Math.round(13 * Theme.uiScale)
                Layout.preferredHeight: Math.round(13 * Theme.uiScale)
            }

            VectorIcon {
                visible: toolList.groupStats.running === 0
                Layout.preferredWidth: Math.round(13 * Theme.uiScale)
                Layout.preferredHeight: Math.round(13 * Theme.uiScale)
                name: toolList.allCommands ? "terminal" : "tools"
                color: Theme.textMuted
            }

            Text {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                text: toolList.groupSummaryText
                font.family: Theme.uiFont
                font.pixelSize: Theme.fontSm
                font.weight: Font.Normal
                color: Theme.textSecondary
                elide: Text.ElideRight
                renderType: Text.NativeRendering
            }

            VectorIcon {
                Layout.preferredWidth: Math.round(11 * Theme.uiScale)
                Layout.preferredHeight: Math.round(11 * Theme.uiScale)
                name: "chevronRight"
                color: Theme.textMuted
                rotation: toolList.groupExpanded ? 90 : 0
                Behavior on rotation { NumberAnimation { duration: Theme.motionFastMs; easing.type: Easing.OutCubic } }
            }
        }

        MouseArea {
            id: groupMa
            objectName: "chat_tool_group_toggle_" + toolList.rowIndex
            Accessible.role: Accessible.Button
            Accessible.name: (toolList.groupExpanded ? "Collapse " : "Expand ") + toolList.groupSummaryText
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: toolList.groupExpanded = !toolList.groupExpanded
        }
    }

    Repeater {
        model: toolList.safeCalls
        delegate: ColumnLayout {
            id: card
            required property var modelData
            required property int index
            property bool expanded: false
            property bool copied: false

            readonly property string status: String(modelData.status || "running")
            readonly property bool isRunning: status === "running"
            readonly property bool isFailed: status === "failed"
            readonly property bool rowShown: !toolList.shouldGroup || toolList.groupExpanded || isRunning
            readonly property string rawTitleText: String(modelData.title || toolList.kindLabel(modelData.kind))
            readonly property string titleText: toolList.cleanCommandTitle(rawTitleText, modelData.kind)
            readonly property string detailText: String(modelData.detail || "")
            readonly property string outputText: String(modelData.output || "")
            readonly property string durText: String(modelData.durationText || "")
            readonly property bool canExpand: detailText.length > 0 || outputText.length > 0
            readonly property string combinedOutput: {
                if (card.detailText.length > 0 && card.outputText.length > 0) {
                    return "$ " + card.detailText + "\n\n" + card.outputText
                }
                return card.outputText.length > 0 ? card.outputText : ("$ " + card.detailText)
            }

            objectName: "chat_tool_card_" + card.index
            visible: card.rowShown
            Layout.fillWidth: true
            Layout.leftMargin: toolList.shouldGroup ? Math.round(14 * Theme.uiScale) : 0
            spacing: Math.round(4 * Theme.uiScale)

            Timer {
                id: copyResetTimer
                interval: 1400
                onTriggered: card.copied = false
            }

            Rectangle {
                id: headerRow
                readonly property bool isUnitSelected: TranscriptUnit.selected
                Layout.fillWidth: true
                implicitHeight: Math.round(26 * Theme.uiScale)
                radius: Theme.radiusControl
                color: isUnitSelected
                    ? Theme.accentSelection
                    : ((card.canExpand && rowMa.containsMouse) ? Theme.sidebarHover : "transparent")
                border.width: isUnitSelected ? 1 : 0
                border.color: isUnitSelected ? Theme.linkColor : "transparent"

                Behavior on color { ColorAnimation { duration: Theme.motionInstantMs } }
                Behavior on border.color { ColorAnimation { duration: Theme.motionInstantMs } }

                TranscriptUnit.messageSeq: card.rowShown ? toolList.messageSeq : 0
                TranscriptUnit.unitId: 300 + card.index * 2
                TranscriptUnit.sub: 0
                TranscriptUnit.role: TranscriptUnit.Atomic
                TranscriptUnit.pieceKind: TranscriptUnit.AtomicCard
                TranscriptUnit.exportText: (card.detailText.length > 0 && card.detailText !== card.titleText) ? (card.titleText + ": " + card.detailText) : card.titleText

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: Math.round(6 * Theme.uiScale)
                    anchors.rightMargin: Math.round(6 * Theme.uiScale)
                    spacing: Math.round(7 * Theme.uiScale)

                    VectorIcon {
                        Layout.preferredWidth: Math.round(13 * Theme.uiScale)
                        Layout.preferredHeight: Math.round(13 * Theme.uiScale)
                        name: toolList.iconForKind(card.modelData.kind)
                        color: card.isFailed ? Theme.statusFailed : Theme.textMuted
                    }

                    Text {
                        Layout.fillWidth: true
                        text: card.titleText
                        font.family: card.modelData.kind === "command" ? Theme.monoFont : Theme.uiFont
                        font.pixelSize: Theme.fontXs
                        font.weight: Font.Normal
                        color: card.isFailed ? Theme.statusFailed : Theme.textSecondary
                        elide: Text.ElideRight
                        renderType: Text.NativeRendering
                    }

                    Text {
                        visible: card.durText.length > 0
                        text: card.durText
                        font.family: Theme.monoFont
                        font.pixelSize: Theme.fontXs
                        color: Theme.textMuted
                        renderType: Text.NativeRendering
                    }

                    CastorRingSpinner {
                        visible: card.isRunning
                        running: visible
                        Layout.preferredWidth: Math.round(12 * Theme.uiScale)
                        Layout.preferredHeight: Math.round(12 * Theme.uiScale)
                    }

                    VectorIcon {
                        visible: !card.isRunning
                        Layout.preferredWidth: Math.round(12 * Theme.uiScale)
                        Layout.preferredHeight: Math.round(12 * Theme.uiScale)
                        name: card.isFailed ? "close" : "check"
                        color: card.isFailed ? Theme.statusFailed : Theme.textMuted
                    }

                    VectorIcon {
                        visible: card.canExpand
                        Layout.preferredWidth: Math.round(11 * Theme.uiScale)
                        Layout.preferredHeight: Math.round(11 * Theme.uiScale)
                        name: "chevronRight"
                        color: Theme.textMuted
                        rotation: card.expanded ? 90 : 0
                        Behavior on rotation { NumberAnimation { duration: Theme.motionFastMs; easing.type: Easing.OutCubic } }
                    }
                }

                MouseArea {
                    id: rowMa
                    objectName: "chat_tool_toggle_" + card.index
                    Accessible.role: Accessible.Button
                    Accessible.name: (card.expanded ? "Collapse " : "Expand ") + card.titleText
                    anchors.fill: parent
                    enabled: card.canExpand
                    hoverEnabled: true
                    cursorShape: card.canExpand ? Qt.PointingHandCursor : Qt.ArrowCursor
                    onClicked: card.expanded = !card.expanded
                }
            }

            Rectangle {
                visible: card.rowShown && card.expanded && card.canExpand
                Layout.fillWidth: true
                Layout.leftMargin: Math.round(18 * Theme.uiScale)
                Layout.preferredHeight: Math.min(Math.round(288 * Theme.uiScale),
                                                 Math.max(Math.round(42 * Theme.uiScale), detailEdit.implicitHeight + Math.round(22 * Theme.uiScale)))
                radius: Theme.radiusCard
                color: Theme.codeCardBg
                border.width: 1
                border.color: card.isFailed ? Theme.calloutDangerAccent : Theme.border
                clip: true

                Flickable {
                    id: outputFlick
                    readonly property bool canScrollV: contentHeight > height + 1
                    readonly property bool canScrollH: contentWidth > width + 1
                    anchors.fill: parent
                    anchors.leftMargin: Math.round(12 * Theme.uiScale)
                    anchors.topMargin: Math.round(10 * Theme.uiScale)
                    anchors.bottomMargin: Math.round(10 * Theme.uiScale)
                    anchors.rightMargin: Math.round(34 * Theme.uiScale)
                    contentWidth: Math.max(width, detailEdit.implicitWidth)
                    contentHeight: detailEdit.implicitHeight
                    clip: true
                    interactive: false
                    flickableDirection: Flickable.HorizontalAndVerticalFlick
                    boundsBehavior: Flickable.StopAtBounds

                    ScrollBar.vertical: CastorScrollBar {}
                    ScrollBar.horizontal: CastorScrollBar {}

                    WheelHandler {
                        enabled: outputFlick.canScrollH || outputFlick.canScrollV
                        target: null
                        blocking: false
                        acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
                        onWheel: function(event) {
                            const hasShift = Boolean(event.modifiers & Qt.ShiftModifier)
                            const dx = event.pixelDelta.x !== 0 ? event.pixelDelta.x : event.angleDelta.x
                            const dy = event.pixelDelta.y !== 0 ? event.pixelDelta.y : event.angleDelta.y
                            if (outputFlick.canScrollH && (hasShift || Math.abs(dx) > Math.abs(dy))) {
                                const rawDelta = hasShift && dy !== 0 ? dy : dx
                                const step = (event.pixelDelta.x !== 0 || (hasShift && event.pixelDelta.y !== 0))
                                    ? rawDelta
                                    : (rawDelta * 0.6)
                                const maxX = Math.max(0, outputFlick.contentWidth - outputFlick.width)
                                outputFlick.contentX = Math.max(0, Math.min(maxX, outputFlick.contentX - step))
                                event.accepted = true
                                return
                            }
                            if (outputFlick.canScrollV && dy !== 0) {
                                if ((dy > 0 && outputFlick.atYBeginning) || (dy < 0 && outputFlick.atYEnd)) {
                                    event.accepted = false
                                    return
                                }
                                const maxY = Math.max(0, outputFlick.contentHeight - outputFlick.height)
                                const stepY = event.pixelDelta.y !== 0 ? event.pixelDelta.y : (event.angleDelta.y * 0.55)
                                outputFlick.contentY = Math.max(0, Math.min(maxY, outputFlick.contentY - stepY))
                                event.accepted = true
                                return
                            }
                            event.accepted = false
                        }
                    }

                    TextEdit {
                        id: detailEdit
                        width: Math.max(outputFlick.width, implicitWidth)
                        readOnly: true
                        selectByMouse: true
                        activeFocusOnPress: false
                        persistentSelection: true
                        wrapMode: TextEdit.NoWrap
                        text: card.combinedOutput
                        font.family: Theme.monoFont
                        font.pixelSize: Theme.fontCode
                        color: Theme.codeText
                        selectionColor: Theme.accentSelection
                        selectedTextColor: Theme.textPrimary
                        renderType: Text.NativeRendering

                        TranscriptUnit.messageSeq: (card.rowShown && card.expanded && card.canExpand) ? toolList.messageSeq : 0
                        TranscriptUnit.unitId: 300 + card.index * 2 + 1
                        TranscriptUnit.sub: 0
                        TranscriptUnit.role: TranscriptUnit.Text
                        TranscriptUnit.pieceKind: TranscriptUnit.Code
                        TranscriptUnit.exportText: card.combinedOutput
                        TranscriptUnit.textItem: detailEdit
                        TranscriptUnit.clipContainer: outputFlick
                    }
                }

                CastorIconButton {
                    objectName: "btn_copy_tool_" + card.index
                    accessibleName: "Copy Tool Output"
                    tooltipText: card.copied ? "已复制" : "复制输出"
                    iconName: card.copied ? "check" : "copy"
                    iconSize: Math.round(12 * Theme.uiScale)
                    implicitWidth: Math.round(24 * Theme.uiScale)
                    implicitHeight: Math.round(24 * Theme.uiScale)
                    anchors.top: parent.top
                    anchors.right: parent.right
                    anchors.topMargin: Math.round(7 * Theme.uiScale)
                    anchors.rightMargin: Math.round(7 * Theme.uiScale)
                    onClicked: {
                        agentBridge.copyToClipboard(card.combinedOutput)
                        card.copied = true
                        copyResetTimer.restart()
                    }
                }
            }
        }
    }
}

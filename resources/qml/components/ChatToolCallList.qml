import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Castor 1.0
import "../ui"

// Compact single-line collapsible tool-call timeline with recessed expandable output cards.
// Output cards stay bounded with horizontal and vertical overlay scrollbars and a copy button.
ColumnLayout {
    id: toolList
    property var toolCalls: []
    spacing: Math.round(2 * Theme.uiScale)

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

    Repeater {
        model: toolList.toolCalls || []
        delegate: ColumnLayout {
            id: card
            required property var modelData
            required property int index
            property bool expanded: false
            property bool copied: false

            readonly property string status: String(modelData.status || "running")
            readonly property bool isRunning: status === "running"
            readonly property bool isFailed: status === "failed"
            readonly property string titleText: String(modelData.title || toolList.kindLabel(modelData.kind))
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
            Layout.fillWidth: true
            spacing: Math.round(4 * Theme.uiScale)

            Timer {
                id: copyResetTimer
                interval: 1400
                onTriggered: card.copied = false
            }

            Rectangle {
                id: headerRow
                Layout.fillWidth: true
                implicitHeight: Math.round(25 * Theme.uiScale)
                radius: Theme.radiusControl
                color: (card.canExpand && rowMa.containsMouse) ? Theme.sidebarHover : "transparent"

                Behavior on color { ColorAnimation { duration: Theme.motionInstantMs } }

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: Math.round(6 * Theme.uiScale)
                    anchors.rightMargin: Math.round(6 * Theme.uiScale)
                    spacing: Math.round(6 * Theme.uiScale)

                    VectorIcon {
                        Layout.preferredWidth: Math.round(13 * Theme.uiScale)
                        Layout.preferredHeight: Math.round(13 * Theme.uiScale)
                        name: toolList.iconForKind(card.modelData.kind)
                        color: card.isFailed ? Theme.statusFailed : Theme.textSecondary
                    }

                    Text {
                        Layout.fillWidth: true
                        text: card.titleText
                        font.families: card.modelData.kind === "command" ? Theme.monoFontFamilies : Theme.uiFontFamilies
                        font.pixelSize: Theme.fontXs
                        font.weight: Font.Bold
                        color: card.isFailed ? Theme.statusFailed : Theme.textPrimary
                        elide: Text.ElideRight
                        renderType: Text.NativeRendering
                    }

                    Text {
                        visible: card.durText.length > 0
                        text: card.durText
                        font.families: Theme.monoFontFamilies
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
                        color: card.isFailed ? Theme.statusFailed : Theme.statusGreen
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
                visible: card.expanded && card.canExpand
                Layout.fillWidth: true
                Layout.leftMargin: Math.round(18 * Theme.uiScale)
                Layout.preferredHeight: Math.min(Math.round(280 * Theme.uiScale),
                                                 Math.max(Math.round(38 * Theme.uiScale), detailEdit.implicitHeight + Math.round(18 * Theme.uiScale)))
                radius: Theme.radiusCard
                color: Theme.codeCardBg
                border.width: 1
                border.color: card.isFailed ? Theme.calloutDangerAccent : Theme.borderSoft
                clip: true

                Flickable {
                    id: outputFlick
                    anchors.fill: parent
                    anchors.margins: Math.round(8 * Theme.uiScale)
                    anchors.rightMargin: Math.round(32 * Theme.uiScale)
                    contentWidth: Math.max(width, detailEdit.implicitWidth)
                    contentHeight: detailEdit.implicitHeight
                    clip: true
                    flickableDirection: Flickable.HorizontalAndVerticalFlick
                    boundsBehavior: Flickable.StopAtBounds

                    ScrollBar.vertical: CastorScrollBar {}
                    ScrollBar.horizontal: CastorScrollBar {}

                    TextEdit {
                        id: detailEdit
                        width: Math.max(outputFlick.width, implicitWidth)
                        readOnly: true
                        selectByMouse: true
                        wrapMode: TextEdit.NoWrap
                        text: card.combinedOutput
                        font.families: Theme.monoFontFamilies
                        font.pixelSize: Theme.fontCode
                        color: Theme.codeText
                        selectionColor: Theme.accentSelection
                        selectedTextColor: Theme.textPrimary
                        renderType: Text.NativeRendering
                    }
                }

                CastorIconButton {
                    objectName: "btn_copy_tool_" + card.index
                    accessibleName: "Copy Tool Output"
                    tooltipText: card.copied ? "已复制" : "复制输出"
                    iconName: card.copied ? "check" : "copy"
                    iconSize: Math.round(12 * Theme.uiScale)
                    implicitWidth: Math.round(22 * Theme.uiScale)
                    implicitHeight: Math.round(22 * Theme.uiScale)
                    anchors.top: parent.top
                    anchors.right: parent.right
                    anchors.topMargin: Math.round(6 * Theme.uiScale)
                    anchors.rightMargin: Math.round(6 * Theme.uiScale)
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

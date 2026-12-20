import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Castor 1.0
import "../ui"

// Collapsible timeline of agent tool calls (command execution, file edits, MCP, search).
// Keeps live output bounded inside a scrollable code surface so huge dumps never bloat layout.
ColumnLayout {
    id: toolList
    property var toolCalls: []
    spacing: Math.round(6 * Theme.uiScale)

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
        delegate: Rectangle {
            id: card
            required property var modelData
            required property int index
            property bool expanded: false

            readonly property string status: String(modelData.status || "running")
            readonly property bool isRunning: status === "running"
            readonly property bool isFailed: status === "failed"
            readonly property string titleText: String(modelData.title || toolList.kindLabel(modelData.kind))
            readonly property string detailText: String(modelData.detail || "")
            readonly property string outputText: String(modelData.output || "")
            readonly property string durText: String(modelData.durationText || "")
            readonly property bool canExpand: detailText.length > 0 || outputText.length > 0

            objectName: "chat_tool_card_" + card.index
            Layout.fillWidth: true
            implicitHeight: cardCol.implicitHeight + Math.round(12 * Theme.uiScale)
            radius: Theme.radiusControl
            color: Theme.centerSubtleBg
            border.width: 1
            border.color: card.isFailed ? Theme.calloutDangerAccent : Theme.borderSoft

            ColumnLayout {
                id: cardCol
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.margins: Math.round(6 * Theme.uiScale)
                spacing: Math.round(6 * Theme.uiScale)

                Item {
                    Layout.fillWidth: true
                    implicitHeight: Math.round(22 * Theme.uiScale)

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: Math.round(4 * Theme.uiScale)
                        anchors.rightMargin: Math.round(4 * Theme.uiScale)
                        spacing: Math.round(7 * Theme.uiScale)

                        CastorRingSpinner {
                            visible: card.isRunning
                            running: visible
                            Layout.preferredWidth: Math.round(13 * Theme.uiScale)
                            Layout.preferredHeight: Math.round(13 * Theme.uiScale)
                        }

                        VectorIcon {
                            visible: !card.isRunning
                            Layout.preferredWidth: Math.round(13 * Theme.uiScale)
                            Layout.preferredHeight: Math.round(13 * Theme.uiScale)
                            name: card.isFailed ? "close" : "check"
                            color: card.isFailed ? Theme.statusFailed : Theme.statusGreen
                        }

                        VectorIcon {
                            Layout.preferredWidth: Math.round(13 * Theme.uiScale)
                            Layout.preferredHeight: Math.round(13 * Theme.uiScale)
                            name: toolList.iconForKind(card.modelData.kind)
                            color: Theme.textSecondary
                        }

                        Text {
                            Layout.fillWidth: true
                            text: card.titleText
                            font.family: card.modelData.kind === "command" ? Theme.monoFont : Theme.uiFont
                            font.pixelSize: Theme.fontXs
                            font.weight: Font.Medium
                            color: Theme.textPrimary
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

                        VectorIcon {
                            visible: card.canExpand
                            Layout.preferredWidth: Math.round(11 * Theme.uiScale)
                            Layout.preferredHeight: Math.round(11 * Theme.uiScale)
                            name: card.expanded ? "chevronDown" : "chevronRight"
                            color: Theme.textMuted
                        }
                    }

                    MouseArea {
                        objectName: "chat_tool_toggle_" + card.index
                        Accessible.role: Accessible.Button
                        Accessible.name: (card.expanded ? "Collapse " : "Expand ") + card.titleText
                        anchors.fill: parent
                        enabled: card.canExpand
                        cursorShape: card.canExpand ? Qt.PointingHandCursor : Qt.ArrowCursor
                        onClicked: card.expanded = !card.expanded
                    }
                }

                Rectangle {
                    visible: card.expanded && card.canExpand
                    Layout.fillWidth: true
                    Layout.preferredHeight: Math.min(Math.round(180 * Theme.uiScale),
                                                     Math.max(Math.round(34 * Theme.uiScale), detailEdit.implicitHeight + Math.round(14 * Theme.uiScale)))
                    radius: Theme.radiusSm
                    color: Theme.codeCardBg
                    border.width: 1
                    border.color: Theme.borderSoft
                    clip: true

                    Flickable {
                        anchors.fill: parent
                        anchors.margins: Math.round(6 * Theme.uiScale)
                        contentWidth: width
                        contentHeight: detailEdit.implicitHeight
                        clip: true
                        boundsBehavior: Flickable.StopAtBounds

                        ScrollBar.vertical: CastorScrollBar {}

                        TextEdit {
                            id: detailEdit
                            width: parent.width
                            readOnly: true
                            selectByMouse: true
                            wrapMode: TextEdit.WrapAnywhere
                            text: {
                                if (card.detailText.length > 0 && card.outputText.length > 0) {
                                    return "$ " + card.detailText + "\n\n" + card.outputText
                                }
                                return card.outputText.length > 0 ? card.outputText : ("$ " + card.detailText)
                            }
                            font.family: Theme.monoFont
                            font.pixelSize: Theme.fontXs
                            color: Theme.codeText
                            selectionColor: Theme.accentSelection
                            selectedTextColor: Theme.textPrimary
                            renderType: Text.NativeRendering
                        }
                    }
                }
            }
        }
    }
}

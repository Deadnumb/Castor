import QtQuick
import QtQuick.Layouts
import Castor 1.0
import "../ui"

// Single chat transcript row bound directly to ChatMessageModel roles.
// Keeps committed Markdown blocks frozen while only the trailing live block updates during streaming.
Item {
    id: rowRoot
    required property int index
    required property string role
    required property string text
    required property string traceText
    required property string traceDuration
    required property string reasoningText
    required property bool hasReasoning
    required property var notices
    required property var toolCalls
    required property var committedModel
    required property var tailBlocks
    required property bool streaming

    property int sidePad: Math.round(20 * Theme.uiScale)
    property int maxMeasure: Math.round(780 * Theme.uiScale)

    readonly property bool isUser: role === "user"
    readonly property bool hasRealReasoning: Boolean(hasReasoning && reasoningText && reasoningText.length > 0)
    readonly property bool hasNotices: Boolean(notices && notices.length > 0)
    readonly property bool hasTools: Boolean(toolCalls && toolCalls.length > 0)
    readonly property bool hasCommitted: Boolean(committedModel && committedModel.count > 0)
    readonly property bool hasTail: Boolean(tailBlocks && tailBlocks.length > 0)
    readonly property bool hasBody: hasCommitted || hasTail

    property bool traceExpanded: false
    property bool copied: false

    implicitHeight: msgCol.implicitHeight

    Timer {
        id: copyResetTimer
        interval: 1400
        onTriggered: rowRoot.copied = false
    }

    ColumnLayout {
        id: msgCol
        width: Math.max(180, Math.min(parent.width - rowRoot.sidePad * 2, rowRoot.maxMeasure))
        anchors.horizontalCenter: parent.horizontalCenter
        spacing: Math.round(8 * Theme.uiScale)

        // Quiet collapsible reasoning disclosure (shimmer while active; hidden once finished if no real reasoning exists)
        ColumnLayout {
            visible: !rowRoot.isUser && (rowRoot.hasRealReasoning || rowRoot.streaming)
            Layout.fillWidth: true
            spacing: Math.round(4 * Theme.uiScale)

            Rectangle {
                objectName: "chat_trace_toggle_" + rowRoot.index
                Accessible.role: Accessible.Button
                Accessible.name: rowRoot.traceExpanded ? "Collapse reasoning" : "Expand reasoning"
                implicitWidth: reasonHeaderRow.implicitWidth + Math.round(12 * Theme.uiScale)
                implicitHeight: Math.round(24 * Theme.uiScale)
                radius: Theme.radiusControl
                color: (rowRoot.hasRealReasoning && reasonMa.containsMouse) ? Theme.sidebarHover : "transparent"

                Behavior on color { ColorAnimation { duration: Theme.motionInstantMs } }

                RowLayout {
                    id: reasonHeaderRow
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.left: parent.left
                    anchors.leftMargin: Math.round(4 * Theme.uiScale)
                    spacing: Math.round(6 * Theme.uiScale)

                    VectorIcon {
                        Layout.preferredWidth: Math.round(14 * Theme.uiScale)
                        Layout.preferredHeight: Math.round(14 * Theme.uiScale)
                        name: "brain"
                        color: Theme.textMuted
                    }

                    CastorThinkingShimmer {
                        text: "推理"
                        active: rowRoot.streaming
                        pixelSize: Theme.fontSm
                        baseColor: Theme.textMuted
                        shimmerColor: Theme.textPrimary
                    }

                    Text {
                        visible: Boolean(rowRoot.traceDuration && rowRoot.traceDuration.length > 0)
                        text: rowRoot.traceDuration || ""
                        font.family: Theme.monoFont
                        font.pixelSize: Theme.fontXs
                        color: Theme.textReasoning
                        renderType: Text.NativeRendering
                    }

                    VectorIcon {
                        visible: rowRoot.hasRealReasoning
                        Layout.preferredWidth: Math.round(11 * Theme.uiScale)
                        Layout.preferredHeight: Math.round(11 * Theme.uiScale)
                        name: rowRoot.traceExpanded ? "chevronDown" : "chevronRight"
                        color: Theme.textMuted
                    }
                }

                MouseArea {
                    id: reasonMa
                    anchors.fill: parent
                    enabled: rowRoot.hasRealReasoning
                    hoverEnabled: true
                    cursorShape: rowRoot.hasRealReasoning ? Qt.PointingHandCursor : Qt.ArrowCursor
                    onClicked: rowRoot.traceExpanded = !rowRoot.traceExpanded
                }
            }

            TextEdit {
                visible: rowRoot.traceExpanded && rowRoot.hasRealReasoning
                Layout.fillWidth: true
                Layout.leftMargin: Math.round(24 * Theme.uiScale)
                Layout.rightMargin: Math.round(8 * Theme.uiScale)
                Layout.bottomMargin: Math.round(4 * Theme.uiScale)
                readOnly: true
                selectByMouse: true
                wrapMode: TextEdit.Wrap
                text: rowRoot.reasoningText || ""
                font.family: Theme.uiFont
                font.pixelSize: Theme.fontXs
                color: Theme.textReasoning
                selectionColor: Theme.accentSelection
                selectedTextColor: Theme.textPrimary
                renderType: Text.NativeRendering
            }
        }

        // Restrained warning/error/info notice pills (compaction, model reroute, retries, config warnings)
        ColumnLayout {
            visible: !rowRoot.isUser && rowRoot.hasNotices
            Layout.fillWidth: true
            spacing: Math.round(4 * Theme.uiScale)

            Repeater {
                model: rowRoot.notices || []
                delegate: Rectangle {
                    id: noticeCard
                    required property var modelData
                    required property int index
                    readonly property string severity: (modelData && modelData.severity) ? String(modelData.severity) : "info"
                    readonly property bool isError: severity === "error"
                    readonly property bool isWarning: severity === "warning"
                    readonly property bool willRetry: Boolean(modelData && modelData.willRetry)
                    readonly property color accentColor: isError
                        ? Theme.calloutDangerAccent
                        : (isWarning ? Theme.calloutWarningAccent : Theme.calloutNoteAccent)

                    objectName: "chat_notice_" + rowRoot.index + "_" + index
                    Layout.fillWidth: true
                    implicitHeight: noticeText.implicitHeight + Math.round(12 * Theme.uiScale)
                    radius: Theme.radiusControl
                    color: (isError || isWarning) ? Theme.calloutBg : Theme.centerSubtleBg
                    border.width: 1
                    border.color: (isError || isWarning) ? Theme.border : Theme.borderSoft

                    Rectangle {
                        width: 2
                        anchors.left: parent.left
                        anchors.top: parent.top
                        anchors.bottom: parent.bottom
                        anchors.margins: Math.round(4 * Theme.uiScale)
                        radius: 1
                        color: noticeCard.accentColor
                    }

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: Math.round(12 * Theme.uiScale)
                        anchors.rightMargin: Math.round(10 * Theme.uiScale)
                        spacing: Math.round(6 * Theme.uiScale)

                        Text {
                            id: noticeText
                            Layout.fillWidth: true
                            text: (noticeCard.modelData && noticeCard.modelData.text)
                                ? String(noticeCard.modelData.text)
                                : ""
                            wrapMode: Text.Wrap
                            font.family: Theme.uiFont
                            font.pixelSize: Theme.fontXs
                            color: noticeCard.isError
                                ? Theme.calloutDangerAccent
                                : (noticeCard.isWarning ? Theme.textPrimary : Theme.textMuted)
                            renderType: Text.NativeRendering
                        }

                        Text {
                            visible: noticeCard.willRetry
                            text: "重试中"
                            font.family: Theme.uiFont
                            font.pixelSize: Theme.fontXs
                            color: Theme.calloutWarningAccent
                            renderType: Text.NativeRendering
                        }
                    }
                }
            }
        }

        // Collapsible Codex/agent tool-call timeline (command, file change, MCP, search)
        ChatToolCallList {
            visible: !rowRoot.isUser && rowRoot.hasTools
            Layout.fillWidth: true
            toolCalls: rowRoot.toolCalls
        }

        // Soft user prompt block
        Rectangle {
            visible: rowRoot.isUser
            Layout.fillWidth: true
            implicitHeight: userBody.implicitHeight + Math.round(22 * Theme.uiScale)
            radius: Theme.radiusCard
            color: Theme.userBubbleBg
            border.width: 1
            border.color: Theme.borderSoft

            TextEdit {
                id: userBody
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                anchors.leftMargin: Math.round(14 * Theme.uiScale)
                anchors.rightMargin: Math.round(14 * Theme.uiScale)
                readOnly: true
                selectByMouse: true
                wrapMode: TextEdit.Wrap
                text: rowRoot.text || ""
                font.family: Theme.uiFont
                font.pixelSize: Theme.chatFontSize
                color: Theme.textPrimary
                renderType: Text.NativeRendering
                selectionColor: Theme.accentSelection
                selectedTextColor: Theme.textPrimary
            }
        }

        // Frozen append-only committed Markdown blocks (existing delegates stay mounted on append)
        ColumnLayout {
            visible: !rowRoot.isUser && rowRoot.hasCommitted
            Layout.fillWidth: true
            spacing: Math.round(9 * Theme.uiScale)

            Repeater {
                model: rowRoot.committedModel
                delegate: MarkdownBlockView {
                    required property var blockData
                    required property int index
                    block: blockData
                    blockIndex: index
                    compact: true
                    Layout.fillWidth: true
                    Layout.preferredHeight: implicitHeight
                }
            }
        }

        // Live streaming tail block (only the tiny unfinished trailing block reflows)
        MarkdownBlockList {
            visible: !rowRoot.isUser && rowRoot.hasTail
            Layout.fillWidth: true
            compact: true
            blocks: rowRoot.tailBlocks
        }

        // Minimal assistant footer (Copy + clean seconds duration)
        RowLayout {
            visible: !rowRoot.isUser && !rowRoot.streaming && (rowRoot.hasBody || rowRoot.hasTools || rowRoot.hasNotices)
            Layout.fillWidth: true
            spacing: Math.round(8 * Theme.uiScale)

            CastorIconButton {
                objectName: "btn_copy_msg_" + rowRoot.index
                accessibleName: "Copy Message"
                tooltipText: rowRoot.copied ? "已复制" : "复制回复"
                iconName: rowRoot.copied ? "check" : "copy"
                iconSize: Math.round(12 * Theme.uiScale)
                implicitWidth: Math.round(24 * Theme.uiScale)
                implicitHeight: Math.round(24 * Theme.uiScale)
                onClicked: {
                    agentBridge.copyToClipboard(rowRoot.text || "")
                    rowRoot.copied = true
                    copyResetTimer.restart()
                }
            }

            Text {
                visible: Boolean(rowRoot.traceDuration && rowRoot.traceDuration.length > 0)
                text: rowRoot.traceDuration || ""
                font.family: Theme.monoFont
                font.pixelSize: Theme.fontXs
                color: Theme.textMuted
                renderType: Text.NativeRendering
            }

            Item { Layout.fillWidth: true }
        }
    }
}

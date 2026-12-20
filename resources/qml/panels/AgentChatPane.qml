import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Castor 1.0
import "../components"
import "../ui"

// Agent chat pane with quiet collapsible reasoning section, md4c Markdown rendering,
// minimal Copy-only message footer, and floating rounded composer.
Rectangle {
    id: chatPane
    property string paneId: "chat_pane"
    property string sessionId: ""
    property string zoomCategory: "chat"
    color: Theme.centerBg

    readonly property int sidePad: Math.round(20 * Theme.uiScale)
    readonly property int maxMeasure: Math.round(780 * Theme.uiScale)
    readonly property int contentMeasure: Math.max(180, Math.min(width - sidePad * 2, maxMeasure))

    // Proportional composer sizing clamped to both pane height and Theme.uiScale.
    readonly property real minComposerH: Math.round(Math.max(92 * Theme.uiScale, Math.min(180 * Theme.uiScale, height * 0.17)))
    readonly property real maxComposerH: Math.round(Math.max(minComposerH, Math.min(320 * Theme.uiScale, height * 0.36)))
    readonly property real contentComposerH: Math.round(promptInput.contentHeight + 56 * Theme.uiScale)
    readonly property real composerBoxH: Math.max(minComposerH, Math.min(maxComposerH, contentComposerH))

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        ListView {
            id: msgList
            objectName: "chat_list"
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            topMargin: Math.round(18 * Theme.uiScale)
            bottomMargin: Math.round(18 * Theme.uiScale)
            spacing: Math.round(18 * Theme.uiScale)
            boundsBehavior: Flickable.StopAtBounds
            model: agentBridge.messages

            ScrollBar.vertical: CastorScrollBar {}

            onCountChanged: Qt.callLater(positionViewAtEnd)
            onContentHeightChanged: if (agentBridge.streaming) Qt.callLater(positionViewAtEnd)

            delegate: Item {
                id: msgDelegate
                required property var modelData
                required property int index
                readonly property bool isUser: modelData.role === "user"
                readonly property bool hasTrace: Boolean(modelData.traceText && modelData.traceText.length > 0)
                readonly property bool isLatestStreaming: !isUser && agentBridge.streaming && (index === msgList.count - 1)
                property bool traceExpanded: false
                property bool copied: false

                width: msgList.width
                implicitHeight: msgCol.implicitHeight

                Timer {
                    id: copyResetTimer
                    interval: 1400
                    onTriggered: msgDelegate.copied = false
                }

                ColumnLayout {
                    id: msgCol
                    width: Math.max(180, Math.min(parent.width - chatPane.sidePad * 2, chatPane.maxMeasure))
                    anchors.horizontalCenter: parent.horizontalCenter
                    spacing: Math.round(8 * Theme.uiScale)

                    // Borderless quiet reasoning disclosure (neutral brain icon + shimmer while active, zero rail)
                    ColumnLayout {
                        visible: msgDelegate.hasTrace
                        Layout.fillWidth: true
                        spacing: Math.round(4 * Theme.uiScale)

                        Rectangle {
                            objectName: "chat_trace_toggle_" + msgDelegate.index
                            Accessible.role: Accessible.Button
                            Accessible.name: msgDelegate.traceExpanded ? "Collapse reasoning" : "Expand reasoning"
                            implicitWidth: reasonHeaderRow.implicitWidth + Math.round(12 * Theme.uiScale)
                            implicitHeight: Math.round(24 * Theme.uiScale)
                            radius: Theme.radiusControl
                            color: reasonMa.containsMouse ? Theme.sidebarHover : "transparent"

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
                                    active: msgDelegate.isLatestStreaming
                                    pixelSize: Theme.fontSm
                                    baseColor: Theme.textMuted
                                    shimmerColor: Theme.textPrimary
                                }

                                Text {
                                    visible: Boolean(msgDelegate.modelData.traceMs && msgDelegate.modelData.traceMs.length > 0)
                                    text: msgDelegate.modelData.traceMs || ""
                                    font.family: Theme.monoFont
                                    font.pixelSize: Theme.fontXs
                                    color: Theme.textReasoning
                                    renderType: Text.NativeRendering
                                }

                                VectorIcon {
                                    Layout.preferredWidth: Math.round(11 * Theme.uiScale)
                                    Layout.preferredHeight: Math.round(11 * Theme.uiScale)
                                    name: msgDelegate.traceExpanded ? "chevronDown" : "chevronRight"
                                    color: Theme.textMuted
                                }
                            }

                            MouseArea {
                                id: reasonMa
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: msgDelegate.traceExpanded = !msgDelegate.traceExpanded
                            }
                        }

                        TextEdit {
                            visible: msgDelegate.traceExpanded
                            Layout.fillWidth: true
                            Layout.leftMargin: Math.round(24 * Theme.uiScale)
                            Layout.rightMargin: Math.round(8 * Theme.uiScale)
                            Layout.bottomMargin: Math.round(4 * Theme.uiScale)
                            readOnly: true
                            selectByMouse: true
                            wrapMode: TextEdit.Wrap
                            text: msgDelegate.modelData.traceText || ""
                            font.family: Theme.uiFont
                            font.pixelSize: Theme.fontXs
                            color: Theme.textReasoning
                            selectionColor: Theme.accentSelection
                            selectedTextColor: Theme.textPrimary
                            renderType: Text.NativeRendering
                        }
                    }

                    // Soft user prompt block
                    Rectangle {
                        visible: msgDelegate.isUser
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
                            text: msgDelegate.modelData.text || ""
                            font.family: Theme.uiFont
                            font.pixelSize: Theme.chatFontSize
                            color: Theme.textPrimary
                            renderType: Text.NativeRendering
                            selectionColor: Theme.accentSelection
                            selectedTextColor: Theme.textPrimary
                        }
                    }

                    // Assistant response rendered via md4c + syntax highlighter
                    MarkdownBlockList {
                        visible: !msgDelegate.isUser && Boolean(msgDelegate.modelData.text && msgDelegate.modelData.text.length > 0)
                        Layout.fillWidth: true
                        compact: true
                        blocks: {
                            const _themeTrigger = agentBridge.darkMode
                            return agentBridge.renderMarkdownBlocks(msgDelegate.modelData.text || "")
                        }
                    }

                    // Minimal assistant message footer (Copy + optional duration only)
                    RowLayout {
                        visible: !msgDelegate.isUser && !msgDelegate.isLatestStreaming
                                 && Boolean(msgDelegate.modelData.text && msgDelegate.modelData.text.length > 0)
                        Layout.fillWidth: true
                        spacing: Math.round(8 * Theme.uiScale)

                        CastorIconButton {
                            objectName: "btn_copy_msg_" + msgDelegate.index
                            accessibleName: "Copy Message"
                            iconName: msgDelegate.copied ? "check" : "copy"
                            iconSize: Math.round(12 * Theme.uiScale)
                            implicitWidth: Math.round(24 * Theme.uiScale)
                            implicitHeight: Math.round(24 * Theme.uiScale)
                            onClicked: {
                                agentBridge.copyToClipboard(msgDelegate.modelData.text || "")
                                msgDelegate.copied = true
                                copyResetTimer.restart()
                            }
                        }

                        Text {
                            visible: Boolean(msgDelegate.modelData.traceMs && msgDelegate.modelData.traceMs.length > 0)
                            text: msgDelegate.modelData.traceMs || ""
                            font.family: Theme.monoFont
                            font.pixelSize: Theme.fontXs
                            color: Theme.textMuted
                            renderType: Text.NativeRendering
                        }

                        Item { Layout.fillWidth: true }
                    }
                }
            }
        }

        // Floating rounded multi-line composer (Enter sends, Shift+Enter newline)
        Item {
            Layout.fillWidth: true
            Layout.preferredHeight: chatPane.composerBoxH + Math.round(20 * Theme.uiScale)

            Rectangle {
                id: composerCard
                objectName: "chat_composer_box"
                width: chatPane.contentMeasure
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.top: parent.top
                anchors.topMargin: Math.round(6 * Theme.uiScale)
                anchors.bottom: parent.bottom
                anchors.bottomMargin: Math.round(14 * Theme.uiScale)
                radius: Theme.radiusComposer
                color: Theme.inputBg
                border.width: 1
                border.color: promptInput.activeFocus ? Theme.borderStrong : Theme.border

                Behavior on border.color { ColorAnimation { duration: Theme.motionInstantMs } }

                ColumnLayout {
                    anchors.fill: parent
                    anchors.leftMargin: Math.round(12 * Theme.uiScale)
                    anchors.rightMargin: Math.round(10 * Theme.uiScale)
                    anchors.topMargin: Math.round(8 * Theme.uiScale)
                    anchors.bottomMargin: Math.round(8 * Theme.uiScale)
                    spacing: Math.round(6 * Theme.uiScale)

                    ScrollView {
                        id: inputScroll
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        clip: true
                        ScrollBar.horizontal.policy: ScrollBar.AlwaysOff

                        TextArea {
                            id: promptInput
                            objectName: "chat_input"
                            Accessible.role: Accessible.EditableText
                            Accessible.name: "Chat Input"
                            placeholderText: "向 Agent 下达任务…  Enter 发送 · Shift+Enter 换行"
                            placeholderTextColor: Theme.textMuted
                            color: Theme.textPrimary
                            font.family: Theme.uiFont
                            font.pixelSize: Theme.chatFontSize
                            wrapMode: TextArea.Wrap
                            renderType: Text.NativeRendering
                            selectionColor: Theme.accentSelection
                            selectedTextColor: Theme.textPrimary
                            background: Item {}
                            padding: 2

                            Keys.onReturnPressed: function(event) {
                                if (event.modifiers & Qt.ShiftModifier) {
                                    event.accepted = false
                                    return
                                }
                                event.accepted = true
                                if (text.trim().length > 0 && !agentBridge.streaming) {
                                    agentBridge.sendUserMessage(text)
                                    text = ""
                                }
                            }
                        }
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: Math.round(8 * Theme.uiScale)

                        Rectangle {
                            Layout.maximumWidth: Math.max(80, composerCard.width - Math.round(76 * Theme.uiScale))
                            implicitWidth: modelChipRow.implicitWidth + Math.round(14 * Theme.uiScale)
                            implicitHeight: Math.round(24 * Theme.uiScale)
                            radius: Theme.radiusControl
                            color: Theme.centerSubtleBg
                            border.width: 1
                            border.color: Theme.borderSoft

                            RowLayout {
                                id: modelChipRow
                                anchors.fill: parent
                                anchors.leftMargin: Math.round(7 * Theme.uiScale)
                                anchors.rightMargin: Math.round(7 * Theme.uiScale)
                                spacing: Math.round(6 * Theme.uiScale)

                                VectorIcon {
                                    readonly property var vendor: Theme.vendorMeta(agentBridge.activeProvider)
                                    objectName: "chat_provider_icon"
                                    Layout.preferredWidth: Math.round(13 * Theme.uiScale)
                                    Layout.preferredHeight: Math.round(13 * Theme.uiScale)
                                    name: vendor.icon
                                    color: vendor.color
                                }

                                Rectangle {
                                    visible: agentBridge.sessionLive
                                    readonly property int liveDotSz: Math.round(6 * Theme.uiScale)
                                    Layout.preferredWidth: liveDotSz
                                    Layout.preferredHeight: liveDotSz
                                    radius: liveDotSz / 2
                                    color: Theme.statusGreen
                                }

                                Text {
                                    objectName: "chat_provider_label"
                                    Layout.fillWidth: true
                                    text: agentBridge.activeModel
                                    font.family: Theme.monoFont
                                    font.pixelSize: Theme.fontXs
                                    color: Theme.textSecondary
                                    elide: Text.ElideRight
                                    renderType: Text.NativeRendering
                                }
                            }
                        }

                        Item { Layout.fillWidth: true }

                        CastorButton {
                            objectName: "btn_chat_send"
                            accessibleName: agentBridge.streaming ? "Stop Response" : "Send Message"
                            iconName: agentBridge.streaming ? "stop" : "arrowUp"
                            variant: (agentBridge.streaming || promptInput.text.trim().length > 0) ? "accent" : "ghost"
                            implicitHeight: Math.round(28 * Theme.uiScale)
                            implicitWidth: Math.round(32 * Theme.uiScale)
                            onClicked: {
                                if (agentBridge.streaming) {
                                    agentBridge.stopStreaming()
                                } else if (promptInput.text.trim().length > 0) {
                                    agentBridge.sendUserMessage(promptInput.text)
                                    promptInput.text = ""
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}

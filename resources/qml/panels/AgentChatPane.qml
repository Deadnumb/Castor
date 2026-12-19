import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Castor 1.0
import "../components"
import "../ui"

// Agent chat pane with centered md4c Markdown rendering, collapsible tool trace strip, and floating rounded composer.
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
            spacing: Math.round(16 * Theme.uiScale)
            boundsBehavior: Flickable.StopAtBounds
            model: agentBridge.messages

            ScrollBar.vertical: ScrollBar {
                policy: ScrollBar.AsNeeded
                width: 6
            }

            onCountChanged: Qt.callLater(positionViewAtEnd)
            onContentHeightChanged: if (agentBridge.streaming) Qt.callLater(positionViewAtEnd)

            delegate: Item {
                id: msgDelegate
                required property var modelData
                required property int index
                readonly property bool isUser: modelData.role === "user"
                readonly property bool hasTrace: Boolean(modelData.traceText && modelData.traceText.length > 0)
                property bool traceExpanded: false

                width: msgList.width
                implicitHeight: msgCol.implicitHeight

                ColumnLayout {
                    id: msgCol
                    width: Math.max(180, Math.min(parent.width - chatPane.sidePad * 2, chatPane.maxMeasure))
                    anchors.horizontalCenter: parent.horizontalCenter
                    spacing: Math.round(8 * Theme.uiScale)

                    // Clickable collapsible tool trace strip
                    Rectangle {
                        id: traceStrip
                        visible: msgDelegate.hasTrace
                        Layout.fillWidth: true
                        implicitHeight: traceCol.implicitHeight
                        radius: Theme.radiusControl
                        color: Theme.centerSubtleBg
                        border.width: 1
                        border.color: Theme.borderSoft
                        clip: true

                        ColumnLayout {
                            id: traceCol
                            width: parent.width
                            spacing: 0

                            Rectangle {
                                id: traceHeader
                                objectName: "chat_trace_toggle_" + msgDelegate.index
                                Accessible.role: Accessible.Button
                                Accessible.name: msgDelegate.traceExpanded ? "Collapse tool trace" : "Expand tool trace"
                                Layout.fillWidth: true
                                implicitHeight: traceRow.implicitHeight + Math.round(10 * Theme.uiScale)
                                color: traceMa.containsMouse ? Theme.btnHover : "transparent"

                                RowLayout {
                                    id: traceRow
                                    anchors.left: parent.left
                                    anchors.right: parent.right
                                    anchors.verticalCenter: parent.verticalCenter
                                    anchors.leftMargin: Math.round(10 * Theme.uiScale)
                                    anchors.rightMargin: Math.round(10 * Theme.uiScale)
                                    spacing: Math.round(6 * Theme.uiScale)

                                    VectorIcon {
                                        width: Math.round(11 * Theme.uiScale)
                                        height: Math.round(11 * Theme.uiScale)
                                        name: msgDelegate.traceExpanded ? "chevronDown" : "chevronRight"
                                        color: Theme.textMuted
                                    }

                                    VectorIcon {
                                        width: Math.round(13 * Theme.uiScale)
                                        height: Math.round(13 * Theme.uiScale)
                                        name: msgDelegate.modelData.traceIcon || "zap"
                                        color: Theme.textMuted
                                    }

                                    Text {
                                        Layout.fillWidth: true
                                        text: msgDelegate.modelData.traceText || ""
                                        font.family: terminalPrefs.fontFamily
                                        font.pixelSize: Theme.fontXs
                                        color: Theme.textSecondary
                                        elide: Text.ElideRight
                                        maximumLineCount: 1
                                        renderType: Text.NativeRendering
                                    }

                                    Text {
                                        visible: (msgDelegate.modelData.traceMs || "").length > 0
                                        text: msgDelegate.modelData.traceMs || ""
                                        font.family: terminalPrefs.fontFamily
                                        font.pixelSize: Theme.fontXs
                                        color: Theme.textMuted
                                        renderType: Text.NativeRendering
                                    }
                                }

                                MouseArea {
                                    id: traceMa
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: msgDelegate.traceExpanded = !msgDelegate.traceExpanded
                                }
                            }

                            Rectangle {
                                visible: msgDelegate.traceExpanded
                                Layout.fillWidth: true
                                implicitHeight: 1
                                color: Theme.borderSoft
                            }

                            TextEdit {
                                visible: msgDelegate.traceExpanded
                                Layout.fillWidth: true
                                Layout.leftMargin: Math.round(12 * Theme.uiScale)
                                Layout.rightMargin: Math.round(12 * Theme.uiScale)
                                Layout.topMargin: Math.round(8 * Theme.uiScale)
                                Layout.bottomMargin: Math.round(8 * Theme.uiScale)
                                readOnly: true
                                selectByMouse: true
                                wrapMode: TextEdit.Wrap
                                text: msgDelegate.modelData.traceText || ""
                                font.family: terminalPrefs.fontFamily
                                font.pixelSize: Theme.fontXs
                                color: Theme.textSecondary
                                selectionColor: Theme.accentSelection
                                selectedTextColor: Theme.textPrimary
                                renderType: Text.NativeRendering
                            }
                        }
                    }

                    // Soft modern user prompt block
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
                            // Re-evaluate automatically when darkMode flips so code highlight palette updates
                            const _themeTrigger = agentBridge.darkMode
                            return agentBridge.renderMarkdownBlocks(msgDelegate.modelData.text || "")
                        }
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
                border.color: promptInput.activeFocus ? Theme.accent : Theme.borderStrong

                ColumnLayout {
                    anchors.fill: parent
                    anchors.leftMargin: Math.round(12 * Theme.uiScale)
                    anchors.rightMargin: Math.round(10 * Theme.uiScale)
                    anchors.topMargin: Math.round(8 * Theme.uiScale)
                    anchors.bottomMargin: Math.round(8 * Theme.uiScale)
                    spacing: Math.round(6 * Theme.uiScale)

                    Flickable {
                        id: inputFlick
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        clip: true
                        contentWidth: width
                        contentHeight: promptInput.implicitHeight
                        boundsBehavior: Flickable.StopAtBounds

                        TextArea {
                            id: promptInput
                            objectName: "chat_input"
                            width: inputFlick.width
                            height: Math.max(inputFlick.height, implicitHeight)
                            Accessible.role: Accessible.EditableText
                            Accessible.name: "Chat Input"
                            placeholderText: ""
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

                        // Compact model chip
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
                                    objectName: "chat_provider_icon"
                                    width: Math.round(13 * Theme.uiScale)
                                    height: Math.round(13 * Theme.uiScale)
                                    name: agentBridge.activeProvider === "claude"
                                          ? "claude"
                                          : (agentBridge.activeProvider === "gemini" ? "gemini" : "openai")
                                    color: agentBridge.activeProvider === "claude"
                                           ? Theme.vendorClaude
                                           : (agentBridge.activeProvider === "gemini" ? Theme.vendorGemini : Theme.vendorOpenAI)
                                }

                                Rectangle {
                                    visible: agentBridge.sessionLive
                                    width: Math.round(6 * Theme.uiScale)
                                    height: Math.round(6 * Theme.uiScale)
                                    radius: width / 2
                                    color: Theme.statusGreen
                                }

                                Text {
                                    objectName: "chat_provider_label"
                                    Layout.fillWidth: true
                                    text: agentBridge.activeModel
                                    font.family: terminalPrefs.fontFamily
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

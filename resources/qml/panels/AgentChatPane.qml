import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Castor 1.0
import "../components"
import "../ui"

// Real Codex Agent Chat pane: md4c + syntax highlighted replies, proportional multi-line composer, zero "休眠"
Rectangle {
    id: chatPane
    property string paneId: "chat_pane"
    property string sessionId: ""
    color: Theme.centerBg

    // Proportional composer sizing: adapts smoothly to both pane height AND Theme.uiScale
    readonly property real minComposerH: Math.round(Math.max(108 * Theme.uiScale, Math.min(220 * Theme.uiScale, height * 0.20)))
    readonly property real maxComposerH: Math.round(Math.max(minComposerH, Math.min(360 * Theme.uiScale, height * 0.38)))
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
            topMargin: Math.round(16 * Theme.uiScale)
            bottomMargin: Math.round(16 * Theme.uiScale)
            leftMargin: Math.round(20 * Theme.uiScale)
            rightMargin: Math.round(20 * Theme.uiScale)
            spacing: Math.round(14 * Theme.uiScale)
            boundsBehavior: Flickable.StopAtBounds
            model: agentBridge.messages

            ScrollBar.vertical: ScrollBar {
                policy: ScrollBar.AsNeeded
                width: 6
            }

            onCountChanged: Qt.callLater(positionViewAtEnd)

            delegate: Item {
                id: msgDelegate
                required property var modelData
                readonly property bool isUser: modelData.role === "user"
                readonly property bool hasTrace: Boolean(modelData.traceText && modelData.traceText.length > 0)

                width: msgList.width - Math.round(40 * Theme.uiScale)
                implicitHeight: msgCol.implicitHeight

                ColumnLayout {
                    id: msgCol
                    width: parent.width
                    spacing: Math.round(8 * Theme.uiScale)

                    // Compact tool/lifecycle trace strip
                    Rectangle {
                        visible: msgDelegate.hasTrace
                        Layout.fillWidth: true
                        implicitHeight: traceRow.implicitHeight + Math.round(10 * Theme.uiScale)
                        radius: Theme.radiusControl
                        color: Theme.codeCardBg

                        Rectangle {
                            anchors.left: parent.left
                            anchors.top: parent.top
                            anchors.bottom: parent.bottom
                            width: 2
                            color: Theme.borderStrong
                        }

                        RowLayout {
                            id: traceRow
                            anchors.fill: parent
                            anchors.leftMargin: Math.round(10 * Theme.uiScale)
                            anchors.rightMargin: Math.round(10 * Theme.uiScale)
                            spacing: Math.round(7 * Theme.uiScale)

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
                    }

                    // User prompt bubble
                    Rectangle {
                        visible: msgDelegate.isUser
                        Layout.fillWidth: true
                        implicitHeight: userBody.implicitHeight + Math.round(20 * Theme.uiScale)
                        radius: Theme.radiusCard
                        color: Theme.userBubbleBg
                        border.width: 1
                        border.color: Theme.border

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
                            font.pixelSize: Theme.fontMd
                            color: Theme.textPrimary
                            renderType: Text.NativeRendering
                            selectionColor: Theme.accentSelection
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

        CastorDivider { Layout.fillWidth: true }

        // Proportional multi-line composer (scales with pane height & uiScale; Enter sends, Shift+Enter newline)
        Item {
            Layout.fillWidth: true
            Layout.preferredHeight: chatPane.composerBoxH + Math.round(20 * Theme.uiScale)

            Rectangle {
                id: composerCard
                objectName: "chat_composer_box"
                anchors.fill: parent
                anchors.leftMargin: Math.round(16 * Theme.uiScale)
                anchors.rightMargin: Math.round(16 * Theme.uiScale)
                anchors.topMargin: Math.round(10 * Theme.uiScale)
                anchors.bottomMargin: Math.round(10 * Theme.uiScale)
                radius: Theme.radiusCard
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
                            Accessible.name: "Message Codex"
                            placeholderText: "Message Codex..."
                            placeholderTextColor: Theme.textMuted
                            color: Theme.textPrimary
                            font.family: Theme.uiFont
                            font.pixelSize: Theme.fontMd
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
                        spacing: Math.round(7 * Theme.uiScale)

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
                            Layout.minimumWidth: 40
                            text: agentBridge.activeModel
                            font.family: terminalPrefs.fontFamily
                            font.pixelSize: Theme.fontXs
                            color: Theme.textSecondary
                            elide: Text.ElideRight
                            renderType: Text.NativeRendering
                        }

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

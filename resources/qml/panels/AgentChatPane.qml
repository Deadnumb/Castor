import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Castor 1.0
import "../components"
import "../ui"

Rectangle {
    id: chatPane
    property string paneId: "chat_pane"
    color: Theme.centerBg
    signal splitHorizontalRequested()
    signal splitVerticalRequested()
    signal closeRequested()

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        CastorPaneHeader {
            Layout.fillWidth: true
            paneId: chatPane.paneId
            iconName: "messageSquare"
            title: agentBridge.activeSessionTitle
            tag: agentBridge.sessionLive ? agentBridge.activeProvider : "休眠"
            onSplitHorizontalRequested: chatPane.splitHorizontalRequested()
            onSplitVerticalRequested: chatPane.splitVerticalRequested()
            onCloseRequested: chatPane.closeRequested()
        }

        ListView {
            id: msgList
            objectName: "chat_list"
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            topMargin: 14
            bottomMargin: 14
            leftMargin: 16
            rightMargin: 16
            spacing: 12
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
                readonly property bool hasCode: Boolean(modelData.codeBody && modelData.codeBody.length > 0)
                readonly property bool hasTrace: Boolean(modelData.traceText && modelData.traceText.length > 0)

                width: msgList.width - 32
                implicitHeight: msgCol.implicitHeight

                ColumnLayout {
                    id: msgCol
                    width: parent.width
                    spacing: 7

                    // Optional compact tool/lifecycle trace row
                    Rectangle {
                        visible: msgDelegate.hasTrace
                        Layout.fillWidth: true
                        implicitHeight: traceRow.implicitHeight + 8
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
                            anchors.leftMargin: 10
                            anchors.rightMargin: 8
                            spacing: 6

                            VectorIcon {
                                width: 12
                                height: 12
                                name: msgDelegate.modelData.traceIcon || "zap"
                                color: Theme.textMuted
                            }

                            Text {
                                Layout.fillWidth: true
                                text: msgDelegate.modelData.traceText || ""
                                font.family: terminalPrefs.fontFamily
                                font.pixelSize: 11
                                color: Theme.textSecondary
                                elide: Text.ElideRight
                                renderType: Text.NativeRendering
                            }

                            Text {
                                visible: (msgDelegate.modelData.traceMs || "").length > 0
                                text: msgDelegate.modelData.traceMs || ""
                                font.family: terminalPrefs.fontFamily
                                font.pixelSize: 10
                                color: Theme.textMuted
                                renderType: Text.NativeRendering
                            }
                        }
                    }

                    // Flat user turn box or clean typographic assistant response
                    Rectangle {
                        Layout.fillWidth: true
                        implicitHeight: bodyCol.implicitHeight + (msgDelegate.isUser ? 16 : 2)
                        radius: msgDelegate.isUser ? Theme.radiusCard : 0
                        color: msgDelegate.isUser ? Theme.userBubbleBg : "transparent"
                        border.width: msgDelegate.isUser ? 1 : 0
                        border.color: Theme.border

                        ColumnLayout {
                            id: bodyCol
                            anchors.fill: parent
                            anchors.leftMargin: msgDelegate.isUser ? 12 : 0
                            anchors.rightMargin: msgDelegate.isUser ? 12 : 0
                            anchors.topMargin: msgDelegate.isUser ? 8 : 0
                            anchors.bottomMargin: msgDelegate.isUser ? 8 : 0
                            spacing: 6

                            TextEdit {
                                Layout.fillWidth: true
                                readOnly: true
                                selectByMouse: true
                                wrapMode: TextEdit.Wrap
                                text: msgDelegate.modelData.text || ""
                                font.pixelSize: 13
                                color: Theme.textPrimary
                                renderType: Text.NativeRendering
                                selectionColor: Theme.accentSelection
                            }

                            Rectangle {
                                visible: msgDelegate.hasCode
                                Layout.fillWidth: true
                                Layout.topMargin: 2
                                implicitHeight: codeCol.implicitHeight
                                radius: Theme.radiusControl
                                color: Theme.codeCardBg
                                border.width: 1
                                border.color: Theme.border

                                ColumnLayout {
                                    id: codeCol
                                    width: parent.width
                                    spacing: 0

                                    Rectangle {
                                        Layout.fillWidth: true
                                        Layout.preferredHeight: 26
                                        color: "transparent"

                                        RowLayout {
                                            anchors.fill: parent
                                            anchors.leftMargin: 10
                                            anchors.rightMargin: 10
                                            spacing: 6

                                            Text {
                                                text: msgDelegate.modelData.codeTitle || ""
                                                font.family: terminalPrefs.fontFamily
                                                font.pixelSize: 11
                                                color: Theme.textSecondary
                                                renderType: Text.NativeRendering
                                            }

                                            Item { Layout.fillWidth: true }
                                        }

                                        CastorDivider {
                                            anchors.left: parent.left
                                            anchors.right: parent.right
                                            anchors.bottom: parent.bottom
                                        }
                                    }

                                    TextEdit {
                                        Layout.fillWidth: true
                                        Layout.margins: 10
                                        readOnly: true
                                        selectByMouse: true
                                        wrapMode: TextEdit.WrapAnywhere
                                        text: msgDelegate.modelData.codeBody || ""
                                        font.family: terminalPrefs.fontFamily
                                        font.pixelSize: 11
                                        color: Theme.codeText
                                        renderType: Text.NativeRendering
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }

        CastorDivider { Layout.fillWidth: true }

        // Flat restrained composer (zero helper prose)
        Item {
            Layout.fillWidth: true
            Layout.preferredHeight: 82

            Rectangle {
                anchors.fill: parent
                anchors.leftMargin: 12
                anchors.rightMargin: 12
                anchors.topMargin: 10
                anchors.bottomMargin: 10
                radius: Theme.radiusCard
                color: Theme.inputBg
                border.width: 1
                border.color: promptInput.activeFocus ? Theme.accent : Theme.borderStrong

                Behavior on border.color { ColorAnimation { duration: 100 } }

                ColumnLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 10
                    anchors.rightMargin: 8
                    anchors.topMargin: 6
                    anchors.bottomMargin: 6
                    spacing: 4

                    TextField {
                        id: promptInput
                        objectName: "chat_input"
                        Accessible.role: Accessible.EditableText
                        Accessible.name: "Message Codex"
                        Layout.fillWidth: true
                        placeholderText: "Message Codex..."
                        placeholderTextColor: Theme.textMuted
                        color: Theme.textPrimary
                        font.pixelSize: 13
                        renderType: Text.NativeRendering
                        background: Item {}
                        onActiveFocusChanged: {
                            if (activeFocus) layoutStore.focusedPaneId = chatPane.paneId
                        }
                        onAccepted: {
                            if (text.trim().length > 0 && !agentBridge.streaming) {
                                agentBridge.sendUserMessage(text)
                                text = ""
                            }
                        }
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 6

                        Rectangle {
                            width: 6
                            height: 6
                            radius: 3
                            color: agentBridge.sessionLive ? Theme.statusGreen : Theme.statusIdle
                            opacity: agentBridge.sessionLive ? 1.0 : 0.6
                        }

                        Text {
                            objectName: "chat_provider_label"
                            text: agentBridge.activeModel
                            font.family: terminalPrefs.fontFamily
                            font.pixelSize: 11
                            color: Theme.textSecondary
                            renderType: Text.NativeRendering
                        }

                        Item { Layout.fillWidth: true }

                        CastorButton {
                            objectName: "btn_chat_send"
                            accessibleName: agentBridge.streaming ? "Stop Response" : "Send Message"
                            iconName: agentBridge.streaming ? "stop" : "arrowUp"
                            variant: (agentBridge.streaming || promptInput.text.trim().length > 0) ? "accent" : "ghost"
                            implicitHeight: 24
                            implicitWidth: 28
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

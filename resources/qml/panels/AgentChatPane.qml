import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Castor 1.0
import "../components"

Rectangle {
    id: chatPane
    color: Theme.centerBg

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // Chat header bar
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 38
            color: Theme.centerBg

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 16
                anchors.rightMargin: 14
                spacing: 7

                VectorIcon {
                    width: 14
                    height: 14
                    name: "spark"
                    color: Theme.textSecondary
                }

                Text {
                    text: "Agent Chat"
                    font.pixelSize: 13
                    font.weight: Font.Medium
                    color: Theme.textPrimary
                    renderType: Text.NativeRendering
                }

                Item { Layout.fillWidth: true }
            }

            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                height: 1
                color: Theme.border
            }
        }

        // Messages list
        ListView {
            id: msgList
            objectName: "chat_list"
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            topMargin: 16
            bottomMargin: 16
            leftMargin: 18
            rightMargin: 18
            spacing: 16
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
                readonly property bool hasCode: modelData.codeBody && modelData.codeBody.length > 0

                width: msgList.width - 36
                implicitHeight: msgCol.implicitHeight

                ColumnLayout {
                    id: msgCol
                    width: parent.width
                    spacing: 8

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 10
                        Layout.alignment: Qt.AlignTop

                        // Avatar badge
                        Rectangle {
                            Layout.alignment: Qt.AlignTop
                            Layout.topMargin: 2
                            width: 24
                            height: 24
                            radius: 6
                            color: msgDelegate.isUser ? Theme.userBubbleBg
                                                      : (Theme.dark ? "#F3F4F6" : "#181B22")
                            border.width: msgDelegate.isUser ? 1 : 0
                            border.color: Theme.border

                            VectorIcon {
                                anchors.centerIn: parent
                                width: 13
                                height: 13
                                name: msgDelegate.isUser ? "user" : "castor"
                                color: msgDelegate.isUser ? Theme.textSecondary
                                                          : (Theme.dark ? "#111827" : "#FFFFFF")
                            }
                        }

                        // Message content card / body
                        Rectangle {
                            Layout.fillWidth: true
                            implicitHeight: bodyCol.implicitHeight + (msgDelegate.isUser ? 20 : 4)
                            radius: msgDelegate.isUser ? 10 : 0
                            color: msgDelegate.isUser ? Theme.userBubbleBg : "transparent"

                            ColumnLayout {
                                id: bodyCol
                                anchors.fill: parent
                                anchors.leftMargin: msgDelegate.isUser ? 12 : 0
                                anchors.rightMargin: msgDelegate.isUser ? 12 : 0
                                anchors.topMargin: msgDelegate.isUser ? 10 : 0
                                anchors.bottomMargin: msgDelegate.isUser ? 10 : 0
                                spacing: 6

                                RowLayout {
                                    spacing: 8
                                    Text {
                                        text: msgDelegate.modelData.author
                                        font.pixelSize: 13
                                        font.weight: Font.DemiBold
                                        color: Theme.textPrimary
                                        renderType: Text.NativeRendering
                                    }
                                    Text {
                                        text: msgDelegate.modelData.time
                                        font.pixelSize: 11
                                        color: Theme.textMuted
                                        renderType: Text.NativeRendering
                                    }
                                }

                                TextEdit {
                                    Layout.fillWidth: true
                                    readOnly: true
                                    selectByMouse: true
                                    wrapMode: TextEdit.Wrap
                                    text: msgDelegate.modelData.text
                                    font.pixelSize: 13
                                    color: Theme.textPrimary
                                    renderType: Text.NativeRendering
                                    selectionColor: Qt.rgba(0.15, 0.39, 0.92, 0.18)
                                }

                                // Optional clean code artifact card (matching main.py card in reference)
                                Rectangle {
                                    visible: msgDelegate.hasCode
                                    Layout.fillWidth: true
                                    Layout.topMargin: 4
                                    implicitHeight: codeCol.implicitHeight
                                    radius: 9
                                    color: Theme.codeCardBg
                                    border.width: 1
                                    border.color: Theme.border

                                    ColumnLayout {
                                        id: codeCol
                                        width: parent.width
                                        spacing: 0

                                        Rectangle {
                                            Layout.fillWidth: true
                                            Layout.preferredHeight: 32
                                            color: "transparent"

                                            RowLayout {
                                                anchors.fill: parent
                                                anchors.leftMargin: 12
                                                anchors.rightMargin: 10
                                                spacing: 6

                                                VectorIcon {
                                                    width: 13
                                                    height: 13
                                                    name: "code"
                                                    color: Theme.accent
                                                }

                                                Text {
                                                    text: msgDelegate.modelData.codeTitle || ""
                                                    font.pixelSize: 12
                                                    font.weight: Font.Medium
                                                    color: Theme.textPrimary
                                                    renderType: Text.NativeRendering
                                                }

                                                Item { Layout.fillWidth: true }
                                            }

                                            Rectangle {
                                                anchors.left: parent.left
                                                anchors.right: parent.right
                                                anchors.bottom: parent.bottom
                                                height: 1
                                                color: Theme.border
                                            }
                                        }

                                        TextEdit {
                                            Layout.fillWidth: true
                                            Layout.margins: 12
                                            readOnly: true
                                            selectByMouse: true
                                            wrapMode: TextEdit.WrapAnywhere
                                            text: msgDelegate.modelData.codeBody || ""
                                            font.family: "Cascadia Mono"
                                            font.pixelSize: 12
                                            color: Theme.dark ? "#D1D5DB" : "#1E3A5F"
                                            renderType: Text.NativeRendering
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }

        // Bottom composer
        Item {
            Layout.fillWidth: true
            Layout.preferredHeight: 104

            ColumnLayout {
                anchors.fill: parent
                anchors.leftMargin: 16
                anchors.rightMargin: 16
                anchors.topMargin: 6
                anchors.bottomMargin: 12
                spacing: 8

                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 46
                    radius: 10
                    color: Theme.inputBg
                    border.width: 1
                    border.color: promptInput.activeFocus ? Theme.accent : Theme.borderStrong

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 14
                        anchors.rightMargin: 8
                        spacing: 8

                        TextField {
                            id: promptInput
                            objectName: "chat_input"
                            Accessible.role: Accessible.EditableText
                            Accessible.name: "Ask Castor"
                            Layout.fillWidth: true
                            placeholderText: "Ask Castor to do something..."
                            placeholderTextColor: Theme.textMuted
                            color: Theme.textPrimary
                            font.pixelSize: 13
                            renderType: Text.NativeRendering
                            background: Item {}
                            onAccepted: {
                                if (text.trim().length > 0) {
                                    agentBridge.sendUserMessage(text)
                                    text = ""
                                }
                            }
                        }

                        Rectangle {
                            objectName: "btn_chat_send"
                            Accessible.role: Accessible.Button
                            Accessible.name: "Send Message"
                            width: 30
                            height: 30
                            radius: 7
                            color: promptInput.text.trim().length > 0
                                   ? Theme.accent
                                   : (sendMa.containsMouse ? Theme.btnHover : Theme.userBubbleBg)

                            VectorIcon {
                                anchors.centerIn: parent
                                width: 14
                                height: 14
                                name: "send"
                                color: promptInput.text.trim().length > 0 ? "#FFFFFF" : Theme.textMuted
                            }

                            MouseArea {
                                id: sendMa
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: {
                                    if (promptInput.text.trim().length > 0) {
                                        agentBridge.sendUserMessage(promptInput.text)
                                        promptInput.text = ""
                                    }
                                }
                            }
                        }
                    }
                }

                RowLayout {
                    Layout.fillWidth: true
                    Layout.leftMargin: 4
                    Layout.rightMargin: 4
                    spacing: 14

                    RowLayout {
                        spacing: 5
                        VectorIcon { width: 13; height: 13; name: "attach"; color: Theme.textMuted }
                        Text { text: "Attach"; font.pixelSize: 12; color: Theme.textSecondary; renderType: Text.NativeRendering }
                    }

                    RowLayout {
                        spacing: 5
                        VectorIcon { width: 13; height: 13; name: "tools"; color: Theme.textMuted }
                        Text { text: "Tools"; font.pixelSize: 12; color: Theme.textSecondary; renderType: Text.NativeRendering }
                    }

                    Item { Layout.fillWidth: true }

                    Rectangle {
                        objectName: "btn_model_selector"
                        height: 24
                        implicitWidth: modelRow.implicitWidth + 14
                        radius: 6
                        color: modelMa.containsMouse ? Theme.btnHover : "transparent"

                        RowLayout {
                            id: modelRow
                            anchors.centerIn: parent
                            spacing: 5
                            Text {
                                text: agentBridge.activeModel
                                font.pixelSize: 12
                                color: Theme.textSecondary
                                renderType: Text.NativeRendering
                            }
                            VectorIcon {
                                width: 11
                                height: 11
                                name: "chevronDown"
                                color: Theme.textMuted
                            }
                        }

                        MouseArea {
                            id: modelMa
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: {
                                const models = ["Claude Sonnet", "Codex GPT-5", "Antigravity"]
                                const idx = models.indexOf(agentBridge.activeModel)
                                agentBridge.activeModel = models[(idx + 1) % models.length]
                            }
                        }
                    }
                }
            }
        }
    }
}

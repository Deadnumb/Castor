import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Castor 1.0
import "../components"

Rectangle {
    id: docPane
    color: Theme.centerBg
    signal closeRequested()

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // Document tab bar
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 38
            color: Theme.centerBg

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 18
                anchors.rightMargin: 12
                spacing: 8

                VectorIcon {
                    width: 14
                    height: 14
                    name: "doc"
                    color: Theme.textSecondary
                }

                Text {
                    objectName: "markdown_title"
                    text: agentBridge.activeDocTitle
                    font.pixelSize: 13
                    font.weight: Font.Medium
                    color: Theme.textPrimary
                    renderType: Text.NativeRendering
                }

                Item { Layout.fillWidth: true }

                Rectangle {
                    objectName: "btn_close_markdown"
                    Accessible.role: Accessible.Button
                    Accessible.name: "Close Document"
                    width: 24
                    height: 24
                    radius: 5
                    color: closeMa.containsMouse ? Theme.btnHover : "transparent"

                    VectorIcon {
                        anchors.centerIn: parent
                        width: 12
                        height: 12
                        name: "close"
                        color: Theme.textMuted
                    }

                    MouseArea {
                        id: closeMa
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: docPane.closeRequested()
                    }
                }
            }

            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                height: 1
                color: Theme.border
            }
        }

        // Scrollable Markdown body
        Flickable {
            id: docFlick
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            contentWidth: width
            contentHeight: docText.implicitHeight + 48
            boundsBehavior: Flickable.StopAtBounds
            flickDeceleration: 3200

            ScrollBar.vertical: ScrollBar {
                policy: ScrollBar.AsNeeded
                width: 6
            }

            TextEdit {
                id: docText
                objectName: "markdown_body"
                x: 24
                y: 20
                width: Math.max(120, docFlick.width - 48)
                readOnly: true
                selectByMouse: true
                wrapMode: TextEdit.Wrap
                textFormat: TextEdit.RichText
                text: agentBridge.activeDocHtml
                color: Theme.textPrimary
                selectionColor: Qt.rgba(0.15, 0.39, 0.92, 0.18)
                selectedTextColor: Theme.textPrimary
                font.family: "Segoe UI Variable Text"
                font.pixelSize: 14
                renderType: Text.NativeRendering
            }
        }
    }

    // Right separator hairline
    Rectangle {
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        anchors.right: parent.right
        width: 1
        color: Theme.border
    }
}

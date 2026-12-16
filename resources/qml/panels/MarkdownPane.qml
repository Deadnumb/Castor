import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Castor 1.0
import "../ui"

Rectangle {
    id: docPane
    property string paneId: "markdown_pane"
    color: Theme.centerBg
    signal splitHorizontalRequested()
    signal splitVerticalRequested()
    signal closeRequested()

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        CastorPaneHeader {
            Layout.fillWidth: true
            paneId: docPane.paneId
            iconName: "doc"
            title: agentBridge.activeDocTitle
            titleObjectName: "markdown_title"
            tag: "Markdown"
            onSplitHorizontalRequested: docPane.splitHorizontalRequested()
            onSplitVerticalRequested: docPane.splitVerticalRequested()
            onCloseRequested: docPane.closeRequested()
        }

        Flickable {
            id: docFlick
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            contentWidth: width
            contentHeight: docText.implicitHeight + 40
            boundsBehavior: Flickable.StopAtBounds
            flickDeceleration: 3200

            ScrollBar.vertical: ScrollBar {
                policy: ScrollBar.AsNeeded
                width: 6
            }

            TextEdit {
                id: docText
                objectName: "markdown_body"
                x: 20
                y: 16
                width: Math.max(120, docFlick.width - 40)
                readOnly: true
                selectByMouse: true
                wrapMode: TextEdit.Wrap
                textFormat: TextEdit.RichText
                text: agentBridge.activeDocHtml
                color: Theme.textPrimary
                selectionColor: Theme.accentSelection
                selectedTextColor: Theme.textPrimary
                font.family: "Segoe UI Variable Text"
                font.pixelSize: 13
                renderType: Text.NativeRendering
            }
        }
    }
}

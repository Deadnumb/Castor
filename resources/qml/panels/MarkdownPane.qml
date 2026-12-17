import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Castor 1.0
import "../components"

// Real local Markdown & syntax-highlighted source file viewer powered by md4c
Rectangle {
    id: docPane
    property string paneId: ""
    property string filePath: ""
    property var docData: ({})
    color: Theme.centerBg

    function reload() {
        if (filePath && filePath.length > 0) {
            docData = agentBridge.readFileDocument(filePath)
        } else {
            docData = ({})
        }
    }

    onFilePathChanged: reload()
    Component.onCompleted: reload()

    Connections {
        target: agentBridge
        function onDarkModeChanged() { docPane.reload() }
    }

    Flickable {
        id: docFlick
        anchors.fill: parent
        clip: true
        contentWidth: width
        contentHeight: docBlocks.implicitHeight + Math.round(48 * Theme.uiScale)
        boundsBehavior: Flickable.StopAtBounds
        flickDeceleration: 3200

        ScrollBar.vertical: ScrollBar {
            policy: ScrollBar.AsNeeded
            width: 6
        }

        MarkdownBlockList {
            id: docBlocks
            objectName: "markdown_body"
            x: Math.round(24 * Theme.uiScale)
            y: Math.round(20 * Theme.uiScale)
            width: Math.max(160, docFlick.width - Math.round(48 * Theme.uiScale))
            blocks: docPane.docData.blocks || []
        }
    }
}

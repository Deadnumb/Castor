import QtQuick
import QtQuick.Controls
import Castor 1.0
import "../components"

// Local Markdown and syntax-highlighted source file viewer backed by md4c.
Rectangle {
    id: docPane
    property string paneId: ""
    property string filePath: ""
    property var docData: ({})
    color: Theme.centerBg

    readonly property int sidePad: Math.round(24 * Theme.uiScale)
    readonly property int maxMeasure: Math.round(820 * Theme.uiScale)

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
        objectName: "markdown_flick"
        anchors.fill: parent
        clip: true
        contentWidth: width
        contentHeight: docBlocks.implicitHeight + Math.round(64 * Theme.uiScale)
        boundsBehavior: Flickable.StopAtBounds
        flickDeceleration: 3200
        maximumFlickVelocity: 2400

        ScrollBar.vertical: ScrollBar {
            policy: ScrollBar.AsNeeded
            width: 6
        }

        MarkdownBlockList {
            id: docBlocks
            objectName: "markdown_body"
            readonly property int availableW: Math.max(160, docFlick.width - docPane.sidePad * 2)
            width: (docPane.docData && docPane.docData.isMarkdown === false)
                   ? availableW
                   : Math.min(availableW, docPane.maxMeasure)
            x: Math.round((docFlick.width - width) / 2)
            y: Math.round(24 * Theme.uiScale)
            blocks: docPane.docData.blocks || []
        }
    }
}

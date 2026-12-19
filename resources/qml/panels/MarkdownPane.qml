import QtQuick
import QtQuick.Controls
import Castor 1.0
import "../components"

// Virtualized local Markdown and syntax-highlighted source file viewer backed by md4c.
Rectangle {
    id: docPane
    property string paneId: ""
    property string filePath: ""
    property string zoomCategory: "markdown"
    property var docData: ({})
    color: Theme.centerBg

    readonly property int sidePad: 24
    readonly property int maxMeasure: 840
    readonly property int availableW: Math.max(160, docList.width - sidePad * 2)
    readonly property int contentMeasureW: (docData && docData.isMarkdown === false)
                                           ? availableW
                                           : Math.min(availableW, maxMeasure)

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

    ListView {
        id: docList
        objectName: "markdown_flick"
        anchors.fill: parent
        clip: true
        model: (docPane.docData && docPane.docData.blocks) ? docPane.docData.blocks : []
        spacing: Math.round(12 * Theme.uiScale)
        cacheBuffer: 120
        boundsBehavior: Flickable.StopAtBounds
        flickDeceleration: 3200
        maximumFlickVelocity: 2400

        header: Item {
            width: docList.width
            height: Math.round(24 * Theme.uiScale)
        }

        footer: Item {
            width: docList.width
            height: Math.round(40 * Theme.uiScale)
        }

        ScrollBar.vertical: ScrollBar {
            policy: ScrollBar.AsNeeded
            width: 6
        }

        delegate: Item {
            id: blockRow
            required property var modelData
            required property int index
            width: docList.width
            height: blockView.implicitHeight

            MarkdownBlockView {
                id: blockView
                x: Math.round((parent.width - width) / 2)
                width: docPane.contentMeasureW
                block: blockRow.modelData
                blockIndex: blockRow.index
                compact: false
            }
        }
    }
}

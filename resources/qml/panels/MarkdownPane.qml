import QtQuick
import QtQuick.Controls
import Castor 1.0
import "../components"
import "../ui"

// Virtualized local Markdown and syntax-highlighted source file viewer backed by md4c.
Rectangle {
    id: docPane
    property string paneId: ""
    property string filePath: ""
    property string zoomCategory: "markdown"
    property var contextMenuHost: null
    property var docData: ({})
    signal paneActivated()
    color: Theme.centerBg

    onActiveFocusChanged: if (activeFocus) paneActivated()

    PointHandler {
        acceptedButtons: Qt.LeftButton | Qt.RightButton
        onActiveChanged: if (active) docPane.paneActivated()
    }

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

        ScrollBar.vertical: CastorScrollBar {}

        TapHandler {
            acceptedButtons: Qt.RightButton
            onTapped: function(eventPoint) {
                if (!docPane.contextMenuHost) return
                const localPt = docList.mapFromItem(null, eventPoint.scenePosition.x, eventPoint.scenePosition.y)
                const path = docPane.filePath || ""
                docPane.contextMenuHost.openContextMenu(docList, localPt.x, localPt.y, [
                    { id: "md_reload", label: "重新加载文档", icon: "refresh", action: function() { docPane.reload() } },
                    { id: "md_copy_path", label: "复制文件路径", icon: "copy", enabled: path.length > 0, action: function() { agentBridge.copyToClipboard(path) } },
                    { separator: true },
                    { id: "md_split_right", label: "向右拆分", icon: "splitV", shortcut: "Ctrl+Shift+D", action: function() { docPane.contextMenuHost.splitTabRight(docPane.paneId) } },
                    { id: "md_split_down", label: "向下拆分", icon: "splitH", shortcut: "Alt+Shift+D", action: function() { docPane.contextMenuHost.splitTabDown(docPane.paneId) } },
                    { separator: true },
                    { id: "md_close", label: "关闭选项卡", icon: "close", shortcut: "Ctrl+W", danger: true, action: function() { layoutStore.closeTab(docPane.paneId) } }
                ])
            }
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

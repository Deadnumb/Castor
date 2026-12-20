import QtQuick
import Castor 1.0

// Recursive binary split tree view: renders either a TabGroupView leaf or a 2-child split
// with a 1px draggable hairline divider preserving liveRatio across resizes and zoom.
Item {
    id: nodeRoot
    property var nodeData: ({})
    property var dragHost: null
    property bool isTopEdge: true
    property bool isLeftEdge: true
    property bool isRightEdge: true

    readonly property bool isSplit: Boolean(nodeData && nodeData.type === "split")
    readonly property bool isHorizontal: Boolean(nodeData && nodeData.orientation === "horizontal")
    readonly property string splitId: (nodeData && nodeData.id) ? nodeData.id : ""
    property real liveRatio: (nodeData && nodeData.ratio > 0.12 && nodeData.ratio < 0.88) ? nodeData.ratio : 0.5
    property bool splitterHovered: false
    property bool splitterPressed: false

    function containsGroup(node, targetId) {
        if (!node || !targetId || targetId.length === 0) return false
        if (node.type === "group") return node.id === targetId
        if (node.type === "split") {
            return containsGroup(node.first, targetId) || containsGroup(node.second, targetId)
        }
        return false
    }

    onNodeDataChanged: {
        if (nodeData && nodeData.ratio > 0.12 && nodeData.ratio < 0.88) {
            liveRatio = nodeData.ratio
        }
    }

    Loader {
        anchors.fill: parent
        sourceComponent: nodeRoot.isSplit ? splitComp : groupComp
    }

    Component {
        id: groupComp
        TabGroupView {
            groupData: nodeRoot.nodeData
            dragHost: nodeRoot.dragHost
            isTopEdge: nodeRoot.isTopEdge
            isLeftEdge: nodeRoot.isLeftEdge
            isRightEdge: nodeRoot.isRightEdge
        }
    }

    Component {
        id: splitComp
        Item {
            id: splitBox
            readonly property bool zoomActive: Boolean(layoutStore && layoutStore.isGroupZoomed && layoutStore.zoomedGroupId.length > 0)
            readonly property bool isolateFirst: zoomActive && nodeRoot.containsGroup(nodeRoot.nodeData.first, layoutStore.zoomedGroupId)
            readonly property bool isolateSecond: zoomActive && !isolateFirst && nodeRoot.containsGroup(nodeRoot.nodeData.second, layoutStore.zoomedGroupId)
            readonly property int firstSize: {
                const avail = Math.max(200, (nodeRoot.isHorizontal ? width : height) - 1)
                const minSz = Math.min(180, Math.round(avail * 0.35))
                return Math.max(minSz, Math.min(avail - minSz, Math.round(avail * nodeRoot.liveRatio)))
            }

            function registerSelf() {
                if (nodeRoot.dragHost && nodeRoot.splitId.length > 0) {
                    nodeRoot.dragHost.registerSplitter(nodeRoot.splitId, splitBox, nodeRoot)
                }
            }

            Component.onCompleted: registerSelf()
            onFirstSizeChanged: if (nodeRoot.dragHost) nodeRoot.dragHost.schedulePaneSync()
            onWidthChanged: if (nodeRoot.dragHost) nodeRoot.dragHost.schedulePaneSync()
            onHeightChanged: if (nodeRoot.dragHost) nodeRoot.dragHost.schedulePaneSync()
            Component.onDestruction: {
                if (nodeRoot.dragHost && nodeRoot.splitId.length > 0) {
                    nodeRoot.dragHost.unregisterSplitter(nodeRoot.splitId, splitBox)
                }
            }

            // First branch
            Item {
                id: firstWrap
                visible: !splitBox.isolateSecond
                x: 0
                y: 0
                width: splitBox.isolateFirst ? splitBox.width : (splitBox.isolateSecond ? 0 : (nodeRoot.isHorizontal ? splitBox.firstSize : splitBox.width))
                height: splitBox.isolateFirst ? splitBox.height : (splitBox.isolateSecond ? 0 : (nodeRoot.isHorizontal ? splitBox.height : splitBox.firstSize))
                onWidthChanged: if (nodeRoot.dragHost) nodeRoot.dragHost.schedulePaneSync()
                onHeightChanged: if (nodeRoot.dragHost) nodeRoot.dragHost.schedulePaneSync()

                Loader {
                    anchors.fill: parent
                    source: "qrc:/qml/panels/SplitNodeView.qml"
                    onLoaded: {
                        item.nodeData = Qt.binding(function() { return nodeRoot.nodeData.first })
                        item.dragHost = Qt.binding(function() { return nodeRoot.dragHost })
                        item.isTopEdge = Qt.binding(function() { return splitBox.isolateFirst ? true : nodeRoot.isTopEdge })
                        item.isLeftEdge = Qt.binding(function() { return splitBox.isolateFirst ? true : nodeRoot.isLeftEdge })
                        item.isRightEdge = Qt.binding(function() { return splitBox.isolateFirst ? true : (nodeRoot.isHorizontal ? false : nodeRoot.isRightEdge) })
                    }
                }
            }

            // Second branch
            Item {
                id: secondWrap
                visible: !splitBox.isolateFirst
                x: splitBox.isolateSecond ? 0 : (nodeRoot.isHorizontal ? (splitBox.firstSize + 1) : 0)
                y: splitBox.isolateSecond ? 0 : (nodeRoot.isHorizontal ? 0 : (splitBox.firstSize + 1))
                width: splitBox.isolateSecond ? splitBox.width : (splitBox.isolateFirst ? 0 : (nodeRoot.isHorizontal ? Math.max(1, splitBox.width - splitBox.firstSize - 1) : splitBox.width))
                height: splitBox.isolateSecond ? splitBox.height : (splitBox.isolateFirst ? 0 : (nodeRoot.isHorizontal ? splitBox.height : Math.max(1, splitBox.height - splitBox.firstSize - 1)))
                onXChanged: if (nodeRoot.dragHost) nodeRoot.dragHost.schedulePaneSync()
                onYChanged: if (nodeRoot.dragHost) nodeRoot.dragHost.schedulePaneSync()
                onWidthChanged: if (nodeRoot.dragHost) nodeRoot.dragHost.schedulePaneSync()
                onHeightChanged: if (nodeRoot.dragHost) nodeRoot.dragHost.schedulePaneSync()

                Loader {
                    anchors.fill: parent
                    source: "qrc:/qml/panels/SplitNodeView.qml"
                    onLoaded: {
                        item.nodeData = Qt.binding(function() { return nodeRoot.nodeData.second })
                        item.dragHost = Qt.binding(function() { return nodeRoot.dragHost })
                        item.isTopEdge = Qt.binding(function() { return splitBox.isolateSecond ? true : (nodeRoot.isHorizontal ? nodeRoot.isTopEdge : false) })
                        item.isLeftEdge = Qt.binding(function() { return splitBox.isolateSecond ? true : (nodeRoot.isHorizontal ? false : nodeRoot.isLeftEdge) })
                        item.isRightEdge = Qt.binding(function() { return splitBox.isolateSecond ? true : nodeRoot.isRightEdge })
                    }
                }
            }

            // Crisp 1px visible hairline; unobstructed 10px drag grab lives on Main.qml's splitterOverlay (z: 12).
            Rectangle {
                visible: !splitBox.zoomActive
                z: 20
                x: nodeRoot.isHorizontal ? splitBox.firstSize : 0
                y: nodeRoot.isHorizontal ? 0 : splitBox.firstSize
                width: nodeRoot.isHorizontal ? 1 : splitBox.width
                height: nodeRoot.isHorizontal ? splitBox.height : 1
                color: nodeRoot.splitterPressed ? Theme.accent
                                                : (nodeRoot.splitterHovered ? Theme.borderStrong : Theme.splitterHairline)
            }
        }
    }
}

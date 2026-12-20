import QtQuick
import Castor 1.0

// Interactive split-pane drag handle overlaid on workbench splitter boundaries.
Item {
    id: splitHandle
    property string splitId: ""
    property var splitBox: null
    property var nodeItem: null
    readonly property bool isHorizontal: Boolean(nodeItem && nodeItem.isHorizontal)

    signal ratioLiveChanged()

    objectName: "split_handle_" + splitId
    Accessible.role: Accessible.Separator
    Accessible.name: "Resize Split " + splitId

    Rectangle {
        visible: overlayMa.containsMouse || overlayMa.pressed
        anchors.centerIn: parent
        width: splitHandle.isHorizontal ? 2 : parent.width
        height: splitHandle.isHorizontal ? parent.height : 2
        color: overlayMa.pressed ? Theme.accent : Theme.borderStrong
    }

    MouseArea {
        id: overlayMa
        anchors.fill: parent
        hoverEnabled: true
        preventStealing: true
        cursorShape: splitHandle.isHorizontal ? Qt.SplitHCursor : Qt.SplitVCursor

        onContainsMouseChanged: {
            if (splitHandle.nodeItem) splitHandle.nodeItem.splitterHovered = containsMouse
        }
        onPressedChanged: {
            if (splitHandle.nodeItem) splitHandle.nodeItem.splitterPressed = pressed
        }
        onPositionChanged: function(mouse) {
            if (!(mouse.buttons & Qt.LeftButton) || !splitHandle.splitBox || !splitHandle.nodeItem) return
            const pt = overlayMa.mapToItem(splitHandle.splitBox, mouse.x, mouse.y)
            const total = Math.max(1, (splitHandle.isHorizontal ? splitHandle.splitBox.width : splitHandle.splitBox.height) - 1)
            const next = (splitHandle.isHorizontal ? pt.x : pt.y) / total
            splitHandle.nodeItem.liveRatio = Math.max(0.15, Math.min(0.85, next))
            splitHandle.ratioLiveChanged()
        }
        onReleased: {
            if (splitHandle.splitId.length > 0 && splitHandle.nodeItem) {
                layoutStore.setSplitRatio(splitHandle.splitId, splitHandle.nodeItem.liveRatio)
            }
        }
    }
}

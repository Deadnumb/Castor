import QtQuick
import Castor 1.0

// Vertical sidebar resize sash overlay with subtle hover/drag highlight bar.
Item {
    id: sashRoot
    property string accessibleLabel: ""
    property Item coordinateRoot: null
    readonly property bool dragging: sashMa.pressed
    signal draggedTo(real rootX)

    z: Theme.zSashes
    anchors.top: parent.top
    anchors.bottom: parent.bottom
    width: 8
    Accessible.role: Accessible.Separator
    Accessible.name: sashRoot.accessibleLabel

    Rectangle {
        visible: sashMa.containsMouse || sashMa.pressed
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        width: 2
        color: sashMa.pressed ? Theme.accent : Theme.borderStrong
    }

    MouseArea {
        id: sashMa
        anchors.fill: parent
        hoverEnabled: true
        preventStealing: true
        cursorShape: Qt.SplitHCursor
        onPositionChanged: function(mouse) {
            if (!(mouse.buttons & Qt.LeftButton) || !sashRoot.coordinateRoot) return
            const pt = sashMa.mapToItem(sashRoot.coordinateRoot, mouse.x, mouse.y)
            sashRoot.draggedTo(pt.x)
        }
    }
}

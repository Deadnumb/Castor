import QtQuick
import Castor 1.0

// Interactive 1px hairline divider with an expanded hit-target for resizing sibling panes.
Item {
    id: sash
    property bool vertical: false
    property bool soft: false
    property string accessibleLabel: vertical ? "Resize Vertical Split" : "Resize Horizontal Split"
    readonly property bool dragging: hitMa.pressed
    readonly property bool hovered: hitMa.containsMouse
    signal dragDelta(real delta)

    implicitWidth: vertical ? 1 : 10
    implicitHeight: vertical ? 10 : 1
    z: Theme.zSashes

    Accessible.role: Accessible.Separator
    Accessible.name: sash.accessibleLabel

    Rectangle {
        anchors.centerIn: parent
        width: sash.vertical ? ((sash.hovered || sash.dragging) ? 2 : 1) : parent.width
        height: sash.vertical ? parent.height : ((sash.hovered || sash.dragging) ? 2 : 1)
        color: sash.dragging
            ? Theme.accent
            : (sash.hovered ? Theme.borderStrong : (sash.soft ? Theme.borderSoft : Theme.border))

        Behavior on color { ColorAnimation { duration: Theme.motionInstantMs } }
    }

    MouseArea {
        id: hitMa
        anchors.centerIn: parent
        width: sash.vertical ? 9 : parent.width
        height: sash.vertical ? parent.height : 9
        hoverEnabled: true
        preventStealing: true
        cursorShape: sash.vertical ? Qt.SplitHCursor : Qt.SplitVCursor

        property real lastGlobal: 0

        onPressed: function(mouse) {
            const pt = hitMa.mapToItem(null, mouse.x, mouse.y)
            lastGlobal = sash.vertical ? pt.x : pt.y
        }
        onPositionChanged: function(mouse) {
            if (!(mouse.buttons & Qt.LeftButton)) return
            const pt = hitMa.mapToItem(null, mouse.x, mouse.y)
            const cur = sash.vertical ? pt.x : pt.y
            const delta = cur - lastGlobal
            if (Math.abs(delta) >= 0.5) {
                lastGlobal = cur
                sash.dragDelta(delta)
            }
        }
    }
}

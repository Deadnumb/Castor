import QtQuick
import QtQuick.Controls
import Castor 1.0

// Ultra-thin 5px overlay scrollbar without native desktop arrow chrome.
ScrollBar {
    id: bar
    policy: ScrollBar.AsNeeded
    hoverEnabled: true
    padding: 1

    readonly property bool isHorizontal: orientation === Qt.Horizontal

    implicitWidth: isHorizontal ? 0 : 7
    implicitHeight: isHorizontal ? 7 : 0

    background: Item {}

    contentItem: Rectangle {
        implicitWidth: bar.isHorizontal ? 28 : 5
        implicitHeight: bar.isHorizontal ? 5 : 28
        radius: 3
        color: (bar.pressed || bar.hovered) ? Theme.scrollbarThumbHover : Theme.scrollbarThumb
        opacity: (bar.size < 1.0 && (bar.active || bar.hovered || bar.pressed)) ? 1.0 : 0.0

        Behavior on opacity {
            NumberAnimation {
                duration: Theme.motionFastMs
                easing.type: Easing.OutCubic
            }
        }
        Behavior on color {
            ColorAnimation {
                duration: Theme.motionInstantMs
            }
        }
    }
}

import QtQuick
import QtQuick.Effects
import Castor 1.0

// Layered container surface with elevation levels ("flat" | "card" | "elevated").
// Adds a 1px top specular hairline in dark/pure skins and gates MultiEffect shadow
// strictly to visible elevated surfaces (zero idle VRAM when flat or hidden).
Item {
    id: root

    property string elevation: "card" // "flat" | "card" | "elevated"
    property int radius: Theme.radiusCard
    property color color: elevation === "elevated"
        ? Theme.popoverBg
        : (elevation === "card" ? Theme.btnBg : "transparent")
    property color borderColor: Theme.border
    property int borderWidth: elevation === "flat" ? 0 : 1
    property bool topHighlightEnabled: true
    property int contentPadding: 0
    default property alias contentData: contentHost.data

    readonly property bool isElevated: elevation === "elevated"

    Rectangle {
        id: bgRect
        anchors.fill: parent
        radius: root.radius
        color: root.color
        border.width: root.borderWidth
        border.color: root.borderColor
    }

    MultiEffect {
        anchors.fill: bgRect
        source: bgRect
        visible: root.visible && root.isElevated
        shadowEnabled: visible
        shadowColor: Theme.shadowColor
        shadowBlur: Theme.shadowBlur
        shadowVerticalOffset: Theme.shadowOffsetY
        shadowHorizontalOffset: 0
        autoPaddingEnabled: true
    }

    Rectangle {
        anchors.top: bgRect.top
        anchors.topMargin: 1
        anchors.left: bgRect.left
        anchors.leftMargin: Math.max(1, Math.round(root.radius * 0.5))
        anchors.right: bgRect.right
        anchors.rightMargin: Math.max(1, Math.round(root.radius * 0.5))
        height: 1
        color: Theme.surfaceTopHighlight
        visible: root.topHighlightEnabled && Theme.dark && root.elevation !== "flat" && bgRect.height > 4
    }

    Item {
        id: contentHost
        anchors.fill: parent
        anchors.margins: root.contentPadding
    }
}

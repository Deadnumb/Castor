import QtQuick
import Qcm.Material as MD
import Castor 1.0

// Layered container surface with elevation levels ("flat" | "card" | "elevated").
// Uses Qcm.Material's analytic 9-patch GPU shadow (zero offscreen FBO) plus a 1px top
// specular hairline in dark/pure skins.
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

    MD.ElevationRectangle {
        id: bgRect
        anchors.fill: parent
        radius: root.radius
        color: root.color
        border.width: root.borderWidth
        border.color: root.borderColor
        elevation: (root.visible && root.isElevated && !castorVerifyOffscreen)
                   ? MD.Token.elevation.level2
                   : MD.Token.elevation.level0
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

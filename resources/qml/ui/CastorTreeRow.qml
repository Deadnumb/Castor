import QtQuick
import QtQuick.Layouts
import Qcm.Material as MD
import Castor 1.0
import "../components"

// Accessible tree row scaled with Theme.uiScale, backed by Qcm.Material Skia ripple,
// M3 secondary-container active tint, and strict traffic-light status indicators.
Rectangle {
    id: root
    property string label: ""
    property string meta: ""
    property string iconName: ""
    property color iconColor: active ? Theme.m3OnSecondaryContainer : Theme.textSecondary
    property string dotKind: "" // "" | "live"
    property string statusKind: "" // "" | "idle" | "running" | "completed" | "waiting" | "failed"
    property int leftIndent: 8
    property bool active: false
    property string accessibleName: label
    signal clicked()
    signal contextMenuRequested(real mouseX, real mouseY)

    readonly property string effectiveStatus: {
        if (statusKind.length > 0 && statusKind !== "idle") return statusKind
        if (dotKind === "live") return "completed"
        return ""
    }

    implicitHeight: Theme.rowHeight
    radius: Theme.radiusControl
    color: active ? Theme.m3SecondaryContainer : "transparent"
    border.width: active ? 1 : 0
    border.color: Theme.sidebarActiveBorder

    Accessible.role: Accessible.ListItem
    Accessible.name: root.accessibleName.length > 0 ? root.accessibleName : root.objectName

    MD.Ripple {
        anchors.fill: parent
        radius: root.radius
        interactionSource: clickTarget.interactionSource
        color: root.active ? Theme.m3OnSecondaryContainer : Theme.textPrimary
        animationsEnabled: !castorVerifyOffscreen && Theme.motionScale > 0
    }

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: Math.round(root.leftIndent * Theme.uiScale)
        anchors.rightMargin: Math.round(8 * Theme.uiScale)
        spacing: Math.round(7 * Theme.uiScale)

        VectorIcon {
            visible: root.iconName.length > 0
            Layout.preferredWidth: Math.round(14 * Theme.uiScale)
            Layout.preferredHeight: Math.round(14 * Theme.uiScale)
            name: root.iconName
            fill: root.active
            color: root.iconColor
        }

        Text {
            Layout.fillWidth: true
            text: root.label
            font.family: Theme.uiFont
            font.pixelSize: Theme.fontSm
            font.weight: root.active ? Font.Medium : Font.Normal
            color: root.active ? Theme.m3OnSecondaryContainer : Theme.textSecondary
            elide: Text.ElideRight
            renderType: Text.NativeRendering
        }

        Text {
            visible: root.meta.length > 0
            text: root.meta
            font.family: Theme.monoFont
            font.pixelSize: Theme.fontXs
            color: Theme.textMuted
            renderType: Text.NativeRendering
        }

        CastorRingSpinner {
            visible: root.effectiveStatus === "running"
            running: visible
            Layout.preferredWidth: Math.round(13 * Theme.uiScale)
            Layout.preferredHeight: Math.round(13 * Theme.uiScale)
        }

        Rectangle {
            visible: root.effectiveStatus === "completed"
                     || root.effectiveStatus === "waiting"
                     || root.effectiveStatus === "failed"
            readonly property int dotSz: Math.round(6 * Theme.uiScale)
            Layout.preferredWidth: dotSz
            Layout.preferredHeight: dotSz
            radius: dotSz / 2
            color: root.effectiveStatus === "completed"
                   ? Theme.statusGreen
                   : (root.effectiveStatus === "waiting" ? Theme.statusAmber : Theme.statusFailed)
        }
    }

    HoverHandler {
        cursorShape: Qt.PointingHandCursor
    }

    MD.Clickable {
        id: clickTarget
        anchors.fill: parent
        onClicked: root.clicked()
    }

    MouseArea {
        anchors.fill: parent
        acceptedButtons: Qt.RightButton
        onClicked: function(mouse) {
            root.contextMenuRequested(mouse.x, mouse.y)
        }
    }
}

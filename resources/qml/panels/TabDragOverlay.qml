import QtQuick
import QtQuick.Layouts
import Castor 1.0
import "../components"

// Floating drop-zone preview and dragged-tab pill rendered above live panes during tab drag-to-split.
Item {
    id: overlay
    property bool dragActive: false
    property string hoveredGroupId: ""
    property rect dropPreviewRect: Qt.rect(0, 0, 0, 0)
    property real dragX: 0
    property real dragY: 0
    property string dragIcon: "doc"
    property string dragTitle: ""

    enabled: false

    Rectangle {
        visible: overlay.dragActive && overlay.hoveredGroupId.length > 0 && overlay.dropPreviewRect.width > 10
        z: Theme.zDragPreview
        x: Math.round(overlay.dropPreviewRect.x)
        y: Math.round(overlay.dropPreviewRect.y)
        width: Math.round(overlay.dropPreviewRect.width)
        height: Math.round(overlay.dropPreviewRect.height)
        radius: Theme.radiusControl
        color: Theme.dropOverlayFill
        border.width: 2
        border.color: Theme.dropOverlayBorder
    }

    Rectangle {
        visible: overlay.dragActive
        z: Theme.zDragPill
        x: Math.round(overlay.dragX - width * 0.5)
        y: Math.round(overlay.dragY - height * 0.5)
        width: dragRow.implicitWidth + Math.round(20 * Theme.uiScale)
        height: Math.round(30 * Theme.uiScale)
        radius: Theme.radiusControl
        color: Theme.popoverBg
        border.width: 1
        border.color: Theme.borderStrong
        opacity: 0.94

        RowLayout {
            id: dragRow
            anchors.centerIn: parent
            spacing: 6

            VectorIcon {
                Layout.preferredWidth: Math.round(13 * Theme.uiScale)
                Layout.preferredHeight: Math.round(13 * Theme.uiScale)
                name: overlay.dragIcon
                color: Theme.textPrimary
            }

            Text {
                text: overlay.dragTitle
                font.family: Theme.uiFont
                font.pixelSize: Theme.fontSm
                font.weight: Font.Medium
                color: Theme.textPrimary
                renderType: Text.NativeRendering
            }
        }
    }
}

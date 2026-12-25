import QtQuick
import QtQuick.Layouts
import Castor 1.0
import "../components"

// Floating drop-zone preview with centered pill badge and dragged-tab pill rendered above live panes.
Item {
    id: overlay
    property bool dragActive: false
    property string hoveredGroupId: ""
    property string hoveredZone: ""
    property rect dropPreviewRect: Qt.rect(0, 0, 0, 0)
    property real dragX: 0
    property real dragY: 0
    property string dragIcon: "doc"
    property string dragTitle: ""

    readonly property bool isTabBarTarget: overlay.dragActive
                                           && overlay.hoveredGroupId.length > 0
                                           && overlay.hoveredZone === "tabbar"
    readonly property bool showPreview: overlay.dragActive
                                        && overlay.hoveredGroupId.length > 0
                                        && overlay.hoveredZone !== "tabbar"
                                        && overlay.dropPreviewRect.width > 10
    readonly property string zoneLabel: {
        if (hoveredZone === "right") return "松手右侧分屏"
        if (hoveredZone === "left") return "松手左侧分屏"
        if (hoveredZone === "bottom") return "松手下方分屏"
        if (hoveredZone === "top") return "松手上方分屏"
        if (hoveredZone === "center") return "松手移入此窗格"
        return ""
    }

    property bool _previewPositioned: false
    onShowPreviewChanged: {
        if (!showPreview) _previewPositioned = false
    }
    onDropPreviewRectChanged: {
        if (showPreview && !_previewPositioned) _previewPositioned = true
    }

    enabled: false

    Rectangle {
        id: tabBarInsertCaret
        objectName: "tab_bar_insert_caret"
        visible: overlay.isTabBarTarget && overlay.dropPreviewRect.height > 4
        z: Theme.zDragPreview
        x: Math.round(overlay.dropPreviewRect.x)
        y: Math.round(overlay.dropPreviewRect.y)
        width: Math.max(2, Math.round(overlay.dropPreviewRect.width))
        height: Math.round(overlay.dropPreviewRect.height)
        radius: 2
        color: Theme.m3Primary

        Behavior on x {
            enabled: overlay.isTabBarTarget && !castorHeadlessCheck && Theme.motionScale > 0
            SpringAnimation {
                spring: Theme.springSnappy
                damping: Theme.springDampingSnappy
                epsilon: 0.25
            }
        }
    }

    Rectangle {
        visible: overlay.showPreview
        z: Theme.zDragPreview
        x: Math.round(overlay.dropPreviewRect.x)
        y: Math.round(overlay.dropPreviewRect.y)
        width: Math.round(overlay.dropPreviewRect.width)
        height: Math.round(overlay.dropPreviewRect.height)
        radius: Theme.radiusCard
        color: Theme.dropOverlayFill
        border.width: 2
        border.color: Theme.dropOverlayBorder

        Behavior on x {
            enabled: overlay._previewPositioned && !castorHeadlessCheck && Theme.motionScale > 0
            SpringAnimation {
                spring: Theme.springSnappy
                damping: Theme.springDampingSnappy
                epsilon: 0.25
            }
        }
        Behavior on y {
            enabled: overlay._previewPositioned && !castorHeadlessCheck && Theme.motionScale > 0
            SpringAnimation {
                spring: Theme.springSnappy
                damping: Theme.springDampingSnappy
                epsilon: 0.25
            }
        }
        Behavior on width {
            enabled: overlay._previewPositioned && !castorHeadlessCheck && Theme.motionScale > 0
            SpringAnimation {
                spring: Theme.springSnappy
                damping: Theme.springDampingSnappy
                epsilon: 0.25
            }
        }
        Behavior on height {
            enabled: overlay._previewPositioned && !castorHeadlessCheck && Theme.motionScale > 0
            SpringAnimation {
                spring: Theme.springSnappy
                damping: Theme.springDampingSnappy
                epsilon: 0.25
            }
        }

        Rectangle {
            visible: overlay.zoneLabel.length > 0
            anchors.centerIn: parent
            width: zoneBadgeText.implicitWidth + Math.round(24 * Theme.uiScale)
            height: Math.round(28 * Theme.uiScale)
            radius: Math.round(height * 0.5)
            color: Theme.popoverBg
            border.width: 1
            border.color: Theme.borderStrong

            Text {
                id: zoneBadgeText
                anchors.centerIn: parent
                text: overlay.zoneLabel
                font.family: Theme.uiFont
                font.pixelSize: Theme.fontXs
                font.weight: Font.Medium
                color: Theme.textPrimary
                renderType: Text.NativeRendering
            }
        }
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
            spacing: Math.round(6 * Theme.uiScale)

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

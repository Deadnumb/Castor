import QtQuick
import QtQuick.Effects
import QtQuick.Layouts
import Castor 1.0
import "../components"

// Sliding-pill segmented switcher with spring physics thumb (e.g. Chat | Terminal).
Rectangle {
    id: seg
    property var options: [] // [{ id: "chat", label: "Chat", icon: "messageSquare" }, ...]
    property string currentId: ""
    signal selected(string optionId)

    readonly property int pad: 3
    readonly property int count: Math.max(1, options ? options.length : 1)
    readonly property int activeIndex: {
        if (!options) return 0
        for (let i = 0; i < options.length; ++i) {
            if (options[i].id === currentId) return i
        }
        return 0
    }
    readonly property real slotWidth: Math.max(40, (width - pad * 2) / count)

    implicitWidth: Math.round(count * 94 * Theme.uiScale)
    implicitHeight: Math.round(32 * Theme.uiScale)
    radius: Theme.radiusCard
    color: Theme.segmentedBg
    border.width: 1
    border.color: Theme.borderSoft

    // Animated elevated sliding thumb
    Item {
        id: thumbWrap
        x: seg.pad + seg.activeIndex * seg.slotWidth
        y: seg.pad
        width: seg.slotWidth
        height: seg.height - seg.pad * 2

        Behavior on x {
            NumberAnimation {
                duration: Theme.motionSegmentedMs
                easing.type: Easing.BezierSpline
                easing.bezierCurve: Theme.easeSpringPopCurve
            }
        }

        Rectangle {
            id: thumbRect
            anchors.fill: parent
            radius: Math.max(4, Theme.radiusControl)
            color: Theme.segmentedThumbBg
            border.width: 1
            border.color: Theme.segmentedThumbBorder
        }

        MultiEffect {
            anchors.fill: thumbRect
            source: thumbRect
            visible: seg.visible
            shadowEnabled: seg.visible
            shadowColor: Theme.shadowColor
            shadowBlur: 0.25
            shadowVerticalOffset: 1
            shadowHorizontalOffset: 0
            autoPaddingEnabled: true
        }
    }

    Row {
        anchors.fill: parent
        anchors.margins: seg.pad
        spacing: 0

        Repeater {
            model: seg.options
            delegate: Item {
                id: segCell
                required property var modelData
                readonly property bool isSelected: modelData.id === seg.currentId
                objectName: "seg_" + modelData.id
                Accessible.role: Accessible.RadioButton
                Accessible.name: modelData.label || modelData.id

                width: seg.slotWidth
                height: seg.height - seg.pad * 2

                RowLayout {
                    anchors.centerIn: parent
                    spacing: Math.round(5 * Theme.uiScale)

                    VectorIcon {
                        visible: Boolean(segCell.modelData.icon && segCell.modelData.icon.length > 0)
                        Layout.preferredWidth: Math.round(13 * Theme.uiScale)
                        Layout.preferredHeight: Math.round(13 * Theme.uiScale)
                        name: segCell.modelData.icon || ""
                        color: segCell.isSelected ? Theme.textPrimary : Theme.textSecondary
                    }

                    Text {
                        text: segCell.modelData.label || ""
                        font.family: Theme.uiFont
                        font.pixelSize: Theme.fontSm
                        font.weight: segCell.isSelected ? Font.DemiBold : Font.Normal
                        color: segCell.isSelected ? Theme.textPrimary : Theme.textSecondary
                        renderType: Text.NativeRendering
                    }
                }

                MouseArea {
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {
                        seg.currentId = segCell.modelData.id
                        seg.selected(segCell.modelData.id)
                    }
                }
            }
        }
    }
}

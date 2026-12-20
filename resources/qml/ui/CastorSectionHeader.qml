import QtQuick
import QtQuick.Layouts
import Castor 1.0
import "../components"

// Collapsible section header with chevron, optional leading icon, count badge,
// trailing metadata text, and an inline actions slot.
Item {
    id: root

    property bool expanded: true
    property string title: ""
    property string leadingIcon: ""
    property int badgeCount: 0
    property string trailingMeta: ""
    property string toggleObjectName: ""
    property string accessibleName: title
    property color titleColor: Theme.textPrimary
    property int titlePixelSize: Theme.fontSm
    property int titleWeight: Font.DemiBold
    property string titleFontFamily: Theme.uiFont
    property int titleElide: Text.ElideRight
    property int chevronSize: Math.round(11 * Theme.uiScale)
    property color hoverColor: Theme.sidebarHover
    property int radius: Theme.radiusControl
    property int leftMargin: Math.round(8 * Theme.uiScale)
    property int rightMargin: Math.round(6 * Theme.uiScale)
    property int innerPadding: Math.round(4 * Theme.uiScale)
    default property alias actions: actionsRow.data

    signal toggled()

    implicitHeight: Theme.paneHeaderHeight

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: root.leftMargin
        anchors.rightMargin: root.rightMargin
        spacing: Math.round(4 * Theme.uiScale)

        Rectangle {
            objectName: root.toggleObjectName.length > 0 ? root.toggleObjectName : root.objectName
            Accessible.role: Accessible.Button
            Accessible.name: root.accessibleName.length > 0 ? root.accessibleName : root.title
            Layout.fillWidth: true
            Layout.fillHeight: true
            radius: root.radius
            color: headerMa.containsMouse ? root.hoverColor : "transparent"

            Behavior on color { ColorAnimation { duration: Theme.motionInstantMs } }

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: root.innerPadding
                anchors.rightMargin: root.innerPadding
                spacing: Math.round(6 * Theme.uiScale)

                VectorIcon {
                    Layout.preferredWidth: root.chevronSize
                    Layout.preferredHeight: root.chevronSize
                    name: root.expanded ? "chevronDown" : "chevronRight"
                    color: Theme.textMuted
                }

                VectorIcon {
                    visible: root.leadingIcon.length > 0
                    Layout.preferredWidth: Math.round(13 * Theme.uiScale)
                    Layout.preferredHeight: Math.round(13 * Theme.uiScale)
                    name: root.leadingIcon
                    color: Theme.textMuted
                }

                Text {
                    Layout.fillWidth: root.badgeCount <= 0
                    text: root.title
                    font.family: root.titleFontFamily
                    font.pixelSize: root.titlePixelSize
                    font.weight: root.titleWeight
                    color: root.titleColor
                    elide: root.titleElide
                    maximumLineCount: 1
                    renderType: Text.NativeRendering
                }

                Rectangle {
                    visible: root.badgeCount > 0
                    readonly property int pillH: Math.round(16 * Theme.uiScale)
                    Layout.preferredHeight: pillH
                    Layout.preferredWidth: Math.max(pillH, countText.implicitWidth + Math.round(10 * Theme.uiScale))
                    radius: pillH / 2
                    color: Theme.sidebarActiveBg

                    Text {
                        id: countText
                        anchors.centerIn: parent
                        text: String(root.badgeCount)
                        font.family: Theme.uiFont
                        font.pixelSize: Math.max(10, Theme.fontXs - 1)
                        font.weight: Font.Medium
                        color: Theme.textSecondary
                        renderType: Text.NativeRendering
                    }
                }

                Item {
                    visible: root.badgeCount > 0
                    Layout.fillWidth: true
                }

                Text {
                    visible: root.trailingMeta.length > 0
                    Layout.maximumWidth: Math.round(96 * Theme.uiScale)
                    text: root.trailingMeta
                    font.family: Theme.monoFont
                    font.pixelSize: Theme.fontXs
                    color: Theme.textMuted
                    elide: Text.ElideRight
                    renderType: Text.NativeRendering
                }
            }

            MouseArea {
                id: headerMa
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: root.toggled()
            }
        }

        RowLayout {
            id: actionsRow
            visible: children.length > 0
            spacing: Math.round(4 * Theme.uiScale)
        }
    }
}

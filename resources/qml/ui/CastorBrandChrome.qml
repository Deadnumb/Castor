import QtQuick
import QtQuick.Layouts
import Castor 1.0

// Pinned top-left brand + primary sidebar toggle cluster.
// When collapsed, the brand mark and wordmark smoothly tuck away while the toggle stays pinned.
RowLayout {
    id: chrome
    property bool collapsed: false
    property bool showTrailingDivider: false
    property bool animate: true
    signal toggleRequested()

    height: Theme.topBarHeight
    spacing: collapsed ? Math.round(4 * Theme.uiScale) : Math.round(8 * Theme.uiScale)

    Item {
        Layout.preferredWidth: chrome.collapsed ? 0 : brandRow.implicitWidth
        Layout.fillHeight: true
        opacity: chrome.collapsed ? 0.0 : 1.0
        clip: true

        Behavior on Layout.preferredWidth {
            enabled: chrome.animate
            NumberAnimation {
                duration: chrome.collapsed ? Theme.motionSidebarCloseMs : Theme.motionSidebarOpenMs
                easing.type: Easing.BezierSpline
                easing.bezierCurve: chrome.collapsed ? Theme.easeSnappyCloseCurve : Theme.easeOutExpoCurve
            }
        }
        Behavior on opacity {
            enabled: chrome.animate
            NumberAnimation {
                duration: Theme.motionFastMs
                easing.type: Easing.OutCubic
            }
        }

        RowLayout {
            id: brandRow
            anchors.left: parent.left
            anchors.verticalCenter: parent.verticalCenter
            spacing: Math.round(7 * Theme.uiScale)

            Image {
                objectName: "brand_logo_icon"
                Layout.preferredWidth: Math.round(20 * Theme.uiScale)
                Layout.preferredHeight: Math.round(20 * Theme.uiScale)
                source: "qrc:/icons/castor.png"
                sourceSize.width: 64
                sourceSize.height: 64
                fillMode: Image.PreserveAspectFit
                smooth: true
                mipmap: true
                Accessible.role: Accessible.Graphic
                Accessible.name: "Castor Logo"
            }

            Text {
                text: "Castor"
                font.family: Theme.uiFont
                font.pixelSize: Theme.fontMd
                font.weight: Font.DemiBold
                color: Theme.textPrimary
                renderType: Text.NativeRendering
            }
        }
    }

    CastorIconButton {
        objectName: chrome.collapsed ? "btn_expand_sidebar" : "btn_collapse_sidebar"
        accessibleName: chrome.collapsed ? "Expand Sidebar" : "Collapse Sidebar"
        tooltipText: chrome.collapsed ? "展开侧栏" : "收起侧栏"
        tooltipShortcut: "Ctrl+B"
        iconName: "panelLeft"
        iconSize: Math.round(15 * Theme.uiScale)
        implicitWidth: Math.round(28 * Theme.uiScale)
        implicitHeight: Math.round(28 * Theme.uiScale)
        active: !chrome.collapsed
        Layout.alignment: Qt.AlignVCenter
        onClicked: chrome.toggleRequested()
    }

    CastorDivider {
        vertical: true
        soft: true
        visible: chrome.showTrailingDivider
        Layout.preferredHeight: Math.round(16 * Theme.uiScale)
        Layout.alignment: Qt.AlignVCenter
    }
}

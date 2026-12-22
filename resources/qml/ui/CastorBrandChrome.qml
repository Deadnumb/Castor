import QtQuick
import QtQuick.Layouts
import Castor 1.0

// Pinned top-left brand mark + primary sidebar toggle cluster.
// The logo and toggle keep constant geometry regardless of sidebar state so the
// toggle never shifts horizontally when collapsing or expanding the sidebar.
RowLayout {
    id: chrome
    property bool collapsed: false
    property bool showTrailingDivider: false
    signal toggleRequested()

    height: Theme.topBarHeight
    spacing: Math.round(8 * Theme.uiScale)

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

import QtQuick
import QtQuick.Layouts
import Castor 1.0

// Persistent top-right layout toggle and native Win11 caption controls.
// Mirrors the left sidebar's menuOpen / menu glyphs for symmetric collapse affordances.
RowLayout {
    id: captionsRoot
    spacing: 2
    property bool hideSidebarToggle: false

    CastorIconButton {
        objectName: "btn_toggle_right_sidebar"
        accessibleName: "Toggle Right Sidebar"
        tooltipText: layoutStore.rightSidebarOpen ? "收起右侧栏" : "展开右侧栏"
        tooltipShortcut: "Ctrl+Shift+E"
        iconName: layoutStore.rightSidebarOpen ? "menuOpenRight" : "menu"
        iconSize: Math.round(17 * Theme.uiScale)
        implicitWidth: Math.round(28 * Theme.uiScale)
        implicitHeight: Math.round(28 * Theme.uiScale)
        visible: !captionsRoot.hideSidebarToggle
        onClicked: layoutStore.rightSidebarOpen = !layoutStore.rightSidebarOpen
    }

    CastorDivider {
        vertical: true
        soft: true
        visible: !captionsRoot.hideSidebarToggle
        Layout.preferredHeight: Math.round(16 * Theme.uiScale)
        Layout.alignment: Qt.AlignVCenter
        Layout.leftMargin: 3
        Layout.rightMargin: 3
    }

    Row {
        Layout.fillHeight: true
        spacing: 0

        CastorIconButton {
            objectName: "btn_win_minimize"
            accessibleName: "Minimize Window"
            iconName: "minimize"
            iconSize: 11
            strokeWidth: 1.4
            width: 38
            height: parent.height
            radius: 0
            onClicked: windowHost.minimizeWindow()
        }

        CastorIconButton {
            objectName: "btn_win_maximize"
            accessibleName: "Toggle Maximize"
            iconName: windowHost.maximized ? "restore" : "maximize"
            iconSize: 10
            strokeWidth: 1.4
            width: 38
            height: parent.height
            radius: 0
            onClicked: windowHost.toggleMaximizeWindow()
        }

        CastorIconButton {
            objectName: "btn_win_close"
            accessibleName: "Close Window"
            iconName: "close"
            iconSize: 11
            strokeWidth: 1.5
            danger: true
            width: 40
            height: parent.height
            radius: 0
            onClicked: windowHost.closeWindow()
        }
    }
}

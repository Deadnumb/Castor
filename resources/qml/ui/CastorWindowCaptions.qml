import QtQuick
import QtQuick.Layouts
import Castor 1.0

// Reusable top-right window caption cluster (optional zoom pill, Right Sidebar toggle, Win11 minimize/maximize/close).
RowLayout {
    id: captionsRoot
    spacing: Math.round(4 * Theme.uiScale)

    CastorButton {
        visible: Math.abs(layoutStore.uiScale - 1.0) > 0.01
        objectName: "btn_topbar_zoom"
        accessibleName: "Reset Zoom"
        text: Math.round(layoutStore.uiScale * 100) + "%"
        variant: "ghost"
        implicitHeight: Math.round(24 * Theme.uiScale)
        onClicked: layoutStore.resetZoom()
    }

    CastorIconButton {
        objectName: "btn_toggle_right_sidebar"
        accessibleName: "Toggle Right Sidebar"
        iconName: layoutStore.rightSidebarOpen ? "panelRightClose" : "panelRightOpen"
        active: layoutStore.rightSidebarOpen
        onClicked: layoutStore.rightSidebarOpen = !layoutStore.rightSidebarOpen
    }

    CastorDivider {
        vertical: true
        Layout.fillHeight: true
        Layout.leftMargin: 2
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
            onClicked: acrylic.minimizeWindow()
        }

        CastorIconButton {
            objectName: "btn_win_maximize"
            accessibleName: "Toggle Maximize"
            iconName: acrylic.maximized ? "restore" : "maximize"
            iconSize: 10
            strokeWidth: 1.4
            width: 38
            height: parent.height
            radius: 0
            onClicked: acrylic.toggleMaximizeWindow()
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
            onClicked: acrylic.closeWindow()
        }
    }
}

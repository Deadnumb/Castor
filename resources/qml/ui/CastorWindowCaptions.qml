import QtQuick
import QtQuick.Layouts
import Castor 1.0

// Reusable top-right LayoutControls and WindowControls cluster (zoom pill, left/right sidebar toggles, Win11 captions).
RowLayout {
    id: captionsRoot
    spacing: 2

    CastorButton {
        visible: Math.abs(layoutStore.uiScale - 1.0) > 0.01
        objectName: "btn_topbar_zoom"
        accessibleName: "Reset Zoom"
        text: Math.round(layoutStore.uiScale * 100) + "%"
        variant: "ghost"
        implicitHeight: 24
        implicitWidth: 44
        onClicked: layoutStore.resetZoom()
    }

    CastorIconButton {
        objectName: "btn_toggle_left_sidebar"
        accessibleName: "Toggle Left Sidebar"
        iconName: "panelLeft"
        iconSize: 14
        implicitWidth: 26
        implicitHeight: 26
        active: !layoutStore.sidebarCollapsed
        onClicked: layoutStore.sidebarCollapsed = !layoutStore.sidebarCollapsed
    }

    CastorIconButton {
        objectName: "btn_toggle_right_sidebar"
        accessibleName: "Toggle Right Sidebar"
        iconName: "panelRight"
        iconSize: 14
        implicitWidth: 26
        implicitHeight: 26
        active: layoutStore.rightSidebarOpen
        onClicked: layoutStore.rightSidebarOpen = !layoutStore.rightSidebarOpen
    }

    CastorDivider {
        vertical: true
        Layout.preferredHeight: 16
        Layout.alignment: Qt.AlignVCenter
        Layout.leftMargin: 2
        Layout.rightMargin: 2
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

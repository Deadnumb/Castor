import QtQuick
import QtQuick.Layouts
import Castor 1.0

// Reusable top-right LayoutControls and WindowControls cluster:
// zoom reset pill (when scaled), single symmetric secondary-sidebar toggle, and native Win11 captions.
RowLayout {
    id: captionsRoot
    spacing: 2

    CastorButton {
        visible: Math.abs(layoutStore.uiScale - 1.0) > 0.01
        objectName: "btn_topbar_zoom"
        accessibleName: "Reset Zoom"
        text: Math.round(layoutStore.uiScale * 100) + "%"
        variant: "ghost"
        implicitHeight: Math.round(24 * Theme.uiScale)
        implicitWidth: Math.round(44 * Theme.uiScale)
        onClicked: layoutStore.resetZoom()
    }

    CastorIconButton {
        objectName: "btn_toggle_right_sidebar"
        accessibleName: "Toggle Right Sidebar"
        tooltipText: layoutStore.rightSidebarOpen ? "收起右侧栏" : "展开右侧栏"
        tooltipShortcut: "Ctrl+Shift+E"
        iconName: "panelRight"
        iconSize: Math.round(15 * Theme.uiScale)
        implicitWidth: Math.round(28 * Theme.uiScale)
        implicitHeight: Math.round(28 * Theme.uiScale)
        active: layoutStore.rightSidebarOpen
        onClicked: layoutStore.rightSidebarOpen = !layoutStore.rightSidebarOpen
    }

    CastorDivider {
        vertical: true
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

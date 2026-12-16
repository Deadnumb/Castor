import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Castor 1.0
import "components"
import "ui"
import "panels"

Window {
    id: mainWindow
    objectName: "main_window"
    width: Math.min(1360, Math.max(960, Math.round(Screen.desktopAvailableWidth * 0.88)))
    height: Math.min(820, Math.max(600, Math.round(Screen.desktopAvailableHeight * 0.86)))
    x: castorVerifyOffscreen ? -3200 : Math.round((Screen.desktopAvailableWidth - width) / 2)
    y: castorVerifyOffscreen ? 100 : Math.round((Screen.desktopAvailableHeight - height) / 2)
    minimumWidth: 860
    minimumHeight: 540
    visible: !castorHeadlessCheck
    color: "transparent"
    flags: castorVerifyOffscreen
           ? (Qt.Window | Qt.FramelessWindowHint | Qt.WindowDoesNotAcceptFocus)
           : (Qt.Window | Qt.FramelessWindowHint)
    title: "Castor"

    function syncSkinState() {
        Theme.skin = layoutStore.skin
        acrylic.darkMode = Theme.dark
        agentBridge.darkMode = Theme.dark
    }

    Component.onCompleted: syncSkinState()

    Connections {
        target: layoutStore
        function onSkinChanged() { mainWindow.syncSkinState() }
    }

    Shortcut {
        sequences: ["Ctrl+T"]
        onActivated: layoutStore.cycleSkin()
    }

    Shortcut {
        sequences: ["Ctrl+B"]
        onActivated: layoutStore.sidebarCollapsed = !layoutStore.sidebarCollapsed
    }

    Item {
        anchors.fill: parent

        RowLayout {
            anchors.fill: parent
            spacing: 0

            // Zone A: Collapsible translucent Acrylic sidebar
            Sidebar {
                id: sidebar
                Layout.preferredWidth: layoutStore.sidebarCollapsed ? 0 : 220
                Layout.fillHeight: true
                visible: !layoutStore.sidebarCollapsed
                onToggleCollapseRequested: layoutStore.sidebarCollapsed = true
            }

            // Zone B: Unified 38px Tab Strip + Arbitrary Recursive Split Workbench
            ColumnLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                spacing: 0

                // Unified 38px Tab Bar + Win11 Caption Controls (zero redundant titlebar)
                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: Theme.topBarHeight
                    color: Theme.topBarBg

                    MouseArea {
                        anchors.fill: parent
                        onPressed: acrylic.startSystemMove()
                        onDoubleClicked: acrylic.toggleMaximizeWindow()
                    }

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 6
                        anchors.rightMargin: 0
                        spacing: 3

                        CastorIconButton {
                            visible: layoutStore.sidebarCollapsed
                            objectName: "btn_expand_sidebar"
                            accessibleName: "Expand Sidebar"
                            iconName: "panelLeftOpen"
                            onClicked: layoutStore.sidebarCollapsed = false
                        }

                        Repeater {
                            model: layoutStore.tabs
                            delegate: Rectangle {
                                id: tabPill
                                required property var modelData
                                readonly property bool isActive: modelData.id === layoutStore.activeTabId
                                objectName: "tab_" + modelData.id
                                Accessible.role: Accessible.PageTab
                                Accessible.name: modelData.title

                                Layout.preferredHeight: 28
                                implicitWidth: tabRow.implicitWidth + 16
                                radius: Theme.radiusControl
                                color: isActive ? Theme.centerBg
                                                : (tabMa.containsMouse ? Theme.btnHover : "transparent")
                                border.width: isActive ? 1 : 0
                                border.color: Theme.border

                                RowLayout {
                                    id: tabRow
                                    anchors.centerIn: parent
                                    spacing: 6

                                    VectorIcon {
                                        width: 12
                                        height: 12
                                        name: tabPill.modelData.icon || "layoutGrid"
                                        color: tabPill.isActive ? Theme.textPrimary : Theme.textSecondary
                                    }

                                    Text {
                                        text: tabPill.modelData.title
                                        font.pixelSize: 12
                                        font.weight: tabPill.isActive ? Font.Medium : Font.Normal
                                        color: tabPill.isActive ? Theme.textPrimary : Theme.textSecondary
                                        renderType: Text.NativeRendering
                                    }

                                    CastorIconButton {
                                        visible: layoutStore.tabs.length > 1
                                        objectName: "btn_close_tab_" + tabPill.modelData.id
                                        accessibleName: "Close Tab " + tabPill.modelData.title
                                        iconName: "close"
                                        iconSize: 10
                                        implicitWidth: 16
                                        implicitHeight: 16
                                        onClicked: layoutStore.closeTab(tabPill.modelData.id)
                                    }
                                }

                                MouseArea {
                                    id: tabMa
                                    anchors.fill: parent
                                    z: -1
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: layoutStore.activeTabId = tabPill.modelData.id
                                }
                            }
                        }

                        CastorIconButton {
                            objectName: "btn_term_add"
                            accessibleName: "New Terminal"
                            iconName: "plus"
                            onClicked: layoutStore.addTab("terminal")
                        }

                        Item { Layout.fillWidth: true }

                        CastorIconButton {
                            objectName: "btn_term_split_v"
                            accessibleName: "Split Vertical"
                            iconName: "splitV"
                            onClicked: layoutStore.splitPane(layoutStore.focusedPaneId, "horizontal", "terminal")
                        }

                        CastorIconButton {
                            objectName: "btn_term_split_h"
                            accessibleName: "Split Horizontal"
                            iconName: "splitH"
                            onClicked: layoutStore.splitPane(layoutStore.focusedPaneId, "vertical", "terminal")
                        }

                        CastorDivider {
                            vertical: true
                            Layout.fillHeight: true
                            Layout.leftMargin: 4
                        }

                        // Native-feel Win11 frameless window controls
                        Row {
                            Layout.fillHeight: true
                            spacing: 0

                            CastorIconButton {
                                objectName: "btn_win_minimize"
                                accessibleName: "Minimize Window"
                                iconName: "minimize"
                                iconSize: 11
                                strokeWidth: 1.4
                                width: 40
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
                                width: 40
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
                                width: 42
                                height: parent.height
                                radius: 0
                                onClicked: acrylic.closeWindow()
                            }
                        }
                    }

                    CastorDivider {
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.bottom: parent.bottom
                    }
                }

                // Active Tab Recursive Split Tree (rebuilds cleanly on layout revision)
                Item {
                    Layout.fillWidth: true
                    Layout.fillHeight: true

                    SplitNodeView {
                        anchors.fill: parent
                        nodeData: layoutStore.activeTabRoot
                    }
                }
            }
        }

        // Crisp 1px window border
        Rectangle {
            anchors.fill: parent
            color: "transparent"
            border.width: acrylic.maximized ? 0 : 1
            border.color: Theme.windowBorder
        }
    }
}

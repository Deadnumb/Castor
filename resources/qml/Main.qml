import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Castor 1.0
import "components"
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

    property bool showMarkdownPane: true

    Shortcut {
        sequences: ["Ctrl+T"]
        onActivated: {
            Theme.dark = !Theme.dark
            acrylic.darkMode = Theme.dark
            agentBridge.darkMode = Theme.dark
        }
    }

    Item {
        anchors.fill: parent

        RowLayout {
            anchors.fill: parent
            spacing: 0

            // Zone 1: Left Frosted Win11 Acrylic Sidebar
            Sidebar {
                id: sidebar
                Layout.preferredWidth: 192
                Layout.fillHeight: true
            }

            // Zone 2 (Solid White Center) + Zone 3 (Dark Frosted Acrylic Terminal)
            SplitView {
                Layout.fillWidth: true
                Layout.fillHeight: true
                orientation: Qt.Horizontal

                handle: Rectangle {
                    implicitWidth: 1
                    color: SplitHandle.pressed ? Theme.accent
                                               : (SplitHandle.hovered ? Theme.accent : Theme.border)
                }

                // Center Solid White Workspace
                Rectangle {
                    id: centerWorkspace
                    SplitView.fillWidth: true
                    SplitView.minimumWidth: 420
                    color: Theme.centerBg

                    ColumnLayout {
                        anchors.fill: parent
                        spacing: 0

                        // Center Top Bar (clean, zero fluff subtitle, draggable!)
                        Rectangle {
                            Layout.fillWidth: true
                            Layout.preferredHeight: 48
                            color: Theme.topBarBg

                            MouseArea {
                                anchors.fill: parent
                                onPressed: acrylic.startSystemMove()
                                onDoubleClicked: acrylic.toggleMaximizeWindow()
                            }

                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: 16
                                anchors.rightMargin: 14
                                spacing: 10

                                Rectangle {
                                    width: 28; height: 28; radius: 6
                                    color: backMa.containsMouse ? Theme.btnHover : "transparent"
                                    VectorIcon {
                                        anchors.centerIn: parent
                                        width: 15; height: 15
                                        name: "back"
                                        color: Theme.textSecondary
                                    }
                                    MouseArea {
                                        id: backMa
                                        anchors.fill: parent
                                        hoverEnabled: true
                                        cursorShape: Qt.PointingHandCursor
                                    }
                                }

                                VectorIcon {
                                    width: 15; height: 15
                                    name: "branch"
                                    color: Theme.textSecondary
                                }

                                Text {
                                    objectName: "workspace_title"
                                    text: agentBridge.workspaceName
                                    font.pixelSize: 14
                                    font.weight: Font.DemiBold
                                    color: Theme.textPrimary
                                    renderType: Text.NativeRendering
                                }

                                Item { Layout.fillWidth: true }

                                // "+ New Task" button
                                Rectangle {
                                    objectName: "btn_new_task"
                                    Accessible.role: Accessible.Button
                                    Accessible.name: "New Task"
                                    height: 30
                                    implicitWidth: newTaskRow.implicitWidth + 20
                                    radius: 7
                                    color: newTaskMa.containsMouse ? Theme.btnHover : Theme.btnBg
                                    border.width: 1
                                    border.color: Theme.btnBorder

                                    RowLayout {
                                        id: newTaskRow
                                        anchors.centerIn: parent
                                        spacing: 5
                                        VectorIcon { width: 12; height: 12; name: "plus"; color: Theme.textPrimary }
                                        Text {
                                            text: "New Task"
                                            font.pixelSize: 12
                                            font.weight: Font.Medium
                                            color: Theme.textPrimary
                                            renderType: Text.NativeRendering
                                        }
                                    }

                                    MouseArea {
                                        id: newTaskMa
                                        anchors.fill: parent
                                        hoverEnabled: true
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: agentBridge.startNewTask()
                                    }
                                }

                                // "</> Code" toggle Markdown / Doc pane button
                                Rectangle {
                                    objectName: "btn_toggle_code"
                                    Accessible.role: Accessible.Button
                                    Accessible.name: "Code"
                                    height: 30
                                    implicitWidth: codeBtnRow.implicitWidth + 20
                                    radius: 7
                                    color: codeBtnMa.containsMouse
                                           ? Theme.btnHover
                                           : (mainWindow.showMarkdownPane ? Theme.userBubbleBg : Theme.btnBg)
                                    border.width: 1
                                    border.color: Theme.btnBorder

                                    RowLayout {
                                        id: codeBtnRow
                                        anchors.centerIn: parent
                                        spacing: 6
                                        VectorIcon { width: 13; height: 13; name: "code"; color: Theme.textPrimary }
                                        Text {
                                            text: "Code"
                                            font.pixelSize: 12
                                            font.weight: Font.Medium
                                            color: Theme.textPrimary
                                            renderType: Text.NativeRendering
                                        }
                                    }

                                    MouseArea {
                                        id: codeBtnMa
                                        anchors.fill: parent
                                        hoverEnabled: true
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: mainWindow.showMarkdownPane = !mainWindow.showMarkdownPane
                                    }
                                }

                                // Light / Dark theme toggle
                                Rectangle {
                                    objectName: "btn_toggle_theme"
                                    Accessible.role: Accessible.Button
                                    Accessible.name: "Toggle Theme"
                                    width: 30; height: 30; radius: 7
                                    color: themeMa.containsMouse ? Theme.btnHover : "transparent"

                                    VectorIcon {
                                        anchors.centerIn: parent
                                        width: 14; height: 14
                                        name: Theme.dark ? "sun" : "moon"
                                        color: Theme.textSecondary
                                    }

                                    MouseArea {
                                        id: themeMa
                                        anchors.fill: parent
                                        hoverEnabled: true
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: {
                                            Theme.dark = !Theme.dark
                                            acrylic.darkMode = Theme.dark
                                            agentBridge.darkMode = Theme.dark
                                        }
                                    }
                                }
                            }

                            Rectangle {
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.bottom: parent.bottom
                                height: 1
                                color: Theme.border
                            }
                        }

                        // Center inner SplitView: Markdown Reader + Agent Chat
                        SplitView {
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            orientation: Qt.Horizontal

                            handle: Rectangle {
                                implicitWidth: 1
                                color: SplitHandle.pressed ? Theme.accent
                                                           : (SplitHandle.hovered ? Theme.accent : Theme.border)
                            }

                            MarkdownPane {
                                objectName: "markdown_pane"
                                visible: mainWindow.showMarkdownPane
                                SplitView.preferredWidth: centerWorkspace.width * 0.47
                                SplitView.minimumWidth: 220
                                onCloseRequested: mainWindow.showMarkdownPane = false
                            }

                            AgentChatPane {
                                objectName: "chat_pane"
                                SplitView.fillWidth: true
                                SplitView.minimumWidth: 260
                            }
                        }
                    }
                }

                // Zone 3: Right Dark Frosted Acrylic Real GPU Terminal Panel
                TerminalPanel {
                    id: terminalPanel
                    objectName: "terminal_panel"
                    SplitView.preferredWidth: Math.max(320, Math.round(mainWindow.width * 0.34))
                    SplitView.minimumWidth: 260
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

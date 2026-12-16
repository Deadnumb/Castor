import QtQuick
import QtQuick.Layouts
import Castor 1.0
import "../components"

Rectangle {
    id: sidebar
    objectName: "sidebar"
    color: Theme.sidebarBg

    property string activeNav: "Home"
    property string activeProject: agentBridge.workspaceName
    signal navSelected(string nav)
    signal projectSelected(string projectName)

    readonly property var navItems: [
        { id: "Home", icon: "home" },
        { id: "Agents", icon: "agents" },
        { id: "Workflows", icon: "workflows" },
        { id: "Projects", icon: "projects" },
        { id: "Settings", icon: "settings" }
    ]

    readonly property var recentProjects: [
        { name: "ai-coding-agent", dotKind: "green" },
        { name: "castor-spec", dotKind: "blue" },
        { name: "website-redesign", dotKind: "idle" },
        { name: "data-pipeline", dotKind: "idle" },
        { name: "mobile-app", dotKind: "idle" },
        { name: "docs-generator", dotKind: "idle" }
    ]

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // Top brand bar (draggable window move strip!)
        Item {
            Layout.fillWidth: true
            Layout.preferredHeight: 48

            MouseArea {
                anchors.fill: parent
                onPressed: acrylic.startSystemMove()
                onDoubleClicked: acrylic.toggleMaximizeWindow()
            }

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 16
                anchors.rightMargin: 12
                spacing: 8

                Rectangle {
                    width: 22
                    height: 22
                    radius: 6
                    color: Theme.brandBg
                    VectorIcon {
                        anchors.centerIn: parent
                        width: 14
                        height: 14
                        name: "castor"
                        color: Theme.brandFg
                        strokeWidth: 1.5
                    }
                }

                Text {
                    text: "Castor"
                    font.pixelSize: 15
                    font.weight: Font.DemiBold
                    color: Theme.textPrimary
                    renderType: Text.NativeRendering
                }

                Item { Layout.fillWidth: true }
            }
        }

        // Primary navigation
        ColumnLayout {
            Layout.fillWidth: true
            Layout.leftMargin: 10
            Layout.rightMargin: 10
            Layout.topMargin: 6
            spacing: 2

            Repeater {
                model: sidebar.navItems
                delegate: Rectangle {
                    id: navBtn
                    required property var modelData
                    objectName: "nav_" + modelData.id
                    Accessible.role: Accessible.Button
                    Accessible.name: modelData.id
                    readonly property bool selected: sidebar.activeNav === modelData.id

                    Layout.fillWidth: true
                    Layout.preferredHeight: 34
                    radius: 7
                    color: selected ? Theme.sidebarActiveBg
                                    : (navMouse.containsMouse ? Theme.sidebarHover : "transparent")
                    border.width: selected ? 1 : 0
                    border.color: Theme.sidebarActiveBorder

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 10
                        anchors.rightMargin: 10
                        spacing: 10

                        VectorIcon {
                            width: 15
                            height: 15
                            name: navBtn.modelData.icon
                            color: navBtn.selected ? Theme.textPrimary : Theme.textSecondary
                            strokeWidth: navBtn.selected ? 1.8 : 1.5
                        }

                        Text {
                            text: navBtn.modelData.id
                            font.pixelSize: 13
                            font.weight: navBtn.selected ? Font.DemiBold : Font.Normal
                            color: navBtn.selected ? Theme.textPrimary : Theme.textSecondary
                            renderType: Text.NativeRendering
                        }

                        Item { Layout.fillWidth: true }
                    }

                    MouseArea {
                        id: navMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            sidebar.activeNav = navBtn.modelData.id
                            sidebar.navSelected(navBtn.modelData.id)
                        }
                    }
                }
            }
        }

        // Hairline divider
        Rectangle {
            Layout.fillWidth: true
            Layout.leftMargin: 14
            Layout.rightMargin: 14
            Layout.topMargin: 14
            Layout.bottomMargin: 12
            height: 1
            color: Theme.border
        }

        // Recent projects header
        Text {
            Layout.leftMargin: 18
            Layout.bottomMargin: 6
            text: "Recent"
            font.pixelSize: 11
            font.weight: Font.Medium
            color: Theme.textMuted
            renderType: Text.NativeRendering
        }

        // Recent projects list
        ColumnLayout {
            Layout.fillWidth: true
            Layout.leftMargin: 10
            Layout.rightMargin: 10
            spacing: 2

            Repeater {
                model: sidebar.recentProjects
                delegate: Rectangle {
                    id: projItem
                    required property var modelData
                    objectName: "proj_" + modelData.name
                    Accessible.role: Accessible.ListItem
                    Accessible.name: modelData.name
                    readonly property bool isCurrent: sidebar.activeProject === modelData.name

                    Layout.fillWidth: true
                    Layout.preferredHeight: 30
                    radius: 6
                    color: isCurrent ? Theme.sidebarActiveBg
                                     : (projMouse.containsMouse ? Theme.sidebarHover : "transparent")
                    border.width: isCurrent ? 1 : 0
                    border.color: Theme.sidebarActiveBorder

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 10
                        anchors.rightMargin: 10
                        spacing: 9

                        Rectangle {
                            width: 7
                            height: 7
                            radius: 3.5
                            color: projItem.modelData.dotKind === "green"
                                   ? Theme.statusGreen
                                   : (projItem.modelData.dotKind === "blue" ? Theme.statusBlue : Theme.statusIdle)
                        }

                        Text {
                            Layout.fillWidth: true
                            text: projItem.modelData.name
                            elide: Text.ElideRight
                            font.pixelSize: 13
                            font.weight: projItem.isCurrent ? Font.Medium : Font.Normal
                            color: projItem.isCurrent ? Theme.textPrimary : Theme.textSecondary
                            renderType: Text.NativeRendering
                        }
                    }

                    MouseArea {
                        id: projMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            agentBridge.selectProject(projItem.modelData.name)
                            sidebar.projectSelected(projItem.modelData.name)
                        }
                    }
                }
            }
        }

        Item { Layout.fillHeight: true }

        // Bottom hairline
        Rectangle {
            Layout.fillWidth: true
            height: 1
            color: Theme.border
        }

        // Connected status footer (clean, minimal)
        Rectangle {
            objectName: "sidebar_model_status"
            Accessible.role: Accessible.Button
            Accessible.name: "Cycle Active Model"
            Layout.fillWidth: true
            Layout.preferredHeight: 54
            color: footerMouse.containsMouse ? Theme.sidebarHover : "transparent"

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 16
                anchors.rightMargin: 14
                spacing: 10

                Rectangle {
                    width: 8
                    height: 8
                    radius: 4
                    color: Theme.statusGreen
                }

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 1

                    Text {
                        text: "Connected"
                        font.pixelSize: 13
                        font.weight: Font.Medium
                        color: Theme.textPrimary
                        renderType: Text.NativeRendering
                    }

                    Text {
                        text: agentBridge.activeModel
                        font.pixelSize: 11
                        color: Theme.textMuted
                        renderType: Text.NativeRendering
                    }
                }

                VectorIcon {
                    width: 13
                    height: 13
                    name: "chevronRight"
                    color: Theme.textMuted
                }
            }

            MouseArea {
                id: footerMouse
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: {
                    const models = ["Claude Sonnet", "Codex GPT-5", "Antigravity"]
                    const idx = models.indexOf(agentBridge.activeModel)
                    agentBridge.activeModel = models[(idx + 1) % models.length]
                }
            }
        }
    }

    // Right border hairline separating Acrylic sidebar from solid white center
    Rectangle {
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        anchors.right: parent.right
        width: 1
        color: Theme.border
    }
}

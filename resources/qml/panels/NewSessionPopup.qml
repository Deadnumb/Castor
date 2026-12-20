import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Castor 1.0
import "../components"
import "../ui"

// Elevated new-session Agent picker with default main-directory launch
// and an optional expandable secondary worktree workspace menu.
CastorPopup {
    id: picker
    objectName: "agent_picker_popup"
    modal: true
    anchors.centerIn: Overlay.overlay
    width: Math.min(parent ? (parent.width - Math.round(48 * Theme.uiScale)) : 340, Math.round(344 * Theme.uiScale))

    property bool workspaceMenuOpen: false
    property var agentCatalog: [
        { id: "codex", name: "OpenAI Codex", subtitle: "codex app-server" },
        { id: "claude", name: "Claude Code", subtitle: "claude code" },
        { id: "gemini", name: "Gemini CLI", subtitle: "gemini cli" }
    ]

    signal agentSelected(string provider)

    onOpened: workspaceMenuOpen = false

    contentItem: ColumnLayout {
        spacing: Math.round(8 * Theme.uiScale)

        RowLayout {
            Layout.fillWidth: true
            spacing: Math.round(6 * Theme.uiScale)

            Text {
                Layout.fillWidth: true
                text: "新建会话"
                font.family: Theme.uiFont
                font.pixelSize: Theme.fontMd
                font.weight: Font.DemiBold
                color: Theme.textPrimary
                renderType: Text.NativeRendering
            }

            CastorIconButton {
                objectName: "btn_close_agent_picker"
                accessibleName: "Close Agent Picker"
                iconName: "close"
                iconSize: Math.round(12 * Theme.uiScale)
                implicitWidth: Math.round(24 * Theme.uiScale)
                implicitHeight: Math.round(24 * Theme.uiScale)
                onClicked: picker.close()
            }
        }

        CastorDivider { Layout.fillWidth: true }

        Repeater {
            model: picker.agentCatalog
            delegate: Rectangle {
                id: pickRow
                required property var modelData
                readonly property var vendor: Theme.vendorMeta(modelData.id)
                objectName: "btn_pick_agent_" + modelData.id
                Accessible.role: Accessible.Button
                Accessible.name: "New " + modelData.name + " Session"
                Layout.fillWidth: true
                implicitHeight: Math.round(44 * Theme.uiScale)
                radius: Theme.radiusControl
                color: pickRowMa.containsMouse ? Theme.sidebarHover : "transparent"
                border.width: 1
                border.color: pickRowMa.containsMouse ? Theme.border : "transparent"

                Behavior on color { ColorAnimation { duration: Theme.motionInstantMs } }

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: Math.round(10 * Theme.uiScale)
                    anchors.rightMargin: Math.round(10 * Theme.uiScale)
                    spacing: Math.round(10 * Theme.uiScale)

                    VectorIcon {
                        Layout.preferredWidth: Math.round(17 * Theme.uiScale)
                        Layout.preferredHeight: Math.round(17 * Theme.uiScale)
                        name: pickRow.vendor.icon
                        color: pickRow.vendor.color
                    }

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 1

                        Text {
                            Layout.fillWidth: true
                            text: pickRow.modelData.name
                            font.family: Theme.uiFont
                            font.pixelSize: Theme.fontSm
                            font.weight: Font.Medium
                            color: Theme.textPrimary
                            elide: Text.ElideRight
                            renderType: Text.NativeRendering
                        }

                        Text {
                            Layout.fillWidth: true
                            text: pickRow.modelData.subtitle
                            font.family: Theme.monoFont
                            font.pixelSize: Theme.fontXs
                            color: Theme.textMuted
                            elide: Text.ElideRight
                            renderType: Text.NativeRendering
                        }
                    }

                    VectorIcon {
                        Layout.preferredWidth: Math.round(12 * Theme.uiScale)
                        Layout.preferredHeight: Math.round(12 * Theme.uiScale)
                        name: "chevronRight"
                        color: Theme.textMuted
                    }
                }

                MouseArea {
                    id: pickRowMa
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: picker.agentSelected(pickRow.modelData.id)
                }
            }
        }

        CastorDivider { Layout.fillWidth: true; soft: true }

        // Secondary optional workspace selector (default: direct current directory, no worktree)
        CastorSectionHeader {
            toggleObjectName: "btn_picker_workspace_toggle"
            accessibleName: "Select Optional Workspace"
            Layout.fillWidth: true
            implicitHeight: Math.round(28 * Theme.uiScale)
            expanded: picker.workspaceMenuOpen
            leadingIcon: "branch"
            title: "选择工作区（可选）"
            titlePixelSize: Theme.fontXs
            titleWeight: Font.Medium
            titleColor: Theme.textSecondary
            trailingMeta: layoutStore.worktreesEnabled ? "Worktree" : "当前目录"
            leftMargin: 0
            rightMargin: 0
            innerPadding: Math.round(6 * Theme.uiScale)
            onToggled: picker.workspaceMenuOpen = !picker.workspaceMenuOpen
        }

        ColumnLayout {
            visible: picker.workspaceMenuOpen
            Layout.fillWidth: true
            Layout.leftMargin: Math.round(8 * Theme.uiScale)
            Layout.rightMargin: Math.round(4 * Theme.uiScale)
            spacing: Math.round(4 * Theme.uiScale)

            CastorTreeRow {
                objectName: "btn_ws_main_dir"
                accessibleName: "Use Current Directory"
                Layout.fillWidth: true
                leftIndent: 8
                iconName: "projects"
                label: "当前项目目录（默认）"
                active: !layoutStore.worktreesEnabled
                onClicked: layoutStore.worktreesEnabled = false
            }

            CastorTreeRow {
                objectName: "btn_ws_new_worktree"
                accessibleName: "Enable Isolated Worktree"
                Layout.fillWidth: true
                leftIndent: 8
                iconName: "branch"
                label: "新建隔离 Worktree"
                active: layoutStore.worktreesEnabled
                onClicked: layoutStore.worktreesEnabled = true
            }
        }
    }
}

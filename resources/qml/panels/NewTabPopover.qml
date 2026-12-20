import QtQuick
import QtQuick.Layouts
import Castor 1.0
import "../components"
import "../ui"

// Quick-new dropdown anchored under a TabGroup's '+' button.
// Features live search, colored quick-launch tool bar with keycap tooltips, and colored vendor agents.
CastorPopup {
    id: menu
    objectName: "new_tab_popover"
    padding: 0
    width: Math.round(332 * Theme.uiScale)
    transformOrigin: Item.TopLeft

    property string targetGroupId: ""
    property string query: ""

    readonly property var agentEntries: [
        { id: "claude", name: "Claude Code", subtitle: "Anthropic" },
        { id: "codex", name: "Codex", subtitle: "OpenAI" },
        { id: "antigravity", name: "Antigravity", subtitle: "Google" }
    ]

    readonly property var filteredAgents: {
        const q = query.trim().toLowerCase()
        if (q.length === 0) return agentEntries
        return agentEntries.filter(function(item) {
            return item.name.toLowerCase().indexOf(q) >= 0
                || item.subtitle.toLowerCase().indexOf(q) >= 0
                || item.id.toLowerCase().indexOf(q) >= 0
        })
    }

    signal openTerminalRequested(string groupId)
    signal openAgentRequested(string provider, string groupId)
    signal openGitViewRequested()
    signal openFilesViewRequested()
    signal openWorkspaceDialogRequested(string groupId)
    signal openSettingsRequested()

    function openAnchored(anchorItem, rootItem, groupId) {
        targetGroupId = groupId || ""
        query = ""
        searchBox.text = ""
        if (anchorItem && rootItem) {
            const pt = anchorItem.mapToItem(rootItem, 0, anchorItem.height + Math.round(6 * Theme.uiScale))
            const maxX = Math.max(8, rootItem.width - width - Math.round(12 * Theme.uiScale))
            x = Math.max(Math.round(8 * Theme.uiScale), Math.min(maxX, Math.round(pt.x)))
            y = Math.round(pt.y)
        }
        open()
        Qt.callLater(function() { searchBox.focusInput() })
    }

    contentItem: ColumnLayout {
        spacing: 0

        // Top live search input
        Item {
            Layout.fillWidth: true
            Layout.preferredHeight: Math.round(46 * Theme.uiScale)

            CastorTextField {
                id: searchBox
                anchors.fill: parent
                anchors.margins: Math.round(8 * Theme.uiScale)
                inputObjectName: "new_tab_search_input"
                leadingIcon: "search"
                placeholderText: "搜索标签页、工具或代理..."
                accessibleName: "Search New Tab Actions"
                onTextChanged: menu.query = text
                onAccepted: {
                    if (menu.filteredAgents.length > 0) {
                        const first = menu.filteredAgents[0]
                        menu.close()
                        menu.openAgentRequested(first.id, menu.targetGroupId)
                    }
                }
            }
        }

        CastorDivider { Layout.fillWidth: true; soft: true }

        // Colored quick-launch tool strip with keycap tooltips
        Item {
            Layout.fillWidth: true
            Layout.preferredHeight: Math.round(46 * Theme.uiScale)

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: Math.round(10 * Theme.uiScale)
                anchors.rightMargin: Math.round(10 * Theme.uiScale)
                spacing: Math.round(6 * Theme.uiScale)

                CastorIconButton {
                    objectName: "btn_quick_powershell"
                    accessibleName: "New PowerShell Terminal"
                    tooltipText: "PowerShell"
                    tooltipShortcut: "Ctrl+Shift+T"
                    iconName: "powershell"
                    preserveIconColor: true
                    active: true
                    iconSize: Math.round(19 * Theme.uiScale)
                    implicitWidth: Math.round(36 * Theme.uiScale)
                    implicitHeight: Math.round(32 * Theme.uiScale)
                    onClicked: {
                        menu.close()
                        menu.openTerminalRequested(menu.targetGroupId)
                    }
                }

                CastorIconButton {
                    objectName: "btn_quick_shell"
                    accessibleName: "New Default Shell"
                    tooltipText: "系统终端"
                    iconName: "terminal"
                    iconSize: Math.round(16 * Theme.uiScale)
                    implicitWidth: Math.round(36 * Theme.uiScale)
                    implicitHeight: Math.round(32 * Theme.uiScale)
                    onClicked: {
                        menu.close()
                        menu.openTerminalRequested(menu.targetGroupId)
                    }
                }

                CastorIconButton {
                    objectName: "btn_quick_git"
                    accessibleName: "Open Git Panel"
                    tooltipText: "源代码管理"
                    tooltipShortcut: "Ctrl+Shift+E"
                    iconName: "gitBrand"
                    preserveIconColor: true
                    iconSize: Math.round(17 * Theme.uiScale)
                    implicitWidth: Math.round(36 * Theme.uiScale)
                    implicitHeight: Math.round(32 * Theme.uiScale)
                    onClicked: {
                        menu.close()
                        menu.openGitViewRequested()
                    }
                }

                CastorIconButton {
                    objectName: "btn_quick_files"
                    accessibleName: "Open Project Files"
                    tooltipText: "浏览项目文件"
                    iconName: "projects"
                    iconSize: Math.round(16 * Theme.uiScale)
                    implicitWidth: Math.round(36 * Theme.uiScale)
                    implicitHeight: Math.round(32 * Theme.uiScale)
                    onClicked: {
                        menu.close()
                        menu.openFilesViewRequested()
                    }
                }

                CastorIconButton {
                    objectName: "btn_quick_workspace"
                    accessibleName: "Create Workspace"
                    tooltipText: "创建工作区"
                    iconName: "layers"
                    iconSize: Math.round(16 * Theme.uiScale)
                    implicitWidth: Math.round(36 * Theme.uiScale)
                    implicitHeight: Math.round(32 * Theme.uiScale)
                    onClicked: {
                        menu.close()
                        menu.openWorkspaceDialogRequested(menu.targetGroupId)
                    }
                }

                Item { Layout.fillWidth: true }

                CastorIconButton {
                    objectName: "btn_quick_prefs"
                    accessibleName: "Open Preferences"
                    tooltipText: "外观与偏好设置"
                    iconName: "settings"
                    iconSize: Math.round(15 * Theme.uiScale)
                    implicitWidth: Math.round(32 * Theme.uiScale)
                    implicitHeight: Math.round(32 * Theme.uiScale)
                    onClicked: {
                        menu.close()
                        menu.openSettingsRequested()
                    }
                }
            }
        }

        CastorDivider { Layout.fillWidth: true; soft: true }

        // Colored brand vendor agent rows
        ColumnLayout {
            Layout.fillWidth: true
            Layout.margins: Math.round(6 * Theme.uiScale)
            spacing: Math.round(2 * Theme.uiScale)

            Repeater {
                model: menu.filteredAgents
                delegate: Rectangle {
                    id: agentRow
                    required property var modelData
                    readonly property var vendor: Theme.vendorMeta(modelData.id)
                    objectName: "btn_newtab_agent_" + modelData.id
                    Accessible.role: Accessible.Button
                    Accessible.name: "Open " + modelData.name
                    Layout.fillWidth: true
                    implicitHeight: Math.round(38 * Theme.uiScale)
                    radius: Theme.radiusControl
                    color: rowMa.containsMouse ? Theme.sidebarHover : "transparent"

                    Behavior on color { ColorAnimation { duration: Theme.motionInstantMs } }

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: Math.round(10 * Theme.uiScale)
                        anchors.rightMargin: Math.round(10 * Theme.uiScale)
                        spacing: Math.round(11 * Theme.uiScale)

                        VectorIcon {
                            Layout.preferredWidth: Math.round(18 * Theme.uiScale)
                            Layout.preferredHeight: Math.round(18 * Theme.uiScale)
                            name: agentRow.vendor.icon
                            color: agentRow.vendor.color
                        }

                        Text {
                            Layout.fillWidth: true
                            text: agentRow.modelData.name
                            font.family: Theme.uiFont
                            font.pixelSize: Theme.fontSm
                            font.weight: Font.Medium
                            color: Theme.textPrimary
                            elide: Text.ElideRight
                            renderType: Text.NativeRendering
                        }

                        Text {
                            text: agentRow.modelData.subtitle
                            font.family: Theme.uiFont
                            font.pixelSize: Theme.fontXs
                            color: Theme.textMuted
                            renderType: Text.NativeRendering
                        }

                        VectorIcon {
                            Layout.preferredWidth: Math.round(12 * Theme.uiScale)
                            Layout.preferredHeight: Math.round(12 * Theme.uiScale)
                            name: "chevronRight"
                            color: Theme.textMuted
                        }
                    }

                    MouseArea {
                        id: rowMa
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            menu.close()
                            menu.openAgentRequested(agentRow.modelData.id, menu.targetGroupId)
                        }
                    }
                }
            }

            Text {
                visible: menu.filteredAgents.length === 0
                Layout.fillWidth: true
                Layout.margins: Math.round(12 * Theme.uiScale)
                horizontalAlignment: Text.AlignHCenter
                text: "没有匹配的代理"
                font.family: Theme.uiFont
                font.pixelSize: Theme.fontXs
                color: Theme.textMuted
                renderType: Text.NativeRendering
            }
        }

        CastorDivider { Layout.fillWidth: true; soft: true }

        // Bottom settings shortcut row
        Item {
            Layout.fillWidth: true
            Layout.preferredHeight: Math.round(42 * Theme.uiScale)

            Rectangle {
                objectName: "btn_newtab_agent_settings"
                Accessible.role: Accessible.Button
                Accessible.name: "Agent Settings"
                anchors.fill: parent
                anchors.margins: Math.round(4 * Theme.uiScale)
                radius: Theme.radiusControl
                color: footMa.containsMouse ? Theme.sidebarHover : "transparent"

                Behavior on color { ColorAnimation { duration: Theme.motionInstantMs } }

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: Math.round(10 * Theme.uiScale)
                    anchors.rightMargin: Math.round(10 * Theme.uiScale)
                    spacing: Math.round(10 * Theme.uiScale)

                    VectorIcon {
                        Layout.preferredWidth: Math.round(15 * Theme.uiScale)
                        Layout.preferredHeight: Math.round(15 * Theme.uiScale)
                        name: "settings"
                        color: Theme.textSecondary
                    }

                    Text {
                        Layout.fillWidth: true
                        text: "代理设置..."
                        font.family: Theme.uiFont
                        font.pixelSize: Theme.fontSm
                        color: Theme.textPrimary
                        renderType: Text.NativeRendering
                    }
                }

                MouseArea {
                    id: footMa
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {
                        menu.close()
                        menu.openSettingsRequested()
                    }
                }
            }
        }
    }
}

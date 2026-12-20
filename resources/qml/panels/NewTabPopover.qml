import QtQuick
import QtQuick.Layouts
import Castor 1.0
import "../components"
import "../ui"

// Quick-new dropdown anchored under a TabGroup's '+' button.
// Features live search, refreshable local agent catalog, and quick-launch tool bar.
CastorPopup {
    id: menu
    objectName: "new_tab_popover"
    padding: 0
    width: Math.round(332 * Theme.uiScale)
    transformOrigin: Item.TopLeft

    property string targetGroupId: ""
    property string query: ""

    readonly property bool catalogLoading: Boolean(agentBridge && agentBridge.agentCatalogLoading)

    readonly property var agentEntries: {
        const raw = (agentBridge && agentBridge.agentCatalog) ? agentBridge.agentCatalog : []
        const out = []
        for (let i = 0; i < raw.length; ++i) {
            const item = raw[i]
            if (!item || !item.id) continue
            out.push({
                id: String(item.id),
                name: String(item.name || item.id),
                subtitle: String(item.subtitle || ""),
                icon: String(item.icon || ""),
                preserveColor: Boolean(item.preserveColor)
            })
        }
        return out
    }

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

        // Top live search input + catalog refresh control
        Item {
            Layout.fillWidth: true
            Layout.preferredHeight: Math.round(46 * Theme.uiScale)

            RowLayout {
                anchors.fill: parent
                anchors.margins: Math.round(8 * Theme.uiScale)
                spacing: Math.round(6 * Theme.uiScale)

                CastorTextField {
                    id: searchBox
                    Layout.fillWidth: true
                    Layout.fillHeight: true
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

                Item {
                    Layout.preferredWidth: Math.round(30 * Theme.uiScale)
                    Layout.preferredHeight: Math.round(30 * Theme.uiScale)

                    CastorIconButton {
                        objectName: "btn_newtab_refresh"
                        anchors.fill: parent
                        accessibleName: "Refresh Discovered Agents"
                        tooltipText: "刷新本机代理"
                        iconName: "refresh"
                        iconSize: Math.round(14 * Theme.uiScale)
                        opacity: menu.catalogLoading ? 0.0 : 1.0
                        enabled: !menu.catalogLoading
                        onClicked: agentBridge.refreshAgentCatalog()
                    }

                    CastorRingSpinner {
                        anchors.centerIn: parent
                        visible: menu.catalogLoading
                        running: menu.catalogLoading
                        width: Math.round(13 * Theme.uiScale)
                        height: Math.round(13 * Theme.uiScale)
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

        // Discovered local vendor agent rows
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
                            name: agentRow.modelData.icon.length > 0 ? agentRow.modelData.icon : agentRow.vendor.icon
                            color: agentRow.modelData.preserveColor ? Theme.textPrimary : agentRow.vendor.color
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
                text: (menu.catalogLoading && menu.agentEntries.length === 0)
                      ? "正在扫描本机代理..."
                      : "没有匹配的代理"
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

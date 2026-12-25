import QtQuick
import QtQuick.Layouts
import Castor 1.0
import "../components"
import "../ui"

// Quick-new dropdown anchored under a TabGroup's '+' button.
// Displays crisp quick-action rows (new chat, new terminal, split right/down)
// followed by a searchable catalog of discovered local agents.
CastorPopup {
    id: menu
    objectName: "new_tab_popover"
    padding: 0
    width: Math.round(288 * Theme.uiScale)
    transformOrigin: Item.TopRight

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
    signal openBrowserRequested(string groupId)
    signal openAgentRequested(string provider, string groupId)
    signal splitGroupRequested(string groupId, string orientation)
    signal openGitViewRequested()
    signal openFilesViewRequested()
    signal openWorkspaceDialogRequested(string groupId)
    signal openSettingsRequested()

    function openAnchored(anchorItem, rootItem, groupId) {
        targetGroupId = groupId || ""
        query = ""
        searchBox.text = ""
        if (anchorItem && rootItem) {
            const pt = anchorItem.mapToItem(rootItem, anchorItem.width, anchorItem.height + Math.round(6 * Theme.uiScale))
            const minX = Math.round(8 * Theme.uiScale)
            const maxX = Math.max(minX, rootItem.width - width - Math.round(12 * Theme.uiScale))
            const alignedRight = pt.x - width
            x = Math.max(minX, Math.min(maxX, Math.round(alignedRight)))
            y = Math.round(pt.y)
        }
        open()
        Qt.callLater(function() { searchBox.focusInput() })
    }

    component QuickActionRow: Rectangle {
        id: actionRow
        property string itemObjectName: ""
        property string label: ""
        property string iconName: ""
        property string shortcutText: ""
        signal triggered()

        objectName: itemObjectName
        Accessible.role: Accessible.MenuItem
        Accessible.name: label
        Layout.fillWidth: true
        implicitHeight: Math.round(32 * Theme.uiScale)
        radius: Theme.radiusControl
        color: rowMouse.containsMouse ? Theme.sidebarHover : "transparent"

        Behavior on color { ColorAnimation { duration: Theme.motionInstantMs } }

        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: Math.round(10 * Theme.uiScale)
            anchors.rightMargin: Math.round(10 * Theme.uiScale)
            spacing: Math.round(9 * Theme.uiScale)

            VectorIcon {
                Layout.preferredWidth: Math.round(14 * Theme.uiScale)
                Layout.preferredHeight: Math.round(14 * Theme.uiScale)
                name: actionRow.iconName
                color: Theme.textSecondary
            }

            Text {
                Layout.fillWidth: true
                text: actionRow.label
                font.family: Theme.uiFont
                font.pixelSize: Theme.fontSm
                color: Theme.textPrimary
                elide: Text.ElideRight
                renderType: Text.NativeRendering
            }

            Text {
                visible: actionRow.shortcutText.length > 0
                text: actionRow.shortcutText
                font.family: Theme.monoFont
                font.pixelSize: Theme.fontXs
                color: Theme.textMuted
                renderType: Text.NativeRendering
            }
        }

        MouseArea {
            id: rowMouse
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: actionRow.triggered()
        }
    }

    contentItem: ColumnLayout {
        spacing: 0

        // Primary quick actions matching the finalized workbench menu
        ColumnLayout {
            Layout.fillWidth: true
            Layout.margins: Math.round(6 * Theme.uiScale)
            spacing: Math.round(2 * Theme.uiScale)

            QuickActionRow {
                itemObjectName: "btn_newtab_new_chat"
                label: "新建 Agent 对话"
                iconName: "messageSquare"
                onTriggered: {
                    menu.close()
                    menu.openAgentRequested(agentBridge.activeProvider || "codex", menu.targetGroupId)
                }
            }

            QuickActionRow {
                itemObjectName: "btn_quick_powershell"
                label: "新建终端"
                iconName: "terminal"
                shortcutText: "Ctrl+Shift+T"
                onTriggered: {
                    menu.close()
                    menu.openTerminalRequested(menu.targetGroupId)
                }
            }

            QuickActionRow {
                itemObjectName: "btn_newtab_new_browser"
                label: "新建网页"
                iconName: "globe"
                shortcutText: "Ctrl+Shift+B"
                onTriggered: {
                    menu.close()
                    menu.openBrowserRequested(menu.targetGroupId)
                }
            }

            CastorDivider {
                Layout.fillWidth: true
                Layout.topMargin: Math.round(3 * Theme.uiScale)
                Layout.bottomMargin: Math.round(3 * Theme.uiScale)
                soft: true
            }

            QuickActionRow {
                itemObjectName: "btn_newtab_split_right"
                label: "向右分屏"
                iconName: "splitV"
                shortcutText: "Ctrl+Shift+D"
                onTriggered: {
                    menu.close()
                    menu.splitGroupRequested(menu.targetGroupId, "horizontal")
                }
            }

            QuickActionRow {
                itemObjectName: "btn_newtab_split_down"
                label: "向下分屏"
                iconName: "splitH"
                shortcutText: "Alt+Shift+D"
                onTriggered: {
                    menu.close()
                    menu.splitGroupRequested(menu.targetGroupId, "vertical")
                }
            }
        }

        CastorDivider { Layout.fillWidth: true; soft: true }

        // Search input + catalog refresh button for discovered local agents
        Item {
            Layout.fillWidth: true
            Layout.preferredHeight: Math.round(44 * Theme.uiScale)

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
                    placeholderText: "搜索本机代理..."
                    accessibleName: "Search Local Agents"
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
                    Layout.preferredWidth: Math.round(28 * Theme.uiScale)
                    Layout.preferredHeight: Math.round(28 * Theme.uiScale)

                    CastorIconButton {
                        objectName: "btn_newtab_refresh"
                        anchors.fill: parent
                        accessibleName: "Refresh Discovered Agents"
                        tooltipText: "刷新本机代理"
                        iconName: "refresh"
                        iconSize: Math.round(13 * Theme.uiScale)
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

        // Discovered local vendor agent rows
        ColumnLayout {
            Layout.fillWidth: true
            Layout.leftMargin: Math.round(6 * Theme.uiScale)
            Layout.rightMargin: Math.round(6 * Theme.uiScale)
            Layout.bottomMargin: Math.round(6 * Theme.uiScale)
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
                    implicitHeight: Math.round(34 * Theme.uiScale)
                    radius: Theme.radiusControl
                    color: rowMa.containsMouse ? Theme.sidebarHover : "transparent"

                    Behavior on color { ColorAnimation { duration: Theme.motionInstantMs } }

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: Math.round(10 * Theme.uiScale)
                        anchors.rightMargin: Math.round(10 * Theme.uiScale)
                        spacing: Math.round(10 * Theme.uiScale)

                        VectorIcon {
                            Layout.preferredWidth: Math.round(16 * Theme.uiScale)
                            Layout.preferredHeight: Math.round(16 * Theme.uiScale)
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
                Layout.margins: Math.round(10 * Theme.uiScale)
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
    }
}

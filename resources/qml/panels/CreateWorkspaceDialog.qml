import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Castor 1.0
import "../components"
import "../ui"

// Create Workspace & Agent Picker dialog:
// Project selector (+ inline add folder), runtime/worktree target, optional workspace name,
// embedded AgentModelMatrix, and sliding Chat/Terminal mode toggle.
CastorPopup {
    id: dialog
    objectName: "agent_picker_popup"
    modal: true
    anchors.centerIn: Overlay.overlay
    padding: Math.round(18 * Theme.uiScale)
    width: Math.min(parent ? (parent.width - Math.round(48 * Theme.uiScale)) : 560, Math.round(548 * Theme.uiScale))

    property string selectedProjectId: ""
    property string targetGroupId: ""
    property string selectedAgentId: "claude"
    property string selectedModel: "Claude Sonnet 4.6"
    property string selectedEffort: "high"
    property string openMode: "chat" // "chat" | "terminal"
    property bool projectDropdownOpen: false
    property bool runtimeDropdownOpen: false
    property bool pickerExpanded: true

    readonly property var agentRailCatalog: [
        {
            id: "terminal",
            name: "PowerShell 终端",
            icon: "powershell",
            preserveColor: true,
            models: [
                { id: "pwsh", label: "PowerShell 7 (pwsh)" },
                { id: "default-shell", label: "系统默认 Shell" }
            ],
            efforts: []
        },
        {
            id: "claude",
            name: "Claude Code",
            icon: "claude",
            preserveColor: true,
            models: [
                { id: "claude-opus-4-6", label: "Claude Opus 4.6" },
                { id: "claude-sonnet-4-6", label: "Claude Sonnet 4.6" },
                { id: "claude-haiku-4-5", label: "Claude Haiku 4.5" }
            ],
            efforts: ["low", "medium", "high", "max"]
        },
        {
            id: "codex",
            name: "OpenAI Codex",
            icon: "openai",
            preserveColor: false,
            models: [
                { id: "gpt-5.4", label: "OpenAI / gpt-5.4" },
                { id: "gpt-5.3-codex", label: "OpenAI / gpt-5.3-codex" },
                { id: "o3", label: "OpenAI / o3" }
            ],
            efforts: ["low", "medium", "high"]
        },
        {
            id: "antigravity",
            name: "Antigravity",
            icon: "antigravity",
            preserveColor: true,
            models: [
                { id: "gemini-3-pro", label: "Google / Gemini 3 Pro" },
                { id: "gemini-3-flash", label: "Google / Gemini 3 Flash" },
                { id: "claude-sonnet-4-6-agy", label: "Anthropic / Claude Sonnet 4.6" }
            ],
            efforts: ["low", "medium", "high"]
        }
    ]

    readonly property var activeAgentEntry: {
        for (let i = 0; i < agentRailCatalog.length; ++i) {
            if (agentRailCatalog[i].id === selectedAgentId) return agentRailCatalog[i]
        }
        return agentRailCatalog[1]
    }

    readonly property var activeProjectObj: {
        const list = agentBridge.projects || []
        for (let i = 0; i < list.length; ++i) {
            if (list[i].id === selectedProjectId) return list[i]
        }
        return list.length > 0 ? list[0] : null
    }

    signal openFolderRequested()
    signal launchRequested(string projectId, string groupId, string agentId, string modelId, string openMode, string workspaceTitle)

    function openFor(projectId, groupId) {
        selectedProjectId = (projectId && projectId.length > 0) ? projectId : agentBridge.activeProjectId
        targetGroupId = groupId || ""
        projectDropdownOpen = false
        runtimeDropdownOpen = false
        pickerExpanded = true
        agentMatrix.clearSearch()
        workspaceNameField.text = ""
        open()
    }

    function selectAgent(agentId) {
        selectedAgentId = agentId
        for (let i = 0; i < agentRailCatalog.length; ++i) {
            if (agentRailCatalog[i].id === agentId) {
                const entry = agentRailCatalog[i]
                selectedModel = entry.models.length > 0 ? entry.models[0].label : entry.name
                selectedEffort = entry.efforts.length > 0 ? entry.efforts[Math.min(2, entry.efforts.length - 1)] : ""
                if (agentId === "terminal") openMode = "terminal"
                else if (openMode === "terminal") openMode = "chat"
                break
            }
        }
    }

    function submitDialog() {
        const pid = activeProjectObj ? activeProjectObj.id : selectedProjectId
        const title = workspaceNameField.text.trim()
        close()
        launchRequested(pid, targetGroupId, selectedAgentId, selectedModel, openMode, title)
    }

    contentItem: ColumnLayout {
        spacing: Math.round(12 * Theme.uiScale)

        // Header
        RowLayout {
            Layout.fillWidth: true
            spacing: Math.round(8 * Theme.uiScale)

            Text {
                Layout.fillWidth: true
                text: "创建工作区"
                font.family: Theme.uiFont
                font.pixelSize: Theme.fontLg
                font.weight: Font.DemiBold
                color: Theme.textPrimary
                renderType: Text.NativeRendering
            }

            CastorIconButton {
                objectName: "btn_close_agent_picker"
                accessibleName: "Close Create Workspace Dialog"
                tooltipText: "关闭"
                tooltipShortcut: "Esc"
                iconName: "close"
                iconSize: Math.round(13 * Theme.uiScale)
                implicitWidth: Math.round(26 * Theme.uiScale)
                implicitHeight: Math.round(26 * Theme.uiScale)
                onClicked: dialog.close()
            }
        }

        // Row 1: Project Selector + Runtime Target Selector
        RowLayout {
            Layout.fillWidth: true
            spacing: Math.round(12 * Theme.uiScale)

            ColumnLayout {
                Layout.fillWidth: true
                Layout.preferredWidth: 1
                spacing: Math.round(5 * Theme.uiScale)

                RowLayout {
                    Layout.fillWidth: true
                    spacing: Math.round(4 * Theme.uiScale)

                    Text {
                        Layout.fillWidth: true
                        text: "项目"
                        font.family: Theme.uiFont
                        font.pixelSize: Theme.fontXs
                        font.weight: Font.Medium
                        color: Theme.textSecondary
                        renderType: Text.NativeRendering
                    }

                    CastorIconButton {
                        objectName: "btn_dialog_add_folder"
                        accessibleName: "Add Local Project Folder"
                        tooltipText: "打开本地项目文件夹"
                        iconName: "folderPlus"
                        iconSize: Math.round(13 * Theme.uiScale)
                        implicitWidth: Math.round(22 * Theme.uiScale)
                        implicitHeight: Math.round(22 * Theme.uiScale)
                        onClicked: dialog.openFolderRequested()
                    }
                }

                Rectangle {
                    objectName: "btn_dialog_project_select"
                    Accessible.role: Accessible.ComboBox
                    Accessible.name: "Select Project"
                    Layout.fillWidth: true
                    implicitHeight: Math.round(34 * Theme.uiScale)
                    radius: Theme.radiusControl
                    color: projDropMa.containsMouse ? Theme.sidebarHover : Theme.inputBg
                    border.width: 1
                    border.color: dialog.projectDropdownOpen ? Theme.borderStrong : Theme.border

                    Behavior on color { ColorAnimation { duration: Theme.motionInstantMs } }

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: Math.round(10 * Theme.uiScale)
                        anchors.rightMargin: Math.round(8 * Theme.uiScale)
                        spacing: Math.round(8 * Theme.uiScale)

                        Rectangle {
                            readonly property int bSz: Math.round(18 * Theme.uiScale)
                            Layout.preferredWidth: bSz
                            Layout.preferredHeight: bSz
                            radius: Theme.radiusSm
                            color: Theme.projectBadgeBg

                            Text {
                                anchors.centerIn: parent
                                text: dialog.activeProjectObj ? (dialog.activeProjectObj.badgeLetter || "C") : "+"
                                font.family: Theme.uiFont
                                font.pixelSize: Math.max(9, Theme.fontXs - 1)
                                font.weight: Font.DemiBold
                                color: Theme.projectBadgeFg
                                renderType: Text.NativeRendering
                            }
                        }

                        Text {
                            Layout.fillWidth: true
                            text: dialog.activeProjectObj ? dialog.activeProjectObj.name : "选择项目文件夹..."
                            font.family: Theme.uiFont
                            font.pixelSize: Theme.fontSm
                            font.weight: Font.Medium
                            color: Theme.textPrimary
                            elide: Text.ElideRight
                            renderType: Text.NativeRendering
                        }

                        VectorIcon {
                            Layout.preferredWidth: Math.round(12 * Theme.uiScale)
                            Layout.preferredHeight: Math.round(12 * Theme.uiScale)
                            name: "chevronDown"
                            color: Theme.textMuted
                        }
                    }

                    MouseArea {
                        id: projDropMa
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            dialog.runtimeDropdownOpen = false
                            dialog.projectDropdownOpen = !dialog.projectDropdownOpen
                        }
                    }
                }
            }

            ColumnLayout {
                Layout.fillWidth: true
                Layout.preferredWidth: 1
                spacing: Math.round(5 * Theme.uiScale)

                Item {
                    Layout.fillWidth: true
                    Layout.preferredHeight: Math.round(22 * Theme.uiScale)

                    Text {
                        anchors.verticalCenter: parent.verticalCenter
                        text: "运行于"
                        font.family: Theme.uiFont
                        font.pixelSize: Theme.fontXs
                        font.weight: Font.Medium
                        color: Theme.textSecondary
                        renderType: Text.NativeRendering
                    }
                }

                Rectangle {
                    objectName: "btn_picker_workspace_toggle"
                    Accessible.role: Accessible.ComboBox
                    Accessible.name: "Select Runtime Workspace Mode"
                    Layout.fillWidth: true
                    implicitHeight: Math.round(34 * Theme.uiScale)
                    radius: Theme.radiusControl
                    color: rtDropMa.containsMouse ? Theme.sidebarHover : Theme.inputBg
                    border.width: 1
                    border.color: dialog.runtimeDropdownOpen ? Theme.borderStrong : Theme.border

                    Behavior on color { ColorAnimation { duration: Theme.motionInstantMs } }

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: Math.round(10 * Theme.uiScale)
                        anchors.rightMargin: Math.round(8 * Theme.uiScale)
                        spacing: Math.round(8 * Theme.uiScale)

                        VectorIcon {
                            Layout.preferredWidth: Math.round(14 * Theme.uiScale)
                            Layout.preferredHeight: Math.round(14 * Theme.uiScale)
                            name: layoutStore.worktreesEnabled ? "branch" : "monitor"
                            color: Theme.textSecondary
                        }

                        Text {
                            Layout.fillWidth: true
                            text: layoutStore.worktreesEnabled ? "本地 Worktree" : "本地 Windows"
                            font.family: Theme.uiFont
                            font.pixelSize: Theme.fontSm
                            font.weight: Font.Medium
                            color: Theme.textPrimary
                            elide: Text.ElideRight
                            renderType: Text.NativeRendering
                        }

                        VectorIcon {
                            Layout.preferredWidth: Math.round(12 * Theme.uiScale)
                            Layout.preferredHeight: Math.round(12 * Theme.uiScale)
                            name: "chevronDown"
                            color: Theme.textMuted
                        }
                    }

                    MouseArea {
                        id: rtDropMa
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            dialog.projectDropdownOpen = false
                            dialog.runtimeDropdownOpen = !dialog.runtimeDropdownOpen
                        }
                    }
                }
            }
        }

        // Inline Project dropdown drawer
        Rectangle {
            visible: dialog.projectDropdownOpen
            Layout.fillWidth: true
            implicitHeight: projMenuCol.implicitHeight + Math.round(8 * Theme.uiScale)
            radius: Theme.radiusControl
            color: Theme.centerSubtleBg
            border.width: 1
            border.color: Theme.border

            ColumnLayout {
                id: projMenuCol
                anchors.fill: parent
                anchors.margins: Math.round(4 * Theme.uiScale)
                spacing: 2

                Repeater {
                    model: agentBridge.projects
                    delegate: CastorTreeRow {
                        required property var modelData
                        objectName: "dialog_proj_opt_" + modelData.id
                        Layout.fillWidth: true
                        leftIndent: 8
                        iconName: "projects"
                        label: modelData.name
                        meta: modelData.branch || ""
                        active: dialog.activeProjectObj && dialog.activeProjectObj.id === modelData.id
                        onClicked: {
                            dialog.selectedProjectId = modelData.id
                            dialog.projectDropdownOpen = false
                        }
                    }
                }
            }
        }

        // Inline Runtime/Worktree dropdown drawer
        Rectangle {
            visible: dialog.runtimeDropdownOpen
            Layout.fillWidth: true
            implicitHeight: rtMenuCol.implicitHeight + Math.round(8 * Theme.uiScale)
            radius: Theme.radiusControl
            color: Theme.centerSubtleBg
            border.width: 1
            border.color: Theme.border

            ColumnLayout {
                id: rtMenuCol
                anchors.fill: parent
                anchors.margins: Math.round(4 * Theme.uiScale)
                spacing: 2

                CastorTreeRow {
                    objectName: "btn_ws_main_dir"
                    Layout.fillWidth: true
                    leftIndent: 8
                    iconName: "monitor"
                    label: "本地 Windows（当前项目目录）"
                    active: !layoutStore.worktreesEnabled
                    onClicked: {
                        layoutStore.worktreesEnabled = false
                        dialog.runtimeDropdownOpen = false
                    }
                }

                CastorTreeRow {
                    objectName: "btn_ws_new_worktree"
                    Layout.fillWidth: true
                    leftIndent: 8
                    iconName: "branch"
                    label: "本地 Worktree（独立隔离分支）"
                    active: layoutStore.worktreesEnabled
                    onClicked: {
                        layoutStore.worktreesEnabled = true
                        dialog.runtimeDropdownOpen = false
                    }
                }
            }
        }

        // Row 2: Optional Workspace Name
        ColumnLayout {
            Layout.fillWidth: true
            spacing: Math.round(5 * Theme.uiScale)

            RowLayout {
                Layout.fillWidth: true
                spacing: Math.round(5 * Theme.uiScale)

                Text {
                    text: "工作区名称"
                    font.family: Theme.uiFont
                    font.pixelSize: Theme.fontXs
                    font.weight: Font.Medium
                    color: Theme.textSecondary
                    renderType: Text.NativeRendering
                }

                Text {
                    text: "[可选]"
                    font.family: Theme.uiFont
                    font.pixelSize: Theme.fontXs
                    color: Theme.textMuted
                    renderType: Text.NativeRendering
                }
            }

            CastorTextField {
                id: workspaceNameField
                Layout.fillWidth: true
                inputObjectName: "workspace_name_input"
                leadingText: "Aa"
                placeholderText: "工作区名称"
                accessibleName: "Workspace Name"
                onAccepted: dialog.submitDialog()
            }
        }

        // Row 3: Agent Summary Header
        ColumnLayout {
            Layout.fillWidth: true
            spacing: Math.round(5 * Theme.uiScale)

            RowLayout {
                Layout.fillWidth: true
                spacing: Math.round(5 * Theme.uiScale)

                Text {
                    text: "代理"
                    font.family: Theme.uiFont
                    font.pixelSize: Theme.fontXs
                    font.weight: Font.Medium
                    color: Theme.textSecondary
                    renderType: Text.NativeRendering
                }

                Text {
                    text: "[可选]"
                    font.family: Theme.uiFont
                    font.pixelSize: Theme.fontXs
                    color: Theme.textMuted
                    renderType: Text.NativeRendering
                }

                Item { Layout.fillWidth: true }

                CastorIconButton {
                    objectName: "btn_toggle_agent_matrix"
                    accessibleName: "Toggle Agent Matrix"
                    tooltipText: dialog.pickerExpanded ? "收起模型列表" : "展开模型列表"
                    iconName: "slidersHorizontal"
                    iconSize: Math.round(13 * Theme.uiScale)
                    implicitWidth: Math.round(22 * Theme.uiScale)
                    implicitHeight: Math.round(22 * Theme.uiScale)
                    onClicked: dialog.pickerExpanded = !dialog.pickerExpanded
                }
            }

            Rectangle {
                objectName: "btn_dialog_agent_summary"
                Accessible.role: Accessible.Button
                Accessible.name: "Selected Agent " + dialog.activeAgentEntry.name
                Layout.fillWidth: true
                implicitHeight: Math.round(36 * Theme.uiScale)
                radius: Theme.radiusControl
                color: sumMa.containsMouse ? Theme.sidebarHover : Theme.inputBg
                border.width: 1
                border.color: dialog.pickerExpanded ? Theme.borderStrong : Theme.border

                Behavior on color { ColorAnimation { duration: Theme.motionInstantMs } }

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: Math.round(10 * Theme.uiScale)
                    anchors.rightMargin: Math.round(10 * Theme.uiScale)
                    spacing: Math.round(8 * Theme.uiScale)

                    VectorIcon {
                        Layout.preferredWidth: Math.round(16 * Theme.uiScale)
                        Layout.preferredHeight: Math.round(16 * Theme.uiScale)
                        name: dialog.activeAgentEntry.icon
                        color: dialog.activeAgentEntry.preserveColor ? Theme.textPrimary : Theme.vendorOpenAI
                    }

                    Text {
                        text: dialog.activeAgentEntry.name
                        font.family: Theme.uiFont
                        font.pixelSize: Theme.fontSm
                        font.weight: Font.DemiBold
                        color: Theme.textPrimary
                        renderType: Text.NativeRendering
                    }

                    Text {
                        Layout.fillWidth: true
                        text: "· " + dialog.selectedModel
                        font.family: Theme.monoFont
                        font.pixelSize: Theme.fontXs
                        color: Theme.textMuted
                        elide: Text.ElideRight
                        renderType: Text.NativeRendering
                    }

                    VectorIcon {
                        Layout.preferredWidth: Math.round(13 * Theme.uiScale)
                        Layout.preferredHeight: Math.round(13 * Theme.uiScale)
                        name: dialog.openMode === "terminal" ? "terminal" : "messageSquare"
                        color: Theme.textSecondary
                    }

                    VectorIcon {
                        Layout.preferredWidth: Math.round(12 * Theme.uiScale)
                        Layout.preferredHeight: Math.round(12 * Theme.uiScale)
                        name: dialog.pickerExpanded ? "chevronDown" : "chevronRight"
                        color: Theme.textMuted
                    }
                }

                MouseArea {
                    id: sumMa
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: dialog.pickerExpanded = !dialog.pickerExpanded
                }
            }
        }

        // Row 4: Reusable 3-column Agent & Model Matrix
        AgentModelMatrix {
            id: agentMatrix
            visible: dialog.pickerExpanded
            Layout.fillWidth: true
            agentCatalog: dialog.agentRailCatalog
            selectedAgentId: dialog.selectedAgentId
            selectedModel: dialog.selectedModel
            selectedEffort: dialog.selectedEffort
            onAgentChosen: function(agentId) { dialog.selectAgent(agentId) }
            onModelChosen: function(agentId, modelLabel) {
                if (agentId !== dialog.selectedAgentId) dialog.selectAgent(agentId)
                dialog.selectedModel = modelLabel
            }
            onEffortChosen: function(effort) { dialog.selectedEffort = effort }
        }

        // Bottom Bar: Open in [Chat | Terminal] sliding segmented toggle + Confirm action
        RowLayout {
            Layout.fillWidth: true
            spacing: Math.round(10 * Theme.uiScale)

            Text {
                text: "Open in"
                font.family: Theme.uiFont
                font.pixelSize: Theme.fontXs
                font.weight: Font.Medium
                color: Theme.textSecondary
                renderType: Text.NativeRendering
            }

            CastorSegmentedControl {
                objectName: "seg_open_mode"
                currentId: dialog.openMode
                options: [
                    { id: "chat", label: "Chat", icon: "messageSquare" },
                    { id: "terminal", label: "Terminal", icon: "terminal" }
                ]
                onSelected: function(optionId) { dialog.openMode = optionId }
            }

            Item { Layout.fillWidth: true }

            CastorButton {
                objectName: "btn_dialog_cancel"
                text: "取消"
                variant: "ghost"
                onClicked: dialog.close()
            }

            CastorButton {
                objectName: "btn_dialog_confirm"
                text: "创建"
                variant: "accent"
                onClicked: dialog.submitDialog()
            }
        }
    }
}

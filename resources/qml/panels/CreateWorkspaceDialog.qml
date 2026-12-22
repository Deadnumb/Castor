import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Castor 1.0
import "../components"
import "../ui"

// Dual-mode launcher dialog with an always-expanded AgentModelMatrix:
//   "workspace" — create a named workspace in any project, optionally pre-loaded with an
//                 agent chat or terminal tab ("blank" keeps it as a pure-layout workspace)
//   "session"   — start a new agent session bound to a specific project and workspace
CastorPopup {
    id: dialog
    objectName: "agent_picker_popup"
    modal: true
    anchors.centerIn: Overlay.overlay
    padding: Math.round(18 * Theme.uiScale)
    width: Math.min(parent ? (parent.width - Math.round(48 * Theme.uiScale)) : 560, Math.round(556 * Theme.uiScale))
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

    property string dialogMode: "workspace" // "workspace" | "session"
    property string selectedProjectId: ""
    property string targetGroupId: ""
    property string selectedAgentId: ""
    property string selectedModelId: ""
    property string selectedModel: ""
    property string selectedEffort: ""
    property string openMode: "chat" // "chat" | "terminal" | "blank"
    property bool projectDropdownOpen: false
    property bool _awaitingNewFolder: false
    property bool _userPickedAgent: false

    readonly property var terminalCatalogEntry: ({
        id: "terminal",
        name: "PowerShell 终端",
        subtitle: "本地 Shell",
        icon: "powershell",
        preserveColor: true,
        models: [
            { id: "pwsh", label: "PowerShell 7 (pwsh)", efforts: [], defaultEffort: "" },
            { id: "default-shell", label: "系统默认 Shell", efforts: [], defaultEffort: "" }
        ],
        efforts: []
    })

    readonly property var effectiveCatalog: {
        const raw = (agentBridge && agentBridge.agentCatalog) ? agentBridge.agentCatalog : []
        const out = []
        for (let i = 0; i < raw.length; ++i) {
            const item = raw[i]
            if (!item || !item.id) continue
            out.push({
                id: String(item.id), name: String(item.name || item.id),
                subtitle: String(item.subtitle || ""), icon: String(item.icon || Theme.vendorMeta(item.id).icon),
                preserveColor: Boolean(item.preserveColor), defaultModel: String(item.defaultModel || ""),
                defaultEffort: String(item.defaultEffort || ""), models: item.models || [], efforts: item.efforts || []
            })
        }
        out.push(terminalCatalogEntry)
        return out
    }

    readonly property var activeAgentEntry: {
        for (let i = 0; i < effectiveCatalog.length; ++i)
            if (effectiveCatalog[i].id === selectedAgentId) return effectiveCatalog[i]
        return effectiveCatalog.length > 0 ? effectiveCatalog[0] : terminalCatalogEntry
    }

    readonly property var activeProjectObj: {
        const list = agentBridge.projects || []
        for (let i = 0; i < list.length; ++i)
            if (list[i].id === selectedProjectId) return list[i]
        return list.length > 0 ? list[0] : null
    }

    // Active workspace badge shown in session mode so the launch target is always explicit.
    readonly property var activeWorkspaceObj: {
        const list = agentBridge.activeProjectWorkspaces || []
        const id = agentBridge.activeWorkspaceId || ""
        for (let i = 0; i < list.length; ++i) {
            if (list[i] && list[i].id === id) return list[i]
        }
        return null
    }

    readonly property bool blankMode: dialogMode === "workspace" && openMode === "blank"
    readonly property string trimmedWorkspaceName: workspaceNameField.text.trim()

    signal openFolderRequested()
    signal createWorkspaceRequested(string projectId, string workspaceName, string groupId, string agentId, string modelId, string modelLabel, string effort, string openMode)
    signal launchRequested(string projectId, string groupId, string agentId, string modelId, string modelLabel, string effort, string openMode, string sessionTitle)

    function applyEntrySelection(entry, preferredModel, preferredEffort) {
        if (!entry) return
        selectedAgentId = entry.id
        const models = entry.models || []
        let chosen = null
        const targetModel = preferredModel || entry.defaultModel || ""
        for (let i = 0; targetModel.length > 0 && i < models.length; ++i) {
            if (models[i] && (models[i].id === targetModel || models[i].label === targetModel)) { chosen = models[i]; break }
        }
        if (!chosen && models.length > 0) chosen = models[0]
        selectedModelId = chosen ? String(chosen.id || "") : ""
        selectedModel = chosen ? String(chosen.label || chosen.id || entry.name) : entry.name
        const efforts = (chosen && chosen.efforts && chosen.efforts.length > 0) ? chosen.efforts : (entry.efforts || [])
        if (preferredEffort && efforts.indexOf(preferredEffort) >= 0) selectedEffort = preferredEffort
        else if (chosen && chosen.defaultEffort && efforts.indexOf(chosen.defaultEffort) >= 0) selectedEffort = String(chosen.defaultEffort)
        else if (entry.defaultEffort && efforts.indexOf(entry.defaultEffort) >= 0) selectedEffort = String(entry.defaultEffort)
        else selectedEffort = efforts.length > 0 ? String(efforts[Math.min(2, efforts.length - 1)]) : ""
    }

    function syncDefaultSelection(preferActive) {
        const cat = effectiveCatalog
        if (cat.length === 0) return
        if (preferActive && agentBridge.activeProvider && agentBridge.activeProvider.length > 0) {
            for (let i = 0; i < cat.length; ++i) {
                if (cat[i].id === agentBridge.activeProvider) {
                    applyEntrySelection(cat[i], agentBridge.activeModel || "", agentBridge.activeEffort || "")
                    return
                }
            }
        }
        for (let i = 0; i < cat.length; ++i) {
            if (cat[i].id !== "terminal" && (cat[i].models || []).length > 0) { applyEntrySelection(cat[i], "", ""); return }
        }
        applyEntrySelection(cat[0], "", "")
    }

    function selectAgent(agentId) {
        _userPickedAgent = true
        for (let i = 0; i < effectiveCatalog.length; ++i) {
            if (effectiveCatalog[i].id === agentId) {
                applyEntrySelection(effectiveCatalog[i], "", "")
                if (agentId === "terminal") openMode = "terminal"
                else if (openMode !== "chat") openMode = "chat"
                return
            }
        }
    }

    function _resetCommonState(groupId) {
        targetGroupId = groupId || ""
        projectDropdownOpen = false
        _awaitingNewFolder = false
        _userPickedAgent = false
        agentMatrix.clearSearch()
        workspaceNameField.text = ""
        syncDefaultSelection(true)
        openMode = (selectedAgentId === "terminal") ? "terminal" : "chat"
    }

    function openForWorkspace(groupId, projectId) {
        dialogMode = "workspace"
        selectedProjectId = (projectId && projectId.length > 0)
            ? projectId
            : (agentBridge.activeProjectId || (activeProjectObj ? activeProjectObj.id : ""))
        _resetCommonState(groupId)
        open()
        Qt.callLater(function() { workspaceNameField.focusInput() })
    }

    function openForProjectSession(projectId, groupId) {
        dialogMode = "session"
        selectedProjectId = (projectId && projectId.length > 0) ? projectId : agentBridge.activeProjectId
        _resetCommonState(groupId)
        open()
    }

    function openFor(projectId, groupId) {
        if (projectId && projectId.length > 0) openForProjectSession(projectId, groupId)
        else openForWorkspace(groupId, "")
    }

    function _adoptNewActiveProject() {
        if (!_awaitingNewFolder || !agentBridge.activeProjectId || agentBridge.activeProjectId.length === 0) return
        selectedProjectId = agentBridge.activeProjectId
        _awaitingNewFolder = false
    }

    function submitDialog() {
        const pid = activeProjectObj ? activeProjectObj.id : selectedProjectId
        if (dialogMode === "workspace") {
            const wsName = workspaceNameField.text.trim()
            if (wsName.length === 0) return
            close()
            createWorkspaceRequested(pid, wsName, targetGroupId, selectedAgentId, selectedModelId, selectedModel, selectedEffort, openMode)
            return
        }
        close()
        launchRequested(pid, targetGroupId, selectedAgentId, selectedModelId, selectedModel, selectedEffort, openMode, "")
    }

    Connections {
        target: agentBridge
        ignoreUnknownSignals: true
        function onAgentCatalogChanged() {
            if (!dialog.visible) return
            const found = dialog.effectiveCatalog.some(function(e) { return e.id === dialog.selectedAgentId })
            const fallbackTerminal = (!dialog._userPickedAgent && dialog.selectedAgentId === "terminal")
            if (!found || dialog.selectedModelId.length === 0 || fallbackTerminal) {
                dialog.syncDefaultSelection(true)
                if (fallbackTerminal && dialog.selectedAgentId !== "terminal") dialog.openMode = "chat"
            }
        }
        function onActiveProjectIdChanged() { dialog._adoptNewActiveProject() }
        function onProjectsChanged() { dialog._adoptNewActiveProject() }
    }

    contentItem: ColumnLayout {
        spacing: Math.round(12 * Theme.uiScale)

        // Header
        RowLayout {
            Layout.fillWidth: true
            spacing: Math.round(8 * Theme.uiScale)

            Text {
                text: dialog.dialogMode === "session" ? "新建会话" : "创建工作区"
                font.family: Theme.uiFont
                font.pixelSize: Theme.fontLg
                font.weight: Font.DemiBold
                color: Theme.textPrimary
                renderType: Text.NativeRendering
            }

            Rectangle {
                visible: dialog.dialogMode === "session" && dialog.activeProjectObj !== null
                objectName: "session_bound_project_badge"
                implicitHeight: Math.round(22 * Theme.uiScale)
                implicitWidth: boundBadgeRow.implicitWidth + Math.round(12 * Theme.uiScale)
                radius: Theme.radiusSm
                color: Theme.centerSubtleBg
                border.width: 1
                border.color: Theme.border

                RowLayout {
                    id: boundBadgeRow
                    anchors.centerIn: parent
                    spacing: Math.round(5 * Theme.uiScale)
                    VectorIcon { Layout.preferredWidth: Math.round(11 * Theme.uiScale); Layout.preferredHeight: Math.round(11 * Theme.uiScale); name: "projects"; color: Theme.textMuted }
                    Text { text: dialog.activeProjectObj ? dialog.activeProjectObj.name : ""; font.family: Theme.uiFont; font.pixelSize: Theme.fontXs; font.weight: Font.Medium; color: Theme.textSecondary; renderType: Text.NativeRendering }
                }
            }

            Item { Layout.fillWidth: true }

            CastorIconButton {
                objectName: "btn_close_agent_picker"
                accessibleName: "Close Dialog"
                tooltipText: "关闭"
                tooltipShortcut: "Esc"
                iconName: "close"
                iconSize: Math.round(13 * Theme.uiScale)
                implicitWidth: Math.round(26 * Theme.uiScale)
                implicitHeight: Math.round(26 * Theme.uiScale)
                onClicked: dialog.close()
            }
        }

        // Workspace mode: Project selector + folder picker + workspace name
        ColumnLayout {
            visible: dialog.dialogMode === "workspace"
            Layout.fillWidth: true
            spacing: Math.round(10 * Theme.uiScale)

            ColumnLayout {
                Layout.fillWidth: true
                spacing: Math.round(5 * Theme.uiScale)

                Text { text: "项目"; font.family: Theme.uiFont; font.pixelSize: Theme.fontXs; font.weight: Font.Medium; color: Theme.textSecondary; renderType: Text.NativeRendering }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: Math.round(8 * Theme.uiScale)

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
                                Layout.preferredWidth: bSz; Layout.preferredHeight: bSz
                                radius: Theme.radiusSm; color: Theme.projectBadgeBg
                                Text { anchors.centerIn: parent; text: dialog.activeProjectObj ? (dialog.activeProjectObj.badgeLetter || "C") : "+"; font.family: Theme.uiFont; font.pixelSize: Math.max(9, Theme.fontXs - 1); font.weight: Font.DemiBold; color: Theme.projectBadgeFg; renderType: Text.NativeRendering }
                            }
                            Text { Layout.fillWidth: true; text: dialog.activeProjectObj ? dialog.activeProjectObj.name : "选择项目文件夹..."; font.family: Theme.uiFont; font.pixelSize: Theme.fontSm; font.weight: Font.Medium; color: Theme.textPrimary; elide: Text.ElideRight; renderType: Text.NativeRendering }
                            VectorIcon { Layout.preferredWidth: Math.round(12 * Theme.uiScale); Layout.preferredHeight: Math.round(12 * Theme.uiScale); name: "chevronDown"; color: Theme.textMuted }
                        }

                        MouseArea {
                            id: projDropMa; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor
                            onClicked: dialog.projectDropdownOpen = !dialog.projectDropdownOpen
                        }
                    }

                    CastorButton {
                        objectName: "btn_dialog_add_folder"
                        accessibleName: "Choose Local Project Folder"
                        tooltipText: "选择本地项目文件夹"
                        text: "选择文件夹"
                        iconName: "folderPlus"
                        variant: "surface"
                        implicitHeight: Math.round(34 * Theme.uiScale)
                        onClicked: { dialog.projectDropdownOpen = false; dialog._awaitingNewFolder = true; dialog.openFolderRequested() }
                    }
                }

                Rectangle {
                    visible: dialog.projectDropdownOpen
                    Layout.fillWidth: true
                    implicitHeight: Math.min(Math.round(180 * Theme.uiScale), projMenuCol.implicitHeight + Math.round(8 * Theme.uiScale))
                    radius: Theme.radiusControl; color: Theme.centerSubtleBg; border.width: 1; border.color: Theme.border; clip: true

                    Flickable {
                        anchors.fill: parent; anchors.margins: Math.round(4 * Theme.uiScale)
                        contentWidth: width; contentHeight: projMenuCol.implicitHeight; boundsBehavior: Flickable.StopAtBounds
                        ScrollBar.vertical: CastorScrollBar {}

                        ColumnLayout {
                            id: projMenuCol; width: parent.width; spacing: 2
                            Repeater {
                                model: agentBridge.projects
                                delegate: CastorTreeRow {
                                    required property var modelData
                                    objectName: "dialog_proj_opt_" + modelData.id
                                    Layout.fillWidth: true; leftIndent: 8; iconName: "projects"
                                    label: modelData.name; meta: modelData.branch || ""
                                    active: dialog.activeProjectObj && dialog.activeProjectObj.id === modelData.id
                                    onClicked: {
                                        dialog.selectedProjectId = modelData.id
                                        dialog.projectDropdownOpen = false
                                    }
                                }
                            }
                        }
                    }
                }
            }

            ColumnLayout {
                Layout.fillWidth: true; spacing: Math.round(5 * Theme.uiScale)
                Text { text: "工作区名称"; font.family: Theme.uiFont; font.pixelSize: Theme.fontXs; font.weight: Font.Medium; color: Theme.textSecondary; renderType: Text.NativeRendering }
                CastorTextField {
                    id: workspaceNameField; Layout.fillWidth: true
                    inputObjectName: "workspace_name_input"; leadingText: "Aa"
                    placeholderText: "工作区名称"; accessibleName: "Workspace Name"
                    onAccepted: dialog.submitDialog()
                }
            }
        }

        // Session mode: the active workspace owns every session started here.
        ColumnLayout {
            visible: dialog.dialogMode === "session"
            Layout.fillWidth: true
            spacing: Math.round(5 * Theme.uiScale)

            Text { text: "工作区"; font.family: Theme.uiFont; font.pixelSize: Theme.fontXs; font.weight: Font.Medium; color: Theme.textSecondary; renderType: Text.NativeRendering }

            Rectangle {
                objectName: "session_bound_workspace_badge"
                Layout.fillWidth: true
                implicitHeight: Math.round(34 * Theme.uiScale)
                radius: Theme.radiusControl
                color: Theme.inputBg
                border.width: 1
                border.color: Theme.border

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: Math.round(10 * Theme.uiScale)
                    anchors.rightMargin: Math.round(10 * Theme.uiScale)
                    spacing: Math.round(8 * Theme.uiScale)

                    VectorIcon {
                        Layout.preferredWidth: Math.round(14 * Theme.uiScale)
                        Layout.preferredHeight: Math.round(14 * Theme.uiScale)
                        name: dialog.activeWorkspaceObj ? (dialog.activeWorkspaceObj.iconName || "layers") : "layers"
                        color: Theme.textSecondary
                    }

                    Text {
                        Layout.fillWidth: true
                        text: dialog.activeWorkspaceObj ? dialog.activeWorkspaceObj.name : "默认工作区"
                        font.family: Theme.uiFont
                        font.pixelSize: Theme.fontSm
                        font.weight: Font.Medium
                        color: Theme.textPrimary
                        elide: Text.ElideRight
                        renderType: Text.NativeRendering
                    }

                    Rectangle {
                        visible: !dialog.activeWorkspaceObj
                        readonly property int pillH: Math.round(18 * Theme.uiScale)
                        Layout.preferredHeight: pillH
                        Layout.preferredWidth: defaultPillText.implicitWidth + Math.round(10 * Theme.uiScale)
                        radius: pillH / 2
                        color: Theme.sidebarActiveBg

                        Text {
                            id: defaultPillText
                            anchors.centerIn: parent
                            text: "默认"
                            font.family: Theme.uiFont
                            font.pixelSize: Math.max(10, Theme.fontXs - 1)
                            font.weight: Font.Medium
                            color: Theme.textSecondary
                            renderType: Text.NativeRendering
                        }
                    }
                }
            }
        }

        // Agent Summary Header (read-only; model matrix stays permanently expanded)
        ColumnLayout {
            Layout.fillWidth: true; spacing: Math.round(5 * Theme.uiScale)
            opacity: dialog.blankMode ? 0.45 : 1.0

            Text { text: "代理"; font.family: Theme.uiFont; font.pixelSize: Theme.fontXs; font.weight: Font.Medium; color: Theme.textSecondary; renderType: Text.NativeRendering }

            Rectangle {
                objectName: "btn_dialog_agent_summary"
                Accessible.role: Accessible.StaticText
                Accessible.name: "Selected Agent " + dialog.activeAgentEntry.name
                Layout.fillWidth: true; implicitHeight: Math.round(36 * Theme.uiScale)
                radius: Theme.radiusControl; color: Theme.inputBg
                border.width: 1; border.color: Theme.border

                RowLayout {
                    anchors.fill: parent; anchors.leftMargin: Math.round(10 * Theme.uiScale); anchors.rightMargin: Math.round(10 * Theme.uiScale); spacing: Math.round(8 * Theme.uiScale)
                    VectorIcon { Layout.preferredWidth: Math.round(16 * Theme.uiScale); Layout.preferredHeight: Math.round(16 * Theme.uiScale); name: dialog.activeAgentEntry.icon; color: dialog.activeAgentEntry.preserveColor ? Theme.textPrimary : Theme.vendorMeta(dialog.activeAgentEntry.id).color }
                    Text { text: dialog.activeAgentEntry.name; font.family: Theme.uiFont; font.pixelSize: Theme.fontSm; font.weight: Font.DemiBold; color: Theme.textPrimary; renderType: Text.NativeRendering }
                    Text { Layout.fillWidth: true; text: dialog.selectedModel.length > 0 ? ("· " + dialog.selectedModel) : ""; font.family: Theme.monoFont; font.pixelSize: Theme.fontXs; color: Theme.textMuted; elide: Text.ElideRight; renderType: Text.NativeRendering }
                    VectorIcon { Layout.preferredWidth: Math.round(13 * Theme.uiScale); Layout.preferredHeight: Math.round(13 * Theme.uiScale); name: dialog.openMode === "terminal" ? "terminal" : "messageSquare"; color: Theme.textSecondary }
                }
            }
        }

        // Permanently expanded 3-column Agent & Model Matrix (constant height)
        AgentModelMatrix {
            id: agentMatrix
            Layout.fillWidth: true
            opacity: dialog.blankMode ? 0.45 : 1.0
            enabled: !dialog.blankMode
            agentCatalog: dialog.effectiveCatalog
            selectedAgentId: dialog.selectedAgentId
            selectedModel: dialog.selectedModelId.length > 0 ? dialog.selectedModelId : dialog.selectedModel
            selectedEffort: dialog.selectedEffort
            onAgentChosen: function(agentId) { dialog.selectAgent(agentId) }
            onModelChosen: function(agentId, modelId, modelLabel, defaultEffort) {
                if (agentId !== dialog.selectedAgentId) dialog.selectAgent(agentId)
                dialog.selectedModelId = modelId
                dialog.selectedModel = modelLabel
                if (defaultEffort && defaultEffort.length > 0) dialog.selectedEffort = defaultEffort
            }
            onEffortChosen: function(effort) { dialog.selectedEffort = effort }
        }

        // Bottom Bar: Open in [Chat | Terminal] toggle + Cancel/Confirm
        RowLayout {
            Layout.fillWidth: true; spacing: Math.round(10 * Theme.uiScale)
            Text { text: "Open in"; font.family: Theme.uiFont; font.pixelSize: Theme.fontXs; font.weight: Font.Medium; color: Theme.textSecondary; renderType: Text.NativeRendering }
            CastorSegmentedControl {
                objectName: "seg_open_mode"; currentId: dialog.openMode
                options: dialog.dialogMode === "workspace"
                    ? [ { id: "chat", label: "Chat", icon: "messageSquare" }, { id: "terminal", label: "Terminal", icon: "terminal" }, { id: "blank", label: "空白工作区", icon: "plus" } ]
                    : [ { id: "chat", label: "Chat", icon: "messageSquare" }, { id: "terminal", label: "Terminal", icon: "terminal" } ]
                onSelected: function(optionId) { dialog.openMode = optionId }
            }
            Item { Layout.fillWidth: true }
            CastorButton { objectName: "btn_dialog_cancel"; text: "取消"; variant: "ghost"; onClicked: dialog.close() }
            CastorButton {
                objectName: "btn_dialog_confirm"
                text: dialog.dialogMode === "session" ? "启动" : "创建"
                variant: "accent"
                enabled: dialog.dialogMode === "session" || dialog.trimmedWorkspaceName.length > 0
                opacity: enabled ? 1.0 : 0.45
                onClicked: dialog.submitDialog()
            }
        }
    }
}

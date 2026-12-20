import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Castor 1.0
import "../components"
import "../ui"

// Dual-mode launcher dialog:
//   "workspace" — create a workspace across any local project (+ folder picker)
//   "session"   — start a new session bound to a specific project (+ local Worktree autocomplete)
CastorPopup {
    id: dialog
    objectName: "agent_picker_popup"
    modal: true
    anchors.centerIn: Overlay.overlay
    padding: Math.round(18 * Theme.uiScale)
    width: Math.min(parent ? (parent.width - Math.round(48 * Theme.uiScale)) : 560, Math.round(556 * Theme.uiScale))

    property string dialogMode: "workspace" // "workspace" | "session"
    property string selectedProjectId: ""
    property string targetGroupId: ""
    property string selectedAgentId: ""
    property string selectedModelId: ""
    property string selectedModel: ""
    property string selectedEffort: ""
    property string openMode: "chat" // "chat" | "terminal"
    property bool projectDropdownOpen: false
    property bool pickerExpanded: true
    property bool _awaitingNewFolder: false
    property bool _userPickedAgent: false
    property var projectWorktreeList: []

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

    readonly property string trimmedWorktree: worktreeInput.text.trim()

    readonly property var nonMainWorktrees: {
        const out = []
        const list = projectWorktreeList || []
        for (let i = 0; i < list.length; ++i)
            if (list[i] && list[i].name && !list[i].isMain) out.push(list[i])
        return out
    }

    readonly property var quickWorktreeChips: nonMainWorktrees.slice(0, 4)

    function worktreeCandidates(entry) {
        const out = []
        if (!entry) return out
        const keys = [entry.name, entry.branch, entry.dirName]
        for (let i = 0; i < keys.length; ++i) {
            const s = keys[i] ? String(keys[i]).trim() : ""
            if (s.length > 0 && out.indexOf(s) < 0) out.push(s)
        }
        return out
    }

    readonly property var exactWorktree: {
        if (trimmedWorktree.length === 0) return null
        const q = trimmedWorktree.toLowerCase()
        const list = projectWorktreeList || []
        for (let i = 0; i < list.length; ++i) {
            const cands = worktreeCandidates(list[i])
            for (let j = 0; j < cands.length; ++j)
                if (cands[j].toLowerCase() === q) return list[i]
        }
        return null
    }

    readonly property var matchedWorktree: {
        if (trimmedWorktree.length === 0) return null
        if (exactWorktree) return exactWorktree
        const q = trimmedWorktree.toLowerCase()
        for (let i = 0; i < nonMainWorktrees.length; ++i) {
            const cands = worktreeCandidates(nonMainWorktrees[i])
            for (let j = 0; j < cands.length; ++j)
                if (cands[j].toLowerCase().indexOf(q) === 0) return nonMainWorktrees[i]
        }
        const list = projectWorktreeList || []
        for (let i = 0; i < list.length; ++i) {
            const cands = worktreeCandidates(list[i])
            for (let j = 0; j < cands.length; ++j)
                if (cands[j].toLowerCase().indexOf(q) === 0) return list[i]
        }
        return null
    }

    readonly property string matchedWorktreeCompletion: {
        if (!matchedWorktree) return ""
        const q = trimmedWorktree.toLowerCase()
        const cands = worktreeCandidates(matchedWorktree)
        for (let i = 0; i < cands.length; ++i)
            if (cands[i].toLowerCase().indexOf(q) === 0) return cands[i]
        return matchedWorktree.name ? String(matchedWorktree.name) : ""
    }

    readonly property string ghostWorktreeSuffix: {
        if (!matchedWorktree || exactWorktree || worktreeInput.text.length === 0) return ""
        if (worktreeInput.cursorPosition !== worktreeInput.text.length || worktreeInput.contentWidth > worktreeInput.width) return ""
        const candidate = matchedWorktreeCompletion
        if (candidate.toLowerCase().indexOf(worktreeInput.text.toLowerCase()) !== 0) return ""
        return candidate.slice(worktreeInput.text.length)
    }

    readonly property color worktreeStateColor: exactWorktree
        ? Theme.statusGreen
        : (trimmedWorktree.length > 0 && !matchedWorktree ? Theme.calloutWarningAccent : Theme.textMuted)

    readonly property var worktreeDropdownItems: {
        const out = []
        const q = trimmedWorktree.toLowerCase()
        const list = nonMainWorktrees || []
        const prefixHits = []
        const subHits = []
        for (let i = 0; i < list.length; ++i) {
            const wt = list[i]
            if (!wt || !wt.name) continue
            const nameStr = String(wt.name)
            const dirStr = wt.dirName ? String(wt.dirName) : ""
            const branchStr = wt.branch ? String(wt.branch) : ""
            const cands = worktreeCandidates(wt)
            if (q.length === 0) {
                prefixHits.push(wt)
            } else {
                let isPrefix = false
                let isSub = false
                for (let j = 0; j < cands.length; ++j) {
                    const idx = cands[j].toLowerCase().indexOf(q)
                    if (idx === 0) { isPrefix = true; break }
                    if (idx > 0) isSub = true
                }
                if (isPrefix) prefixHits.push(wt)
                else if (isSub) subHits.push(wt)
            }
        }
        const ordered = prefixHits.concat(subHits)
        for (let k = 0; k < ordered.length; ++k) {
            const item = ordered[k]
            const nameStr = String(item.name)
            const sub = (item.dirName && String(item.dirName) !== nameStr)
                        ? String(item.dirName)
                        : (item.branch && String(item.branch) !== nameStr ? String(item.branch) : "本地分支")
            out.push({
                id: "wt_" + nameStr,
                label: nameStr,
                subtitle: sub,
                icon: "branch",
                iconColor: Theme.statusGreen,
                badge: "复用",
                badgeTone: "success",
                isAction: false,
                payload: { name: nameStr, createNew: false }
            })
        }
        if (trimmedWorktree.length > 0 && !exactWorktree) {
            out.push({
                id: "wt_create_new",
                label: "新建 Worktree: " + trimmedWorktree,
                subtitle: "基于当前分支创建独立目录",
                icon: "plus",
                iconColor: Theme.calloutWarningAccent,
                badge: "新建",
                badgeTone: "warning",
                isAction: true,
                payload: { name: trimmedWorktree, createNew: true }
            })
        }
        return out
    }

    function openWorktreeMenu() {
        if (!dialog.opened || dialog.dialogMode !== "session") return
        if (worktreeDropdownItems.length === 0) {
            worktreeMenu.close()
            return
        }
        worktreeMenu.openAnchored(worktreeBox, false)
    }

    function applyWorktreeChoice(item) {
        if (!item || !item.payload || !item.payload.name) return
        worktreeInput.text = String(item.payload.name)
        worktreeInput.cursorPosition = worktreeInput.text.length
        worktreeMenu.close()
        worktreeInput.forceActiveFocus()
    }

    onClosed: worktreeMenu.close()

    signal openFolderRequested()
    signal launchRequested(string projectId, string groupId, string agentId, string modelId, string modelLabel, string effort, string openMode, string workspaceTitle, string worktreeName)

    function reloadProjectWorktrees() {
        const pid = activeProjectObj ? activeProjectObj.id : selectedProjectId
        projectWorktreeList = (pid && pid.length > 0) ? (agentBridge.projectWorktrees(pid) || []) : []
    }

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
                else if (openMode === "terminal") openMode = "chat"
                return
            }
        }
    }

    function _resetCommonState(groupId) {
        targetGroupId = groupId || ""
        projectDropdownOpen = false
        pickerExpanded = true
        _awaitingNewFolder = false
        _userPickedAgent = false
        agentMatrix.clearSearch()
        workspaceNameField.text = ""
        worktreeInput.text = ""
        syncDefaultSelection(true)
        openMode = (selectedAgentId === "terminal") ? "terminal" : "chat"
    }

    function openForWorkspace(groupId) {
        dialogMode = "workspace"
        selectedProjectId = agentBridge.activeProjectId || (activeProjectObj ? activeProjectObj.id : "")
        _resetCommonState(groupId)
        open()
    }

    function openForProjectSession(projectId, groupId) {
        dialogMode = "session"
        selectedProjectId = (projectId && projectId.length > 0) ? projectId : agentBridge.activeProjectId
        _resetCommonState(groupId)
        reloadProjectWorktrees()
        open()
        Qt.callLater(function() { worktreeInput.forceActiveFocus() })
    }

    function openFor(projectId, groupId) {
        if (projectId && projectId.length > 0) openForProjectSession(projectId, groupId)
        else openForWorkspace(groupId)
    }

    function _adoptNewActiveProject() {
        if (!_awaitingNewFolder || !agentBridge.activeProjectId || agentBridge.activeProjectId.length === 0) return
        selectedProjectId = agentBridge.activeProjectId
        reloadProjectWorktrees()
        _awaitingNewFolder = false
    }

    function submitDialog() {
        const pid = activeProjectObj ? activeProjectObj.id : selectedProjectId
        const title = workspaceNameField.text.trim()
        const wtName = (dialogMode === "session") ? worktreeInput.text.trim() : ""
        close()
        launchRequested(pid, targetGroupId, selectedAgentId, selectedModelId, selectedModel, selectedEffort, openMode, title, wtName)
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

        // Workspace mode: Project selector + folder picker + optional name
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
                                    onClicked: { dialog.selectedProjectId = modelData.id; dialog.projectDropdownOpen = false }
                                }
                            }
                        }
                    }
                }
            }

            ColumnLayout {
                Layout.fillWidth: true; spacing: Math.round(5 * Theme.uiScale)
                RowLayout {
                    Layout.fillWidth: true; spacing: Math.round(5 * Theme.uiScale)
                    Text { text: "工作区名称"; font.family: Theme.uiFont; font.pixelSize: Theme.fontXs; font.weight: Font.Medium; color: Theme.textSecondary; renderType: Text.NativeRendering }
                    Text { text: "[可选]"; font.family: Theme.uiFont; font.pixelSize: Theme.fontXs; color: Theme.textMuted; renderType: Text.NativeRendering }
                }
                CastorTextField {
                    id: workspaceNameField; Layout.fillWidth: true
                    inputObjectName: "workspace_name_input"; leadingText: "Aa"
                    placeholderText: "留空自动命名"; accessibleName: "Workspace Name"
                    onAccepted: dialog.submitDialog()
                }
            }
        }

        // Session mode: Optional local Worktree input with Tab prefix autocomplete & reuse/create indicator
        ColumnLayout {
            visible: dialog.dialogMode === "session"
            Layout.fillWidth: true
            spacing: Math.round(6 * Theme.uiScale)

            RowLayout {
                Layout.fillWidth: true; spacing: Math.round(5 * Theme.uiScale)
                Text { text: "本地 Worktree"; font.family: Theme.uiFont; font.pixelSize: Theme.fontXs; font.weight: Font.Medium; color: Theme.textSecondary; renderType: Text.NativeRendering }
                Text { text: "[可选]"; font.family: Theme.uiFont; font.pixelSize: Theme.fontXs; color: Theme.textMuted; renderType: Text.NativeRendering }
            }

            Rectangle {
                id: worktreeBox
                Layout.fillWidth: true
                implicitHeight: Math.round(34 * Theme.uiScale)
                radius: Theme.radiusControl; color: Theme.inputBg
                border.width: 1; border.color: (worktreeInput.activeFocus || worktreeMenu.opened) ? Theme.borderStrong : Theme.border
                Behavior on border.color { ColorAnimation { duration: Theme.motionInstantMs } }

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: Math.round(10 * Theme.uiScale)
                    anchors.rightMargin: Math.round(6 * Theme.uiScale)
                    spacing: Math.round(7 * Theme.uiScale)

                    VectorIcon { Layout.preferredWidth: Math.round(14 * Theme.uiScale); Layout.preferredHeight: Math.round(14 * Theme.uiScale); name: "branch"; color: dialog.worktreeStateColor }

                    Item {
                        Layout.fillWidth: true; Layout.fillHeight: true; clip: true

                        Text {
                            visible: worktreeInput.text.length === 0
                            anchors.fill: parent; verticalAlignment: Text.AlignVCenter
                            text: "留空使用主目录，输入已有前缀按 Tab 补全，或输入新名称创建"
                            font.family: Theme.uiFont; font.pixelSize: Theme.fontSm; color: Theme.textMuted
                            elide: Text.ElideRight; renderType: Text.NativeRendering
                        }

                        Row {
                            visible: dialog.ghostWorktreeSuffix.length > 0
                            anchors.verticalCenter: parent.verticalCenter; anchors.left: parent.left; spacing: 0
                            Text { text: worktreeInput.text; font.family: Theme.monoFont; font.pixelSize: Theme.fontSm; opacity: 0.0; renderType: Text.NativeRendering }
                            Text { text: dialog.ghostWorktreeSuffix; font.family: Theme.monoFont; font.pixelSize: Theme.fontSm; color: Theme.textMuted; renderType: Text.NativeRendering }
                        }

                        TextInput {
                            id: worktreeInput
                            objectName: "session_worktree_input"
                            Accessible.role: Accessible.EditableText
                            Accessible.name: "Local Worktree Name"
                            anchors.fill: parent; verticalAlignment: TextInput.AlignVCenter
                            font.family: Theme.monoFont; font.pixelSize: Theme.fontSm; color: Theme.textPrimary
                            selectionColor: Theme.accentSelection; selectedTextColor: Theme.textPrimary
                            selectByMouse: true; clip: true
                            onActiveFocusChanged: {
                                if (activeFocus && dialog.dialogMode === "session" && dialog.opened) {
                                    Qt.callLater(dialog.openWorktreeMenu)
                                }
                            }
                            onTextChanged: {
                                if (dialog.dialogMode === "session" && dialog.opened) {
                                    worktreeMenu.highlightedIndex = 0
                                    if (activeFocus || text.length > 0) {
                                        Qt.callLater(dialog.openWorktreeMenu)
                                    }
                                }
                            }
                            onAccepted: {
                                if (worktreeMenu.opened && worktreeMenu.currentItem()) {
                                    dialog.applyWorktreeChoice(worktreeMenu.currentItem())
                                } else {
                                    dialog.submitDialog()
                                }
                            }
                            Keys.onDownPressed: function(event) {
                                if (!worktreeMenu.opened) dialog.openWorktreeMenu()
                                else worktreeMenu.moveDown()
                                event.accepted = true
                            }
                            Keys.onUpPressed: function(event) {
                                if (!worktreeMenu.opened) dialog.openWorktreeMenu()
                                else worktreeMenu.moveUp()
                                event.accepted = true
                            }
                            Keys.onEscapePressed: function(event) {
                                if (worktreeMenu.opened) {
                                    worktreeMenu.close()
                                    event.accepted = true
                                }
                            }
                            Keys.onTabPressed: function(event) {
                                if (worktreeMenu.opened) {
                                    const cur = worktreeMenu.currentItem()
                                    if (cur && cur.payload && cur.payload.name) {
                                        dialog.applyWorktreeChoice(cur)
                                        event.accepted = true
                                        return
                                    }
                                }
                                if (dialog.matchedWorktree && dialog.matchedWorktreeCompletion.length > 0) {
                                    worktreeInput.text = dialog.matchedWorktreeCompletion
                                    worktreeInput.cursorPosition = worktreeInput.text.length
                                    worktreeMenu.close()
                                    event.accepted = true
                                }
                            }
                        }
                    }

                    CastorIconButton {
                        visible: worktreeInput.text.length > 0
                        objectName: "btn_worktree_clear"
                        accessibleName: "Clear Worktree Name"
                        iconName: "close"; iconSize: Math.round(10 * Theme.uiScale)
                        implicitWidth: Math.round(20 * Theme.uiScale); implicitHeight: Math.round(20 * Theme.uiScale)
                        onClicked: { worktreeInput.text = ""; worktreeInput.forceActiveFocus() }
                    }

                    CastorIconButton {
                        visible: dialog.worktreeDropdownItems.length > 0
                        objectName: "btn_worktree_dropdown"
                        accessibleName: "Toggle Local Worktree List"
                        tooltipText: "展开本地 Worktree 列表"
                        iconName: "chevronDown"; iconSize: Math.round(11 * Theme.uiScale)
                        implicitWidth: Math.round(22 * Theme.uiScale); implicitHeight: Math.round(22 * Theme.uiScale)
                        onClicked: {
                            if (worktreeMenu.opened) worktreeMenu.close()
                            else { worktreeInput.forceActiveFocus(); dialog.openWorktreeMenu() }
                        }
                    }
                }
            }

            RowLayout {
                objectName: "worktree_status_hint"
                Layout.fillWidth: true; spacing: Math.round(6 * Theme.uiScale)

                VectorIcon { visible: dialog.trimmedWorktree.length > 0; Layout.preferredWidth: Math.round(12 * Theme.uiScale); Layout.preferredHeight: Math.round(12 * Theme.uiScale); name: "branch"; color: dialog.exactWorktree ? Theme.statusGreen : (dialog.matchedWorktree ? Theme.textSecondary : Theme.calloutWarningAccent) }

                Text {
                    objectName: "worktree_status_text"
                    Layout.fillWidth: true
                    text: {
                        if (dialog.trimmedWorktree.length === 0)
                            return dialog.nonMainWorktrees.length > 0 ? ("已有 " + dialog.nonMainWorktrees.length + " 个本地 Worktree，聚焦或输入前缀下拉选择") : "留空将使用项目主目录"
                        if (dialog.exactWorktree) return "将复用已有本地 Worktree: " + dialog.exactWorktree.name
                        if (dialog.matchedWorktree) return "按 Tab 自动补全并复用: " + dialog.matchedWorktree.name
                        return "本地不存在，将新建 Worktree: " + dialog.trimmedWorktree
                    }
                    font.family: Theme.uiFont; font.pixelSize: Theme.fontXs
                    font.weight: (dialog.trimmedWorktree.length > 0 && !dialog.matchedWorktree) ? Font.Medium : Font.Normal
                    color: dialog.exactWorktree ? Theme.statusGreen : (dialog.matchedWorktree ? Theme.textSecondary : (dialog.trimmedWorktree.length > 0 ? Theme.calloutWarningAccent : Theme.textMuted))
                    elide: Text.ElideRight; renderType: Text.NativeRendering
                }

                Rectangle {
                    visible: Boolean(dialog.matchedWorktree && !dialog.exactWorktree)
                    implicitHeight: Math.round(18 * Theme.uiScale); implicitWidth: tabKeyLabel.implicitWidth + Math.round(10 * Theme.uiScale)
                    radius: Theme.radiusSm; color: Theme.centerSubtleBg; border.width: 1; border.color: Theme.borderStrong
                    Text { id: tabKeyLabel; anchors.centerIn: parent; text: "Tab"; font.family: Theme.monoFont; font.pixelSize: Math.max(9, Theme.fontXs - 1); color: Theme.textSecondary; renderType: Text.NativeRendering }
                }
            }

            CastorAutocompleteMenu {
                id: worktreeMenu
                objectName: "worktree_autocomplete_menu"
                sectionTitle: "本地 Worktree"
                query: dialog.trimmedWorktree
                items: dialog.worktreeDropdownItems
                onItemSelected: function(item) { dialog.applyWorktreeChoice(item) }
            }
        }

        // Agent Summary Header
        ColumnLayout {
            Layout.fillWidth: true; spacing: Math.round(5 * Theme.uiScale)
            RowLayout {
                Layout.fillWidth: true
                Text { text: "代理"; font.family: Theme.uiFont; font.pixelSize: Theme.fontXs; font.weight: Font.Medium; color: Theme.textSecondary; renderType: Text.NativeRendering }
                Item { Layout.fillWidth: true }
                CastorIconButton {
                    objectName: "btn_toggle_agent_matrix"
                    accessibleName: "Toggle Agent Matrix"
                    tooltipText: dialog.pickerExpanded ? "收起模型列表" : "展开模型列表"
                    iconName: "slidersHorizontal"; iconSize: Math.round(13 * Theme.uiScale)
                    implicitWidth: Math.round(22 * Theme.uiScale); implicitHeight: Math.round(22 * Theme.uiScale)
                    onClicked: dialog.pickerExpanded = !dialog.pickerExpanded
                }
            }

            Rectangle {
                objectName: "btn_dialog_agent_summary"
                Accessible.role: Accessible.Button
                Accessible.name: "Selected Agent " + dialog.activeAgentEntry.name
                Layout.fillWidth: true; implicitHeight: Math.round(36 * Theme.uiScale)
                radius: Theme.radiusControl; color: sumMa.containsMouse ? Theme.sidebarHover : Theme.inputBg
                border.width: 1; border.color: dialog.pickerExpanded ? Theme.borderStrong : Theme.border
                Behavior on color { ColorAnimation { duration: Theme.motionInstantMs } }

                RowLayout {
                    anchors.fill: parent; anchors.leftMargin: Math.round(10 * Theme.uiScale); anchors.rightMargin: Math.round(10 * Theme.uiScale); spacing: Math.round(8 * Theme.uiScale)
                    VectorIcon { Layout.preferredWidth: Math.round(16 * Theme.uiScale); Layout.preferredHeight: Math.round(16 * Theme.uiScale); name: dialog.activeAgentEntry.icon; color: dialog.activeAgentEntry.preserveColor ? Theme.textPrimary : Theme.vendorMeta(dialog.activeAgentEntry.id).color }
                    Text { text: dialog.activeAgentEntry.name; font.family: Theme.uiFont; font.pixelSize: Theme.fontSm; font.weight: Font.DemiBold; color: Theme.textPrimary; renderType: Text.NativeRendering }
                    Text { Layout.fillWidth: true; text: dialog.selectedModel.length > 0 ? ("· " + dialog.selectedModel) : ""; font.family: Theme.monoFont; font.pixelSize: Theme.fontXs; color: Theme.textMuted; elide: Text.ElideRight; renderType: Text.NativeRendering }
                    VectorIcon { Layout.preferredWidth: Math.round(13 * Theme.uiScale); Layout.preferredHeight: Math.round(13 * Theme.uiScale); name: dialog.openMode === "terminal" ? "terminal" : "messageSquare"; color: Theme.textSecondary }
                    VectorIcon { Layout.preferredWidth: Math.round(12 * Theme.uiScale); Layout.preferredHeight: Math.round(12 * Theme.uiScale); name: dialog.pickerExpanded ? "chevronDown" : "chevronRight"; color: Theme.textMuted }
                }

                MouseArea { id: sumMa; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor; onClicked: dialog.pickerExpanded = !dialog.pickerExpanded }
            }
        }

        // Reusable 3-column Agent & Model Matrix
        AgentModelMatrix {
            id: agentMatrix
            visible: dialog.pickerExpanded
            Layout.fillWidth: true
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
                options: [ { id: "chat", label: "Chat", icon: "messageSquare" }, { id: "terminal", label: "Terminal", icon: "terminal" } ]
                onSelected: function(optionId) { dialog.openMode = optionId }
            }
            Item { Layout.fillWidth: true }
            CastorButton { objectName: "btn_dialog_cancel"; text: "取消"; variant: "ghost"; onClicked: dialog.close() }
            CastorButton { objectName: "btn_dialog_confirm"; text: dialog.dialogMode === "session" ? "启动" : "创建"; variant: "accent"; onClicked: dialog.submitDialog() }
        }
    }
}

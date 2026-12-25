import QtQuick
import QtQuick.Effects
import QtQuick.Layouts
import Castor 1.0
import "ui"
import "panels"
import "panels/TabDragMath.js" as TabDragMath

Window {
    id: mainWindow
    objectName: "main_window"
    width: 1280
    height: 820
    minimumWidth: 880
    minimumHeight: 560
    visible: !castorHeadlessCheck
    color: "transparent"
    flags: castorVerifyOffscreen
           ? (Qt.Window | Qt.FramelessWindowHint | Qt.WindowDoesNotAcceptFocus)
           : (Qt.Window | Qt.FramelessWindowHint)
    title: "Castor"

    // Persistent pane and splitter overlay pools: paneStage parks inactive/unmounted live panes
    // hidden while active panes reparent directly into their clipped TabGroupView contentSlot.
    property var groupRegistry: ({})
    property var livePanes: ({})
    property var livePaneWs: ({})
    property bool syncScheduled: false
    property bool settingsOpen: false
    property string _pendingTerminalTabId: ""
    property string _pendingTerminalCommand: ""
    property string _pendingAgentTabId: ""
    property string _pendingAgentPrompt: ""

    // New-session Agent picker target metadata
    property string agentPickerProjectId: ""
    property string agentPickerGroupId: ""

    // Tab drag-to-split & tab-bar merge overlay state
    property bool dragActive: false
    property string dragTabId: ""
    property string dragSourceGroupId: ""
    property string dragTitle: ""
    property string dragIcon: "doc"
    property real dragX: 0; property real dragY: 0
    property string hoveredGroupId: ""; property string hoveredZone: ""
    property int hoveredInsertIndex: -1
    property rect dropPreviewRect: Qt.rect(0, 0, 0, 0)
    property bool panelDragActive: false; property string panelDragId: ""; property string panelDragIcon: ""
    property string panelDragLabel: ""; property real panelDragX: 0; property real panelDragY: 0
    property string panelDragTargetSide: ""
    property alias overlayRoot: windowRoot
    property real settingsProgress: settingsOpen ? 1.0 : 0.0

    Behavior on settingsProgress {
        enabled: !castorHeadlessCheck && !castorVerifyOffscreen && Theme.motionScale > 0
        NumberAnimation {
            duration: Math.round((mainWindow.settingsOpen ? Theme.motionSlowMs : Theme.motionFastMs) * Theme.motionScale)
            easing.type: Easing.BezierSpline
            easing.bezierCurve: mainWindow.settingsOpen ? Theme.easeOutExpoCurve : Theme.easeSnappyCloseCurve
        }
    }

    // Dynamic top-bar insets aligned with full-collapse left sidebar and right window captions
    readonly property int topLeftTabInset: layoutStore.sidebarCollapsed ? Math.round(42 * Theme.uiScale) : 0
    readonly property int topRightTabInset: !layoutStore.rightSidebarOpen
                                            ? (windowCaptions.width + Math.round(6 * Theme.uiScale))
                                            : 0

    // ZenMode restore snapshot & modal frosted-glass / unsaved-close guards
    property bool zenMode: false
    property bool preZenSidebarCollapsed: false
    property bool preZenRightSidebarOpen: true
    property bool forceClosingWindow: false
    property real modalBlurProgress: Theme.modalOpenCount > 0 ? 1.0 : 0.0

    Behavior on modalBlurProgress {
        enabled: !castorHeadlessCheck
        NumberAnimation {
            duration: Theme.modalOpenCount > 0 ? Theme.motionModalBlurMs : Theme.motionFastMs
            easing.type: Easing.BezierSpline
            easing.bezierCurve: Theme.modalOpenCount > 0 ? Theme.easeOutExpoCurve : Theme.easeSnappyCloseCurve
        }
    }

    onClosing: function(closeEvent) {
        if (forceClosingWindow) return
        const dirty = collectDirtyTabs()
        if (dirty.length > 0) {
            closeEvent.accepted = false
            unsavedChangesDialog.openForWindow(dirty)
        }
    }

    function pickFontFamily(candidates, fallback) {
        const installed = Qt.fontFamilies()
        for (let i = 0; i < candidates.length; ++i) {
            const want = candidates[i].toLowerCase()
            for (let j = 0; j < installed.length; ++j) { if (installed[j].toLowerCase() === want) return installed[j] }
        }
        return fallback
    }

    function syncSkinState() {
        Theme.skin = layoutStore.skin; Theme.syncMaterialPalette()
        Theme.terminalTheme = (layoutStore.terminalTheme !== undefined && layoutStore.terminalTheme.length > 0) ? layoutStore.terminalTheme : "dark"
        Theme.uiScale = layoutStore.uiScale; Theme.terminalScale = layoutStore.terminalScale
        Theme.chatScale = layoutStore.chatScale; Theme.markdownScale = layoutStore.markdownScale
        Theme.codeScale = layoutStore.codeScale; Theme.sidebarScale = layoutStore.sidebarScale
        Theme.uiFont = layoutStore.resolvedUiFont
        // Keep UI monospace decoupled from terminalPrefs.fontFamily so personal terminal fonts never leak into chrome.
        const defaultMono = pickFontFamily(Theme.defaultMonoFontFamilies, layoutStore.resolvedCodeFont)
        Theme.monoFont = defaultMono; Theme.codeFont = defaultMono; Theme.windowActive = windowHost.windowActive
        windowHost.darkMode = Theme.dark
        if (windowHost.pureAcrylic !== undefined) windowHost.pureAcrylic = Theme.pure
        agentBridge.darkMode = Theme.dark
    }
    function requestSkinChange(skinId, px, py) {
        if (layoutStore.skin === skinId) return
        if (castorHeadlessCheck || castorVerifyOffscreen) { layoutStore.skin = skinId; return }
        themeReveal.startReveal(px, py, function() { layoutStore.skin = skinId })
    }
    function requestCycleSkin(px, py) {
        if (castorHeadlessCheck || castorVerifyOffscreen) { layoutStore.cycleSkin(); return }
        themeReveal.startReveal(px, py, function() { layoutStore.cycleSkin() })
    }
    function isMarkdownFilePath(filePath) {
        if (!filePath) return false
        const lower = String(filePath).toLowerCase()
        return lower.endsWith(".md") || lower.endsWith(".markdown") || lower.endsWith(".mdx")
    }

    function hitTestItem(item, wx, wy) {
        if (!item || !item.visible) return false
        const pt = windowRoot.mapToItem(item, wx, wy)
        return pt.x >= 0 && pt.x <= item.width && pt.y >= 0 && pt.y <= item.height
    }
    function handleScopedWheelZoom(steps, wx, wy) {
        if (steps === 0) return
        if (hitTestItem(sidebar, wx, wy) || hitTestItem(rightSidebar, wx, wy)) {
            layoutStore.adjustCategoryZoom("sidebar", steps); return
        }
        for (const tid in livePanes) {
            const pane = livePanes[tid]
            if (hitTestItem(pane, wx, wy) && pane.zoomCategory && pane.zoomCategory.length > 0) {
                layoutStore.adjustCategoryZoom(pane.zoomCategory, steps); return
            }
        }
        layoutStore.adjustZoom(steps)
    }
    function resetAllZoom() {
        layoutStore.resetZoom()
        const cats = ["terminal", "chat", "markdown", "code", "sidebar"]
        for (let i = 0; i < cats.length; ++i) layoutStore.resetCategoryZoom(cats[i])
    }
    function toggleZenMode() {
        if (!zenMode) {
            preZenSidebarCollapsed = layoutStore.sidebarCollapsed; preZenRightSidebarOpen = layoutStore.rightSidebarOpen
            zenMode = true; layoutStore.sidebarCollapsed = true; layoutStore.rightSidebarOpen = false
        } else {
            zenMode = false; layoutStore.sidebarCollapsed = preZenSidebarCollapsed; layoutStore.rightSidebarOpen = preZenRightSidebarOpen
        }
    }
    function openFolderAction() {
        const picked = windowHost.pickFolderDialog(agentBridge.workspacePath)
        if (picked && picked.length > 0) { agentBridge.openProjectFolder(picked); layoutStore.rightSidebarOpen = true }
    }
    function openNewTabMenu(anchorItem, targetGroupId) { newTabPopover.openAnchored(anchorItem, windowRoot, targetGroupId || "") }
    function openWorkspaceDialog(targetGroupId) {
        agentPickerProjectId = ""; agentPickerGroupId = targetGroupId || ""
        createWorkspaceDialog.openForWorkspace(agentPickerGroupId)
    }
    function openProjectSessionDialog(projectId, targetGroupId) {
        agentPickerProjectId = projectId || ""; agentPickerGroupId = targetGroupId || ""
        createWorkspaceDialog.openForProjectSession(agentPickerProjectId, agentPickerGroupId)
    }
    function openAgentPicker(projectId, targetGroupId) {
        if (projectId && projectId.length > 0) openProjectSessionDialog(projectId, targetGroupId)
        else openWorkspaceDialog(targetGroupId)
    }

    function syncActiveWorkspaceSessions() {
        const wsId = agentBridge.activeWorkspaceId || ""
        if (wsId.length === 0) return
        if (layoutStore.activeWorkspaceId !== wsId) layoutStore.switchWorkspace(wsId)
        const list = TabDragMath.collectWorkspaceSessions(
            agentBridge.projects || [], wsId,
            function(pid) { return (typeof agentBridge.projectWorkspaces === "function") ? agentBridge.projectWorkspaces(pid) : [] })
        layoutStore.syncWorkspaceSessionTabs(wsId, list)
    }
    function deleteAgentSession(sessionId) {
        if (!sessionId || sessionId.length === 0) return
        layoutStore.closeSessionTabs(sessionId); agentBridge.deleteSession(sessionId)
    }

    function confirmWorkspaceLaunch(pid, gid, agentId, modelId, modelLabel, effort, openMode, wsTitle) {
        if (openMode === "terminal" || agentId === "terminal") {
            const title = (wsTitle && wsTitle.length > 0) ? wsTitle : "pwsh 7"
            layoutStore.openTab("terminal", title, "", "", agentBridge.workspacePath, gid || "")
            return
        }
        if (agentBridge.projects.length === 0) {
            if (agentBridge.workspacePath && agentBridge.workspacePath.length > 0) agentBridge.openProjectFolder(agentBridge.workspacePath)
            else openFolderAction()
            if (agentBridge.projects.length === 0) return
        }
        const chosenProvider = agentId || agentBridge.activeProvider || "codex"
        // Strict 1:1 model: materialize the agent session immediately and bind its tab in target group.
        const sid = agentBridge.startNewTask(pid || "", chosenProvider)
        if (!sid || sid.length === 0) return
        if (wsTitle && wsTitle.trim().length > 0) agentBridge.renameSession(sid, wsTitle.trim())
        if (modelId && modelId.length > 0) agentBridge.selectModelConfig(chosenProvider, modelId, modelLabel || "", effort || "")
        else if (effort && effort.length > 0) agentBridge.activeEffort = effort
        const tabLabel = (wsTitle && wsTitle.trim().length > 0) ? wsTitle.trim() : (agentBridge.activeSessionTitle || "新对话")
        layoutStore.ensureSessionTab(sid, tabLabel, agentBridge.workspacePath, gid || layoutStore.activeGroupId)
        syncActiveWorkspaceSessions()
    }

    // New workspaces activate and switch immediately, then mount their initial tab.
    function confirmCreateWorkspace(pid, wsName, gid, agentId, modelId, modelLabel, effort, openMode) {
        const name = (wsName || "").trim()
        if (!pid || pid.length === 0 || name.length === 0) return
        const wsId = agentBridge.createWorkspace(pid, name)
        if (!wsId || wsId.length === 0) return
        agentBridge.setActiveWorkspace(wsId)
        layoutStore.switchWorkspace(wsId)
        confirmWorkspaceLaunch(pid, gid, agentId, modelId, modelLabel, effort, openMode, name)
    }

    function collectDirtyTabs() {
        const items = []
        for (const tid in livePanes) {
            const pane = livePanes[tid]
            if (pane && pane.isDirty === true) {
                const info = layoutStore.tabInfo(tid)
                items.push({ tabId: tid, title: (pane.displayFileName && pane.displayFileName.length > 0) ? pane.displayFileName : ((info && info.title) ? info.title : tid) })
            }
        }
        return items
    }
    function requestCloseTab(tabId) {
        if (!tabId || tabId.length === 0) return
        const info = layoutStore.tabInfo(tabId)
        if (info && info.kind === "chat") return
        const pane = livePanes[tabId]
        if (pane && pane.isDirty === true) {
            const gid = layoutStore.groupIdForTab(tabId); if (gid && gid.length > 0) layoutStore.activateTab(gid, tabId)
            unsavedChangesDialog.openForTab(tabId, (pane.displayFileName && pane.displayFileName.length > 0) ? pane.displayFileName : ((info && info.title) ? info.title : tabId))
            return
        }
        Qt.callLater(function() { layoutStore.closeTab(tabId) })
    }
    function openContextMenu(anchorItem, localX, localY, menuItems) { contextMenu.openAt(anchorItem, localX, localY, menuItems) }
    function splitTabRight(tabId) { const gid = tabId ? layoutStore.groupIdForTab(tabId) : layoutStore.activeGroupId; if (gid) layoutStore.splitGroupNewTab(gid, "horizontal", "terminal", agentBridge.workspacePath) }
    function splitTabDown(tabId) { const gid = tabId ? layoutStore.groupIdForTab(tabId) : layoutStore.activeGroupId; if (gid) layoutStore.splitGroupNewTab(gid, "vertical", "terminal", agentBridge.workspacePath) }
    function closeOtherTabs(groupId, keepTabId) {
        const tabs = layoutStore.allTabs || []; const toClose = []
        for (let i = 0; i < tabs.length; ++i) { const m = tabs[i]; if (m && m.kind !== "chat" && m.id !== keepTabId && layoutStore.groupIdForTab(m.id) === groupId) toClose.push(m.id) }
        for (let j = 0; j < toClose.length; ++j) { const tid = toClose[j]; if (livePanes[tid] && livePanes[tid].isDirty === true) { requestCloseTab(tid); return }; layoutStore.closeTab(tid) }
    }
    function activateTabGroup(tabId) { const gid = layoutStore.groupIdForTab(tabId); if (gid && gid.length > 0 && layoutStore.activeGroupId !== gid) layoutStore.activeGroupId = gid }
    function parkSlotChildren(slotItem) {
        if (!slotItem || !slotItem.children) return
        for (let i = slotItem.children.length - 1; i >= 0; --i) { const child = slotItem.children[i]; if (child && child.paneId !== undefined) { child.visible = false; child.parent = paneStage; child.x = 0; child.y = 0 } }
    }
    function mountPane(pane, tid) {
        const gid = layoutStore.groupIdForTab(tid)
        const active = layoutStore.isTabActiveInItsGroup(tid)
        const entry = gid ? groupRegistry[gid] : null
        if (pane.isActivePane !== undefined) pane.isActivePane = (gid === layoutStore.activeGroupId && active)
        if (active && entry && entry.slot && entry.group && entry.group.visible) {
            if (pane.parent !== entry.slot) {
                pane.parent = entry.slot; pane.x = 0; pane.y = 0
                pane.width = Qt.binding(function() { return pane.parent ? pane.parent.width : 0 })
                pane.height = Qt.binding(function() { return pane.parent ? pane.parent.height : 0 })
            }
            pane.visible = true
        } else {
            pane.visible = false
            if (pane.parent !== paneStage) { pane.parent = paneStage; pane.x = 0; pane.y = 0 }
        }
    }

    function _findPreferredTabByKind(kind) {
        const activeId = layoutStore.activeTabId
        if (activeId && activeId.length > 0 && layoutStore.tabInfo(activeId).kind === kind) return activeId
        const tabs = layoutStore.allTabs || []
        let fallback = ""
        for (let i = 0; i < tabs.length; ++i) {
            const m = tabs[i]
            if (!m || m.kind !== kind) continue
            if (layoutStore.groupIdForTab(m.id) === layoutStore.activeGroupId) return m.id
            if (fallback.length === 0) fallback = m.id
        }
        return fallback
    }
    function _dispatchPendingBridgeActions() {
        const tp = (_pendingTerminalCommand.length > 0) ? livePanes[_pendingTerminalTabId] : null
        if (tp) {
            const cmd = _pendingTerminalCommand; _pendingTerminalCommand = ""; _pendingTerminalTabId = ""
            if (typeof tp.executeCommandText === "function") tp.executeCommandText(cmd)
            else if (typeof tp.sendText === "function") tp.sendText(cmd + "\r")
        }
        const cp = (_pendingAgentPrompt.length > 0) ? livePanes[_pendingAgentTabId] : null
        if (cp) {
            const prompt = _pendingAgentPrompt; _pendingAgentPrompt = ""; _pendingAgentTabId = ""
            if (typeof cp.submitPromptText === "function") cp.submitPromptText(prompt)
            else agentBridge.sendUserMessage(prompt)
        }
    }
    function runCommandInTerminal(commandText) {
        const cmd = String(commandText || "").trim(); if (cmd.length === 0) return
        let tid = _findPreferredTabByKind("terminal")
        if (tid.length === 0) tid = layoutStore.splitGroupNewTab(layoutStore.activeGroupId, "horizontal", "terminal", agentBridge.workspacePath)
        if (!tid || tid.length === 0) return
        const gid = layoutStore.groupIdForTab(tid); if (gid && gid.length > 0) layoutStore.activateTab(gid, tid)
        _pendingTerminalTabId = tid; _pendingTerminalCommand = cmd
        if (livePanes[tid]) _dispatchPendingBridgeActions(); else schedulePaneSync()
    }
    function sendTerminalErrorToAgent(errorText) {
        const text = String(errorText || "").trim(); if (text.length === 0) return
        let tid = _findPreferredTabByKind("chat")
        if (tid.length === 0) { confirmWorkspaceLaunch("", layoutStore.activeGroupId, agentBridge.activeProvider || "codex", "", "", "", "chat", ""); tid = _findPreferredTabByKind("chat") }
        if (!tid || tid.length === 0) { agentBridge.sendUserMessage(text); return }
        const gid = layoutStore.groupIdForTab(tid); if (gid && gid.length > 0) layoutStore.activateTab(gid, tid)
        _pendingAgentTabId = tid; _pendingAgentPrompt = text
        if (livePanes[tid]) _dispatchPendingBridgeActions(); else schedulePaneSync()
    }

    function openOrFocusSession(sessionId, title) {
        syncActiveWorkspaceSessions()
        if (layoutStore.findOrFocusSessionTab(sessionId).length === 0) layoutStore.ensureSessionTab(sessionId, title, agentBridge.workspacePath, layoutStore.activeGroupId)
    }
    function openFileFromSidebar(title, filePath, preview) { layoutStore.openFileTab(filePath, title, layoutStore.activeGroupId, preview, agentBridge.workspacePath) }
    function openBrowserTab(url, gid) {
        const targetUrl = (url && String(url).trim().length > 0) ? String(url).trim() : "https://www.bing.com"
        layoutStore.openTab("browser", "Bing", targetUrl, "", agentBridge.workspacePath, gid || layoutStore.activeGroupId)
    }
    function openGitGraphTab() { layoutStore.openPreviewTab("git-graph", agentBridge.workspacePath || "git-graph", "Git Graph", layoutStore.activeGroupId, false, agentBridge.workspacePath, "gitBrand") }
    function openCommitDiff(commitHash, shortHash, subject, preview) {
        if (!commitHash || commitHash.length === 0) return
        const label = (shortHash && shortHash.length > 0 ? shortHash : commitHash.slice(0, 7)) + (subject ? (" · " + subject) : "")
        layoutStore.openPreviewTab("git-diff", commitHash, label, layoutStore.activeGroupId, preview, agentBridge.workspacePath, "gitBrand")
    }
    function splitCommitDiffRight(commitHash, shortHash, subject) {
        if (!commitHash || commitHash.length === 0) return
        const label = (shortHash && shortHash.length > 0 ? shortHash : commitHash.slice(0, 7)) + (subject ? (" · " + subject) : "")
        const tid = layoutStore.openPreviewTab("git-diff", commitHash, label, layoutStore.activeGroupId, false, agentBridge.workspacePath, "gitBrand")
        if (tid && tid.length > 0) { const gid = layoutStore.groupIdForTab(tid); if (gid) layoutStore.moveOrSplitTab(tid, gid, "right") }
    }
    function beginPanelDrag(panelId, iconName, label, sceneX, sceneY) { panelDragId = panelId; panelDragIcon = iconName || "layers"; panelDragLabel = label || panelId; panelDragActive = true; updatePanelDrag(sceneX, sceneY) }
    function updatePanelDrag(sceneX, sceneY) { panelDragX = sceneX; panelDragY = sceneY; panelDragTargetSide = (sceneX < windowRoot.width * 0.5) ? "left" : "right" }
    function endPanelDrag(panelId, sceneX, sceneY) { const pid = (panelId && panelId.length > 0) ? panelId : panelDragId; const side = (sceneX < windowRoot.width * 0.5) ? "left" : "right"; cancelPanelDrag(); if (pid.length > 0) Qt.callLater(function() { layoutStore.movePanel(pid, side, -1) }) }
    function cancelPanelDrag() { panelDragActive = false; panelDragId = ""; panelDragTargetSide = "" }
    function registerGroup(groupId, groupItem, slotItem) {
        groupRegistry[groupId] = { group: groupItem, slot: slotItem }
        for (const tid in livePanes) {
            if (layoutStore.groupIdForTab(tid) === groupId && livePanes[tid]) mountPane(livePanes[tid], tid)
        }
        schedulePaneSync()
    }
    function unregisterGroup(groupId, groupItem) {
        const entry = groupRegistry[groupId]
        if (entry && entry.group === groupItem) {
            parkSlotChildren(entry.slot)
            delete groupRegistry[groupId]
        }
        schedulePaneSync()
    }

    function schedulePaneSync() {
        if (syncScheduled) return
        syncScheduled = true
        Qt.callLater(runPaneSync)
    }

    // Reconcile persistent live pane pool across workspaces without destroying background workspace panes.
    function runPaneSync() {
        syncScheduled = false
        const curWs = layoutStore.activeWorkspaceId || "default"
        const knownWs = layoutStore.knownWorkspaceIds ? layoutStore.knownWorkspaceIds() : [curWs]
        const tabs = layoutStore.allTabs || []
        const validIds = ({})
        for (let i = 0; i < tabs.length; ++i) {
            const meta = tabs[i]
            const tid = meta.id
            validIds[tid] = true
            if (!livePanes[tid]) {
                let comp = chatPaneComp
                let props = { paneId: tid, sessionId: meta.sessionId || "", zoomCategory: "chat", contextMenuHost: mainWindow }
                if (meta.kind === "terminal") { comp = termPaneComp; props = { paneId: tid, projectPath: meta.projectPath || "", runtimeSessionId: meta.sessionId || "", zoomCategory: "terminal", contextMenuHost: mainWindow } }
                else if (meta.kind === "browser") { comp = browserPaneComp; props = { paneId: tid, initialUrl: meta.filePath || "https://www.bing.com", zoomCategory: "markdown", contextMenuHost: mainWindow } }
                else if (meta.kind === "markdown" || (meta.kind === "file" && isMarkdownFilePath(meta.filePath))) { comp = filePaneComp; props = { paneId: tid, filePath: meta.filePath || "", zoomCategory: "markdown", contextMenuHost: mainWindow } }
                else if (meta.kind === "git-graph") { comp = gitGraphPaneComp; props = { paneId: tid, repoPath: meta.projectPath || agentBridge.workspacePath, pinnedCommitHash: "", zoomCategory: "code", contextMenuHost: mainWindow } }
                else if (meta.kind === "git-diff") { comp = gitGraphPaneComp; props = { paneId: tid, repoPath: meta.projectPath || agentBridge.workspacePath, pinnedCommitHash: meta.filePath || "", zoomCategory: "code", contextMenuHost: mainWindow } }
                else if (meta.kind === "file") { comp = codePaneComp; props = { paneId: tid, filePath: meta.filePath || "", zoomCategory: "code", contextMenuHost: mainWindow } }
                const obj = comp.createObject(paneStage, props)
                if (obj) {
                    if (meta.kind === "terminal" || meta.kind === "browser") obj.titleUpdated.connect(function(t) { layoutStore.updateTabTitle(tid, t) })
                    if (obj.paneActivated !== undefined) obj.paneActivated.connect(function() { mainWindow.activateTabGroup(tid); if (meta.kind === "chat" && obj.sessionId && obj.sessionId.length > 0 && obj.sessionId !== agentBridge.activeSessionId) agentBridge.selectSession(obj.sessionId) })
                    if (obj.isDirtyChanged !== undefined) obj.isDirtyChanged.connect(function() { if (obj.isDirty === true) layoutStore.promotePreviewTab(tid) })
                    if (obj.activeFocusChanged !== undefined) obj.activeFocusChanged.connect(function() { if (obj.activeFocus) mainWindow.activateTabGroup(tid) })
                    livePanes[tid] = obj; livePaneWs[tid] = curWs
                }
            } else { livePaneWs[tid] = curWs }
            if (meta.kind === "chat" && meta.sessionId && meta.sessionId.length > 0) {
                const gid = layoutStore.groupIdForTab(tid)
                if (gid === layoutStore.activeGroupId && layoutStore.isTabActiveInItsGroup(tid) && meta.sessionId !== agentBridge.activeSessionId) {
                    agentBridge.selectSession(meta.sessionId)
                }
            }
        }
        for (const existingId in livePanes) {
            if (validIds[existingId]) continue
            const ownerWs = livePaneWs[existingId] || curWs
            const dead = livePanes[existingId]
            if (ownerWs !== curWs && knownWs.indexOf(ownerWs) >= 0) {
                if (dead && dead.runtimeSessionId && dead.runtimeSessionId.length > 0 && typeof dead.detachForBackground === "function") {
                    dead.detachForBackground(); delete livePanes[existingId]; delete livePaneWs[existingId]; dead.visible = false; dead.parent = paneStage; dead.destroy()
                } else if (dead) { dead.visible = false; if (dead.parent !== paneStage) { dead.parent = paneStage; dead.x = 0; dead.y = 0 } }
            } else {
                delete livePanes[existingId]; delete livePaneWs[existingId]
                if (dead) { dead.visible = false; dead.parent = paneStage; dead.destroy() }
            }
        }
        for (const tid in livePanes) { if (validIds[tid] && livePanes[tid]) mountPane(livePanes[tid], tid) }
        _dispatchPendingBridgeActions()
    }

    function beginTabDrag(tabId, title, icon, wx, wy, sourceGroupId) {
        dragTabId = tabId; dragSourceGroupId = sourceGroupId || ""; dragTitle = title; dragIcon = icon; dragX = wx; dragY = wy; dragActive = true
        updateTabDrag(wx, wy)
    }
    function updateTabDrag(wx, wy) {
        dragX = wx; dragY = wy
        const hit = TabDragMath.computeDropTarget(groupRegistry, windowRoot, Math.round(44 * Theme.uiScale), wx, wy, dragSourceGroupId)
        hoveredGroupId = hit.groupId; hoveredZone = hit.zone; hoveredInsertIndex = (hit.insertIndex !== undefined) ? hit.insertIndex : -1; dropPreviewRect = hit.previewRect
    }
    function endTabDrag() {
        const tid = dragTabId; const gid = hoveredGroupId; const zone = hoveredZone; const insertIdx = hoveredInsertIndex
        cancelTabDrag()
        if (tid.length > 0 && gid.length > 0 && zone.length > 0) {
            Qt.callLater(function() {
                if (zone === "tabbar") layoutStore.moveTabToGroup(tid, gid, insertIdx)
                else layoutStore.moveOrSplitTab(tid, gid, zone)
            })
        }
    }
    function cancelTabDrag() { dragActive = false; dragTabId = ""; dragSourceGroupId = ""; hoveredGroupId = ""; hoveredZone = ""; hoveredInsertIndex = -1 }

    Component.onCompleted: {
        if (!castorHeadlessCheck && castorVerifyOffscreen) { width = 1440; height = 880; x = -3200; y = 100 }
        syncActiveWorkspaceSessions(); syncSkinState(); schedulePaneSync()
    }

    Connections {
        target: layoutStore
        ignoreUnknownSignals: true
        function onSkinChanged() { mainWindow.syncSkinState() }
        function onTerminalThemeChanged() { mainWindow.syncSkinState() }
        function onUiFontChanged() { Theme.uiFont = layoutStore.resolvedUiFont }
        function onUiScaleChanged() { Theme.uiScale = layoutStore.uiScale; mainWindow.schedulePaneSync() }
        function onCategoryScalesChanged() { mainWindow.syncSkinState() }
        function onSidebarChanged() { mainWindow.schedulePaneSync() }
        function onZoomedGroupChanged() { mainWindow.schedulePaneSync() }
        function onActiveWorkspaceChanged() { mainWindow.syncActiveWorkspaceSessions(); mainWindow.schedulePaneSync() }
        function onLayoutChanged() { mainWindow.schedulePaneSync() }
        function onAllTabsChanged() { mainWindow.schedulePaneSync() }
    }

    Connections {
        target: agentBridge
        ignoreUnknownSignals: true
        function onActiveWorkspaceChanged() { mainWindow.syncActiveWorkspaceSessions() }
        function onProjectsChanged() { mainWindow.syncActiveWorkspaceSessions() }
        function onWorkspacesChanged() { mainWindow.syncActiveWorkspaceSessions() }
    }

    Connections {
        target: windowHost
        function onWindowActiveChanged() { Theme.windowActive = windowHost.windowActive }
        function onScopedWheelZoomRequested(steps, x, y) { mainWindow.handleScopedWheelZoom(steps, x, y) }
    }

    Shortcut { context: Qt.ApplicationShortcut; sequences: ["Ctrl+T"]; onActivated: mainWindow.requestCycleSkin(windowRoot.width * 0.5, windowRoot.height * 0.5) }
    Shortcut { context: Qt.ApplicationShortcut; sequences: ["Ctrl+B"]; onActivated: layoutStore.sidebarCollapsed = !layoutStore.sidebarCollapsed }
    Shortcut { context: Qt.ApplicationShortcut; sequences: ["Ctrl+Alt+B", "Ctrl+Shift+E"]; onActivated: layoutStore.rightSidebarOpen = !layoutStore.rightSidebarOpen }
    Shortcut { context: Qt.ApplicationShortcut; sequences: ["Ctrl+Shift+Z"]; onActivated: mainWindow.toggleZenMode() }
    Shortcut { context: Qt.ApplicationShortcut; sequences: ["Ctrl+Shift+M"]; onActivated: layoutStore.toggleZoomGroup(layoutStore.activeGroupId) }
    Shortcut { context: Qt.ApplicationShortcut; sequences: ["Ctrl+Shift+T"]; onActivated: layoutStore.openTab("terminal", "pwsh 7", "", "", agentBridge.workspacePath, layoutStore.activeGroupId) }
    Shortcut { context: Qt.ApplicationShortcut; sequences: ["Ctrl+Shift+B"]; onActivated: mainWindow.openBrowserTab("", layoutStore.activeGroupId) }
    Shortcut { context: Qt.ApplicationShortcut; sequences: ["Ctrl+Shift+D"]; onActivated: { if (layoutStore.activeGroupId.length > 0) layoutStore.splitGroupNewTab(layoutStore.activeGroupId, "horizontal", "terminal", agentBridge.workspacePath) } }
    Shortcut { context: Qt.ApplicationShortcut; sequences: ["Alt+Shift+D"]; onActivated: { if (layoutStore.activeGroupId.length > 0) layoutStore.splitGroupNewTab(layoutStore.activeGroupId, "vertical", "terminal", agentBridge.workspacePath) } }
    Shortcut { context: Qt.ApplicationShortcut; sequences: ["Ctrl+W"]; onActivated: mainWindow.requestCloseTab(layoutStore.activeTabId) }
    Shortcut { context: Qt.ApplicationShortcut; sequences: ["Alt+Shift+Left"]; onActivated: layoutStore.swapGroup(layoutStore.activeGroupId, "left") }
    Shortcut { context: Qt.ApplicationShortcut; sequences: ["Alt+Shift+Right"]; onActivated: layoutStore.swapGroup(layoutStore.activeGroupId, "right") }
    Shortcut { context: Qt.ApplicationShortcut; sequences: ["Alt+Shift+Up"]; onActivated: layoutStore.swapGroup(layoutStore.activeGroupId, "up") }
    Shortcut { context: Qt.ApplicationShortcut; sequences: ["Alt+Shift+Down"]; onActivated: layoutStore.swapGroup(layoutStore.activeGroupId, "down") }
    Shortcut { context: Qt.ApplicationShortcut; sequences: ["Ctrl+=", "Ctrl++"]; onActivated: layoutStore.zoomIn() }
    Shortcut { context: Qt.ApplicationShortcut; sequences: ["Ctrl+-"]; onActivated: layoutStore.zoomOut() }
    Shortcut { context: Qt.ApplicationShortcut; sequences: ["Ctrl+0"]; onActivated: mainWindow.resetAllZoom() }

    Component { id: termPaneComp; TerminalPane {} }
    Component { id: browserPaneComp; BrowserPane {} }
    Component { id: chatPaneComp; AgentChatPane {} }
    Component { id: filePaneComp; MarkdownPane {} }
    Component { id: codePaneComp; CodeViewerPane {} }
    Component { id: gitGraphPaneComp; GitGraphPane {} }

    Item {
        id: windowRoot
        objectName: "window_root"
        anchors.fill: parent
        focus: true

        // Shortcuts live in the ApplicationShortcut entries below; Esc here clears the settings view.
        Keys.onPressed: function(ev) {
            if (ev.key === Qt.Key_Escape && mainWindow.settingsOpen && Theme.modalOpenCount === 0) {
                mainWindow.settingsOpen = false
                ev.accepted = true
            }
        }

        Item {
            id: shellContent
            anchors.fill: parent
            // Unified glass base + optional custom wallpaper layer + readability scrim
            Rectangle { anchors.fill: parent; visible: Theme.pure; color: windowHost.backgroundImagePath.length === 0 ? Theme.pureGlassBgFor(windowHost.backgroundOpacity) : Theme.pureGlassBg }
            Image {
                objectName: "window_wallpaper_image"
                anchors.fill: parent
                source: windowHost.backgroundImageUrl
                fillMode: Image.PreserveAspectCrop
                asynchronous: true
                cache: false
                opacity: windowHost.backgroundOpacity
                visible: windowHost.backgroundImagePath.length > 0
            }
            Rectangle {
                anchors.fill: parent
                visible: windowHost.backgroundImagePath.length > 0
                color: Theme.wallpaperScrimFor(windowHost.backgroundOpacity)
            }
            // Main 3-zone desktop shell: Left Sidebar | Recursive Tab-Group Workbench | Secondary Sidebar
            RowLayout {
                anchors.fill: parent
                spacing: 0
                visible: mainWindow.settingsProgress < 0.995
                enabled: !mainWindow.settingsOpen
                opacity: 1.0 - mainWindow.settingsProgress
                scale: 1.0 - 0.015 * mainWindow.settingsProgress

                Sidebar {
                    id: sidebar
                    targetWidth: layoutStore.sidebarWidth
                    themeRevealHost: mainWindow
                    contextMenuHost: mainWindow
                    panelDragHost: mainWindow
                    Layout.minimumWidth: 0
                    Layout.preferredWidth: layoutStore.sidebarCollapsed ? 0 : layoutStore.sidebarWidth
                    Layout.fillHeight: true
                    enabled: !layoutStore.sidebarCollapsed
                    onOpenFolderRequested: mainWindow.openFolderAction()
                    onOpenSessionRequested: function(sessionId, title) { mainWindow.openOrFocusSession(sessionId, title) }
                    onRequestCreateWorkspace: mainWindow.openWorkspaceDialog("")
                    onRequestNewSession: function(projectId) { mainWindow.openProjectSessionDialog(projectId, "") }
                    onOpenSettingsRequested: mainWindow.settingsOpen = true
                    onWorkspaceSelected: function(wsId) { layoutStore.switchWorkspace(wsId) }
                    onRequestWorkspaceSettings: function(proj, ws, count) { workspaceSettingsDialog.openForWorkspace(proj, ws, count) }
                    onRequestDeleteWorkspace: function(proj, ws, count) { workspaceSettingsDialog.openDeleteConfirm(proj, ws, count) }
                    onRequestCreateWorkspaceInProject: function(pid) { createWorkspaceDialog.openForWorkspace("", pid) }
                    onFileActivated: function(title, path) { mainWindow.openFileFromSidebar(title, path, true) }
                    onFileDoubleClicked: function(title, path) { mainWindow.openFileFromSidebar(title, path, false) }
                    onOpenGitGraphRequested: mainWindow.openGitGraphTab()
                    onCommitActivated: function(h, s, t) { mainWindow.openCommitDiff(h, s, t, true) }
                    onCommitDoubleClicked: function(h, s, t) { mainWindow.openCommitDiff(h, s, t, false) }
                    onCommitSplitRight: function(h, s, t) { mainWindow.splitCommitDiffRight(h, s, t) }

                    Behavior on Layout.preferredWidth {
                        enabled: !leftSash.dragging && !castorHeadlessCheck && !castorVerifyOffscreen
                        NumberAnimation {
                            duration: layoutStore.sidebarCollapsed ? Theme.motionSidebarCloseMs : Theme.motionSidebarOpenMs
                            easing.type: Easing.BezierSpline
                            easing.bezierCurve: layoutStore.sidebarCollapsed ? Theme.easeSnappyCloseCurve : Theme.easeOutExpoCurve
                        }
                    }
                }

                // Center recursive tab-group split area starting flush at y = 0
                Item {
                    id: workbenchHost
                    Layout.fillWidth: true
                    Layout.fillHeight: true

                    Rectangle { anchors.fill: parent; visible: !Theme.pure; color: Theme.centerBg; z: 0 }

                    SplitNodeView {
                        anchors.fill: parent
                        z: 1
                        nodeData: layoutStore.rootNode
                        zoomedGroupId: layoutStore.zoomedGroupId
                        dragHost: mainWindow
                        isTopEdge: true
                        isLeftEdge: true
                        isRightEdge: true
                    }

                    Item { id: paneStage; anchors.fill: parent; visible: false; z: Theme.zPanes }
                }

                RightSidebar {
                    id: rightSidebar
                    targetWidth: layoutStore.rightSidebarWidth
                    contextMenuHost: mainWindow
                    panelDragHost: mainWindow
                    enabled: layoutStore.rightSidebarOpen
                    Layout.minimumWidth: 0
                    Layout.preferredWidth: layoutStore.rightSidebarOpen ? layoutStore.rightSidebarWidth : 0
                    Layout.fillHeight: true
                    onOpenFolderRequested: mainWindow.openFolderAction()
                    onOpenSessionRequested: function(sessionId, title) { mainWindow.openOrFocusSession(sessionId, title) }
                    onRequestCreateWorkspace: mainWindow.openWorkspaceDialog("")
                    onRequestNewSession: function(projectId) { mainWindow.openProjectSessionDialog(projectId, "") }
                    onOpenSettingsRequested: mainWindow.settingsOpen = true
                    onWorkspaceSelected: function(wsId) { layoutStore.switchWorkspace(wsId) }
                    onRequestWorkspaceSettings: function(proj, ws, count) { workspaceSettingsDialog.openForWorkspace(proj, ws, count) }
                    onRequestDeleteWorkspace: function(proj, ws, count) { workspaceSettingsDialog.openDeleteConfirm(proj, ws, count) }
                    onRequestCreateWorkspaceInProject: function(pid) { createWorkspaceDialog.openForWorkspace("", pid) }
                    onFileActivated: function(title, path) { mainWindow.openFileFromSidebar(title, path, true) }
                    onFileDoubleClicked: function(title, path) { mainWindow.openFileFromSidebar(title, path, false) }
                    onOpenGitGraphRequested: mainWindow.openGitGraphTab()
                    onCommitActivated: function(h, s, t) { mainWindow.openCommitDiff(h, s, t, true) }
                    onCommitDoubleClicked: function(h, s, t) { mainWindow.openCommitDiff(h, s, t, false) }
                    onCommitSplitRight: function(h, s, t) { mainWindow.splitCommitDiffRight(h, s, t) }

                    Behavior on Layout.preferredWidth {
                        enabled: !rightSash.dragging && !castorHeadlessCheck && !castorVerifyOffscreen
                        NumberAnimation {
                            duration: layoutStore.rightSidebarOpen ? Theme.motionSidebarOpenMs : Theme.motionSidebarCloseMs
                            easing.type: Easing.BezierSpline
                            easing.bezierCurve: layoutStore.rightSidebarOpen ? Theme.easeOutExpoCurve : Theme.easeSnappyCloseCurve
                        }
                    }
                }
            }

            Loader {
                id: settingsLoader; objectName: "settings_view_loader"
                anchors.fill: parent; z: Theme.zPinnedChrome - 2
                active: mainWindow.settingsOpen || mainWindow.settingsProgress > 0.005
                visible: active && mainWindow.settingsProgress > 0.005
                opacity: mainWindow.settingsProgress
                scale: 0.975 + 0.025 * mainWindow.settingsProgress
                transform: Translate { y: Math.round((1.0 - mainWindow.settingsProgress) * 10 * Theme.uiScale) }
                source: "qrc:/qml/panels/SettingsView.qml"
                onLoaded: if (item) {
                    item.themeRevealHost = mainWindow
                    item.backRequested.connect(function() { mainWindow.settingsOpen = false })
                    item.installInTerminalRequested.connect(function(cmd) { mainWindow.settingsOpen = false; mainWindow.runCommandInTerminal(cmd) })
                    item.openDocsUrlRequested.connect(function(url) { mainWindow.settingsOpen = false; mainWindow.openBrowserTab(url, "") })
                }
            }

            // Pinned top-left cluster: logo and toggle hold fixed geometry on both sidebar states.
            CastorBrandChrome {
                id: leftPinnedCluster
                z: Theme.zPinnedChrome
                visible: !mainWindow.settingsOpen
                x: layoutStore.sidebarCollapsed ? Math.round(8 * Theme.uiScale) : Math.round(12 * Theme.uiScale)
                y: 0
                collapsed: layoutStore.sidebarCollapsed
                showTrailingDivider: false
                onToggleRequested: layoutStore.sidebarCollapsed = !layoutStore.sidebarCollapsed
            }

            // Single persistent top-right cluster (single symmetric PanelRight toggle + native Win11 captions).
            CastorWindowCaptions {
                id: windowCaptions
                z: Theme.zPinnedChrome
                hideSidebarToggle: mainWindow.settingsOpen
                anchors.top: parent.top
                anchors.right: parent.right
                height: Theme.topBarHeight
            }
        }

        // GPU frosted-glass backdrop blur rendered over the workbench whenever a modal dialog opens.
        MultiEffect {
            id: modalBlurOverlay
            objectName: "modal_blur_overlay"
            anchors.fill: shellContent
            source: shellContent
            z: Theme.zThemeReveal - 10
            visible: mainWindow.modalBlurProgress > 0.005
            autoPaddingEnabled: false
            blurEnabled: visible
            blurMax: 32
            blur: mainWindow.modalBlurProgress
            blurMultiplier: 0.78
            saturation: -0.08 * mainWindow.modalBlurProgress
            brightness: (Theme.dark ? -0.06 : -0.02) * mainWindow.modalBlurProgress
        }

        SidebarResizeSash {
            id: leftSash
            objectName: "sash_left_sidebar"
            accessibleLabel: "Resize Left Sidebar"
            coordinateRoot: windowRoot
            visible: !mainWindow.settingsOpen && !layoutStore.sidebarCollapsed && sidebar.width > 16
            x: sidebar.width - 4
            onDraggedTo: function(rootX) { layoutStore.sidebarWidth = Math.round(rootX) }
        }
        SidebarResizeSash {
            id: rightSash
            objectName: "sash_right_sidebar"
            accessibleLabel: "Resize Right Sidebar"
            coordinateRoot: windowRoot
            visible: !mainWindow.settingsOpen && layoutStore.rightSidebarOpen && rightSidebar.width > 16
            x: rightSidebar.x - 4
            onDraggedTo: function(rootX) { layoutStore.rightSidebarWidth = Math.round(windowRoot.width - rootX) }
        }

        NewTabPopover {
            id: newTabPopover
            onOpenTerminalRequested: function(gid) { layoutStore.openTab("terminal", "pwsh 7", "", "", agentBridge.workspacePath, gid || "") }
            onOpenBrowserRequested: function(gid) { mainWindow.openBrowserTab("", gid || "") }
            onOpenAgentRequested: function(provider, gid) { mainWindow.confirmWorkspaceLaunch("", gid || "", provider, "", "", "", "chat", "") }
            onSplitGroupRequested: function(gid, orientation) { layoutStore.splitGroupNewTab(gid || layoutStore.activeGroupId, orientation, "terminal", agentBridge.workspacePath) }
            onOpenGitViewRequested: { layoutStore.focusPanel("git"); agentBridge.refreshGitStatus() }
            onOpenFilesViewRequested: layoutStore.focusPanel("files")
            onOpenWorkspaceDialogRequested: function(gid) { mainWindow.openWorkspaceDialog(gid || "") }
            onOpenSettingsRequested: mainWindow.settingsOpen = true
        }

        CreateWorkspaceDialog {
            id: createWorkspaceDialog
            onOpenFolderRequested: mainWindow.openFolderAction()
            onCreateWorkspaceRequested: function(p, w, g, a, m, l, e, o) { mainWindow.confirmCreateWorkspace(p, w, g, a, m, l, e, o) }
            onLaunchRequested: function(p, g, a, m, l, e, o, s) { mainWindow.confirmWorkspaceLaunch(p, g, a, m, l, e, o, s) }
        }
        WorkspaceSettingsDialog { id: workspaceSettingsDialog }
        UnsavedChangesDialog {
            id: unsavedChangesDialog
            onSaveRequested: function(mode, targetTabId) {
                if (mode === "tab") { const pane = mainWindow.livePanes[targetTabId]; if (!pane || pane.saveDocument()) Qt.callLater(function() { layoutStore.closeTab(targetTabId) }); return }
                const dirty = mainWindow.collectDirtyTabs()
                for (let i = 0; i < dirty.length; ++i) { const pane = mainWindow.livePanes[dirty[i].tabId]; if (pane && !pane.saveDocument()) return }
                mainWindow.forceClosingWindow = true; Qt.callLater(function() { mainWindow.close() })
            }
            onDiscardRequested: function(mode, targetTabId) {
                if (mode === "tab") { layoutStore.setTabDirty(targetTabId, false); Qt.callLater(function() { layoutStore.closeTab(targetTabId) }); return }
                mainWindow.forceClosingWindow = true; Qt.callLater(function() { mainWindow.close() })
            }
        }
        CastorContextMenu { id: contextMenu }
        TabDragOverlay {
            anchors.fill: parent; z: Theme.zDragPreview
            dragActive: mainWindow.dragActive; hoveredGroupId: mainWindow.hoveredGroupId; hoveredZone: mainWindow.hoveredZone
            dropPreviewRect: mainWindow.dropPreviewRect; dragX: mainWindow.dragX; dragY: mainWindow.dragY
            dragIcon: mainWindow.dragIcon; dragTitle: mainWindow.dragTitle
        }
        Rectangle {
            objectName: "panel_drag_pill"; visible: mainWindow.panelDragActive; z: Theme.zDragPill
            x: Math.round(mainWindow.panelDragX + 12); y: Math.round(mainWindow.panelDragY - height * 0.5)
            width: Math.round(dragPillLabel.implicitWidth + 20 * Theme.uiScale); height: Math.round(28 * Theme.uiScale)
            radius: Theme.radiusControl; color: Theme.popoverBg; border.width: 1; border.color: Theme.borderStrong
            Text { id: dragPillLabel; anchors.centerIn: parent; text: mainWindow.panelDragLabel; font.family: Theme.uiFont; font.pixelSize: Theme.fontSm; color: Theme.textPrimary; renderType: Text.NativeRendering }
        }
        ThemeRevealOverlay { id: themeReveal; anchors.fill: parent; z: Theme.zThemeReveal; captureTarget: shellContent }
    }
}

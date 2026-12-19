import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Castor 1.0
import "components"
import "ui"
import "panels"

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

    // Persistent pane and splitter overlay pools mounted on workbenchHost so live terminals,
    // chats, and drag handles survive split-tree rebuilds without losing state or grab.
    property var groupRegistry: ({})
    property var livePanes: ({})
    property var splitterRegistry: ({})
    property var liveSplitHandles: ({})
    property bool syncScheduled: false

    // New-session Agent picker modal state
    property bool agentPickerOpen: false
    property string agentPickerProjectId: ""
    property string agentPickerGroupId: ""
    readonly property var agentCatalog: [
        { id: "codex", name: "OpenAI Codex", subtitle: "codex app-server", icon: "openai", colorKey: "openai" },
        { id: "claude", name: "Claude Code", subtitle: "claude code", icon: "claude", colorKey: "claude" },
        { id: "gemini", name: "Gemini CLI", subtitle: "gemini cli", icon: "gemini", colorKey: "gemini" }
    ]

    // Tab drag-to-split overlay state
    property bool dragActive: false
    property string dragTabId: ""
    property string dragTitle: ""
    property string dragIcon: "doc"
    property real dragX: 0
    property real dragY: 0
    property string hoveredGroupId: ""
    property string hoveredZone: ""
    property rect dropPreviewRect: Qt.rect(0, 0, 0, 0)
    property alias overlayRoot: windowRoot

    // ZenMode restore snapshot
    property bool zenMode: false
    property bool preZenSidebarCollapsed: false
    property bool preZenRightSidebarOpen: true

    function syncSkinState() {
        Theme.skin = layoutStore.skin
        Theme.terminalTheme = (layoutStore.terminalTheme !== undefined && layoutStore.terminalTheme.length > 0)
                              ? layoutStore.terminalTheme : "dark"
        Theme.uiScale = layoutStore.uiScale
        Theme.terminalScale = layoutStore.terminalScale
        Theme.chatScale = layoutStore.chatScale
        Theme.markdownScale = layoutStore.markdownScale
        Theme.codeScale = layoutStore.codeScale
        Theme.sidebarScale = layoutStore.sidebarScale
        Theme.uiFont = layoutStore.resolvedUiFont
        Theme.windowActive = windowHost.windowActive
        windowHost.darkMode = Theme.dark
        agentBridge.darkMode = Theme.dark
    }

    function isMarkdownFilePath(filePath) {
        if (!filePath) return false
        const lower = String(filePath).toLowerCase()
        return lower.endsWith(".md") || lower.endsWith(".markdown") || lower.endsWith(".mdx")
    }

    function handleScopedWheelZoom(steps, wx, wy) {
        if (steps === 0) return
        if (sidebar.visible) {
            const ls = windowRoot.mapToItem(sidebar, wx, wy)
            if (ls.x >= 0 && ls.x <= sidebar.width && ls.y >= 0 && ls.y <= sidebar.height) {
                layoutStore.adjustCategoryZoom("sidebar", steps)
                return
            }
        }
        if (rightSidebar.visible) {
            const rs = windowRoot.mapToItem(rightSidebar, wx, wy)
            if (rs.x >= 0 && rs.x <= rightSidebar.width && rs.y >= 0 && rs.y <= rightSidebar.height) {
                layoutStore.adjustCategoryZoom("sidebar", steps)
                return
            }
        }
        for (const tid in livePanes) {
            const pane = livePanes[tid]
            if (!pane || !pane.visible) continue
            const pt = windowRoot.mapToItem(pane, wx, wy)
            if (pt.x >= 0 && pt.x <= pane.width && pt.y >= 0 && pt.y <= pane.height) {
                const cat = pane.zoomCategory || ""
                if (cat.length > 0) {
                    layoutStore.adjustCategoryZoom(cat, steps)
                    return
                }
            }
        }
        layoutStore.adjustZoom(steps)
    }

    function resetAllZoom() {
        layoutStore.resetZoom()
        layoutStore.resetCategoryZoom("terminal")
        layoutStore.resetCategoryZoom("chat")
        layoutStore.resetCategoryZoom("markdown")
        layoutStore.resetCategoryZoom("code")
        layoutStore.resetCategoryZoom("sidebar")
    }

    function toggleZenMode() {
        if (!zenMode) {
            preZenSidebarCollapsed = layoutStore.sidebarCollapsed
            preZenRightSidebarOpen = layoutStore.rightSidebarOpen
            zenMode = true
            layoutStore.sidebarCollapsed = true
            layoutStore.rightSidebarOpen = false
        } else {
            zenMode = false
            layoutStore.sidebarCollapsed = preZenSidebarCollapsed
            layoutStore.rightSidebarOpen = preZenRightSidebarOpen
        }
    }

    function openFolderAction() {
        const picked = windowHost.pickFolderDialog(agentBridge.workspacePath)
        if (picked && picked.length > 0) {
            agentBridge.openProjectFolder(picked)
            layoutStore.rightSidebarOpen = true
        }
    }

    function openAgentPicker(projectId, targetGroupId) {
        if (agentBridge.projects.length === 0) {
            openFolderAction()
            if (agentBridge.projects.length === 0) return
        }
        agentPickerProjectId = projectId || ""
        agentPickerGroupId = targetGroupId || ""
        agentPickerOpen = true
    }

    function confirmAgentPick(provider) {
        const pid = agentPickerProjectId
        const gid = agentPickerGroupId
        agentPickerOpen = false
        const sid = agentBridge.startNewTask(pid, provider)
        if (sid && sid.length > 0) {
            layoutStore.openTab("chat", agentBridge.activeSessionTitle || provider, "", sid, agentBridge.workspacePath, gid)
        }
    }

    function registerGroup(groupId, groupItem, slotItem) {
        groupRegistry[groupId] = { group: groupItem, slot: slotItem }
        schedulePaneSync()
    }

    function unregisterGroup(groupId, groupItem) {
        if (groupRegistry[groupId] && groupRegistry[groupId].group === groupItem) {
            delete groupRegistry[groupId]
        }
        schedulePaneSync()
    }

    function registerSplitter(splitId, splitBox, nodeItem) {
        splitterRegistry[splitId] = { box: splitBox, node: nodeItem }
        schedulePaneSync()
    }

    function unregisterSplitter(splitId, splitBox) {
        if (splitterRegistry[splitId] && splitterRegistry[splitId].box === splitBox) {
            delete splitterRegistry[splitId]
        }
        schedulePaneSync()
    }

    function schedulePaneSync() {
        if (syncScheduled) return
        syncScheduled = true
        Qt.callLater(runPaneSync)
    }

    // Reconcile persistent live pane pool (create only newly opened tabs, destroy only closed tabs)
    // and align every visible pane's geometry strictly over its TabGroupView's contentSlot.
    function runPaneSync() {
        syncScheduled = false
        const tabs = layoutStore.allTabs || []
        const validIds = ({})

        // 1. Instantiate newly opened tabs on persistent paneStage (with initial slot dimensions when ready).
        for (let i = 0; i < tabs.length; ++i) {
            const meta = tabs[i]
            const tid = meta.id
            validIds[tid] = true
            if (!livePanes[tid]) {
                let comp = chatPaneComp
                let props = { paneId: tid, sessionId: meta.sessionId || "", zoomCategory: "chat" }
                if (meta.kind === "terminal") {
                    comp = termPaneComp
                    props = { paneId: tid, projectPath: meta.projectPath || "", zoomCategory: "terminal" }
                } else if (meta.kind === "markdown" || (meta.kind === "file" && isMarkdownFilePath(meta.filePath))) {
                    comp = filePaneComp
                    props = { paneId: tid, filePath: meta.filePath || "", zoomCategory: "markdown" }
                } else if (meta.kind === "file") {
                    comp = codePaneComp
                    props = { paneId: tid, filePath: meta.filePath || "", zoomCategory: "code" }
                }
                const initGid = layoutStore.groupIdForTab(tid)
                const initEntry = initGid ? groupRegistry[initGid] : null
                if (initEntry && initEntry.slot && initEntry.slot.width > 4 && initEntry.slot.height > 4) {
                    props.width = Math.round(initEntry.slot.width)
                    props.height = Math.round(initEntry.slot.height)
                }
                const obj = comp.createObject(paneStage, props)
                if (obj) {
                    if (meta.kind === "terminal") {
                        obj.titleUpdated.connect(function(newTitle) {
                            layoutStore.updateTabTitle(tid, newTitle)
                        })
                    }
                    livePanes[tid] = obj
                }
            }
            if (meta.kind === "chat" && meta.sessionId && meta.sessionId.length > 0) {
                const gid = layoutStore.groupIdForTab(tid)
                if (gid === layoutStore.activeGroupId && layoutStore.isTabActiveInItsGroup(tid)
                    && meta.sessionId !== agentBridge.activeSessionId) {
                    agentBridge.selectSession(meta.sessionId)
                }
            }
        }

        // 2. Destroy only tabs that were explicitly closed
        for (const existingId in livePanes) {
            if (!validIds[existingId]) {
                const dead = livePanes[existingId]
                delete livePanes[existingId]
                if (dead) dead.destroy()
            }
        }

        // 3. Position active panes strictly onto their TabGroupView contentSlot bounds
        for (const tid in livePanes) {
            const pane = livePanes[tid]
            if (!pane) continue
            const gid = layoutStore.groupIdForTab(tid)
            const active = layoutStore.isTabActiveInItsGroup(tid)
            const entry = gid ? groupRegistry[gid] : null
            if (pane.isActivePane !== undefined) {
                pane.isActivePane = (gid === layoutStore.activeGroupId && active)
            }
            if (active && entry && entry.slot && entry.group && entry.group.visible &&
                entry.slot.width > 4 && entry.slot.height > 4) {
                const pt = entry.slot.mapToItem(paneStage, 0, 0)
                pane.x = Math.round(pt.x)
                pane.y = Math.round(pt.y)
                pane.width = Math.round(entry.slot.width)
                pane.height = Math.round(entry.slot.height)
                pane.visible = true
            } else {
                pane.visible = false
            }
        }

        // 4. Reconcile unobstructed 10px split-divider drag handles above paneStage (z: 12)
        for (const sid in liveSplitHandles) {
            if (!splitterRegistry[sid]) {
                const deadHandle = liveSplitHandles[sid]
                delete liveSplitHandles[sid]
                if (deadHandle) deadHandle.destroy()
            }
        }
        for (const sid in splitterRegistry) {
            const entry = splitterRegistry[sid]
            let handle = liveSplitHandles[sid]
            if (!handle && entry && entry.box && entry.node) {
                handle = splitHandleComp.createObject(splitterOverlay, {
                    splitId: sid,
                    splitBox: entry.box,
                    nodeItem: entry.node
                })
                if (handle) {
                    liveSplitHandles[sid] = handle
                }
            }
            if (!handle) continue
            if (entry && entry.box && entry.node && entry.box.visible &&
                entry.box.width > 20 && entry.box.height > 20) {
                handle.splitBox = entry.box
                handle.nodeItem = entry.node
                const pt = entry.box.mapToItem(splitterOverlay, 0, 0)
                if (entry.node.isHorizontal) {
                    handle.x = Math.round(pt.x + entry.box.firstSize - 5)
                    handle.y = Math.round(pt.y)
                    handle.width = 10
                    handle.height = Math.round(entry.box.height)
                } else {
                    handle.x = Math.round(pt.x)
                    handle.y = Math.round(pt.y + entry.box.firstSize - 5)
                    handle.width = Math.round(entry.box.width)
                    handle.height = 10
                }
                handle.visible = true
            } else {
                handle.visible = false
            }
        }
    }

    function beginTabDrag(tabId, title, icon, wx, wy) {
        dragTabId = tabId
        dragTitle = title
        dragIcon = icon
        dragX = wx
        dragY = wy
        dragActive = true
        updateTabDrag(wx, wy)
    }

    function updateTabDrag(wx, wy) {
        dragX = wx
        dragY = wy
        let hitGroup = ""
        let hitZone = ""
        let preview = Qt.rect(0, 0, 0, 0)

        for (const gid in groupRegistry) {
            const entry = groupRegistry[gid]
            if (!entry || !entry.group || !entry.group.visible) continue
            const g = entry.group
            const pt = windowRoot.mapToItem(g, wx, wy)
            if (pt.x >= 0 && pt.x <= g.width && pt.y >= 0 && pt.y <= g.height) {
                hitGroup = gid
                const rx = pt.x / Math.max(1, g.width)
                const ry = (pt.y - Theme.tabBarHeight) / Math.max(1, g.height - Theme.tabBarHeight)
                if (pt.y <= Theme.tabBarHeight) {
                    hitZone = "center"
                } else if (rx < 0.26) {
                    hitZone = "left"
                } else if (rx > 0.74) {
                    hitZone = "right"
                } else if (ry < 0.25) {
                    hitZone = "top"
                } else if (ry > 0.75) {
                    hitZone = "bottom"
                } else {
                    hitZone = "center"
                }

                const gPos = g.mapToItem(windowRoot, 0, Theme.tabBarHeight)
                const gw = g.width
                const gh = Math.max(40, g.height - Theme.tabBarHeight)
                if (hitZone === "left") preview = Qt.rect(gPos.x + 4, gPos.y + 4, gw * 0.5 - 6, gh - 8)
                else if (hitZone === "right") preview = Qt.rect(gPos.x + gw * 0.5 + 2, gPos.y + 4, gw * 0.5 - 6, gh - 8)
                else if (hitZone === "top") preview = Qt.rect(gPos.x + 4, gPos.y + 4, gw - 8, gh * 0.5 - 6)
                else if (hitZone === "bottom") preview = Qt.rect(gPos.x + 4, gPos.y + gh * 0.5 + 2, gw - 8, gh * 0.5 - 6)
                else preview = Qt.rect(gPos.x + 4, gPos.y + 4, gw - 8, gh - 8)
                break
            }
        }
        hoveredGroupId = hitGroup
        hoveredZone = hitZone
        dropPreviewRect = preview
    }

    function endTabDrag() {
        const tid = dragTabId
        const gid = hoveredGroupId
        const zone = hoveredZone
        dragActive = false
        dragTabId = ""
        hoveredGroupId = ""
        hoveredZone = ""
        if (tid.length > 0 && gid.length > 0 && zone.length > 0) {
            // Defer tree mutation until MouseArea::onReleased unwinds so the active MouseArea is not destroyed mid-handler.
            Qt.callLater(function() {
                layoutStore.moveOrSplitTab(tid, gid, zone)
            })
        }
    }

    function cancelTabDrag() {
        dragActive = false
        dragTabId = ""
        hoveredGroupId = ""
        hoveredZone = ""
    }

    Component.onCompleted: {
        // WindowHost::attachWindow centers normal windows on the single primary monitor.
        if (!castorHeadlessCheck && castorVerifyOffscreen) {
            width = 1440
            height = 880
            x = -3200
            y = 100
        }
        syncSkinState()
        schedulePaneSync()
    }

    onWidthChanged: schedulePaneSync()
    onHeightChanged: schedulePaneSync()

    Connections {
        target: layoutStore
        function onSkinChanged() { mainWindow.syncSkinState() }
        function onUiFontChanged() { Theme.uiFont = layoutStore.resolvedUiFont }
        function onUiScaleChanged() {
            Theme.uiScale = layoutStore.uiScale
            mainWindow.schedulePaneSync()
        }
        function onCategoryScalesChanged() {
            Theme.terminalScale = layoutStore.terminalScale
            Theme.chatScale = layoutStore.chatScale
            Theme.markdownScale = layoutStore.markdownScale
            Theme.codeScale = layoutStore.codeScale
            Theme.sidebarScale = layoutStore.sidebarScale
        }
        function onSidebarChanged() { mainWindow.schedulePaneSync() }
        function onLayoutChanged() { mainWindow.schedulePaneSync() }
        function onAllTabsChanged() { mainWindow.schedulePaneSync() }
    }

    Connections {
        target: windowHost
        function onWindowActiveChanged() { Theme.windowActive = windowHost.windowActive }
        function onScopedWheelZoomRequested(steps, x, y) { mainWindow.handleScopedWheelZoom(steps, x, y) }
    }

    Connections {
        target: layoutStore
        ignoreUnknownSignals: true
        function onTerminalThemeChanged() { mainWindow.syncSkinState() }
    }

    // Global keyboard shortcuts (skin, left/right sidebars, ZenMode, Ctrl +/-/0 zoom)
    Shortcut { context: Qt.ApplicationShortcut; sequences: ["Ctrl+T"]; onActivated: layoutStore.cycleSkin() }
    Shortcut { context: Qt.ApplicationShortcut; sequences: ["Ctrl+B"]; onActivated: layoutStore.sidebarCollapsed = !layoutStore.sidebarCollapsed }
    Shortcut { context: Qt.ApplicationShortcut; sequences: ["Ctrl+Alt+B", "Ctrl+Shift+E"]; onActivated: layoutStore.rightSidebarOpen = !layoutStore.rightSidebarOpen }
    Shortcut { context: Qt.ApplicationShortcut; sequences: ["Ctrl+Shift+Z"]; onActivated: mainWindow.toggleZenMode() }
    Shortcut { context: Qt.ApplicationShortcut; sequences: ["Ctrl+=", "Ctrl++"]; onActivated: layoutStore.zoomIn() }
    Shortcut { context: Qt.ApplicationShortcut; sequences: ["Ctrl+-"]; onActivated: layoutStore.zoomOut() }
    Shortcut { context: Qt.ApplicationShortcut; sequences: ["Ctrl+0"]; onActivated: mainWindow.resetAllZoom() }

    Component { id: termPaneComp; TerminalPane {} }
    Component { id: chatPaneComp; AgentChatPane {} }
    Component { id: filePaneComp; MarkdownPane {} }
    Component { id: codePaneComp; CodeViewerPane {} }

    Component {
        id: splitHandleComp
        Item {
            id: splitHandle
            property string splitId: ""
            property var splitBox: null
            property var nodeItem: null
            readonly property bool isHorizontal: Boolean(nodeItem && nodeItem.isHorizontal)

            objectName: "split_handle_" + splitId
            Accessible.role: Accessible.Separator
            Accessible.name: "Resize Split " + splitId

            Rectangle {
                visible: overlayMa.containsMouse || overlayMa.pressed
                anchors.centerIn: parent
                width: splitHandle.isHorizontal ? 2 : parent.width
                height: splitHandle.isHorizontal ? parent.height : 2
                color: overlayMa.pressed ? Theme.accent : Theme.borderStrong
            }

            MouseArea {
                id: overlayMa
                anchors.fill: parent
                hoverEnabled: true
                preventStealing: true
                cursorShape: splitHandle.isHorizontal ? Qt.SplitHCursor : Qt.SplitVCursor

                onContainsMouseChanged: {
                    if (splitHandle.nodeItem) splitHandle.nodeItem.splitterHovered = containsMouse
                }
                onPressedChanged: {
                    if (splitHandle.nodeItem) splitHandle.nodeItem.splitterPressed = pressed
                }
                onPositionChanged: function(mouse) {
                    if (!(mouse.buttons & Qt.LeftButton) || !splitHandle.splitBox || !splitHandle.nodeItem) return
                    const pt = overlayMa.mapToItem(splitHandle.splitBox, mouse.x, mouse.y)
                    const total = Math.max(1, (splitHandle.isHorizontal ? splitHandle.splitBox.width : splitHandle.splitBox.height) - 1)
                    const next = (splitHandle.isHorizontal ? pt.x : pt.y) / total
                    splitHandle.nodeItem.liveRatio = Math.max(0.15, Math.min(0.85, next))
                    mainWindow.schedulePaneSync()
                }
                onReleased: {
                    if (splitHandle.splitId.length > 0 && splitHandle.nodeItem) {
                        layoutStore.setSplitRatio(splitHandle.splitId, splitHandle.nodeItem.liveRatio)
                    }
                }
            }
        }
    }

    Item {
        id: windowRoot
        objectName: "window_root"
        anchors.fill: parent
        focus: true

        Keys.onPressed: function(ev) {
            if (mainWindow.agentPickerOpen && ev.key === Qt.Key_Escape) {
                mainWindow.agentPickerOpen = false
                ev.accepted = true
                return
            }
            const ctrl = (ev.modifiers & Qt.ControlModifier) !== 0
            const shift = (ev.modifiers & Qt.ShiftModifier) !== 0
            const alt = (ev.modifiers & Qt.AltModifier) !== 0
            if (ctrl && shift && !alt && ev.key === Qt.Key_Z) {
                mainWindow.toggleZenMode()
                ev.accepted = true
            } else if (ctrl && !shift && !alt && ev.key === Qt.Key_B) {
                layoutStore.sidebarCollapsed = !layoutStore.sidebarCollapsed
                ev.accepted = true
            } else if (ctrl && ((alt && !shift && ev.key === Qt.Key_B) || (shift && !alt && ev.key === Qt.Key_E))) {
                layoutStore.rightSidebarOpen = !layoutStore.rightSidebarOpen
                ev.accepted = true
            } else if (ctrl && !shift && !alt && ev.key === Qt.Key_T) {
                layoutStore.cycleSkin()
                ev.accepted = true
            } else if (ctrl && (ev.key === Qt.Key_Equal || ev.key === Qt.Key_Plus)) {
                layoutStore.zoomIn()
                ev.accepted = true
            } else if (ctrl && ev.key === Qt.Key_Minus) {
                layoutStore.zoomOut()
                ev.accepted = true
            } else if (ctrl && ev.key === Qt.Key_0) {
                mainWindow.resetAllZoom()
                ev.accepted = true
            }
        }

        // Main 3-zone desktop shell: Left Sidebar | Recursive Tab-Group Workbench | Collapsible Right Sidebar
        RowLayout {
            anchors.fill: parent
            spacing: 0

            Sidebar {
                id: sidebar
                Layout.preferredWidth: layoutStore.sidebarCollapsed ? 0 : layoutStore.sidebarWidth
                Layout.fillHeight: true
                visible: !layoutStore.sidebarCollapsed
                onToggleCollapseRequested: layoutStore.sidebarCollapsed = true
                onOpenFolderRequested: mainWindow.openFolderAction()
                onOpenSessionRequested: function(sessionId, title) {
                    layoutStore.openTab("chat", title, "", sessionId, agentBridge.workspacePath)
                }
                onRequestNewSession: function(projectId) {
                    mainWindow.openAgentPicker(projectId, "")
                }
            }

            // Center recursive tab-group split area starting flush at y = 0 (single unified top tab strip)
            Item {
                id: workbenchHost
                Layout.fillWidth: true
                Layout.fillHeight: true
                onWidthChanged: mainWindow.schedulePaneSync()
                onHeightChanged: mainWindow.schedulePaneSync()

                SplitNodeView {
                    anchors.fill: parent
                    z: 1
                    nodeData: layoutStore.rootNode
                    dragHost: mainWindow
                    isTopEdge: true
                    isLeftEdge: true
                    isRightEdge: true
                }

                // Persistent stage owning ALL live Terminal/Chat/Markdown panes cleanly above slots
                Item {
                    id: paneStage
                    anchors.fill: parent
                    z: 5
                }

                // Unobstructed 10px split-divider drag handles stacked above live panes
                Item {
                    id: splitterOverlay
                    anchors.fill: parent
                    z: 12
                }
            }

            RightSidebar {
                id: rightSidebar
                visible: layoutStore.rightSidebarOpen
                Layout.preferredWidth: layoutStore.rightSidebarOpen ? layoutStore.rightSidebarWidth : 0
                Layout.fillHeight: true
                onFileActivated: function(title, path) {
                    layoutStore.openTab("file", title, path, "", agentBridge.workspacePath)
                }
                onCloseRequested: layoutStore.rightSidebarOpen = false
            }
        }

        // Left sidebar 8px draggable resize sash stacked above live panes
        Item {
            id: leftSidebarSash
            objectName: "sash_left_sidebar"
            visible: !layoutStore.sidebarCollapsed
            z: 30
            x: sidebar.width - 4
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            width: 8
            Accessible.role: Accessible.Separator
            Accessible.name: "Resize Left Sidebar"

            Rectangle {
                visible: leftSashMa.containsMouse || leftSashMa.pressed
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                width: 2
                color: leftSashMa.pressed ? Theme.accent : Theme.borderStrong
            }

            MouseArea {
                id: leftSashMa
                anchors.fill: parent
                hoverEnabled: true
                preventStealing: true
                cursorShape: Qt.SplitHCursor
                onPositionChanged: function(mouse) {
                    if (!(mouse.buttons & Qt.LeftButton)) return
                    const pt = leftSashMa.mapToItem(windowRoot, mouse.x, mouse.y)
                    layoutStore.sidebarWidth = Math.round(pt.x)
                    mainWindow.schedulePaneSync()
                }
            }
        }

        // Right sidebar 8px draggable resize sash stacked above live panes
        Item {
            id: rightSidebarSash
            objectName: "sash_right_sidebar"
            visible: layoutStore.rightSidebarOpen
            z: 30
            x: rightSidebar.x - 4
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            width: 8
            Accessible.role: Accessible.Separator
            Accessible.name: "Resize Right Sidebar"

            Rectangle {
                visible: rightSashMa.containsMouse || rightSashMa.pressed
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                width: 2
                color: rightSashMa.pressed ? Theme.accent : Theme.borderStrong
            }

            MouseArea {
                id: rightSashMa
                anchors.fill: parent
                hoverEnabled: true
                preventStealing: true
                cursorShape: Qt.SplitHCursor
                onPositionChanged: function(mouse) {
                    if (!(mouse.buttons & Qt.LeftButton)) return
                    const pt = rightSashMa.mapToItem(windowRoot, mouse.x, mouse.y)
                    layoutStore.rightSidebarWidth = Math.round(windowRoot.width - pt.x)
                    mainWindow.schedulePaneSync()
                }
            }
        }

        // Top-level new-session Agent Picker modal overlay
        Rectangle {
            id: agentPickerBackdrop
            objectName: "agent_picker_backdrop"
            visible: mainWindow.agentPickerOpen
            anchors.fill: parent
            z: 175
            color: Theme.modalScrim
            Accessible.role: Accessible.Button
            Accessible.name: "Dismiss Agent Picker"

            MouseArea {
                anchors.fill: parent
                onClicked: mainWindow.agentPickerOpen = false
            }

            Rectangle {
                id: agentPickerCard
                objectName: "agent_picker_popup"
                anchors.centerIn: parent
                width: Math.min(windowRoot.width - Math.round(48 * Theme.uiScale), Math.round(336 * Theme.uiScale))
                height: pickerCol.implicitHeight + Math.round(24 * Theme.uiScale)
                radius: Theme.radiusCard
                color: Theme.popoverBg
                border.width: 1
                border.color: Theme.borderStrong

                MouseArea {
                    anchors.fill: parent
                    onPressed: function(mouse) { mouse.accepted = true }
                }

                ColumnLayout {
                    id: pickerCol
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.margins: Math.round(12 * Theme.uiScale)
                    spacing: Math.round(8 * Theme.uiScale)

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: Math.round(6 * Theme.uiScale)

                        Text {
                            Layout.fillWidth: true
                            text: "选择 Agent"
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
                            onClicked: mainWindow.agentPickerOpen = false
                        }
                    }

                    CastorDivider { Layout.fillWidth: true }

                    Repeater {
                        model: mainWindow.agentCatalog
                        delegate: Rectangle {
                            required property var modelData
                            objectName: "btn_pick_agent_" + modelData.id
                            Accessible.role: Accessible.Button
                            Accessible.name: "New " + modelData.name + " Session"
                            Layout.fillWidth: true
                            implicitHeight: Math.round(44 * Theme.uiScale)
                            radius: Theme.radiusControl
                            color: pickRowMa.containsMouse ? Theme.sidebarHover : "transparent"
                            border.width: 1
                            border.color: pickRowMa.containsMouse ? Theme.borderStrong : "transparent"

                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: Math.round(10 * Theme.uiScale)
                                anchors.rightMargin: Math.round(10 * Theme.uiScale)
                                spacing: Math.round(10 * Theme.uiScale)

                                VectorIcon {
                                    width: Math.round(18 * Theme.uiScale)
                                    height: Math.round(18 * Theme.uiScale)
                                    name: modelData.icon
                                    color: modelData.colorKey === "claude"
                                           ? Theme.vendorClaude
                                           : (modelData.colorKey === "gemini" ? Theme.vendorGemini : Theme.vendorOpenAI)
                                }

                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: 1

                                    Text {
                                        Layout.fillWidth: true
                                        text: modelData.name
                                        font.family: Theme.uiFont
                                        font.pixelSize: Theme.fontSm
                                        font.weight: Font.Medium
                                        color: Theme.textPrimary
                                        elide: Text.ElideRight
                                        renderType: Text.NativeRendering
                                    }

                                    Text {
                                        Layout.fillWidth: true
                                        text: modelData.subtitle
                                        font.family: terminalPrefs.fontFamily
                                        font.pixelSize: Theme.fontXs
                                        color: Theme.textMuted
                                        elide: Text.ElideRight
                                        renderType: Text.NativeRendering
                                    }
                                }

                                VectorIcon {
                                    width: Math.round(12 * Theme.uiScale)
                                    height: Math.round(12 * Theme.uiScale)
                                    name: "chevronRight"
                                    color: Theme.textMuted
                                }
                            }

                            MouseArea {
                                id: pickRowMa
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: mainWindow.confirmAgentPick(modelData.id)
                            }
                        }
                    }
                }
            }
        }

        // Top-level drag-to-split drop-zone preview rendered above live panes during tab drag
        Rectangle {
            visible: mainWindow.dragActive && mainWindow.hoveredGroupId.length > 0 && mainWindow.dropPreviewRect.width > 10
            z: 150
            x: Math.round(mainWindow.dropPreviewRect.x)
            y: Math.round(mainWindow.dropPreviewRect.y)
            width: Math.round(mainWindow.dropPreviewRect.width)
            height: Math.round(mainWindow.dropPreviewRect.height)
            radius: Theme.radiusControl
            color: Theme.dropOverlayFill
            border.width: 2
            border.color: Theme.dropOverlayBorder
        }

        // Floating translucent tab pill while dragging
        Rectangle {
            visible: mainWindow.dragActive
            z: 200
            x: Math.round(mainWindow.dragX - width * 0.5)
            y: Math.round(mainWindow.dragY - height * 0.5)
            width: dragRow.implicitWidth + Math.round(20 * Theme.uiScale)
            height: Math.round(30 * Theme.uiScale)
            radius: Theme.radiusControl
            color: Theme.popoverBg
            border.width: 1
            border.color: Theme.accent
            opacity: 0.94

            RowLayout {
                id: dragRow
                anchors.centerIn: parent
                spacing: 6

                VectorIcon {
                    width: Math.round(13 * Theme.uiScale)
                    height: Math.round(13 * Theme.uiScale)
                    name: mainWindow.dragIcon
                    color: Theme.textPrimary
                }

                Text {
                    text: mainWindow.dragTitle
                    font.family: Theme.uiFont
                    font.pixelSize: Theme.fontSm
                    font.weight: Font.Medium
                    color: Theme.textPrimary
                    renderType: Text.NativeRendering
                }
            }
        }
    }
}

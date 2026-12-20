import QtQuick
import QtQuick.Layouts
import Castor 1.0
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

    // New-session Agent picker target metadata
    property string agentPickerProjectId: ""
    property string agentPickerGroupId: ""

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

    // Dynamic top-bar insets so top-edge TabGroupViews yield smoothly to pinned corner chrome
    readonly property int topLeftTabInset: Math.max(
        0, Math.round(leftPinnedCluster.x + leftPinnedCluster.width + Math.round(6 * Theme.uiScale) - sidebar.width)
    )
    readonly property int topRightTabInset: Math.max(
        0, Math.round(windowCaptions.width + Math.round(4 * Theme.uiScale) - rightSidebar.width)
    )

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
        Theme.monoFont = terminalPrefs.fontFamily
        Theme.windowActive = windowHost.windowActive
        windowHost.darkMode = Theme.dark
        agentBridge.darkMode = Theme.dark
    }

    function requestSkinChange(skinId, px, py) {
        if (layoutStore.skin === skinId) return
        if (castorHeadlessCheck || castorVerifyOffscreen) {
            layoutStore.skin = skinId
            return
        }
        themeReveal.startReveal(px, py, function() { layoutStore.skin = skinId })
    }

    function requestCycleSkin(px, py) {
        if (castorHeadlessCheck || castorVerifyOffscreen) {
            layoutStore.cycleSkin()
            return
        }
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
            layoutStore.adjustCategoryZoom("sidebar", steps)
            return
        }
        for (const tid in livePanes) {
            const pane = livePanes[tid]
            if (hitTestItem(pane, wx, wy) && pane.zoomCategory && pane.zoomCategory.length > 0) {
                layoutStore.adjustCategoryZoom(pane.zoomCategory, steps)
                return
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

    function openNewTabMenu(anchorItem, targetGroupId) {
        newTabPopover.openAnchored(anchorItem, windowRoot, targetGroupId || "")
    }

    function openAgentPicker(projectId, targetGroupId) {
        agentPickerProjectId = projectId || ""
        agentPickerGroupId = targetGroupId || ""
        createWorkspaceDialog.openFor(agentPickerProjectId, agentPickerGroupId)
    }

    function confirmWorkspaceLaunch(pid, gid, agentId, modelId, openMode, wsTitle) {
        if (openMode === "terminal" || agentId === "terminal") {
            const title = (wsTitle && wsTitle.length > 0) ? wsTitle : "pwsh 7"
            layoutStore.openTab("terminal", title, "", "", agentBridge.workspacePath, gid || "")
            return
        }
        if (agentBridge.projects.length === 0) {
            openFolderAction()
            if (agentBridge.projects.length === 0) return
        }
        if (modelId && modelId.length > 0) {
            agentBridge.activeModel = modelId
        }
        const sid = agentBridge.startNewTask(pid || "", agentId || "codex")
        if (sid && sid.length > 0) {
            const tabTitle = (wsTitle && wsTitle.length > 0)
                             ? wsTitle
                             : (agentBridge.activeSessionTitle || agentId || "chat")
            layoutStore.openTab("chat", tabTitle, "", sid, agentBridge.workspacePath, gid || "")
        }
    }

    function registerGroup(groupId, groupItem, slotItem) {
        groupRegistry[groupId] = { group: groupItem, slot: slotItem }
        schedulePaneSync()
    }
    function unregisterGroup(groupId, groupItem) {
        if (groupRegistry[groupId] && groupRegistry[groupId].group === groupItem) delete groupRegistry[groupId]
        schedulePaneSync()
    }
    function registerSplitter(splitId, splitBox, nodeItem) {
        splitterRegistry[splitId] = { box: splitBox, node: nodeItem }
        schedulePaneSync()
    }
    function unregisterSplitter(splitId, splitBox) {
        if (splitterRegistry[splitId] && splitterRegistry[splitId].box === splitBox) delete splitterRegistry[splitId]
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

        for (const existingId in livePanes) {
            if (!validIds[existingId]) {
                const dead = livePanes[existingId]
                delete livePanes[existingId]
                if (dead) dead.destroy()
            }
        }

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
                if (handle) liveSplitHandles[sid] = handle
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
                if (pt.y <= Theme.tabBarHeight) hitZone = "center"
                else if (rx < 0.26) hitZone = "left"
                else if (rx > 0.74) hitZone = "right"
                else if (ry < 0.25) hitZone = "top"
                else if (ry > 0.75) hitZone = "bottom"
                else hitZone = "center"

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
        cancelTabDrag()
        if (tid.length > 0 && gid.length > 0 && zone.length > 0) {
            Qt.callLater(function() { layoutStore.moveOrSplitTab(tid, gid, zone) })
        }
    }

    function cancelTabDrag() {
        dragActive = false
        dragTabId = ""
        hoveredGroupId = ""
        hoveredZone = ""
    }

    Component.onCompleted: {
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
        ignoreUnknownSignals: true
        function onSkinChanged() { mainWindow.syncSkinState() }
        function onTerminalThemeChanged() { mainWindow.syncSkinState() }
        function onUiFontChanged() { Theme.uiFont = layoutStore.resolvedUiFont }
        function onUiScaleChanged() {
            Theme.uiScale = layoutStore.uiScale
            mainWindow.schedulePaneSync()
        }
        function onCategoryScalesChanged() { mainWindow.syncSkinState() }
        function onSidebarChanged() { mainWindow.schedulePaneSync() }
        function onLayoutChanged() { mainWindow.schedulePaneSync() }
        function onAllTabsChanged() { mainWindow.schedulePaneSync() }
    }

    Connections {
        target: terminalPrefs
        ignoreUnknownSignals: true
        function onFontFamilyChanged() { Theme.monoFont = terminalPrefs.fontFamily }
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
            const ctrl = (ev.modifiers & Qt.ControlModifier) !== 0
            const shift = (ev.modifiers & Qt.ShiftModifier) !== 0
            const alt = (ev.modifiers & Qt.AltModifier) !== 0
            if (ctrl && shift && !alt && ev.key === Qt.Key_Z) { mainWindow.toggleZenMode(); ev.accepted = true }
            else if (ctrl && !shift && !alt && ev.key === Qt.Key_B) { layoutStore.sidebarCollapsed = !layoutStore.sidebarCollapsed; ev.accepted = true }
            else if (ctrl && ((alt && !shift && ev.key === Qt.Key_B) || (shift && !alt && ev.key === Qt.Key_E))) { layoutStore.rightSidebarOpen = !layoutStore.rightSidebarOpen; ev.accepted = true }
            else if (ctrl && !shift && !alt && ev.key === Qt.Key_T) { mainWindow.requestCycleSkin(windowRoot.width * 0.5, windowRoot.height * 0.5); ev.accepted = true }
            else if (ctrl && (ev.key === Qt.Key_Equal || ev.key === Qt.Key_Plus)) { layoutStore.zoomIn(); ev.accepted = true }
            else if (ctrl && ev.key === Qt.Key_Minus) { layoutStore.zoomOut(); ev.accepted = true }
            else if (ctrl && ev.key === Qt.Key_0) { mainWindow.resetAllZoom(); ev.accepted = true }
        }

        // Capturable desktop shell content layer (snapshot source for ThemeRevealOverlay)
        Item {
            id: shellContent
            anchors.fill: parent

            // Main 3-zone desktop shell: Left Sidebar | Recursive Tab-Group Workbench | Secondary Sidebar
            RowLayout {
                anchors.fill: parent
                spacing: 0

                Sidebar {
                    id: sidebar
                    targetWidth: layoutStore.sidebarWidth
                    themeRevealHost: mainWindow
                    Layout.minimumWidth: 0
                    Layout.preferredWidth: layoutStore.sidebarCollapsed ? 0 : layoutStore.sidebarWidth
                    Layout.fillHeight: true
                    enabled: !layoutStore.sidebarCollapsed
                    onWidthChanged: mainWindow.schedulePaneSync()
                    onOpenFolderRequested: mainWindow.openFolderAction()
                    onOpenSessionRequested: function(sessionId, title) {
                        layoutStore.openTab("chat", title, "", sessionId, agentBridge.workspacePath)
                    }
                    onRequestNewSession: function(projectId) {
                        mainWindow.openAgentPicker(projectId, "")
                    }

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
                    onXChanged: mainWindow.schedulePaneSync()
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

                    Item {
                        id: paneStage
                        anchors.fill: parent
                        z: Theme.zPanes
                    }

                    Item {
                        id: splitterOverlay
                        anchors.fill: parent
                        z: Theme.zSplitters
                    }
                }

                RightSidebar {
                    id: rightSidebar
                    targetWidth: layoutStore.rightSidebarWidth
                    enabled: layoutStore.rightSidebarOpen
                    Layout.minimumWidth: 0
                    Layout.preferredWidth: layoutStore.rightSidebarOpen ? layoutStore.rightSidebarWidth : 0
                    Layout.fillHeight: true
                    onWidthChanged: mainWindow.schedulePaneSync()
                    onFileActivated: function(title, path) {
                        layoutStore.openTab("file", title, path, "", agentBridge.workspacePath)
                    }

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

            // Pinned top-left cluster: [Logo Castor] tucks away on collapse, leaving [PanelLeft] pinned cleanly.
            CastorBrandChrome {
                id: leftPinnedCluster
                z: Theme.zPinnedChrome
                x: layoutStore.sidebarCollapsed ? Math.round(6 * Theme.uiScale) : Math.round(12 * Theme.uiScale)
                y: 0
                collapsed: layoutStore.sidebarCollapsed
                showTrailingDivider: mainWindow.topLeftTabInset > 4
                animate: !castorHeadlessCheck && !castorVerifyOffscreen
                onToggleRequested: layoutStore.sidebarCollapsed = !layoutStore.sidebarCollapsed

                Behavior on x {
                    enabled: !castorHeadlessCheck && !castorVerifyOffscreen
                    NumberAnimation {
                        duration: layoutStore.sidebarCollapsed ? Theme.motionSidebarCloseMs : Theme.motionSidebarOpenMs
                        easing.type: Easing.BezierSpline
                        easing.bezierCurve: layoutStore.sidebarCollapsed ? Theme.easeSnappyCloseCurve : Theme.easeOutExpoCurve
                    }
                }
            }

            // Single persistent top-right cluster (single symmetric PanelRight toggle + native Win11 captions).
            CastorWindowCaptions {
                id: windowCaptions
                z: Theme.zPinnedChrome
                anchors.top: parent.top
                anchors.right: parent.right
                height: Theme.topBarHeight
            }
        }

        component SidebarResizeSash: Item {
            id: sashRoot
            property string accessibleLabel: ""
            readonly property bool dragging: sashMa.pressed
            signal draggedTo(real rootX)

            z: Theme.zSashes
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            width: 8
            Accessible.role: Accessible.Separator
            Accessible.name: sashRoot.accessibleLabel

            Rectangle {
                visible: sashMa.containsMouse || sashMa.pressed
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                width: 2
                color: sashMa.pressed ? Theme.accent : Theme.borderStrong
            }

            MouseArea {
                id: sashMa
                anchors.fill: parent
                hoverEnabled: true
                preventStealing: true
                cursorShape: Qt.SplitHCursor
                onPositionChanged: function(mouse) {
                    if (!(mouse.buttons & Qt.LeftButton)) return
                    const pt = sashMa.mapToItem(windowRoot, mouse.x, mouse.y)
                    sashRoot.draggedTo(pt.x)
                    mainWindow.schedulePaneSync()
                }
            }
        }

        SidebarResizeSash {
            id: leftSash
            objectName: "sash_left_sidebar"
            accessibleLabel: "Resize Left Sidebar"
            visible: !layoutStore.sidebarCollapsed && sidebar.width > 16
            x: sidebar.width - 4
            onDraggedTo: function(rootX) { layoutStore.sidebarWidth = Math.round(rootX) }
        }

        SidebarResizeSash {
            id: rightSash
            objectName: "sash_right_sidebar"
            accessibleLabel: "Resize Right Sidebar"
            visible: layoutStore.rightSidebarOpen && rightSidebar.width > 16
            x: rightSidebar.x - 4
            onDraggedTo: function(rootX) { layoutStore.rightSidebarWidth = Math.round(windowRoot.width - rootX) }
        }

        NewTabPopover {
            id: newTabPopover
            onOpenTerminalRequested: function(gid) {
                layoutStore.openTab("terminal", "pwsh 7", "", "", agentBridge.workspacePath, gid || "")
            }
            onOpenAgentRequested: function(provider, gid) {
                mainWindow.confirmWorkspaceLaunch("", gid || "", provider, "", "chat", "")
            }
            onOpenGitViewRequested: {
                rightSidebar.activeView = "git"
                layoutStore.rightSidebarOpen = true
                agentBridge.refreshGitStatus()
            }
            onOpenFilesViewRequested: {
                rightSidebar.activeView = "files"
                layoutStore.rightSidebarOpen = true
            }
            onOpenWorkspaceDialogRequested: function(gid) {
                mainWindow.openAgentPicker("", gid || "")
            }
            onOpenSettingsRequested: {
                layoutStore.sidebarCollapsed = false
                sidebar.showPrefsPopup = true
            }
        }

        CreateWorkspaceDialog {
            id: createWorkspaceDialog
            onOpenFolderRequested: mainWindow.openFolderAction()
            onLaunchRequested: function(pid, gid, agentId, modelId, openMode, wsTitle) {
                mainWindow.confirmWorkspaceLaunch(pid, gid, agentId, modelId, openMode, wsTitle)
            }
        }

        TabDragOverlay {
            anchors.fill: parent
            z: Theme.zDragPreview
            dragActive: mainWindow.dragActive
            hoveredGroupId: mainWindow.hoveredGroupId
            dropPreviewRect: mainWindow.dropPreviewRect
            dragX: mainWindow.dragX
            dragY: mainWindow.dragY
            dragIcon: mainWindow.dragIcon
            dragTitle: mainWindow.dragTitle
        }

        ThemeRevealOverlay {
            id: themeReveal
            anchors.fill: parent
            z: Theme.zThemeReveal
            captureTarget: shellContent
        }
    }
}

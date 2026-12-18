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

    // Persistent pane pool mounted on paneStage so live terminals and chats survive split-tree rebuilds.
    property var groupRegistry: ({})
    property var livePanes: ({})
    property bool syncScheduled: false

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
        Theme.uiFont = layoutStore.resolvedUiFont
        Theme.windowActive = acrylic.windowActive
        acrylic.darkMode = Theme.dark
        agentBridge.darkMode = Theme.dark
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
        const picked = acrylic.pickFolderDialog(agentBridge.workspacePath)
        if (picked && picked.length > 0) {
            agentBridge.openProjectFolder(picked)
            layoutStore.rightSidebarOpen = true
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
                let props = { paneId: tid, sessionId: meta.sessionId || "" }
                if (meta.kind === "terminal") {
                    comp = termPaneComp
                    props = { paneId: tid, projectPath: meta.projectPath || "" }
                } else if (meta.kind === "file" || meta.kind === "markdown") {
                    comp = filePaneComp
                    props = { paneId: tid, filePath: meta.filePath || "" }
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
        // WinAcrylicController::attachWindow centers normal windows on the single primary monitor.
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
        function onSidebarChanged() { mainWindow.schedulePaneSync() }
        function onLayoutChanged() { mainWindow.schedulePaneSync() }
        function onAllTabsChanged() { mainWindow.schedulePaneSync() }
    }

    Connections {
        target: acrylic
        function onWindowActiveChanged() { Theme.windowActive = acrylic.windowActive }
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
    Shortcut { context: Qt.ApplicationShortcut; sequences: ["Ctrl+0"]; onActivated: layoutStore.resetZoom() }

    Component { id: termPaneComp; TerminalPane {} }
    Component { id: chatPaneComp; AgentChatPane {} }
    Component { id: filePaneComp; MarkdownPane {} }

    Item {
        id: windowRoot
        objectName: "window_root"
        anchors.fill: parent
        focus: true

        Keys.onPressed: function(ev) {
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
                layoutStore.resetZoom()
                ev.accepted = true
            }
        }

        // Main 3-zone desktop shell: Left Sidebar | Recursive Tab-Group Workbench | Collapsible Right Sidebar
        RowLayout {
            anchors.fill: parent
            spacing: 0

            Sidebar {
                id: sidebar
                Layout.preferredWidth: layoutStore.sidebarCollapsed ? 0 : Theme.sidebarWidth
                Layout.fillHeight: true
                visible: !layoutStore.sidebarCollapsed
                onToggleCollapseRequested: layoutStore.sidebarCollapsed = true
                onOpenFolderRequested: mainWindow.openFolderAction()
                onOpenSessionRequested: function(sessionId, title) {
                    layoutStore.openTab("chat", title, "", sessionId, agentBridge.workspacePath)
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
            }

            RightSidebar {
                visible: layoutStore.rightSidebarOpen
                Layout.preferredWidth: layoutStore.rightSidebarOpen ? Theme.rightSidebarWidth : 0
                Layout.fillHeight: true
                onFileActivated: function(title, path) {
                    layoutStore.openTab("file", title, path, "", agentBridge.workspacePath)
                }
                onCloseRequested: layoutStore.rightSidebarOpen = false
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

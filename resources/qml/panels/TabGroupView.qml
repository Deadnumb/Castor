import QtQuick
import QtQuick.Layouts
import Castor 1.0
import "../components"
import "../ui"

// Unified neutral 44px TabGroup leaf: identical chrome across Chat, Terminal, File, Code, and Git tabs.
// Renders a gliding 2px bottom link-color spring indicator under the active tab and right-aligned '+' / Zoom actions.
Rectangle {
    id: groupRoot
    property var groupData: ({})
    property var dragHost: null
    property bool isTopEdge: true
    property bool isLeftEdge: true
    property bool isRightEdge: true

    readonly property int tabBarHeight: Math.round(44 * Theme.uiScale)
    readonly property int leftChromeInset: (isTopEdge && isLeftEdge && dragHost) ? dragHost.topLeftTabInset : 0
    readonly property int rightChromeInset: (isTopEdge && isRightEdge && dragHost) ? dragHost.topRightTabInset : 0

    readonly property string groupId: (groupData && groupData.id) ? groupData.id : ""
    readonly property var tabIds: (groupData && groupData.tabIds) ? groupData.tabIds : []
    readonly property string activeTabId: (groupData && groupData.activeTabId) ? groupData.activeTabId : ""
    readonly property bool isFocusedGroup: layoutStore.activeGroupId === groupId
    readonly property bool isZoomedHere: Boolean(layoutStore.isGroupZoomed && layoutStore.zoomedGroupId === groupId)

    property bool _indicatorPositioned: false
    property real _indicatorX: 0
    property real _indicatorW: 0

    objectName: "group_" + groupId
    color: Theme.centerBg
    clip: true

    function lookupSessionVendor(sessionId) {
        if (!sessionId || sessionId.length === 0) return ""
        const projs = agentBridge.projects || []
        for (let i = 0; i < projs.length; ++i) {
            const sessions = projs[i].sessions || []
            for (let j = 0; j < sessions.length; ++j) {
                if (sessions[j].id === sessionId && sessions[j].vendor) {
                    return sessions[j].vendor
                }
            }
        }
        return ""
    }

    function syncActiveTabIndicator() {
        let target = null
        for (let i = 0; i < tabRepeater.count; ++i) {
            const item = tabRepeater.itemAt(i)
            if (item && item.modelData === groupRoot.activeTabId) {
                target = item
                break
            }
        }
        if (!target || target.width <= 0) {
            _indicatorPositioned = false
            _indicatorW = 0
            return
        }
        const inset = Math.round(10 * Theme.uiScale)
        const nextX = target.x + inset
        const nextW = Math.max(0, target.width - inset * 2)
        if (!_indicatorPositioned) {
            _indicatorX = nextX
            _indicatorW = nextW
            _indicatorPositioned = true
            return
        }
        _indicatorX = nextX
        _indicatorW = nextW
    }

    function computeTabInsertSlot(localX) {
        const count = tabRepeater.count
        const stripOrigin = tabRow.mapToItem(groupRoot, 0, 0).x
        if (count <= 0) {
            return { index: 0, x: Math.max(10, stripOrigin) }
        }
        let lastRight = stripOrigin
        for (let i = 0; i < count; ++i) {
            const item = tabRepeater.itemAt(i)
            if (!item) continue
            const pt = item.mapToItem(groupRoot, 0, 0)
            const mid = pt.x + item.width * 0.5
            if (localX < mid) {
                return { index: i, x: Math.max(8, pt.x - 2) }
            }
            lastRight = pt.x + item.width
        }
        return { index: count, x: Math.min(groupRoot.width - 44, lastRight + 2) }
    }

    function openBarContextMenu(anchorItem, mx, my) {
        if (!dragHost) return
        const items = [
            { id: "bar_new_chat", label: "新建 Agent 对话", icon: "messageSquare", action: function() { dragHost.openAgentPicker("", groupId) } },
            { id: "bar_new_term", label: "新建终端", icon: "terminal", shortcut: "Ctrl+Shift+T", action: function() { layoutStore.openTab("terminal", "pwsh 7", "", "", agentBridge.workspacePath, groupId) } },
            { id: "bar_new_browser", label: "新建网页", icon: "globe", shortcut: "Ctrl+Shift+B", action: function() { dragHost.openBrowserTab("", groupId) } },
            { separator: true },
            { id: "bar_split_h", label: "向右分屏", icon: "splitV", shortcut: "Ctrl+Shift+D", action: function() { layoutStore.splitGroupNewTab(groupId, "horizontal", "terminal", agentBridge.workspacePath) } },
            { id: "bar_split_v", label: "向下分屏", icon: "splitH", shortcut: "Alt+Shift+D", action: function() { layoutStore.splitGroupNewTab(groupId, "vertical", "terminal", agentBridge.workspacePath) } }
        ]
        if (layoutStore.groupCount > 1 || layoutStore.isGroupZoomed) {
            const zoomedHere = layoutStore.isGroupZoomed && layoutStore.zoomedGroupId === groupId
            items.push({ separator: true })
            items.push({ id: "bar_zoom_group", label: zoomedHere ? "退出放大" : "放大此窗格", icon: zoomedHere ? "restore" : "maximize", shortcut: "Ctrl+Shift+M", action: function() { layoutStore.toggleZoomGroup(groupId) } })
        }
        if (layoutStore.groupCount > 1) {
            items.push({ separator: true })
            items.push({ id: "bar_swap_left", label: "向左互换窗格", icon: "back", shortcut: "Alt+Shift+←", action: function() { layoutStore.swapGroup(groupId, "left") } })
            items.push({ id: "bar_swap_right", label: "向右互换窗格", icon: "chevronRight", shortcut: "Alt+Shift+→", action: function() { layoutStore.swapGroup(groupId, "right") } })
            items.push({ id: "bar_swap_up", label: "向上互换窗格", icon: "arrowUp", shortcut: "Alt+Shift+↑", action: function() { layoutStore.swapGroup(groupId, "up") } })
            items.push({ id: "bar_swap_down", label: "向下互换窗格", icon: "chevronDown", shortcut: "Alt+Shift+↓", action: function() { layoutStore.swapGroup(groupId, "down") } })
            items.push({ separator: true })
            items.push({ id: "bar_close_pane", label: "关闭此窗格", icon: "close", danger: true, action: function() { layoutStore.closeGroup(groupId) } })
        }
        dragHost.openContextMenu(anchorItem, mx, my, items)
    }

    function registerSelf() {
        if (dragHost && groupId.length > 0) {
            dragHost.registerGroup(groupId, groupRoot, contentSlot)
        }
    }

    Component.onCompleted: {
        registerSelf()
        Qt.callLater(syncActiveTabIndicator)
    }
    onGroupIdChanged: registerSelf()
    onDragHostChanged: registerSelf()
    onActiveTabIdChanged: Qt.callLater(syncActiveTabIndicator)
    onTabIdsChanged: Qt.callLater(syncActiveTabIndicator)
    onWidthChanged: Qt.callLater(syncActiveTabIndicator)
    Component.onDestruction: {
        if (dragHost && groupId.length > 0) {
            dragHost.unregisterGroup(groupId, groupRoot)
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // Unified neutral 44px TabBar across every tab kind (top-row strips double as window drag bar)
        Rectangle {
            id: tabBarRect
            Layout.fillWidth: true
            Layout.preferredHeight: groupRoot.tabBarHeight
            color: Theme.centerBg

            MouseArea {
                visible: groupRoot.isTopEdge
                anchors.fill: parent
                onPressed: {
                    if (groupRoot.dragHost && groupRoot.dragHost.overlayRoot) groupRoot.dragHost.overlayRoot.forceActiveFocus()
                    if (groupRoot.groupId.length > 0) layoutStore.activeGroupId = groupRoot.groupId
                    windowHost.startSystemMove()
                }
                onDoubleClicked: windowHost.toggleMaximizeWindow()
            }

            MouseArea {
                visible: !groupRoot.isTopEdge
                anchors.fill: parent
                onPressed: {
                    if (groupRoot.dragHost && groupRoot.dragHost.overlayRoot) groupRoot.dragHost.overlayRoot.forceActiveFocus()
                    if (groupRoot.groupId.length > 0) layoutStore.activeGroupId = groupRoot.groupId
                }
            }

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: Math.round(12 * Theme.uiScale) + groupRoot.leftChromeInset
                anchors.rightMargin: Math.round(10 * Theme.uiScale) + groupRoot.rightChromeInset
                spacing: Math.round(6 * Theme.uiScale)

                // Scrollable tab strip hugs its tabs on the left so trailing empty titlebar space drags the window cleanly.
                Item {
                    id: tabsAndDragArea
                    Layout.fillWidth: true
                    Layout.fillHeight: true

                    MouseArea {
                        id: topBarDragMa
                        objectName: "title_drag_area_" + groupRoot.groupId
                        visible: groupRoot.isTopEdge
                        anchors.fill: parent
                        acceptedButtons: Qt.LeftButton | Qt.RightButton
                        onPressed: function(mouse) {
                            if (groupRoot.dragHost && groupRoot.dragHost.overlayRoot) groupRoot.dragHost.overlayRoot.forceActiveFocus()
                            if (groupRoot.groupId.length > 0) layoutStore.activeGroupId = groupRoot.groupId
                            if (mouse.button === Qt.RightButton) {
                                groupRoot.openBarContextMenu(topBarDragMa, mouse.x, mouse.y)
                                return
                            }
                            windowHost.startSystemMove()
                        }
                        onDoubleClicked: function(mouse) {
                            if (mouse.button === Qt.LeftButton) windowHost.toggleMaximizeWindow()
                        }
                    }

                    MouseArea {
                        id: emptyBarMa
                        visible: !groupRoot.isTopEdge
                        anchors.fill: parent
                        acceptedButtons: Qt.LeftButton | Qt.RightButton
                        onPressed: function(mouse) {
                            if (groupRoot.dragHost && groupRoot.dragHost.overlayRoot) groupRoot.dragHost.overlayRoot.forceActiveFocus()
                            if (groupRoot.groupId.length > 0) layoutStore.activeGroupId = groupRoot.groupId
                            if (mouse.button === Qt.RightButton) {
                                groupRoot.openBarContextMenu(emptyBarMa, mouse.x, mouse.y)
                            }
                        }
                    }

                    Flickable {
                        id: tabStripFlick
                        anchors.left: parent.left
                        anchors.top: parent.top
                        anchors.bottom: parent.bottom
                        width: Math.min(parent.width, contentWidth)
                        clip: true
                        interactive: contentWidth > parent.width
                        contentWidth: tabRow.implicitWidth + Math.round(4 * Theme.uiScale)
                        contentHeight: height
                        flickableDirection: Flickable.HorizontalFlick
                        boundsBehavior: Flickable.StopAtBounds

                        Row {
                            id: tabRow
                            anchors.verticalCenter: parent.verticalCenter
                            spacing: Math.round(4 * Theme.uiScale)
                            onWidthChanged: Qt.callLater(groupRoot.syncActiveTabIndicator)

                            Repeater {
                                id: tabRepeater
                                model: groupRoot.tabIds
                                onCountChanged: Qt.callLater(groupRoot.syncActiveTabIndicator)
                                delegate: Item {
                                    id: tabSlot
                                    required property string modelData
                                    required property int index

                                    readonly property var meta: {
                                        const _rev = layoutStore.allTabs.length
                                        return layoutStore.tabInfo(modelData)
                                    }
                                    readonly property bool isActive: modelData === groupRoot.activeTabId
                                    readonly property bool isDirty: {
                                        const _d = layoutStore.dirtyRevision
                                        return layoutStore.isTabDirty(tabSlot.modelData)
                                    }
                                    readonly property bool isPreview: Boolean(meta && meta.isPreview)
                                    readonly property string tabKind: (meta && meta.kind) ? meta.kind : ""
                                    readonly property string tabTitle: (meta && meta.title) ? meta.title : modelData
                                    readonly property string tabVendor: {
                                        if (meta && meta.vendor && meta.vendor.length > 0) return meta.vendor
                                        if (tabKind === "chat" && meta && meta.sessionId) {
                                            const _pLen = agentBridge.projects.length
                                            return groupRoot.lookupSessionVendor(meta.sessionId)
                                        }
                                        return ""
                                    }
                                    readonly property var vendorInfo: tabKind === "chat" ? Theme.vendorMeta(tabVendor) : null
                                    readonly property string tabIcon: {
                                        if (tabKind === "chat") return vendorInfo.icon
                                        if (tabKind === "terminal") return "terminal"
                                        if (tabKind === "browser") return "globe"
                                        if (tabKind === "git-graph" || tabKind === "git-diff") return "gitBrand"
                                        return (meta && meta.icon) ? meta.icon : "doc"
                                    }
                                    readonly property color tabIconColor: {
                                        if (tabKind === "chat" && vendorInfo) return vendorInfo.color
                                        return isActive ? Theme.textPrimary : Theme.textSecondary
                                    }

                                    height: Math.round(30 * Theme.uiScale)
                                    readonly property real perTabBudget: Math.max(
                                        Math.round(92 * Theme.uiScale),
                                        Math.floor((tabsAndDragArea.width - Math.round(16 * Theme.uiScale))
                                                   / Math.max(1, groupRoot.tabIds.length))
                                    )
                                    width: Math.min(Math.round(210 * Theme.uiScale),
                                                    Math.min(perTabBudget, pillContent.implicitWidth + Math.round(16 * Theme.uiScale)))

                                    onXChanged: if (isActive) Qt.callLater(groupRoot.syncActiveTabIndicator)
                                    onWidthChanged: if (isActive) Qt.callLater(groupRoot.syncActiveTabIndicator)

                                    Rectangle {
                                        id: tabPill
                                        objectName: "tab_" + tabSlot.modelData
                                        Accessible.role: Accessible.PageTab
                                        Accessible.name: tabSlot.tabTitle
                                        anchors.fill: parent
                                        radius: Theme.radiusTab
                                        color: tabSlot.isActive ? Theme.tabActiveBg
                                                                : (pillHover.hovered ? Theme.sidebarHover : "transparent")
                                        border.width: 0

                                        Behavior on color { ColorAnimation { duration: Theme.motionInstantMs } }

                                        HoverHandler { id: pillHover }

                                        RowLayout {
                                            id: pillContent
                                            anchors.fill: parent
                                            anchors.leftMargin: Math.round(9 * Theme.uiScale)
                                            anchors.rightMargin: Math.round(6 * Theme.uiScale)
                                            spacing: Math.round(6 * Theme.uiScale)

                                            VectorIcon {
                                                Layout.preferredWidth: Math.round(13 * Theme.uiScale)
                                                Layout.preferredHeight: Math.round(13 * Theme.uiScale)
                                                name: tabSlot.tabIcon
                                                color: tabSlot.tabIconColor
                                            }

                                            Text {
                                                Layout.fillWidth: true
                                                text: tabSlot.tabTitle
                                                font.family: Theme.uiFont
                                                font.pixelSize: Theme.fontSm
                                                font.weight: tabSlot.isActive ? Font.Medium : Font.Normal
                                                font.italic: tabSlot.isPreview
                                                color: tabSlot.isActive ? Theme.textPrimary : Theme.textSecondary
                                                elide: Text.ElideRight
                                                renderType: Text.NativeRendering
                                            }

                                            Item {
                                                visible: tabSlot.tabKind !== "chat"
                                                Layout.preferredWidth: Math.round(18 * Theme.uiScale)
                                                Layout.preferredHeight: Math.round(18 * Theme.uiScale)

                                                HoverHandler { id: closeBtnHover }

                                                Rectangle {
                                                    objectName: "tab_dirty_dot_" + tabSlot.modelData
                                                    anchors.centerIn: parent
                                                    width: Math.round(7 * Theme.uiScale)
                                                    height: width
                                                    radius: width / 2
                                                    color: Theme.calloutWarningAccent
                                                    visible: tabSlot.isDirty
                                                    opacity: (tabSlot.isDirty && !closeBtnHover.hovered) ? 1.0 : 0.0
                                                    Behavior on opacity { NumberAnimation { duration: Theme.motionInstantMs } }
                                                }

                                                CastorIconButton {
                                                    objectName: "btn_close_tab_" + tabSlot.modelData
                                                    anchors.fill: parent
                                                    accessibleName: "Close Tab " + tabSlot.tabTitle
                                                    iconName: "close"
                                                    iconSize: Math.round(11 * Theme.uiScale)
                                                    opacity: tabSlot.isDirty
                                                             ? (closeBtnHover.hovered ? 1.0 : 0.0)
                                                             : ((tabSlot.isActive || pillHover.hovered) ? 0.85 : 0.38)
                                                    Behavior on opacity { NumberAnimation { duration: Theme.motionInstantMs } }
                                                    onClicked: {
                                                        if (groupRoot.dragHost && groupRoot.dragHost.requestCloseTab) {
                                                            groupRoot.dragHost.requestCloseTab(tabSlot.modelData)
                                                        } else {
                                                            Qt.callLater(function() { layoutStore.closeTab(tabSlot.modelData) })
                                                        }
                                                    }
                                                }
                                            }
                                        }

                                        MouseArea {
                                            id: tabMa
                                            anchors.fill: parent
                                            z: -1
                                            acceptedButtons: Qt.LeftButton | Qt.RightButton
                                            preventStealing: true
                                            cursorShape: dragging ? Qt.ClosedHandCursor : Qt.PointingHandCursor

                                            property real pressX: 0
                                            property real pressY: 0
                                            property bool dragging: false

                                            onPressed: function(mouse) {
                                                if (groupRoot.groupId.length > 0) layoutStore.activeGroupId = groupRoot.groupId
                                                if (mouse.button === Qt.RightButton) {
                                                    if (groupRoot.dragHost) {
                                                        const tid = tabSlot.modelData
                                                        const gid = groupRoot.groupId
                                                        const isChat = tabSlot.tabKind === "chat"
                                                        const sid = (tabSlot.meta && tabSlot.meta.sessionId) ? String(tabSlot.meta.sessionId) : ""
                                                        const canCloseOthers = groupRoot.tabIds.length > 1
                                                        const canMoveSplit = groupRoot.tabIds.length > 1
                                                        const tabMenuItems = []
                                                        if (tabSlot.isPreview) {
                                                            tabMenuItems.push({ id: "tab_pin_preview", label: "固定选项卡", icon: "check", action: function() { layoutStore.promotePreviewTab(tid) } })
                                                            tabMenuItems.push({ separator: true })
                                                        }
                                                        tabMenuItems.push({ id: "tab_split_right", label: "向右分屏", icon: "splitV", shortcut: "Ctrl+Shift+D", action: function() {
                                                            if (canMoveSplit) layoutStore.moveOrSplitTab(tid, gid, "right")
                                                            else layoutStore.splitGroupNewTab(gid, "horizontal", "terminal", agentBridge.workspacePath)
                                                        } })
                                                        tabMenuItems.push({ id: "tab_split_down", label: "向下分屏", icon: "splitH", shortcut: "Alt+Shift+D", action: function() {
                                                            if (canMoveSplit) layoutStore.moveOrSplitTab(tid, gid, "bottom")
                                                            else layoutStore.splitGroupNewTab(gid, "vertical", "terminal", agentBridge.workspacePath)
                                                        } })
                                                        if (layoutStore.groupCount > 1 || layoutStore.isGroupZoomed) {
                                                            const zoomedHere = layoutStore.isGroupZoomed && layoutStore.zoomedGroupId === gid
                                                            tabMenuItems.push({ id: "tab_zoom_group", label: zoomedHere ? "退出放大" : "放大此窗格", icon: zoomedHere ? "restore" : "maximize", shortcut: "Ctrl+Shift+M", action: function() { layoutStore.toggleZoomGroup(gid) } })
                                                        }
                                                        if (layoutStore.groupCount > 1) {
                                                            tabMenuItems.push({ separator: true })
                                                            tabMenuItems.push({ id: "tab_swap_left", label: "向左互换窗格", icon: "back", shortcut: "Alt+Shift+←", action: function() { layoutStore.swapGroup(gid, "left") } })
                                                            tabMenuItems.push({ id: "tab_swap_right", label: "向右互换窗格", icon: "chevronRight", shortcut: "Alt+Shift+→", action: function() { layoutStore.swapGroup(gid, "right") } })
                                                            tabMenuItems.push({ id: "tab_swap_up", label: "向上互换窗格", icon: "arrowUp", shortcut: "Alt+Shift+↑", action: function() { layoutStore.swapGroup(gid, "up") } })
                                                            tabMenuItems.push({ id: "tab_swap_down", label: "向下互换窗格", icon: "chevronDown", shortcut: "Alt+Shift+↓", action: function() { layoutStore.swapGroup(gid, "down") } })
                                                        }
                                                        tabMenuItems.push({ separator: true })
                                                        tabMenuItems.push({ id: "tab_close_others", label: "关闭其他非会话标签", icon: "layers", enabled: canCloseOthers, action: function() { groupRoot.dragHost.closeOtherTabs(gid, tid) } })
                                                        tabMenuItems.push({ separator: true })
                                                        if (isChat && sid.length > 0) {
                                                            tabMenuItems.push({ id: "tab_delete_session", label: "删除会话", icon: "close", danger: true, action: function() { groupRoot.dragHost.deleteAgentSession(sid) } })
                                                        } else {
                                                            tabMenuItems.push({ id: "tab_close", label: "关闭选项卡", icon: "close", shortcut: "Ctrl+W", danger: true, action: function() { groupRoot.dragHost.requestCloseTab(tid) } })
                                                        }
                                                        groupRoot.dragHost.openContextMenu(tabMa, mouse.x, mouse.y, tabMenuItems)
                                                    }
                                                    return
                                                }
                                                pressX = mouse.x
                                                pressY = mouse.y
                                                dragging = false
                                                layoutStore.activateTab(groupRoot.groupId, tabSlot.modelData)
                                                if (tabSlot.tabKind === "chat" && tabSlot.meta
                                                    && tabSlot.meta.sessionId && tabSlot.meta.sessionId.length > 0
                                                    && tabSlot.meta.sessionId !== agentBridge.activeSessionId) {
                                                    agentBridge.selectSession(tabSlot.meta.sessionId)
                                                }
                                            }

                                            onDoubleClicked: function(mouse) {
                                                if (mouse.button === Qt.LeftButton && tabSlot.isPreview) {
                                                    layoutStore.promotePreviewTab(tabSlot.modelData)
                                                }
                                            }

                                            onPositionChanged: function(mouse) {
                                                if (!(mouse.buttons & Qt.LeftButton) || !groupRoot.dragHost) return
                                                const dx = mouse.x - pressX
                                                const dy = mouse.y - pressY
                                                const winPt = tabMa.mapToItem(groupRoot.dragHost.overlayRoot, mouse.x, mouse.y)
                                                if (!dragging && (dx * dx + dy * dy) >= 36) {
                                                    dragging = true
                                                    groupRoot.dragHost.beginTabDrag(tabSlot.modelData, tabSlot.tabTitle, tabSlot.tabIcon, winPt.x, winPt.y, groupRoot.groupId)
                                                }
                                                if (dragging) {
                                                    groupRoot.dragHost.updateTabDrag(winPt.x, winPt.y)
                                                }
                                            }

                                            onReleased: {
                                                if (dragging && groupRoot.dragHost) {
                                                    dragging = false
                                                    groupRoot.dragHost.endTabDrag()
                                                }
                                            }

                                            onCanceled: {
                                                if (dragging && groupRoot.dragHost) {
                                                    dragging = false
                                                    groupRoot.dragHost.cancelTabDrag()
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                        }

                        // Gliding subtle bottom active-tab spring indicator bar
                        Rectangle {
                            id: activeTabIndicator
                            objectName: "tab_indicator_" + groupRoot.groupId
                            visible: groupRoot._indicatorPositioned && groupRoot._indicatorW > 0
                            anchors.bottom: parent.bottom
                            anchors.bottomMargin: Math.round(6 * Theme.uiScale)
                            x: groupRoot._indicatorX
                            width: groupRoot._indicatorW
                            height: 1.5
                            radius: 1
                            color: Theme.m3Primary
                            opacity: 0.78

                            Behavior on x {
                                enabled: groupRoot._indicatorPositioned && !castorHeadlessCheck && Theme.motionScale > 0
                                SpringAnimation {
                                    spring: Theme.springSnappy
                                    damping: Theme.springDampingSnappy
                                    epsilon: 0.25
                                }
                            }
                            Behavior on width {
                                enabled: groupRoot._indicatorPositioned && !castorHeadlessCheck && Theme.motionScale > 0
                                SpringAnimation {
                                    spring: Theme.springSnappy
                                    damping: Theme.springDampingSnappy
                                    epsilon: 0.25
                                }
                            }
                        }
                    }
                }

                // Right-aligned universal pane actions: '+' (NewTabPopover) + Zoom/Restore when split
                RowLayout {
                    Layout.fillHeight: true
                    spacing: Math.round(2 * Theme.uiScale)

                    CastorIconButton {
                        id: addTabBtn
                        objectName: "btn_add_term_" + groupRoot.groupId
                        accessibleName: "New Tab Menu"
                        tooltipText: "新建 Agent 对话 / 终端 / 分屏"
                        iconName: "plus"
                        iconSize: Math.round(14 * Theme.uiScale)
                        implicitWidth: Math.round(28 * Theme.uiScale)
                        implicitHeight: Math.round(28 * Theme.uiScale)
                        onClicked: {
                            if (groupRoot.dragHost) {
                                groupRoot.dragHost.openNewTabMenu(addTabBtn, groupRoot.groupId)
                            } else {
                                layoutStore.openTab("terminal", "pwsh 7", "", "", agentBridge.workspacePath, groupRoot.groupId)
                            }
                        }
                    }

                    CastorIconButton {
                        visible: layoutStore.groupCount > 1 || layoutStore.isGroupZoomed
                        objectName: "btn_zoom_group_" + groupRoot.groupId
                        accessibleName: groupRoot.isZoomedHere ? "Restore Split Pane" : "Zoom Split Pane"
                        tooltipText: groupRoot.isZoomedHere ? "还原分屏" : "放大此窗格"
                        tooltipShortcut: "Ctrl+Shift+M"
                        iconName: groupRoot.isZoomedHere ? "restore" : "maximize"
                        iconSize: Math.round(13 * Theme.uiScale)
                        implicitWidth: Math.round(28 * Theme.uiScale)
                        implicitHeight: Math.round(28 * Theme.uiScale)
                        active: groupRoot.isZoomedHere
                        onClicked: layoutStore.toggleZoomGroup(groupRoot.groupId)
                    }
                }
            }

            CastorDivider {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                soft: true
            }
        }

        // Clipped host slot where Main.qml reparents the active tab's live pane synchronously
        Item {
            id: contentSlot
            objectName: "slot_" + groupRoot.groupId
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true

            MouseArea {
                id: emptyCanvasMa
                objectName: "empty_canvas_menu_" + groupRoot.groupId
                Accessible.role: Accessible.Pane
                Accessible.name: "Empty Tab Group Canvas"
                visible: groupRoot.tabIds.length === 0
                anchors.fill: parent
                acceptedButtons: Qt.LeftButton | Qt.RightButton
                onPressed: {
                    if (groupRoot.dragHost && groupRoot.dragHost.overlayRoot) groupRoot.dragHost.overlayRoot.forceActiveFocus()
                    if (groupRoot.groupId.length > 0) layoutStore.activeGroupId = groupRoot.groupId
                }
                onClicked: function(mouse) {
                    if (mouse.button !== Qt.RightButton) return
                    if (groupRoot.dragHost) {
                        groupRoot.dragHost.openContextMenu(emptyCanvasMa, mouse.x, mouse.y, [
                            { id: "empty_new_chat", label: "新建 Agent 对话", icon: "messageSquare", action: function() { groupRoot.dragHost.openAgentPicker("", groupRoot.groupId) } },
                            { id: "empty_new_term", label: "新建终端", icon: "terminal", shortcut: "Ctrl+Shift+T", action: function() { layoutStore.openTab("terminal", "pwsh 7", "", "", agentBridge.workspacePath, groupRoot.groupId) } },
                            { id: "empty_new_browser", label: "新建网页", icon: "globe", shortcut: "Ctrl+Shift+B", action: function() { groupRoot.dragHost.openBrowserTab("", groupRoot.groupId) } },
                            { separator: true },
                            { id: "empty_split_h", label: "向右分屏", icon: "splitV", shortcut: "Ctrl+Shift+D", action: function() { layoutStore.splitGroupNewTab(groupRoot.groupId, "horizontal", "terminal", agentBridge.workspacePath) } },
                            { id: "empty_split_v", label: "向下分屏", icon: "splitH", shortcut: "Alt+Shift+D", action: function() { layoutStore.splitGroupNewTab(groupRoot.groupId, "vertical", "terminal", agentBridge.workspacePath) } }
                        ])
                    }
                }
            }

            ColumnLayout {
                visible: groupRoot.tabIds.length === 0
                anchors.centerIn: parent
                spacing: Math.round(12 * Theme.uiScale)

                RowLayout {
                    Layout.alignment: Qt.AlignHCenter
                    spacing: Math.round(10 * Theme.uiScale)

                    CastorButton {
                        visible: agentBridge.projects.length === 0
                        objectName: "btn_canvas_open_folder"
                        text: "打开本地文件夹"
                        iconName: "folderPlus"
                        variant: "accent"
                        onClicked: {
                            if (groupRoot.dragHost) groupRoot.dragHost.openFolderAction()
                        }
                    }

                    CastorButton {
                        objectName: "btn_canvas_new_chat"
                        text: "新建 Agent 对话"
                        iconName: "messageSquare"
                        variant: agentBridge.projects.length > 0 ? "accent" : "surface"
                        onClicked: {
                            if (groupRoot.dragHost) {
                                groupRoot.dragHost.openAgentPicker("", groupRoot.groupId)
                            }
                        }
                    }

                    CastorButton {
                        objectName: "btn_canvas_new_term"
                        text: "新建终端"
                        iconName: "terminal"
                        variant: "surface"
                        onClicked: layoutStore.openTab("terminal", "pwsh 7", "", "", agentBridge.workspacePath, groupRoot.groupId)
                    }

                    CastorButton {
                        objectName: "btn_canvas_new_browser"
                        text: "新建网页"
                        iconName: "globe"
                        variant: "surface"
                        onClicked: {
                            if (groupRoot.dragHost && groupRoot.dragHost.openBrowserTab) {
                                groupRoot.dragHost.openBrowserTab("", groupRoot.groupId)
                            }
                        }
                    }
                }
            }
        }
    }
}

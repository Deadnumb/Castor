import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Castor 1.0
import "../components"
import "../ui"

// Dockable TabGroup leaf: renders its TabBar, multi-split top FocusIndicator, drag-to-split
// support, and reports its contentSlot geometry to Main.qml's persistent paneStage.
Rectangle {
    id: groupRoot
    property var groupData: ({})
    property var dragHost: null
    property bool isTopEdge: true
    property bool isLeftEdge: true
    property bool isRightEdge: true

    readonly property bool showCollapsedSidebarChrome: isTopEdge && isLeftEdge && layoutStore.sidebarCollapsed
    readonly property bool showWindowCaptionsHere: isTopEdge && isRightEdge && !layoutStore.rightSidebarOpen

    readonly property string groupId: (groupData && groupData.id) ? groupData.id : ""
    readonly property var tabIds: (groupData && groupData.tabIds) ? groupData.tabIds : []
    readonly property string activeTabId: (groupData && groupData.activeTabId) ? groupData.activeTabId : ""
    readonly property bool isFocusedGroup: layoutStore.activeGroupId === groupId
    readonly property bool isMultiSplit: (layoutStore.groupCount !== undefined
                                          ? layoutStore.groupCount >= 2
                                          : Boolean(layoutStore.rootNode && layoutStore.rootNode.type === "split"))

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

    function registerSelf() {
        if (dragHost && groupId.length > 0) {
            dragHost.registerGroup(groupId, groupRoot, contentSlot)
        }
    }

    function notifyGeometry() {
        if (dragHost && groupId.length > 0) {
            dragHost.schedulePaneSync()
        }
    }

    Component.onCompleted: registerSelf()
    onGroupIdChanged: registerSelf()
    onDragHostChanged: registerSelf()
    onXChanged: notifyGeometry()
    onYChanged: notifyGeometry()
    onWidthChanged: notifyGeometry()
    onHeightChanged: notifyGeometry()
    Component.onDestruction: {
        if (dragHost && groupId.length > 0) {
            dragHost.unregisterGroup(groupId, groupRoot)
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // TabBar and split actions for this group (top-row strips double as window drag bar)
        Rectangle {
            id: tabBarRect
            Layout.fillWidth: true
            Layout.preferredHeight: groupRoot.isTopEdge ? Theme.topBarHeight : Theme.tabBarHeight
            color: groupRoot.isTopEdge ? Theme.topBarBg : Theme.paneHeaderBg

            HoverHandler {
                id: tabBarHover
            }

            // 2px full-width top FocusIndicator rendered only when split into 2+ groups and focused
            Rectangle {
                objectName: "focus_indicator_" + groupRoot.groupId
                visible: groupRoot.isMultiSplit && groupRoot.isFocusedGroup
                anchors.top: parent.top
                anchors.left: parent.left
                anchors.right: parent.right
                height: 2
                z: 20
                color: Theme.accent
            }

            MouseArea {
                visible: groupRoot.isTopEdge
                anchors.fill: parent
                onPressed: windowHost.startSystemMove()
                onDoubleClicked: windowHost.toggleMaximizeWindow()
            }

            MouseArea {
                visible: !groupRoot.isTopEdge
                anchors.fill: parent
                onPressed: {
                    if (groupRoot.groupId.length > 0) {
                        layoutStore.activeGroupId = groupRoot.groupId
                    }
                }
            }

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: Math.round(6 * Theme.uiScale)
                anchors.rightMargin: groupRoot.showWindowCaptionsHere ? 0 : Math.round(6 * Theme.uiScale)
                spacing: Math.round(3 * Theme.uiScale)

                Loader {
                    active: groupRoot.showCollapsedSidebarChrome
                    visible: active
                    Layout.alignment: Qt.AlignVCenter
                    sourceComponent: RowLayout {
                        spacing: Math.round(5 * Theme.uiScale)

                        CastorIconButton {
                            objectName: "btn_expand_sidebar"
                            accessibleName: "Expand Sidebar"
                            iconName: "panelLeftOpen"
                            onClicked: layoutStore.sidebarCollapsed = false
                        }

                        Image {
                            objectName: "collapsed_brand_logo_icon"
                            Layout.preferredWidth: Math.round(18 * Theme.uiScale)
                            Layout.preferredHeight: Math.round(18 * Theme.uiScale)
                            source: "qrc:/icons/castor.png"
                            sourceSize.width: 64
                            sourceSize.height: 64
                            fillMode: Image.PreserveAspectFit
                            smooth: true
                            mipmap: true
                            Accessible.role: Accessible.Graphic
                            Accessible.name: "Castor Logo"
                        }

                        CastorDivider {
                            vertical: true
                            Layout.preferredHeight: Math.round(16 * Theme.uiScale)
                            Layout.rightMargin: 2
                        }
                    }
                }

                // Tab strip hugs its tabs on the left so trailing empty titlebar space drags the window cleanly.
                Item {
                    id: tabsAndDragArea
                    Layout.fillWidth: true
                    Layout.fillHeight: true

                    MouseArea {
                        objectName: "title_drag_area_" + groupRoot.groupId
                        visible: groupRoot.isTopEdge
                        anchors.fill: parent
                        onPressed: windowHost.startSystemMove()
                        onDoubleClicked: windowHost.toggleMaximizeWindow()
                    }

                    MouseArea {
                        visible: !groupRoot.isTopEdge
                        anchors.fill: parent
                        onPressed: {
                            if (groupRoot.groupId.length > 0) {
                                layoutStore.activeGroupId = groupRoot.groupId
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
                            spacing: Math.round(3 * Theme.uiScale)

                            Repeater {
                                model: groupRoot.tabIds
                                delegate: Rectangle {
                                    id: tabPill
                                    required property string modelData
                                    readonly property var meta: {
                                        const _rev = layoutStore.allTabs.length
                                        return layoutStore.tabInfo(modelData)
                                    }
                                    readonly property bool isActive: modelData === groupRoot.activeTabId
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
                                    readonly property string tabIcon: {
                                        if (tabKind === "chat") {
                                            const v = tabVendor.toLowerCase()
                                            if (v === "claude" || v === "anthropic") return "claude"
                                            if (v === "gemini" || v === "google") return "gemini"
                                            return "openai"
                                        }
                                        if (tabKind === "terminal") return "terminal"
                                        return (meta && meta.icon) ? meta.icon : "doc"
                                    }
                                    readonly property color tabIconColor: {
                                        if (tabKind === "chat") {
                                            const v = tabVendor.toLowerCase()
                                            if (v === "claude" || v === "anthropic") return Theme.vendorClaude
                                            if (v === "gemini" || v === "google") return Theme.vendorGemini
                                            return tabPill.isActive ? Theme.vendorOpenAI : Theme.textSecondary
                                        }
                                        return tabPill.isActive ? Theme.textPrimary : Theme.textSecondary
                                    }

                                    objectName: "tab_" + modelData
                                    Accessible.role: Accessible.PageTab
                                    Accessible.name: tabTitle

                                    height: Math.round(28 * Theme.uiScale)
                                    readonly property real perTabBudget: Math.max(
                                        Math.round(88 * Theme.uiScale),
                                        Math.floor((tabsAndDragArea.width - Math.round(32 * Theme.uiScale) - Math.max(0, groupRoot.tabIds.length) * tabRow.spacing)
                                                   / Math.max(1, groupRoot.tabIds.length))
                                    )
                                    width: Math.min(Math.round(188 * Theme.uiScale),
                                                    Math.min(perTabBudget, pillContent.implicitWidth + Math.round(14 * Theme.uiScale)))
                                    radius: Theme.radiusTab
                                    color: isActive ? Theme.tabActiveBg
                                                    : (pillHover.hovered ? Theme.btnHover : "transparent")
                                    border.width: 0

                                    HoverHandler {
                                        id: pillHover
                                    }

                                    RowLayout {
                                        id: pillContent
                                        anchors.fill: parent
                                        anchors.leftMargin: Math.round(8 * Theme.uiScale)
                                        anchors.rightMargin: Math.round(4 * Theme.uiScale)
                                        spacing: Math.round(6 * Theme.uiScale)

                                        VectorIcon {
                                            width: Math.round(13 * Theme.uiScale)
                                            height: Math.round(13 * Theme.uiScale)
                                            name: tabPill.tabIcon
                                            color: tabPill.tabIconColor
                                        }

                                        Text {
                                            Layout.fillWidth: true
                                            text: tabPill.tabTitle
                                            font.family: Theme.uiFont
                                            font.pixelSize: Theme.fontSm
                                            font.weight: tabPill.isActive ? Font.Medium : Font.Normal
                                            color: tabPill.isActive ? Theme.textPrimary : Theme.textSecondary
                                            elide: Text.ElideRight
                                            renderType: Text.NativeRendering
                                        }

                                        CastorIconButton {
                                            objectName: "btn_close_tab_" + tabPill.modelData
                                            accessibleName: "Close Tab " + tabPill.tabTitle
                                            iconName: "close"
                                            iconSize: Math.round(10 * Theme.uiScale)
                                            implicitWidth: Math.round(18 * Theme.uiScale)
                                            implicitHeight: Math.round(18 * Theme.uiScale)
                                            opacity: (tabPill.isActive || pillHover.hovered) ? 1.0 : 0.45
                                            Behavior on opacity { NumberAnimation { duration: 120 } }
                                            onClicked: Qt.callLater(function() { layoutStore.closeTab(tabPill.modelData) })
                                        }
                                    }

                                    MouseArea {
                                        id: tabMa
                                        anchors.fill: parent
                                        z: -1
                                        preventStealing: true
                                        cursorShape: dragging ? Qt.ClosedHandCursor : Qt.PointingHandCursor

                                        property real pressX: 0
                                        property real pressY: 0
                                        property bool dragging: false

                                        onPressed: function(mouse) {
                                            pressX = mouse.x
                                            pressY = mouse.y
                                            dragging = false
                                            layoutStore.activateTab(groupRoot.groupId, tabPill.modelData)
                                            if (tabPill.tabKind === "chat" && tabPill.meta
                                                && tabPill.meta.sessionId && tabPill.meta.sessionId.length > 0
                                                && tabPill.meta.sessionId !== agentBridge.activeSessionId) {
                                                agentBridge.selectSession(tabPill.meta.sessionId)
                                            }
                                        }

                                        onPositionChanged: function(mouse) {
                                            if (!(mouse.buttons & Qt.LeftButton) || !groupRoot.dragHost) return
                                            const dx = mouse.x - pressX
                                            const dy = mouse.y - pressY
                                            const winPt = tabMa.mapToItem(groupRoot.dragHost.overlayRoot, mouse.x, mouse.y)
                                            if (!dragging && (dx * dx + dy * dy) >= 36) {
                                                dragging = true
                                                groupRoot.dragHost.beginTabDrag(tabPill.modelData, tabPill.tabTitle, tabPill.tabIcon, winPt.x, winPt.y)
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

                            // Adjacent browser-style '+' button right after the last tab
                            CastorIconButton {
                                anchors.verticalCenter: parent.verticalCenter
                                objectName: "btn_add_term_" + groupRoot.groupId
                                accessibleName: "New Terminal Tab"
                                iconName: "plus"
                                iconSize: Math.round(13 * Theme.uiScale)
                                implicitWidth: Math.round(24 * Theme.uiScale)
                                implicitHeight: Math.round(24 * Theme.uiScale)
                                onClicked: layoutStore.openTab("terminal", "pwsh 7", "", "", agentBridge.workspacePath, groupRoot.groupId)
                            }
                        }
                    }
                }

                // Subtle hover-revealed secondary actions (always visible and clickable)
                RowLayout {
                    spacing: Math.round(2 * Theme.uiScale)
                    opacity: tabBarHover.hovered ? 1.0 : 0.38
                    Behavior on opacity { NumberAnimation { duration: 130 } }

                    CastorIconButton {
                        objectName: "btn_add_chat_" + groupRoot.groupId
                        accessibleName: "New Chat Tab"
                        iconName: "messageSquare"
                        iconSize: Math.round(13 * Theme.uiScale)
                        implicitWidth: Math.round(24 * Theme.uiScale)
                        implicitHeight: Math.round(24 * Theme.uiScale)
                        onClicked: {
                            if (groupRoot.dragHost) {
                                groupRoot.dragHost.openAgentPicker("", groupRoot.groupId)
                            }
                        }
                    }

                    CastorIconButton {
                        objectName: "btn_split_h_" + groupRoot.groupId
                        accessibleName: "Split Right"
                        iconName: "splitV"
                        iconSize: Math.round(13 * Theme.uiScale)
                        implicitWidth: Math.round(24 * Theme.uiScale)
                        implicitHeight: Math.round(24 * Theme.uiScale)
                        onClicked: Qt.callLater(function() { layoutStore.splitGroupNewTab(groupRoot.groupId, "horizontal", "terminal", agentBridge.workspacePath) })
                    }

                    CastorIconButton {
                        objectName: "btn_split_v_" + groupRoot.groupId
                        accessibleName: "Split Down"
                        iconName: "splitH"
                        iconSize: Math.round(13 * Theme.uiScale)
                        implicitWidth: Math.round(24 * Theme.uiScale)
                        implicitHeight: Math.round(24 * Theme.uiScale)
                        onClicked: Qt.callLater(function() { layoutStore.splitGroupNewTab(groupRoot.groupId, "vertical", "terminal", agentBridge.workspacePath) })
                    }
                }

                Loader {
                    active: groupRoot.showWindowCaptionsHere
                    visible: active
                    Layout.fillHeight: true
                    Layout.leftMargin: Math.round(4 * Theme.uiScale)
                    source: "qrc:/qml/ui/CastorWindowCaptions.qml"
                }
            }

            CastorDivider {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
            }
        }

        // Geometry slot where Main.qml's persistent paneStage overlays the active tab's live pane
        Item {
            id: contentSlot
            objectName: "slot_" + groupRoot.groupId
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true

            onXChanged: groupRoot.notifyGeometry()
            onYChanged: groupRoot.notifyGeometry()
            onWidthChanged: groupRoot.notifyGeometry()
            onHeightChanged: groupRoot.notifyGeometry()

            // Minimal EmptyState with action buttons only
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
                        text: "新建对话"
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
                }
            }
        }
    }
}

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Castor 1.0
import "../components"
import "../ui"

// Dockable tab group: renders its own tab strip, supports edge drag-to-split across groups,
// and reports its contentSlot geometry to Main.qml's persistent paneStage.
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

    objectName: "group_" + groupId
    color: Theme.centerBg
    clip: true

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

        // Tab strip and split actions for this group (top-row strips double as window drag bar)
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: groupRoot.isTopEdge ? Theme.topBarHeight : Theme.tabBarHeight
            color: groupRoot.isTopEdge ? Theme.topBarBg : Theme.paneHeaderBg

            MouseArea {
                visible: groupRoot.isTopEdge
                anchors.fill: parent
                onPressed: acrylic.startSystemMove()
                onDoubleClicked: acrylic.toggleMaximizeWindow()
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

                Flickable {
                    id: tabStripFlick
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    contentWidth: tabRow.implicitWidth
                    contentHeight: height
                    flickableDirection: Flickable.HorizontalFlick
                    boundsBehavior: Flickable.StopAtBounds

                    MouseArea {
                        visible: groupRoot.isTopEdge
                        anchors.fill: parent
                        z: -1
                        onPressed: acrylic.startSystemMove()
                        onDoubleClicked: acrylic.toggleMaximizeWindow()
                    }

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
                                readonly property string tabTitle: (meta && meta.title) ? meta.title : modelData
                                readonly property string tabIcon: (meta && meta.icon) ? meta.icon : "doc"

                                objectName: "tab_" + modelData
                                Accessible.role: Accessible.PageTab
                                Accessible.name: tabTitle

                                height: Math.round(26 * Theme.uiScale)
                                width: Math.min(Math.max(Math.round(92 * Theme.uiScale), tabStripFlick.width - Math.round(32 * Theme.uiScale)),
                                                Math.min(Math.round(186 * Theme.uiScale), pillContent.implicitWidth + Math.round(14 * Theme.uiScale)))
                                radius: Theme.radiusControl
                                color: isActive ? Theme.centerBg
                                                : (tabMa.containsMouse ? Theme.btnHover : "transparent")
                                border.width: isActive ? 1 : 0
                                border.color: (isActive && groupRoot.isFocusedGroup) ? Theme.borderStrong : Theme.border

                                Rectangle {
                                    visible: tabPill.isActive && groupRoot.isFocusedGroup
                                    anchors.top: parent.top
                                    anchors.left: parent.left
                                    anchors.right: parent.right
                                    anchors.leftMargin: 3
                                    anchors.rightMargin: 3
                                    height: 2
                                    radius: 1
                                    color: Theme.accent
                                }

                                RowLayout {
                                    id: pillContent
                                    anchors.fill: parent
                                    anchors.leftMargin: Math.round(8 * Theme.uiScale)
                                    anchors.rightMargin: Math.round(4 * Theme.uiScale)
                                    spacing: Math.round(5 * Theme.uiScale)

                                    VectorIcon {
                                        width: Math.round(13 * Theme.uiScale)
                                        height: Math.round(13 * Theme.uiScale)
                                        name: tabPill.tabIcon
                                        color: tabPill.isActive ? Theme.textPrimary : Theme.textSecondary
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
                                        onClicked: Qt.callLater(function() { layoutStore.closeTab(tabPill.modelData) })
                                    }
                                }

                                MouseArea {
                                    id: tabMa
                                    anchors.fill: parent
                                    z: -1
                                    hoverEnabled: true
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
                    }
                }

                CastorIconButton {
                    objectName: "btn_add_term_" + groupRoot.groupId
                    accessibleName: "New Terminal Tab"
                    iconName: "plus"
                    iconSize: Math.round(13 * Theme.uiScale)
                    implicitWidth: Math.round(24 * Theme.uiScale)
                    implicitHeight: Math.round(24 * Theme.uiScale)
                    onClicked: layoutStore.openTab("terminal", "pwsh 7", "", "", agentBridge.workspacePath, groupRoot.groupId)
                }

                CastorIconButton {
                    objectName: "btn_add_chat_" + groupRoot.groupId
                    accessibleName: "New Chat Tab"
                    iconName: "messageSquare"
                    iconSize: Math.round(13 * Theme.uiScale)
                    implicitWidth: Math.round(24 * Theme.uiScale)
                    implicitHeight: Math.round(24 * Theme.uiScale)
                    onClicked: {
                        const sid = agentBridge.startNewTask()
                        layoutStore.openTab("chat", agentBridge.activeSessionTitle || "Codex", "", sid, agentBridge.workspacePath, groupRoot.groupId)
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
                        iconName: "folderOpen"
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
                            const sid = agentBridge.startNewTask()
                            layoutStore.openTab("chat", agentBridge.activeSessionTitle || "Codex", "", sid, agentBridge.workspacePath, groupRoot.groupId)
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

import QtQuick
import Castor 1.0
import "../components"
import "../ui"

// Material 3 fixed-icon activity strip shared by both sidebars.
// Icons hold fixed horizontal positions with zero vertical separators;
// only the 2px bottom M3 primary indicator glides via a spatial spring.
Rectangle {
    id: strip

    property string side: "left" // "left" | "right"
    property var panelIds: []
    property string activePanelId: ""
    property bool showPlaceholders: false
    property var panelDragHost: null
    property var contextMenuHost: null

    readonly property int slotWidth: Math.round(36 * Theme.uiScale)
    readonly property int slotHeight: Math.round(35 * Theme.uiScale)
    readonly property int slotGap: Math.round(4 * Theme.uiScale)
    readonly property int sideInset: Math.round(8 * Theme.uiScale)
    readonly property int indicatorWidth: Math.round(22 * Theme.uiScale)
    readonly property int activeIndex: {
        const ids = panelIds || []
        for (let i = 0; i < ids.length; ++i) {
            if (String(ids[i]) === activePanelId) return i
        }
        return -1
    }
    readonly property bool isDropTarget: Boolean(
        panelDragHost
        && panelDragHost.panelDragActive
        && panelDragHost.panelDragTargetSide === side
    )

    signal panelActivated(string panelId)
    signal movePanelRequested(string panelId, string targetSide, int targetIndex)

    implicitHeight: Theme.activityBarHeight
    color: isDropTarget ? Theme.dropOverlayFill : "transparent"
    border.width: isDropTarget ? 1 : 0
    border.color: isDropTarget ? Theme.dropOverlayBorder : "transparent"

    Behavior on color { ColorAnimation { duration: Theme.motionInstantMs } }

    function panelMeta(panelId) {
        if (panelId === "sessions") {
            return {
                objectName: "btn_act_sessions",
                icon: "workspaces",
                label: "工作区",
                accessible: "Workspaces View"
            }
        }
        if (panelId === "files") {
            return {
                objectName: "btn_right_act_files",
                icon: "projects",
                label: "文件",
                accessible: "Files View"
            }
        }
        if (panelId === "git") {
            return {
                objectName: "btn_right_act_git",
                icon: "branch",
                label: "提交图谱",
                accessible: "Git View"
            }
        }
        return {
            objectName: "btn_act_" + panelId,
            icon: "layers",
            label: panelId,
            accessible: panelId
        }
    }

    Row {
        id: iconRow
        anchors.left: parent.left
        anchors.leftMargin: strip.sideInset
        anchors.top: parent.top
        height: strip.slotHeight
        spacing: strip.slotGap

        Repeater {
            model: strip.panelIds
            delegate: Rectangle {
                id: actBtn
                required property var modelData
                required property int index
                readonly property string pid: String(modelData || "")
                readonly property var meta: strip.panelMeta(pid)
                readonly property bool isActive: strip.activePanelId === pid
                readonly property bool isDraggingThis: Boolean(
                    strip.panelDragHost
                    && strip.panelDragHost.panelDragActive
                    && strip.panelDragHost.panelDragId === pid
                )

                objectName: actBtn.meta.objectName
                Accessible.role: Accessible.Button
                Accessible.name: actBtn.meta.accessible
                width: strip.slotWidth
                height: strip.slotHeight
                radius: Theme.radiusSm
                opacity: actBtn.isDraggingThis ? 0.38 : 1.0
                scale: actMa.pressed && !actMa.dragStarted ? 0.94 : 1.0
                color: actMa.containsMouse && !actMa.dragStarted ? Theme.sidebarHover : "transparent"

                Behavior on opacity { NumberAnimation { duration: Theme.motionInstantMs } }
                Behavior on scale {
                    enabled: Theme.motionScale > 0
                    SpringAnimation {
                        spring: Theme.springSpatialFast
                        damping: Theme.springDampingSpatialFast
                        epsilon: 0.005
                    }
                }

                VectorIcon {
                    anchors.centerIn: parent
                    width: Math.round(17 * Theme.uiScale)
                    height: Math.round(17 * Theme.uiScale)
                    name: actBtn.meta.icon
                    fill: actBtn.isActive
                    strokeWidth: actBtn.isActive ? 1.85 : 1.55
                    color: (actBtn.isActive || actMa.containsMouse) ? Theme.textPrimary : Theme.textMuted
                }

                Rectangle {
                    objectName: "badge_git_dirty"
                    visible: actBtn.pid === "git" && agentBridge.gitDirtyCount > 0
                    anchors.top: parent.top
                    anchors.right: parent.right
                    anchors.topMargin: Math.round(4 * Theme.uiScale)
                    anchors.rightMargin: Math.round(3 * Theme.uiScale)
                    z: 2
                    height: Math.round(13 * Theme.uiScale)
                    width: Math.max(height, gitBadgeText.implicitWidth + Math.round(5 * Theme.uiScale))
                    radius: height / 2
                    color: Theme.m3Primary

                    Text {
                        id: gitBadgeText
                        anchors.centerIn: parent
                        text: agentBridge.gitDirtyCount > 99 ? "99+" : String(agentBridge.gitDirtyCount)
                        font.family: Theme.uiFont
                        font.pixelSize: Math.max(8, Math.round(9 * Theme.uiScale))
                        font.weight: Font.Bold
                        color: Theme.m3PrimaryFg
                        renderType: Text.NativeRendering
                    }
                }

                CastorTooltip {
                    visible: actMa.containsMouse && !actMa.pressed && !actMa.dragStarted
                             && !(strip.panelDragHost && strip.panelDragHost.panelDragActive)
                    text: actBtn.meta.label
                }

                MouseArea {
                    id: actMa
                    anchors.fill: parent
                    acceptedButtons: Qt.LeftButton | Qt.RightButton
                    hoverEnabled: true
                    cursorShape: dragStarted ? Qt.ClosedHandCursor : Qt.PointingHandCursor

                    property bool dragStarted: false
                    property real pressSceneX: 0
                    property real pressSceneY: 0

                    onPressed: function(mouse) {
                        if (mouse.button !== Qt.LeftButton) return
                        const pt = actMa.mapToItem(null, mouse.x, mouse.y)
                        pressSceneX = pt.x
                        pressSceneY = pt.y
                        dragStarted = false
                    }

                    onPositionChanged: function(mouse) {
                        if (!(mouse.buttons & Qt.LeftButton) || !strip.panelDragHost) return
                        const pt = actMa.mapToItem(null, mouse.x, mouse.y)
                        if (!dragStarted) {
                            const dx = pt.x - pressSceneX
                            const dy = pt.y - pressSceneY
                            if ((dx * dx + dy * dy) >= 36) {
                                dragStarted = true
                                strip.panelDragHost.beginPanelDrag(
                                    actBtn.pid,
                                    actBtn.meta.icon,
                                    actBtn.meta.label,
                                    pt.x,
                                    pt.y
                                )
                            }
                        } else {
                            strip.panelDragHost.updatePanelDrag(pt.x, pt.y)
                        }
                    }

                    onReleased: function(mouse) {
                        if (mouse.button === Qt.RightButton) return
                        const wasDrag = dragStarted
                        dragStarted = false
                        if (wasDrag) {
                            if (strip.panelDragHost) {
                                const pt = actMa.mapToItem(null, mouse.x, mouse.y)
                                strip.panelDragHost.endPanelDrag(actBtn.pid, pt.x, pt.y)
                            }
                            return
                        }
                        strip.panelActivated(actBtn.pid)
                        if (actBtn.pid === "git") {
                            agentBridge.refreshGitStatus()
                        }
                    }

                    onCanceled: {
                        if (dragStarted && strip.panelDragHost) {
                            strip.panelDragHost.cancelPanelDrag()
                        }
                        dragStarted = false
                    }

                    onClicked: function(mouse) {
                        if (mouse.button !== Qt.RightButton || !strip.contextMenuHost) return
                        const otherSide = strip.side === "left" ? "right" : "left"
                        const moveLabel = strip.side === "left" ? "移到右侧栏" : "移到左侧栏"
                        const moveIcon = strip.side === "left" ? "panelRight" : "panelLeft"
                        const pid = actBtn.pid
                        strip.contextMenuHost.openContextMenu(actMa, mouse.x, mouse.y, [
                            {
                                id: "panel_move_" + otherSide,
                                label: moveLabel,
                                icon: moveIcon,
                                action: function() { strip.movePanelRequested(pid, otherSide, -1) }
                            }
                        ])
                    }
                }
            }
        }
    }

    // Gliding 2px M3 primary bottom indicator aligned to the active fixed icon slot.
    Rectangle {
        id: activeIndicator
        visible: strip.activeIndex >= 0
        y: strip.height - height - 1
        x: strip.sideInset
           + Math.max(0, strip.activeIndex) * (strip.slotWidth + strip.slotGap)
           + Math.round((strip.slotWidth - strip.indicatorWidth) * 0.5)
        width: strip.indicatorWidth
        height: 2
        radius: 1
        color: Theme.m3Primary
        z: 3

        Behavior on x {
            enabled: Theme.motionScale > 0
            SpringAnimation {
                spring: Theme.springSpatialFast
                damping: Theme.springDampingSpatialFast
                epsilon: 0.25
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

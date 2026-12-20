import QtQuick
import QtQuick.Layouts
import Castor 1.0
import "../components"
import "../ui"

// Shared ActivityBar strip used by both Left and Right sidebars.
// Hosts draggable atomic panel icons ("sessions", "files", "git") and optional disabled Left placeholders.
Rectangle {
    id: strip

    property string side: "left" // "left" | "right"
    property var panelIds: []
    property string activePanelId: ""
    property bool showPlaceholders: false
    property var panelDragHost: null
    property var contextMenuHost: null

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
                icon: "messageSquare",
                label: "项目与会话",
                accessible: "Sessions View"
            }
        }
        if (panelId === "files") {
            return {
                objectName: "btn_right_act_files",
                icon: "projects",
                label: "项目文件",
                accessible: "Files View"
            }
        }
        if (panelId === "git") {
            return {
                objectName: "btn_right_act_git",
                icon: "branch",
                label: "源代码管理",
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

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: Math.round(8 * Theme.uiScale)
        anchors.rightMargin: Math.round(8 * Theme.uiScale)
        spacing: Math.round(4 * Theme.uiScale)

        Repeater {
            model: strip.panelIds
            delegate: RowLayout {
                id: slotWrap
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

                spacing: Math.round(4 * Theme.uiScale)

                CastorDivider {
                    visible: slotWrap.index > 0
                    vertical: true
                    soft: true
                    Layout.preferredHeight: Math.round(18 * Theme.uiScale)
                    Layout.alignment: Qt.AlignVCenter
                }

                Rectangle {
                    id: actBtn
                    objectName: slotWrap.meta.objectName
                    Accessible.role: Accessible.Button
                    Accessible.name: slotWrap.meta.accessible
                    Layout.preferredWidth: Math.round(36 * Theme.uiScale)
                    Layout.preferredHeight: Math.round(32 * Theme.uiScale)
                    radius: Theme.radiusControl
                    opacity: slotWrap.isDraggingThis ? 0.4 : 1.0
                    scale: actMa.pressed && !actMa.dragStarted ? 0.92 : (actMa.containsMouse && !actMa.dragStarted ? 1.03 : 1.0)
                    color: {
                        if (slotWrap.isActive) return Theme.sidebarActiveBg
                        if (actMa.containsMouse && !actMa.dragStarted) return Theme.btnHover
                        return "transparent"
                    }

                    Behavior on color { ColorAnimation { duration: Theme.motionInstantMs } }
                    Behavior on opacity { NumberAnimation { duration: Theme.motionInstantMs } }
                    Behavior on scale {
                        NumberAnimation {
                            duration: Theme.motionFastMs
                            easing.type: Easing.BezierSpline
                            easing.bezierCurve: Theme.easeSpringPopCurve
                        }
                    }

                    VectorIcon {
                        anchors.centerIn: parent
                        width: Math.round(16 * Theme.uiScale)
                        height: Math.round(16 * Theme.uiScale)
                        name: slotWrap.meta.icon
                        color: (slotWrap.isActive || actMa.containsMouse) ? Theme.textPrimary : Theme.textSecondary
                    }

                    Rectangle {
                        objectName: "badge_git_dirty"
                        visible: slotWrap.pid === "git" && agentBridge.gitDirtyCount > 0
                        anchors.right: parent.right
                        anchors.bottom: parent.bottom
                        anchors.rightMargin: 2
                        anchors.bottomMargin: 2
                        z: 2
                        height: Math.round(13 * Theme.uiScale)
                        width: Math.max(height, gitBadgeText.implicitWidth + Math.round(5 * Theme.uiScale))
                        radius: height / 2
                        color: Theme.accent

                        Text {
                            id: gitBadgeText
                            anchors.centerIn: parent
                            text: agentBridge.gitDirtyCount > 99 ? "99+" : String(agentBridge.gitDirtyCount)
                            font.family: Theme.uiFont
                            font.pixelSize: Math.max(8, Math.round(9 * Theme.uiScale))
                            font.weight: Font.Bold
                            color: Theme.accentForeground
                            renderType: Text.NativeRendering
                        }
                    }

                    CastorTooltip {
                        visible: actMa.containsMouse && !actMa.pressed && !actMa.dragStarted
                                 && !(strip.panelDragHost && strip.panelDragHost.panelDragActive)
                        text: slotWrap.meta.label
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
                                        slotWrap.pid,
                                        slotWrap.meta.icon,
                                        slotWrap.meta.label,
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
                                    strip.panelDragHost.endPanelDrag(slotWrap.pid, pt.x, pt.y)
                                }
                                return
                            }
                            strip.panelActivated(slotWrap.pid)
                            if (slotWrap.pid === "git") {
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
                            const pid = slotWrap.pid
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

        CastorDivider {
            visible: strip.showPlaceholders && strip.panelIds.length > 0
            vertical: true
            soft: true
            Layout.preferredHeight: Math.round(18 * Theme.uiScale)
            Layout.alignment: Qt.AlignVCenter
        }

        // Disabled placeholder icon buttons retained strictly on the Left ActivityBar.
        Rectangle {
            visible: strip.showPlaceholders
            objectName: "btn_act_search"
            enabled: false
            opacity: 0.35
            Accessible.role: Accessible.Button
            Accessible.name: "Search Projects and Sessions"
            Layout.preferredWidth: Math.round(36 * Theme.uiScale)
            Layout.preferredHeight: Math.round(32 * Theme.uiScale)
            radius: Theme.radiusControl
            color: "transparent"

            VectorIcon {
                anchors.centerIn: parent
                width: Math.round(16 * Theme.uiScale)
                height: Math.round(16 * Theme.uiScale)
                name: "search"
                color: Theme.textSecondary
            }
        }

        CastorDivider {
            visible: strip.showPlaceholders
            vertical: true
            soft: true
            Layout.preferredHeight: Math.round(18 * Theme.uiScale)
            Layout.alignment: Qt.AlignVCenter
        }

        Rectangle {
            visible: strip.showPlaceholders
            objectName: "btn_new_task"
            enabled: false
            opacity: 0.35
            Accessible.role: Accessible.Button
            Accessible.name: "New Task"
            Layout.preferredWidth: Math.round(36 * Theme.uiScale)
            Layout.preferredHeight: Math.round(32 * Theme.uiScale)
            radius: Theme.radiusControl
            color: "transparent"

            VectorIcon {
                anchors.centerIn: parent
                width: Math.round(16 * Theme.uiScale)
                height: Math.round(16 * Theme.uiScale)
                name: "zap"
                color: Theme.textSecondary
            }
        }

        Item { Layout.fillWidth: true }
    }

    CastorDivider {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        soft: true
    }
}

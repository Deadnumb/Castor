import QtQuick
import QtQuick.Controls
import Castor 1.0
import "../components"
import "../ui"

// Scrollable agent chat transcript with Windows-aware stepped-yet-smooth mouse-wheel
// scrolling (delta-draining FrameAnimation for discrete wheel notches, direct 1:1 tracking
// for precision touchpads), wheel-safe auto-scroll, and floating jump-to-bottom pill.
Item {
    id: transcriptView

    property string sessionId: ""
    property var messageModel: agentBridge.messageModel
    property bool isStreaming: agentBridge.streaming
    property string providerId: agentBridge.activeProvider
    property int sidePad: Math.round(24 * Theme.uiScale)
    property int maxMeasure: Math.round(740 * Theme.uiScale)
    property alias stickToBottom: msgList.stickToBottom
    readonly property bool hasSelection: Boolean(selectionArea.hasSelection)

    signal paneActivated()
    signal contextMenuRequested(var anchorItem, real localX, real localY, string msgText)
    signal typeAheadRequested(string text)
    signal runInTerminalRequested(string commandText)

    function scrollToBottom() {
        msgList.scrollToBottom()
    }

    function copySelection() {
        return selectionArea.copySelection()
    }

    function clearSelection() {
        selectionArea.clearSelection()
    }

    TranscriptSelectionArea {
        id: selectionArea
        objectName: "chat_selection_area"
        anchors.fill: parent
        model: transcriptView.messageModel
        flickable: msgList

        onDraggingChanged: {
            if (dragging) {
                msgList.pendingWheelDelta = 0
                msgList.stickToBottom = false
                autoScrollTimer.stop()
            }
        }
        onAutoscrollStarted: {
            msgList.pendingWheelDelta = 0
            msgList.stickToBottom = false
            autoScrollTimer.stop()
        }
        onLinkActivated: function(url) {
            if (!url) return
            const trimmed = String(url).trim()
            if (/^https?:\/\//i.test(trimmed)) {
                Qt.openUrlExternally(trimmed)
            }
        }
        onTypeAheadRequested: function(text) {
            transcriptView.typeAheadRequested(text)
        }
        onInteractionActivated: transcriptView.paneActivated()

        ListView {
            id: msgList
            objectName: "chat_list"
            anchors.fill: parent
            clip: true
            interactive: false
            topMargin: Math.round(12 * Theme.uiScale)
            bottomMargin: Math.round(24 * Theme.uiScale)
            spacing: Math.round(26 * Theme.uiScale)
            boundsBehavior: Flickable.StopAtBounds
            model: transcriptView.messageModel

        property bool stickToBottom: true
        property bool _programmaticScroll: false
        property real _lastContentY: 0
        property real pendingWheelDelta: 0
        readonly property bool showJumpToBottom: !stickToBottom && contentHeight > height + Math.round(20 * Theme.uiScale)

        function scrollToBottom() {
            pendingWheelDelta = 0
            if (count <= 0) return
            _programmaticScroll = true
            cancelFlick()
            positionViewAtEnd()
            _lastContentY = contentY
            _programmaticScroll = false
        }

        Timer {
            id: autoScrollTimer
            interval: 60
            repeat: false
            onTriggered: {
                if (msgList.stickToBottom && !selectionArea.dragging && !selectionArea.hasSelection && msgList.count > 0) {
                    msgList.scrollToBottom()
                }
            }
        }

        ScrollBar.vertical: CastorScrollBar {
            id: vScrollBar
            onPressedChanged: if (pressed) msgList.pendingWheelDelta = 0
        }

        FrameAnimation {
            id: wheelSmoothAnim
            running: !castorHeadlessCheck && Math.abs(msgList.pendingWheelDelta) >= 0.5
            onTriggered: {
                const minY = msgList.originY - msgList.topMargin
                const maxY = Math.max(minY, msgList.originY + msgList.contentHeight + msgList.bottomMargin - msgList.height)
                if (maxY <= minY) { msgList.pendingWheelDelta = 0; return }
                const dt = Math.min(0.05, Math.max(0.004, frameTime))
                const tau = Math.max(0.018, (Theme.motionWheelSmoothMs / 1000.0) * 0.30)
                const frac = 1.0 - Math.exp(-dt / tau)
                let step = msgList.pendingWheelDelta * frac
                if (Math.abs(msgList.pendingWheelDelta - step) < 0.6) {
                    step = msgList.pendingWheelDelta
                    msgList.pendingWheelDelta = 0
                } else {
                    msgList.pendingWheelDelta -= step
                }
                const nextY = Math.max(minY, Math.min(maxY, msgList.contentY - step))
                msgList.cancelFlick()
                msgList.contentY = nextY
                if ((step > 0 && nextY <= minY + 0.5) || (step < 0 && nextY >= maxY - 0.5)) {
                    msgList.pendingWheelDelta = 0
                }
            }
        }

        WheelHandler {
            target: null
            blocking: false
            acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
            onWheel: function(event) {
                if (event.modifiers & Qt.ControlModifier) {
                    event.accepted = false
                    return
                }
                const dy = event.pixelDelta.y !== 0 ? event.pixelDelta.y : event.angleDelta.y
                const dx = event.pixelDelta.x !== 0 ? event.pixelDelta.x : event.angleDelta.x
                if (dy === 0 || Math.abs(dx) > Math.abs(dy)) {
                    event.accepted = false
                    return
                }
                if (dy > 0) {
                    msgList.stickToBottom = false
                    autoScrollTimer.stop()
                }
                const minY = msgList.originY - msgList.topMargin
                const maxY = Math.max(minY, msgList.originY + msgList.contentHeight + msgList.bottomMargin - msgList.height)
                if (maxY <= minY) {
                    event.accepted = false
                    return
                }
                // On Windows Qt 6, precision touchpads often report as Mouse with non-120 angleDelta.y.
                const isNotch = (event.pixelDelta.y === 0) && (event.angleDelta.y !== 0) && ((event.angleDelta.y % 120) === 0)
                if (!isNotch) {
                    msgList.pendingWheelDelta = 0
                    const step = event.pixelDelta.y !== 0 ? event.pixelDelta.y : (event.angleDelta.y * 0.55)
                    msgList.cancelFlick()
                    msgList.contentY = Math.max(minY, Math.min(maxY, msgList.contentY - step))
                } else {
                    const notchPx = (event.angleDelta.y / 120.0) * Math.round(78 * Theme.uiScale)
                    if (msgList.pendingWheelDelta !== 0 && ((msgList.pendingWheelDelta > 0) !== (notchPx > 0))) {
                        msgList.pendingWheelDelta = 0
                    }
                    const maxPending = Math.round(900 * Theme.uiScale)
                    msgList.pendingWheelDelta = Math.max(-maxPending, Math.min(maxPending, msgList.pendingWheelDelta + notchPx))
                    if (castorHeadlessCheck) {
                        const step = msgList.pendingWheelDelta
                        msgList.pendingWheelDelta = 0
                        msgList.cancelFlick()
                        msgList.contentY = Math.max(minY, Math.min(maxY, msgList.contentY - step))
                    }
                }
                event.accepted = true
            }
        }

        TapHandler {
            acceptedButtons: Qt.RightButton
            onTapped: function(eventPoint) {
                transcriptView.paneActivated()
                const localPt = msgList.mapFromItem(null, eventPoint.scenePosition.x, eventPoint.scenePosition.y)
                const contentPt = msgList.contentItem.mapFromItem(null, eventPoint.scenePosition.x, eventPoint.scenePosition.y)
                const hitIdx = msgList.indexAt(contentPt.x, contentPt.y)
                const msgText = hitIdx >= 0
                    ? (transcriptView.sessionId.length > 0
                        ? agentBridge.sessionMessageTextAt(transcriptView.sessionId, hitIdx)
                        : agentBridge.messageTextAt(hitIdx))
                    : ""
                transcriptView.contextMenuRequested(msgList, localPt.x, localPt.y, msgText)
            }
        }

        onContentYChanged: {
            if (!_programmaticScroll) {
                const maxY = Math.max(originY - topMargin, originY + contentHeight + bottomMargin - height)
                const distFromBottom = maxY - contentY
                if (contentY < _lastContentY - 1 && distFromBottom > Math.round(24 * Theme.uiScale)) {
                    stickToBottom = false
                    autoScrollTimer.stop()
                } else if (distFromBottom < Math.round(60 * Theme.uiScale)) {
                    stickToBottom = true
                }
            }
            _lastContentY = contentY
            selectionArea.notifyContentScrolled()
        }
        onCountChanged: {
            if (stickToBottom && !autoScrollTimer.running) {
                autoScrollTimer.start()
            }
        }
        onContentHeightChanged: {
            if (transcriptView.isStreaming && msgList.stickToBottom && !selectionArea.dragging && !selectionArea.hasSelection && !autoScrollTimer.running) {
                autoScrollTimer.start()
            }
        }

        delegate: ChatMessageRow {
            width: msgList.width
            sidePad: transcriptView.sidePad
            maxMeasure: transcriptView.maxMeasure
            providerId: transcriptView.providerId
            onRunInTerminalRequested: function(cmd) { transcriptView.runInTerminalRequested(cmd) }
        }
    }
    }

    Rectangle {
        id: jumpBottomBtn
        objectName: "btn_chat_scroll_bottom"
        Accessible.role: Accessible.Button
        Accessible.name: "Jump to Bottom"
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom
        anchors.bottomMargin: Math.round(10 * Theme.uiScale)
        implicitWidth: jumpRow.implicitWidth + Math.round(20 * Theme.uiScale)
        height: Math.round(30 * Theme.uiScale)
        radius: Theme.radiusControl
        color: jumpMa.containsMouse ? Theme.btnHover : Theme.composerBg
        border.width: 1
        border.color: jumpMa.containsMouse ? Theme.borderStrong : Theme.composerBorder
        opacity: msgList.showJumpToBottom ? 1.0 : 0.0
        visible: opacity > 0.01
        scale: jumpMa.pressed ? 0.94 : (msgList.showJumpToBottom ? 1.0 : 0.92)

        Behavior on opacity {
            NumberAnimation {
                duration: Math.round((msgList.showJumpToBottom ? Theme.motionFastMs : Theme.motionInstantMs) * Theme.motionScale)
                easing.type: Easing.OutCubic
            }
        }
        Behavior on scale { NumberAnimation { duration: Math.round(Theme.motionFastMs * Theme.motionScale); easing.type: Easing.BezierSpline; easing.bezierCurve: Theme.easeSpringPopCurve } }
        Behavior on color { ColorAnimation { duration: Theme.motionInstantMs } }

        Row {
            id: jumpRow
            anchors.centerIn: parent
            spacing: Math.round(5 * Theme.uiScale)

            VectorIcon {
                anchors.verticalCenter: parent.verticalCenter
                width: Math.round(12 * Theme.uiScale)
                height: Math.round(12 * Theme.uiScale)
                name: "arrowUp"
                rotation: 180
                color: Theme.textPrimary
            }

            Text {
                anchors.verticalCenter: parent.verticalCenter
                text: "回到底部"
                font.family: Theme.uiFont
                font.pixelSize: Theme.fontXs
                font.weight: Font.Medium
                color: Theme.textPrimary
                renderType: Text.NativeRendering
            }
        }

        MouseArea {
            id: jumpMa
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: {
                msgList.stickToBottom = true
                transcriptView.scrollToBottom()
            }
        }
    }
}

import QtQuick
import QtQuick.Controls
import Castor 1.0
import "../components"
import "../ui"

// Virtualized local Markdown and syntax-highlighted source file viewer backed by md4c.
Rectangle {
    id: docPane
    property string paneId: ""
    property string filePath: ""
    property string zoomCategory: "markdown"
    property var contextMenuHost: null
    property var docData: ({})
    signal paneActivated()
    color: Theme.centerBg

    onActiveFocusChanged: if (activeFocus) paneActivated()

    PointHandler {
        acceptedButtons: Qt.LeftButton | Qt.RightButton
        onActiveChanged: if (active) { docPane.paneActivated(); docPane.forceActiveFocus() }
    }

    readonly property int sidePad: Math.round(24 * Theme.uiScale)
    readonly property int effectiveSidePad: docList.width < Math.round(160 * Theme.uiScale)
        ? Math.round(14 * Theme.uiScale)
        : sidePad
    readonly property int maxMeasure: Math.round((markdownStyle ? markdownStyle.docMaxWidth : 840) * Theme.uiScale)
    readonly property int availableW: Math.max(40, docList.width - effectiveSidePad * 2)
    readonly property int contentMeasureW: (docData && docData.isMarkdown === false)
                                           ? availableW
                                           : Math.min(availableW, maxMeasure)
    property int settledMeasureW: contentMeasureW
    onContentMeasureWChanged: {
        if (!Theme.resizingLayout) {
            docMeasureTimer.stop()
            settledMeasureW = contentMeasureW
        } else if (!docMeasureTimer.running) {
            docMeasureTimer.start()
        }
    }
    Connections {
        target: Theme
        function onResizingLayoutChanged() {
            if (!Theme.resizingLayout) {
                docMeasureTimer.stop()
                docPane.settledMeasureW = docPane.contentMeasureW
            }
        }
    }
    Timer {
        id: docMeasureTimer
        interval: 55
        repeat: false
        onTriggered: docPane.settledMeasureW = docPane.contentMeasureW
    }

    function reload() {
        if (filePath && filePath.length > 0) {
            docData = agentBridge.readFileDocument(filePath)
        } else {
            docData = ({})
        }
    }

    onFilePathChanged: reload()
    Component.onCompleted: reload()

    Connections {
        target: agentBridge
        function onDarkModeChanged() { docPane.reload() }
    }

    Connections {
        target: markdownStyle
        function onStyleChanged() { docPane.reload() }
    }

    TranscriptSelectionArea {
        id: docSelectionArea
        objectName: "markdown_selection_area"
        anchors.fill: parent
        flickable: docList

        onLinkActivated: function(url) {
            if (!url) return
            const trimmed = String(url).trim()
            if (/^https?:\/\//i.test(trimmed)) {
                Qt.openUrlExternally(trimmed)
            }
        }
        onInteractionActivated: docPane.paneActivated()

        ListView {
            id: docList
            objectName: "markdown_flick"
            anchors.fill: parent
            clip: true
            interactive: false
            model: (docPane.docData && docPane.docData.blocks) ? docPane.docData.blocks : []
            spacing: Math.round((markdownStyle ? markdownStyle.blockSpacingDoc : 10) * Theme.uiScale)
            cacheBuffer: 120
            boundsBehavior: Flickable.StopAtBounds
            flickDeceleration: 3200
            maximumFlickVelocity: 2400

            property real pendingWheelDelta: 0

            header: Item {
                width: docList.width
                height: Math.round(24 * Theme.uiScale)
            }

            footer: Item {
                width: docList.width
                height: Math.round(40 * Theme.uiScale)
            }

            ScrollBar.vertical: CastorScrollBar {
                onPressedChanged: if (pressed) docList.pendingWheelDelta = 0
            }

            FrameAnimation {
                running: !castorHeadlessCheck && Math.abs(docList.pendingWheelDelta) >= 0.5
                onTriggered: {
                    const minY = docList.originY - docList.topMargin
                    const maxY = Math.max(minY, docList.originY + docList.contentHeight + docList.bottomMargin - docList.height)
                    if (maxY <= minY) { docList.pendingWheelDelta = 0; return }
                    const dt = Math.min(0.05, Math.max(0.004, frameTime))
                    const tau = Math.max(0.018, (Theme.motionWheelSmoothMs / 1000.0) * 0.30)
                    const frac = 1.0 - Math.exp(-dt / tau)
                    let step = docList.pendingWheelDelta * frac
                    if (Math.abs(docList.pendingWheelDelta - step) < 0.6) {
                        step = docList.pendingWheelDelta
                        docList.pendingWheelDelta = 0
                    } else {
                        docList.pendingWheelDelta -= step
                    }
                    const nextY = Math.max(minY, Math.min(maxY, docList.contentY - step))
                    docList.cancelFlick()
                    docList.contentY = nextY
                    if ((step > 0 && nextY <= minY + 0.5) || (step < 0 && nextY >= maxY - 0.5)) {
                        docList.pendingWheelDelta = 0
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
                    const minY = docList.originY - docList.topMargin
                    const maxY = Math.max(minY, docList.originY + docList.contentHeight + docList.bottomMargin - docList.height)
                    if (maxY <= minY) {
                        event.accepted = false
                        return
                    }
                    const isNotch = (event.pixelDelta.y === 0) && (event.angleDelta.y !== 0) && ((event.angleDelta.y % 120) === 0)
                    if (!isNotch) {
                        docList.pendingWheelDelta = 0
                        const step = event.pixelDelta.y !== 0 ? event.pixelDelta.y : (event.angleDelta.y * 0.55)
                        docList.cancelFlick()
                        docList.contentY = Math.max(minY, Math.min(maxY, docList.contentY - step))
                    } else {
                        const notchPx = (event.angleDelta.y / 120.0) * Math.round(78 * Theme.uiScale)
                        if (docList.pendingWheelDelta !== 0 && ((docList.pendingWheelDelta > 0) !== (notchPx > 0))) {
                            docList.pendingWheelDelta = 0
                        }
                        const maxPending = Math.round(900 * Theme.uiScale)
                        docList.pendingWheelDelta = Math.max(-maxPending, Math.min(maxPending, docList.pendingWheelDelta + notchPx))
                        if (castorHeadlessCheck) {
                            const step = docList.pendingWheelDelta
                            docList.pendingWheelDelta = 0
                            docList.cancelFlick()
                            docList.contentY = Math.max(minY, Math.min(maxY, docList.contentY - step))
                        }
                    }
                    event.accepted = true
                }
            }

            onContentYChanged: docSelectionArea.notifyContentScrolled()

            TapHandler {
                acceptedButtons: Qt.RightButton
                onTapped: function(eventPoint) {
                    if (!docPane.contextMenuHost) return
                    const localPt = docList.mapFromItem(null, eventPoint.scenePosition.x, eventPoint.scenePosition.y)
                    const path = docPane.filePath || ""
                    const items = []
                    if (docSelectionArea.hasSelection) {
                        items.push({ id: "md_copy_selection", label: "复制所选", icon: "copy", shortcut: "Ctrl+C", action: function() { docSelectionArea.copySelection() } })
                        items.push({ separator: true })
                    }
                    items.push({ id: "md_reload", label: "重新加载文档", icon: "refresh", action: function() { docPane.reload() } })
                    items.push({ id: "md_copy_path", label: "复制文件路径", icon: "copy", enabled: path.length > 0, action: function() { agentBridge.copyToClipboard(path) } })
                    items.push({ separator: true })
                    items.push({ id: "md_split_right", label: "向右拆分", icon: "splitV", shortcut: "Ctrl+Shift+D", action: function() { docPane.contextMenuHost.splitTabRight(docPane.paneId) } })
                    items.push({ id: "md_split_down", label: "向下拆分", icon: "splitH", shortcut: "Alt+Shift+D", action: function() { docPane.contextMenuHost.splitTabDown(docPane.paneId) } })
                    items.push({ separator: true })
                    items.push({ id: "md_close", label: "关闭选项卡", icon: "close", shortcut: "Ctrl+W", danger: true, action: function() { layoutStore.closeTab(docPane.paneId) } })
                    docPane.contextMenuHost.openContextMenu(docList, localPt.x, localPt.y, items)
                }
            }

            delegate: Item {
                id: blockRow
                required property var modelData
                required property int index
                width: docList.width
                height: blockView.implicitHeight

                MarkdownBlockView {
                    id: blockView
                    x: Math.round((parent.width - width) / 2)
                    width: docPane.settledMeasureW
                    block: blockRow.modelData
                    blockIndex: blockRow.index
                    messageSeq: 1
                    compact: false
                }
            }
        }
    }
}

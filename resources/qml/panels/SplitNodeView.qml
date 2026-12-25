import QtQuick
import Castor 1.0
import "SplitLayoutMath.js" as SplitLayoutMath

// Hyprland-style flat recursive split stage.
// Every leaf TabGroupView mounts as a flat sibling keyed by groupId so tree
// collapses never remount surviving live terminals or chats. Opening, closing,
// or zooming drives both surviving and exiting panes on the same spatial spring.
Item {
    id: stageRoot
    property var nodeData: ({})
    property var dragHost: null
    property string zoomedGroupId: ""
    property bool isTopEdge: true
    property bool isLeftEdge: true
    property bool isRightEdge: true

    property bool draggingAnySplitter: false
    property string draggingSplitId: ""
    property string hoveredSplitId: ""
    property bool _dragReconcileQueued: false

    onDraggingAnySplitterChanged: Theme.resizingLayout = draggingAnySplitter
    Component.onDestruction: if (draggingAnySplitter) Theme.resizingLayout = false

    readonly property bool animateLayout: !draggingAnySplitter && !castorHeadlessCheck && Theme.motionScale > 0

    // Persistent flat pools keyed by groupId / splitId
    property var _groupItems: ({})
    property var _exitingItems: []
    property var _sashItems: ({})
    property var _lastRects: ({})
    property var _prevTree: null
    property var _liveRatios: ({})
    property bool _initialized: false

    objectName: "split_stage"
    clip: true

    function collectGroupData(node, outMap) {
        if (!node || !node.type) return
        if (node.type === "group") {
            if (node.id) outMap[String(node.id)] = node
            return
        }
        if (node.type === "split") {
            collectGroupData(node.first, outMap)
            collectGroupData(node.second, outMap)
        }
    }

    function applyRectToSlot(slot, rect, allowAnimate) {
        if (!slot || !rect) return
        const prevAnimate = slot.animateBounds
        if (!allowAnimate) slot.animateBounds = false
        slot.normX = rect.x
        slot.normY = rect.y
        slot.normW = rect.w
        slot.normH = rect.h
        if (!allowAnimate) slot.animateBounds = prevAnimate
    }

    function finalizeExit(slot) {
        if (!slot) return
        const idx = _exitingItems.indexOf(slot)
        if (idx >= 0) _exitingItems.splice(idx, 1)
        slot.visible = false
        slot.destroy()
    }

    function syncSashes(sashes) {
        const keep = ({})
        for (let i = 0; i < sashes.length; ++i) {
            const s = sashes[i]
            const sid = s.splitId
            keep[sid] = true
            let handle = _sashItems[sid]
            if (!handle) {
                handle = sashComp.createObject(stageRoot, {
                    splitId: sid,
                    orientation: s.orientation,
                    parentRect: s.parentRect,
                    sashPos: s.pos,
                    currentRatio: s.ratio
                })
                if (handle) _sashItems[sid] = handle
            } else {
                handle.orientation = s.orientation
                handle.parentRect = s.parentRect
                handle.sashPos = s.pos
                handle.currentRatio = s.ratio
            }
            if (handle) handle.visible = true
        }
        for (const oldSid in _sashItems) {
            if (keep[oldSid]) continue
            if (draggingSplitId === oldSid) {
                draggingSplitId = ""
                draggingAnySplitter = false
            }
            const dead = _sashItems[oldSid]
            delete _sashItems[oldSid]
            if (dead) dead.destroy()
        }
    }

    function clearLiveRatioOverridesIfSynced(node) {
        if (!node || !node.type || draggingAnySplitter) return
        if (node.type === "split") {
            const sid = node.id ? String(node.id) : ""
            if (sid.length > 0 && _liveRatios[sid] !== undefined) {
                if (Math.abs(Number(node.ratio) - Number(_liveRatios[sid])) < 0.005) {
                    delete _liveRatios[sid]
                }
            }
            clearLiveRatioOverridesIfSynced(node.first)
            clearLiveRatioOverridesIfSynced(node.second)
        }
    }

    function reconcile(treeChanged) {
        const root = stageRoot.nodeData
        if (!root || !root.type) return

        if (treeChanged) clearLiveRatioOverridesIfSynced(root)

        const allLeafIds = SplitLayoutMath.collectLeafIds(root)
        const groupMap = ({})
        collectGroupData(root, groupMap)

        const layout = SplitLayoutMath.computeLayout(root, stageRoot.zoomedGroupId, _liveRatios)
        const rects = layout.rects
        const sashes = layout.sashes
        const allowAnim = stageRoot._initialized && stageRoot.animateLayout

        const leafPresence = ({})
        for (let i = 0; i < allLeafIds.length; ++i) leafPresence[allLeafIds[i]] = true

        // 1. Update existing panes, reveal zoom-restored panes, or spawn new panes from their collapse edge
        const nextPendingEnter = []
        for (let i = 0; i < allLeafIds.length; ++i) {
            const gid = allLeafIds[i]
            const rect = rects[gid]
            const gData = groupMap[gid]
            let slot = _groupItems[gid]

            if (rect) {
                if (!slot) {
                    const edge = stageRoot._initialized
                                 ? SplitLayoutMath.findCollapseEdge(root, gid)
                                 : "right"
                    const initRect = (stageRoot._initialized && allowAnim)
                                     ? SplitLayoutMath.collapseRectToEdge(rect, edge)
                                     : rect
                    slot = leafSlotComp.createObject(stageRoot, {
                        groupId: gid,
                        groupData: gData,
                        touchesLeft: rect.touchesLeft,
                        touchesTop: rect.touchesTop,
                        touchesRight: rect.touchesRight,
                        animateBounds: false,
                        normX: initRect.x,
                        normY: initRect.y,
                        normW: initRect.w,
                        normH: initRect.h,
                        targetOpacity: (stageRoot._initialized && allowAnim) ? 0.55 : 1.0,
                        contentOpacity: (stageRoot._initialized && allowAnim) ? 0.55 : 1.0,
                        z: 1,
                        enabled: true,
                        isZoomHidden: false,
                        isExiting: false
                    })
                    if (slot) {
                        _groupItems[gid] = slot
                        if (stageRoot._initialized && allowAnim) {
                            nextPendingEnter.push({ slot: slot, rect: rect })
                        } else {
                            slot.animateBounds = Qt.binding(function() { return stageRoot.animateLayout })
                        }
                    }
                } else {
                    slot.groupData = gData
                    slot.touchesLeft = rect.touchesLeft
                    slot.touchesTop = rect.touchesTop
                    slot.touchesRight = rect.touchesRight
                    slot.isExiting = false
                    slot.isZoomHidden = false
                    slot.enabled = true
                    slot.z = 1
                    slot.targetOpacity = 1.0
                    slot.contentOpacity = 1.0
                    applyRectToSlot(slot, rect, allowAnim)
                }
                _lastRects[gid] = { x: rect.x, y: rect.y, w: rect.w, h: rect.h }
            } else if (slot) {
                // Hidden by another pane's zoom: collapse gently without destroying the live TabGroupView
                const zoomEdge = SplitLayoutMath.findCollapseEdge(root, gid)
                const baseRect = _lastRects[gid] || { x: slot.normX, y: slot.normY, w: slot.normW, h: slot.normH }
                const collapsed = SplitLayoutMath.collapseRectToEdge(baseRect, zoomEdge)
                slot.groupData = gData
                slot.isZoomHidden = true
                slot.enabled = false
                slot.z = 0
                slot.targetOpacity = 0.0
                slot.contentOpacity = 0.0
                applyRectToSlot(slot, collapsed, allowAnim)
            }
        }

        // 2. Collapse & fade removed leaf panes smoothly toward their exact sibling edge
        for (const existingGid in _groupItems) {
            if (leafPresence[existingGid]) continue
            const exitingSlot = _groupItems[existingGid]
            delete _groupItems[existingGid]
            if (!exitingSlot) continue

            if (!allowAnim) {
                delete _lastRects[existingGid]
                exitingSlot.visible = false
                exitingSlot.destroy()
                continue
            }

            const exitEdge = _prevTree
                             ? SplitLayoutMath.findCollapseEdge(_prevTree, existingGid)
                             : "right"
            const fromRect = _lastRects[existingGid] || {
                x: exitingSlot.normX,
                y: exitingSlot.normY,
                w: exitingSlot.normW,
                h: exitingSlot.normH
            }
            const collapsed = SplitLayoutMath.collapseRectToEdge(fromRect, exitEdge)
            delete _lastRects[existingGid]
            exitingSlot.isExiting = true
            exitingSlot.enabled = false
            exitingSlot.z = 2
            exitingSlot.contentOpacity = 0.0
            exitingSlot.targetOpacity = 1.0
            applyRectToSlot(exitingSlot, collapsed, true)
            _exitingItems.push(exitingSlot)
        }

        // 3. Defer newly spawned pane target assignment by one tick so its enter spring starts from edge
        if (nextPendingEnter.length > 0) {
            Qt.callLater(function() {
                for (let j = 0; j < nextPendingEnter.length; ++j) {
                    const entry = nextPendingEnter[j]
                    if (!entry.slot || entry.slot.isExiting) continue
                    entry.slot.animateBounds = Qt.binding(function() { return stageRoot.animateLayout })
                    entry.slot.normX = entry.rect.x
                    entry.slot.normY = entry.rect.y
                    entry.slot.normW = entry.rect.w
                    entry.slot.normH = entry.rect.h
                    entry.slot.targetOpacity = 1.0
                    entry.slot.contentOpacity = 1.0
                }
            })
        }

        syncSashes(sashes)
        _prevTree = root
        _initialized = true
    }

    onNodeDataChanged: reconcile(true)
    onZoomedGroupIdChanged: reconcile(false)
    Component.onCompleted: reconcile(true)

    Component {
        id: leafSlotComp
        Item {
            id: leafSlot
            property string groupId: ""
            property var groupData: ({})
            property bool touchesLeft: true
            property bool touchesTop: true
            property bool touchesRight: true

            property real normX: 0.0
            property real normY: 0.0
            property real normW: 1.0
            property real normH: 1.0
            property real targetOpacity: 1.0
            property real contentOpacity: 1.0
            property bool animateBounds: false
            property bool isZoomHidden: false
            property bool isExiting: false
            property bool _exitQueued: false

            x: Math.round(normX * stageRoot.width)
            y: Math.round(normY * stageRoot.height)
            width: Math.max(0, Math.round((normX + normW) * stageRoot.width) - x)
            height: Math.max(0, Math.round((normY + normH) * stageRoot.height) - y)
            opacity: targetOpacity
            visible: isExiting ? (width > 1 && height > 1) : (opacity > 0.005 || !isZoomHidden)
            clip: true

            function maybeFinalizeExit() {
                if (isExiting && !_exitQueued && (width <= 1 || height <= 1)) {
                    _exitQueued = true
                    Qt.callLater(function() { stageRoot.finalizeExit(leafSlot) })
                }
            }
            onWidthChanged: maybeFinalizeExit()
            onHeightChanged: maybeFinalizeExit()

            Behavior on normX {
                enabled: leafSlot.animateBounds
                SpringAnimation {
                    spring: Theme.springSpatialDefault
                    damping: Theme.springDampingSpatialDefault
                    epsilon: 0.0005
                }
            }
            Behavior on normY {
                enabled: leafSlot.animateBounds
                SpringAnimation {
                    spring: Theme.springSpatialDefault
                    damping: Theme.springDampingSpatialDefault
                    epsilon: 0.0005
                }
            }
            Behavior on normW {
                enabled: leafSlot.animateBounds
                SpringAnimation {
                    spring: Theme.springSpatialDefault
                    damping: Theme.springDampingSpatialDefault
                    epsilon: 0.0005
                }
            }
            Behavior on normH {
                enabled: leafSlot.animateBounds
                SpringAnimation {
                    spring: Theme.springSpatialDefault
                    damping: Theme.springDampingSpatialDefault
                    epsilon: 0.0005
                }
            }
            Behavior on opacity {
                enabled: leafSlot.animateBounds
                NumberAnimation {
                    duration: Math.round(Theme.motionFastMs * Theme.motionScale)
                    easing.type: Easing.BezierSpline
                    easing.bezierCurve: leafSlot.isExiting || leafSlot.isZoomHidden
                                        ? Theme.easeSnappyCloseCurve
                                        : Theme.easeOutExpoCurve
                }
            }

            TabGroupView {
                anchors.fill: parent
                opacity: leafSlot.contentOpacity
                groupData: leafSlot.groupData
                dragHost: stageRoot.dragHost
                isTopEdge: leafSlot.touchesTop
                isLeftEdge: leafSlot.touchesLeft
                isRightEdge: leafSlot.touchesRight

                Behavior on opacity {
                    enabled: leafSlot.animateBounds
                    NumberAnimation {
                        duration: Math.round(Theme.motionFastMs * Theme.motionScale)
                        easing.type: Easing.BezierSpline
                        easing.bezierCurve: leafSlot.isExiting || leafSlot.isZoomHidden
                                            ? Theme.easeSnappyCloseCurve
                                            : Theme.easeOutExpoCurve
                    }
                }
            }

            // Crisp 1px left and top hairlines that glide with the pane during split animations
            Rectangle {
                visible: !leafSlot.touchesLeft && leafSlot.width > 0
                z: 10
                x: 0
                y: 0
                width: 1
                height: parent.height
                color: Theme.splitterHairline
            }
            Rectangle {
                visible: !leafSlot.touchesTop && leafSlot.height > 0
                z: 10
                x: 0
                y: 0
                width: parent.width
                height: 1
                color: Theme.splitterHairline
            }
        }
    }

    Component {
        id: sashComp
        Item {
            id: sashRoot
            property string splitId: ""
            property string orientation: "horizontal"
            property var parentRect: ({ x: 0, y: 0, w: 1, h: 1 })
            property real sashPos: 0.5
            property real currentRatio: 0.5

            readonly property bool isHorizontal: orientation !== "vertical"
            readonly property bool isDragging: stageRoot.draggingSplitId === splitId
            readonly property bool isHovered: stageRoot.hoveredSplitId === splitId

            objectName: "split_handle_" + splitId
            Accessible.role: Accessible.Separator
            Accessible.name: "Resize Split " + splitId
            z: Theme.zSplitters

            x: isHorizontal
               ? Math.round(sashPos * stageRoot.width - 4)
               : Math.round(parentRect.x * stageRoot.width)
            y: isHorizontal
               ? Math.round(parentRect.y * stageRoot.height)
               : Math.round(sashPos * stageRoot.height - 4)
            width: isHorizontal
                   ? 9
                   : Math.max(0, Math.round(parentRect.w * stageRoot.width))
            height: isHorizontal
                    ? Math.max(0, Math.round(parentRect.h * stageRoot.height))
                    : 9

            Rectangle {
                visible: sashRoot.isHovered || sashRoot.isDragging
                anchors.centerIn: parent
                width: sashRoot.isHorizontal ? 2 : parent.width
                height: sashRoot.isHorizontal ? parent.height : 2
                color: sashRoot.isDragging ? Theme.linkColor : Theme.borderStrong
            }

            MouseArea {
                id: sashMa
                anchors.fill: parent
                hoverEnabled: true
                preventStealing: true
                cursorShape: sashRoot.isHorizontal ? Qt.SplitHCursor : Qt.SplitVCursor

                onContainsMouseChanged: {
                    if (containsMouse) stageRoot.hoveredSplitId = sashRoot.splitId
                    else if (stageRoot.hoveredSplitId === sashRoot.splitId) stageRoot.hoveredSplitId = ""
                }
                onPressed: {
                    stageRoot.draggingSplitId = sashRoot.splitId
                    stageRoot.draggingAnySplitter = true
                }
                onPositionChanged: function(mouse) {
                    if (!(mouse.buttons & Qt.LeftButton)) return
                    const pt = sashMa.mapToItem(stageRoot, mouse.x, mouse.y)
                    const pr = sashRoot.parentRect
                    let nextRatio = 0.5
                    if (sashRoot.isHorizontal) {
                        const nx = pt.x / Math.max(1, stageRoot.width)
                        nextRatio = (nx - pr.x) / Math.max(0.05, pr.w)
                    } else {
                        const ny = pt.y / Math.max(1, stageRoot.height)
                        nextRatio = (ny - pr.y) / Math.max(0.05, pr.h)
                    }
                    const clamped = Math.max(0.16, Math.min(0.84, nextRatio))
                    stageRoot._liveRatios[sashRoot.splitId] = clamped
                    if (!stageRoot._dragReconcileQueued) {
                        stageRoot._dragReconcileQueued = true
                        Qt.callLater(function() {
                            stageRoot._dragReconcileQueued = false
                            stageRoot.reconcile(false)
                        })
                    }
                }
                onReleased: {
                    const finalRatio = stageRoot._liveRatios[sashRoot.splitId] !== undefined
                                       ? stageRoot._liveRatios[sashRoot.splitId]
                                       : sashRoot.currentRatio
                    stageRoot.draggingAnySplitter = false
                    stageRoot.draggingSplitId = ""
                    if (sashRoot.splitId.length > 0) {
                        layoutStore.setSplitRatio(sashRoot.splitId, finalRatio)
                    }
                }
                onCanceled: {
                    stageRoot.draggingAnySplitter = false
                    stageRoot.draggingSplitId = ""
                }
                onDoubleClicked: {
                    stageRoot._liveRatios[sashRoot.splitId] = 0.5
                    stageRoot.draggingAnySplitter = false
                    stageRoot.draggingSplitId = ""
                    stageRoot.reconcile(false)
                    if (sashRoot.splitId.length > 0) {
                        layoutStore.setSplitRatio(sashRoot.splitId, 0.5)
                    }
                }
            }
        }
    }
}

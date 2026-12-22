.pragma library

// Hyprland-style flat rect projection for recursive binary tab-group split trees.
// Projects any arbitrary tree into normalized rectangles (0..1) for every leaf group
// and interactive divider sash so surviving panes never remount on tree collapses.

function clampRatio(ratio) {
    const r = Number(ratio)
    if (isNaN(r)) return 0.5
    return Math.max(0.16, Math.min(0.84, r))
}

function collectLeafIds(node) {
    if (!node || !node.type) return []
    if (node.type === "group") {
        return node.id ? [String(node.id)] : []
    }
    if (node.type === "split") {
        return collectLeafIds(node.first).concat(collectLeafIds(node.second))
    }
    return []
}

function computeLayout(root, zoomedGroupId, ratioOverrides) {
    const rects = ({})
    const sashes = []
    if (!root || !root.type) {
        return { rects: rects, sashes: sashes }
    }

    const leaves = collectLeafIds(root)
    if (zoomedGroupId && zoomedGroupId.length > 0 && leaves.indexOf(zoomedGroupId) >= 0) {
        rects[zoomedGroupId] = {
            x: 0.0,
            y: 0.0,
            w: 1.0,
            h: 1.0,
            touchesLeft: true,
            touchesTop: true,
            touchesRight: true,
            touchesBottom: true
        }
        return { rects: rects, sashes: sashes }
    }

    function walk(node, box) {
        if (!node || !node.type) return
        if (node.type === "group") {
            if (!node.id) return
            const gid = String(node.id)
            rects[gid] = {
                x: box.x,
                y: box.y,
                w: box.w,
                h: box.h,
                touchesLeft: box.x < 0.001,
                touchesTop: box.y < 0.001,
                touchesRight: (box.x + box.w) > 0.999,
                touchesBottom: (box.y + box.h) > 0.999
            }
            return
        }
        if (node.type !== "split") return

        const sid = node.id ? String(node.id) : ""
        const rawRatio = (ratioOverrides && sid.length > 0 && ratioOverrides[sid] !== undefined)
                         ? ratioOverrides[sid]
                         : node.ratio
        const r = clampRatio(rawRatio)
        const orient = (node.orientation === "vertical") ? "vertical" : "horizontal"

        if (orient === "horizontal") {
            const w1 = box.w * r
            const w2 = box.w - w1
            if (sid.length > 0) {
                sashes.push({
                    splitId: sid,
                    orientation: "horizontal",
                    parentRect: box,
                    pos: box.x + w1,
                    ratio: r
                })
            }
            walk(node.first, { x: box.x, y: box.y, w: w1, h: box.h })
            walk(node.second, { x: box.x + w1, y: box.y, w: w2, h: box.h })
        } else {
            const h1 = box.h * r
            const h2 = box.h - h1
            if (sid.length > 0) {
                sashes.push({
                    splitId: sid,
                    orientation: "vertical",
                    parentRect: box,
                    pos: box.y + h1,
                    ratio: r
                })
            }
            walk(node.first, { x: box.x, y: box.y, w: box.w, h: h1 })
            walk(node.second, { x: box.x, y: box.y + h1, w: box.w, h: h2 })
        }
    }

    walk(root, { x: 0.0, y: 0.0, w: 1.0, h: 1.0 })
    return { rects: rects, sashes: sashes }
}

// Finds the exact edge toward which targetGroupId collapses inside its parent split.
function findCollapseEdge(root, targetGroupId) {
    if (!root || !root.type || root.type === "group") return "right"
    if (root.type !== "split") return "right"

    if (root.first && root.first.type === "group" && root.first.id === targetGroupId) {
        return root.orientation === "vertical" ? "top" : "left"
    }
    if (root.second && root.second.type === "group" && root.second.id === targetGroupId) {
        return root.orientation === "vertical" ? "bottom" : "right"
    }
    if (collectLeafIds(root.first).indexOf(targetGroupId) >= 0) {
        return findCollapseEdge(root.first, targetGroupId)
    }
    if (collectLeafIds(root.second).indexOf(targetGroupId) >= 0) {
        return findCollapseEdge(root.second, targetGroupId)
    }
    return "right"
}

// Projects a normalized rectangle flat onto its collapse edge for enter and exit springs.
function collapseRectToEdge(rect, edge) {
    if (!rect) return { x: 0.0, y: 0.0, w: 0.0, h: 0.0 }
    if (edge === "right") return { x: rect.x + rect.w, y: rect.y, w: 0.0, h: rect.h }
    if (edge === "left") return { x: rect.x, y: rect.y, w: 0.0, h: rect.h }
    if (edge === "bottom") return { x: rect.x, y: rect.y + rect.h, w: rect.w, h: 0.0 }
    return { x: rect.x, y: rect.y, w: rect.w, h: 0.0 }
}

.pragma library

// Pure hit-testing helper for tab drag-to-split drop zones across registered tab groups.
function computeDropTarget(groupRegistry, windowRoot, tabBarHeight, wx, wy) {
    for (const gid in groupRegistry) {
        const entry = groupRegistry[gid]
        if (!entry || !entry.group || !entry.group.visible) continue
        const g = entry.group
        const pt = windowRoot.mapToItem(g, wx, wy)
        if (pt.x < 0 || pt.x > g.width || pt.y < 0 || pt.y > g.height) continue

        const rx = pt.x / Math.max(1, g.width)
        const ry = (pt.y - tabBarHeight) / Math.max(1, g.height - tabBarHeight)
        let zone = "center"
        if (pt.y <= tabBarHeight) zone = "center"
        else if (rx < 0.26) zone = "left"
        else if (rx > 0.74) zone = "right"
        else if (ry < 0.25) zone = "top"
        else if (ry > 0.75) zone = "bottom"

        const gPos = g.mapToItem(windowRoot, 0, tabBarHeight)
        const gw = g.width
        const gh = Math.max(40, g.height - tabBarHeight)
        let rect = Qt.rect(gPos.x + 4, gPos.y + 4, gw - 8, gh - 8)
        if (zone === "left") rect = Qt.rect(gPos.x + 4, gPos.y + 4, gw * 0.5 - 6, gh - 8)
        else if (zone === "right") rect = Qt.rect(gPos.x + gw * 0.5 + 2, gPos.y + 4, gw * 0.5 - 6, gh - 8)
        else if (zone === "top") rect = Qt.rect(gPos.x + 4, gPos.y + 4, gw - 8, gh * 0.5 - 6)
        else if (zone === "bottom") rect = Qt.rect(gPos.x + 4, gPos.y + gh * 0.5 + 2, gw - 8, gh * 0.5 - 6)

        return { groupId: gid, zone: zone, previewRect: rect }
    }
    return { groupId: "", zone: "", previewRect: Qt.rect(0, 0, 0, 0) }
}

// Collects ordered agent sessions owned by workspace wsId for strict 1:1 tab synchronization.
function collectWorkspaceSessions(projects, wsId, projectWorkspacesFn) {
    const target = (wsId || "").trim()
    if (target.length === 0 || !projects) return []
    for (let i = 0; i < projects.length; ++i) {
        const p = projects[i]
        if (!p || !p.id) continue
        const wss = (typeof projectWorkspacesFn === "function")
            ? (projectWorkspacesFn(p.id) || [])
            : (p.workspaces || [])
        let wsObj = null
        for (let j = 0; j < wss.length; ++j) {
            if (wss[j] && wss[j].id === target) { wsObj = wss[j]; break }
        }
        if (!wsObj) continue
        const raw = p.sessions || []
        const out = []
        for (let k = 0; k < raw.length; ++k) {
            const s = raw[k]
            if (!s || !s.id) continue
            const sw = (s.workspaceId || "").trim()
            if ((sw.length > 0 && sw === target) || (sw.length === 0 && wsObj.isDefault)) {
                out.push({
                    id: s.id,
                    title: s.title || "新对话",
                    projectPath: wsObj.path || p.path || "",
                    vendor: s.vendor || ""
                })
            }
        }
        return out
    }
    return []
}

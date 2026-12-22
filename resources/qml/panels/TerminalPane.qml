import QtQuick
import Castor 1.0

// Persistent GPU terminal leaf (zooms seamlessly with Theme.uiScale, survives drag-to-split & tab switches)
Rectangle {
    id: root
    property string paneId: "term_primary_0"
    property string projectPath: ""
    property string zoomCategory: "terminal"
    property string runtimeSessionId: ""
    property var contextMenuHost: null
    signal titleUpdated(string newTitle)
    signal paneActivated()

    function detachForBackground() {
        term.detachSession()
    }

    color: Theme.terminalSurfaceBg

    onActiveFocusChanged: if (activeFocus) paneActivated()

    PointHandler {
        acceptedButtons: Qt.LeftButton | Qt.RightButton
        onActiveChanged: if (active) root.paneActivated()
    }

    CastorTerminal {
        id: term
        objectName: root.paneId
        anchors.fill: parent
        workingDirectory: root.projectPath.length > 0 ? root.projectPath : agentBridge.workspacePath
        shellCommand: terminalPrefs.shellCommand
        fontFamily: terminalPrefs.fontFamily
        fontSize: Math.max(9, Math.round(terminalPrefs.fontSizePx * Theme.uiScale))
        terminalScale: Theme.terminalScale
        fontWeight: terminalPrefs.qtFontWeight
        cursorShape: terminalPrefs.cursorShape
        defaultForeground: Theme.terminalDark ? Theme.termTextActive : Theme.textPrimary
        surfaceColor: Theme.terminalSurfaceBg
        cursorColor: Theme.terminalDark ? Theme.termTextActive : Theme.textPrimary
        runtimeSessionId: root.runtimeSessionId
        autoStart: true

        onActiveFocusChanged: if (activeFocus) root.paneActivated()

        onTitleChanged: {
            if (title.length > 0) {
                const lower = title.toLowerCase()
                root.titleUpdated(lower.indexOf("pwsh") >= 0 ? "pwsh 7" : title.slice(0, 22))
            }
        }

        onContextMenuRequested: function(mx, my, hasSel) {
            if (!root.contextMenuHost) return
            const cwd = term.workingDirectory
            root.contextMenuHost.openContextMenu(term, mx, my, [
                { id: "term_copy", label: "复制", icon: "copy", shortcut: "Ctrl+Shift+C", enabled: hasSel, action: function() { term.copySelection() } },
                { id: "term_paste", label: "粘贴", icon: "doc", shortcut: "Ctrl+Shift+V", action: function() { term.pasteClipboard() } },
                { id: "term_clear", label: "清屏", icon: "refresh", action: function() { term.clearScreen() } },
                { separator: true },
                { id: "term_split_right", label: "向右拆分", icon: "splitV", shortcut: "Ctrl+Shift+D", action: function() { root.contextMenuHost.splitTabRight(root.paneId) } },
                { id: "term_split_down", label: "向下拆分", icon: "splitH", shortcut: "Alt+Shift+D", action: function() { root.contextMenuHost.splitTabDown(root.paneId) } },
                { separator: true },
                { id: "term_restart", label: "重启终端", icon: "terminal", action: function() { term.stopShell(); term.startShell(cwd, term.shellCommand) } },
                { id: "term_close", label: "关闭选项卡", icon: "close", shortcut: "Ctrl+W", danger: true, action: function() { layoutStore.closeTab(root.paneId) } }
            ])
        }
    }
}

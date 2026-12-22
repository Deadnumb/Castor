import QtQuick
import QtQuick.Layouts
import Castor 1.0
import "../components"
import "../ui"

// Seamless GPU terminal leaf with compact footer status strip and Agent handoff bridge.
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

    function executeCommandText(cmd) {
        const trimmed = String(cmd || "").trim()
        if (trimmed.length === 0) return
        if (!term.running) {
            term.startShell(term.workingDirectory, term.shellCommand)
        }
        term.sendText(trimmed + "\r")
        term.focusTerminal()
        root.paneActivated()
    }

    function isErrorLine(line) {
        const lower = line.toLowerCase()
        return lower.indexOf("error") >= 0
            || lower.indexOf("failed") >= 0
            || lower.indexOf("fail") >= 0
            || lower.indexOf("exception") >= 0
            || lower.indexOf("panic") >= 0
            || lower.indexOf("fatal") >= 0
            || lower.indexOf("cannot") >= 0
            || lower.indexOf("not recognized") >= 0
            || lower.indexOf("undefined reference") >= 0
            || line.indexOf("报错") >= 0
            || line.indexOf("失败") >= 0
    }

    function extractErrorContext() {
        const screen = String(term.readScreenText() || "")
        if (screen.trim().length === 0) return ""
        const rawLines = screen.split("\n")
        const lines = []
        for (let k = 0; k < rawLines.length; ++k) {
            const clean = rawLines[k].replace("\r", "")
            if (clean.trim().length > 0) lines.push(clean)
        }
        if (lines.length === 0) return ""
        let lastErr = -1
        for (let i = lines.length - 1; i >= 0; --i) {
            if (root.isErrorLine(lines[i])) {
                lastErr = i
                break
            }
        }
        if (lastErr >= 0) {
            const start = Math.max(0, lastErr - 6)
            const end = Math.min(lines.length, lastErr + 8)
            return lines.slice(start, end).join("\n")
        }
        return lines.slice(Math.max(0, lines.length - 20)).join("\n")
    }

    function sendRecentErrorToAgent() {
        if (!root.contextMenuHost || !root.contextMenuHost.sendTerminalErrorToAgent) return
        const snippet = root.extractErrorContext()
        root.contextMenuHost.sendTerminalErrorToAgent(snippet)
    }

    color: Theme.terminalSurfaceBg
    border.width: 0

    onActiveFocusChanged: if (activeFocus) paneActivated()

    PointHandler {
        acceptedButtons: Qt.LeftButton | Qt.RightButton
        onActiveChanged: if (active) root.paneActivated()
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        CastorTerminal {
            id: term
            objectName: root.paneId
            Layout.fillWidth: true
            Layout.fillHeight: true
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
                    { id: "term_send_agent", label: "发给 Agent 排查", icon: "spark", action: function() { root.sendRecentErrorToAgent() } },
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

        // Compact 30px obsidian footer strip with focus indicator and quick Agent handoff
        Item {
            id: termFooter
            Layout.fillWidth: true
            Layout.preferredHeight: Math.round(30 * Theme.uiScale)

            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                height: 1
                color: Theme.termDivider
            }

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: Math.round(10 * Theme.uiScale)
                anchors.rightMargin: Math.round(12 * Theme.uiScale)
                spacing: Math.round(8 * Theme.uiScale)

                Rectangle {
                    id: sendErrBtn
                    objectName: "btn_terminal_send_error"
                    Accessible.role: Accessible.Button
                    Accessible.name: "Send Terminal Error to Agent"
                    implicitWidth: sendErrRow.implicitWidth + Math.round(12 * Theme.uiScale)
                    implicitHeight: Math.round(22 * Theme.uiScale)
                    radius: Theme.radiusSm
                    color: sendErrMa.containsMouse ? Theme.termHoverBg : "transparent"

                    Behavior on color { ColorAnimation { duration: Theme.motionInstantMs } }

                    RowLayout {
                        id: sendErrRow
                        anchors.centerIn: parent
                        spacing: Math.round(5 * Theme.uiScale)

                        VectorIcon {
                            Layout.preferredWidth: Math.round(12 * Theme.uiScale)
                            Layout.preferredHeight: Math.round(12 * Theme.uiScale)
                            name: "spark"
                            color: sendErrMa.containsMouse ? Theme.termTextActive : Theme.termTextMuted
                        }

                        Text {
                            text: "发给 Agent 排查"
                            font.family: Theme.uiFont
                            font.pixelSize: Math.max(10, Theme.fontXs - 1)
                            color: sendErrMa.containsMouse ? Theme.termTextActive : Theme.termTextMuted
                            renderType: Text.NativeRendering
                        }
                    }

                    CastorTooltip {
                        visible: sendErrMa.containsMouse && !sendErrMa.pressed
                        text: "提取终端最近输出或报错发给 Agent"
                    }

                    MouseArea {
                        id: sendErrMa
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: root.sendRecentErrorToAgent()
                    }
                }

                Item { Layout.fillWidth: true }

                RowLayout {
                    spacing: Math.round(5 * Theme.uiScale)

                    Rectangle {
                        readonly property int dotSz: Math.max(5, Math.round(6 * Theme.uiScale))
                        Layout.preferredWidth: dotSz
                        Layout.preferredHeight: dotSz
                        radius: dotSz / 2
                        color: term.activeFocus ? Theme.statusGreen : "transparent"
                        border.width: term.activeFocus ? 0 : 1
                        border.color: Theme.termTextMuted
                    }

                    Text {
                        text: term.activeFocus ? "已聚焦" : "未聚焦"
                        font.family: Theme.uiFont
                        font.pixelSize: Math.max(10, Theme.fontXs - 1)
                        color: term.activeFocus ? Theme.statusGreen : Theme.termTextMuted
                        renderType: Text.NativeRendering
                    }
                }
            }
        }
    }
}

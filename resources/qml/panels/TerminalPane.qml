import QtQuick
import Castor 1.0

// Persistent GPU terminal leaf (zooms seamlessly with Theme.uiScale, survives drag-to-split & tab switches)
Rectangle {
    id: root
    property string paneId: "term_primary_0"
    property string projectPath: ""
    property string zoomCategory: "terminal"
    signal titleUpdated(string newTitle)

    color: Theme.terminalSurfaceBg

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
        autoStart: true

        onTitleChanged: {
            if (title.length > 0) {
                const lower = title.toLowerCase()
                root.titleUpdated(lower.indexOf("pwsh") >= 0 ? "pwsh 7" : title.slice(0, 22))
            }
        }
    }
}

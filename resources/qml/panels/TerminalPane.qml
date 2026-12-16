import QtQuick
import QtQuick.Layouts
import Castor 1.0
import "../ui"

// Single universal GPU terminal leaf for arbitrary split panes
Rectangle {
    id: root
    property string paneId: "term_primary_0"
    property string paneTitle: "pwsh 7"
    signal splitHorizontalRequested()
    signal splitVerticalRequested()
    signal closeRequested()

    color: Theme.terminalSurfaceBg

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        CastorPaneHeader {
            Layout.fillWidth: true
            paneId: root.paneId
            iconName: "terminal"
            title: root.paneTitle + " · " + terminalPrefs.fontFamily
            tag: "ConPTY · 120Hz"
            darkSurface: true
            onSplitHorizontalRequested: root.splitHorizontalRequested()
            onSplitVerticalRequested: root.splitVerticalRequested()
            onCloseRequested: root.closeRequested()
        }

        CastorTerminal {
            id: term
            objectName: root.paneId
            Layout.fillWidth: true
            Layout.fillHeight: true
            workingDirectory: agentBridge.workspacePath
            shellCommand: terminalPrefs.shellCommand
            fontFamily: terminalPrefs.fontFamily
            fontSize: terminalPrefs.fontSizePx
            fontWeight: terminalPrefs.qtFontWeight
            cursorShape: terminalPrefs.cursorShape
            autoStart: true

            onActiveFocusChanged: {
                if (activeFocus) layoutStore.focusedPaneId = root.paneId
            }

            onTitleChanged: {
                if (title.length > 0) {
                    const lower = title.toLowerCase()
                    root.paneTitle = lower.indexOf("pwsh") >= 0 ? "pwsh 7" : title.slice(0, 20)
                }
            }

            Component.onCompleted: {
                if (root.paneId === "term_primary_0") {
                    Qt.callLater(focusTerminal)
                }
            }
        }
    }
}

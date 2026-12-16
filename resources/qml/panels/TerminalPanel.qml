import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Castor 1.0
import "../components"

Item {
    id: panel

    property int activeTabIndex: 0
    property int nextTabId: 2

    ListModel {
        id: tabsModel
        ListElement {
            tabId: 1
            label: "pwsh"
            splitMode: 0   // 0 = single pane, 1 = vertical split, 2 = horizontal split
        }
    }

    function addTab() {
        const id = nextTabId++
        tabsModel.append({ tabId: id, label: "pwsh", splitMode: 0 })
        activeTabIndex = tabsModel.count - 1
    }

    function closeTab(index) {
        if (tabsModel.count <= 1) {
            return
        }
        tabsModel.remove(index)
        if (activeTabIndex >= tabsModel.count) {
            activeTabIndex = tabsModel.count - 1
        }
    }

    function toggleSplit(mode) {
        if (activeTabIndex < 0 || activeTabIndex >= tabsModel.count) return
        const cur = tabsModel.get(activeTabIndex).splitMode
        tabsModel.setProperty(activeTabIndex, "splitMode", cur === mode ? 0 : mode)
    }

    function focusActiveTerminal() {
        const item = tabStack.itemAt(activeTabIndex)
        if (item && item.focusPrimary) {
            item.focusPrimary()
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // Top Window Chrome Header (aligned with center topbar, displays real memory + Win11 controls)
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 48
            color: Theme.terminalTopBarBg

            MouseArea {
                anchors.fill: parent
                onPressed: acrylic.startSystemMove()
                onDoubleClicked: acrylic.toggleMaximizeWindow()
            }

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 14
                anchors.rightMargin: 0
                spacing: 8

                VectorIcon {
                    width: 14
                    height: 14
                    name: "terminal"
                    color: Theme.textSecondary
                }

                Text {
                    text: "Terminal"
                    font.pixelSize: 13
                    font.weight: Font.Medium
                    color: Theme.textPrimary
                    renderType: Text.NativeRendering
                }

                Item { Layout.fillWidth: true }

                // Real OS Private Working Set readout
                Text {
                    objectName: "memory_badge"
                    text: acrylic.memoryText
                    font.pixelSize: 12
                    font.weight: Font.Medium
                    color: Theme.textSecondary
                    renderType: Text.NativeRendering
                    Layout.rightMargin: 6
                }

                // Native-feel Win11 frameless window buttons
                Row {
                    Layout.fillHeight: true
                    spacing: 0

                    Rectangle {
                        objectName: "btn_win_minimize"
                        Accessible.role: Accessible.Button
                        Accessible.name: "Minimize Window"
                        width: 42
                        height: parent.height
                        color: minMa.containsMouse ? Theme.btnHover : "transparent"
                        VectorIcon {
                            anchors.centerIn: parent
                            width: 12; height: 12
                            name: "minimize"
                            color: Theme.textPrimary
                            strokeWidth: 1.4
                        }
                        MouseArea {
                            id: minMa
                            anchors.fill: parent
                            hoverEnabled: true
                            onClicked: acrylic.minimizeWindow()
                        }
                    }

                    Rectangle {
                        objectName: "btn_win_maximize"
                        Accessible.role: Accessible.Button
                        Accessible.name: "Toggle Maximize"
                        width: 42
                        height: parent.height
                        color: maxMa.containsMouse ? Theme.btnHover : "transparent"
                        VectorIcon {
                            anchors.centerIn: parent
                            width: 11; height: 11
                            name: acrylic.maximized ? "restore" : "maximize"
                            color: Theme.textPrimary
                            strokeWidth: 1.4
                        }
                        MouseArea {
                            id: maxMa
                            anchors.fill: parent
                            hoverEnabled: true
                            onClicked: acrylic.toggleMaximizeWindow()
                        }
                    }

                    Rectangle {
                        objectName: "btn_win_close"
                        Accessible.role: Accessible.Button
                        Accessible.name: "Close Window"
                        width: 44
                        height: parent.height
                        color: closeWinMa.containsMouse ? Theme.dangerHoverBg : "transparent"
                        VectorIcon {
                            anchors.centerIn: parent
                            width: 11; height: 11
                            name: "close"
                            color: closeWinMa.containsMouse ? Theme.dangerHoverFg : Theme.textPrimary
                            strokeWidth: 1.5
                        }
                        MouseArea {
                            id: closeWinMa
                            anchors.fill: parent
                            hoverEnabled: true
                            onClicked: acrylic.closeWindow()
                        }
                    }
                }
            }

            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                height: 1
                color: Theme.border
            }
        }

        // Dark Frosted Acrylic Terminal Area
        Rectangle {
            Layout.fillWidth: true
            Layout.fillHeight: true
            color: Theme.terminalSurfaceBg

            ColumnLayout {
                anchors.fill: parent
                spacing: 0

                // Dark terminal tab & split bar
                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 38
                    color: Theme.terminalTabBarBg

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 10
                        anchors.rightMargin: 10
                        spacing: 6

                        Repeater {
                            model: tabsModel
                            delegate: Rectangle {
                                id: tabPill
                                required property int index
                                required property int tabId
                                required property string label
                                required property int splitMode
                                objectName: "term_tab_" + index
                                Accessible.role: Accessible.PageTab
                                Accessible.name: "Terminal Tab " + tabPill.label
                                readonly property bool isActive: index === panel.activeTabIndex

                                Layout.preferredHeight: 28
                                implicitWidth: tabRow.implicitWidth + 18
                                radius: 6
                                color: isActive ? Theme.terminalTabActiveBg
                                                : (tabMa.containsMouse ? Theme.termHoverSoftBg : "transparent")
                                border.width: isActive ? 1 : 0
                                border.color: Theme.terminalTabBorder

                                RowLayout {
                                    id: tabRow
                                    anchors.centerIn: parent
                                    spacing: 6

                                    VectorIcon {
                                        width: 12; height: 12
                                        name: "terminal"
                                        color: tabPill.isActive ? Theme.termTextSubtle : Theme.termTextMuted
                                    }

                                    Text {
                                        text: tabPill.label
                                        font.family: "Cascadia Mono"
                                        font.pixelSize: 12
                                        color: tabPill.isActive ? Theme.termTextActive : Theme.termTextMuted
                                        renderType: Text.NativeRendering
                                    }

                                    Rectangle {
                                        objectName: "btn_close_term_tab_" + tabPill.index
                                        Accessible.role: Accessible.Button
                                        Accessible.name: "Close Terminal Tab"
                                        visible: tabsModel.count > 1
                                        width: 16; height: 16; radius: 4
                                        color: closeTabMa.containsMouse ? Theme.termActiveBg : "transparent"

                                        VectorIcon {
                                            anchors.centerIn: parent
                                            width: 9; height: 9
                                            name: "close"
                                            color: Theme.termTextMuted
                                        }

                                        MouseArea {
                                            id: closeTabMa
                                            anchors.fill: parent
                                            hoverEnabled: true
                                            onClicked: panel.closeTab(tabPill.index)
                                        }
                                    }
                                }

                                MouseArea {
                                    id: tabMa
                                    anchors.fill: parent
                                    z: -1
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: {
                                        panel.activeTabIndex = tabPill.index
                                        Qt.callLater(panel.focusActiveTerminal)
                                    }
                                }
                            }
                        }

                        // "+" Create new terminal tab button
                        Rectangle {
                            objectName: "btn_term_add"
                            Accessible.role: Accessible.Button
                            Accessible.name: "New Terminal"
                            width: 26; height: 26; radius: 6
                            color: addTabMa.containsMouse ? Theme.termAddHoverBg : "transparent"

                            VectorIcon {
                                anchors.centerIn: parent
                                width: 12; height: 12
                                name: "plus"
                                color: Theme.termIconAdd
                            }

                            MouseArea {
                                id: addTabMa
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: panel.addTab()
                            }
                        }

                        Item { Layout.fillWidth: true }

                        // Split Vertical button
                        Rectangle {
                            objectName: "btn_term_split_v"
                            Accessible.role: Accessible.Button
                            Accessible.name: "Split Vertical"
                            width: 26; height: 26; radius: 6
                            readonly property bool active: tabsModel.count > panel.activeTabIndex &&
                                                           tabsModel.get(panel.activeTabIndex).splitMode === 1
                            color: active ? Theme.termActiveBg
                                          : (svMa.containsMouse ? Theme.termHoverBg : "transparent")
                            VectorIcon {
                                anchors.centerIn: parent
                                width: 13; height: 13
                                name: "splitV"
                                color: parent.active ? Theme.termIconActive : Theme.termTextMuted
                            }
                            MouseArea {
                                id: svMa
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: panel.toggleSplit(1)
                            }
                        }

                        // Split Horizontal button
                        Rectangle {
                            objectName: "btn_term_split_h"
                            Accessible.role: Accessible.Button
                            Accessible.name: "Split Horizontal"
                            width: 26; height: 26; radius: 6
                            readonly property bool active: tabsModel.count > panel.activeTabIndex &&
                                                           tabsModel.get(panel.activeTabIndex).splitMode === 2
                            color: active ? Theme.termActiveBg
                                          : (shMa.containsMouse ? Theme.termHoverBg : "transparent")
                            VectorIcon {
                                anchors.centerIn: parent
                                width: 13; height: 13
                                name: "splitH"
                                color: parent.active ? Theme.termIconActive : Theme.termTextMuted
                            }
                            MouseArea {
                                id: shMa
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: panel.toggleSplit(2)
                            }
                        }

                        // Clear active terminal button
                        Rectangle {
                            objectName: "btn_term_clear"
                            Accessible.role: Accessible.Button
                            Accessible.name: "Clear Terminal"
                            width: 26; height: 26; radius: 6
                            color: clrMa.containsMouse ? Theme.termHoverBg : "transparent"
                            VectorIcon {
                                anchors.centerIn: parent
                                width: 13; height: 13
                                name: "trash"
                                color: Theme.termTextMuted
                            }
                            MouseArea {
                                id: clrMa
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: {
                                    const item = tabStack.itemAt(panel.activeTabIndex)
                                    if (item && item.clearPrimary) item.clearPrimary()
                                }
                            }
                        }
                    }

                    Rectangle {
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.bottom: parent.bottom
                        height: 1
                        color: Theme.termDivider
                    }
                }

                // Live GPU terminal tab instances (kept alive across tab switches!)
                Item {
                    Layout.fillWidth: true
                    Layout.fillHeight: true

                    Repeater {
                        id: tabStack
                        model: tabsModel
                        delegate: Item {
                            id: tabContainer
                            required property int index
                            required property int tabId
                            required property string label
                            required property int splitMode

                            anchors.fill: parent
                            visible: index === panel.activeTabIndex

                            function focusPrimary() { primaryTerm.focusTerminal() }
                            function clearPrimary() { primaryTerm.clearScreen() }

                            SplitView {
                                anchors.fill: parent
                                orientation: tabContainer.splitMode === 2 ? Qt.Vertical : Qt.Horizontal

                                handle: Rectangle {
                                    implicitWidth: 3
                                    implicitHeight: 3
                                    color: SplitHandle.pressed ? Theme.termSplitterPressed
                                                               : (SplitHandle.hovered ? Theme.termSplitterHover : Theme.termSplitterBg)
                                }

                                CastorTerminal {
                                    id: primaryTerm
                                    objectName: "term_primary_" + tabContainer.index
                                    SplitView.fillWidth: true
                                    SplitView.fillHeight: true
                                    SplitView.minimumWidth: 160
                                    SplitView.minimumHeight: 120
                                    workingDirectory: agentBridge.workspacePath
                                    shellCommand: terminalPrefs.shellCommand
                                    fontFamily: terminalPrefs.fontFamily
                                    fontSize: terminalPrefs.fontSizePx
                                    fontWeight: terminalPrefs.qtFontWeight
                                    cursorShape: terminalPrefs.cursorShape
                                    autoStart: true

                                    onTitleChanged: {
                                        const shortName = title.toLowerCase().indexOf("pwsh") >= 0
                                                          ? "pwsh"
                                                          : (title.length > 16 ? title.slice(0, 16) : title)
                                        if (shortName.length > 0 && tabContainer.index < tabsModel.count) {
                                            tabsModel.setProperty(tabContainer.index, "label", shortName)
                                        }
                                    }

                                    Component.onCompleted: {
                                        if (tabContainer.index === 0) {
                                            Qt.callLater(focusTerminal)
                                        }
                                    }
                                }

                                // Lazy secondary split pane (ONLY created when user actually splits!)
                                Loader {
                                    active: tabContainer.splitMode !== 0
                                    visible: active
                                    SplitView.fillWidth: true
                                    SplitView.fillHeight: true
                                    SplitView.preferredWidth: tabContainer.width * 0.5
                                    SplitView.preferredHeight: tabContainer.height * 0.5
                                    SplitView.minimumWidth: 160
                                    SplitView.minimumHeight: 120

                                    sourceComponent: CastorTerminal {
                                        objectName: "term_secondary_" + tabContainer.index
                                        workingDirectory: agentBridge.workspacePath
                                        shellCommand: terminalPrefs.shellCommand
                                        fontFamily: terminalPrefs.fontFamily
                                        fontSize: terminalPrefs.fontSizePx
                                        fontWeight: terminalPrefs.qtFontWeight
                                        cursorShape: terminalPrefs.cursorShape
                                        autoStart: true
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    // Left hairline separating center white workspace from right terminal panel
    Rectangle {
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        anchors.left: parent.left
        width: 1
        color: Theme.border
    }
}

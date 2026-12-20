import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Castor 1.0
import "../components"
import "../ui"

// Reusable Project Files browser panel mountable in either Left or Right Sidebar.
// Single-click opens a preview tab; double-click promotes/pins the file tab.
ColumnLayout {
    id: panel
    objectName: "right_files_view"

    property var contextMenuHost: null
    property bool filesExpanded: true

    signal fileActivated(string title, string filePath)
    signal fileDoubleClicked(string title, string filePath)

    spacing: 0

    CastorSectionHeader {
        toggleObjectName: "btn_files_section_toggle"
        accessibleName: "Toggle Project Files"
        Layout.fillWidth: true
        expanded: panel.filesExpanded
        title: agentBridge.fileBrowserRelPath.length > 0
               ? agentBridge.fileBrowserRelPath
               : (agentBridge.workspaceName.length > 0 ? agentBridge.workspaceName : "文件")
        titleElide: Text.ElideLeft
        onToggled: panel.filesExpanded = !panel.filesExpanded

        CastorIconButton {
            visible: agentBridge.fileBrowserRelPath.length > 0
            objectName: "btn_files_up"
            accessibleName: "Parent Directory"
            iconName: "back"
            iconSize: Math.round(12 * Theme.uiScale)
            implicitWidth: Math.round(24 * Theme.uiScale)
            implicitHeight: Math.round(24 * Theme.uiScale)
            onClicked: agentBridge.browseProjectUp()
        }

        CastorIconButton {
            objectName: "btn_files_refresh"
            accessibleName: "Refresh Files"
            iconName: "refresh"
            iconSize: Math.round(12 * Theme.uiScale)
            implicitWidth: Math.round(24 * Theme.uiScale)
            implicitHeight: Math.round(24 * Theme.uiScale)
            onClicked: agentBridge.refreshProjectFiles()
        }
    }

    ListView {
        id: fileList
        objectName: "right_file_list"
        visible: panel.filesExpanded
        Layout.fillWidth: true
        Layout.fillHeight: true
        clip: true
        topMargin: Math.round(4 * Theme.uiScale)
        bottomMargin: Math.round(8 * Theme.uiScale)
        leftMargin: Math.round(6 * Theme.uiScale)
        rightMargin: Math.round(6 * Theme.uiScale)
        spacing: 2
        boundsBehavior: Flickable.StopAtBounds
        model: agentBridge.projectFiles

        ScrollBar.vertical: CastorScrollBar {}

        delegate: Rectangle {
            id: fileRow
            required property var modelData
            objectName: "file_" + modelData.name
            width: fileList.width - Math.round(12 * Theme.uiScale)
            height: Theme.rowHeight
            radius: Theme.radiusControl
            color: fileRowMa.containsMouse ? Theme.sidebarHover : "transparent"

            Behavior on color { ColorAnimation { duration: Theme.motionInstantMs } }

            Accessible.role: Accessible.ListItem
            Accessible.name: modelData.name

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: Math.round(8 * Theme.uiScale)
                anchors.rightMargin: Math.round(8 * Theme.uiScale)
                spacing: Math.round(7 * Theme.uiScale)

                VectorIcon {
                    Layout.preferredWidth: Math.round(14 * Theme.uiScale)
                    Layout.preferredHeight: Math.round(14 * Theme.uiScale)
                    name: fileRow.modelData.isDir ? "projects" : (fileRow.modelData.isMarkdown ? "doc" : "code")
                    color: Theme.textSecondary
                }

                Text {
                    Layout.fillWidth: true
                    text: fileRow.modelData.name
                    font.family: Theme.uiFont
                    font.pixelSize: Theme.fontSm
                    color: Theme.textSecondary
                    elide: Text.ElideRight
                    renderType: Text.NativeRendering
                }
            }

            MouseArea {
                id: fileRowMa
                anchors.fill: parent
                acceptedButtons: Qt.LeftButton | Qt.RightButton
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: function(mouse) {
                    if (mouse.button === Qt.RightButton) {
                        if (!panel.contextMenuHost) return
                        const isDir = Boolean(fileRow.modelData.isDir)
                        const fName = fileRow.modelData.name || ""
                        const fPath = fileRow.modelData.path || ""
                        const relPath = fileRow.modelData.relPath || fName
                        if (isDir) {
                            panel.contextMenuHost.openContextMenu(fileRowMa, mouse.x, mouse.y, [
                                { id: "dir_enter", label: "进入文件夹", icon: "projects", action: function() { agentBridge.browseProjectSubdir(relPath) } },
                                { id: "dir_open_term", label: "在此目录打开终端", icon: "terminal", enabled: fPath.length > 0, action: function() { layoutStore.openTab("terminal", "pwsh 7", "", "", fPath) } },
                                { separator: true },
                                { id: "dir_copy_path", label: "复制路径", icon: "copy", enabled: fPath.length > 0, action: function() { agentBridge.copyToClipboard(fPath) } },
                                { id: "dir_refresh", label: "刷新文件列表", icon: "refresh", action: function() { agentBridge.refreshProjectFiles() } }
                            ])
                        } else {
                            panel.contextMenuHost.openContextMenu(fileRowMa, mouse.x, mouse.y, [
                                { id: "file_open", label: "打开文件", icon: "code", action: function() { panel.fileDoubleClicked(fName, fPath) } },
                                { id: "file_split_right", label: "在右侧分屏打开", icon: "splitV", action: function() {
                                    const tid = layoutStore.openTab("file", fName, fPath, "", agentBridge.workspacePath)
                                    const gid = layoutStore.groupIdForTab(tid)
                                    if (gid) layoutStore.moveOrSplitTab(tid, gid, "right")
                                } },
                                { separator: true },
                                { id: "file_copy_abs", label: "复制绝对路径", icon: "copy", enabled: fPath.length > 0, action: function() { agentBridge.copyToClipboard(fPath) } },
                                { id: "file_copy_rel", label: "复制相对路径", icon: "doc", enabled: relPath.length > 0, action: function() { agentBridge.copyToClipboard(relPath) } },
                                { separator: true },
                                { id: "file_refresh", label: "刷新文件列表", icon: "refresh", action: function() { agentBridge.refreshProjectFiles() } }
                            ])
                        }
                        return
                    }
                    if (fileRow.modelData.isDir) {
                        agentBridge.browseProjectSubdir(fileRow.modelData.relPath)
                    } else {
                        panel.fileActivated(fileRow.modelData.name, fileRow.modelData.path)
                    }
                }
                onDoubleClicked: function(mouse) {
                    if (mouse.button !== Qt.LeftButton || fileRow.modelData.isDir) return
                    panel.fileDoubleClicked(fileRow.modelData.name, fileRow.modelData.path)
                }
            }
        }
    }

    Item {
        visible: !panel.filesExpanded
        Layout.fillHeight: true
    }
}

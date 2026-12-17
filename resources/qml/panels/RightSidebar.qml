import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Castor 1.0
import "../components"
import "../ui"

// Independent collapsible Right Sidebar (real project file tree, distinct from workbench split panes)
Rectangle {
    id: rightBar
    objectName: "right_sidebar"
    color: Theme.rightSidebarBg
    clip: true

    signal fileActivated(string title, string filePath)
    signal closeRequested()

    CastorDivider {
        vertical: true
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        anchors.left: parent.left
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.leftMargin: 1
        spacing: 0

        // Header
        Item {
            Layout.fillWidth: true
            Layout.preferredHeight: Theme.tabBarHeight

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: Math.round(12 * Theme.uiScale)
                anchors.rightMargin: Math.round(6 * Theme.uiScale)
                spacing: Math.round(6 * Theme.uiScale)

                Text {
                    Layout.fillWidth: true
                    text: agentBridge.fileBrowserRelPath.length > 0
                          ? agentBridge.fileBrowserRelPath
                          : (agentBridge.workspaceName.length > 0 ? agentBridge.workspaceName : "文件")
                    font.family: Theme.uiFont
                    font.pixelSize: Theme.fontSm
                    font.weight: Font.DemiBold
                    color: Theme.textPrimary
                    elide: Text.ElideLeft
                    renderType: Text.NativeRendering
                }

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

                CastorIconButton {
                    objectName: "btn_close_right_sidebar"
                    accessibleName: "Close Right Sidebar"
                    iconName: "close"
                    iconSize: Math.round(12 * Theme.uiScale)
                    implicitWidth: Math.round(24 * Theme.uiScale)
                    implicitHeight: Math.round(24 * Theme.uiScale)
                    onClicked: rightBar.closeRequested()
                }
            }

            CastorDivider {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
            }
        }

        // File List
        ListView {
            id: fileList
            objectName: "right_file_list"
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            topMargin: Math.round(6 * Theme.uiScale)
            bottomMargin: Math.round(8 * Theme.uiScale)
            leftMargin: Math.round(6 * Theme.uiScale)
            rightMargin: Math.round(6 * Theme.uiScale)
            spacing: 2
            boundsBehavior: Flickable.StopAtBounds
            model: agentBridge.projectFiles

            ScrollBar.vertical: ScrollBar {
                policy: ScrollBar.AsNeeded
                width: 6
            }

            delegate: CastorTreeRow {
                required property var modelData
                objectName: "file_" + modelData.name
                width: fileList.width - Math.round(12 * Theme.uiScale)
                leftIndent: 8
                iconName: modelData.isDir ? "projects" : (modelData.isMarkdown ? "doc" : "code")
                label: modelData.name
                onClicked: {
                    if (modelData.isDir) {
                        agentBridge.browseProjectSubdir(modelData.relPath)
                    } else {
                        rightBar.fileActivated(modelData.name, modelData.path)
                    }
                }
            }
        }
    }
}

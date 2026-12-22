import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Castor 1.0
import "../components"
import "../ui"

// Workspace configuration modal: rename, monochrome icon, layout reset, and a guarded
// two-step deletion flow. Hosted by Main.qml and driven by the sidebar tree.
CastorPopup {
    id: dialog
    objectName: "workspace_settings_popup"
    modal: true
    anchors.centerIn: Overlay.overlay
    padding: Math.round(18 * Theme.uiScale)
    width: Math.min(parent ? (parent.width - Math.round(48 * Theme.uiScale)) : 480, Math.round(460 * Theme.uiScale))
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

    property var projectObj: null
    property var wsObj: null
    property int sessionCount: 0
    property string mode: "settings" // "settings" | "confirmDelete"
    property string selectedIcon: "layers"
    property bool deleteSessions: false
    property bool layoutResetDone: false

    readonly property string wsId: wsObj ? String(wsObj.id || "") : ""
    readonly property string wsName: wsObj ? String(wsObj.name || "") : ""
    // Icon names must exist under resources/icons/ui/ so VectorIcon renders them crisply.
    readonly property var iconChoices: ["layers", "code", "terminal", "spark", "box", "globe", "branch", "search", "brain", "cpu", "zap", "doc"]

    function openForWorkspace(project, workspace, sessions) {
        projectObj = project
        wsObj = workspace
        sessionCount = sessions || 0
        mode = "settings"
        nameField.text = wsName
        selectedIcon = (wsObj && wsObj.iconName && String(wsObj.iconName).length > 0) ? String(wsObj.iconName) : "layers"
        deleteSessions = false
        layoutResetDone = false
        open()
        Qt.callLater(function() { if (mode === "settings") nameField.focusInput() })
    }

    function openDeleteConfirm(project, workspace, sessions) {
        projectObj = project
        wsObj = workspace
        sessionCount = sessions || 0
        mode = "confirmDelete"
        deleteSessions = false
        open()
    }

    // Removal always succeeds: layout state and session tabs are cleaned up alongside the workspace.
    function confirmDelete() {
        const oldId = wsId
        close()
        agentBridge.removeWorkspace(oldId, deleteSessions)
        layoutStore.removeWorkspaceLayout(oldId)
        if (agentBridge.activeWorkspaceId.length > 0) layoutStore.switchWorkspace(agentBridge.activeWorkspaceId)
    }

    function saveSettings() {
        const trimmed = nameField.text.trim()
        if (wsId.length > 0 && trimmed.length > 0) {
            agentBridge.updateWorkspaceSettings(wsId, trimmed, selectedIcon)
        }
        close()
    }

    component DangerButton: Rectangle {
        id: dangerRoot
        objectName: "ws_danger_button"
        property string label: ""
        property string accessibleName: label
        signal clicked()

        implicitHeight: Math.round(30 * Theme.uiScale)
        implicitWidth: dangerRow.implicitWidth + Math.round(20 * Theme.uiScale)
        radius: Theme.radiusControl
        color: dangerMa.containsMouse ? Theme.diffDelBg : "transparent"
        border.width: 1
        border.color: Theme.statusFailed
        scale: dangerMa.pressed ? 0.96 : 1.0

        Behavior on color { ColorAnimation { duration: Theme.motionInstantMs } }
        Behavior on scale {
            NumberAnimation {
                duration: Theme.motionFastMs
                easing.type: Easing.BezierSpline
                easing.bezierCurve: Theme.easeSpringPopCurve
            }
        }

        Accessible.role: Accessible.Button
        Accessible.name: dangerRoot.accessibleName

        RowLayout {
            id: dangerRow
            anchors.centerIn: parent
            spacing: Math.round(6 * Theme.uiScale)

            VectorIcon {
                Layout.preferredWidth: Math.round(13 * Theme.uiScale)
                Layout.preferredHeight: Math.round(13 * Theme.uiScale)
                name: "close"
                color: dangerMa.containsMouse ? Theme.statusFailed : Theme.textSecondary
            }

            Text {
                text: dangerRoot.label
                font.family: Theme.uiFont
                font.pixelSize: Theme.fontSm
                font.weight: Font.Medium
                color: dangerMa.containsMouse ? Theme.statusFailed : Theme.textSecondary
                renderType: Text.NativeRendering
            }
        }

        MouseArea {
            id: dangerMa
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: dangerRoot.clicked()
        }
    }

    component DeleteChoiceRow: Rectangle {
        id: choiceRow
        objectName: "ws_delete_choice"
        property string label: ""
        property bool checked: false
        signal chosen()

        implicitHeight: Math.round(34 * Theme.uiScale)
        radius: Theme.radiusControl
        color: checked ? Theme.sidebarActiveBg : (choiceMa.containsMouse ? Theme.sidebarHover : Theme.inputBg)
        border.width: checked ? 1 : 0
        border.color: Theme.borderStrong

        Behavior on color { ColorAnimation { duration: Theme.motionInstantMs } }

        Accessible.role: Accessible.RadioButton
        Accessible.name: label

        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: Math.round(10 * Theme.uiScale)
            anchors.rightMargin: Math.round(10 * Theme.uiScale)
            spacing: Math.round(8 * Theme.uiScale)

            Rectangle {
                readonly property int dotSz: Math.round(12 * Theme.uiScale)
                Layout.preferredWidth: dotSz
                Layout.preferredHeight: dotSz
                radius: dotSz / 2
                color: Theme.inputBg
                border.width: 1
                border.color: choiceRow.checked ? Theme.accent : Theme.borderStrong

                Rectangle {
                    visible: choiceRow.checked
                    anchors.centerIn: parent
                    width: Math.round(6 * Theme.uiScale)
                    height: width
                    radius: width / 2
                    color: Theme.accent
                }
            }

            Text {
                Layout.fillWidth: true
                text: choiceRow.label
                font.family: Theme.uiFont
                font.pixelSize: Theme.fontSm
                font.weight: choiceRow.checked ? Font.DemiBold : Font.Medium
                color: choiceRow.checked ? Theme.textPrimary : Theme.textSecondary
                elide: Text.ElideRight
                renderType: Text.NativeRendering
            }
        }

        MouseArea {
            id: choiceMa
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: choiceRow.chosen()
        }
    }

    contentItem: ColumnLayout {
        spacing: Math.round(12 * Theme.uiScale)

        // Header
        RowLayout {
            Layout.fillWidth: true
            spacing: Math.round(8 * Theme.uiScale)

            VectorIcon {
                Layout.preferredWidth: Math.round(16 * Theme.uiScale)
                Layout.preferredHeight: Math.round(16 * Theme.uiScale)
                name: dialog.mode === "confirmDelete" ? "close" : "settings"
                color: dialog.mode === "confirmDelete" ? Theme.statusFailed : Theme.textSecondary
            }

            Text {
                text: dialog.mode === "confirmDelete" ? "删除工作区" : "工作区设置"
                font.family: Theme.uiFont
                font.pixelSize: Theme.fontLg
                font.weight: Font.DemiBold
                color: Theme.textPrimary
                renderType: Text.NativeRendering
            }

            Item { Layout.fillWidth: true }

            CastorIconButton {
                objectName: "btn_close_ws_settings"
                accessibleName: "Close Dialog"
                tooltipText: "关闭"
                tooltipShortcut: "Esc"
                iconName: "close"
                iconSize: Math.round(13 * Theme.uiScale)
                implicitWidth: Math.round(26 * Theme.uiScale)
                implicitHeight: Math.round(26 * Theme.uiScale)
                onClicked: dialog.close()
            }
        }

        // Settings pane
        ColumnLayout {
            visible: dialog.mode === "settings"
            Layout.fillWidth: true
            spacing: Math.round(10 * Theme.uiScale)

            ColumnLayout {
                Layout.fillWidth: true
                spacing: Math.round(5 * Theme.uiScale)

                Text {
                    text: "名称"
                    font.family: Theme.uiFont
                    font.pixelSize: Theme.fontXs
                    font.weight: Font.Medium
                    color: Theme.textSecondary
                    renderType: Text.NativeRendering
                }

                CastorTextField {
                    id: nameField
                    objectName: "ws_settings_name_box"
                    Layout.fillWidth: true
                    inputObjectName: "ws_settings_name_input"
                    leadingText: "Aa"
                    placeholderText: "工作区名称"
                    accessibleName: "Workspace Name"
                    onAccepted: dialog.saveSettings()
                }
            }

            ColumnLayout {
                Layout.fillWidth: true
                spacing: Math.round(5 * Theme.uiScale)

                Text {
                    text: "图标"
                    font.family: Theme.uiFont
                    font.pixelSize: Theme.fontXs
                    font.weight: Font.Medium
                    color: Theme.textSecondary
                    renderType: Text.NativeRendering
                }

                Flow {
                    Layout.fillWidth: true
                    spacing: Math.round(5 * Theme.uiScale)

                    Repeater {
                        model: dialog.iconChoices
                        delegate: Rectangle {
                            id: iconCell
                            required property string modelData
                            readonly property bool isSelected: dialog.selectedIcon === iconCell.modelData

                            objectName: "ws_icon_" + iconCell.modelData
                            Accessible.role: Accessible.RadioButton
                            Accessible.name: "Workspace icon " + iconCell.modelData

                            width: Math.round(30 * Theme.uiScale)
                            height: Math.round(30 * Theme.uiScale)
                            radius: Theme.radiusControl
                            color: isSelected ? Theme.sidebarActiveBg : (iconHover.hovered ? Theme.sidebarHover : Theme.inputBg)
                            border.width: isSelected ? 1 : 0
                            border.color: Theme.borderStrong

                            Behavior on color { ColorAnimation { duration: Theme.motionInstantMs } }

                            HoverHandler { id: iconHover }

                            VectorIcon {
                                anchors.centerIn: parent
                                width: Math.round(16 * Theme.uiScale)
                                height: Math.round(16 * Theme.uiScale)
                                name: iconCell.modelData
                                color: iconCell.isSelected ? Theme.textPrimary : Theme.textSecondary
                            }

                            MouseArea {
                                anchors.fill: parent
                                cursorShape: Qt.PointingHandCursor
                                onClicked: dialog.selectedIcon = iconCell.modelData
                            }
                        }
                    }
                }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: Math.round(8 * Theme.uiScale)

                CastorButton {
                    objectName: "btn_ws_reset_layout"
                    accessibleName: "Reset Workspace Layout"
                    text: dialog.layoutResetDone ? "已重置" : "重置布局"
                    iconName: dialog.layoutResetDone ? "check" : "refresh"
                    variant: "surface"
                    onClicked: {
                        if (layoutStore.resetWorkspaceLayout(dialog.wsId)) dialog.layoutResetDone = true
                    }
                }

                Item { Layout.fillWidth: true }

                DangerButton {
                    objectName: "btn_ws_settings_delete"
                    Accessible.name: "删除工作区"
                    label: "删除工作区"
                    onClicked: dialog.mode = "confirmDelete"
                }
            }

            RowLayout {
                Layout.fillWidth: true
                Layout.topMargin: Math.round(6 * Theme.uiScale)
                spacing: Math.round(8 * Theme.uiScale)

                Item { Layout.fillWidth: true }

                CastorButton {
                    objectName: "btn_ws_settings_cancel"
                    text: "取消"
                    variant: "ghost"
                    onClicked: dialog.close()
                }

                CastorButton {
                    objectName: "btn_ws_settings_save"
                    text: "保存"
                    variant: "accent"
                    enabled: nameField.text.trim().length > 0
                    opacity: enabled ? 1.0 : 0.45
                    onClicked: dialog.saveSettings()
                }
            }
        }

        // Delete confirmation pane
        ColumnLayout {
            visible: dialog.mode === "confirmDelete"
            Layout.fillWidth: true
            spacing: Math.round(10 * Theme.uiScale)

            Text {
                Layout.fillWidth: true
                text: dialog.wsName
                font.family: Theme.uiFont
                font.pixelSize: Theme.fontMd
                font.weight: Font.DemiBold
                color: Theme.textPrimary
                elide: Text.ElideRight
                renderType: Text.NativeRendering
            }

            Text {
                Layout.fillWidth: true
                visible: dialog.sessionCount > 0
                text: dialog.sessionCount > 0 ? ("该工作区包含 " + dialog.sessionCount + " 个会话") : "该工作区没有任何会话。"
                font.family: Theme.uiFont
                font.pixelSize: Theme.fontSm
                color: Theme.textSecondary
                renderType: Text.NativeRendering
            }

            ColumnLayout {
                visible: dialog.sessionCount > 0
                Layout.fillWidth: true
                spacing: Math.round(6 * Theme.uiScale)

                DeleteChoiceRow {
                    objectName: "opt_ws_keep_sessions"
                    Layout.fillWidth: true
                    label: "保留会话并移至其他工作区"
                    checked: !dialog.deleteSessions
                    onChosen: dialog.deleteSessions = false
                }

                DeleteChoiceRow {
                    objectName: "opt_ws_delete_sessions"
                    Layout.fillWidth: true
                    label: "同时删除其中的会话"
                    checked: dialog.deleteSessions
                    onChosen: dialog.deleteSessions = true
                }
            }

            RowLayout {
                Layout.fillWidth: true
                Layout.topMargin: Math.round(6 * Theme.uiScale)
                spacing: Math.round(8 * Theme.uiScale)

                Item { Layout.fillWidth: true }

                CastorButton {
                    objectName: "btn_ws_confirm_cancel"
                    text: "取消"
                    variant: "ghost"
                    onClicked: dialog.close()
                }

                CastorButton {
                    objectName: "btn_ws_confirm_delete"
                    text: "确认删除"
                    iconName: "close"
                    variant: "accent"
                    onClicked: dialog.confirmDelete()
                }
            }
        }
    }
}

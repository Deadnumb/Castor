import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Castor 1.0
import "../ui"

// Conservative unsaved-changes guard dialog for closing dirty tabs or exiting with dirty files.
CastorPopup {
    id: dialog
    objectName: "unsaved_changes_dialog"
    modal: true
    anchors.centerIn: Overlay.overlay
    closePolicy: Popup.CloseOnEscape
    padding: Math.round(20 * Theme.uiScale)
    width: Math.min(parent ? (parent.width - Math.round(48 * Theme.uiScale)) : 440, Math.round(440 * Theme.uiScale))

    property string mode: "tab" // "tab" | "window"
    property string targetTabId: ""
    property string targetTitle: ""
    property var dirtyItems: []
    property bool _resolved: false

    signal saveRequested(string mode, string targetTabId)
    signal discardRequested(string mode, string targetTabId)
    signal cancelRequested()

    function openForTab(tabId, title) {
        mode = "tab"
        targetTabId = tabId || ""
        targetTitle = (title && title.length > 0) ? title : "未命名文件"
        dirtyItems = []
        _resolved = false
        open()
    }

    function openForWindow(items) {
        mode = "window"
        targetTabId = ""
        targetTitle = ""
        dirtyItems = Array.isArray(items) ? items : []
        _resolved = false
        open()
    }

    onClosed: {
        if (!_resolved) {
            _resolved = true
            cancelRequested()
        }
    }

    ColumnLayout {
        width: parent.width
        spacing: Math.round(14 * Theme.uiScale)

        Text {
            Layout.fillWidth: true
            text: dialog.mode === "window"
                  ? ("有 " + dialog.dirtyItems.length + " 个文件尚未保存")
                  : ("是否保存对 \"" + dialog.targetTitle + "\" 的更改？")
            font.family: Theme.uiFont
            font.pixelSize: Theme.fontMd
            font.weight: Font.DemiBold
            color: Theme.textPrimary
            wrapMode: Text.Wrap
            renderType: Text.NativeRendering
        }

        Text {
            Layout.fillWidth: true
            text: "如果不保存，你的更改将会丢失。"
            font.family: Theme.uiFont
            font.pixelSize: Theme.fontSm
            color: Theme.textSecondary
            wrapMode: Text.Wrap
            renderType: Text.NativeRendering
        }

        Rectangle {
            Layout.fillWidth: true
            visible: dialog.mode === "window" && dialog.dirtyItems.length > 0
            implicitHeight: dirtyListCol.implicitHeight + Math.round(16 * Theme.uiScale)
            radius: Theme.radiusControl
            color: Theme.centerSubtleBg
            border.width: 1
            border.color: Theme.borderSoft

            ColumnLayout {
                id: dirtyListCol
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                anchors.leftMargin: Math.round(12 * Theme.uiScale)
                anchors.rightMargin: Math.round(12 * Theme.uiScale)
                spacing: Math.round(4 * Theme.uiScale)

                Repeater {
                    model: dialog.dirtyItems.slice(0, 5)
                    delegate: RowLayout {
                        required property var modelData
                        Layout.fillWidth: true
                        spacing: Math.round(8 * Theme.uiScale)

                        Rectangle {
                            readonly property int dotSize: Math.round(6 * Theme.uiScale)
                            Layout.preferredWidth: dotSize
                            Layout.preferredHeight: dotSize
                            radius: dotSize / 2
                            color: Theme.calloutWarningAccent
                        }

                        Text {
                            Layout.fillWidth: true
                            text: (modelData && modelData.title) ? modelData.title : ((modelData && modelData.tabId) ? modelData.tabId : "未命名文件")
                            font.family: Theme.uiFont
                            font.pixelSize: Theme.fontXs
                            color: Theme.textPrimary
                            elide: Text.ElideRight
                            renderType: Text.NativeRendering
                        }
                    }
                }

                Text {
                    visible: dialog.dirtyItems.length > 5
                    text: "...以及另外 " + (dialog.dirtyItems.length - 5) + " 个文件"
                    font.family: Theme.uiFont
                    font.pixelSize: Theme.fontXs
                    color: Theme.textMuted
                    renderType: Text.NativeRendering
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.topMargin: Math.round(4 * Theme.uiScale)
            spacing: Math.round(8 * Theme.uiScale)

            Item { Layout.fillWidth: true }

            CastorButton {
                objectName: "btn_unsaved_cancel"
                accessibleName: "Cancel"
                text: "取消"
                variant: "ghost"
                onClicked: {
                    dialog._resolved = true
                    dialog.close()
                    dialog.cancelRequested()
                }
            }

            CastorButton {
                objectName: "btn_unsaved_discard"
                accessibleName: "Don't Save"
                text: "不保存"
                variant: "surface"
                onClicked: {
                    dialog._resolved = true
                    const m = dialog.mode
                    const tid = dialog.targetTabId
                    dialog.close()
                    dialog.discardRequested(m, tid)
                }
            }

            CastorButton {
                objectName: "btn_unsaved_save"
                accessibleName: "Save"
                text: "保存"
                variant: "accent"
                onClicked: {
                    dialog._resolved = true
                    const m = dialog.mode
                    const tid = dialog.targetTabId
                    dialog.close()
                    dialog.saveRequested(m, tid)
                }
            }
        }
    }
}

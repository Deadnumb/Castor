import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Castor 1.0
import "../components"

// Single-instance reusable right-click context menu backed by CastorPopup.
// Mounted once on the main window so lists and trees never allocate per-row popups.
CastorPopup {
    id: menu
    objectName: "castor_context_menu"
    padding: Math.round(5 * Theme.uiScale)
    width: Math.round(236 * Theme.uiScale)
    focus: true
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

    // Each entry: { separator: true } OR { id, label, icon, shortcut, danger, enabled, action }
    property var items: []
    property int hoveredIndex: -1

    function openAt(anchorItem, localX, localY, menuItems) {
        if (!menuItems || menuItems.length === 0) return
        items = menuItems
        hoveredIndex = -1

        const root = Overlay.overlay
        let gx = localX
        let gy = localY
        if (anchorItem && root) {
            const pt = anchorItem.mapToItem(root, localX, localY)
            gx = pt.x
            gy = pt.y
        }

        // Estimate height upfront so viewport clamping flips smoothly before pop-in.
        let estH = padding * 2
        for (let i = 0; i < items.length; ++i) {
            estH += items[i].separator ? Math.round(9 * Theme.uiScale) : Math.round(32 * Theme.uiScale)
        }

        const margin = Math.round(8 * Theme.uiScale)
        const maxW = root ? root.width : 1280
        const maxH = root ? root.height : 800
        const flipX = (gx + width + margin > maxW)
        const flipY = (gy + estH + margin > maxH)

        const rawX = flipX ? (gx - width) : gx
        const rawY = flipY ? (gy - estH) : gy
        x = Math.max(margin, Math.min(Math.max(margin, maxW - width - margin), Math.round(rawX)))
        y = Math.max(margin, Math.min(Math.max(margin, maxH - estH - margin), Math.round(rawY)))
        transformOrigin = flipY
            ? (flipX ? Item.BottomRight : Item.BottomLeft)
            : (flipX ? Item.TopRight : Item.TopLeft)

        open()
    }

    function triggerItem(entry) {
        if (!entry || entry.separator || entry.enabled === false) return
        const fn = entry.action
        close()
        if (typeof fn === "function") {
            // Defer invocation one tick so menu dismissal completes before heavy or modal actions.
            Qt.callLater(fn)
        }
    }

    contentItem: ColumnLayout {
        spacing: Math.round(2 * Theme.uiScale)

        Repeater {
            model: menu.items
            delegate: Item {
                id: slot
                required property var modelData
                required property int index
                readonly property bool isSep: Boolean(modelData.separator)
                readonly property bool isEnabled: modelData.enabled !== false
                readonly property bool isDanger: Boolean(modelData.danger)

                Layout.fillWidth: true
                Layout.preferredHeight: isSep ? Math.round(9 * Theme.uiScale) : Math.round(30 * Theme.uiScale)

                CastorDivider {
                    visible: slot.isSep
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.leftMargin: Math.round(4 * Theme.uiScale)
                    anchors.rightMargin: Math.round(4 * Theme.uiScale)
                    soft: true
                }

                Rectangle {
                    visible: !slot.isSep
                    objectName: slot.modelData.id ? ("ctx_" + slot.modelData.id) : ("ctx_item_" + slot.index)
                    Accessible.role: Accessible.MenuItem
                    Accessible.name: slot.modelData.label || ""
                    anchors.fill: parent
                    radius: Theme.radiusControl
                    color: {
                        if (!slot.isEnabled) return "transparent"
                        if (slot.isDanger && rowMa.containsMouse) return Theme.diffDelBg
                        if (rowMa.containsMouse) return Theme.sidebarHover
                        return "transparent"
                    }

                    Behavior on color { ColorAnimation { duration: Theme.motionInstantMs } }

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: Math.round(8 * Theme.uiScale)
                        anchors.rightMargin: Math.round(8 * Theme.uiScale)
                        spacing: Math.round(9 * Theme.uiScale)
                        opacity: slot.isEnabled ? 1.0 : 0.42

                        Item {
                            Layout.preferredWidth: Math.round(15 * Theme.uiScale)
                            Layout.preferredHeight: Math.round(15 * Theme.uiScale)

                            VectorIcon {
                                visible: Boolean(slot.modelData.icon && slot.modelData.icon.length > 0)
                                anchors.centerIn: parent
                                width: Math.round(14 * Theme.uiScale)
                                height: Math.round(14 * Theme.uiScale)
                                name: slot.modelData.icon || ""
                                color: slot.isDanger ? Theme.statusFailed : Theme.textSecondary
                            }
                        }

                        Text {
                            Layout.fillWidth: true
                            text: slot.modelData.label || ""
                            font.family: Theme.uiFont
                            font.pixelSize: Theme.fontSm
                            color: slot.isDanger ? Theme.statusFailed : Theme.textPrimary
                            elide: Text.ElideRight
                            renderType: Text.NativeRendering
                        }

                        Text {
                            visible: Boolean(slot.modelData.shortcut && slot.modelData.shortcut.length > 0)
                            text: slot.modelData.shortcut || ""
                            font.family: Theme.monoFont
                            font.pixelSize: Theme.fontXs
                            color: Theme.textMuted
                            renderType: Text.NativeRendering
                        }
                    }

                    MouseArea {
                        id: rowMa
                        anchors.fill: parent
                        enabled: slot.isEnabled
                        hoverEnabled: true
                        cursorShape: slot.isEnabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                        onEntered: menu.hoveredIndex = slot.index
                        onClicked: menu.triggerItem(slot.modelData)
                    }
                }
            }
        }
    }
}

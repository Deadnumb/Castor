import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Castor 1.0
import "../components"

// Reusable cmdk/Raycast-style autocomplete dropdown primitive with non-focus-stealing input flow,
// dual-direction spring pop-in (downward for form inputs, upward for bottom chat /skill triggers),
// sliding active highlight pill, substring match emphasis, and keyboard navigation hints.
CastorPopup {
    id: menu
    objectName: "castor_autocomplete_menu"
    modal: false
    focus: false
    z: 100
    padding: 0
    closePolicy: Popup.CloseOnPressOutside

    // Expected item shape:
    // { id, label, subtitle?, icon?, iconColor?, preserveIconColor?, badge?, badgeTone?, isAction?, payload? }
    property var items: []
    property string query: ""
    property string sectionTitle: ""
    property string emptyText: "无匹配项"
    property int highlightedIndex: 0
    property int maxVisibleRows: 6
    property bool showFooterHints: true
    property bool preferAbove: false
    property real anchorGap: Math.round(6 * Theme.uiScale)

    // Internal animation target coordinates (bound by openAnchored)
    property real _targetY: 0
    property bool _openedAbove: false
    property Item _anchorItem: null

    readonly property int rowHeightPx: Math.round(36 * Theme.uiScale)
    readonly property int headerHeightPx: sectionTitle.length > 0 ? Math.round(28 * Theme.uiScale) : 0
    readonly property int footerHeightPx: showFooterHints ? Math.round(28 * Theme.uiScale) : 0
    readonly property int listCount: items ? items.length : 0
    readonly property int visibleRowCount: Math.max(1, Math.min(maxVisibleRows, listCount))
    readonly property int listHeightPx: listCount > 0
        ? (visibleRowCount * rowHeightPx + Math.round(8 * Theme.uiScale))
        : Math.round(44 * Theme.uiScale)
    readonly property int computedHeight: headerHeightPx + listHeightPx + footerHeightPx
        + (headerHeightPx > 0 ? 1 : 0) + (footerHeightPx > 0 ? 1 : 0)

    signal itemSelected(var item)

    transformOrigin: _openedAbove ? Item.Bottom : Item.Top

    enter: Transition {
        ParallelAnimation {
            NumberAnimation {
                property: "opacity"
                from: 0.0
                to: 1.0
                duration: Theme.motionFastMs
                easing.type: Easing.OutCubic
            }
            NumberAnimation {
                property: "scale"
                from: 0.95
                to: 1.0
                duration: Theme.motionSpringPopMs
                easing.type: Easing.BezierSpline
                easing.bezierCurve: Theme.easeModelPopUpCurve
            }
            NumberAnimation {
                property: "y"
                from: menu._openedAbove
                      ? (menu._targetY + Math.round(10 * Theme.uiScale))
                      : (menu._targetY - Math.round(8 * Theme.uiScale))
                to: menu._targetY
                duration: Theme.motionSpringPopMs
                easing.type: Easing.BezierSpline
                easing.bezierCurve: Theme.easeModelPopUpCurve
            }
        }
    }

    exit: Transition {
        ParallelAnimation {
            NumberAnimation {
                property: "opacity"
                from: 1.0
                to: 0.0
                duration: Theme.motionInstantMs
                easing.type: Easing.OutCubic
            }
            NumberAnimation {
                property: "scale"
                from: 1.0
                to: 0.97
                duration: Theme.motionInstantMs
                easing.type: Easing.BezierSpline
                easing.bezierCurve: Theme.easeSnappyCloseCurve
            }
            NumberAnimation {
                property: "y"
                to: menu._openedAbove
                    ? (menu._targetY + Math.round(6 * Theme.uiScale))
                    : (menu._targetY - Math.round(6 * Theme.uiScale))
                duration: Theme.motionInstantMs
                easing.type: Easing.BezierSpline
                easing.bezierCurve: Theme.easeSnappyCloseCurve
            }
        }
    }

    onItemsChanged: {
        if (listCount === 0) {
            highlightedIndex = -1
        } else if (highlightedIndex < 0 || highlightedIndex >= listCount) {
            highlightedIndex = 0
        }
        if (opened && _anchorItem) {
            reposition()
        }
    }

    function escapeHtml(raw) {
        return String(raw || "")
            .replace(/&/g, "&amp;")
            .replace(/</g, "&lt;")
            .replace(/>/g, "&gt;")
    }

    function formatHighlightedLabel(label, rawQuery) {
        const text = String(label || "")
        const q = String(rawQuery || "").trim()
        if (q.length === 0) return escapeHtml(text)
        const idx = text.toLowerCase().indexOf(q.toLowerCase())
        if (idx < 0) return escapeHtml(text)
        const before = escapeHtml(text.slice(0, idx))
        const hit = escapeHtml(text.slice(idx, idx + q.length))
        const after = escapeHtml(text.slice(idx + q.length))
        return before + "<b>" + hit + "</b>" + after
    }

    function badgeBgColor(tone) {
        if (tone === "success" || tone === "warning" || tone === "accent") return Theme.accentSoft
        return Theme.centerSubtleBg
    }

    function badgeFgColor(tone) {
        if (tone === "success") return Theme.statusGreen
        if (tone === "warning") return Theme.calloutWarningAccent
        if (tone === "accent") return Theme.accent
        return Theme.textMuted
    }

    function currentItem() {
        if (listCount <= 0) return null
        const idx = Math.max(0, Math.min(listCount - 1, highlightedIndex))
        return items[idx]
    }

    function moveDown() {
        if (listCount <= 0) return
        highlightedIndex = (highlightedIndex + 1) % listCount
        itemList.positionViewAtIndex(highlightedIndex, ListView.Contain)
    }

    function moveUp() {
        if (listCount <= 0) return
        highlightedIndex = (highlightedIndex - 1 + listCount) % listCount
        itemList.positionViewAtIndex(highlightedIndex, ListView.Contain)
    }

    function acceptCurrent() {
        const cur = currentItem()
        if (!cur) return false
        itemSelected(cur)
        return true
    }

    function reposition() {
        if (!_anchorItem || !Overlay.overlay) return
        const overlay = Overlay.overlay
        const pad = Math.round(8 * Theme.uiScale)
        const pt = _anchorItem.mapToItem(overlay, 0, 0)
        const desiredW = Math.min(overlay.width - pad * 2, Math.max(Math.round(240 * Theme.uiScale), Math.round(_anchorItem.width)))
        width = desiredW

        const spaceBelow = overlay.height - (pt.y + _anchorItem.height + anchorGap) - pad
        const spaceAbove = pt.y - anchorGap - pad
        const needH = computedHeight
        const placeAbove = preferAbove ? (spaceAbove >= needH || spaceAbove >= spaceBelow)
                                       : (spaceBelow < needH && spaceAbove > spaceBelow)
        _openedAbove = placeAbove

        const rawX = Math.round(pt.x)
        x = Math.max(pad, Math.min(overlay.width - width - pad, rawX))
        const rawY = placeAbove
            ? Math.round(pt.y - needH - anchorGap)
            : Math.round(pt.y + _anchorItem.height + anchorGap)
        _targetY = Math.max(pad, Math.min(overlay.height - needH - pad, rawY))
        y = _targetY
    }

    function openAnchored(anchorItem, above) {
        if (!anchorItem) return
        _anchorItem = anchorItem
        if (above !== undefined) preferAbove = Boolean(above)
        if (listCount > 0 && (highlightedIndex < 0 || highlightedIndex >= listCount)) {
            highlightedIndex = 0
        }
        reposition()
        if (!opened) open()
    }

    contentItem: ColumnLayout {
        spacing: 0

        // Optional compact group header with live count
        Item {
            visible: menu.sectionTitle.length > 0
            Layout.fillWidth: true
            Layout.preferredHeight: menu.headerHeightPx

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: Math.round(11 * Theme.uiScale)
                anchors.rightMargin: Math.round(11 * Theme.uiScale)
                spacing: Math.round(6 * Theme.uiScale)

                Text {
                    Layout.fillWidth: true
                    text: menu.sectionTitle
                    font.family: Theme.uiFont
                    font.pixelSize: Math.max(10, Theme.fontXs - 1)
                    font.weight: Font.DemiBold
                    color: Theme.textMuted
                    elide: Text.ElideRight
                    renderType: Text.NativeRendering
                }

                Text {
                    text: menu.listCount + " 项"
                    font.family: Theme.monoFont
                    font.pixelSize: Math.max(9, Theme.fontXs - 2)
                    color: Theme.textMuted
                    renderType: Text.NativeRendering
                }
            }
        }

        CastorDivider {
            visible: menu.sectionTitle.length > 0
            Layout.fillWidth: true
            soft: true
        }

        // Scrollable list with Raycast/Linear spring-gliding highlight pill
        Item {
            Layout.fillWidth: true
            Layout.preferredHeight: menu.listHeightPx
            clip: true

            Text {
                visible: menu.listCount === 0
                anchors.centerIn: parent
                text: menu.emptyText
                font.family: Theme.uiFont
                font.pixelSize: Theme.fontXs
                color: Theme.textMuted
                renderType: Text.NativeRendering
            }

            ListView {
                id: itemList
                objectName: "autocomplete_list"
                visible: menu.listCount > 0
                anchors.fill: parent
                anchors.margins: Math.round(4 * Theme.uiScale)
                clip: true
                spacing: 0
                boundsBehavior: Flickable.StopAtBounds
                model: menu.items
                currentIndex: menu.highlightedIndex
                highlightFollowsCurrentItem: false

                ScrollBar.vertical: CastorScrollBar {}

                // Sliding spring highlight pill mounted on ListView contentItem
                highlight: Rectangle {
                    visible: menu.highlightedIndex >= 0 && menu.highlightedIndex < menu.listCount
                    x: 0
                    y: Math.max(0, menu.highlightedIndex) * menu.rowHeightPx
                    width: itemList.width
                    height: menu.rowHeightPx
                    radius: Theme.radiusControl
                    color: Theme.sidebarActiveBg
                    border.width: 1
                    border.color: Theme.borderSoft

                    Behavior on y {
                        NumberAnimation {
                            duration: Theme.motionInstantMs
                            easing.type: Easing.BezierSpline
                            easing.bezierCurve: Theme.easeSpringPopCurve
                        }
                    }
                }

                delegate: Item {
                    id: rowItem
                    required property var modelData
                    required property int index
                    readonly property bool isCurrent: index === menu.highlightedIndex
                    readonly property string itemId: modelData && modelData.id ? String(modelData.id) : String(index)
                    readonly property string itemLabel: modelData && modelData.label ? String(modelData.label) : ""
                    readonly property string itemSub: modelData && modelData.subtitle ? String(modelData.subtitle) : ""
                    readonly property string itemBadge: modelData && modelData.badge ? String(modelData.badge) : ""
                    readonly property string itemTone: modelData && modelData.badgeTone ? String(modelData.badgeTone) : "neutral"
                    readonly property string itemIcon: modelData && modelData.icon ? String(modelData.icon) : ""

                    objectName: "ac_item_" + itemId
                    Accessible.role: Accessible.ListItem
                    Accessible.name: itemLabel
                    width: itemList.width
                    height: menu.rowHeightPx

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: Math.round(9 * Theme.uiScale)
                        anchors.rightMargin: Math.round(9 * Theme.uiScale)
                        spacing: Math.round(8 * Theme.uiScale)

                        VectorIcon {
                            visible: rowItem.itemIcon.length > 0
                            Layout.preferredWidth: Math.round(14 * Theme.uiScale)
                            Layout.preferredHeight: Math.round(14 * Theme.uiScale)
                            name: rowItem.itemIcon
                            color: (rowItem.modelData && rowItem.modelData.iconColor)
                                   ? rowItem.modelData.iconColor
                                   : (rowItem.isCurrent ? Theme.textPrimary : Theme.textSecondary)
                        }

                        Text {
                            Layout.fillWidth: rowItem.itemSub.length === 0
                            Layout.maximumWidth: rowItem.itemSub.length > 0 ? Math.round(rowItem.width * 0.56) : rowItem.width
                            textFormat: Text.StyledText
                            text: menu.formatHighlightedLabel(rowItem.itemLabel, menu.query)
                            font.family: Theme.monoFont
                            font.pixelSize: Theme.fontSm
                            color: rowItem.isCurrent ? Theme.textPrimary : Theme.textSecondary
                            elide: Text.ElideRight
                            renderType: Text.NativeRendering
                        }

                        Text {
                            visible: rowItem.itemSub.length > 0
                            Layout.fillWidth: true
                            text: rowItem.itemSub
                            font.family: Theme.uiFont
                            font.pixelSize: Theme.fontXs
                            color: Theme.textMuted
                            elide: Text.ElideRight
                            renderType: Text.NativeRendering
                        }

                        Rectangle {
                            visible: rowItem.itemBadge.length > 0
                            implicitHeight: Math.round(18 * Theme.uiScale)
                            implicitWidth: badgeText.implicitWidth + Math.round(10 * Theme.uiScale)
                            radius: Theme.radiusSm
                            color: menu.badgeBgColor(rowItem.itemTone)

                            Text {
                                id: badgeText
                                anchors.centerIn: parent
                                text: rowItem.itemBadge
                                font.family: Theme.uiFont
                                font.pixelSize: Math.max(9, Theme.fontXs - 2)
                                font.weight: Font.Medium
                                color: menu.badgeFgColor(rowItem.itemTone)
                                renderType: Text.NativeRendering
                            }
                        }
                    }

                    MouseArea {
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onEntered: menu.highlightedIndex = rowItem.index
                        onClicked: menu.itemSelected(rowItem.modelData)
                    }
                }
            }
        }

        CastorDivider {
            visible: menu.showFooterHints
            Layout.fillWidth: true
            soft: true
        }

        // Crisp Raycast/Linear keyboard hint footer
        Item {
            visible: menu.showFooterHints
            Layout.fillWidth: true
            Layout.preferredHeight: menu.footerHeightPx

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: Math.round(10 * Theme.uiScale)
                anchors.rightMargin: Math.round(10 * Theme.uiScale)
                spacing: Math.round(10 * Theme.uiScale)

                Text {
                    text: "↑↓ 选择"
                    font.family: Theme.uiFont
                    font.pixelSize: Math.max(9, Theme.fontXs - 2)
                    color: Theme.textMuted
                    renderType: Text.NativeRendering
                }

                Text {
                    text: "Tab 补全"
                    font.family: Theme.uiFont
                    font.pixelSize: Math.max(9, Theme.fontXs - 2)
                    color: Theme.textMuted
                    renderType: Text.NativeRendering
                }

                Text {
                    text: "Enter 确认"
                    font.family: Theme.uiFont
                    font.pixelSize: Math.max(9, Theme.fontXs - 2)
                    color: Theme.textMuted
                    renderType: Text.NativeRendering
                }

                Item { Layout.fillWidth: true }

                Text {
                    text: "Esc 收起"
                    font.family: Theme.uiFont
                    font.pixelSize: Math.max(9, Theme.fontXs - 2)
                    color: Theme.textMuted
                    renderType: Text.NativeRendering
                }
            }
        }
    }
}

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Castor 1.0
import "../ui"

// Searchable dropdown font selector with virtualized ListView for 100+ installed system fonts.
Item {
    id: root
    property string selectedFont: ""
    property var fontList: []
    property string defaultLabel: "默认"
    property string placeholderText: "搜索字体..."
    property string pickerObjectName: "font_picker"
    property string accessibleLabel: "Font Picker"
    property bool monoPreview: false
    signal fontSelected(string family)

    readonly property string displayLabel: (selectedFont && selectedFont.length > 0) ? selectedFont : defaultLabel
    readonly property string fallbackFont: monoPreview ? Theme.monoFont : Theme.uiFont
    readonly property string displayFontFamily: (selectedFont && selectedFont.length > 0) ? selectedFont : fallbackFont
    readonly property int popupTargetWidth: Math.max(root.width, Math.round(280 * Theme.uiScale))
    readonly property var filteredFonts: {
        const src = fontList || []
        const q = searchField.text.trim().toLowerCase()
        if (q.length === 0) return src
        const out = []
        const defLower = defaultLabel.toLowerCase()
        for (let i = 0; i < src.length; ++i) {
            const fam = String(src[i] || "")
            if (fam.length === 0) {
                if (defLower.indexOf(q) >= 0) out.push(fam)
            } else if (fam.toLowerCase().indexOf(q) >= 0) {
                out.push(fam)
            }
        }
        return out
    }

    implicitWidth: Math.round(230 * Theme.uiScale)
    implicitHeight: Math.round(32 * Theme.uiScale)

    function openPicker() {
        searchField.text = ""
        const overlay = pickerPopup.parent
        const maxPopH = Math.round(340 * Theme.uiScale)
        if (overlay) {
            const belowPt = root.mapToItem(overlay, 0, root.height + Math.round(4 * Theme.uiScale))
            const fitsBelow = (belowPt.y + maxPopH) <= (overlay.height - Math.round(8 * Theme.uiScale))
            const clampedX = Math.max(
                Math.round(8 * Theme.uiScale),
                Math.min(belowPt.x, overlay.width - popupTargetWidth - Math.round(8 * Theme.uiScale))
            )
            pickerPopup.x = clampedX
            if (fitsBelow) {
                pickerPopup.y = belowPt.y
            } else {
                const abovePt = root.mapToItem(overlay, 0, -Math.round(4 * Theme.uiScale))
                pickerPopup.y = Math.max(Math.round(8 * Theme.uiScale), abovePt.y - maxPopH)
            }
        } else {
            pickerPopup.x = 0
            pickerPopup.y = root.height + Math.round(4 * Theme.uiScale)
        }
        pickerPopup.open()
    }

    function selectFamily(family) {
        pickerPopup.close()
        root.fontSelected(family)
    }

    Rectangle {
        id: triggerBox
        objectName: root.pickerObjectName
        anchors.fill: parent
        radius: Theme.radiusControl
        color: triggerHover.hovered || pickerPopup.opened ? Theme.btnHover : Theme.btnBg
        border.width: 1
        border.color: pickerPopup.opened || triggerHover.hovered ? Theme.borderStrong : Theme.btnBorder

        Accessible.role: Accessible.ComboBox
        Accessible.name: root.accessibleLabel

        Behavior on color { ColorAnimation { duration: Theme.motionInstantMs } }
        Behavior on border.color { ColorAnimation { duration: Theme.motionInstantMs } }

        HoverHandler { id: triggerHover }

        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: Math.round(10 * Theme.uiScale)
            anchors.rightMargin: Math.round(8 * Theme.uiScale)
            spacing: Math.round(8 * Theme.uiScale)

            Text {
                Layout.fillWidth: true
                text: root.displayLabel
                font.family: root.displayFontFamily
                font.pixelSize: Theme.fontSm
                color: Theme.textPrimary
                elide: Text.ElideRight
                renderType: Text.NativeRendering
            }

            VectorIcon {
                Layout.preferredWidth: Math.round(13 * Theme.uiScale)
                Layout.preferredHeight: Math.round(13 * Theme.uiScale)
                name: "chevronDown"
                color: Theme.textSecondary
                rotation: pickerPopup.opened ? 180 : 0

                Behavior on rotation {
                    NumberAnimation {
                        duration: Theme.motionFastMs
                        easing.type: Easing.OutCubic
                    }
                }
            }
        }

        MouseArea {
            anchors.fill: parent
            cursorShape: Qt.PointingHandCursor
            onClicked: {
                if (pickerPopup.opened) {
                    pickerPopup.close()
                } else {
                    root.openPicker()
                }
            }
        }
    }

    CastorPopup {
        id: pickerPopup
        objectName: root.pickerObjectName + "_popup"
        width: root.popupTargetWidth
        padding: Math.round(8 * Theme.uiScale)
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

        onOpened: {
            searchField.focusInput()
            const list = root.filteredFonts
            const idx = list.indexOf(root.selectedFont)
            if (idx >= 0) {
                fontListView.positionViewAtIndex(idx, ListView.Center)
            }
        }

        contentItem: ColumnLayout {
            spacing: Math.round(6 * Theme.uiScale)

            CastorTextField {
                id: searchField
                Layout.fillWidth: true
                implicitHeight: Math.round(30 * Theme.uiScale)
                inputObjectName: root.pickerObjectName + "_search"
                leadingIcon: "search"
                placeholderText: root.placeholderText
                accessibleName: root.accessibleLabel + " Search"
            }

            CastorDivider {
                Layout.fillWidth: true
                soft: true
            }

            Item {
                Layout.fillWidth: true
                readonly property int rowH: Math.round(32 * Theme.uiScale)
                readonly property int maxListH: Math.round(280 * Theme.uiScale)
                Layout.preferredHeight: root.filteredFonts.length === 0
                    ? Math.round(44 * Theme.uiScale)
                    : Math.min(maxListH, Math.max(rowH, root.filteredFonts.length * rowH))

                ListView {
                    id: fontListView
                    objectName: root.pickerObjectName + "_list"
                    anchors.fill: parent
                    visible: root.filteredFonts.length > 0
                    clip: true
                    boundsBehavior: Flickable.StopAtBounds
                    model: root.filteredFonts
                    ScrollBar.vertical: CastorScrollBar {}

                    delegate: Rectangle {
                        id: fontRow
                        required property var modelData
                        required property int index
                        readonly property string fam: String(modelData || "")
                        readonly property bool isSelected: fam === root.selectedFont
                        readonly property string rowLabel: fam.length > 0 ? fam : root.defaultLabel
                        readonly property string previewFamily: fam.length > 0 ? fam : root.fallbackFont

                        objectName: root.pickerObjectName + "_item_" + index
                        width: fontListView.width
                        height: Math.round(32 * Theme.uiScale)
                        radius: Theme.radiusControl
                        color: isSelected
                            ? Theme.sidebarActiveBg
                            : (rowHover.hovered ? Theme.sidebarHover : "transparent")

                        Accessible.role: Accessible.ListItem
                        Accessible.name: rowLabel

                        HoverHandler { id: rowHover }

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: Math.round(8 * Theme.uiScale)
                            anchors.rightMargin: Math.round(8 * Theme.uiScale)
                            spacing: Math.round(8 * Theme.uiScale)

                            Text {
                                Layout.fillWidth: true
                                text: fontRow.rowLabel
                                font.family: fontRow.previewFamily
                                font.pixelSize: Theme.fontSm
                                font.weight: fontRow.isSelected ? Font.Medium : Font.Normal
                                color: fontRow.isSelected ? Theme.textPrimary : Theme.textSecondary
                                elide: Text.ElideRight
                                renderType: Text.NativeRendering
                            }

                            VectorIcon {
                                visible: fontRow.isSelected
                                Layout.preferredWidth: Math.round(13 * Theme.uiScale)
                                Layout.preferredHeight: Math.round(13 * Theme.uiScale)
                                name: "check"
                                color: Theme.textPrimary
                            }
                        }

                        MouseArea {
                            anchors.fill: parent
                            cursorShape: Qt.PointingHandCursor
                            onClicked: root.selectFamily(fontRow.fam)
                        }
                    }
                }

                Text {
                    visible: root.filteredFonts.length === 0
                    anchors.centerIn: parent
                    text: "无匹配字体"
                    font.family: Theme.uiFont
                    font.pixelSize: Theme.fontSm
                    color: Theme.textMuted
                    renderType: Text.NativeRendering
                }
            }
        }
    }
}

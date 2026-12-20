import QtQuick
import QtQuick.Layouts
import Castor 1.0
import "../ui"

// Compact inline preferences drawer hosted at the bottom of the primary sidebar.
Rectangle {
    id: drawer
    property var themeRevealHost: null

    implicitHeight: prefsCol.implicitHeight + Math.round(16 * Theme.uiScale)
    radius: Theme.radiusCard
    color: Theme.popoverBg
    border.width: 1
    border.color: Theme.borderStrong

    function applySkinWithRipple(skinId, sourceItem) {
        if (layoutStore.skin === skinId) return
        if (themeRevealHost && themeRevealHost.overlayRoot && sourceItem) {
            const pt = sourceItem.mapToItem(themeRevealHost.overlayRoot, sourceItem.width * 0.5, sourceItem.height * 0.5)
            themeRevealHost.requestSkinChange(skinId, pt.x, pt.y)
        } else {
            layoutStore.skin = skinId
        }
    }

    function setTerminalThemeMode(mode) {
        if (layoutStore.terminalTheme !== undefined) {
            layoutStore.terminalTheme = mode
        }
        Theme.terminalTheme = mode
    }

    component PrefRow: RowLayout {
        id: prefRow
        property string label: ""
        default property alias controls: controlRow.data
        Layout.fillWidth: true

        Text {
            text: prefRow.label
            font.family: Theme.uiFont
            font.pixelSize: Theme.fontXs
            color: Theme.textSecondary
            renderType: Text.NativeRendering
        }
        Item { Layout.fillWidth: true }
        RowLayout {
            id: controlRow
            spacing: Math.round(4 * Theme.uiScale)
        }
    }

    ColumnLayout {
        id: prefsCol
        anchors.fill: parent
        anchors.margins: Math.round(8 * Theme.uiScale)
        spacing: Math.round(8 * Theme.uiScale)

        PrefRow {
            label: "皮肤"
            Repeater {
                model: [
                    { id: "light", label: "浅" },
                    { id: "dark", label: "深" },
                    { id: "pure", label: "透" }
                ]
                delegate: CastorButton {
                    id: skinBtn
                    required property var modelData
                    objectName: "btn_skin_" + modelData.id
                    text: modelData.label
                    variant: Theme.skin === modelData.id ? "accent" : "ghost"
                    implicitHeight: Math.round(24 * Theme.uiScale)
                    implicitWidth: Math.round(30 * Theme.uiScale)
                    onClicked: drawer.applySkinWithRipple(modelData.id, skinBtn)
                }
            }
        }

        PrefRow {
            label: "缩放"
            CastorButton {
                objectName: "btn_zoom_out"
                text: "-"
                variant: "surface"
                implicitHeight: Math.round(24 * Theme.uiScale)
                implicitWidth: Math.round(26 * Theme.uiScale)
                onClicked: layoutStore.zoomOut()
            }
            CastorButton {
                objectName: "btn_zoom_reset"
                text: Math.round(layoutStore.uiScale * 100) + "%"
                variant: "ghost"
                implicitHeight: Math.round(24 * Theme.uiScale)
                onClicked: layoutStore.resetZoom()
            }
            CastorButton {
                objectName: "btn_zoom_in"
                text: "+"
                variant: "surface"
                implicitHeight: Math.round(24 * Theme.uiScale)
                implicitWidth: Math.round(26 * Theme.uiScale)
                onClicked: layoutStore.zoomIn()
            }
        }

        PrefRow {
            label: "界面字体"
            CastorButton {
                objectName: "btn_cycle_ui_font"
                accessibleName: "Cycle UI Font"
                text: layoutStore.uiFont.length === 0
                      ? "默认"
                      : (layoutStore.uiFont.length > 14 ? layoutStore.uiFont.slice(0, 13) + "…" : layoutStore.uiFont)
                variant: "surface"
                implicitHeight: Math.round(24 * Theme.uiScale)
                onClicked: {
                    const list = layoutStore.availableUiFonts
                    if (list.length > 0) {
                        layoutStore.uiFont = list[(list.indexOf(layoutStore.uiFont) + 1) % list.length]
                    }
                }
            }
        }

        PrefRow {
            label: "终端字体"
            CastorButton {
                objectName: "btn_cycle_font"
                accessibleName: "Cycle Terminal Font"
                text: terminalPrefs.fontFamily.slice(0, 14)
                variant: "surface"
                implicitHeight: Math.round(24 * Theme.uiScale)
                onClicked: {
                    const list = terminalPrefs.availableMonoFonts
                    if (list.length > 0) {
                        terminalPrefs.fontFamily = list[(list.indexOf(terminalPrefs.fontFamily) + 1) % list.length]
                    }
                }
            }
        }

        PrefRow {
            label: "终端"
            CastorButton {
                objectName: "btn_term_theme_dark"
                text: "深色"
                variant: Theme.terminalTheme !== "follow" ? "accent" : "ghost"
                implicitHeight: Math.round(24 * Theme.uiScale)
                implicitWidth: Math.round(42 * Theme.uiScale)
                onClicked: drawer.setTerminalThemeMode("dark")
            }
            CastorButton {
                objectName: "btn_term_theme_follow"
                text: "跟随"
                variant: Theme.terminalTheme === "follow" ? "accent" : "ghost"
                implicitHeight: Math.round(24 * Theme.uiScale)
                implicitWidth: Math.round(42 * Theme.uiScale)
                onClicked: drawer.setTerminalThemeMode("follow")
            }
        }

        PrefRow {
            label: "Worktree"
            CastorButton {
                objectName: "btn_toggle_worktree"
                text: layoutStore.worktreesEnabled ? "开" : "关"
                variant: layoutStore.worktreesEnabled ? "accent" : "surface"
                implicitHeight: Math.round(24 * Theme.uiScale)
                implicitWidth: Math.round(38 * Theme.uiScale)
                onClicked: layoutStore.worktreesEnabled = !layoutStore.worktreesEnabled
            }
        }
    }
}

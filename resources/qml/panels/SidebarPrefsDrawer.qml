import QtQuick
import QtQuick.Controls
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
            label: "背景图"
            CastorButton {
                objectName: "btn_pick_wallpaper"
                accessibleName: "Pick Background Image"
                text: "选择"
                variant: "surface"
                implicitHeight: Math.round(24 * Theme.uiScale)
                onClicked: windowHost.pickBackgroundImage()
            }
            CastorButton {
                objectName: "btn_clear_wallpaper"
                accessibleName: "Clear Background Image"
                text: "清除"
                variant: "ghost"
                visible: windowHost.backgroundImagePath.length > 0
                implicitHeight: Math.round(24 * Theme.uiScale)
                onClicked: windowHost.clearBackgroundImage()
            }
        }

        PrefRow {
            label: "透明度"
            visible: windowHost.backgroundImagePath.length > 0
            Slider {
                id: wallpaperOpacitySlider
                objectName: "slider_wallpaper_opacity"
                Accessible.role: Accessible.Slider
                Accessible.name: "Background Opacity"
                Layout.preferredWidth: Math.round(92 * Theme.uiScale)
                implicitHeight: Math.round(20 * Theme.uiScale)
                from: 0.05
                to: 0.85
                stepSize: 0.05
                value: windowHost.backgroundOpacity
                onMoved: windowHost.backgroundOpacity = value

                background: Rectangle {
                    x: wallpaperOpacitySlider.leftPadding
                    y: wallpaperOpacitySlider.topPadding + wallpaperOpacitySlider.availableHeight / 2 - height / 2
                    width: wallpaperOpacitySlider.availableWidth
                    height: Math.max(3, Math.round(3 * Theme.uiScale))
                    radius: height / 2
                    color: Theme.borderStrong

                    Rectangle {
                        width: wallpaperOpacitySlider.visualPosition * parent.width
                        height: parent.height
                        radius: height / 2
                        color: Theme.accent
                    }
                }

                handle: Rectangle {
                    x: wallpaperOpacitySlider.leftPadding + wallpaperOpacitySlider.visualPosition * (wallpaperOpacitySlider.availableWidth - width)
                    y: wallpaperOpacitySlider.topPadding + wallpaperOpacitySlider.availableHeight / 2 - height / 2
                    implicitWidth: Math.round(12 * Theme.uiScale)
                    implicitHeight: Math.round(12 * Theme.uiScale)
                    radius: width / 2
                    color: Theme.accent
                    border.width: 1
                    border.color: Theme.borderStrong
                }
            }
            Text {
                text: Math.round(windowHost.backgroundOpacity * 100) + "%"
                font.family: Theme.monoFont
                font.pixelSize: Theme.fontXs
                color: Theme.textSecondary
                renderType: Text.NativeRendering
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

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Castor 1.0
import "../components"
import "../ui"

// Full-window dedicated settings view replacing the workbench shell when navigated to from Main.qml.
Rectangle {
    id: settingsView
    objectName: "settings_view"
    anchors.fill: parent
    color: Theme.pure ? "transparent" : Theme.centerBg

    property var themeRevealHost: null
    property string activeSection: "appearance" // "appearance" | "typography" | "terminal" | "shortcuts"
    signal backRequested()

    readonly property color cardBg: Theme.pure ? Theme.centerSubtleBg : Theme.activePalette.card
    readonly property string previewUiFont: (layoutStore.uiFont && layoutStore.uiFont.length > 0)
        ? layoutStore.resolvedUiFont
        : Theme.uiFont
    readonly property string previewMonoFont: (terminalPrefs.fontFamily && terminalPrefs.fontFamily.length > 0)
        ? terminalPrefs.fontFamily
        : Theme.monoFont
    readonly property var navItems: [
        { id: "appearance", label: "外观", accessible: "Appearance Settings", icon: "sun" },
        { id: "typography", label: "字体", accessible: "Typography Settings", icon: "doc" },
        { id: "terminal", label: "终端", accessible: "Terminal Settings", icon: "terminal" },
        { id: "shortcuts", label: "快捷键", accessible: "Keyboard Shortcuts", icon: "zap" }
    ]
    readonly property var skinItems: [
        { id: "light", label: "浅色", accessible: "Light Skin", icon: "sun" },
        { id: "dark", label: "深色", accessible: "Dark Skin", icon: "moon" },
        { id: "pure", label: "纯亚克力", accessible: "Pure Acrylic Skin", icon: "layers" }
    ]
    readonly property var cursorItems: [
        { id: "bar", label: "竖线", accessible: "Bar Cursor" },
        { id: "block", label: "方块", accessible: "Block Cursor" },
        { id: "underline", label: "下划线", accessible: "Underline Cursor" }
    ]
    readonly property var shortcutItems: [
        { label: "切换主题", keys: ["Ctrl", "T"] },
        { label: "切换左侧栏", keys: ["Ctrl", "B"] },
        { label: "切换右侧栏", keys: ["Ctrl", "Alt", "B"] },
        { label: "禅模式", keys: ["Ctrl", "Shift", "Z"] },
        { label: "新建终端", keys: ["Ctrl", "Shift", "T"] },
        { label: "向右拆分", keys: ["Ctrl", "Shift", "D"] },
        { label: "向下拆分", keys: ["Alt", "Shift", "D"] },
        { label: "关闭标签", keys: ["Ctrl", "W"] },
        { label: "放大/还原窗格", keys: ["Ctrl", "Shift", "M"] },
        { label: "互换窗格", keys: ["Alt", "Shift", "←/→/↑/↓"] },
        { label: "缩放", keys: ["Ctrl", "± / 0"] }
    ]

    function applySkinWithRipple(skinId, sourceItem) {
        if (layoutStore.skin === skinId) return
        if (themeRevealHost && themeRevealHost.overlayRoot && sourceItem) {
            const pt = sourceItem.mapToItem(
                themeRevealHost.overlayRoot,
                sourceItem.width * 0.5,
                sourceItem.height * 0.5
            )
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

    function wallpaperFileName(fullPath) {
        if (!fullPath || fullPath.length === 0) return "未设置"
        const normalized = String(fullPath).replace(/\\/g, "/")
        const idx = normalized.lastIndexOf("/")
        return idx >= 0 ? normalized.slice(idx + 1) : normalized
    }

    function adjustTerminalFontSize(delta) {
        const next = Math.max(10, Math.min(24, terminalPrefs.fontSizePx + delta))
        terminalPrefs.fontSizePx = next
    }

    component SettingsCard: Rectangle {
        default property alias body: cardCol.data
        Layout.fillWidth: true
        implicitHeight: cardCol.implicitHeight + Math.round(8 * Theme.uiScale)
        radius: Theme.radiusCard
        color: settingsView.cardBg
        border.width: 1
        border.color: Theme.border

        ColumnLayout {
            id: cardCol
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: Math.round(4 * Theme.uiScale)
            spacing: 0
        }
    }

    component SettingsRow: Item {
        id: rowItem
        property string label: ""
        default property alias controls: ctrlRow.data
        Layout.fillWidth: true
        implicitHeight: Math.max(Math.round(52 * Theme.uiScale), ctrlRow.implicitHeight + Math.round(20 * Theme.uiScale))

        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: Math.round(14 * Theme.uiScale)
            anchors.rightMargin: Math.round(14 * Theme.uiScale)
            spacing: Math.round(12 * Theme.uiScale)

            Text {
                text: rowItem.label
                font.family: Theme.uiFont
                font.pixelSize: Theme.fontSm
                font.weight: Font.Medium
                color: Theme.textPrimary
                renderType: Text.NativeRendering
            }

            Item { Layout.fillWidth: true }

            RowLayout {
                id: ctrlRow
                spacing: Math.round(6 * Theme.uiScale)
            }
        }
    }

    component CardDivider: CastorDivider {
        Layout.fillWidth: true
        Layout.leftMargin: Math.round(14 * Theme.uiScale)
        Layout.rightMargin: Math.round(14 * Theme.uiScale)
        soft: true
    }

    component SectionHeading: Text {
        font.family: Theme.uiFont
        font.pixelSize: Theme.fontH2
        font.weight: Font.DemiBold
        color: Theme.textPrimary
        renderType: Text.NativeRendering
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // Full-width top TitleBar strip aligned with window captions on top-right.
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: Theme.topBarHeight
            color: Theme.topBarBg

            MouseArea {
                anchors.fill: parent
                onPressed: windowHost.startSystemMove()
                onDoubleClicked: windowHost.toggleMaximizeWindow()
            }

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: Math.round(10 * Theme.uiScale)
                anchors.rightMargin: Math.round(168 * Theme.uiScale)
                spacing: Math.round(8 * Theme.uiScale)

                CastorButton {
                    objectName: "btn_settings_back"
                    accessibleName: "Back to Workbench"
                    iconName: "back"
                    text: "返回工作台"
                    variant: "ghost"
                    implicitHeight: Math.round(28 * Theme.uiScale)
                    onClicked: settingsView.backRequested()
                }

                Item { Layout.fillWidth: true }
            }

            CastorDivider {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
            }
        }

        // Two-column body: fixed category rail on the left, centered scrollable canvas on the right.
        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0

            Rectangle {
                Layout.preferredWidth: Math.round(220 * Theme.uiScale)
                Layout.fillHeight: true
                color: Theme.sidebarBg

                ColumnLayout {
                    anchors.fill: parent
                    anchors.margins: Math.round(14 * Theme.uiScale)
                    spacing: Math.round(4 * Theme.uiScale)

                    Text {
                        Layout.leftMargin: Math.round(10 * Theme.uiScale)
                        Layout.bottomMargin: Math.round(8 * Theme.uiScale)
                        text: "设置"
                        font.family: Theme.uiFont
                        font.pixelSize: Theme.fontLg
                        font.weight: Font.DemiBold
                        color: Theme.textPrimary
                        renderType: Text.NativeRendering
                    }

                    Repeater {
                        model: settingsView.navItems
                        delegate: Rectangle {
                            id: navBtn
                            required property var modelData
                            readonly property bool isActive: settingsView.activeSection === modelData.id

                            objectName: "nav_settings_" + modelData.id
                            Layout.fillWidth: true
                            implicitHeight: Math.round(34 * Theme.uiScale)
                            radius: Theme.radiusControl
                            color: isActive
                                ? Theme.sidebarActiveBg
                                : (navHover.hovered ? Theme.sidebarHover : "transparent")
                            border.width: isActive && Theme.pure ? 1 : 0
                            border.color: Theme.sidebarActiveBorder

                            Accessible.role: Accessible.ListItem
                            Accessible.name: modelData.accessible

                            Behavior on color { ColorAnimation { duration: Theme.motionInstantMs } }

                            HoverHandler { id: navHover }

                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: Math.round(10 * Theme.uiScale)
                                anchors.rightMargin: Math.round(10 * Theme.uiScale)
                                spacing: Math.round(9 * Theme.uiScale)

                                VectorIcon {
                                    Layout.preferredWidth: Math.round(14 * Theme.uiScale)
                                    Layout.preferredHeight: Math.round(14 * Theme.uiScale)
                                    name: navBtn.modelData.icon
                                    color: navBtn.isActive ? Theme.textPrimary : Theme.textSecondary
                                }

                                Text {
                                    Layout.fillWidth: true
                                    text: navBtn.modelData.label
                                    font.family: Theme.uiFont
                                    font.pixelSize: Theme.fontSm
                                    font.weight: navBtn.isActive ? Font.DemiBold : Font.Normal
                                    color: navBtn.isActive ? Theme.textPrimary : Theme.textSecondary
                                    renderType: Text.NativeRendering
                                }
                            }

                            MouseArea {
                                anchors.fill: parent
                                cursorShape: Qt.PointingHandCursor
                                onClicked: {
                                    settingsView.activeSection = navBtn.modelData.id
                                    contentFlick.contentY = 0
                                }
                            }
                        }
                    }

                    Item { Layout.fillHeight: true }
                }

                CastorDivider {
                    vertical: true
                    anchors.top: parent.top
                    anchors.bottom: parent.bottom
                    anchors.right: parent.right
                }
            }

            Flickable {
                id: contentFlick
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                contentWidth: width
                contentHeight: Math.max(height, canvasHolder.implicitHeight + Math.round(56 * Theme.uiScale))
                boundsBehavior: Flickable.StopAtBounds

                ScrollBar.vertical: CastorScrollBar {}

                Item {
                    id: canvasHolder
                    width: contentFlick.width
                    implicitHeight: canvasCol.implicitHeight

                    ColumnLayout {
                        id: canvasCol
                        anchors.horizontalCenter: parent.horizontalCenter
                        anchors.top: parent.top
                        anchors.topMargin: Math.round(28 * Theme.uiScale)
                        width: Math.min(Math.round(680 * Theme.uiScale), Math.max(Math.round(320 * Theme.uiScale), parent.width - Math.round(64 * Theme.uiScale)))
                        spacing: Math.round(16 * Theme.uiScale)

                        // Section 1: Appearance
                        ColumnLayout {
                            visible: settingsView.activeSection === "appearance"
                            Layout.fillWidth: true
                            spacing: Math.round(14 * Theme.uiScale)

                            SectionHeading { text: "外观" }

                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: Math.round(8 * Theme.uiScale)

                                Text {
                                    text: "主题皮肤"
                                    font.family: Theme.uiFont
                                    font.pixelSize: Theme.fontSm
                                    font.weight: Font.Medium
                                    color: Theme.textSecondary
                                    renderType: Text.NativeRendering
                                }

                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: Math.round(10 * Theme.uiScale)

                                    Repeater {
                                        model: settingsView.skinItems
                                        delegate: Rectangle {
                                            id: skinCard
                                            required property var modelData
                                            readonly property bool isSelected: Theme.skin === modelData.id

                                            objectName: "btn_skin_" + modelData.id
                                            Layout.fillWidth: true
                                            implicitHeight: Math.round(74 * Theme.uiScale)
                                            radius: Theme.radiusCard
                                            color: isSelected
                                                ? Theme.sidebarActiveBg
                                                : (skinHover.hovered ? Theme.sidebarHover : settingsView.cardBg)
                                            border.width: isSelected ? 2 : 1
                                            border.color: isSelected ? Theme.accent : Theme.border

                                            Accessible.role: Accessible.RadioButton
                                            Accessible.name: modelData.accessible

                                            Behavior on color { ColorAnimation { duration: Theme.motionInstantMs } }
                                            Behavior on border.color { ColorAnimation { duration: Theme.motionInstantMs } }

                                            HoverHandler { id: skinHover }

                                            ColumnLayout {
                                                anchors.centerIn: parent
                                                spacing: Math.round(6 * Theme.uiScale)

                                                VectorIcon {
                                                    Layout.alignment: Qt.AlignHCenter
                                                    Layout.preferredWidth: Math.round(18 * Theme.uiScale)
                                                    Layout.preferredHeight: Math.round(18 * Theme.uiScale)
                                                    name: skinCard.modelData.icon
                                                    color: skinCard.isSelected ? Theme.textPrimary : Theme.textSecondary
                                                }

                                                Text {
                                                    Layout.alignment: Qt.AlignHCenter
                                                    text: skinCard.modelData.label
                                                    font.family: Theme.uiFont
                                                    font.pixelSize: Theme.fontSm
                                                    font.weight: skinCard.isSelected ? Font.DemiBold : Font.Normal
                                                    color: skinCard.isSelected ? Theme.textPrimary : Theme.textSecondary
                                                    renderType: Text.NativeRendering
                                                }
                                            }

                                            MouseArea {
                                                anchors.fill: parent
                                                cursorShape: Qt.PointingHandCursor
                                                onClicked: settingsView.applySkinWithRipple(skinCard.modelData.id, skinCard)
                                            }
                                        }
                                    }
                                }
                            }

                            SettingsCard {
                                SettingsRow {
                                    label: "背景图片"

                                    Text {
                                        Layout.maximumWidth: Math.round(220 * Theme.uiScale)
                                        text: settingsView.wallpaperFileName(windowHost.backgroundImagePath)
                                        font.family: Theme.uiFont
                                        font.pixelSize: Theme.fontXs
                                        color: Theme.textMuted
                                        elide: Text.ElideMiddle
                                        renderType: Text.NativeRendering
                                    }

                                    CastorButton {
                                        objectName: "btn_pick_wallpaper"
                                        accessibleName: "Pick Background Image"
                                        iconName: "folderPlus"
                                        text: "选择图片"
                                        variant: "surface"
                                        onClicked: windowHost.pickBackgroundImage()
                                    }

                                    CastorButton {
                                        objectName: "btn_clear_wallpaper"
                                        accessibleName: "Clear Background Image"
                                        text: "清除"
                                        variant: "ghost"
                                        visible: windowHost.backgroundImagePath.length > 0
                                        onClicked: windowHost.clearBackgroundImage()
                                    }
                                }

                                CardDivider {}

                                SettingsRow {
                                    label: "背景不透明度"

                                    Slider {
                                        id: wallpaperOpacitySlider
                                        objectName: "slider_wallpaper_opacity"
                                        Accessible.role: Accessible.Slider
                                        Accessible.name: "Background Opacity"
                                        Layout.preferredWidth: Math.round(180 * Theme.uiScale)
                                        implicitHeight: Math.round(24 * Theme.uiScale)
                                        from: 0.05
                                        to: 0.95
                                        stepSize: 0.05
                                        value: windowHost.backgroundOpacity
                                        onMoved: windowHost.backgroundOpacity = value

                                        background: Rectangle {
                                            x: wallpaperOpacitySlider.leftPadding
                                            y: wallpaperOpacitySlider.topPadding + wallpaperOpacitySlider.availableHeight / 2 - height / 2
                                            width: wallpaperOpacitySlider.availableWidth
                                            height: Math.max(4, Math.round(4 * Theme.uiScale))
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
                                            implicitWidth: Math.round(14 * Theme.uiScale)
                                            implicitHeight: Math.round(14 * Theme.uiScale)
                                            radius: width / 2
                                            color: Theme.accent
                                            border.width: 1
                                            border.color: Theme.borderStrong
                                        }
                                    }

                                    Text {
                                        Layout.preferredWidth: Math.round(38 * Theme.uiScale)
                                        horizontalAlignment: Text.AlignRight
                                        text: Math.round(windowHost.backgroundOpacity * 100) + "%"
                                        font.family: Theme.monoFont
                                        font.pixelSize: Theme.fontSm
                                        color: Theme.textSecondary
                                        renderType: Text.NativeRendering
                                    }
                                }

                                CardDivider {}

                                SettingsRow {
                                    label: "界面缩放"

                                    CastorButton {
                                        objectName: "btn_zoom_out"
                                        accessibleName: "Zoom Out"
                                        text: "-"
                                        variant: "surface"
                                        implicitWidth: Math.round(32 * Theme.uiScale)
                                        onClicked: layoutStore.zoomOut()
                                    }

                                    CastorButton {
                                        objectName: "btn_zoom_reset"
                                        accessibleName: "Reset Zoom"
                                        text: Math.round(layoutStore.uiScale * 100) + "%"
                                        variant: "ghost"
                                        implicitWidth: Math.round(58 * Theme.uiScale)
                                        onClicked: layoutStore.resetZoom()
                                    }

                                    CastorButton {
                                        objectName: "btn_zoom_in"
                                        accessibleName: "Zoom In"
                                        text: "+"
                                        variant: "surface"
                                        implicitWidth: Math.round(32 * Theme.uiScale)
                                        onClicked: layoutStore.zoomIn()
                                    }
                                }
                            }
                        }

                        // Section 2: Typography
                        ColumnLayout {
                            visible: settingsView.activeSection === "typography"
                            Layout.fillWidth: true
                            spacing: Math.round(14 * Theme.uiScale)

                            SectionHeading { text: "字体" }

                            SettingsCard {
                                SettingsRow {
                                    label: "界面字体"

                                    SearchableFontPicker {
                                        Layout.preferredWidth: Math.round(250 * Theme.uiScale)
                                        pickerObjectName: "picker_ui_font"
                                        accessibleLabel: "UI Font"
                                        selectedFont: layoutStore.uiFont
                                        fontList: layoutStore.availableUiFonts
                                        onFontSelected: function(family) { layoutStore.uiFont = family }
                                    }
                                }

                                CardDivider {}

                                SettingsRow {
                                    label: "终端与代码等宽字体"

                                    SearchableFontPicker {
                                        Layout.preferredWidth: Math.round(250 * Theme.uiScale)
                                        pickerObjectName: "picker_term_font"
                                        accessibleLabel: "Terminal Font"
                                        monoPreview: true
                                        selectedFont: terminalPrefs.fontFamily
                                        fontList: terminalPrefs.availableMonoFonts
                                        onFontSelected: function(family) { terminalPrefs.fontFamily = family }
                                    }
                                }
                            }

                            Rectangle {
                                objectName: "font_preview_card"
                                Layout.fillWidth: true
                                implicitHeight: previewCol.implicitHeight + Math.round(28 * Theme.uiScale)
                                radius: Theme.radiusCard
                                color: settingsView.cardBg
                                border.width: 1
                                border.color: Theme.border

                                ColumnLayout {
                                    id: previewCol
                                    anchors.fill: parent
                                    anchors.margins: Math.round(14 * Theme.uiScale)
                                    spacing: Math.round(10 * Theme.uiScale)

                                    Text {
                                        Layout.fillWidth: true
                                        text: "敏捷的棕色狐狸跳过懒狗 — Castor Workspace 0123456789"
                                        font.family: settingsView.previewUiFont
                                        font.pixelSize: Theme.fontMd
                                        color: Theme.textPrimary
                                        elide: Text.ElideRight
                                        renderType: Text.NativeRendering
                                    }

                                    Rectangle {
                                        Layout.fillWidth: true
                                        implicitHeight: codeSample.implicitHeight + Math.round(14 * Theme.uiScale)
                                        radius: Theme.radiusControl
                                        color: Theme.codeCardBg
                                        border.width: 1
                                        border.color: Theme.borderSoft

                                        Text {
                                            id: codeSample
                                            anchors.left: parent.left
                                            anchors.right: parent.right
                                            anchors.verticalCenter: parent.verticalCenter
                                            anchors.leftMargin: Math.round(10 * Theme.uiScale)
                                            anchors.rightMargin: Math.round(10 * Theme.uiScale)
                                            text: "const count = items.filter(x => x.active).length; // 0123 Il1 O0"
                                            font.family: settingsView.previewMonoFont
                                            font.pixelSize: Math.max(12, Math.min(20, Math.round(terminalPrefs.fontSizePx * Theme.uiScale)))
                                            color: Theme.codeText
                                            elide: Text.ElideRight
                                            renderType: Text.NativeRendering
                                        }
                                    }
                                }
                            }
                        }

                        // Section 3: Terminal
                        ColumnLayout {
                            visible: settingsView.activeSection === "terminal"
                            Layout.fillWidth: true
                            spacing: Math.round(14 * Theme.uiScale)

                            SectionHeading { text: "终端" }

                            SettingsCard {
                                SettingsRow {
                                    label: "终端配色"

                                    CastorButton {
                                        objectName: "btn_term_theme_dark"
                                        accessibleName: "Dark Terminal Theme"
                                        text: "深色"
                                        variant: Theme.terminalTheme !== "follow" ? "accent" : "surface"
                                        implicitWidth: Math.round(68 * Theme.uiScale)
                                        onClicked: settingsView.setTerminalThemeMode("dark")
                                    }

                                    CastorButton {
                                        objectName: "btn_term_theme_follow"
                                        accessibleName: "Follow Interface Theme"
                                        text: "跟随界面"
                                        variant: Theme.terminalTheme === "follow" ? "accent" : "surface"
                                        implicitWidth: Math.round(80 * Theme.uiScale)
                                        onClicked: settingsView.setTerminalThemeMode("follow")
                                    }
                                }

                                CardDivider {}

                                SettingsRow {
                                    label: "终端字号"

                                    CastorButton {
                                        objectName: "btn_term_font_dec"
                                        accessibleName: "Decrease Terminal Font Size"
                                        text: "-"
                                        variant: "surface"
                                        implicitWidth: Math.round(32 * Theme.uiScale)
                                        onClicked: settingsView.adjustTerminalFontSize(-1)
                                    }

                                    CastorButton {
                                        objectName: "btn_term_font_reset"
                                        accessibleName: "Reset Terminal Font Size"
                                        text: terminalPrefs.fontSizePx + "px"
                                        variant: "ghost"
                                        implicitWidth: Math.round(58 * Theme.uiScale)
                                        onClicked: terminalPrefs.fontSizePx = 14
                                    }

                                    CastorButton {
                                        objectName: "btn_term_font_inc"
                                        accessibleName: "Increase Terminal Font Size"
                                        text: "+"
                                        variant: "surface"
                                        implicitWidth: Math.round(32 * Theme.uiScale)
                                        onClicked: settingsView.adjustTerminalFontSize(1)
                                    }
                                }

                                CardDivider {}

                                SettingsRow {
                                    label: "光标样式"

                                    Repeater {
                                        model: settingsView.cursorItems
                                        delegate: CastorButton {
                                            required property var modelData
                                            objectName: "btn_cursor_" + modelData.id
                                            accessibleName: modelData.accessible
                                            text: modelData.label
                                            variant: terminalPrefs.cursorShape === modelData.id ? "accent" : "surface"
                                            implicitWidth: Math.round(64 * Theme.uiScale)
                                            onClicked: terminalPrefs.cursorShape = modelData.id
                                        }
                                    }
                                }
                            }
                        }

                        // Section 4: Shortcuts
                        ColumnLayout {
                            visible: settingsView.activeSection === "shortcuts"
                            Layout.fillWidth: true
                            spacing: Math.round(14 * Theme.uiScale)

                            SectionHeading { text: "快捷键" }

                            SettingsCard {
                                Repeater {
                                    model: settingsView.shortcutItems
                                    delegate: ColumnLayout {
                                        id: scRow
                                        required property var modelData
                                        required property int index
                                        Layout.fillWidth: true
                                        spacing: 0

                                        CardDivider { visible: scRow.index > 0 }

                                        SettingsRow {
                                            label: scRow.modelData.label

                                            Repeater {
                                                model: scRow.modelData.keys
                                                delegate: RowLayout {
                                                    id: capWrap
                                                    required property string modelData
                                                    required property int index
                                                    spacing: Math.round(4 * Theme.uiScale)

                                                    Text {
                                                        visible: capWrap.index > 0
                                                        text: "+"
                                                        font.family: Theme.monoFont
                                                        font.pixelSize: Theme.fontXs
                                                        color: Theme.textMuted
                                                        renderType: Text.NativeRendering
                                                    }

                                                    Rectangle {
                                                        readonly property int capH: Math.round(22 * Theme.uiScale)
                                                        Layout.preferredHeight: capH
                                                        Layout.preferredWidth: Math.max(capH, capLabel.implicitWidth + Math.round(12 * Theme.uiScale))
                                                        radius: Theme.radiusSm
                                                        color: Theme.segmentedBg
                                                        border.width: 1
                                                        border.color: Theme.borderStrong

                                                        Text {
                                                            id: capLabel
                                                            anchors.centerIn: parent
                                                            text: capWrap.modelData
                                                            font.family: Theme.monoFont
                                                            font.pixelSize: Theme.fontXs
                                                            font.weight: Font.Medium
                                                            color: Theme.textSecondary
                                                            renderType: Text.NativeRendering
                                                        }
                                                    }
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}

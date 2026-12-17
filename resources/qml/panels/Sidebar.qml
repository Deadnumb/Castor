import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Castor 1.0
import "../components"
import "../ui"

// Left translucent Acrylic sidebar listing local projects, sessions, and compact preferences.
Rectangle {
    id: sidebar
    objectName: "sidebar"
    color: Theme.sidebarBg
    clip: true

    property bool showPrefsPopup: false
    property string editingIconProjectId: ""
    signal toggleCollapseRequested()
    signal openFolderRequested()
    signal openSessionRequested(string sessionId, string title)

    readonly property var iconChoices: ["", "code", "terminal", "layers", "cpu", "globe", "box", "spark"]

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // Unified header matching right window chrome height
        Item {
            Layout.fillWidth: true
            Layout.preferredHeight: Theme.topBarHeight

            MouseArea {
                anchors.fill: parent
                onPressed: acrylic.startSystemMove()
                onDoubleClicked: acrylic.toggleMaximizeWindow()
            }

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: Math.round(12 * Theme.uiScale)
                anchors.rightMargin: Math.round(8 * Theme.uiScale)
                spacing: Math.round(7 * Theme.uiScale)

                Image {
                    objectName: "brand_logo_icon"
                    Layout.preferredWidth: Math.round(20 * Theme.uiScale)
                    Layout.preferredHeight: Math.round(20 * Theme.uiScale)
                    source: "qrc:/icons/castor.png"
                    sourceSize.width: 64
                    sourceSize.height: 64
                    fillMode: Image.PreserveAspectFit
                    smooth: true
                    mipmap: true
                    Accessible.role: Accessible.Graphic
                    Accessible.name: "Castor Logo"
                }

                Text {
                    text: "Castor"
                    font.family: Theme.uiFont
                    font.pixelSize: Theme.fontMd
                    font.weight: Font.DemiBold
                    color: Theme.textPrimary
                    renderType: Text.NativeRendering
                }

                Item { Layout.fillWidth: true }

                CastorIconButton {
                    objectName: "btn_open_folder"
                    accessibleName: "Open Folder"
                    iconName: "folderOpen"
                    onClicked: sidebar.openFolderRequested()
                }

                CastorIconButton {
                    objectName: "btn_new_task"
                    accessibleName: "New Task"
                    iconName: "plus"
                    onClicked: {
                        const sid = agentBridge.startNewTask()
                        if (sid.length > 0) {
                            sidebar.openSessionRequested(sid, agentBridge.activeSessionTitle)
                        }
                    }
                }

                CastorIconButton {
                    objectName: "btn_collapse_sidebar"
                    accessibleName: "Collapse Sidebar"
                    iconName: "panelLeftClose"
                    onClicked: sidebar.toggleCollapseRequested()
                }
            }

            CastorDivider {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
            }
        }

        // Real Projects & Sessions tree (or clean Open Folder prompt when empty)
        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true

            ColumnLayout {
                visible: agentBridge.projects.length === 0
                anchors.centerIn: parent
                width: parent.width - Math.round(28 * Theme.uiScale)
                spacing: Math.round(10 * Theme.uiScale)

                CastorButton {
                    objectName: "btn_empty_open_folder"
                    Layout.alignment: Qt.AlignHCenter
                    text: "打开本地文件夹"
                    iconName: "folderOpen"
                    variant: "surface"
                    onClicked: sidebar.openFolderRequested()
                }
            }

            Flickable {
                visible: agentBridge.projects.length > 0
                anchors.fill: parent
                clip: true
                contentWidth: width
                contentHeight: treeCol.implicitHeight + Math.round(18 * Theme.uiScale)
                boundsBehavior: Flickable.StopAtBounds

                ColumnLayout {
                    id: treeCol
                    x: Math.round(6 * Theme.uiScale)
                    y: Math.round(8 * Theme.uiScale)
                    width: parent.width - Math.round(12 * Theme.uiScale)
                    spacing: Math.round(8 * Theme.uiScale)

                    Repeater {
                        model: agentBridge.projects
                        delegate: ColumnLayout {
                            id: projGroup
                            required property var modelData
                            readonly property bool isCurrentProj: agentBridge.activeProjectId === modelData.id
                            readonly property bool isEditingBadge: sidebar.editingIconProjectId === modelData.id
                            Layout.fillWidth: true
                            spacing: 2

                            // Project row with colored monogram or custom vector icon badge
                            Rectangle {
                                objectName: "proj_" + projGroup.modelData.id
                                Layout.fillWidth: true
                                implicitHeight: Theme.rowHeight
                                radius: Theme.radiusControl
                                color: projMa.containsMouse ? Theme.sidebarHover : "transparent"

                                Accessible.role: Accessible.ListItem
                                Accessible.name: projGroup.modelData.name

                                RowLayout {
                                    anchors.fill: parent
                                    anchors.leftMargin: Math.round(6 * Theme.uiScale)
                                    anchors.rightMargin: Math.round(6 * Theme.uiScale)
                                    spacing: Math.round(8 * Theme.uiScale)

                                    // Clickable project monogram / icon badge
                                    Rectangle {
                                        id: badgeBox
                                        objectName: "badge_" + projGroup.modelData.id
                                        width: Math.round(20 * Theme.uiScale)
                                        height: Math.round(20 * Theme.uiScale)
                                        radius: Math.round(5 * Theme.uiScale)
                                        color: Theme.projectBadgeColor(projGroup.modelData.colorIndex)

                                        Accessible.role: Accessible.Button
                                        Accessible.name: "Customize Project Icon " + projGroup.modelData.name

                                        Text {
                                            visible: !(projGroup.modelData.iconName && projGroup.modelData.iconName.length > 0)
                                            anchors.centerIn: parent
                                            text: projGroup.modelData.badgeLetter || "?"
                                            font.family: Theme.uiFont
                                            font.pixelSize: Theme.fontXs
                                            font.weight: Font.Bold
                                            color: Theme.accentForeground
                                            renderType: Text.NativeRendering
                                        }

                                        VectorIcon {
                                            visible: Boolean(projGroup.modelData.iconName && projGroup.modelData.iconName.length > 0)
                                            anchors.centerIn: parent
                                            width: Math.round(12 * Theme.uiScale)
                                            height: Math.round(12 * Theme.uiScale)
                                            name: projGroup.modelData.iconName || ""
                                            color: Theme.accentForeground
                                            strokeWidth: 1.8
                                        }

                                        MouseArea {
                                            anchors.fill: parent
                                            cursorShape: Qt.PointingHandCursor
                                            onClicked: {
                                                sidebar.editingIconProjectId =
                                                    (sidebar.editingIconProjectId === projGroup.modelData.id)
                                                    ? "" : projGroup.modelData.id
                                            }
                                        }
                                    }

                                    Text {
                                        Layout.fillWidth: true
                                        text: projGroup.modelData.name
                                        font.family: Theme.uiFont
                                        font.pixelSize: Theme.fontSm
                                        font.weight: projGroup.isCurrentProj ? Font.DemiBold : Font.Medium
                                        color: projGroup.isCurrentProj ? Theme.textPrimary : Theme.textSecondary
                                        elide: Text.ElideRight
                                        renderType: Text.NativeRendering
                                    }

                                    Text {
                                        visible: Boolean(projGroup.modelData.branch && projGroup.modelData.branch.length > 0)
                                        text: projGroup.modelData.branch || ""
                                        font.family: terminalPrefs.fontFamily
                                        font.pixelSize: Theme.fontXs
                                        color: Theme.textMuted
                                        renderType: Text.NativeRendering
                                    }

                                    CastorIconButton {
                                        visible: projMa.containsMouse
                                        objectName: "btn_new_sess_" + projGroup.modelData.id
                                        accessibleName: "New Session in " + projGroup.modelData.name
                                        iconName: "plus"
                                        iconSize: Math.round(11 * Theme.uiScale)
                                        implicitWidth: Math.round(20 * Theme.uiScale)
                                        implicitHeight: Math.round(20 * Theme.uiScale)
                                        onClicked: {
                                            const sid = agentBridge.startNewTask(projGroup.modelData.id)
                                            if (sid.length > 0) {
                                                sidebar.openSessionRequested(sid, agentBridge.activeSessionTitle)
                                            }
                                        }
                                    }
                                }

                                MouseArea {
                                    id: projMa
                                    anchors.fill: parent
                                    z: -1
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: agentBridge.selectProject(projGroup.modelData.id)
                                }
                            }

                            // Inline badge icon and color customizer (shown when clicking the project badge)
                            Rectangle {
                                visible: projGroup.isEditingBadge
                                Layout.fillWidth: true
                                Layout.leftMargin: Math.round(6 * Theme.uiScale)
                                Layout.rightMargin: Math.round(4 * Theme.uiScale)
                                implicitHeight: badgePickerCol.implicitHeight + Math.round(14 * Theme.uiScale)
                                radius: Theme.radiusCard
                                color: Theme.popoverBg
                                border.width: 1
                                border.color: Theme.borderStrong

                                ColumnLayout {
                                    id: badgePickerCol
                                    anchors.fill: parent
                                    anchors.margins: Math.round(7 * Theme.uiScale)
                                    spacing: Math.round(6 * Theme.uiScale)

                                    RowLayout {
                                        Layout.fillWidth: true
                                        spacing: 3
                                        Repeater {
                                            model: sidebar.iconChoices
                                            delegate: Rectangle {
                                                required property string modelData
                                                readonly property bool selected: (projGroup.modelData.iconName || "") === modelData
                                                objectName: "pick_icon_" + (modelData.length > 0 ? modelData : "letter")
                                                width: Math.round(22 * Theme.uiScale)
                                                height: Math.round(22 * Theme.uiScale)
                                                radius: Theme.radiusControl
                                                color: selected ? Theme.sidebarActiveBg : (icMa.containsMouse ? Theme.btnHover : "transparent")
                                                border.width: selected ? 1 : 0
                                                border.color: Theme.accent

                                                Accessible.role: Accessible.Button
                                                Accessible.name: "Icon " + (modelData.length > 0 ? modelData : "Initial")

                                                Text {
                                                    visible: modelData.length === 0
                                                    anchors.centerIn: parent
                                                    text: projGroup.modelData.badgeLetter || "A"
                                                    font.family: Theme.uiFont
                                                    font.pixelSize: Theme.fontXs
                                                    font.weight: Font.Bold
                                                    color: Theme.textPrimary
                                                    renderType: Text.NativeRendering
                                                }
                                                VectorIcon {
                                                    visible: modelData.length > 0
                                                    anchors.centerIn: parent
                                                    width: Math.round(12 * Theme.uiScale)
                                                    height: Math.round(12 * Theme.uiScale)
                                                    name: modelData
                                                    color: Theme.textPrimary
                                                }
                                                MouseArea {
                                                    id: icMa
                                                    anchors.fill: parent
                                                    hoverEnabled: true
                                                    cursorShape: Qt.PointingHandCursor
                                                    onClicked: agentBridge.setProjectAppearance(projGroup.modelData.id, modelData, -1)
                                                }
                                            }
                                        }
                                    }

                                    RowLayout {
                                        Layout.fillWidth: true
                                        spacing: 5
                                        Repeater {
                                            model: 8
                                            delegate: Rectangle {
                                                required property int index
                                                objectName: "pick_color_" + index
                                                width: Math.round(16 * Theme.uiScale)
                                                height: Math.round(16 * Theme.uiScale)
                                                radius: width / 2
                                                color: Theme.projectBadgeColor(index)
                                                border.width: (projGroup.modelData.colorIndex === index) ? 2 : 0
                                                border.color: Theme.textPrimary

                                                Accessible.role: Accessible.Button
                                                Accessible.name: "Color " + index

                                                MouseArea {
                                                    anchors.fill: parent
                                                    cursorShape: Qt.PointingHandCursor
                                                    onClicked: agentBridge.setProjectAppearance(projGroup.modelData.id, projGroup.modelData.iconName || "", index)
                                                }
                                            }
                                        }
                                    }
                                }
                            }

                            // Sessions under this project (grouped by Git worktree when worktreesEnabled is true)
                            Repeater {
                                model: projGroup.modelData.sessions || []
                                delegate: ColumnLayout {
                                    id: sessWrap
                                    required property var modelData
                                    required property int index
                                    Layout.fillWidth: true
                                    spacing: 1

                                    RowLayout {
                                        visible: layoutStore.worktreesEnabled &&
                                                 (sessWrap.index === 0 ||
                                                  (projGroup.modelData.sessions[sessWrap.index - 1].worktree !== sessWrap.modelData.worktree))
                                        Layout.fillWidth: true
                                        Layout.leftMargin: Math.round(16 * Theme.uiScale)
                                        Layout.topMargin: sessWrap.index > 0 ? 4 : 1
                                        spacing: 5

                                        VectorIcon {
                                            width: Math.round(11 * Theme.uiScale)
                                            height: Math.round(11 * Theme.uiScale)
                                            name: "branch"
                                            color: Theme.textMuted
                                        }

                                        Text {
                                            text: sessWrap.modelData.worktree || "main"
                                            font.family: terminalPrefs.fontFamily
                                            font.pixelSize: Theme.fontXs
                                            color: Theme.textSecondary
                                            renderType: Text.NativeRendering
                                        }
                                    }

                                    CastorTreeRow {
                                        objectName: "sess_" + sessWrap.modelData.id
                                        Layout.fillWidth: true
                                        leftIndent: layoutStore.worktreesEnabled ? 24 : 18
                                        dotKind: sessWrap.modelData.live ? "live" : ""
                                        label: sessWrap.modelData.title
                                        meta: sessWrap.modelData.updatedAt || ""
                                        active: agentBridge.activeSessionId === sessWrap.modelData.id
                                        onClicked: {
                                            agentBridge.selectSession(sessWrap.modelData.id)
                                            sidebar.openSessionRequested(sessWrap.modelData.id, sessWrap.modelData.title)
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }

        // Inline compact settings drawer
        Rectangle {
            visible: sidebar.showPrefsPopup
            Layout.fillWidth: true
            Layout.margins: Math.round(6 * Theme.uiScale)
            implicitHeight: prefsCol.implicitHeight + Math.round(16 * Theme.uiScale)
            radius: Theme.radiusCard
            color: Theme.popoverBg
            border.width: 1
            border.color: Theme.borderStrong

            ColumnLayout {
                id: prefsCol
                anchors.fill: parent
                anchors.margins: Math.round(8 * Theme.uiScale)
                spacing: Math.round(8 * Theme.uiScale)

                RowLayout {
                    Layout.fillWidth: true
                    Text {
                        text: "皮肤"
                        font.family: Theme.uiFont
                        font.pixelSize: Theme.fontXs
                        color: Theme.textSecondary
                        renderType: Text.NativeRendering
                    }
                    Item { Layout.fillWidth: true }
                    CastorButton {
                        objectName: "btn_skin_light"
                        text: "浅"
                        variant: Theme.skin === "light" ? "accent" : "ghost"
                        implicitHeight: Math.round(24 * Theme.uiScale)
                        implicitWidth: Math.round(30 * Theme.uiScale)
                        onClicked: layoutStore.skin = "light"
                    }
                    CastorButton {
                        objectName: "btn_skin_dark"
                        text: "深"
                        variant: Theme.skin === "dark" ? "accent" : "ghost"
                        implicitHeight: Math.round(24 * Theme.uiScale)
                        implicitWidth: Math.round(30 * Theme.uiScale)
                        onClicked: layoutStore.skin = "dark"
                    }
                    CastorButton {
                        objectName: "btn_skin_pure"
                        text: "透"
                        variant: Theme.skin === "pure" ? "accent" : "ghost"
                        implicitHeight: Math.round(24 * Theme.uiScale)
                        implicitWidth: Math.round(30 * Theme.uiScale)
                        onClicked: layoutStore.skin = "pure"
                    }
                }

                RowLayout {
                    Layout.fillWidth: true
                    Text {
                        text: "缩放"
                        font.family: Theme.uiFont
                        font.pixelSize: Theme.fontXs
                        color: Theme.textSecondary
                        renderType: Text.NativeRendering
                    }
                    Item { Layout.fillWidth: true }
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

                RowLayout {
                    Layout.fillWidth: true
                    Text {
                        text: "字体"
                        font.family: Theme.uiFont
                        font.pixelSize: Theme.fontXs
                        color: Theme.textSecondary
                        renderType: Text.NativeRendering
                    }
                    Item { Layout.fillWidth: true }
                    CastorButton {
                        objectName: "btn_cycle_font"
                        text: terminalPrefs.fontFamily.slice(0, 14)
                        variant: "surface"
                        implicitHeight: Math.round(24 * Theme.uiScale)
                        onClicked: {
                            const list = terminalPrefs.availableMonoFonts
                            if (list.length > 0) {
                                const idx = list.indexOf(terminalPrefs.fontFamily)
                                terminalPrefs.fontFamily = list[(idx + 1) % list.length]
                            }
                        }
                    }
                }

                RowLayout {
                    Layout.fillWidth: true
                    Text {
                        text: "Worktree"
                        font.family: Theme.uiFont
                        font.pixelSize: Theme.fontXs
                        color: Theme.textSecondary
                        renderType: Text.NativeRendering
                    }
                    Item { Layout.fillWidth: true }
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

        CastorDivider { Layout.fillWidth: true }

        // Minimal bottom footer: real memory telemetry + zoom indicator + skin cycle + prefs toggle
        Item {
            Layout.fillWidth: true
            Layout.preferredHeight: Math.round(36 * Theme.uiScale)

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: Math.round(12 * Theme.uiScale)
                anchors.rightMargin: Math.round(8 * Theme.uiScale)
                spacing: 4

                Text {
                    objectName: "memory_badge"
                    text: acrylic.memoryText
                    font.family: terminalPrefs.fontFamily
                    font.pixelSize: Theme.fontXs
                    color: Theme.textMuted
                    renderType: Text.NativeRendering
                }

                Item { Layout.fillWidth: true }

                CastorIconButton {
                    objectName: "btn_toggle_theme"
                    accessibleName: "Toggle Theme"
                    iconName: Theme.dark ? "sun" : "moon"
                    onClicked: layoutStore.cycleSkin()
                }

                CastorIconButton {
                    objectName: "btn_prefs"
                    accessibleName: "Preferences"
                    iconName: "tools"
                    active: sidebar.showPrefsPopup
                    onClicked: sidebar.showPrefsPopup = !sidebar.showPrefsPopup
                }
            }
        }
    }

    CastorDivider {
        vertical: true
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        anchors.right: parent.right
    }
}

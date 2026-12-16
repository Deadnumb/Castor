import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Castor 1.0
import "../components"
import "../ui"

// Left frosted Acrylic sidebar: default 2-tier (Project -> Sessions); Worktrees hidden until enabled
Rectangle {
    id: sidebar
    objectName: "sidebar"
    color: Theme.sidebarBg
    clip: true

    property bool showPrefsPopup: false
    signal toggleCollapseRequested()

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // Unified 38px brand header (matches right top tabbar height cleanly)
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
                anchors.leftMargin: 12
                anchors.rightMargin: 8
                spacing: 7

                VectorIcon {
                    width: 15
                    height: 15
                    name: "layoutGrid"
                    color: Theme.textPrimary
                    strokeWidth: 1.75
                }

                Text {
                    text: "Castor"
                    font.pixelSize: 13
                    font.weight: Font.DemiBold
                    color: Theme.textPrimary
                    renderType: Text.NativeRendering
                }

                Item { Layout.fillWidth: true }

                CastorIconButton {
                    objectName: "btn_new_task"
                    accessibleName: "New Task"
                    iconName: "plus"
                    onClicked: agentBridge.startNewTask()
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

        // 2-tier Project -> Sessions tree (3rd Worktree tier rendered ONLY when worktreesEnabled === true)
        Flickable {
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            contentWidth: width
            contentHeight: treeCol.implicitHeight + 16
            boundsBehavior: Flickable.StopAtBounds

            ColumnLayout {
                id: treeCol
                x: 6
                y: 8
                width: parent.width - 12
                spacing: 8

                Repeater {
                    model: agentBridge.projects
                    delegate: ColumnLayout {
                        id: projGroup
                        required property var modelData
                        Layout.fillWidth: true
                        spacing: 1

                        CastorTreeRow {
                            objectName: "proj_" + projGroup.modelData.id
                            Layout.fillWidth: true
                            implicitHeight: 26
                            leftIndent: 6
                            iconName: "projects"
                            label: projGroup.modelData.name
                            meta: projGroup.modelData.branch
                            active: false
                            onClicked: agentBridge.selectProject(projGroup.modelData.id)
                        }

                        // Optional 3rd tier (Worktree) — zero visual cost when disabled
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
                                    Layout.leftMargin: 14
                                    Layout.topMargin: sessWrap.index > 0 ? 3 : 1
                                    spacing: 5

                                    VectorIcon {
                                        width: 11
                                        height: 11
                                        name: "branch"
                                        color: Theme.textMuted
                                    }

                                    Text {
                                        text: sessWrap.modelData.worktree || "main"
                                        font.family: terminalPrefs.fontFamily
                                        font.pixelSize: 11
                                        color: Theme.textSecondary
                                        renderType: Text.NativeRendering
                                    }
                                }

                                CastorTreeRow {
                                    objectName: "sess_" + sessWrap.modelData.id
                                    Layout.fillWidth: true
                                    leftIndent: layoutStore.worktreesEnabled ? 22 : 16
                                    dotKind: sessWrap.modelData.live ? "live" : "idle"
                                    label: sessWrap.modelData.title
                                    meta: sessWrap.modelData.time
                                    active: agentBridge.activeSessionId === sessWrap.modelData.id
                                    onClicked: {
                                        agentBridge.selectSession(sessWrap.modelData.id)
                                        layoutStore.activeTabId = "tab-main"
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }

        // Inline compact settings drawer (opens cleanly above footer only when toggled)
        Rectangle {
            visible: sidebar.showPrefsPopup
            Layout.fillWidth: true
            Layout.margins: 6
            implicitHeight: prefsCol.implicitHeight + 16
            radius: Theme.radiusCard
            color: Theme.popoverBg
            border.width: 1
            border.color: Theme.borderStrong

            ColumnLayout {
                id: prefsCol
                anchors.fill: parent
                anchors.margins: 8
                spacing: 8

                RowLayout {
                    Layout.fillWidth: true
                    Text {
                        text: "皮肤"
                        font.pixelSize: 11
                        color: Theme.textSecondary
                        renderType: Text.NativeRendering
                    }
                    Item { Layout.fillWidth: true }
                    CastorButton {
                        objectName: "btn_skin_light"
                        text: "浅"
                        variant: Theme.skin === "light" ? "accent" : "ghost"
                        implicitHeight: 22
                        implicitWidth: 28
                        onClicked: layoutStore.skin = "light"
                    }
                    CastorButton {
                        objectName: "btn_skin_dark"
                        text: "深"
                        variant: Theme.skin === "dark" ? "accent" : "ghost"
                        implicitHeight: 22
                        implicitWidth: 28
                        onClicked: layoutStore.skin = "dark"
                    }
                    CastorButton {
                        objectName: "btn_skin_pure"
                        text: "透"
                        variant: Theme.skin === "pure" ? "accent" : "ghost"
                        implicitHeight: 22
                        implicitWidth: 28
                        onClicked: layoutStore.skin = "pure"
                    }
                }

                RowLayout {
                    Layout.fillWidth: true
                    Text {
                        text: "字体"
                        font.pixelSize: 11
                        color: Theme.textSecondary
                        renderType: Text.NativeRendering
                    }
                    Item { Layout.fillWidth: true }
                    CastorButton {
                        objectName: "btn_cycle_font"
                        text: terminalPrefs.fontFamily.slice(0, 14)
                        variant: "surface"
                        implicitHeight: 22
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
                        font.pixelSize: 11
                        color: Theme.textSecondary
                        renderType: Text.NativeRendering
                    }
                    Item { Layout.fillWidth: true }
                    CastorButton {
                        objectName: "btn_toggle_worktree"
                        text: layoutStore.worktreesEnabled ? "开" : "关"
                        variant: layoutStore.worktreesEnabled ? "accent" : "surface"
                        implicitHeight: 22
                        implicitWidth: 36
                        onClicked: layoutStore.worktreesEnabled = !layoutStore.worktreesEnabled
                    }
                }
            }
        }

        CastorDivider { Layout.fillWidth: true }

        // Minimal 34px bottom footer: real memory telemetry + skin cycle + prefs toggle
        Item {
            Layout.fillWidth: true
            Layout.preferredHeight: 34

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 12
                anchors.rightMargin: 8
                spacing: 4

                Text {
                    objectName: "memory_badge"
                    text: acrylic.memoryText
                    font.family: terminalPrefs.fontFamily
                    font.pixelSize: 11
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

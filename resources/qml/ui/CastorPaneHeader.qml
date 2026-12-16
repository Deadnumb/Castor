import QtQuick
import QtQuick.Layouts
import Castor 1.0
import "../components"

// Unified ultra-thin pane header (29px normal, shrinks to 24px in Pure Acrylic "Linux 嘉豪" mode)
Rectangle {
    id: root
    property string paneId: ""
    property string iconName: ""
    property string title: ""
    property string tag: ""
    property string titleObjectName: ""
    property bool darkSurface: false
    property bool showClose: true
    signal splitHorizontalRequested()
    signal splitVerticalRequested()
    signal closeRequested()

    implicitHeight: Theme.paneHeaderHeight
    color: darkSurface ? Theme.terminalTabBarBg : Theme.paneHeaderBg
    clip: true

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: 10
        anchors.rightMargin: 6
        spacing: 6

        VectorIcon {
            visible: root.iconName.length > 0
            width: 12
            height: 12
            name: root.iconName
            color: root.darkSurface ? Theme.termTextMuted : Theme.textSecondary
        }

        Text {
            objectName: root.titleObjectName
            Layout.fillWidth: true
            Layout.minimumWidth: 36
            text: root.title
            font.pixelSize: 12
            font.weight: Font.Medium
            font.family: root.darkSurface ? terminalPrefs.fontFamily : "Segoe UI Variable Text"
            color: root.darkSurface ? Theme.termTextActive : Theme.textPrimary
            elide: Text.ElideRight
            renderType: Text.NativeRendering
        }

        Rectangle {
            visible: root.tag.length > 0 && root.width >= 300
            height: 17
            implicitWidth: tagText.implicitWidth + 8
            radius: 3
            color: root.darkSurface ? Theme.termHoverBg : Theme.centerSubtleBg

            Text {
                id: tagText
                anchors.centerIn: parent
                text: root.tag
                font.family: terminalPrefs.fontFamily
                font.pixelSize: 10
                color: root.darkSurface ? Theme.termTextMuted : Theme.textMuted
                renderType: Text.NativeRendering
            }
        }

        CastorIconButton {
            objectName: "btn_split_h_" + root.paneId
            accessibleName: "Split Pane Right"
            iconName: "splitV"
            iconSize: 12
            implicitWidth: 22
            implicitHeight: 22
            darkSurface: root.darkSurface
            onClicked: root.splitHorizontalRequested()
        }

        CastorIconButton {
            objectName: "btn_split_v_" + root.paneId
            accessibleName: "Split Pane Down"
            iconName: "splitH"
            iconSize: 12
            implicitWidth: 22
            implicitHeight: 22
            darkSurface: root.darkSurface
            onClicked: root.splitVerticalRequested()
        }

        CastorIconButton {
            visible: root.showClose
            objectName: "btn_close_" + root.paneId
            accessibleName: "Close Pane"
            iconName: "close"
            iconSize: 11
            implicitWidth: 22
            implicitHeight: 22
            darkSurface: root.darkSurface
            onClicked: root.closeRequested()
        }
    }

    CastorDivider {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        darkSurface: root.darkSurface
    }
}

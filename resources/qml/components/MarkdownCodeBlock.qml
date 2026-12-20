import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Castor 1.0
import "../ui"

// Seamless syntax-highlighted code block with top-left language label and top-right Copy button
// on a single continuous surface (zero horizontal header divider).
Rectangle {
    id: codeCard
    property var block: null
    property real categoryScale: 1.0
    property bool copied: false
    readonly property font codeFont: layoutStore.codeEditorFont(codeCard.sf(Theme.fontCode))

    function sf(px) {
        return Math.max(9, Math.round(px * categoryScale))
    }

    implicitHeight: codeCol.implicitHeight
    radius: Theme.radiusCard
    color: Theme.codeCardBg
    border.width: 1
    border.color: Theme.border
    clip: true

    Timer {
        id: resetTimer
        interval: 1400
        onTriggered: codeCard.copied = false
    }

    ColumnLayout {
        id: codeCol
        width: parent.width
        spacing: 0

        Item {
            Layout.fillWidth: true
            Layout.preferredHeight: Math.round(28 * Theme.uiScale)

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: Math.round(12 * Theme.uiScale)
                anchors.rightMargin: Math.round(6 * Theme.uiScale)
                anchors.topMargin: Math.round(4 * Theme.uiScale)
                spacing: Math.round(8 * Theme.uiScale)

                Text {
                    text: (codeCard.block && codeCard.block.language) || "text"
                    font.family: Theme.codeFont
                    font.pixelSize: codeCard.sf(Theme.fontXs)
                    font.weight: Font.Medium
                    color: Theme.textMuted
                    renderType: Text.NativeRendering
                }

                Item { Layout.fillWidth: true }

                CastorIconButton {
                    objectName: "btn_copy_code"
                    accessibleName: "Copy Code"
                    iconName: codeCard.copied ? "check" : "copy"
                    iconSize: Math.round(12 * Theme.uiScale)
                    implicitWidth: Math.round(22 * Theme.uiScale)
                    implicitHeight: Math.round(22 * Theme.uiScale)
                    onClicked: {
                        agentBridge.copyToClipboard((codeCard.block && codeCard.block.rawCode) || "")
                        codeCard.copied = true
                        resetTimer.restart()
                    }
                }
            }
        }

        Flickable {
            id: codeFlick
            Layout.fillWidth: true
            Layout.preferredHeight: codeText.implicitHeight + Math.round(16 * Theme.uiScale)
            contentWidth: Math.max(width, codeText.implicitWidth + Math.round(24 * Theme.uiScale))
            contentHeight: height
            clip: true
            flickableDirection: Flickable.HorizontalFlick
            boundsBehavior: Flickable.StopAtBounds

            ScrollBar.horizontal: CastorScrollBar {}

            TextEdit {
                id: codeText
                x: Math.round(12 * Theme.uiScale)
                y: Math.round(4 * Theme.uiScale)
                width: Math.max(codeFlick.width - Math.round(24 * Theme.uiScale), implicitWidth)
                readOnly: true
                selectByMouse: true
                wrapMode: TextEdit.NoWrap
                textFormat: TextEdit.RichText
                text: "<pre style=\"margin:0;white-space:pre;line-height:150%;\">" + ((codeCard.block && codeCard.block.html) || "") + "</pre>"
                font: codeCard.codeFont
                color: Theme.codeText
                selectionColor: Theme.accentSelection
                selectedTextColor: Theme.codeText
                renderType: Text.NativeRendering
            }
        }
    }
}

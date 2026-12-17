import QtQuick
import QtQuick.Layouts
import Castor 1.0
import "../ui"

// Shared md4c block-based Markdown + syntax-highlighted code renderer (used by File Viewer & Chat)
ColumnLayout {
    id: root
    property var blocks: []
    property bool compact: false
    spacing: Math.round((compact ? 8 : 11) * Theme.uiScale)

    Repeater {
        model: root.blocks || []
        delegate: Item {
            id: blkItem
            required property var modelData
            readonly property string kind: modelData.kind || "paragraph"
            Layout.fillWidth: true
            implicitHeight: {
                if (kind === "rule") return Math.round(10 * Theme.uiScale)
                if (kind === "code") return codeCard.implicitHeight
                if (kind === "quote") return quoteCard.implicitHeight
                return richText.implicitHeight
            }

            // Horizontal rule
            CastorDivider {
                visible: blkItem.kind === "rule"
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
            }

            // Heading / Paragraph / List / GFM Table
            TextEdit {
                id: richText
                visible: blkItem.kind === "heading" || blkItem.kind === "paragraph" ||
                         blkItem.kind === "list" || blkItem.kind === "table"
                width: parent.width
                readOnly: true
                selectByMouse: true
                wrapMode: TextEdit.Wrap
                textFormat: TextEdit.RichText
                text: blkItem.modelData.html || ""
                color: Theme.textPrimary
                selectionColor: Theme.accentSelection
                selectedTextColor: Theme.textPrimary
                font.family: Theme.uiFont
                font.pixelSize: {
                    if (blkItem.kind !== "heading") return Theme.fontMd
                    const lv = blkItem.modelData.level || 2
                    if (lv === 1) return root.compact ? Theme.fontH2 : Theme.fontH1
                    if (lv === 2) return root.compact ? Theme.fontH3 : Theme.fontH2
                    return Theme.fontH3
                }
                font.weight: blkItem.kind === "heading" ? Font.DemiBold : Font.Normal
                renderType: Text.NativeRendering
            }

            // Blockquote
            Rectangle {
                id: quoteCard
                visible: blkItem.kind === "quote"
                width: parent.width
                implicitHeight: quoteText.implicitHeight + Math.round(12 * Theme.uiScale)
                radius: Theme.radiusControl
                color: Theme.centerSubtleBg

                Rectangle {
                    anchors.left: parent.left
                    anchors.top: parent.top
                    anchors.bottom: parent.bottom
                    width: 3
                    radius: 1
                    color: Theme.accent
                }

                TextEdit {
                    id: quoteText
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.leftMargin: Math.round(12 * Theme.uiScale)
                    anchors.rightMargin: Math.round(10 * Theme.uiScale)
                    readOnly: true
                    selectByMouse: true
                    wrapMode: TextEdit.Wrap
                    textFormat: TextEdit.RichText
                    text: blkItem.modelData.html || ""
                    font.family: Theme.uiFont
                    font.pixelSize: Theme.fontSm
                    color: Theme.textSecondary
                    selectionColor: Theme.accentSelection
                    renderType: Text.NativeRendering
                }
            }

            // Syntax-highlighted code block card with language tag + Copy button
            Rectangle {
                id: codeCard
                visible: blkItem.kind === "code"
                width: parent.width
                implicitHeight: codeCol.implicitHeight
                radius: Theme.radiusCard
                color: Theme.codeCardBg
                border.width: 1
                border.color: Theme.border
                clip: true

                property bool copied: false
                Timer {
                    id: copyResetTimer
                    interval: 1400
                    onTriggered: codeCard.copied = false
                }

                ColumnLayout {
                    id: codeCol
                    width: parent.width
                    spacing: 0

                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: Math.round(28 * Theme.uiScale)
                        color: Theme.codeHeaderBg

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: Math.round(12 * Theme.uiScale)
                            anchors.rightMargin: Math.round(6 * Theme.uiScale)
                            spacing: 6

                            Text {
                                text: blkItem.modelData.language || "text"
                                font.family: terminalPrefs.fontFamily
                                font.pixelSize: Theme.fontXs
                                font.weight: Font.Medium
                                color: Theme.textSecondary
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
                                    agentBridge.copyToClipboard(blkItem.modelData.rawCode || "")
                                    codeCard.copied = true
                                    copyResetTimer.restart()
                                }
                            }
                        }

                        CastorDivider {
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.bottom: parent.bottom
                        }
                    }

                    Flickable {
                        Layout.fillWidth: true
                        Layout.preferredHeight: codeText.implicitHeight + Math.round(20 * Theme.uiScale)
                        contentWidth: Math.max(width, codeText.implicitWidth + Math.round(24 * Theme.uiScale))
                        contentHeight: height
                        clip: true
                        flickableDirection: Flickable.HorizontalFlick
                        boundsBehavior: Flickable.StopAtBounds

                        TextEdit {
                            id: codeText
                            x: Math.round(12 * Theme.uiScale)
                            y: Math.round(10 * Theme.uiScale)
                            readOnly: true
                            selectByMouse: true
                            textFormat: TextEdit.RichText
                            text: "<pre style=\"margin:0;white-space:pre;\">" + (blkItem.modelData.html || "") + "</pre>"
                            font.family: terminalPrefs.fontFamily
                            font.pixelSize: Theme.fontCode
                            color: Theme.codeText
                            selectionColor: Theme.accentSelection
                            selectedTextColor: Theme.textPrimary
                            renderType: Text.NativeRendering
                        }
                    }
                }
            }
        }
    }
}

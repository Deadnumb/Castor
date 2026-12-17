import QtQuick
import QtQuick.Layouts
import Castor 1.0
import "../ui"

// Shared md4c block-based Markdown, image, and syntax-highlighted code renderer.
ColumnLayout {
    id: root
    property var blocks: []
    property bool compact: false
    spacing: Math.round((compact ? 8 : 11) * Theme.uiScale)

    // Opens only external http/https links from rendered Markdown rich text.
    function openSafeLink(link) {
        if (!link) return
        const trimmed = String(link).trim()
        if (/^https?:\/\//i.test(trimmed)) {
            Qt.openUrlExternally(trimmed)
        }
    }

    Repeater {
        model: root.blocks || []
        delegate: Item {
            id: blkItem
            required property var modelData
            readonly property string kind: (modelData && modelData.kind) ? modelData.kind : "paragraph"
            Layout.fillWidth: true
            implicitHeight: {
                if (kind === "rule") return Math.round(10 * Theme.uiScale)
                if (kind === "code") return codeCard.implicitHeight
                if (kind === "quote") return quoteCard.implicitHeight
                if (kind === "image") return imageBlock.implicitHeight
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
                text: visible ? ((blkItem.modelData && blkItem.modelData.html) || "") : ""
                color: Theme.textPrimary
                selectionColor: Theme.accentSelection
                selectedTextColor: Theme.textPrimary
                font.family: Theme.uiFont
                font.pixelSize: {
                    if (blkItem.kind !== "heading") return Theme.fontMd
                    const lv = (blkItem.modelData && blkItem.modelData.level) || 2
                    if (lv === 1) return root.compact ? Theme.fontH2 : Theme.fontH1
                    if (lv === 2) return root.compact ? Theme.fontH3 : Theme.fontH2
                    return Theme.fontH3
                }
                font.weight: blkItem.kind === "heading" ? Font.DemiBold : Font.Normal
                renderType: Text.NativeRendering
                onLinkActivated: function(link) { root.openSafeLink(link) }
            }

            // Standalone or paragraph-split Markdown image
            Item {
                id: imageBlock
                visible: blkItem.kind === "image"
                width: parent.width
                implicitHeight: imageCol.implicitHeight

                readonly property string imgSource: blkItem.kind === "image" ? (blkItem.modelData.source || "") : ""
                readonly property string imgAlt: blkItem.kind === "image" ? String(blkItem.modelData.alt || "").trim() : ""
                readonly property string imgTitle: blkItem.kind === "image" ? String(blkItem.modelData.title || "").trim() : ""
                readonly property string imgRawSource: blkItem.kind === "image" ? String(blkItem.modelData.rawSource || "").trim() : ""
                readonly property int framePad: Math.round(8 * Theme.uiScale)
                readonly property real maxImgWidth: Math.max(1, width - framePad * 2)
                readonly property real maxImgHeight: Math.round(480 * Theme.uiScale)
                readonly property bool imageFailed: visible && (mdImage.status === Image.Error || imgSource.length === 0)
                readonly property real imgScale: (mdImage.status === Image.Ready && mdImage.implicitWidth > 0 && mdImage.implicitHeight > 0)
                                                 ? Math.min(1, maxImgWidth / mdImage.implicitWidth, maxImgHeight / mdImage.implicitHeight)
                                                 : 1
                readonly property int renderedWidth: (mdImage.status === Image.Ready && mdImage.implicitWidth > 0)
                                                     ? Math.max(1, Math.round(mdImage.implicitWidth * imgScale))
                                                     : 0
                readonly property int renderedHeight: (mdImage.status === Image.Ready && mdImage.implicitHeight > 0)
                                                      ? Math.max(1, Math.round(mdImage.implicitHeight * imgScale))
                                                      : 0

                ColumnLayout {
                    id: imageCol
                    width: parent.width
                    spacing: Math.round(6 * Theme.uiScale)

                    Rectangle {
                        id: imageFrame
                        objectName: "markdown_image_card"
                        Accessible.role: Accessible.Graphic
                        Accessible.name: imageBlock.imgAlt.length > 0
                                         ? imageBlock.imgAlt
                                         : (imageBlock.imgTitle.length > 0 ? imageBlock.imgTitle : "Markdown image")
                        Layout.preferredWidth: imageBlock.imageFailed
                                               ? imageBlock.width
                                               : (mdImage.status === Image.Ready
                                                  ? Math.min(imageBlock.width, imageBlock.renderedWidth + imageBlock.framePad * 2)
                                                  : Math.min(imageBlock.width, Math.round(160 * Theme.uiScale)))
                        Layout.preferredHeight: imageBlock.imageFailed
                                                ? errorText.implicitHeight + Math.round(16 * Theme.uiScale)
                                                : (mdImage.status === Image.Ready
                                                   ? imageBlock.renderedHeight + imageBlock.framePad * 2
                                                   : Math.round(44 * Theme.uiScale))
                        radius: Theme.radiusCard
                        color: Theme.centerSubtleBg
                        border.width: 1
                        border.color: Theme.border
                        clip: true

                        Image {
                            id: mdImage
                            objectName: "markdown_image"
                            anchors.centerIn: parent
                            width: imageBlock.renderedWidth
                            height: imageBlock.renderedHeight
                            visible: status === Image.Ready
                            source: imageBlock.imgSource
                            asynchronous: true
                            cache: true
                            fillMode: Image.PreserveAspectFit
                            smooth: true
                            mipmap: true
                        }

                        Text {
                            id: errorText
                            objectName: "markdown_image_error"
                            visible: imageBlock.imageFailed
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.verticalCenter: parent.verticalCenter
                            anchors.leftMargin: Math.round(12 * Theme.uiScale)
                            anchors.rightMargin: Math.round(12 * Theme.uiScale)
                            text: (imageBlock.imgRawSource.length > 0 && !imageBlock.imgRawSource.startsWith("data:"))
                                  ? ("Image unavailable: " + imageBlock.imgRawSource)
                                  : "Image unavailable"
                            textFormat: Text.PlainText
                            wrapMode: Text.WrapAnywhere
                            font.family: Theme.uiFont
                            font.pixelSize: Theme.fontSm
                            color: Theme.textMuted
                            renderType: Text.NativeRendering
                        }
                    }

                    Text {
                        id: altCaption
                        objectName: "markdown_image_caption"
                        visible: imageBlock.imgAlt.length > 0
                        Layout.fillWidth: true
                        text: imageBlock.imgAlt
                        textFormat: Text.PlainText
                        wrapMode: Text.Wrap
                        font.family: Theme.uiFont
                        font.pixelSize: Theme.fontXs
                        color: Theme.textMuted
                        renderType: Text.NativeRendering
                    }
                }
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
                    text: visible ? ((blkItem.modelData && blkItem.modelData.html) || "") : ""
                    font.family: Theme.uiFont
                    font.pixelSize: Theme.fontSm
                    color: Theme.textSecondary
                    selectionColor: Theme.accentSelection
                    renderType: Text.NativeRendering
                    onLinkActivated: function(link) { root.openSafeLink(link) }
                }
            }

            // Syntax-highlighted code block card with language tag and Copy button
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
                                text: (blkItem.modelData && blkItem.modelData.language) || "text"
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
                                    agentBridge.copyToClipboard((blkItem.modelData && blkItem.modelData.rawCode) || "")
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
                            text: visible ? ("<pre style=\"margin:0;white-space:pre;\">" + ((blkItem.modelData && blkItem.modelData.html) || "") + "</pre>") : ""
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

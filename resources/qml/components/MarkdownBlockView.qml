import QtQuick
import QtQuick.Layouts
import Castor 1.0
import "../ui"

// Single md4c Markdown block view (rule, heading, paragraph, image, callout, table, diff, or code).
// Reusable across both virtualized document ListViews and compact chat message lists.
Item {
    id: root
    property var block: null
    property int blockIndex: 0
    property real messageSeq: 0
    property bool compact: false
    property bool animateEntrance: false
    signal runInTerminalRequested(string commandText)
    readonly property real categoryScale: compact ? Theme.chatScale : Theme.markdownScale

    function htmlNeedsRichDecor(html) {
        if (!html || html.length === 0) return false
        return html.indexOf("monospace") >= 0
            || html.indexOf("<code") >= 0
            || html.indexOf("&#x261") >= 0
            || html.indexOf("\u2610") >= 0
            || html.indexOf("\u2611") >= 0
    }

    property bool _entered: !animateEntrance || castorHeadlessCheck || Theme.motionScale <= 0
    opacity: _entered ? 1.0 : 0.0
    transform: Translate {
        y: root._entered ? 0 : Math.round(6 * Theme.uiScale)
        Behavior on y {
            enabled: root.animateEntrance && !castorHeadlessCheck && Theme.motionScale > 0
            NumberAnimation {
                duration: Math.round(Theme.motionFastMs * Theme.motionScale)
                easing.type: Easing.BezierSpline
                easing.bezierCurve: Theme.easeOutExpoCurve
            }
        }
    }
    Behavior on opacity {
        enabled: root.animateEntrance && !castorHeadlessCheck && Theme.motionScale > 0
        NumberAnimation {
            duration: Math.round(Theme.motionFastMs * Theme.motionScale)
            easing.type: Easing.BezierSpline
            easing.bezierCurve: Theme.easeOutExpoCurve
        }
    }
    Component.onCompleted: if (!_entered) Qt.callLater(function() { root._entered = true })
    readonly property int resolvedUnitId: (block && block.unitId !== undefined && Number(block.unitId) > 0)
        ? Number(block.unitId)
        : (1000 + blockIndex)
    readonly property string resolvedPlainText: (block && block.plainText !== undefined)
        ? String(block.plainText)
        : ""

    function sf(px) {
        return Math.max(9, Math.round(px * categoryScale))
    }

    readonly property string kind: (block && block.kind) ? String(block.kind) : "paragraph"
    readonly property bool hasStructuredTable: kind === "table" && Boolean(
        block && ((block.headers && block.headers.length > 0) ||
                  (block.rows && block.rows.length > 0)))

    implicitHeight: blockLoader.item ? blockLoader.item.implicitHeight : 0

    // Opens only external http/https links from rendered Markdown rich text.
    function openSafeLink(link) {
        if (!link) return
        const trimmed = String(link).trim()
        if (/^https?:\/\//i.test(trimmed)) {
            Qt.openUrlExternally(trimmed)
        }
    }

    Loader {
        id: blockLoader
        width: root.width
        sourceComponent: {
            if (root.kind === "prose") return proseComp
            if (root.kind === "rule") return ruleComp
            if (root.kind === "heading") return headingComp
            if (root.kind === "image") return imageComp
            if (root.kind === "quote") return quoteComp
            if (root.hasStructuredTable) return tableComp
            if (root.kind === "diff") return diffComp
            if (root.kind === "code") return codeComp
            return richTextComp
        }
    }

    // Coalesced consecutive prose run (headings, paragraphs, lists, plain quotes, rules)
    // enabling continuous cross-paragraph drag selection inside a single TextEdit.
    Component {
        id: proseComp
        TextEdit {
            id: proseEdit
            objectName: "markdown_prose_text"
            width: root.width
            readOnly: true
            selectByMouse: true
            activeFocusOnPress: false
            persistentSelection: true
            wrapMode: TextEdit.WrapAtWordBoundaryOrAnywhere
            textFormat: TextEdit.RichText
            text: (root.block && root.block.html) || ""
            color: Theme.textBody
            selectionColor: Theme.accentSelection
            selectedTextColor: Theme.textPrimary
            font.family: Theme.uiFont
            font.pixelSize: root.sf(Theme.fontMd)
            font.weight: Font.Normal
            renderType: Text.NativeRendering
            onLinkActivated: function(link) { root.openSafeLink(link) }

            Loader {
                anchors.fill: parent
                z: -1
                active: root.htmlNeedsRichDecor(proseEdit.text)
                sourceComponent: Component {
                    MarkdownRichDecor {
                        targetText: proseEdit
                        codeFillColor: Theme.inlineCodeBg
                        codeBorderColor: Theme.inlineCodeBorder
                        checkFillColor: Theme.m3Primary
                        checkGlyphColor: Theme.m3PrimaryFg
                        uncheckedBorderColor: Theme.taskCheckUncheckedBorder
                        cornerRadius: markdownStyle ? markdownStyle.inlineCodeCornerRadius : 4.5
                        codePadX: markdownStyle ? markdownStyle.inlineCodePadX : 4.2
                        codePadTop: markdownStyle ? markdownStyle.inlineCodePadTop : 1.6
                        codePadBottom: markdownStyle ? markdownStyle.inlineCodePadBottom : 1.4
                        uiScale: Theme.uiScale
                    }
                }
            }

            TranscriptUnit.messageSeq: root.messageSeq
            TranscriptUnit.unitId: root.resolvedUnitId
            TranscriptUnit.sub: 0
            TranscriptUnit.role: TranscriptUnit.Text
            TranscriptUnit.pieceKind: TranscriptUnit.Prose
            TranscriptUnit.exportText: root.resolvedPlainText
            TranscriptUnit.textItem: proseEdit
        }
    }

    Component {
        id: ruleComp
        Item {
            id: ruleBlock
            readonly property bool isUnitSelected: TranscriptUnit.selected
            width: root.width
            implicitHeight: Math.round((root.compact ? 14 : 18) * Theme.uiScale)

            TranscriptUnit.messageSeq: root.messageSeq
            TranscriptUnit.unitId: root.resolvedUnitId
            TranscriptUnit.sub: 0
            TranscriptUnit.role: TranscriptUnit.Atomic
            TranscriptUnit.pieceKind: TranscriptUnit.Prose
            TranscriptUnit.exportText: "---"

            Rectangle {
                anchors.fill: parent
                radius: Theme.radiusSm
                color: ruleBlock.isUnitSelected ? Theme.accentSelection : "transparent"
                border.width: ruleBlock.isUnitSelected ? 1 : 0
                border.color: ruleBlock.isUnitSelected ? Theme.linkColor : "transparent"

                Behavior on color { ColorAnimation { duration: Theme.motionInstantMs } }
                Behavior on border.color { ColorAnimation { duration: Theme.motionInstantMs } }
            }

            CastorDivider {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
            }
        }
    }

    // Restrained editorial heading scale (no harsh underline rules).
    Component {
        id: headingComp
        Item {
            id: headingBlock
            width: root.width
            implicitHeight: headingCol.implicitHeight

            readonly property int level: (root.block && root.block.level) ? root.block.level : 2
            readonly property int topGap: {
                if (root.blockIndex <= 0) return 0
                const gaps = root.compact
                    ? (markdownStyle ? markdownStyle.headingTopGapsChat : [16, 14, 11, 8])
                    : (markdownStyle ? markdownStyle.headingTopGapsDoc : [22, 18, 14, 10])
                const idx = Math.max(0, Math.min(3, level - 1))
                return Math.round(Number(gaps[idx] || 10) * Theme.uiScale)
            }

            ColumnLayout {
                id: headingCol
                width: parent.width
                spacing: 0

                TextEdit {
                    id: headingEdit
                    Layout.fillWidth: true
                    Layout.topMargin: headingBlock.topGap
                    readOnly: true
                    selectByMouse: true
                    activeFocusOnPress: false
                    persistentSelection: true
                    wrapMode: TextEdit.WrapAtWordBoundaryOrAnywhere
                    textFormat: TextEdit.RichText
                    text: (root.block && root.block.html) || ""
                    color: Theme.textPrimary
                    selectionColor: Theme.accentSelection
                    selectedTextColor: Theme.textPrimary
                    font.family: Theme.uiFont
                    font.pixelSize: {
                        if (root.compact) {
                            if (headingBlock.level === 1) return root.sf(Theme.chatFontH1)
                            if (headingBlock.level === 2) return root.sf(Theme.chatFontH2)
                            if (headingBlock.level === 3) return root.sf(Theme.chatFontH3)
                            return root.sf(Theme.chatFontH4)
                        }
                        if (headingBlock.level === 1) return root.sf(Theme.fontH1)
                        if (headingBlock.level === 2) return root.sf(Theme.fontH2)
                        if (headingBlock.level === 3) return root.sf(Theme.fontH3)
                        return root.sf(Theme.fontH4)
                    }
                    font.weight: headingBlock.level <= 3 ? Font.Bold : Font.DemiBold
                    renderType: Text.NativeRendering
                    onLinkActivated: function(link) { root.openSafeLink(link) }

                    Loader {
                        anchors.fill: parent
                        z: -1
                        active: root.htmlNeedsRichDecor(headingEdit.text)
                        sourceComponent: Component {
                            MarkdownRichDecor {
                                targetText: headingEdit
                                codeFillColor: Theme.inlineCodeBg
                                codeBorderColor: Theme.inlineCodeBorder
                                checkFillColor: Theme.m3Primary
                                checkGlyphColor: Theme.m3PrimaryFg
                                uncheckedBorderColor: Theme.taskCheckUncheckedBorder
                                cornerRadius: markdownStyle ? markdownStyle.inlineCodeCornerRadius : 4.5
                                codePadX: markdownStyle ? markdownStyle.inlineCodePadX : 4.2
                                codePadTop: markdownStyle ? markdownStyle.inlineCodePadTop : 1.6
                                codePadBottom: markdownStyle ? markdownStyle.inlineCodePadBottom : 1.4
                                uiScale: Theme.uiScale
                            }
                        }
                    }

                    TranscriptUnit.messageSeq: root.messageSeq
                    TranscriptUnit.unitId: root.resolvedUnitId
                    TranscriptUnit.sub: 0
                    TranscriptUnit.role: TranscriptUnit.Text
                    TranscriptUnit.pieceKind: TranscriptUnit.Prose
                    TranscriptUnit.exportText: root.resolvedPlainText
                    TranscriptUnit.textItem: headingEdit
                }
            }
        }
    }

    // Paragraph / List / Fallback Table HTML
    Component {
        id: richTextComp
        TextEdit {
            id: richEdit
            width: root.width
            readOnly: true
            selectByMouse: true
            activeFocusOnPress: false
            persistentSelection: true
            wrapMode: TextEdit.WrapAtWordBoundaryOrAnywhere
            textFormat: TextEdit.RichText
            text: (root.block && root.block.html) || ""
            color: Theme.textBody
            selectionColor: Theme.accentSelection
            selectedTextColor: Theme.textPrimary
            font.family: Theme.uiFont
            font.pixelSize: root.sf(Theme.fontMd)
            font.weight: Font.Normal
            renderType: Text.NativeRendering
            onLinkActivated: function(link) { root.openSafeLink(link) }

            Loader {
                anchors.fill: parent
                z: -1
                active: root.htmlNeedsRichDecor(richEdit.text)
                sourceComponent: Component {
                    MarkdownRichDecor {
                        targetText: richEdit
                        codeFillColor: Theme.inlineCodeBg
                        codeBorderColor: Theme.inlineCodeBorder
                        checkFillColor: Theme.m3Primary
                        checkGlyphColor: Theme.m3PrimaryFg
                        uncheckedBorderColor: Theme.taskCheckUncheckedBorder
                        cornerRadius: markdownStyle ? markdownStyle.inlineCodeCornerRadius : 4.5
                        codePadX: markdownStyle ? markdownStyle.inlineCodePadX : 4.2
                        codePadTop: markdownStyle ? markdownStyle.inlineCodePadTop : 1.6
                        codePadBottom: markdownStyle ? markdownStyle.inlineCodePadBottom : 1.4
                        uiScale: Theme.uiScale
                    }
                }
            }

            TranscriptUnit.messageSeq: root.messageSeq
            TranscriptUnit.unitId: root.resolvedUnitId
            TranscriptUnit.sub: 0
            TranscriptUnit.role: TranscriptUnit.Text
            TranscriptUnit.pieceKind: TranscriptUnit.Prose
            TranscriptUnit.exportText: root.resolvedPlainText
            TranscriptUnit.textItem: richEdit
        }
    }

    // Standalone or paragraph-split Markdown image
    Component {
        id: imageComp
        Item {
            id: imageBlock
            width: root.width
            implicitHeight: imageCol.implicitHeight + Math.round(4 * Theme.uiScale)

            readonly property string imgSource: (root.block && root.block.source) ? String(root.block.source) : ""
            readonly property string imgAlt: (root.block && root.block.alt) ? String(root.block.alt).trim() : ""
            readonly property string imgTitle: (root.block && root.block.title) ? String(root.block.title).trim() : ""
            readonly property string imgRawSource: (root.block && root.block.rawSource) ? String(root.block.rawSource).trim() : ""
            readonly property int framePad: Math.round(8 * Theme.uiScale)
            readonly property real maxImgWidth: Math.max(1, width - framePad * 2)
            readonly property real maxImgHeight: Math.round(480 * Theme.uiScale)
            readonly property bool imageFailed: mdImage.status === Image.Error || imgSource.length === 0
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
                y: Math.round(2 * Theme.uiScale)
                width: parent.width
                spacing: Math.round(6 * Theme.uiScale)

                Rectangle {
                    id: imageCard
                    readonly property bool isUnitSelected: TranscriptUnit.selected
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
                    color: imageCard.isUnitSelected ? Theme.accentSelection : Theme.centerSubtleBg
                    border.width: imageCard.isUnitSelected ? 2 : 1
                    border.color: imageCard.isUnitSelected ? Theme.linkColor : Theme.border
                    clip: true

                    Behavior on color { ColorAnimation { duration: Theme.motionInstantMs } }
                    Behavior on border.color { ColorAnimation { duration: Theme.motionInstantMs } }

                    TranscriptUnit.messageSeq: root.messageSeq
                    TranscriptUnit.unitId: root.resolvedUnitId
                    TranscriptUnit.sub: 0
                    TranscriptUnit.role: TranscriptUnit.Atomic
                    TranscriptUnit.pieceKind: TranscriptUnit.AtomicCard
                    TranscriptUnit.exportText: root.resolvedPlainText.length > 0
                        ? root.resolvedPlainText
                        : (imageBlock.imgAlt.length > 0 ? imageBlock.imgAlt : imageBlock.imgRawSource)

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
                        font.pixelSize: root.sf(Theme.fontSm)
                        color: Theme.textMuted
                        renderType: Text.NativeRendering
                    }

                    Rectangle {
                        anchors.fill: parent
                        color: Theme.accentSelection
                        opacity: imageCard.isUnitSelected ? 1.0 : 0.0
                        Behavior on opacity { NumberAnimation { duration: Theme.motionInstantMs } }
                    }
                }

                Text {
                    objectName: "markdown_image_caption"
                    visible: imageBlock.imgAlt.length > 0
                    Layout.fillWidth: true
                    text: imageBlock.imgAlt
                    textFormat: Text.PlainText
                    wrapMode: Text.Wrap
                    font.family: Theme.uiFont
                    font.pixelSize: root.sf(Theme.fontXs)
                    color: Theme.textMuted
                    renderType: Text.NativeRendering
                }
            }
        }
    }

    // Quiet editorial blockquote & callout (2px left accent rule, transparent background).
    Component {
        id: quoteComp
        Item {
            id: quoteCard
            objectName: "markdown_callout_card"
            width: root.width
            implicitHeight: quoteCol.implicitHeight + Math.round(8 * Theme.uiScale)
            clip: true

            readonly property string calloutType: (root.block && root.block.calloutType) ? String(root.block.calloutType) : ""
            readonly property string calloutTitle: (root.block && root.block.calloutTitle) ? String(root.block.calloutTitle) : ""
            readonly property bool isCallout: calloutType.length > 0
            readonly property color accentColor: {
                if (calloutType === "note") return Theme.calloutNoteAccent
                if (calloutType === "tip") return Theme.calloutTipAccent
                if (calloutType === "important") return Theme.calloutImportantAccent
                if (calloutType === "warning") return Theme.calloutWarningAccent
                if (calloutType === "caution") return Theme.calloutDangerAccent
                return Theme.borderStrong
            }

            Rectangle {
                anchors.left: parent.left
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                anchors.topMargin: Math.round(2 * Theme.uiScale)
                anchors.bottomMargin: Math.round(2 * Theme.uiScale)
                width: 2
                color: quoteCard.accentColor
            }

            ColumnLayout {
                id: quoteCol
                x: Math.round(14 * Theme.uiScale)
                y: Math.round(4 * Theme.uiScale)
                width: Math.max(40, quoteCard.width - Math.round(18 * Theme.uiScale))
                spacing: Math.round(3 * Theme.uiScale)

                Text {
                    visible: quoteCard.calloutTitle.length > 0
                    Layout.fillWidth: true
                    text: quoteCard.calloutTitle
                    font.family: Theme.uiFont
                    font.pixelSize: root.sf(Theme.fontSm)
                    font.weight: Font.Bold
                    color: (quoteCard.calloutType === "warning" || quoteCard.calloutType === "caution")
                        ? quoteCard.accentColor
                        : Theme.textPrimary
                    renderType: Text.NativeRendering
                }

                TextEdit {
                    id: quoteEdit
                    readonly property string bodyHtml: (root.block && root.block.html) || ""
                    visible: bodyHtml.length > 0
                    Layout.fillWidth: true
                    readOnly: true
                    selectByMouse: true
                    activeFocusOnPress: false
                    persistentSelection: true
                    wrapMode: TextEdit.WrapAtWordBoundaryOrAnywhere
                    textFormat: TextEdit.RichText
                    text: bodyHtml
                    font.family: Theme.uiFont
                    font.pixelSize: root.sf(Theme.fontMd)
                    color: Theme.textSecondary
                    selectionColor: Theme.accentSelection
                    selectedTextColor: Theme.textPrimary
                    renderType: Text.NativeRendering
                    onLinkActivated: function(link) { root.openSafeLink(link) }

                    Loader {
                        anchors.fill: parent
                        z: -1
                        active: root.htmlNeedsRichDecor(quoteEdit.bodyHtml)
                        sourceComponent: Component {
                            MarkdownRichDecor {
                                targetText: quoteEdit
                                codeFillColor: Theme.inlineCodeBg
                                codeBorderColor: Theme.inlineCodeBorder
                                checkFillColor: Theme.m3Primary
                                checkGlyphColor: Theme.m3PrimaryFg
                                uncheckedBorderColor: Theme.taskCheckUncheckedBorder
                                cornerRadius: markdownStyle ? markdownStyle.inlineCodeCornerRadius : 4.5
                                codePadX: markdownStyle ? markdownStyle.inlineCodePadX : 4.2
                                codePadTop: markdownStyle ? markdownStyle.inlineCodePadTop : 1.6
                                codePadBottom: markdownStyle ? markdownStyle.inlineCodePadBottom : 1.4
                                uiScale: Theme.uiScale
                            }
                        }
                    }

                    TranscriptUnit.messageSeq: bodyHtml.length > 0 ? root.messageSeq : 0
                    TranscriptUnit.unitId: root.resolvedUnitId
                    TranscriptUnit.sub: 0
                    TranscriptUnit.role: TranscriptUnit.Text
                    TranscriptUnit.pieceKind: TranscriptUnit.Prose
                    TranscriptUnit.exportText: root.resolvedPlainText
                    TranscriptUnit.textItem: quoteEdit
                }
            }
        }
    }

    Component {
        id: tableComp
        MarkdownTableBlock {
            width: root.width
            block: root.block
            messageSeq: root.messageSeq
            unitId: root.resolvedUnitId
            categoryScale: root.categoryScale
            onLinkActivated: function(url) { root.openSafeLink(url) }
        }
    }

    Component {
        id: diffComp
        MarkdownDiffBlock {
            width: root.width
            block: root.block
            messageSeq: root.messageSeq
            unitId: root.resolvedUnitId
            categoryScale: root.categoryScale
        }
    }

    Component {
        id: codeComp
        MarkdownCodeBlock {
            width: root.width
            block: root.block
            messageSeq: root.messageSeq
            unitId: root.resolvedUnitId
            categoryScale: root.categoryScale
            onRunInTerminalRequested: function(cmd) { root.runInTerminalRequested(cmd) }
        }
    }
}

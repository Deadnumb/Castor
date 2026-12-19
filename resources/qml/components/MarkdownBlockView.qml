import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Castor 1.0
import "../ui"

// Single md4c Markdown block view (rule, heading, paragraph, image, callout, table, diff, or code).
// Reusable across both virtualized document ListViews and compact chat message lists.
Item {
    id: root
    property var block: null
    property int blockIndex: 0
    property bool compact: false
    readonly property real categoryScale: compact ? Theme.chatScale : Theme.markdownScale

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

    function textAlignFor(alignments, colIdx) {
        if (!alignments || colIdx < 0 || colIdx >= alignments.length) return Text.AlignLeft
        const a = String(alignments[colIdx] || "left")
        if (a === "center") return Text.AlignHCenter
        if (a === "right") return Text.AlignRight
        return Text.AlignLeft
    }

    // Estimates visual character units (CJK wide glyphs weighted higher) once per block.
    function estimateCellChars(html) {
        if (!html) return 0
        const plain = String(html)
            .replace(/<[^>]+>/g, "")
            .replace(/&nbsp;/g, " ")
            .replace(/&amp;/g, "&")
            .replace(/&lt;/g, "<")
            .replace(/&gt;/g, ">")
            .replace(/&quot;/g, "\"")
            .trim()
        let units = 0
        for (let i = 0; i < plain.length; ++i) {
            units += plain.charCodeAt(i) > 127 ? 1.85 : 1.0
        }
        return units
    }

    function computeTableCharUnits(headers, rows) {
        let colCount = headers ? headers.length : 0
        if (rows) {
            for (let r = 0; r < rows.length; ++r) {
                const row = rows[r]
                if (row && row.length > colCount) colCount = row.length
            }
        }
        if (colCount <= 0) return []

        const units = []
        for (let c = 0; c < colCount; ++c) {
            let maxUnits = 4
            if (headers && c < headers.length) {
                maxUnits = Math.max(maxUnits, estimateCellChars(headers[c]))
            }
            if (rows) {
                for (let r = 0; r < rows.length; ++r) {
                    const row = rows[r]
                    if (row && c < row.length) {
                        maxUnits = Math.max(maxUnits, estimateCellChars(row[c]))
                    }
                }
            }
            units.push(maxUnits)
        }
        return units
    }

    function scaleTableColumns(colUnits, availableW) {
        const colCount = colUnits ? colUnits.length : 0
        if (colCount <= 0) return []

        const charPx = root.sf(Theme.fontSm) * 0.62
        const cellPad = Math.round(24 * Theme.uiScale)
        const minColW = Math.round(76 * Theme.uiScale)
        const maxColW = Math.round(320 * Theme.uiScale)
        const desired = []
        let total = 0

        for (let c = 0; c < colCount; ++c) {
            const w = Math.max(minColW, Math.min(maxColW, Math.round(colUnits[c] * charPx + cellPad)))
            desired.push(w)
            total += w
        }

        const safeAvail = Math.max(120, Math.round(availableW))
        if (total <= 0) return desired

        // Fill card width cleanly when table fits, or compress gently up to 1.25x before horizontal scroll.
        if (total <= safeAvail || (colCount * minColW <= safeAvail && total <= safeAvail * 1.25)) {
            const scale = safeAvail / total
            const out = []
            let sum = 0
            for (let i = 0; i < colCount; ++i) {
                const w = (i === colCount - 1)
                    ? Math.max(minColW, safeAvail - sum)
                    : Math.max(minColW, Math.round(desired[i] * scale))
                out.push(w)
                sum += w
            }
            return out
        }
        return desired
    }

    function computeMaxDiffUnits(lines) {
        if (!lines || lines.length === 0) return 0
        let maxUnits = 0
        for (let i = 0; i < lines.length; ++i) {
            const txt = (lines[i] && lines[i].text !== undefined) ? String(lines[i].text) : ""
            let units = 0
            for (let j = 0; j < txt.length; ++j) {
                units += txt.charCodeAt(j) > 127 ? 2.0 : 1.0
            }
            if (units > maxUnits) maxUnits = units
        }
        return maxUnits
    }

    Loader {
        id: blockLoader
        width: root.width
        sourceComponent: {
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

    // Horizontal rule
    Component {
        id: ruleComp
        Item {
            width: root.width
            implicitHeight: Math.round((root.compact ? 14 : 18) * Theme.uiScale)

            CastorDivider {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
            }
        }
    }

    // Heading (H1-H4 with top breathing space and H1/H2 bottom hairline divider)
    Component {
        id: headingComp
        Item {
            id: headingBlock
            width: root.width
            implicitHeight: headingCol.implicitHeight

            readonly property int level: (root.block && root.block.level) ? root.block.level : 2
            readonly property int topGap: {
                if (root.blockIndex <= 0) return 0
                if (level === 1) return Math.round((root.compact ? 8 : 14) * Theme.uiScale)
                if (level === 2) return Math.round((root.compact ? 6 : 12) * Theme.uiScale)
                if (level === 3) return Math.round((root.compact ? 4 : 8) * Theme.uiScale)
                return Math.round((root.compact ? 2 : 4) * Theme.uiScale)
            }

            ColumnLayout {
                id: headingCol
                width: parent.width
                spacing: 0

                TextEdit {
                    id: headingText
                    Layout.fillWidth: true
                    Layout.topMargin: headingBlock.topGap
                    readOnly: true
                    selectByMouse: true
                    wrapMode: TextEdit.Wrap
                    textFormat: TextEdit.RichText
                    text: (root.block && root.block.html) || ""
                    color: Theme.textPrimary
                    selectionColor: Theme.accentSelection
                    selectedTextColor: Theme.textPrimary
                    font.family: Theme.uiFont
                    font.pixelSize: {
                        if (headingBlock.level === 1) return root.sf(Theme.fontH1)
                        if (headingBlock.level === 2) return root.sf(Theme.fontH2)
                        if (headingBlock.level === 3) return root.sf(Theme.fontH3)
                        return root.sf(Theme.fontH4)
                    }
                    font.weight: {
                        if (headingBlock.level === 1) return Font.Bold
                        if (headingBlock.level <= 3) return Font.DemiBold
                        return Font.Medium
                    }
                    renderType: Text.NativeRendering
                    onLinkActivated: function(link) { root.openSafeLink(link) }
                }

                Rectangle {
                    visible: headingBlock.level <= 2
                    Layout.fillWidth: true
                    Layout.topMargin: Math.round(5 * Theme.uiScale)
                    implicitHeight: 1
                    color: Theme.borderSoft
                }
            }
        }
    }

    // Paragraph / List / Fallback Table HTML
    Component {
        id: richTextComp
        TextEdit {
            width: root.width
            readOnly: true
            selectByMouse: true
            wrapMode: TextEdit.Wrap
            textFormat: TextEdit.RichText
            text: (root.block && root.block.html) || ""
            color: Theme.textPrimary
            selectionColor: Theme.accentSelection
            selectedTextColor: Theme.textPrimary
            font.family: Theme.uiFont
            font.pixelSize: root.sf(Theme.fontMd)
            font.weight: Font.Normal
            renderType: Text.NativeRendering
            onLinkActivated: function(link) { root.openSafeLink(link) }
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
                        font.pixelSize: root.sf(Theme.fontSm)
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
                    font.pixelSize: root.sf(Theme.fontXs)
                    color: Theme.textMuted
                    renderType: Text.NativeRendering
                }
            }
        }
    }

    // Blockquote & GitHub Alert Callout
    Component {
        id: quoteComp
        Rectangle {
            id: quoteCard
            objectName: "markdown_callout_card"
            width: root.width
            implicitHeight: quoteCol.implicitHeight + Math.round(20 * Theme.uiScale)
            radius: Theme.radiusControl
            color: Theme.calloutBg
            clip: true

            readonly property string calloutType: (root.block && root.block.calloutType) ? String(root.block.calloutType) : ""
            readonly property string calloutTitle: (root.block && root.block.calloutTitle) ? String(root.block.calloutTitle) : ""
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
                width: 3
                color: quoteCard.accentColor
            }

            ColumnLayout {
                id: quoteCol
                x: Math.round(14 * Theme.uiScale)
                y: Math.round(10 * Theme.uiScale)
                width: Math.max(40, quoteCard.width - Math.round(26 * Theme.uiScale))
                spacing: Math.round(4 * Theme.uiScale)

                Text {
                    visible: quoteCard.calloutTitle.length > 0
                    Layout.fillWidth: true
                    text: quoteCard.calloutTitle
                    font.family: Theme.uiFont
                    font.pixelSize: root.sf(Theme.fontSm)
                    font.weight: Font.DemiBold
                    color: quoteCard.accentColor
                    renderType: Text.NativeRendering
                }

                TextEdit {
                    id: quoteText
                    readonly property string bodyHtml: (root.block && root.block.html) || ""
                    visible: bodyHtml.length > 0
                    Layout.fillWidth: true
                    readOnly: true
                    selectByMouse: true
                    wrapMode: TextEdit.Wrap
                    textFormat: TextEdit.RichText
                    text: bodyHtml
                    font.family: Theme.uiFont
                    font.pixelSize: root.sf(Theme.fontMd)
                    color: Theme.textSecondary
                    selectionColor: Theme.accentSelection
                    selectedTextColor: Theme.textPrimary
                    renderType: Text.NativeRendering
                    onLinkActivated: function(link) { root.openSafeLink(link) }
                }
            }
        }
    }

    // Native GFM Table Card with precomputed column character units
    Component {
        id: tableComp
        Rectangle {
            id: tableCard
            objectName: "markdown_table_card"
            width: root.width
            implicitHeight: tableFlick.implicitHeight + 2
            radius: Theme.radiusCard
            color: Theme.tableRowBg
            border.width: 1
            border.color: Theme.border
            clip: true

            readonly property var headers: (root.block && root.block.headers) || []
            readonly property var rows: (root.block && root.block.rows) || []
            readonly property var alignments: (root.block && root.block.alignments) || []
            // Cached once per block so live uiScale zoom skips HTML stripping regexes.
            readonly property var colUnits: root.computeTableCharUnits(headers, rows)
            readonly property int innerAvailableW: Math.max(120, width - 2)
            readonly property var colWidths: root.scaleTableColumns(colUnits, innerAvailableW)
            readonly property int totalTableW: {
                let sum = 0
                for (let i = 0; i < colWidths.length; ++i) sum += colWidths[i]
                return Math.max(innerAvailableW, sum)
            }
            readonly property int cellPadH: 12
            readonly property int cellPadV: 8
            readonly property int minRowH: Math.round(32 * Theme.uiScale)

            function colWidthAt(idx) {
                if (idx >= 0 && idx < colWidths.length) return colWidths[idx]
                return Math.round(100 * Theme.uiScale)
            }

            Flickable {
                id: tableFlick
                anchors.fill: parent
                anchors.margins: 1
                implicitHeight: tableInnerCol.implicitHeight
                contentWidth: Math.max(width, tableInnerCol.width)
                contentHeight: height
                clip: true
                flickableDirection: Flickable.HorizontalFlick
                boundsBehavior: Flickable.StopAtBounds

                ScrollBar.horizontal: ScrollBar {
                    policy: ScrollBar.AsNeeded
                    height: 5
                }

                Column {
                    id: tableInnerCol
                    width: tableCard.totalTableW
                    spacing: 0

                    // Header row
                    Rectangle {
                        id: headerRowBox
                        visible: tableCard.headers.length > 0
                        width: tableInnerCol.width
                        height: headerCellsRow.implicitHeight + (tableCard.rows.length > 0 ? 1 : 0)
                        color: Theme.tableHeaderBg

                        Row {
                            id: headerCellsRow
                            spacing: 0
                            Repeater {
                                model: tableCard.headers
                                delegate: Item {
                                    id: hCellItem
                                    required property var modelData
                                    required property int index
                                    width: tableCard.colWidthAt(index)
                                    height: Math.max(tableCard.minRowH, hCellText.implicitHeight + tableCard.cellPadV * 2)

                                    Text {
                                        id: hCellText
                                        x: tableCard.cellPadH
                                        y: tableCard.cellPadV
                                        width: Math.max(20, parent.width - tableCard.cellPadH * 2)
                                        wrapMode: Text.Wrap
                                        textFormat: Text.RichText
                                        horizontalAlignment: root.textAlignFor(tableCard.alignments, hCellItem.index)
                                        text: String(hCellItem.modelData || "")
                                        font.family: Theme.uiFont
                                        font.pixelSize: root.sf(Theme.fontSm)
                                        font.weight: Font.DemiBold
                                        color: Theme.textPrimary
                                        renderType: Text.NativeRendering
                                        onLinkActivated: function(link) { root.openSafeLink(link) }
                                    }
                                }
                            }
                        }

                        Rectangle {
                            visible: tableCard.rows.length > 0
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.bottom: parent.bottom
                            height: 1
                            color: Theme.border
                        }
                    }

                    // Zebra-striped body rows
                    Repeater {
                        model: tableCard.rows
                        delegate: Rectangle {
                            id: bodyRowBox
                            required property var modelData
                            required property int index
                            readonly property bool isLastRow: index === tableCard.rows.length - 1
                            width: tableInnerCol.width
                            height: bodyCellsRow.implicitHeight + (isLastRow ? 0 : 1)
                            color: (index % 2 === 0) ? Theme.tableRowBg : Theme.tableRowAltBg

                            Row {
                                id: bodyCellsRow
                                spacing: 0
                                Repeater {
                                    model: bodyRowBox.modelData || []
                                    delegate: Item {
                                        id: bCellItem
                                        required property var modelData
                                        required property int index
                                        width: tableCard.colWidthAt(index)
                                        height: Math.max(tableCard.minRowH, bCellText.implicitHeight + tableCard.cellPadV * 2)

                                        Text {
                                            id: bCellText
                                            x: tableCard.cellPadH
                                            y: tableCard.cellPadV
                                            width: Math.max(20, parent.width - tableCard.cellPadH * 2)
                                            wrapMode: Text.Wrap
                                            textFormat: Text.RichText
                                            horizontalAlignment: root.textAlignFor(tableCard.alignments, bCellItem.index)
                                            text: String(bCellItem.modelData || "")
                                            font.family: Theme.uiFont
                                            font.pixelSize: root.sf(Theme.fontSm)
                                            color: Theme.textPrimary
                                            renderType: Text.NativeRendering
                                            onLinkActivated: function(link) { root.openSafeLink(link) }
                                        }
                                    }
                                }
                            }

                            Rectangle {
                                visible: !bodyRowBox.isLastRow
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.bottom: parent.bottom
                                height: 1
                                color: Theme.borderSoft
                            }
                        }
                    }
                }
            }
        }
    }

    // Full-width unified diff card with O(1) width estimation
    Component {
        id: diffComp
        Rectangle {
            id: diffCard
            objectName: "markdown_diff_card"
            width: root.width
            implicitHeight: diffCol.implicitHeight
            radius: Theme.radiusCard
            color: Theme.codeCardBg
            border.width: 1
            border.color: Theme.border
            clip: true

            readonly property var diffLines: (root.block && root.block.diffLines) || []
            readonly property int addedCount: (root.block && root.block.addedCount) ? root.block.addedCount : 0
            readonly property int removedCount: (root.block && root.block.removedCount) ? root.block.removedCount : 0
            readonly property real maxDiffUnits: root.computeMaxDiffUnits(diffLines)
            property bool copied: false

            FontMetrics {
                id: diffFontMetrics
                font.family: terminalPrefs.fontFamily
                font.pixelSize: root.sf(Theme.fontCode)
            }

            Timer {
                id: diffCopyResetTimer
                interval: 1400
                onTriggered: diffCard.copied = false
            }

            ColumnLayout {
                id: diffCol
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
                        spacing: Math.round(8 * Theme.uiScale)

                        Text {
                            text: (root.block && root.block.language) || "diff"
                            font.family: terminalPrefs.fontFamily
                            font.pixelSize: root.sf(Theme.fontXs)
                            font.weight: Font.Medium
                            color: Theme.textSecondary
                            renderType: Text.NativeRendering
                        }

                        Text {
                            visible: diffCard.addedCount > 0
                            text: "+" + diffCard.addedCount
                            font.family: terminalPrefs.fontFamily
                            font.pixelSize: root.sf(Theme.fontXs)
                            font.weight: Font.Medium
                            color: Theme.diffAddFg
                            renderType: Text.NativeRendering
                        }

                        Text {
                            visible: diffCard.removedCount > 0
                            text: "-" + diffCard.removedCount
                            font.family: terminalPrefs.fontFamily
                            font.pixelSize: root.sf(Theme.fontXs)
                            font.weight: Font.Medium
                            color: Theme.diffDelFg
                            renderType: Text.NativeRendering
                        }

                        Item { Layout.fillWidth: true }

                        CastorIconButton {
                            objectName: "btn_copy_diff"
                            accessibleName: "Copy Diff"
                            iconName: diffCard.copied ? "check" : "copy"
                            iconSize: Math.round(12 * Theme.uiScale)
                            implicitWidth: Math.round(22 * Theme.uiScale)
                            implicitHeight: Math.round(22 * Theme.uiScale)
                            onClicked: {
                                agentBridge.copyToClipboard((root.block && root.block.rawCode) || "")
                                diffCard.copied = true
                                diffCopyResetTimer.restart()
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
                    id: diffFlick
                    Layout.fillWidth: true
                    Layout.preferredHeight: diffLinesCol.implicitHeight + Math.round(12 * Theme.uiScale)
                    contentWidth: Math.max(width, diffLinesCol.width)
                    contentHeight: height
                    clip: true
                    flickableDirection: Flickable.HorizontalFlick
                    boundsBehavior: Flickable.StopAtBounds

                    ScrollBar.horizontal: ScrollBar {
                        policy: ScrollBar.AsNeeded
                        height: 5
                    }

                    Column {
                        id: diffLinesCol
                        y: Math.round(6 * Theme.uiScale)
                        readonly property real estimatedW: Math.ceil(diffCard.maxDiffUnits * Math.max(6, diffFontMetrics.advanceWidth("0"))) + Math.round(28 * Theme.uiScale)
                        width: Math.max(diffFlick.width, estimatedW)
                        spacing: 0

                        Repeater {
                            model: diffCard.diffLines
                            delegate: Rectangle {
                                id: diffRow
                                required property var modelData
                                readonly property string rowType: (modelData && modelData.type) ? String(modelData.type) : "ctx"

                                width: diffLinesCol.width
                                height: Math.max(Math.round(20 * Theme.uiScale), diffLineText.implicitHeight + Math.round(4 * Theme.uiScale))
                                color: {
                                    if (rowType === "add") return Theme.diffAddBg
                                    if (rowType === "del") return Theme.diffDelBg
                                    if (rowType === "hunk") return Theme.diffHunkBg
                                    return "transparent"
                                }

                                Text {
                                    id: diffLineText
                                    x: 12
                                    anchors.verticalCenter: parent.verticalCenter
                                    textFormat: Text.PlainText
                                    text: (diffRow.modelData && diffRow.modelData.text !== undefined) ? String(diffRow.modelData.text) : ""
                                    font.family: terminalPrefs.fontFamily
                                    font.pixelSize: root.sf(Theme.fontCode)
                                    color: {
                                        if (diffRow.rowType === "add") return Theme.diffAddFg
                                        if (diffRow.rowType === "del") return Theme.diffDelFg
                                        if (diffRow.rowType === "hunk") return Theme.diffHunkFg
                                        return Theme.codeText
                                    }
                                    renderType: Text.NativeRendering
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    // Syntax-highlighted code block card with language tag and Copy button
    Component {
        id: codeComp
        Rectangle {
            id: codeCard
            width: root.width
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
                            text: (root.block && root.block.language) || "text"
                            font.family: terminalPrefs.fontFamily
                            font.pixelSize: root.sf(Theme.fontXs)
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
                                agentBridge.copyToClipboard((root.block && root.block.rawCode) || "")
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

                    ScrollBar.horizontal: ScrollBar {
                        policy: ScrollBar.AsNeeded
                        height: 5
                    }

                    TextEdit {
                        id: codeText
                        x: Math.round(12 * Theme.uiScale)
                        y: Math.round(10 * Theme.uiScale)
                        readOnly: true
                        selectByMouse: true
                        textFormat: TextEdit.RichText
                        text: "<pre style=\"margin:0;white-space:pre;line-height:150%;\">" + ((root.block && root.block.html) || "") + "</pre>"
                        font.family: terminalPrefs.fontFamily
                        font.pixelSize: root.sf(Theme.fontCode)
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

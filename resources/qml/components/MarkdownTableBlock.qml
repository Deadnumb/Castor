import QtQuick
import QtQuick.Controls
import Castor 1.0
import "../ui"
import "MarkdownTableLayout.js" as TableLayout

// Frameless editorial GFM table with horizontal row hairlines only and selectable cells.
Item {
    id: tableCard
    objectName: "markdown_table_card"

    property var block: null
    property real messageSeq: 0
    property int unitId: 1000
    property real categoryScale: 1.0
    signal linkActivated(string url)

    function stripHtmlTags(s) {
        return String(s || "").replace(/<[^>]*>/g, "")
            .replace(/&lt;/g, "<").replace(/&gt;/g, ">")
            .replace(/&quot;/g, "\"").replace(/&#39;/g, "'").replace(/&amp;/g, "&")
    }

    function headerPlainAt(colIdx) {
        const list = (block && block.headerPlainTexts) ? block.headerPlainTexts : null
        if (list && colIdx >= 0 && colIdx < list.length) return String(list[colIdx] || "")
        if (colIdx >= 0 && colIdx < headers.length) return stripHtmlTags(headers[colIdx])
        return ""
    }

    function bodyPlainAt(rowIdx, colIdx) {
        const matrix = (block && block.rowPlainTexts) ? block.rowPlainTexts : null
        if (matrix && rowIdx >= 0 && rowIdx < matrix.length) {
            const r = matrix[rowIdx]
            if (r && colIdx >= 0 && colIdx < r.length) return String(r[colIdx] || "")
        }
        if (rowIdx >= 0 && rowIdx < rows.length) {
            const rawRow = rows[rowIdx]
            if (rawRow && colIdx >= 0 && colIdx < rawRow.length) return stripHtmlTags(rawRow[colIdx])
        }
        return ""
    }

    function cellNeedsRichDecor(html) {
        if (!html || html.length === 0) return false
        return html.indexOf("monospace") >= 0
            || html.indexOf("<code") >= 0
            || html.indexOf("&#x261") >= 0
            || html.indexOf("\u2610") >= 0
            || html.indexOf("\u2611") >= 0
    }

    function sf(px) {
        return Math.max(9, Math.round(px * categoryScale))
    }

    function textAlignFor(alignmentsList, colIdx) {
        if (!alignmentsList || colIdx < 0 || colIdx >= alignmentsList.length) return TextEdit.AlignLeft
        const a = String(alignmentsList[colIdx] || "left")
        if (a === "center") return TextEdit.AlignHCenter
        if (a === "right") return TextEdit.AlignRight
        return TextEdit.AlignLeft
    }

    implicitHeight: tableFlick.implicitHeight
    clip: true

    readonly property var headers: (block && block.headers) || []
    readonly property var rows: (block && block.rows) || []
    readonly property var alignments: (block && block.alignments) || []
    readonly property var colUnits: TableLayout.computeTableCharUnits(headers, rows)
    readonly property int colCount: Math.max(headers.length, colUnits.length, 1)
    readonly property int innerAvailableW: Math.max(120, width)
    readonly property var colWidths: TableLayout.scaleTableColumns(colUnits, innerAvailableW, sf(Theme.fontSm), Theme.uiScale)
    readonly property int totalTableW: TableLayout.sumWidths(colWidths, innerAvailableW)
    readonly property int cellPadH: Math.round(12 * Theme.uiScale)
    readonly property int cellPadV: Math.round(9 * Theme.uiScale)
    readonly property int minRowH: Math.round(34 * Theme.uiScale)

    function colWidthAt(idx) {
        if (idx >= 0 && idx < colWidths.length) return colWidths[idx]
        return Math.round(100 * Theme.uiScale)
    }

    Flickable {
        id: tableFlick
        readonly property bool canScrollH: contentWidth > width + 1
        anchors.fill: parent
        implicitHeight: tableInnerCol.implicitHeight
        contentWidth: Math.max(width, tableInnerCol.width)
        contentHeight: height
        clip: true
        interactive: false
        flickableDirection: Flickable.HorizontalFlick
        boundsBehavior: Flickable.StopAtBounds

        ScrollBar.horizontal: CastorScrollBar {}

        WheelHandler {
            enabled: tableFlick.canScrollH
            target: null
            blocking: false
            acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
            onWheel: function(event) {
                const hasShift = Boolean(event.modifiers & Qt.ShiftModifier)
                const dx = event.pixelDelta.x !== 0 ? event.pixelDelta.x : event.angleDelta.x
                const dy = event.pixelDelta.y !== 0 ? event.pixelDelta.y : event.angleDelta.y
                if (tableFlick.canScrollH && (hasShift || Math.abs(dx) > Math.abs(dy))) {
                    const rawDelta = hasShift && dy !== 0 ? dy : dx
                    const step = (event.pixelDelta.x !== 0 || (hasShift && event.pixelDelta.y !== 0))
                        ? rawDelta
                        : (rawDelta * 0.6)
                    const maxX = Math.max(0, tableFlick.contentWidth - tableFlick.width)
                    tableFlick.contentX = Math.max(0, Math.min(maxX, tableFlick.contentX - step))
                    event.accepted = true
                    return
                }
                event.accepted = false
            }
        }

        Column {
            id: tableInnerCol
            width: tableCard.totalTableW
            spacing: 0

            Item {
                visible: tableCard.headers.length > 0
                width: tableInnerCol.width
                height: headerCellsRow.implicitHeight + (tableCard.rows.length > 0 ? 1 : 0)

                Row {
                    id: headerCellsRow
                    spacing: 0
                    Repeater {
                        model: tableCard.headers
                        delegate: Item {
                            required property var modelData
                            required property int index
                            readonly property int leftPad: index === 0 ? 0 : tableCard.cellPadH
                            width: tableCard.colWidthAt(index)
                            height: Math.max(tableCard.minRowH, hdrCellText.implicitHeight + tableCard.cellPadV * 2)

                            TextEdit {
                                id: hdrCellText
                                readonly property string rawHtml: String(modelData || "")
                                x: parent.leftPad
                                y: tableCard.cellPadV
                                width: Math.max(20, parent.width - parent.leftPad - tableCard.cellPadH)
                                readOnly: true
                                selectByMouse: true
                                activeFocusOnPress: false
                                persistentSelection: true
                                wrapMode: TextEdit.WrapAtWordBoundaryOrAnywhere
                                textFormat: (rawHtml.indexOf("<") >= 0 || rawHtml.indexOf("&") >= 0) ? TextEdit.RichText : TextEdit.PlainText
                                horizontalAlignment: tableCard.textAlignFor(tableCard.alignments, index)
                                text: rawHtml
                                font.family: Theme.uiFont
                                font.pixelSize: tableCard.sf(Theme.fontSm)
                                font.weight: Font.DemiBold
                                color: Theme.textSecondary
                                selectionColor: Theme.accentSelection
                                selectedTextColor: Theme.textPrimary
                                renderType: Text.NativeRendering
                                onLinkActivated: function(link) { tableCard.linkActivated(link) }

                                Loader {
                                    anchors.fill: parent
                                    z: -1
                                    active: tableCard.cellNeedsRichDecor(hdrCellText.rawHtml)
                                    sourceComponent: Component {
                                        MarkdownRichDecor {
                                            targetText: hdrCellText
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

                                TranscriptUnit.messageSeq: tableCard.messageSeq
                                TranscriptUnit.unitId: tableCard.unitId
                                TranscriptUnit.sub: index
                                TranscriptUnit.tableRow: 0
                                TranscriptUnit.tableCol: index
                                TranscriptUnit.role: TranscriptUnit.Text
                                TranscriptUnit.pieceKind: TranscriptUnit.TableCell
                                TranscriptUnit.exportText: tableCard.headerPlainAt(index)
                                TranscriptUnit.textItem: hdrCellText
                                TranscriptUnit.clipContainer: tableFlick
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
                    color: Theme.tableBorder
                }
            }

            Repeater {
                model: tableCard.rows
                delegate: Rectangle {
                    id: bodyRowBox
                    required property var modelData
                    required property int index
                    readonly property bool isLastRow: index === tableCard.rows.length - 1
                    width: tableInnerCol.width
                    height: bodyCellsRow.implicitHeight + (isLastRow ? 0 : 1)
                    color: rowHover.hovered ? Theme.tableRowHoverBg : "transparent"

                    Behavior on color { ColorAnimation { duration: Theme.motionInstantMs } }

                    HoverHandler { id: rowHover }

                    Row {
                        id: bodyCellsRow
                        spacing: 0
                        Repeater {
                            model: bodyRowBox.modelData || []
                            delegate: Item {
                                required property var modelData
                                required property int index
                                readonly property int leftPad: index === 0 ? 0 : tableCard.cellPadH
                                width: tableCard.colWidthAt(index)
                                height: Math.max(tableCard.minRowH, bodyCellText.implicitHeight + tableCard.cellPadV * 2)

                                TextEdit {
                                    id: bodyCellText
                                    readonly property string rawHtml: String(modelData || "")
                                    x: parent.leftPad
                                    y: tableCard.cellPadV
                                    width: Math.max(20, parent.width - parent.leftPad - tableCard.cellPadH)
                                    readOnly: true
                                    selectByMouse: true
                                    activeFocusOnPress: false
                                    persistentSelection: true
                                    wrapMode: TextEdit.WrapAtWordBoundaryOrAnywhere
                                    textFormat: (rawHtml.indexOf("<") >= 0 || rawHtml.indexOf("&") >= 0) ? TextEdit.RichText : TextEdit.PlainText
                                    horizontalAlignment: tableCard.textAlignFor(tableCard.alignments, index)
                                    text: rawHtml
                                    font.family: Theme.uiFont
                                    font.pixelSize: tableCard.sf(Theme.fontSm)
                                    font.weight: Font.Normal
                                    color: Theme.textBody
                                    selectionColor: Theme.accentSelection
                                    selectedTextColor: Theme.textPrimary
                                    renderType: Text.NativeRendering
                                    onLinkActivated: function(link) { tableCard.linkActivated(link) }

                                    Loader {
                                        anchors.fill: parent
                                        z: -1
                                        active: tableCard.cellNeedsRichDecor(bodyCellText.rawHtml)
                                        sourceComponent: Component {
                                            MarkdownRichDecor {
                                                targetText: bodyCellText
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

                                    TranscriptUnit.messageSeq: tableCard.messageSeq
                                    TranscriptUnit.unitId: tableCard.unitId
                                    TranscriptUnit.sub: (bodyRowBox.index + 1) * tableCard.colCount + index
                                    TranscriptUnit.tableRow: bodyRowBox.index + 1
                                    TranscriptUnit.tableCol: index
                                    TranscriptUnit.role: TranscriptUnit.Text
                                    TranscriptUnit.pieceKind: TranscriptUnit.TableCell
                                    TranscriptUnit.exportText: tableCard.bodyPlainAt(bodyRowBox.index, index)
                                    TranscriptUnit.textItem: bodyCellText
                                    TranscriptUnit.clipContainer: tableFlick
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

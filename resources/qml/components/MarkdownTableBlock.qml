import QtQuick
import QtQuick.Controls
import Castor 1.0
import "../ui"
import "MarkdownTableLayout.js" as TableLayout

// Borderless-sides GFM table with precomputed column widths and overlay horizontal scroll.
Rectangle {
    id: tableCard
    objectName: "markdown_table_card"

    property var block: null
    property real categoryScale: 1.0
    signal linkActivated(string url)

    function sf(px) {
        return Math.max(9, Math.round(px * categoryScale))
    }

    function textAlignFor(alignmentsList, colIdx) {
        if (!alignmentsList || colIdx < 0 || colIdx >= alignmentsList.length) return Text.AlignLeft
        const a = String(alignmentsList[colIdx] || "left")
        if (a === "center") return Text.AlignHCenter
        if (a === "right") return Text.AlignRight
        return Text.AlignLeft
    }

    implicitHeight: tableFlick.implicitHeight + 2
    radius: 0
    color: "transparent"
    clip: true

    readonly property var headers: (block && block.headers) || []
    readonly property var rows: (block && block.rows) || []
    readonly property var alignments: (block && block.alignments) || []
    readonly property var colUnits: TableLayout.computeTableCharUnits(headers, rows)
    readonly property int innerAvailableW: Math.max(120, width)
    readonly property var colWidths: TableLayout.scaleTableColumns(colUnits, innerAvailableW, sf(Theme.fontSm), Theme.uiScale)
    readonly property int totalTableW: TableLayout.sumWidths(colWidths, innerAvailableW)
    readonly property int cellPadH: Math.round(10 * Theme.uiScale)
    readonly property int cellPadV: Math.round(8 * Theme.uiScale)
    readonly property int minRowH: Math.round(32 * Theme.uiScale)

    function colWidthAt(idx) {
        if (idx >= 0 && idx < colWidths.length) return colWidths[idx]
        return Math.round(100 * Theme.uiScale)
    }

    CastorDivider {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
    }

    Flickable {
        id: tableFlick
        anchors.fill: parent
        anchors.topMargin: 1
        anchors.bottomMargin: 1
        implicitHeight: tableInnerCol.implicitHeight
        contentWidth: Math.max(width, tableInnerCol.width)
        contentHeight: height
        clip: true
        flickableDirection: Flickable.HorizontalFlick
        boundsBehavior: Flickable.StopAtBounds

        ScrollBar.horizontal: CastorScrollBar {}

        Column {
            id: tableInnerCol
            width: tableCard.totalTableW
            spacing: 0

            Rectangle {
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
                            required property var modelData
                            required property int index
                            width: tableCard.colWidthAt(index)
                            height: Math.max(tableCard.minRowH, hdrCellText.implicitHeight + tableCard.cellPadV * 2)

                            Text {
                                id: hdrCellText
                                readonly property string rawHtml: String(modelData || "")
                                x: tableCard.cellPadH
                                y: tableCard.cellPadV
                                width: Math.max(20, parent.width - tableCard.cellPadH * 2)
                                wrapMode: Text.Wrap
                                textFormat: (rawHtml.indexOf("<") >= 0 || rawHtml.indexOf("&") >= 0) ? Text.RichText : Text.PlainText
                                horizontalAlignment: tableCard.textAlignFor(tableCard.alignments, index)
                                text: rawHtml
                                font.family: Theme.uiFont
                                font.pixelSize: tableCard.sf(Theme.fontSm)
                                font.weight: Font.DemiBold
                                color: Theme.textPrimary
                                renderType: Text.NativeRendering
                                onLinkActivated: function(link) { tableCard.linkActivated(link) }
                            }
                        }
                    }
                }

                CastorDivider {
                    visible: tableCard.rows.length > 0
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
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
                    color: (index % 2 === 0) ? Theme.tableRowBg : Theme.tableRowAltBg

                    Row {
                        id: bodyCellsRow
                        spacing: 0
                        Repeater {
                            model: bodyRowBox.modelData || []
                            delegate: Item {
                                required property var modelData
                                required property int index
                                width: tableCard.colWidthAt(index)
                                height: Math.max(tableCard.minRowH, bodyCellText.implicitHeight + tableCard.cellPadV * 2)

                                Text {
                                    id: bodyCellText
                                    readonly property string rawHtml: String(modelData || "")
                                    x: tableCard.cellPadH
                                    y: tableCard.cellPadV
                                    width: Math.max(20, parent.width - tableCard.cellPadH * 2)
                                    wrapMode: Text.Wrap
                                    textFormat: (rawHtml.indexOf("<") >= 0 || rawHtml.indexOf("&") >= 0) ? Text.RichText : Text.PlainText
                                    horizontalAlignment: tableCard.textAlignFor(tableCard.alignments, index)
                                    text: rawHtml
                                    font.family: Theme.uiFont
                                    font.pixelSize: tableCard.sf(Theme.fontSm)
                                    font.weight: Font.Normal
                                    color: Theme.textPrimary
                                    renderType: Text.NativeRendering
                                    onLinkActivated: function(link) { tableCard.linkActivated(link) }
                                }
                            }
                        }
                    }

                    CastorDivider {
                        visible: !bodyRowBox.isLastRow
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.bottom: parent.bottom
                        soft: true
                    }
                }
            }
        }
    }

    CastorDivider {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
    }
}

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Castor 1.0
import "../ui"

// Seamless unified diff card with +N/-N counts, Copy button, and O(1) width estimation.
Rectangle {
    id: diffCard
    objectName: "markdown_diff_card"

    property var block: null
    property real messageSeq: 0
    property int unitId: 1000
    property real categoryScale: 1.0
    property bool copied: false

    function sf(px) {
        return Math.max(9, Math.round(px * categoryScale))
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

    implicitHeight: diffCol.implicitHeight
    radius: Theme.radiusCard
    color: Theme.codeCardBg
    border.width: 1
    border.color: Theme.border
    clip: true

    readonly property var diffLines: (block && block.diffLines) || []
    readonly property int addedCount: (block && block.addedCount) ? block.addedCount : 0
    readonly property int removedCount: (block && block.removedCount) ? block.removedCount : 0
    readonly property real maxDiffUnits: computeMaxDiffUnits(diffLines)
    readonly property font diffFont: layoutStore.codeEditorFont(diffCard.sf(Theme.fontCode))
    readonly property int padH: Math.round(12 * Theme.uiScale)

    FontMetrics {
        id: diffFontMetrics
        font: diffCard.diffFont
    }

    Timer {
        id: resetTimer
        interval: 1400
        onTriggered: diffCard.copied = false
    }

    ColumnLayout {
        id: diffCol
        width: parent.width
        spacing: 0

        // Tinted metadata header strip aligned with MarkdownCodeBlock
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: Math.round(30 * Theme.uiScale)
            color: Theme.codeHeaderBg

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: diffCard.padH
                anchors.rightMargin: Math.round(6 * Theme.uiScale)
                spacing: Math.round(8 * Theme.uiScale)

                Text {
                    text: (diffCard.block && diffCard.block.language) || "diff"
                    font.family: Theme.monoFont
                    font.pixelSize: diffCard.sf(Theme.fontXs)
                    font.weight: Font.Medium
                    color: Theme.textSecondary
                    renderType: Text.NativeRendering
                }

                Text {
                    visible: diffCard.addedCount > 0
                    text: "+" + diffCard.addedCount
                    font.family: Theme.monoFont
                    font.pixelSize: diffCard.sf(Theme.fontXs)
                    font.weight: Font.Medium
                    color: Theme.diffAddFg
                    renderType: Text.NativeRendering
                }

                Text {
                    visible: diffCard.removedCount > 0
                    text: "-" + diffCard.removedCount
                    font.family: Theme.monoFont
                    font.pixelSize: diffCard.sf(Theme.fontXs)
                    font.weight: Font.Medium
                    color: Theme.diffDelFg
                    renderType: Text.NativeRendering
                }

                Item { Layout.fillWidth: true }

                CastorIconButton {
                    objectName: "btn_copy_diff"
                    accessibleName: "Copy Diff"
                    tooltipText: diffCard.copied ? "已复制" : "复制差异"
                    iconName: diffCard.copied ? "check" : "copy"
                    iconSize: Math.round(12 * Theme.uiScale)
                    implicitWidth: Math.round(22 * Theme.uiScale)
                    implicitHeight: Math.round(22 * Theme.uiScale)
                    onClicked: {
                        agentBridge.copyToClipboard((diffCard.block && diffCard.block.rawCode) || "")
                        diffCard.copied = true
                        resetTimer.restart()
                    }
                }
            }

            CastorDivider {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                soft: true
            }
        }

        Flickable {
            id: diffFlick
            readonly property bool canScrollH: contentWidth > width + 1
            Layout.fillWidth: true
            Layout.preferredHeight: diffLinesCol.implicitHeight + Math.round(10 * Theme.uiScale)
            contentWidth: Math.max(width, diffLinesCol.width)
            contentHeight: height
            clip: true
            interactive: false
            flickableDirection: Flickable.HorizontalFlick
            boundsBehavior: Flickable.StopAtBounds

            ScrollBar.horizontal: CastorScrollBar {}

            WheelHandler {
                enabled: diffFlick.canScrollH
                target: null
                blocking: false
                acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
                onWheel: function(event) {
                    const hasShift = Boolean(event.modifiers & Qt.ShiftModifier)
                    const dx = event.pixelDelta.x !== 0 ? event.pixelDelta.x : event.angleDelta.x
                    const dy = event.pixelDelta.y !== 0 ? event.pixelDelta.y : event.angleDelta.y
                    if (diffFlick.canScrollH && (hasShift || Math.abs(dx) > Math.abs(dy))) {
                        const rawDelta = hasShift && dy !== 0 ? dy : dx
                        const step = (event.pixelDelta.x !== 0 || (hasShift && event.pixelDelta.y !== 0))
                            ? rawDelta
                            : (rawDelta * 0.6)
                        const maxX = Math.max(0, diffFlick.contentWidth - diffFlick.width)
                        diffFlick.contentX = Math.max(0, Math.min(maxX, diffFlick.contentX - step))
                        event.accepted = true
                        return
                    }
                    event.accepted = false
                }
            }

            Column {
                id: diffLinesCol
                y: Math.round(4 * Theme.uiScale)
                readonly property real estimatedW: Math.ceil(diffCard.maxDiffUnits * Math.max(6, diffFontMetrics.advanceWidth("0"))) + Math.round(28 * Theme.uiScale)
                width: Math.max(diffFlick.width, estimatedW)
                spacing: 0

                Repeater {
                    model: diffCard.diffLines
                    delegate: Rectangle {
                        id: diffRow
                        required property var modelData
                        required property int index
                        readonly property string rowType: (modelData && modelData.type) ? String(modelData.type) : "ctx"

                        width: diffLinesCol.width
                        height: Math.max(Math.round(20 * Theme.uiScale), diffLineText.implicitHeight + Math.round(4 * Theme.uiScale))
                        color: {
                            if (rowType === "add") return Theme.diffAddBg
                            if (rowType === "del") return Theme.diffDelBg
                            if (rowType === "hunk") return Theme.diffHunkBg
                            return "transparent"
                        }

                        TextEdit {
                            id: diffLineText
                            x: diffCard.padH
                            anchors.verticalCenter: parent.verticalCenter
                            readOnly: true
                            selectByMouse: true
                            activeFocusOnPress: false
                            persistentSelection: true
                            wrapMode: TextEdit.NoWrap
                            textFormat: TextEdit.PlainText
                            text: (diffRow.modelData && diffRow.modelData.text !== undefined) ? String(diffRow.modelData.text) : ""
                            font: diffCard.diffFont
                            color: {
                                if (diffRow.rowType === "add") return Theme.diffAddFg
                                if (diffRow.rowType === "del") return Theme.diffDelFg
                                if (diffRow.rowType === "hunk") return Theme.diffHunkFg
                                return Theme.codeText
                            }
                            selectionColor: Theme.accentSelection
                            selectedTextColor: Theme.textPrimary
                            renderType: Text.NativeRendering

                            TranscriptUnit.messageSeq: diffCard.messageSeq
                            TranscriptUnit.unitId: diffCard.unitId
                            TranscriptUnit.sub: diffRow.index
                            TranscriptUnit.role: TranscriptUnit.Text
                            TranscriptUnit.pieceKind: TranscriptUnit.Diff
                            TranscriptUnit.exportText: (diffRow.modelData && diffRow.modelData.text !== undefined) ? String(diffRow.modelData.text) : ""
                            TranscriptUnit.codeLanguage: (diffCard.block && diffCard.block.language) || "diff"
                            TranscriptUnit.textItem: diffLineText
                            TranscriptUnit.clipContainer: diffFlick
                        }
                    }
                }
            }
        }
    }
}

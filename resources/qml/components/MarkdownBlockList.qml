import QtQuick
import QtQuick.Layouts
import Castor 1.0

// Non-virtualized Markdown block list that coalesces consecutive prose blocks
// (headings, paragraphs, lists, plain blockquotes, rules) into single rich-text
// runs so users can drag-select smoothly across paragraph boundaries.
ColumnLayout {
    id: root
    property var blocks: []
    property bool compact: false
    readonly property real categoryScale: compact ? Theme.chatScale : Theme.markdownScale
    readonly property var displayBlocks: mergeProseRuns(
        root.blocks || [],
        root.compact,
        Theme.uiScale,
        root.categoryScale,
        Theme.skin,
        Theme.borderSoft,
        Theme.borderStrong,
        Theme.textSecondary
    )

    spacing: Math.round((compact ? 6 : 12) * Theme.uiScale)

    function colorToCss(c) {
        const r = Math.round(Math.max(0, Math.min(1, c.r)) * 255)
        const g = Math.round(Math.max(0, Math.min(1, c.g)) * 255)
        const b = Math.round(Math.max(0, Math.min(1, c.b)) * 255)
        if (c.a >= 0.999) {
            const hex = function(n) { return (n < 16 ? "0" : "") + n.toString(16) }
            return "#" + hex(r) + hex(g) + hex(b)
        }
        return "rgba(" + r + "," + g + "," + b + "," + c.a.toFixed(2) + ")"
    }

    function sf(px, scale) {
        return Math.max(9, Math.round(px * scale))
    }

    function isProseBlock(blk) {
        if (!blk || !blk.kind) return false
        const k = String(blk.kind)
        if (k === "heading" || k === "paragraph" || k === "list" || k === "rule") return true
        if (k === "quote") {
            const calloutType = blk.calloutType ? String(blk.calloutType) : ""
            return calloutType.length === 0
        }
        return false
    }

    function stripOuterDiv(html) {
        const m = String(html || "").match(/^<div[^>]*>([\s\S]*)<\/div>$/)
        return m ? m[1] : String(html || "")
    }

    function headingToHtml(blk, isFirst, compact, uiScale, catScale) {
        const lvl = (blk.level >= 1 && blk.level <= 4) ? blk.level : 2
        let topGap = 0
        if (!isFirst) {
            if (lvl === 1) topGap = Math.round((compact ? 14 : 18) * uiScale)
            else if (lvl === 2) topGap = Math.round((compact ? 12 : 16) * uiScale)
            else if (lvl === 3) topGap = Math.round((compact ? 10 : 12) * uiScale)
            else topGap = Math.round((compact ? 6 : 8) * uiScale)
        }
        const botGap = Math.round((compact ? 2 : 4) * uiScale)
        let rawPx = Theme.fontH4
        if (compact) {
            if (lvl === 1) rawPx = Theme.chatFontH1
            else if (lvl === 2) rawPx = Theme.chatFontH2
            else if (lvl === 3) rawPx = Theme.chatFontH3
            else rawPx = Theme.chatFontH4
        } else {
            if (lvl === 1) rawPx = Theme.fontH1
            else if (lvl === 2) rawPx = Theme.fontH2
            else if (lvl === 3) rawPx = Theme.fontH3
            else rawPx = Theme.fontH4
        }
        const px = sf(rawPx, catScale)
        const weight = lvl <= 3 ? 700 : 600
        const html = String(blk.html || "")
        const extra = "margin:" + topGap + "px 0 " + botGap + "px 0;font-size:" + px + "px;font-weight:" + weight + ";"
        if (html.indexOf("margin:0;") >= 0) {
            return html.replace("margin:0;", extra)
        }
        return "<p style=\"" + extra + "line-height:135%;\">" + html + "</p>"
    }

    function blockToProseHtml(blk, isFirst, compact, uiScale, catScale, borderSoftCss, borderStrongCss, quoteColorCss) {
        const k = String(blk.kind)
        const blockGap = Math.round((compact ? 6 : 10) * uiScale)
        if (k === "heading") {
            return headingToHtml(blk, isFirst, compact, uiScale, catScale)
        }
        if (k === "paragraph") {
            const html = String(blk.html || "")
            if (!isFirst && html.indexOf("margin:0;") >= 0) {
                return html.replace("margin:0;", "margin:" + blockGap + "px 0 0 0;")
            }
            return html
        }
        if (k === "list") {
            let inner = stripOuterDiv(blk.html || "")
            if (!isFirst) {
                if (inner.indexOf("margin:0px 0 0 ") >= 0) {
                    inner = inner.replace("margin:0px 0 0 ", "margin:" + blockGap + "px 0 0 ")
                } else if (inner.indexOf("margin:0;") >= 0) {
                    inner = inner.replace("margin:0;", "margin:" + blockGap + "px 0 0 0;")
                }
            }
            return inner
        }
        if (k === "quote") {
            const inner = stripOuterDiv(blk.html || "")
            const topGap = isFirst ? 0 : blockGap
            const botGap = Math.round(2 * uiScale)
            const gapW = Math.round(12 * uiScale)
            return "<table width=\"100%\" cellspacing=\"0\" cellpadding=\"0\" style=\"margin-top:" + topGap
                + "px;margin-bottom:" + botGap + "px;\"><tr><td width=\"2\" bgcolor=\"" + borderStrongCss
                + "\"></td><td width=\"" + gapW + "\"></td><td style=\"color:" + quoteColorCss + ";\">"
                + inner + "</td></tr></table>"
        }
        if (k === "rule") {
            const vGap = Math.round((compact ? 7 : 9) * uiScale)
            return "<table width=\"100%\" cellspacing=\"0\" cellpadding=\"0\" style=\"margin-top:" + vGap
                + "px;margin-bottom:" + vGap + "px;\"><tr><td height=\"1\" bgcolor=\"" + borderSoftCss
                + "\" style=\"font-size:1px;line-height:1px;\"></td></tr></table>"
        }
        return ""
    }

    function mergeProseRuns(rawBlocks, compact, uiScale, catScale, _skin, borderSoftCol, borderStrongCol, quoteCol) {
        if (!rawBlocks || rawBlocks.length === 0) return []
        const out = []
        let proseBuf = []
        const borderSoftCss = colorToCss(borderSoftCol)
        const borderStrongCss = colorToCss(borderStrongCol)
        const quoteColorCss = colorToCss(quoteCol)

        function flushProse() {
            if (proseBuf.length === 0) return
            if (proseBuf.length === 1) {
                out.push(proseBuf[0])
            } else {
                let html = ""
                for (let j = 0; j < proseBuf.length; ++j) {
                    html += blockToProseHtml(proseBuf[j], j === 0, compact, uiScale, catScale, borderSoftCss, borderStrongCss, quoteColorCss)
                }
                out.push({ kind: "prose", html: html })
            }
            proseBuf = []
        }

        for (let i = 0; i < rawBlocks.length; ++i) {
            const blk = rawBlocks[i]
            if (isProseBlock(blk)) {
                proseBuf.push(blk)
            } else {
                flushProse()
                if (blk) out.push(blk)
            }
        }
        flushProse()
        return out
    }

    Repeater {
        model: root.displayBlocks
        delegate: MarkdownBlockView {
            required property var modelData
            required property int index
            block: modelData
            blockIndex: index
            compact: root.compact
            Layout.fillWidth: true
            Layout.preferredHeight: implicitHeight
        }
    }
}

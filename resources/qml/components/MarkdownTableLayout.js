// Pure table column-width estimation and scaling helpers for MarkdownTableBlock.
.pragma library

function estimateCellChars(html) {
    if (!html) return 0;
    var plain = String(html)
        .replace(/<[^>]+>/g, "")
        .replace(/&nbsp;/g, " ")
        .replace(/&amp;/g, "&")
        .replace(/&lt;/g, "<")
        .replace(/&gt;/g, ">")
        .replace(/&quot;/g, "\"")
        .trim();
    var units = 0;
    for (var i = 0; i < plain.length; ++i) {
        units += plain.charCodeAt(i) > 127 ? 1.85 : 1.0;
    }
    return units;
}

function computeTableCharUnits(headersList, rowsList) {
    var colCount = headersList ? headersList.length : 0;
    if (rowsList) {
        for (var r = 0; r < rowsList.length; ++r) {
            var row = rowsList[r];
            if (row && row.length > colCount) colCount = row.length;
        }
    }
    if (colCount <= 0) return [];

    var units = [];
    for (var c = 0; c < colCount; ++c) {
        var maxUnits = 4;
        if (headersList && c < headersList.length) {
            maxUnits = Math.max(maxUnits, estimateCellChars(headersList[c]));
        }
        if (rowsList) {
            for (var ri = 0; ri < rowsList.length; ++ri) {
                var rdata = rowsList[ri];
                if (rdata && c < rdata.length) {
                    maxUnits = Math.max(maxUnits, estimateCellChars(rdata[c]));
                }
            }
        }
        units.push(maxUnits);
    }
    return units;
}

function scaleTableColumns(units, availableW, fontSmPx, uiScale) {
    var colCount = units ? units.length : 0;
    if (colCount <= 0) return [];

    var charPx = fontSmPx * 0.62;
    var cellPad = Math.round(24 * uiScale);
    var minColW = Math.round(76 * uiScale);
    var maxColW = Math.round(320 * uiScale);
    var desired = [];
    var total = 0;

    for (var c = 0; c < colCount; ++c) {
        var w = Math.max(minColW, Math.min(maxColW, Math.round(units[c] * charPx + cellPad)));
        desired.push(w);
        total += w;
    }

    var safeAvail = Math.max(120, Math.round(availableW));
    if (total <= 0) return desired;

    if (total <= safeAvail || (colCount * minColW <= safeAvail && total <= safeAvail * 1.25)) {
        var scale = safeAvail / total;
        var out = [];
        var sum = 0;
        for (var i = 0; i < colCount; ++i) {
            var cw = (i === colCount - 1)
                ? Math.max(minColW, safeAvail - sum)
                : Math.max(minColW, Math.round(desired[i] * scale));
            out.push(cw);
            sum += cw;
        }
        return out;
    }
    return desired;
}

function sumWidths(colWidths, minTotal) {
    var sum = 0;
    if (colWidths) {
        for (var i = 0; i < colWidths.length; ++i) sum += colWidths[i];
    }
    return Math.max(minTotal, sum);
}

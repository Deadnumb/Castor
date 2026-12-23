#include "core/text/markdown_display_units.h"
#include "core/text/markdown_renderer.h"

#include <QRegularExpression>
#include <QString>
#include <QStringList>
#include <QVariantMap>

namespace castor::text {

namespace {

bool isProseBlock(const QVariantMap &blk)
{
    const QString kind = blk.value(QStringLiteral("kind")).toString();
    if (kind == QLatin1String("heading")
        || kind == QLatin1String("paragraph")
        || kind == QLatin1String("list")
        || kind == QLatin1String("rule")) {
        return true;
    }
    if (kind == QLatin1String("quote")) {
        return blk.value(QStringLiteral("calloutType")).toString().isEmpty();
    }
    return false;
}

QString stripOuterDiv(const QString &html)
{
    static const QRegularExpression kOuterDivRe(QStringLiteral("^<div[^>]*>([\\s\\S]*)</div>$"));
    const QRegularExpressionMatch m = kOuterDivRe.match(html);
    return m.hasMatch() ? m.captured(1) : html;
}

QString headingFontKeyword(int level, bool compact)
{
    // Qt QTextHtmlParser ignores percentage font-size; CSS size keywords scale
    // responsively with the surrounding TextEdit pixelSize (x-large ~1.44x, large ~1.20x).
    if (compact) {
        switch (level) {
        case 1: return QStringLiteral("x-large");
        case 2: return QStringLiteral("large");
        case 3: return QStringLiteral("medium");
        default: return QStringLiteral("small");
        }
    }
    switch (level) {
    case 1: return QStringLiteral("x-large");
    case 2: return QStringLiteral("large");
    case 3: return QStringLiteral("medium");
    default: return QStringLiteral("small");
    }
}

QString headingToProseHtml(const QVariantMap &blk, bool isFirst, bool compact)
{
    const int rawLevel = blk.value(QStringLiteral("level")).toInt();
    const int lvl = (rawLevel >= 1 && rawLevel <= 4) ? rawLevel : 2;
    int topGap = 0;
    if (!isFirst) {
        if (lvl == 1) topGap = compact ? 20 : 26;
        else if (lvl == 2) topGap = compact ? 18 : 22;
        else if (lvl == 3) topGap = compact ? 14 : 18;
        else topGap = compact ? 10 : 14;
    }
    const int botGap = compact ? (lvl <= 2 ? 6 : 4) : (lvl <= 2 ? 8 : 5);
    const int weight = 700;
    const QString sz = headingFontKeyword(lvl, compact);
    const QString html = blk.value(QStringLiteral("html")).toString();
    const QString extra = QStringLiteral("margin:%1px 0 %2px 0;font-size:%3;font-weight:%4;")
                              .arg(topGap)
                              .arg(botGap)
                              .arg(sz)
                              .arg(weight);
    const QString marginZero = QStringLiteral("margin:0;");
    const qsizetype pos = html.indexOf(marginZero);
    if (pos >= 0) {
        QString out = html;
        out.replace(pos, marginZero.size(), extra);
        return out;
    }
    return QStringLiteral("<p style=\"%1line-height:135%;\">%2</p>").arg(extra, html);
}

QString blockToProseHtml(const QVariantMap &blk,
                         bool isFirst,
                         bool compact,
                         const QString &borderSoftCss,
                         const QString &borderStrongCss,
                         const QString &quoteColorCss)
{
    const QString kind = blk.value(QStringLiteral("kind")).toString();
    const int blockGap = compact ? 10 : 12;

    if (kind == QLatin1String("heading")) {
        return headingToProseHtml(blk, isFirst, compact);
    }
    if (kind == QLatin1String("paragraph")) {
        QString html = blk.value(QStringLiteral("html")).toString();
        if (!isFirst) {
            const QString marginZero = QStringLiteral("margin:0;");
            const qsizetype pos = html.indexOf(marginZero);
            if (pos >= 0) {
                html.replace(pos, marginZero.size(), QStringLiteral("margin:%1px 0 0 0;").arg(blockGap));
            }
        }
        return html;
    }
    if (kind == QLatin1String("list")) {
        QString inner = stripOuterDiv(blk.value(QStringLiteral("html")).toString());
        if (!isFirst) {
            const QString zeroPx = QStringLiteral("margin:0px 0 0 ");
            const qsizetype posPx = inner.indexOf(zeroPx);
            if (posPx >= 0) {
                inner.replace(posPx, zeroPx.size(), QStringLiteral("margin:%1px 0 0 ").arg(blockGap));
            } else {
                const QString marginZero = QStringLiteral("margin:0;");
                const qsizetype posZero = inner.indexOf(marginZero);
                if (posZero >= 0) {
                    inner.replace(posZero, marginZero.size(), QStringLiteral("margin:%1px 0 0 0;").arg(blockGap));
                }
            }
        }
        return inner;
    }
    if (kind == QLatin1String("quote")) {
        const QString inner = stripOuterDiv(blk.value(QStringLiteral("html")).toString());
        const int topGap = isFirst ? 0 : blockGap;
        return QStringLiteral(
                   "<table width=\"100%\" cellspacing=\"0\" cellpadding=\"0\" "
                   "style=\"margin-top:%1px;margin-bottom:2px;\">"
                   "<tr><td width=\"2\" bgcolor=\"%2\"></td><td width=\"12\"></td>"
                   "<td style=\"color:%3;\">%4</td></tr></table>")
            .arg(topGap)
            .arg(borderStrongCss, quoteColorCss, inner);
    }
    if (kind == QLatin1String("rule")) {
        const int vGap = compact ? 12 : 16;
        return QStringLiteral(
                   "<table width=\"100%\" cellspacing=\"0\" cellpadding=\"0\" "
                   "style=\"margin-top:%1px;margin-bottom:%1px;\">"
                   "<tr><td height=\"1\" bgcolor=\"%2\" "
                   "style=\"font-size:1px;line-height:1px;\"></td></tr></table>")
            .arg(vGap)
            .arg(borderSoftCss);
    }
    return {};
}

QString plainTextForBlock(const QVariantMap &blk)
{
    const QString kind = blk.value(QStringLiteral("kind")).toString();
    if (kind == QLatin1String("rule")) {
        return QStringLiteral("---");
    }
    const QString explicitPlain = blk.value(QStringLiteral("plainText")).toString();
    if (!explicitPlain.isEmpty()) {
        return explicitPlain;
    }
    return blk.value(QStringLiteral("rawCode")).toString();
}

} // namespace

QVariantList buildMarkdownDisplayUnits(const QVariantList &rawBlocks,
                                       bool compact,
                                       bool dark,
                                       int baseUnitId)
{
    if (rawBlocks.isEmpty()) {
        return {};
    }

    const QString borderSoftCss = dark ? QStringLiteral("rgba(255,255,255,0.075)") : QStringLiteral("#E4E2E4");
    const QString borderStrongCss = dark ? QStringLiteral("#474648") : QStringLiteral("#C8C6C7");
    const QString quoteColorCss = dark ? QStringLiteral("#A8A6A8") : QStringLiteral("#58575A");

    QVariantList out;
    out.reserve(rawBlocks.size());

    struct BufferedBlock {
        QVariantMap map;
        int sourceIndex = 0;
    };
    QList<BufferedBlock> proseBuf;

    const auto flushProse = [&]() {
        if (proseBuf.isEmpty()) {
            return;
        }
        const int unitId = baseUnitId + proseBuf.first().sourceIndex;
        if (proseBuf.size() == 1) {
            QVariantMap single = proseBuf.first().map;
            single.insert(QStringLiteral("unitId"), unitId);
            if (single.value(QStringLiteral("kind")).toString() == QLatin1String("rule")
                && !single.contains(QStringLiteral("plainText"))) {
                single.insert(QStringLiteral("plainText"), QStringLiteral("---"));
            }
            out.append(single);
        } else {
            QString html;
            QStringList plainParts;
            plainParts.reserve(proseBuf.size());
            for (qsizetype j = 0; j < proseBuf.size(); ++j) {
                html += blockToProseHtml(proseBuf[j].map, j == 0, compact,
                                         borderSoftCss, borderStrongCss, quoteColorCss);
                const QString part = plainTextForBlock(proseBuf[j].map);
                if (!part.isEmpty()) {
                    plainParts.append(part);
                }
            }
            out.append(QVariantMap{
                {QStringLiteral("kind"), QStringLiteral("prose")},
                {QStringLiteral("html"), html},
                {QStringLiteral("plainText"), plainParts.join(QStringLiteral("\n\n"))},
                {QStringLiteral("unitId"), unitId},
            });
        }
        proseBuf.clear();
    };

    for (qsizetype i = 0; i < rawBlocks.size(); ++i) {
        const QVariantMap blk = rawBlocks[i].toMap();
        if (blk.isEmpty()) {
            continue;
        }
        if (isProseBlock(blk)) {
            proseBuf.append(BufferedBlock{blk, static_cast<int>(i)});
        } else {
            flushProse();
            QVariantMap unit = blk;
            unit.insert(QStringLiteral("unitId"), baseUnitId + static_cast<int>(i));
            out.append(unit);
        }
    }
    flushProse();
    return out;
}

} // namespace castor::text

QVariantList MarkdownRenderer::buildDisplayUnits(const QVariantList &rawBlocks,
                                                 bool compact,
                                                 bool dark,
                                                 int baseUnitId)
{
    return castor::text::buildMarkdownDisplayUnits(rawBlocks, compact, dark, baseUnitId);
}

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

QString headingFontPercent(int level, bool compact)
{
    if (compact) {
        switch (level) {
        case 1: return QStringLiteral("130%");
        case 2: return QStringLiteral("115%");
        case 3: return QStringLiteral("107%");
        default: return QStringLiteral("100%");
        }
    }
    switch (level) {
    case 1: return QStringLiteral("150%");
    case 2: return QStringLiteral("122%");
    case 3: return QStringLiteral("108%");
    default: return QStringLiteral("100%");
    }
}

QString headingToProseHtml(const QVariantMap &blk, bool isFirst, bool compact)
{
    const int rawLevel = blk.value(QStringLiteral("level")).toInt();
    const int lvl = (rawLevel >= 1 && rawLevel <= 4) ? rawLevel : 2;
    int topGap = 0;
    if (!isFirst) {
        if (lvl == 1) topGap = compact ? 14 : 18;
        else if (lvl == 2) topGap = compact ? 12 : 16;
        else if (lvl == 3) topGap = compact ? 10 : 12;
        else topGap = compact ? 6 : 8;
    }
    const int botGap = compact ? 2 : 4;
    const int weight = (lvl <= 3) ? 700 : 600;
    const QString pct = headingFontPercent(lvl, compact);
    const QString html = blk.value(QStringLiteral("html")).toString();
    const QString extra = QStringLiteral("margin:%1px 0 %2px 0;font-size:%3;font-weight:%4;")
                              .arg(topGap)
                              .arg(botGap)
                              .arg(pct)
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
    const int blockGap = compact ? 6 : 10;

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
        const int vGap = compact ? 7 : 9;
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

    const QString borderSoftCss = dark ? QStringLiteral("rgba(255,255,255,0.08)") : QStringLiteral("#EBEBEB");
    const QString borderStrongCss = dark ? QStringLiteral("#3F3F46") : QStringLiteral("#D4D4D8");
    const QString quoteColorCss = dark ? QStringLiteral("#A4A4A4") : QStringLiteral("#525252");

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

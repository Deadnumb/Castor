#include "core/text/markdown_display_units.h"
#include "core/text/markdown_renderer.h"
#include "core/text/markdown_style.h"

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

QString headingToProseHtml(const QVariantMap &blk,
                           bool isFirst,
                           bool compact,
                           const MarkdownRenderStyle &style)
{
    const int rawLevel = blk.value(QStringLiteral("level")).toInt();
    const int idx = ((rawLevel >= 1 && rawLevel <= 4) ? rawLevel : 2) - 1;
    const auto &t = style.typography;
    const int topGap = isFirst ? 0 : (compact ? t.headingTopGapChatPx[idx] : t.headingTopGapDocPx[idx]);
    const int botGap = compact ? t.headingBottomGapChatPx[idx] : t.headingBottomGapDocPx[idx];
    const QString sz = QString::fromStdString(t.headingScale[idx]);
    const QString html = blk.value(QStringLiteral("html")).toString();
    const QString extra = QStringLiteral("margin:%1px 0 %2px 0;font-size:%3;font-weight:%4;")
                              .arg(topGap)
                              .arg(botGap)
                              .arg(sz)
                              .arg(t.headingWeight);
    const QString marginZero = QStringLiteral("margin:0;");
    const qsizetype pos = html.indexOf(marginZero);
    if (pos >= 0) {
        QString out = html;
        out.replace(pos, marginZero.size(), extra);
        return out;
    }
    return QStringLiteral("<p style=\"%1line-height:%2%;\">%3</p>")
        .arg(extra)
        .arg(t.headingLineHeightPercent)
        .arg(html);
}

QString blockToProseHtml(const QVariantMap &blk,
                         bool isFirst,
                         bool compact,
                         const MarkdownRenderStyle &style)
{
    const QString kind = blk.value(QStringLiteral("kind")).toString();
    const auto &t = style.typography;
    const int blockGap = compact ? t.paragraphGapChatPx : t.paragraphGapDocPx;

    if (kind == QLatin1String("heading")) {
        return headingToProseHtml(blk, isFirst, compact, style);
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
                   "style=\"margin-top:%1px;margin-bottom:%2px;\">"
                   "<tr><td width=\"2\" bgcolor=\"%3\"></td><td width=\"%4\"></td>"
                   "<td style=\"color:%5;\">%6</td></tr></table>")
            .arg(topGap)
            .arg(t.headingBottomGapChatPx[3])
            .arg(style.borderStrong)
            .arg(t.quoteNestedIndentPx)
            .arg(style.quote, inner);
    }
    if (kind == QLatin1String("rule")) {
        const int vGap = compact ? t.ruleVerticalGapChatPx : t.ruleVerticalGapDocPx;
        return QStringLiteral(
                   "<table width=\"100%\" cellspacing=\"0\" cellpadding=\"0\" "
                   "style=\"margin-top:%1px;margin-bottom:%1px;\">"
                   "<tr><td height=\"1\" bgcolor=\"%2\"></td></tr></table>")
            .arg(vGap)
            .arg(style.borderSoft);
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

    const MarkdownRenderStyle style = MarkdownStyleRegistry::activeStyle(dark);

    QVariantList out;
    out.reserve(rawBlocks.size());

    struct BufferedBlock {
        QVariantMap map;
        int sourceIndex = 0;
    };
    QList<BufferedBlock> proseBuf;
    qsizetype proseChars = 0;
    constexpr qsizetype kMaxProseUnitChars = 1600;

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
                html += blockToProseHtml(proseBuf[j].map, j == 0, compact, style);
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
        proseChars = 0;
    };

    for (qsizetype i = 0; i < rawBlocks.size(); ++i) {
        const QVariantMap blk = rawBlocks[i].toMap();
        if (blk.isEmpty()) {
            continue;
        }
        if (isProseBlock(blk)) {
            const qsizetype blkChars = plainTextForBlock(blk).size();
            if (!proseBuf.isEmpty() && proseChars + blkChars > kMaxProseUnitChars) {
                flushProse();
            }
            proseBuf.append(BufferedBlock{blk, static_cast<int>(i)});
            proseChars += blkChars;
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

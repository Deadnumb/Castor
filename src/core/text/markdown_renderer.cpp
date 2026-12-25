#include "markdown_renderer.h"
#include "markdown_helpers.h"
#include "markdown_style.h"
#include "syntax_html.h"
#include "treesitter_highlighter.h"

#include <md4c.h>

#include <QByteArray>
#include <QList>
#include <QTextDocumentFragment>
#include <QVariantMap>
#include <QtGlobal>

namespace {

QString decodeHtmlEntity(const QString &entity)
{
    const QString wrapped = QTextDocumentFragment::fromHtml(
        QStringLiteral("<pre>x%1x</pre>").arg(entity)).toPlainText();
    return (wrapped.size() >= 2 && wrapped.startsWith(QLatin1Char('x'))
            && wrapped.endsWith(QLatin1Char('x')))
        ? wrapped.mid(1, wrapped.size() - 2)
        : entity;
}

QString escapeInlineCodeText(const QString &text)
{
    QString escaped = text.toHtmlEscaped();
    if (escaped.contains(QLatin1String("  "))) {
        escaped.replace(QStringLiteral("  "), QStringLiteral(" &nbsp;"));
    }
    return escaped;
}

QString alignToString(MD_ALIGN align)
{
    if (align == MD_ALIGN_CENTER) return QStringLiteral("center");
    if (align == MD_ALIGN_RIGHT) return QStringLiteral("right");
    return QStringLiteral("left");
}

/**
 * SAX state collector for md4c (CommonMark + GFM tables, task lists, strikethrough).
 * Splits Markdown images out of top-level paragraphs into standalone "image" blocks,
 * emits structured GFM tables and diff blocks, and avoids nested <div> inside <p>.
 */
struct Md4cCollector {
    struct OpenSpan {
        MD_SPANTYPE type;
        QString openHtml;
        QString closeHtml;
    };

    struct ListFrame {
        bool ordered = false;
        int counter = 1;
    };

    struct ListItemFrame {
        bool pOpen = false;
        bool awaitingFirstP = false;
        bool inExplicitP = false;
        int indentPx = 0;
        int hangPx = 16;
        int plainIndent = 0;
    };

    bool dark = false;
    const QString &baseDir;
    castor::text::MarkdownRenderStyle style;
    QVariantList blocks;

    int depth = 0, headingLevel = 1, emittedParaCount = 0, nestedQuoteDepth = 0;
    QString topKind, codeLang, rawCode, htmlBuf, plainBuf;
    bool inCodeBlock = false, inInlineCode = false, blockHasContent = false;
    bool paragraphHasContent = false, paragraphSplitByImage = false;
    bool quoteFirstChildRecorded = false, quoteFirstChildIsParagraph = false;

    QList<ListFrame> listStack;
    QList<ListItemFrame> liStack;
    QList<OpenSpan> openSpans;
    QVariantList pendingBlocks;

    bool collectingTopTable = false, inTableHead = false, inTableCell = false;
    int currentTableCol = 0;
    QString cellHtmlBuf, cellPlainBuf;
    QVariantList tableHeaders, tableRows, tableAlignments, currentTableRow, tableRowPlainTexts;
    QStringList tableHeaderPlainTexts, currentTableRowPlain;

    // Active MD_SPAN_IMG capture state; nested spans inside alt text accumulate as plain text.
    int imageDepth = 0;
    QString imageRawSrc, imageTitle, imageAlt;

    Md4cCollector(bool isDark, const QString &docBaseDir)
        : dark(isDark)
        , baseDir(docBaseDir)
        , style(castor::text::MarkdownStyleRegistry::activeStyle(isDark)) {}

    static QString attrToString(const MD_ATTRIBUTE &a)
    {
        if (!a.text || a.size == 0) return QString();
        if (!a.substr_types || !a.substr_offsets) {
            return QString::fromUtf8(a.text, static_cast<int>(a.size));
        }
        QString out;
        out.reserve(static_cast<qsizetype>(a.size));
        for (MD_OFFSET i = 0; a.substr_offsets[i] < a.size; ++i) {
            const MD_OFFSET beg = a.substr_offsets[i];
            const MD_OFFSET end = a.substr_offsets[i + 1];
            const MD_TEXTTYPE st = a.substr_types[i];
            if (st == MD_TEXT_NULLCHAR) {
                out += QChar(0xFFFD);
            } else {
                const QString part = QString::fromUtf8(a.text + beg, static_cast<int>(end - beg));
                out += (st == MD_TEXT_ENTITY) ? decodeHtmlEntity(part) : part;
            }
        }
        return out;
    }

    QString &targetBuf() { return inTableCell ? cellHtmlBuf : htmlBuf; }
    QString &targetPlainBuf() { return inTableCell ? cellPlainBuf : plainBuf; }
    QString quotePlainPrefix() const { return QString(qMax(1, nestedQuoteDepth + 1), QLatin1Char('>')) + QLatin1Char(' '); }

    QString activeTextColor() const
    {
        return (topKind == QLatin1String("quote")) ? style.quote : style.body;
    }

    bool inTopParagraph() const { return topKind == QLatin1String("paragraph") && depth == 1; }

    void markContent()
    {
        blockHasContent = true;
        if (inTopParagraph()) paragraphHasContent = true;
    }

    void closeOpenListParagraph()
    {
        if (!liStack.isEmpty() && liStack.last().pOpen) {
            targetBuf() += QStringLiteral("</p>");
            liStack.last().pOpen = false;
            liStack.last().awaitingFirstP = false;
            liStack.last().inExplicitP = false;
        }
    }

    void ensureListItemParagraph()
    {
        if (!inCodeBlock && !inTableCell && !liStack.isEmpty() && !liStack.last().pOpen) {
            const int contIndent = liStack.last().indentPx + liStack.last().hangPx;
            targetBuf() += QStringLiteral("<p style=\"margin:%1px 0 0 %2px;line-height:%3%;color:%4;\">")
                               .arg(style.typography.listItemGapPx)
                               .arg(contIndent)
                               .arg(style.typography.lineHeightPercent)
                               .arg(activeTextColor());
            liStack.last().pOpen = true;
            liStack.last().awaitingFirstP = false;
            ++emittedParaCount;
        }
    }

    void emitHtmlBlock(const QString &kind, const QString &closingTag)
    {
        htmlBuf += closingTag;
        while (plainBuf.endsWith(QLatin1Char('\n'))) plainBuf.chop(1);
        const QString plain = (kind == QLatin1String("paragraph")) ? plainBuf.trimmed() : plainBuf;
        blocks.append(QVariantMap{
            {QStringLiteral("kind"), kind},
            {QStringLiteral("html"), htmlBuf},
            {QStringLiteral("plainText"), plain},
        });
    }

    void emitImageBlock()
    {
        const QString imgPlain = imageAlt.isEmpty()
            ? imageRawSrc
            : QStringLiteral("![%1](%2)").arg(imageAlt, imageRawSrc);
        const QVariantMap imgBlock{
            {QStringLiteral("kind"), QStringLiteral("image")},
            {QStringLiteral("source"), MarkdownHelpers::resolveImageSource(imageRawSrc, baseDir)},
            {QStringLiteral("rawSource"), imageRawSrc},
            {QStringLiteral("alt"), imageAlt},
            {QStringLiteral("title"), imageTitle},
            {QStringLiteral("plainText"), imgPlain},
        };

        if (inTopParagraph()) {
            if (paragraphHasContent) {
                for (qsizetype i = openSpans.size() - 1; i >= 0; --i) htmlBuf += openSpans[i].closeHtml;
                emitHtmlBlock(QStringLiteral("paragraph"), QStringLiteral("</p>"));
            }
            blocks.append(imgBlock);
            htmlBuf = QStringLiteral("<p style=\"margin:0;line-height:%1%;color:%2;\">")
                          .arg(style.typography.lineHeightPercent)
                          .arg(style.body);
            plainBuf.clear();
            for (const OpenSpan &span : openSpans) htmlBuf += span.openHtml;
            paragraphHasContent = false;
            paragraphSplitByImage = true;
        } else {
            pendingBlocks.append(imgBlock);
        }

        imageRawSrc.clear();
        imageTitle.clear();
        imageAlt.clear();
    }

    int onEnterBlock(MD_BLOCKTYPE type, void *detail)
    {
        if (type == MD_BLOCK_DOC) return 0;

        if (depth == 0) {
            htmlBuf.clear(); plainBuf.clear(); rawCode.clear(); codeLang.clear();
            inCodeBlock = blockHasContent = paragraphHasContent = paragraphSplitByImage = false;
            emittedParaCount = 0; nestedQuoteDepth = 0;
            quoteFirstChildRecorded = quoteFirstChildIsParagraph = false;
            listStack.clear(); liStack.clear(); openSpans.clear(); pendingBlocks.clear();
            collectingTopTable = inTableHead = inTableCell = false;
            currentTableCol = 0;
            cellHtmlBuf.clear(); cellPlainBuf.clear();
            tableHeaders.clear(); tableRows.clear(); tableAlignments.clear(); currentTableRow.clear();
            tableHeaderPlainTexts.clear(); tableRowPlainTexts.clear(); currentTableRowPlain.clear();

            switch (type) {
            case MD_BLOCK_H: {
                topKind = QStringLiteral("heading");
                auto *hd = static_cast<MD_BLOCK_H_DETAIL *>(detail);
                headingLevel = hd ? qBound(1, static_cast<int>(hd->level), 4) : 1;
                htmlBuf += QStringLiteral("<p style=\"margin:0;line-height:%1%;color:%2;\">")
                               .arg(style.typography.headingLineHeightPercent)
                               .arg(style.heading);
                break;
            }
            case MD_BLOCK_CODE: {
                topKind = QStringLiteral("code");
                inCodeBlock = true;
                auto *cd = static_cast<MD_BLOCK_CODE_DETAIL *>(detail);
                if (cd) codeLang = attrToString(cd->lang).trimmed();
                break;
            }
            case MD_BLOCK_QUOTE:
                topKind = QStringLiteral("quote");
                htmlBuf += QStringLiteral("<div style=\"color:%1;\">").arg(style.quote);
                break;
            case MD_BLOCK_UL:
                topKind = QStringLiteral("list");
                listStack.push_back(ListFrame{false, 1});
                htmlBuf += QStringLiteral("<div style=\"color:%1;\">").arg(style.body);
                break;
            case MD_BLOCK_OL: {
                topKind = QStringLiteral("list");
                auto *od = static_cast<MD_BLOCK_OL_DETAIL *>(detail);
                listStack.push_back(ListFrame{true, od ? static_cast<int>(od->start) : 1});
                htmlBuf += QStringLiteral("<div style=\"color:%1;\">").arg(style.body);
                break;
            }
            case MD_BLOCK_TABLE:
                topKind = QStringLiteral("table");
                collectingTopTable = true;
                break;
            case MD_BLOCK_HR:
                topKind = QStringLiteral("rule");
                break;
            default:
                topKind = QStringLiteral("paragraph");
                htmlBuf += QStringLiteral("<p style=\"margin:0;line-height:%1%;color:%2;\">")
                               .arg(style.typography.lineHeightPercent)
                               .arg(style.body);
                break;
            }
        } else {
            if (depth == 1 && topKind == QLatin1String("quote") && !quoteFirstChildRecorded) {
                quoteFirstChildRecorded = true;
                quoteFirstChildIsParagraph = (type == MD_BLOCK_P);
            }
            switch (type) {
            case MD_BLOCK_CODE: {
                closeOpenListParagraph();
                inCodeBlock = true;
                if (!plainBuf.isEmpty()) plainBuf += QLatin1Char('\n');
                const int indent = liStack.isEmpty() ? 0 : (liStack.last().indentPx + style.typography.listHangPx);
                targetBuf() += QStringLiteral("<pre style=\"margin:%1px 0 %2px %3px;font-family:'Cascadia Mono','Consolas',monospace;background-color:%4;color:%5;white-space:pre-wrap;\">")
                                   .arg(style.typography.quoteTopGapPx)
                                   .arg(style.typography.listItemGapPx)
                                   .arg(indent)
                                   .arg(style.codeBg, style.codeFg);
                break;
            }
            case MD_BLOCK_QUOTE:
                closeOpenListParagraph();
                ++nestedQuoteDepth;
                break;
            case MD_BLOCK_H: {
                closeOpenListParagraph();
                const int topMargin = (emittedParaCount == 0) ? 0 : style.typography.headingTopGapChatPx[3];
                const int botMargin = style.typography.headingBottomGapChatPx[3];
                targetBuf() += QStringLiteral("<p style=\"margin:%1px 0 %2px 0;line-height:%3%;font-weight:%4;color:%5;\">")
                                   .arg(topMargin)
                                   .arg(botMargin)
                                   .arg(style.typography.headingLineHeightPercent)
                                   .arg(style.typography.headingWeight)
                                   .arg(style.heading);
                ++emittedParaCount;
                break;
            }
            case MD_BLOCK_UL:
                closeOpenListParagraph();
                listStack.push_back(ListFrame{false, 1});
                break;
            case MD_BLOCK_OL: {
                closeOpenListParagraph();
                auto *od = static_cast<MD_BLOCK_OL_DETAIL *>(detail);
                listStack.push_back(ListFrame{true, od ? static_cast<int>(od->start) : 1});
                break;
            }
            case MD_BLOCK_LI: {
                closeOpenListParagraph();
                auto *ld = static_cast<MD_BLOCK_LI_DETAIL *>(detail);
                const int listDepth = qMax(1, static_cast<int>(listStack.size()));
                const int indentPx = (listDepth - 1) * style.typography.listIndentStepPx
                                     + qMax(0, nestedQuoteDepth) * style.typography.quoteNestedIndentPx;
                const int plainIndent = (listDepth - 1) * 2 + qMax(0, nestedQuoteDepth) * 2;
                const int topMargin = (emittedParaCount == 0) ? 0 : style.typography.listItemGapPx;
                int hangPx = style.typography.listHangPx;

                QString markerHtml;
                QString markerPlain;
                if (ld && ld->is_task) {
                    hangPx = style.typography.taskHangPx;
                    // Transparent anchor reserves horizontal layout while MarkdownRichDecor draws
                    // a crisp vector Material 3 rounded checkbox aligned to body cap-height.
                    if (ld->task_mark == 'x' || ld->task_mark == 'X') {
                        markerHtml = QStringLiteral("<span style=\"color:transparent;font-size:%1px;\">&#x2611;</span>&nbsp;&nbsp;")
                                         .arg(style.typography.taskAnchorFontPx);
                        markerPlain = QStringLiteral("[x] ");
                    } else {
                        markerHtml = QStringLiteral("<span style=\"color:transparent;font-size:%1px;\">&#x2610;</span>&nbsp;&nbsp;")
                                         .arg(style.typography.taskAnchorFontPx);
                        markerPlain = QStringLiteral("[ ] ");
                    }
                } else if (!listStack.isEmpty() && listStack.last().ordered) {
                    const int num = listStack.last().counter++;
                    hangPx = (num >= 10) ? style.typography.orderedHangLargePx : style.typography.orderedHangSmallPx;
                    markerHtml = QStringLiteral("<span style=\"color:%1;font-weight:600;\">%2.</span>&nbsp;&nbsp;")
                                     .arg(style.nestedMarker).arg(num);
                    markerPlain = QStringLiteral("%1. ").arg(num);
                } else if (listDepth == 1) {
                    hangPx = style.typography.listHangPx;
                    markerHtml = QStringLiteral("<span style=\"color:%1;font-weight:%2;\">&bull;</span>&nbsp;&nbsp;")
                                     .arg(style.marker).arg(style.typography.strongWeight);
                    markerPlain = QStringLiteral("- ");
                } else {
                    hangPx = style.typography.listHangPx;
                    const QString bullet = (listDepth == 2) ? QStringLiteral("&#x25E6;") : QStringLiteral("&#x25AA;");
                    markerHtml = QStringLiteral("<span style=\"color:%1;\">%2</span>&nbsp;&nbsp;")
                                     .arg(style.nestedMarker, bullet);
                    markerPlain = QStringLiteral("- ");
                }

                const int textLeftPx = indentPx + hangPx;
                targetBuf() += QStringLiteral("<p style=\"margin:%1px 0 0 %2px;text-indent:-%3px;line-height:%4%;color:%5;\">%6")
                                   .arg(topMargin).arg(textLeftPx).arg(hangPx)
                                   .arg(style.typography.lineHeightPercent)
                                   .arg(activeTextColor(), markerHtml);
                if (!plainBuf.isEmpty()) plainBuf += QLatin1Char('\n');
                plainBuf += QString(plainIndent, QLatin1Char(' ')) + markerPlain;
                liStack.push_back(ListItemFrame{true, true, false, indentPx, hangPx, plainIndent});
                ++emittedParaCount;
                markContent();
                break;
            }
            case MD_BLOCK_P:
                if (!liStack.isEmpty()) {
                    if (liStack.last().awaitingFirstP && liStack.last().pOpen) {
                        liStack.last().awaitingFirstP = false;
                        liStack.last().inExplicitP = true;
                    } else {
                        closeOpenListParagraph();
                        const int contIndent = liStack.last().indentPx + liStack.last().hangPx;
                        targetBuf() += QStringLiteral("<p style=\"margin:%1px 0 0 %2px;line-height:%3%;color:%4;\">")
                                           .arg(style.typography.listItemGapPx)
                                           .arg(contIndent)
                                           .arg(style.typography.lineHeightPercent)
                                           .arg(activeTextColor());
                        if (!plainBuf.isEmpty()) {
                            plainBuf += QLatin1Char('\n') + QString(liStack.last().plainIndent + 2, QLatin1Char(' '));
                        }
                        liStack.last().pOpen = true;
                        liStack.last().awaitingFirstP = false;
                        liStack.last().inExplicitP = true;
                        ++emittedParaCount;
                    }
                } else if (topKind == QLatin1String("quote")) {
                    const int topMargin = (emittedParaCount == 0) ? 0 : style.typography.quoteTopGapPx;
                    const int leftMargin = qMax(0, nestedQuoteDepth) * style.typography.quoteNestedIndentPx;
                    targetBuf() += QStringLiteral("<p style=\"margin:%1px 0 0 %2px;line-height:%3%;color:%4;\">")
                                       .arg(topMargin).arg(leftMargin)
                                       .arg(style.typography.lineHeightPercent)
                                       .arg(style.quote);
                    if (!plainBuf.isEmpty()) plainBuf += QLatin1Char('\n');
                    plainBuf += quotePlainPrefix();
                    ++emittedParaCount;
                }
                break;
            case MD_BLOCK_TABLE:
                closeOpenListParagraph();
                targetBuf() += QStringLiteral("<table width=\"100%\" cellspacing=\"0\" cellpadding=\"6\" style=\"border-collapse:collapse;border:1px solid %1;\">").arg(style.border);
                break;
            case MD_BLOCK_THEAD:
                if (collectingTopTable) inTableHead = true;
                break;
            case MD_BLOCK_TBODY:
                if (collectingTopTable) inTableHead = false;
                break;
            case MD_BLOCK_TR:
                if (collectingTopTable) {
                    currentTableRow.clear(); currentTableRowPlain.clear(); currentTableCol = 0;
                } else {
                    htmlBuf += QStringLiteral("<tr>");
                    if (!plainBuf.isEmpty()) plainBuf += QLatin1Char('\n');
                }
                break;
            case MD_BLOCK_TH: {
                auto *td = static_cast<MD_BLOCK_TD_DETAIL *>(detail);
                const QString align = alignToString(td ? td->align : MD_ALIGN_DEFAULT);
                if (collectingTopTable) {
                    inTableCell = true; cellHtmlBuf.clear(); cellPlainBuf.clear();
                    while (tableAlignments.size() <= currentTableCol) tableAlignments.append(QStringLiteral("left"));
                    tableAlignments[currentTableCol] = align;
                } else {
                    htmlBuf += QStringLiteral("<th align=\"%1\" style=\"background:%2;border:1px solid %3;color:%4;font-weight:%5;\">")
                                   .arg(align, style.tableHeaderBg, style.border, style.heading)
                                   .arg(style.typography.headingWeight);
                }
                break;
            }
            case MD_BLOCK_TD: {
                auto *td = static_cast<MD_BLOCK_TD_DETAIL *>(detail);
                const QString align = alignToString(td ? td->align : MD_ALIGN_DEFAULT);
                if (collectingTopTable) {
                    inTableCell = true; cellHtmlBuf.clear(); cellPlainBuf.clear();
                    if (currentTableCol >= tableAlignments.size()) tableAlignments.append(align);
                } else {
                    htmlBuf += QStringLiteral("<td align=\"%1\" style=\"border:1px solid %2;color:%3;\">")
                                   .arg(align, style.border, style.body);
                }
                break;
            }
            default: break;
            }
        }
        ++depth;
        return 0;
    }

    int onLeaveBlock(MD_BLOCKTYPE type, void *)
    {
        if (type == MD_BLOCK_DOC) return 0;
        --depth;

        if (depth == 0) {
            if (topKind == QLatin1String("rule")) {
                blocks.append(QVariantMap{
                    {QStringLiteral("kind"), QStringLiteral("rule")},
                    {QStringLiteral("plainText"), QStringLiteral("---")},
                });
            } else if (topKind == QLatin1String("code")) {
                rawCode.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
                if (rawCode.endsWith(QLatin1Char('\n'))) rawCode.chop(1);
                const QString normLang = QString::fromStdString(
                    castor::text::TreeSitterHighlighter::normalizeLanguage(codeLang.toStdString()));
                if (normLang == QLatin1String("diff")) {
                    blocks.append(MarkdownHelpers::buildDiffBlock(rawCode, codeLang));
                } else {
                    blocks.append(QVariantMap{
                        {QStringLiteral("kind"), QStringLiteral("code")},
                        {QStringLiteral("language"), codeLang.isEmpty() ? QStringLiteral("text") : codeLang},
                        {QStringLiteral("rawCode"), rawCode},
                        {QStringLiteral("plainText"), rawCode},
                        {QStringLiteral("html"), castor::text::highlightSnippetToHtml(rawCode, codeLang, dark)},
                    });
                }
                inCodeBlock = false;
            } else if (topKind == QLatin1String("heading")) {
                if (blockHasContent || pendingBlocks.isEmpty()) {
                    htmlBuf += QStringLiteral("</p>");
                    blocks.append(QVariantMap{
                        {QStringLiteral("kind"), QStringLiteral("heading")},
                        {QStringLiteral("level"), headingLevel},
                        {QStringLiteral("html"), htmlBuf},
                        {QStringLiteral("plainText"), plainBuf.trimmed()},
                    });
                }
            } else if (topKind == QLatin1String("table")) {
                blocks.append(QVariantMap{
                    {QStringLiteral("kind"), QStringLiteral("table")},
                    {QStringLiteral("headers"), tableHeaders},
                    {QStringLiteral("headerPlainTexts"), tableHeaderPlainTexts},
                    {QStringLiteral("rows"), tableRows},
                    {QStringLiteral("rowPlainTexts"), tableRowPlainTexts},
                    {QStringLiteral("alignments"), tableAlignments},
                });
                collectingTopTable = false;
            } else if (topKind == QLatin1String("list")) {
                if (!listStack.isEmpty()) listStack.removeLast();
                emitHtmlBlock(QStringLiteral("list"), QStringLiteral("</div>"));
            } else if (topKind == QLatin1String("quote")) {
                if (blockHasContent || pendingBlocks.isEmpty()) {
                    htmlBuf += QStringLiteral("</div>");
                    QString calloutType, calloutTitle, qPlain = plainBuf;
                    QVariantMap quoteBlock{{QStringLiteral("kind"), QStringLiteral("quote")}};
                    if (quoteFirstChildIsParagraph
                        && MarkdownHelpers::extractQuoteCallout(htmlBuf, calloutType, calloutTitle)) {
                        quoteBlock.insert(QStringLiteral("calloutType"), calloutType);
                        quoteBlock.insert(QStringLiteral("calloutTitle"), calloutTitle);
                        qPlain = MarkdownHelpers::formatCalloutPlainText(plainBuf, calloutTitle);
                    }
                    while (qPlain.endsWith(QLatin1Char('\n'))) qPlain.chop(1);
                    quoteBlock.insert(QStringLiteral("html"), htmlBuf);
                    quoteBlock.insert(QStringLiteral("plainText"), qPlain);
                    blocks.append(quoteBlock);
                }
            } else if (paragraphHasContent) {
                emitHtmlBlock(QStringLiteral("paragraph"), QStringLiteral("</p>"));
            }
            for (const QVariant &pb : pendingBlocks) blocks.append(pb);
            pendingBlocks.clear();
            openSpans.clear();
            listStack.clear();
            liStack.clear();
            topKind.clear();
        } else {
            switch (type) {
            case MD_BLOCK_CODE:
                inCodeBlock = false;
                targetBuf() += QStringLiteral("</pre>");
                break;
            case MD_BLOCK_QUOTE:
                if (nestedQuoteDepth > 0) --nestedQuoteDepth;
                break;
            case MD_BLOCK_H:
                targetBuf() += QStringLiteral("</p>");
                break;
            case MD_BLOCK_UL:
            case MD_BLOCK_OL:
                if (!listStack.isEmpty()) listStack.removeLast();
                break;
            case MD_BLOCK_LI:
                closeOpenListParagraph();
                if (!liStack.isEmpty()) liStack.removeLast();
                break;
            case MD_BLOCK_P:
                if (!liStack.isEmpty()) {
                    if (liStack.last().inExplicitP && liStack.last().pOpen) {
                        targetBuf() += QStringLiteral("</p>");
                        liStack.last().pOpen = false;
                        liStack.last().inExplicitP = false;
                    }
                } else if (topKind == QLatin1String("quote")) {
                    targetBuf() += QStringLiteral("</p>");
                }
                break;
            case MD_BLOCK_TABLE:
                targetBuf() += QStringLiteral("</table>");
                break;
            case MD_BLOCK_THEAD:
                if (collectingTopTable) inTableHead = false;
                break;
            case MD_BLOCK_TR:
                if (collectingTopTable) {
                    if (!inTableHead && (!currentTableRow.isEmpty() || !currentTableRowPlain.isEmpty())) {
                        tableRows.append(QVariant(currentTableRow));
                        tableRowPlainTexts.append(QVariant(currentTableRowPlain));
                    }
                    currentTableRow.clear(); currentTableRowPlain.clear();
                } else {
                    htmlBuf += QStringLiteral("</tr>");
                }
                break;
            case MD_BLOCK_TH:
                if (collectingTopTable && inTableCell) {
                    tableHeaders.append(cellHtmlBuf);
                    tableHeaderPlainTexts.append(cellPlainBuf);
                    cellHtmlBuf.clear(); cellPlainBuf.clear();
                    inTableCell = false; ++currentTableCol;
                } else if (!collectingTopTable) {
                    htmlBuf += QStringLiteral("</th>"); plainBuf += QLatin1Char('\t');
                }
                break;
            case MD_BLOCK_TD:
                if (collectingTopTable && inTableCell) {
                    currentTableRow.append(cellHtmlBuf);
                    currentTableRowPlain.append(cellPlainBuf);
                    cellHtmlBuf.clear(); cellPlainBuf.clear();
                    inTableCell = false; ++currentTableCol;
                } else if (!collectingTopTable) {
                    htmlBuf += QStringLiteral("</td>"); plainBuf += QLatin1Char('\t');
                }
                break;
            default: break;
            }
        }
        return 0;
    }

    int onEnterSpan(MD_SPANTYPE type, void *detail)
    {
        if (type == MD_SPAN_IMG) {
            if (imageDepth == 0) {
                auto *id = static_cast<MD_SPAN_IMG_DETAIL *>(detail);
                imageRawSrc = id ? attrToString(id->src).trimmed() : QString();
                imageTitle = id ? attrToString(id->title) : QString();
                imageAlt.clear();
            }
            ++imageDepth;
            return 0;
        }
        if (imageDepth > 0) return 0;

        if (!liStack.isEmpty()) {
            liStack.last().awaitingFirstP = false;
            ensureListItemParagraph();
        }

        QString openHtml;
        QString closeHtml;
        switch (type) {
        case MD_SPAN_STRONG:
            openHtml = QStringLiteral("<strong style=\"font-weight:%1;color:%2;\">")
                           .arg(style.typography.strongWeight)
                           .arg(style.strong);
            closeHtml = QStringLiteral("</strong>");
            break;
        case MD_SPAN_EM:
            // Prefer static CJK faces for italic so Windows DirectWrite does not drop NotoSansSC-VF to weight 100.
            openHtml = QStringLiteral("<em style=\"font-style:italic;font-weight:%1;font-family:'PingFang SC','Microsoft YaHei UI','Noto Sans CJK SC','Noto Sans SC',sans-serif;color:%2;\">")
                           .arg(style.typography.italicWeight)
                           .arg(style.italic);
            closeHtml = QStringLiteral("</em>");
            break;
        case MD_SPAN_DEL: openHtml = QStringLiteral("<s>"); closeHtml = QStringLiteral("</s>"); break;
        case MD_SPAN_CODE:
            inInlineCode = true;
            // Inherit font size with configurable letter-spacing so pill padding + outer gap never collide with prose.
            openHtml = QStringLiteral("<span style=\"letter-spacing:%1px;\">&nbsp;</span><code style=\"font-size:small;font-weight:400;font-family:'Cascadia Mono','Consolas',monospace;color:%2;\">")
                           .arg(style.typography.inlineCodeSpacerPx)
                           .arg(style.codeFg);
            closeHtml = QStringLiteral("</code><span style=\"letter-spacing:%1px;\">&nbsp;</span>")
                            .arg(style.typography.inlineCodeSpacerPx);
            break;
        case MD_SPAN_A: {
            auto *ad = static_cast<MD_SPAN_A_DETAIL *>(detail);
            QString rawHref = ad ? attrToString(ad->href).trimmed() : QString();
            if (ad && ad->is_autolink && rawHref.startsWith(QLatin1String("www."), Qt::CaseInsensitive)) {
                rawHref.prepend(QStringLiteral("https://"));
            }
            const QString href = rawHref.toHtmlEscaped();
            openHtml = QStringLiteral("<a href=\"%1\" style=\"color:%2;text-decoration:underline;\">").arg(href, style.link);
            closeHtml = QStringLiteral("</a>");
            break;
        }
        default: return 0;
        }
        targetBuf() += openHtml;
        if (inTopParagraph()) openSpans.push_back(OpenSpan{type, openHtml, closeHtml});
        return 0;
    }

    int onLeaveSpan(MD_SPANTYPE type, void *)
    {
        if (type == MD_SPAN_IMG) {
            if (imageDepth > 0 && --imageDepth == 0) emitImageBlock();
            return 0;
        }
        if (imageDepth > 0) return 0;

        if (inTopParagraph() && !openSpans.isEmpty() && openSpans.last().type == type) openSpans.removeLast();
        switch (type) {
        case MD_SPAN_STRONG: targetBuf() += QStringLiteral("</strong>"); break;
        case MD_SPAN_EM: targetBuf() += QStringLiteral("</em>"); break;
        case MD_SPAN_DEL: targetBuf() += QStringLiteral("</s>"); break;
        case MD_SPAN_CODE:
            inInlineCode = false;
            targetBuf() += QStringLiteral("</code><span style=\"letter-spacing:%1px;\">&nbsp;</span>")
                               .arg(style.typography.inlineCodeSpacerPx);
            break;
        case MD_SPAN_A: targetBuf() += QStringLiteral("</a>"); break;
        default: break;
        }
        return 0;
    }

    int onText(MD_TEXTTYPE type, const MD_CHAR *text, MD_SIZE size)
    {
        if (imageDepth > 0) {
            if (type == MD_TEXT_SOFTBR || type == MD_TEXT_BR) imageAlt += QLatin1Char(' ');
            else if (type == MD_TEXT_NULLCHAR) imageAlt += QChar(0xFFFD);
            else {
                const QString s = QString::fromUtf8(text, static_cast<int>(size));
                imageAlt += (type == MD_TEXT_ENTITY) ? decodeHtmlEntity(s) : s;
            }
            return 0;
        }

        if (type == MD_TEXT_SOFTBR) {
            if (inCodeBlock) {
                if (depth == 1) rawCode += QLatin1Char('\n');
                else { targetBuf() += QLatin1Char('\n'); targetPlainBuf() += QLatin1Char('\n'); }
            } else if (!(inTopParagraph() && !paragraphHasContent && !inInlineCode)) {
                targetBuf() += QLatin1Char(' '); targetPlainBuf() += QLatin1Char(' ');
            }
            return 0;
        }
        if (type == MD_TEXT_BR) {
            if (inCodeBlock) {
                if (depth == 1) rawCode += QLatin1Char('\n');
                else { targetBuf() += QLatin1Char('\n'); targetPlainBuf() += QLatin1Char('\n'); }
            } else {
                targetBuf() += QStringLiteral("<br/>");
                targetPlainBuf() += QLatin1Char('\n');
                if (topKind == QLatin1String("quote") && liStack.isEmpty() && !inTableCell) {
                    targetPlainBuf() += quotePlainPrefix();
                }
            }
            return 0;
        }

        QString s = (type == MD_TEXT_NULLCHAR)
            ? QString(QChar(0xFFFD))
            : QString::fromUtf8(text, static_cast<int>(size));
        if (inCodeBlock && depth == 1) {
            rawCode += s;
            return 0;
        }
        if (!liStack.isEmpty()) {
            liStack.last().awaitingFirstP = false;
            ensureListItemParagraph();
        }
        if (inTopParagraph() && !paragraphHasContent && !inInlineCode && paragraphSplitByImage) {
            qsizetype firstNonSpace = 0;
            while (firstNonSpace < s.size() && s[firstNonSpace].isSpace()) ++firstNonSpace;
            if (firstNonSpace == s.size()) return 0;
            if (firstNonSpace > 0) s = s.mid(firstNonSpace);
        }
        if (type == MD_TEXT_ENTITY) {
            targetBuf() += s; targetPlainBuf() += decodeHtmlEntity(s); markContent();
            return 0;
        }
        targetBuf() += inInlineCode ? escapeInlineCodeText(s) : s.toHtmlEscaped();
        targetPlainBuf() += s;
        if (inInlineCode || !s.trimmed().isEmpty()) markContent();
        return 0;
    }
};

} // namespace

QString MarkdownRenderer::detectLanguageFromPath(const QString &filePath)
{
    return QString::fromStdString(
        castor::text::TreeSitterHighlighter::detectLanguageFromPath(
            std::filesystem::path(filePath.toStdWString())));
}

QVariantList MarkdownRenderer::parseMarkdownBlocks(const QString &markdown, bool dark, const QString &baseDir)
{
    if (markdown.isEmpty()) return QVariantList{};

    const QByteArray utf8 = MarkdownHelpers::preprocessMarkdownForTables(markdown).toUtf8();
    Md4cCollector collector(dark, baseDir);

    MD_PARSER parser{};
    parser.abi_version = 0;
    parser.flags = MD_DIALECT_GITHUB | MD_FLAG_NOHTMLBLOCKS | MD_FLAG_NOHTMLSPANS;
    parser.enter_block = [](MD_BLOCKTYPE t, void *d, void *u) { return static_cast<Md4cCollector *>(u)->onEnterBlock(t, d); };
    parser.leave_block = [](MD_BLOCKTYPE t, void *d, void *u) { return static_cast<Md4cCollector *>(u)->onLeaveBlock(t, d); };
    parser.enter_span = [](MD_SPANTYPE t, void *d, void *u) { return static_cast<Md4cCollector *>(u)->onEnterSpan(t, d); };
    parser.leave_span = [](MD_SPANTYPE t, void *d, void *u) { return static_cast<Md4cCollector *>(u)->onLeaveSpan(t, d); };
    parser.text = [](MD_TEXTTYPE t, const MD_CHAR *txt, MD_SIZE sz, void *u) { return static_cast<Md4cCollector *>(u)->onText(t, txt, sz); };
    md_parse(utf8.constData(), static_cast<MD_SIZE>(utf8.size()), &parser, &collector);
    return collector.blocks;
}

QVariantList MarkdownRenderer::renderSourceCodeBlocks(const QString &filePath, const QString &content, bool dark)
{
    const QString lang = detectLanguageFromPath(filePath);
    const QString clean = QString(content).replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    if (lang == QLatin1String("diff")) return QVariantList{MarkdownHelpers::buildDiffBlock(clean, lang, true)};
    return QVariantList{QVariantMap{
        {QStringLiteral("kind"), QStringLiteral("code")},
        {QStringLiteral("language"), lang.isEmpty() ? QStringLiteral("text") : lang},
        {QStringLiteral("rawCode"), clean},
        {QStringLiteral("html"), castor::text::highlightSnippetToHtml(clean, lang, dark)},
        {QStringLiteral("fullFile"), true},
    }};
}

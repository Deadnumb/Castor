#include "markdown_renderer.h"
#include "syntax_highlighter.h"

#include <md4c.h>

#include <QByteArray>
#include <QDir>
#include <QFileInfo>
#include <QList>
#include <QStringList>
#include <QUrl>
#include <QVariantMap>
#include <QtGlobal>

namespace {

QString decodeBasicEntity(const QString &entity)
{
    if (entity == QLatin1String("&amp;")) return QStringLiteral("&");
    if (entity == QLatin1String("&lt;")) return QStringLiteral("<");
    if (entity == QLatin1String("&gt;")) return QStringLiteral(">");
    if (entity == QLatin1String("&quot;")) return QStringLiteral("\"");
    if (entity == QLatin1String("&apos;") || entity == QLatin1String("&#39;")) return QStringLiteral("'");
    if (entity == QLatin1String("&nbsp;")) return QStringLiteral(" ");
    return entity;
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
    switch (align) {
    case MD_ALIGN_CENTER: return QStringLiteral("center");
    case MD_ALIGN_RIGHT: return QStringLiteral("right");
    case MD_ALIGN_LEFT:
    case MD_ALIGN_DEFAULT:
    default: return QStringLiteral("left");
    }
}

bool hasAllowedRemoteOrInlineScheme(const QString &src)
{
    return src.startsWith(QLatin1String("http://"), Qt::CaseInsensitive)
        || src.startsWith(QLatin1String("https://"), Qt::CaseInsensitive)
        || src.startsWith(QLatin1String("qrc:/"), Qt::CaseInsensitive)
        || src.startsWith(QLatin1String("data:image/"), Qt::CaseInsensitive);
}

bool isUncOrProtocolRelative(const QString &src)
{
    return src.size() >= 2
        && (src[0] == QLatin1Char('/') || src[0] == QLatin1Char('\\'))
        && (src[1] == QLatin1Char('/') || src[1] == QLatin1Char('\\'));
}

bool hasUnsupportedScheme(const QString &src)
{
    const qsizetype colonIdx = src.indexOf(QLatin1Char(':'));
    if (colonIdx <= 0) return false;
    // Allow Windows drive-letter paths (e.g. C:/... or C:\...) to proceed to baseDir containment checks.
    if (colonIdx == 1 && src[0].isLetter()
        && src.size() >= 3 && (src[2] == QLatin1Char('/') || src[2] == QLatin1Char('\\'))) {
        return false;
    }
    if (!src[0].isLetter()) return false;
    for (qsizetype i = 1; i < colonIdx; ++i) {
        const QChar ch = src[i];
        const bool validSchemeChar = ch.isLetterOrNumber()
            || ch == QLatin1Char('+') || ch == QLatin1Char('-') || ch == QLatin1Char('.');
        if (!validSchemeChar) return false;
    }
    return true;
}

QString stripQueryAndFragment(const QString &src)
{
    qsizetype cut = src.size();
    const qsizetype qIdx = src.indexOf(QLatin1Char('?'));
    if (qIdx >= 0 && qIdx < cut) cut = qIdx;
    const qsizetype hIdx = src.indexOf(QLatin1Char('#'));
    if (hIdx >= 0 && hIdx < cut) cut = hIdx;
    return src.left(cut);
}

/**
 * Resolves a Markdown image src against baseDir. Allows http/https, qrc, and
 * data:image URLs verbatim; rejects protocol-relative, UNC, and unsupported
 * schemes; restricts local and file:// paths strictly within canonical baseDir.
 */
QString resolveImageSource(const QString &rawSrc, const QString &baseDir)
{
    const QString trimmed = rawSrc.trimmed();
    if (trimmed.isEmpty()) return QString();
    if (hasAllowedRemoteOrInlineScheme(trimmed)) return trimmed;
    if (isUncOrProtocolRelative(trimmed)) return QString();

    const bool isFileUrl = trimmed.startsWith(QLatin1String("file://"), Qt::CaseInsensitive);
    if (!isFileUrl && hasUnsupportedScheme(trimmed)) return QString();

    if (baseDir.trimmed().isEmpty()) return QString();

    const QFileInfo baseInfo(baseDir);
    QString baseCanon = baseInfo.canonicalFilePath();
    if (baseCanon.isEmpty()) baseCanon = baseInfo.absoluteFilePath();
    baseCanon = QDir::cleanPath(baseCanon);
    if (baseCanon.isEmpty()) return QString();

    const QString basePrefix = baseCanon.endsWith(QLatin1Char('/'))
        ? baseCanon
        : (baseCanon + QLatin1Char('/'));
#ifdef Q_OS_WIN
    const Qt::CaseSensitivity pathCs = Qt::CaseInsensitive;
#else
    const Qt::CaseSensitivity pathCs = Qt::CaseSensitive;
#endif

    const auto fileInfoFor = [&](const QString &path) -> QFileInfo {
        const QFileInfo direct(path);
        return direct.isAbsolute() ? direct : QFileInfo(QDir(baseDir).filePath(path));
    };

    QFileInfo fi;
    if (isFileUrl) {
        const QUrl fileUrl(trimmed);
        if (!fileUrl.isValid() || !fileUrl.isLocalFile()) return QString();
        const QString host = fileUrl.host();
        if (!host.isEmpty() && host.compare(QLatin1String("localhost"), Qt::CaseInsensitive) != 0) {
            return QString();
        }
        const QString localPath = fileUrl.toLocalFile();
        if (localPath.isEmpty() || isUncOrProtocolRelative(localPath)) return QString();
        fi = fileInfoFor(localPath);
    } else {
        const QString stripped = stripQueryAndFragment(trimmed);
        if (stripped.isEmpty() || isUncOrProtocolRelative(stripped) || hasUnsupportedScheme(stripped)) {
            return QString();
        }
        fi = fileInfoFor(stripped);
        if (!fi.exists() && stripped.contains(QLatin1Char('%'))) {
            const QString decoded = QUrl::fromPercentEncoding(stripped.toUtf8());
            if (!decoded.isEmpty() && !isUncOrProtocolRelative(decoded) && !hasUnsupportedScheme(decoded)) {
                const QFileInfo decodedFi = fileInfoFor(decoded);
                if (decodedFi.exists()) fi = decodedFi;
            }
        }
    }

    if (!fi.exists()) return QString();

    const QString targetCanon = QDir::cleanPath(fi.canonicalFilePath());
    if (targetCanon.isEmpty()) return QString();

    const bool contained = targetCanon.compare(baseCanon, pathCs) == 0
        || targetCanon.startsWith(basePrefix, pathCs);
    if (!contained) return QString();

    return QUrl::fromLocalFile(targetCanon).toString();
}

/**
 * Extracts GitHub alert callout tokens ([!NOTE], [!TIP], [!IMPORTANT],
 * [!WARNING], [!CAUTION]) from the first paragraph of a quote HTML buffer,
 * stripping the marker token and normalizing leading whitespace/margins.
 */
bool extractQuoteCallout(QString &html, QString &outType, QString &outTitle)
{
    struct CalloutSpec {
        const char *token;
        const char *type;
        const char *title;
    };
    static constexpr CalloutSpec kSpecs[] = {
        {"[!NOTE]", "note", "Note"},
        {"[!TIP]", "tip", "Tip"},
        {"[!IMPORTANT]", "important", "Important"},
        {"[!WARNING]", "warning", "Warning"},
        {"[!CAUTION]", "caution", "Caution"},
    };

    const qsizetype pOpen = html.indexOf(QLatin1String("<p "));
    if (pOpen < 0) return false;
    const qsizetype pTagEnd = html.indexOf(QLatin1Char('>'), pOpen);
    if (pTagEnd < 0) return false;

    const qsizetype contentStart = pTagEnd + 1;
    qsizetype tokenStart = contentStart;
    while (tokenStart < html.size() && html[tokenStart].isSpace()) ++tokenStart;

    for (const CalloutSpec &spec : kSpecs) {
        const QLatin1String tok(spec.token);
        if (html.mid(tokenStart, tok.size()).compare(tok, Qt::CaseInsensitive) != 0) {
            continue;
        }
        const qsizetype afterTok = tokenStart + tok.size();
        const bool validBoundary = afterTok == html.size()
            || html[afterTok].isSpace()
            || html.mid(afterTok).startsWith(QLatin1String("</p>"))
            || html.mid(afterTok).startsWith(QLatin1String("<br/>"))
            || html.mid(afterTok).startsWith(QLatin1String("<br>"));
        if (!validBoundary) continue;

        qsizetype removeEnd = afterTok;
        while (removeEnd < html.size() && html[removeEnd].isSpace()) ++removeEnd;
        if (html.mid(removeEnd).startsWith(QLatin1String("<br/>"))) {
            removeEnd += 5;
            while (removeEnd < html.size() && html[removeEnd].isSpace()) ++removeEnd;
        } else if (html.mid(removeEnd).startsWith(QLatin1String("<br>"))) {
            removeEnd += 4;
            while (removeEnd < html.size() && html[removeEnd].isSpace()) ++removeEnd;
        }

        html.remove(contentStart, removeEnd - contentStart);

        // Drop the first <p> entirely if it held only the alert marker, and reset the next paragraph's top margin.
        if (html.mid(contentStart).startsWith(QLatin1String("</p>"))) {
            const qsizetype pCloseEnd = contentStart + 4;
            html.remove(pOpen, pCloseEnd - pOpen);
            const qsizetype nextMargin = html.indexOf(QLatin1String("margin:"), pOpen);
            const qsizetype nextTagEnd = html.indexOf(QLatin1Char('>'), pOpen);
            if (nextMargin >= pOpen && nextTagEnd > nextMargin) {
                const qsizetype spaceAfterTop = html.indexOf(QLatin1Char(' '), nextMargin);
                if (spaceAfterTop > nextMargin && spaceAfterTop < nextTagEnd) {
                    html.replace(nextMargin, spaceAfterTop - nextMargin, QStringLiteral("margin:0"));
                }
            }
        }

        const qsizetype divClose = html.indexOf(QLatin1Char('>'));
        if (divClose >= 0 && html.mid(divClose + 1) == QLatin1String("</div>")) {
            html.clear();
        }

        outType = QString::fromLatin1(spec.type);
        outTitle = QString::fromLatin1(spec.title);
        return true;
    }
    return false;
}

QVariantMap buildDiffBlock(const QString &rawCode, const QString &language, bool dark, bool fullFile = false)
{
    const QString normalized = QString(rawCode).replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    const QStringList lines = normalized.split(QLatin1Char('\n'));
    QVariantList diffLines;
    diffLines.reserve(lines.size());
    int addedCount = 0;
    int removedCount = 0;

    for (const QString &line : lines) {
        QString lineType = QStringLiteral("ctx");
        if (line.startsWith(QLatin1String("@@"))) {
            lineType = QStringLiteral("hunk");
        } else if (line.startsWith(QLatin1Char('+')) && !line.startsWith(QLatin1String("+++"))) {
            lineType = QStringLiteral("add");
            ++addedCount;
        } else if (line.startsWith(QLatin1Char('-')) && !line.startsWith(QLatin1String("---"))) {
            lineType = QStringLiteral("del");
            ++removedCount;
        }
        diffLines.append(QVariantMap{
            {QStringLiteral("type"), lineType},
            {QStringLiteral("text"), line},
        });
    }

    QVariantMap block{
        {QStringLiteral("kind"), QStringLiteral("diff")},
        {QStringLiteral("language"), language.isEmpty() ? QStringLiteral("diff") : language},
        {QStringLiteral("rawCode"), normalized},
        {QStringLiteral("html"), SyntaxHighlighter::highlightToHtml(normalized, QStringLiteral("diff"), dark)},
        {QStringLiteral("diffLines"), diffLines},
        {QStringLiteral("addedCount"), addedCount},
        {QStringLiteral("removedCount"), removedCount},
    };
    if (fullFile) {
        block.insert(QStringLiteral("fullFile"), true);
    }
    return block;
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
    };

    bool dark = false;
    const QString &baseDir;
    QVariantList blocks;

    QString hColor;
    QString bodyColor;
    QString quoteColor;
    QString strongColor;
    QString codeBg;
    QString codeFg;
    QString linkColor;
    QString borderCol;
    QString thBg;
    QString markerColor;
    QString taskCheckedColor;
    QString taskUncheckedColor;

    int depth = 0;
    QString topKind;
    int headingLevel = 1;
    QString codeLang;
    QString rawCode;
    QString htmlBuf;
    bool inCodeBlock = false;
    bool inInlineCode = false;
    bool blockHasContent = false;
    bool paragraphHasContent = false;
    bool paragraphSplitByImage = false;
    int emittedParaCount = 0;
    int nestedQuoteDepth = 0;

    QList<ListFrame> listStack;
    QList<ListItemFrame> liStack;
    QList<OpenSpan> openSpans;
    QVariantList pendingBlocks;

    // Structured GFM table collection state for top-level tables.
    bool collectingTopTable = false;
    bool inTableHead = false;
    bool inTableCell = false;
    bool inTableHeadCell = false;
    int currentTableCol = 0;
    QString currentCellAlign;
    QString cellHtmlBuf;
    QVariantList tableHeaders;
    QVariantList tableRows;
    QVariantList tableAlignments;
    QVariantList currentTableRow;

    // Active MD_SPAN_IMG capture state; nested spans inside alt text accumulate as plain text.
    int imageDepth = 0;
    QString imageRawSrc;
    QString imageTitle;
    QString imageAlt;

    Md4cCollector(bool isDark, const QString &docBaseDir)
        : dark(isDark)
        , baseDir(docBaseDir)
        , hColor(isDark ? QStringLiteral("#F3F6FB") : QStringLiteral("#16181D"))
        , bodyColor(isDark ? QStringLiteral("#CBD5E1") : QStringLiteral("#374151"))
        , quoteColor(isDark ? QStringLiteral("#A6B0C2") : QStringLiteral("#4E5360"))
        , strongColor(isDark ? QStringLiteral("#F8FAFC") : QStringLiteral("#16181D"))
        , codeBg(isDark ? QStringLiteral("#1E2533") : QStringLiteral("#EFF1F3"))
        , codeFg(isDark ? QStringLiteral("#93C5FD") : QStringLiteral("#0550AE"))
        , linkColor(isDark ? QStringLiteral("#60A5FA") : QStringLiteral("#2563EB"))
        , borderCol(isDark ? QStringLiteral("#252A36") : QStringLiteral("#E8EAEE"))
        , thBg(isDark ? QStringLiteral("#171B24") : QStringLiteral("#F6F8FA"))
        , markerColor(isDark ? QStringLiteral("#768094") : QStringLiteral("#6E7781"))
        , taskCheckedColor(isDark ? QStringLiteral("#4ADE80") : QStringLiteral("#16A34A"))
        , taskUncheckedColor(isDark ? QStringLiteral("#768094") : QStringLiteral("#8C92A0"))
    {
    }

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
                out += (st == MD_TEXT_ENTITY) ? decodeBasicEntity(part) : part;
            }
        }
        return out;
    }

    QString &targetBuf() { return inTableCell ? cellHtmlBuf : htmlBuf; }

    QString activeTextColor() const
    {
        return (topKind == QLatin1String("quote")) ? quoteColor : bodyColor;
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
            const int contIndent = liStack.last().indentPx + 16;
            targetBuf() += QStringLiteral("<p style=\"margin:3px 0 0 %1px;line-height:165%;color:%2;\">")
                               .arg(contIndent)
                               .arg(activeTextColor());
            liStack.last().pOpen = true;
            liStack.last().awaitingFirstP = false;
            ++emittedParaCount;
        }
    }

    void emitHtmlBlock(const QString &kind, const QString &closingTag)
    {
        htmlBuf += closingTag;
        blocks.append(QVariantMap{{QStringLiteral("kind"), kind}, {QStringLiteral("html"), htmlBuf}});
    }

    void emitImageBlock()
    {
        const QVariantMap imgBlock{
            {QStringLiteral("kind"), QStringLiteral("image")},
            {QStringLiteral("source"), resolveImageSource(imageRawSrc, baseDir)},
            {QStringLiteral("rawSource"), imageRawSrc},
            {QStringLiteral("alt"), imageAlt},
            {QStringLiteral("title"), imageTitle},
        };

        if (inTopParagraph()) {
            if (paragraphHasContent) {
                for (qsizetype i = openSpans.size() - 1; i >= 0; --i) htmlBuf += openSpans[i].closeHtml;
                emitHtmlBlock(QStringLiteral("paragraph"), QStringLiteral("</p>"));
            }
            blocks.append(imgBlock);
            htmlBuf = QStringLiteral("<p style=\"margin:0;line-height:165%;color:%1;\">").arg(bodyColor);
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
            htmlBuf.clear();
            rawCode.clear();
            codeLang.clear();
            inCodeBlock = blockHasContent = paragraphHasContent = paragraphSplitByImage = false;
            emittedParaCount = 0;
            nestedQuoteDepth = 0;
            listStack.clear();
            liStack.clear();
            openSpans.clear();
            pendingBlocks.clear();
            collectingTopTable = inTableHead = inTableCell = inTableHeadCell = false;
            currentTableCol = 0;
            cellHtmlBuf.clear();
            tableHeaders.clear();
            tableRows.clear();
            tableAlignments.clear();
            currentTableRow.clear();

            switch (type) {
            case MD_BLOCK_H: {
                topKind = QStringLiteral("heading");
                auto *hd = static_cast<MD_BLOCK_H_DETAIL *>(detail);
                headingLevel = hd ? qBound(1, static_cast<int>(hd->level), 4) : 1;
                htmlBuf += QStringLiteral("<p style=\"margin:0;line-height:135%;color:%1;\">").arg(hColor);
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
                htmlBuf += QStringLiteral("<div style=\"color:%1;\">").arg(quoteColor);
                break;
            case MD_BLOCK_UL:
                topKind = QStringLiteral("list");
                listStack.push_back(ListFrame{false, 1});
                htmlBuf += QStringLiteral("<div style=\"color:%1;\">").arg(bodyColor);
                break;
            case MD_BLOCK_OL: {
                topKind = QStringLiteral("list");
                auto *od = static_cast<MD_BLOCK_OL_DETAIL *>(detail);
                listStack.push_back(ListFrame{true, od ? static_cast<int>(od->start) : 1});
                htmlBuf += QStringLiteral("<div style=\"color:%1;\">").arg(bodyColor);
                break;
            }
            case MD_BLOCK_TABLE:
                topKind = QStringLiteral("table");
                collectingTopTable = true;
                htmlBuf += QStringLiteral("<table width=\"100%\" cellspacing=\"0\" cellpadding=\"6\" style=\"border-collapse:collapse;border:1px solid %1;\">").arg(borderCol);
                break;
            case MD_BLOCK_HR:
                topKind = QStringLiteral("rule");
                break;
            default:
                topKind = QStringLiteral("paragraph");
                htmlBuf += QStringLiteral("<p style=\"margin:0;line-height:165%;color:%1;\">").arg(bodyColor);
                break;
            }
        } else {
            switch (type) {
            case MD_BLOCK_CODE: {
                closeOpenListParagraph();
                inCodeBlock = true;
                const int indent = liStack.isEmpty() ? 0 : (liStack.last().indentPx + 16);
                targetBuf() += QStringLiteral("<pre style=\"margin:6px 0 4px %1px;font-family:'Monaspace Xenon NF','Cascadia Mono','Consolas',monospace;background-color:%2;color:%3;white-space:pre-wrap;\">")
                                   .arg(indent)
                                   .arg(codeBg, codeFg);
                break;
            }
            case MD_BLOCK_QUOTE:
                closeOpenListParagraph();
                ++nestedQuoteDepth;
                break;
            case MD_BLOCK_H: {
                closeOpenListParagraph();
                const int topMargin = (emittedParaCount == 0) ? 0 : 6;
                targetBuf() += QStringLiteral("<p style=\"margin:%1px 0 2px 0;line-height:135%;font-weight:600;color:%2;\">")
                                   .arg(topMargin)
                                   .arg(hColor);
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
                const int indentPx = (listDepth - 1) * 18 + qMax(0, nestedQuoteDepth) * 12;
                const int topMargin = (emittedParaCount == 0) ? 0 : 3;

                QString markerHtml;
                if (ld && ld->is_task) {
                    if (ld->task_mark == 'x' || ld->task_mark == 'X') {
                        markerHtml = QStringLiteral("<span style=\"color:%1;font-weight:600;\">&#x2611;</span>&nbsp;&nbsp;")
                                         .arg(taskCheckedColor);
                    } else {
                        markerHtml = QStringLiteral("<span style=\"color:%1;\">&#x2610;</span>&nbsp;&nbsp;")
                                         .arg(taskUncheckedColor);
                    }
                } else if (!listStack.isEmpty() && listStack.last().ordered) {
                    markerHtml = QStringLiteral("<span style=\"color:%1;font-weight:500;\">%2.</span>&nbsp;&nbsp;")
                                     .arg(markerColor)
                                     .arg(listStack.last().counter++);
                } else {
                    const QString bullet = (listDepth == 1)
                        ? QStringLiteral("&bull;")
                        : (listDepth == 2 ? QStringLiteral("&#x25E6;") : QStringLiteral("&#x25AA;"));
                    markerHtml = QStringLiteral("<span style=\"color:%1;\">%2</span>&nbsp;&nbsp;")
                                     .arg(markerColor, bullet);
                }

                targetBuf() += QStringLiteral("<p style=\"margin:%1px 0 0 %2px;line-height:165%;color:%3;\">%4")
                                   .arg(topMargin)
                                   .arg(indentPx)
                                   .arg(activeTextColor(), markerHtml);
                liStack.push_back(ListItemFrame{true, true, false, indentPx});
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
                        const int contIndent = liStack.last().indentPx + 16;
                        targetBuf() += QStringLiteral("<p style=\"margin:4px 0 0 %1px;line-height:165%;color:%2;\">")
                                           .arg(contIndent)
                                           .arg(activeTextColor());
                        liStack.last().pOpen = true;
                        liStack.last().awaitingFirstP = false;
                        liStack.last().inExplicitP = true;
                        ++emittedParaCount;
                    }
                } else if (topKind == QLatin1String("quote")) {
                    const int topMargin = (emittedParaCount == 0) ? 0 : 6;
                    const int leftMargin = qMax(0, nestedQuoteDepth) * 12;
                    targetBuf() += QStringLiteral("<p style=\"margin:%1px 0 0 %2px;line-height:165%;color:%3;\">")
                                       .arg(topMargin)
                                       .arg(leftMargin)
                                       .arg(quoteColor);
                    ++emittedParaCount;
                }
                break;
            case MD_BLOCK_TABLE:
                closeOpenListParagraph();
                targetBuf() += QStringLiteral("<table width=\"100%\" cellspacing=\"0\" cellpadding=\"6\" style=\"border-collapse:collapse;border:1px solid %1;\">").arg(borderCol);
                break;
            case MD_BLOCK_THEAD:
                if (collectingTopTable) inTableHead = true;
                break;
            case MD_BLOCK_TBODY:
                if (collectingTopTable) inTableHead = false;
                break;
            case MD_BLOCK_TR:
                htmlBuf += QStringLiteral("<tr>");
                if (collectingTopTable) {
                    currentTableRow.clear();
                    currentTableCol = 0;
                }
                break;
            case MD_BLOCK_TH: {
                auto *td = static_cast<MD_BLOCK_TD_DETAIL *>(detail);
                const QString align = alignToString(td ? td->align : MD_ALIGN_DEFAULT);
                htmlBuf += QStringLiteral("<th align=\"%1\" style=\"background:%2;border:1px solid %3;color:%4;font-weight:600;\">")
                               .arg(align, thBg, borderCol, hColor);
                if (collectingTopTable) {
                    inTableCell = true;
                    inTableHeadCell = true;
                    currentCellAlign = align;
                    cellHtmlBuf.clear();
                    while (tableAlignments.size() <= currentTableCol) {
                        tableAlignments.append(QStringLiteral("left"));
                    }
                    tableAlignments[currentTableCol] = align;
                }
                break;
            }
            case MD_BLOCK_TD: {
                auto *td = static_cast<MD_BLOCK_TD_DETAIL *>(detail);
                const QString align = alignToString(td ? td->align : MD_ALIGN_DEFAULT);
                htmlBuf += QStringLiteral("<td align=\"%1\" style=\"border:1px solid %2;color:%3;\">")
                               .arg(align, borderCol, bodyColor);
                if (collectingTopTable) {
                    inTableCell = true;
                    inTableHeadCell = false;
                    currentCellAlign = align;
                    cellHtmlBuf.clear();
                    if (currentTableCol >= tableAlignments.size()) {
                        tableAlignments.append(align);
                    }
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
                blocks.append(QVariantMap{{QStringLiteral("kind"), QStringLiteral("rule")}});
            } else if (topKind == QLatin1String("code")) {
                rawCode.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
                if (rawCode.endsWith(QLatin1Char('\n'))) rawCode.chop(1);
                const QString normLang = SyntaxHighlighter::normalizeLanguage(codeLang);
                if (normLang == QLatin1String("diff")) {
                    blocks.append(buildDiffBlock(rawCode, codeLang, dark));
                } else {
                    blocks.append(QVariantMap{
                        {QStringLiteral("kind"), QStringLiteral("code")},
                        {QStringLiteral("language"), codeLang.isEmpty() ? QStringLiteral("text") : codeLang},
                        {QStringLiteral("rawCode"), rawCode},
                        {QStringLiteral("html"), SyntaxHighlighter::highlightToHtml(rawCode, codeLang, dark)},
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
                    });
                }
            } else if (topKind == QLatin1String("table")) {
                htmlBuf += QStringLiteral("</table>");
                blocks.append(QVariantMap{
                    {QStringLiteral("kind"), QStringLiteral("table")},
                    {QStringLiteral("html"), htmlBuf},
                    {QStringLiteral("headers"), tableHeaders},
                    {QStringLiteral("rows"), tableRows},
                    {QStringLiteral("alignments"), tableAlignments},
                });
                collectingTopTable = false;
            } else if (topKind == QLatin1String("list")) {
                if (!listStack.isEmpty()) listStack.removeLast();
                emitHtmlBlock(QStringLiteral("list"), QStringLiteral("</div>"));
            } else if (topKind == QLatin1String("quote")) {
                if (blockHasContent || pendingBlocks.isEmpty()) {
                    htmlBuf += QStringLiteral("</div>");
                    QString calloutType;
                    QString calloutTitle;
                    QVariantMap quoteBlock{{QStringLiteral("kind"), QStringLiteral("quote")}};
                    if (extractQuoteCallout(htmlBuf, calloutType, calloutTitle)) {
                        quoteBlock.insert(QStringLiteral("calloutType"), calloutType);
                        quoteBlock.insert(QStringLiteral("calloutTitle"), calloutTitle);
                    }
                    quoteBlock.insert(QStringLiteral("html"), htmlBuf);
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
                htmlBuf += QStringLiteral("</tr>");
                if (collectingTopTable && !inTableHead && !currentTableRow.isEmpty()) {
                    tableRows.append(QVariant(currentTableRow));
                }
                currentTableRow.clear();
                break;
            case MD_BLOCK_TH:
                if (collectingTopTable && inTableCell) {
                    htmlBuf += cellHtmlBuf;
                    const QString cellRich = QStringLiteral("<p style=\"margin:0;line-height:145%;color:%1;font-weight:600;\" align=\"%2\">%3</p>")
                                                 .arg(hColor, currentCellAlign, cellHtmlBuf);
                    tableHeaders.append(cellRich);
                    cellHtmlBuf.clear();
                    inTableCell = false;
                    inTableHeadCell = false;
                    ++currentTableCol;
                }
                htmlBuf += QStringLiteral("</th>");
                break;
            case MD_BLOCK_TD:
                if (collectingTopTable && inTableCell) {
                    htmlBuf += cellHtmlBuf;
                    const QString cellRich = QStringLiteral("<p style=\"margin:0;line-height:150%;color:%1;\" align=\"%2\">%3</p>")
                                                 .arg(bodyColor, currentCellAlign, cellHtmlBuf);
                    currentTableRow.append(cellRich);
                    cellHtmlBuf.clear();
                    inTableCell = false;
                    ++currentTableCol;
                }
                htmlBuf += QStringLiteral("</td>");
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
            openHtml = QStringLiteral("<strong style=\"font-weight:600;color:%1;\">").arg(strongColor);
            closeHtml = QStringLiteral("</strong>");
            break;
        case MD_SPAN_EM:
            openHtml = QStringLiteral("<i>");
            closeHtml = QStringLiteral("</i>");
            break;
        case MD_SPAN_DEL:
            openHtml = QStringLiteral("<s>");
            closeHtml = QStringLiteral("</s>");
            break;
        case MD_SPAN_CODE:
            inInlineCode = true;
            openHtml = QStringLiteral("<span style=\"font-family:'Monaspace Xenon NF','Cascadia Mono','Consolas',monospace;background-color:%1;color:%2;\">&nbsp;")
                           .arg(codeBg, codeFg);
            closeHtml = QStringLiteral("&nbsp;</span>");
            break;
        case MD_SPAN_A: {
            auto *ad = static_cast<MD_SPAN_A_DETAIL *>(detail);
            QString rawHref = ad ? attrToString(ad->href).trimmed() : QString();
            if (ad && ad->is_autolink && rawHref.startsWith(QLatin1String("www."), Qt::CaseInsensitive)) {
                rawHref.prepend(QStringLiteral("https://"));
            }
            const QString href = rawHref.toHtmlEscaped();
            openHtml = QStringLiteral("<a href=\"%1\" style=\"color:%2;text-decoration:underline;\">").arg(href, linkColor);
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
        case MD_SPAN_EM: targetBuf() += QStringLiteral("</i>"); break;
        case MD_SPAN_DEL: targetBuf() += QStringLiteral("</s>"); break;
        case MD_SPAN_CODE: inInlineCode = false; targetBuf() += QStringLiteral("&nbsp;</span>"); break;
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
                imageAlt += (type == MD_TEXT_ENTITY) ? decodeBasicEntity(s) : s;
            }
            return 0;
        }

        if (type == MD_TEXT_SOFTBR) {
            if (inCodeBlock) {
                if (depth == 1) rawCode += QLatin1Char('\n');
                else targetBuf() += QLatin1Char('\n');
            } else if (!(inTopParagraph() && !paragraphHasContent && !inInlineCode)) {
                targetBuf() += QLatin1Char(' ');
            }
            return 0;
        }
        if (type == MD_TEXT_BR) {
            if (inCodeBlock) {
                if (depth == 1) rawCode += QLatin1Char('\n');
                else targetBuf() += QLatin1Char('\n');
            } else {
                targetBuf() += QStringLiteral("<br/>");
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
            targetBuf() += s;
            markContent();
            return 0;
        }
        targetBuf() += inInlineCode ? escapeInlineCodeText(s) : s.toHtmlEscaped();
        if (inInlineCode || !s.trimmed().isEmpty()) markContent();
        return 0;
    }
};

} // namespace

QString MarkdownRenderer::detectLanguageFromPath(const QString &filePath)
{
    return SyntaxHighlighter::detectLanguageFromPath(filePath);
}

QString MarkdownRenderer::highlightCodeToHtml(const QString &code, const QString &language, bool dark)
{
    return SyntaxHighlighter::highlightToHtml(code, language, dark);
}

QVariantList MarkdownRenderer::parseMarkdownBlocks(const QString &markdown, bool dark, const QString &baseDir)
{
    if (markdown.isEmpty()) return QVariantList{};

    const QByteArray utf8 = markdown.toUtf8();
    Md4cCollector collector(dark, baseDir);

    MD_PARSER parser{};
    parser.abi_version = 0;
    parser.flags = MD_DIALECT_GITHUB | MD_FLAG_NOHTMLBLOCKS | MD_FLAG_NOHTMLSPANS;
    parser.enter_block = [](MD_BLOCKTYPE t, void *d, void *u) {
        return static_cast<Md4cCollector *>(u)->onEnterBlock(t, d);
    };
    parser.leave_block = [](MD_BLOCKTYPE t, void *d, void *u) {
        return static_cast<Md4cCollector *>(u)->onLeaveBlock(t, d);
    };
    parser.enter_span = [](MD_SPANTYPE t, void *d, void *u) {
        return static_cast<Md4cCollector *>(u)->onEnterSpan(t, d);
    };
    parser.leave_span = [](MD_SPANTYPE t, void *d, void *u) {
        return static_cast<Md4cCollector *>(u)->onLeaveSpan(t, d);
    };
    parser.text = [](MD_TEXTTYPE t, const MD_CHAR *txt, MD_SIZE sz, void *u) {
        return static_cast<Md4cCollector *>(u)->onText(t, txt, sz);
    };

    md_parse(utf8.constData(), static_cast<MD_SIZE>(utf8.size()), &parser, &collector);
    return collector.blocks;
}

QVariantList MarkdownRenderer::renderSourceCodeBlocks(const QString &filePath, const QString &content, bool dark)
{
    const QString lang = SyntaxHighlighter::detectLanguageFromPath(filePath);
    const QString clean = QString(content).replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    if (lang == QLatin1String("diff")) {
        return QVariantList{buildDiffBlock(clean, lang, dark, true)};
    }
    return QVariantList{
        QVariantMap{
            {QStringLiteral("kind"), QStringLiteral("code")},
            {QStringLiteral("language"), lang.isEmpty() ? QStringLiteral("text") : lang},
            {QStringLiteral("rawCode"), clean},
            {QStringLiteral("html"), SyntaxHighlighter::highlightToHtml(clean, lang, dark)},
            {QStringLiteral("fullFile"), true},
        },
    };
}

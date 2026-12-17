#include "markdown_renderer.h"
#include "syntax_highlighter.h"

#include <md4c.h>

#include <QByteArray>
#include <QDir>
#include <QFileInfo>
#include <QList>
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
 * SAX state collector for md4c (CommonMark + GFM tables, task lists, strikethrough).
 * Splits Markdown images out of top-level paragraphs into standalone "image" blocks
 * so QML renders them natively without breaking RichText TextEdit layout.
 */
struct Md4cCollector {
    struct OpenSpan {
        MD_SPANTYPE type;
        QString openHtml;
        QString closeHtml;
    };

    bool dark = false;
    const QString &baseDir;
    QVariantList blocks;

    QString hColor, bodyColor, quoteColor, strongColor, codeBg, codeFg, linkColor, borderCol, thBg;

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
    QList<int> listOrderedCounters; // -1 = unordered, >=1 = ordered counter
    QList<OpenSpan> openSpans;
    QVariantList pendingBlocks;

    // Active MD_SPAN_IMG capture state; nested spans inside alt text accumulate as plain text.
    int imageDepth = 0;
    QString imageRawSrc;
    QString imageTitle;
    QString imageAlt;

    Md4cCollector(bool isDark, const QString &docBaseDir)
        : dark(isDark)
        , baseDir(docBaseDir)
        , hColor(isDark ? QStringLiteral("#F8FAFC") : QStringLiteral("#111827"))
        , bodyColor(isDark ? QStringLiteral("#D8E1EE") : QStringLiteral("#374151"))
        , quoteColor(isDark ? QStringLiteral("#A9BAD2") : QStringLiteral("#4B5563"))
        , strongColor(isDark ? QStringLiteral("#F8FAFC") : QStringLiteral("#111827"))
        , codeBg(isDark ? QStringLiteral("#1E2533") : QStringLiteral("#EEF2F7"))
        , codeFg(isDark ? QStringLiteral("#93C5FD") : QStringLiteral("#1E40AF"))
        , linkColor(isDark ? QStringLiteral("#60A5FA") : QStringLiteral("#2563EB"))
        , borderCol(isDark ? QStringLiteral("#2D3748") : QStringLiteral("#D1D5DB"))
        , thBg(isDark ? QStringLiteral("#1A2230") : QStringLiteral("#F3F4F6"))
    {
    }

    static QString attrToString(const MD_ATTRIBUTE &a)
    {
        return (!a.text || a.size == 0) ? QString() : QString::fromUtf8(a.text, static_cast<int>(a.size));
    }

    bool inTopParagraph() const { return topKind == QLatin1String("paragraph") && depth == 1; }

    void markContent()
    {
        blockHasContent = true;
        if (inTopParagraph()) paragraphHasContent = true;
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
                emitHtmlBlock(QStringLiteral("paragraph"), QStringLiteral("</span>"));
            }
            blocks.append(imgBlock);
            htmlBuf = QStringLiteral("<span style=\"color:%1;\">").arg(bodyColor);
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
            openSpans.clear();
            pendingBlocks.clear();
            switch (type) {
            case MD_BLOCK_H: {
                topKind = QStringLiteral("heading");
                auto *hd = static_cast<MD_BLOCK_H_DETAIL *>(detail);
                headingLevel = hd ? qBound(1, static_cast<int>(hd->level), 4) : 1;
                htmlBuf += QStringLiteral("<span style=\"color:%1;\">").arg(hColor);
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
                listOrderedCounters.push_back(-1);
                htmlBuf += QStringLiteral("<div style=\"color:%1;line-height:1.6;\">").arg(bodyColor);
                break;
            case MD_BLOCK_OL: {
                topKind = QStringLiteral("list");
                auto *od = static_cast<MD_BLOCK_OL_DETAIL *>(detail);
                listOrderedCounters.push_back(od ? static_cast<int>(od->start) : 1);
                htmlBuf += QStringLiteral("<div style=\"color:%1;line-height:1.6;\">").arg(bodyColor);
                break;
            }
            case MD_BLOCK_TABLE:
                topKind = QStringLiteral("table");
                htmlBuf += QStringLiteral("<table width=\"100%\" cellspacing=\"0\" cellpadding=\"6\" style=\"border-collapse:collapse;border:1px solid %1;\">").arg(borderCol);
                break;
            case MD_BLOCK_HR:
                topKind = QStringLiteral("rule");
                break;
            default:
                topKind = QStringLiteral("paragraph");
                htmlBuf += QStringLiteral("<span style=\"color:%1;\">").arg(bodyColor);
                break;
            }
        } else {
            switch (type) {
            case MD_BLOCK_CODE: inCodeBlock = true; htmlBuf += QStringLiteral("<pre style=\"margin:4px 0;\">"); break;
            case MD_BLOCK_UL: listOrderedCounters.push_back(-1); htmlBuf += QStringLiteral("<div style=\"margin-left:14px;\">"); break;
            case MD_BLOCK_OL: {
                auto *od = static_cast<MD_BLOCK_OL_DETAIL *>(detail);
                listOrderedCounters.push_back(od ? static_cast<int>(od->start) : 1);
                htmlBuf += QStringLiteral("<div style=\"margin-left:14px;\">");
                break;
            }
            case MD_BLOCK_LI: {
                auto *ld = static_cast<MD_BLOCK_LI_DETAIL *>(detail);
                QString marker = QStringLiteral("&bull;");
                if (ld && ld->is_task) {
                    marker = (ld->task_mark == 'x' || ld->task_mark == 'X') ? QStringLiteral("[x]") : QStringLiteral("[ ]");
                } else if (!listOrderedCounters.isEmpty() && listOrderedCounters.last() >= 0) {
                    marker = QStringLiteral("%1.").arg(listOrderedCounters.last()++);
                }
                htmlBuf += QStringLiteral("<p style=\"margin:2px 0;\"><span style=\"opacity:0.65;\">%1</span>&nbsp;&nbsp;").arg(marker);
                break;
            }
            case MD_BLOCK_P:
                if (topKind == QLatin1String("quote")) htmlBuf += QStringLiteral("<p style=\"margin:3px 0;\">");
                break;
            case MD_BLOCK_TABLE:
                htmlBuf += QStringLiteral("<table width=\"100%\" cellspacing=\"0\" cellpadding=\"6\" style=\"border-collapse:collapse;border:1px solid %1;\">").arg(borderCol);
                break;
            case MD_BLOCK_TR: htmlBuf += QStringLiteral("<tr>"); break;
            case MD_BLOCK_TH:
                htmlBuf += QStringLiteral("<th align=\"left\" style=\"background:%1;border:1px solid %2;color:%3;font-weight:600;\">")
                               .arg(thBg, borderCol, hColor);
                break;
            case MD_BLOCK_TD:
                htmlBuf += QStringLiteral("<td style=\"border:1px solid %1;color:%2;\">").arg(borderCol, bodyColor);
                break;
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
                if (rawCode.endsWith(QLatin1Char('\n'))) rawCode.chop(1);
                blocks.append(QVariantMap{
                    {QStringLiteral("kind"), QStringLiteral("code")},
                    {QStringLiteral("language"), codeLang.isEmpty() ? QStringLiteral("text") : codeLang},
                    {QStringLiteral("rawCode"), rawCode},
                    {QStringLiteral("html"), SyntaxHighlighter::highlightToHtml(rawCode, codeLang, dark)},
                });
                inCodeBlock = false;
            } else if (topKind == QLatin1String("heading")) {
                if (blockHasContent || pendingBlocks.isEmpty()) {
                    htmlBuf += QStringLiteral("</span>");
                    blocks.append(QVariantMap{
                        {QStringLiteral("kind"), QStringLiteral("heading")},
                        {QStringLiteral("level"), headingLevel},
                        {QStringLiteral("html"), htmlBuf},
                    });
                }
            } else if (topKind == QLatin1String("table")) {
                emitHtmlBlock(QStringLiteral("table"), QStringLiteral("</table>"));
            } else if (topKind == QLatin1String("list")) {
                if (!listOrderedCounters.isEmpty()) listOrderedCounters.removeLast();
                emitHtmlBlock(QStringLiteral("list"), QStringLiteral("</div>"));
            } else if (topKind == QLatin1String("quote")) {
                if (blockHasContent || pendingBlocks.isEmpty()) emitHtmlBlock(QStringLiteral("quote"), QStringLiteral("</div>"));
            } else if (paragraphHasContent) {
                emitHtmlBlock(QStringLiteral("paragraph"), QStringLiteral("</span>"));
            }
            for (const QVariant &pb : pendingBlocks) blocks.append(pb);
            pendingBlocks.clear();
            openSpans.clear();
            topKind.clear();
        } else {
            switch (type) {
            case MD_BLOCK_CODE: inCodeBlock = false; htmlBuf += QStringLiteral("</pre>"); break;
            case MD_BLOCK_UL:
            case MD_BLOCK_OL:
                if (!listOrderedCounters.isEmpty()) listOrderedCounters.removeLast();
                htmlBuf += QStringLiteral("</div>");
                break;
            case MD_BLOCK_LI: htmlBuf += QStringLiteral("</p>"); break;
            case MD_BLOCK_P:
                if (topKind == QLatin1String("quote")) htmlBuf += QStringLiteral("</p>");
                break;
            case MD_BLOCK_TABLE: htmlBuf += QStringLiteral("</table>"); break;
            case MD_BLOCK_TR: htmlBuf += QStringLiteral("</tr>"); break;
            case MD_BLOCK_TH: htmlBuf += QStringLiteral("</th>"); break;
            case MD_BLOCK_TD: htmlBuf += QStringLiteral("</td>"); break;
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

        QString openHtml;
        QString closeHtml;
        switch (type) {
        case MD_SPAN_STRONG:
            openHtml = QStringLiteral("<strong style=\"font-weight:600;color:%1;\">").arg(strongColor);
            closeHtml = QStringLiteral("</strong>");
            break;
        case MD_SPAN_EM: openHtml = QStringLiteral("<i>"); closeHtml = QStringLiteral("</i>"); break;
        case MD_SPAN_DEL: openHtml = QStringLiteral("<s>"); closeHtml = QStringLiteral("</s>"); break;
        case MD_SPAN_CODE:
            inInlineCode = true;
            openHtml = QStringLiteral("<span style=\"font-family:'Monaspace Xenon NF','Cascadia Mono','Consolas',monospace;background:%1;color:%2;\">&nbsp;")
                           .arg(codeBg, codeFg);
            closeHtml = QStringLiteral("&nbsp;</span>");
            break;
        case MD_SPAN_A: {
            auto *ad = static_cast<MD_SPAN_A_DETAIL *>(detail);
            const QString href = ad ? attrToString(ad->href).toHtmlEscaped() : QString();
            openHtml = QStringLiteral("<a href=\"%1\" style=\"color:%2;text-decoration:none;\">").arg(href, linkColor);
            closeHtml = QStringLiteral("</a>");
            break;
        }
        default: return 0;
        }
        htmlBuf += openHtml;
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
        case MD_SPAN_STRONG: htmlBuf += QStringLiteral("</strong>"); break;
        case MD_SPAN_EM: htmlBuf += QStringLiteral("</i>"); break;
        case MD_SPAN_DEL: htmlBuf += QStringLiteral("</s>"); break;
        case MD_SPAN_CODE: inInlineCode = false; htmlBuf += QStringLiteral("&nbsp;</span>"); break;
        case MD_SPAN_A: htmlBuf += QStringLiteral("</a>"); break;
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
                else htmlBuf += QLatin1Char('\n');
            } else if (!(inTopParagraph() && !paragraphHasContent && !inInlineCode)) {
                htmlBuf += QLatin1Char(' ');
            }
            return 0;
        }
        if (type == MD_TEXT_BR) {
            if (inCodeBlock) {
                if (depth == 1) rawCode += QLatin1Char('\n');
                else htmlBuf += QLatin1Char('\n');
            } else {
                htmlBuf += QStringLiteral("<br/>");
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
        if (inTopParagraph() && !paragraphHasContent && !inInlineCode && paragraphSplitByImage) {
            qsizetype firstNonSpace = 0;
            while (firstNonSpace < s.size() && s[firstNonSpace].isSpace()) ++firstNonSpace;
            if (firstNonSpace == s.size()) return 0;
            if (firstNonSpace > 0) s = s.mid(firstNonSpace);
        }
        if (type == MD_TEXT_ENTITY) {
            htmlBuf += s;
            markContent();
            return 0;
        }
        htmlBuf += s.toHtmlEscaped();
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

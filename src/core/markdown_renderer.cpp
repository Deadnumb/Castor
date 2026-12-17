#include "markdown_renderer.h"

#include <md4c.h>

#include <QByteArray>
#include <QFileInfo>
#include <QSet>
#include <QVariantMap>

namespace {

struct SyntaxPalette {
    QString base;
    QString keyword;
    QString typeName;
    QString stringLit;
    QString numberLit;
    QString comment;
    QString preproc;
    QString funcName;
    QString diffAddBg;
    QString diffAddFg;
    QString diffDelBg;
    QString diffDelFg;
    QString diffHunkFg;
};

SyntaxPalette paletteFor(bool dark)
{
    if (dark) {
        return SyntaxPalette{
            QStringLiteral("#E2E8F0"),
            QStringLiteral("#C792EA"),
            QStringLiteral("#7DD3FC"),
            QStringLiteral("#A5E075"),
            QStringLiteral("#F78C6C"),
            QStringLiteral("#6B7A90"),
            QStringLiteral("#89DDFF"),
            QStringLiteral("#82AAFF"),
            QStringLiteral("rgba(34,197,94,0.16)"),
            QStringLiteral("#86EFAC"),
            QStringLiteral("rgba(239,68,68,0.16)"),
            QStringLiteral("#FCA5A5"),
            QStringLiteral("#7DD3FC"),
        };
    }
    return SyntaxPalette{
        QStringLiteral("#1F2937"),
        QStringLiteral("#7C3AED"),
        QStringLiteral("#0369A1"),
        QStringLiteral("#15803D"),
        QStringLiteral("#C2410C"),
        QStringLiteral("#6B7280"),
        QStringLiteral("#0E7490"),
        QStringLiteral("#1D4ED8"),
        QStringLiteral("#DCFCE7"),
        QStringLiteral("#166534"),
        QStringLiteral("#FEE2E2"),
        QStringLiteral("#991B1B"),
        QStringLiteral("#0369A1"),
    };
}

QString escapeHtml(const QString &s)
{
    QString out;
    out.reserve(s.size() + 16);
    for (const QChar ch : s) {
        if (ch == QLatin1Char('&')) out += QStringLiteral("&amp;");
        else if (ch == QLatin1Char('<')) out += QStringLiteral("&lt;");
        else if (ch == QLatin1Char('>')) out += QStringLiteral("&gt;");
        else if (ch == QLatin1Char('"')) out += QStringLiteral("&quot;");
        else out += ch;
    }
    return out;
}

QString wrapSpan(const QString &text, const QString &color, bool italic = false)
{
    if (text.isEmpty()) return QString();
    if (italic) {
        return QStringLiteral("<span style=\"color:%1;font-style:italic;\">%2</span>").arg(color, escapeHtml(text));
    }
    return QStringLiteral("<span style=\"color:%1;\">%2</span>").arg(color, escapeHtml(text));
}

QString normalizeLang(const QString &raw)
{
    const QString l = raw.trimmed().toLower();
    if (l == QLatin1String("c++") || l == QLatin1String("cxx") || l == QLatin1String("cc") ||
        l == QLatin1String("hpp") || l == QLatin1String("hh") || l == QLatin1String("h") || l == QLatin1String("c")) {
        return QStringLiteral("cpp");
    }
    if (l == QLatin1String("ts") || l == QLatin1String("tsx") || l == QLatin1String("js") ||
        l == QLatin1String("jsx") || l == QLatin1String("javascript") || l == QLatin1String("typescript")) {
        return QStringLiteral("ts");
    }
    if (l == QLatin1String("py") || l == QLatin1String("python")) return QStringLiteral("python");
    if (l == QLatin1String("rs") || l == QLatin1String("rust")) return QStringLiteral("rust");
    if (l == QLatin1String("ps1") || l == QLatin1String("pwsh") || l == QLatin1String("powershell")) return QStringLiteral("powershell");
    if (l == QLatin1String("sh") || l == QLatin1String("bash") || l == QLatin1String("zsh") || l == QLatin1String("shell")) return QStringLiteral("bash");
    if (l == QLatin1String("qml")) return QStringLiteral("qml");
    if (l == QLatin1String("json") || l == QLatin1String("jsonc")) return QStringLiteral("json");
    if (l == QLatin1String("lua") || l == QLatin1String("xmake")) return QStringLiteral("lua");
    if (l == QLatin1String("diff") || l == QLatin1String("patch")) return QStringLiteral("diff");
    if (l == QLatin1String("go") || l == QLatin1String("golang")) return QStringLiteral("go");
    if (l == QLatin1String("yaml") || l == QLatin1String("yml") || l == QLatin1String("toml")) return QStringLiteral("yaml");
    return l;
}

const QSet<QString> &keywordsFor(const QString &lang)
{
    static const QSet<QString> kCpp = {
        QStringLiteral("alignas"), QStringLiteral("alignof"), QStringLiteral("auto"), QStringLiteral("bool"),
        QStringLiteral("break"), QStringLiteral("case"), QStringLiteral("catch"), QStringLiteral("char"),
        QStringLiteral("class"), QStringLiteral("const"), QStringLiteral("constexpr"), QStringLiteral("continue"),
        QStringLiteral("default"), QStringLiteral("delete"), QStringLiteral("do"), QStringLiteral("double"),
        QStringLiteral("else"), QStringLiteral("enum"), QStringLiteral("explicit"), QStringLiteral("extern"),
        QStringLiteral("false"), QStringLiteral("float"), QStringLiteral("for"), QStringLiteral("friend"),
        QStringLiteral("if"), QStringLiteral("inline"), QStringLiteral("int"), QStringLiteral("long"),
        QStringLiteral("mutable"), QStringLiteral("namespace"), QStringLiteral("new"), QStringLiteral("noexcept"),
        QStringLiteral("nullptr"), QStringLiteral("operator"), QStringLiteral("override"), QStringLiteral("private"),
        QStringLiteral("protected"), QStringLiteral("public"), QStringLiteral("return"), QStringLiteral("short"),
        QStringLiteral("signed"), QStringLiteral("sizeof"), QStringLiteral("static"), QStringLiteral("static_cast"),
        QStringLiteral("reinterpret_cast"), QStringLiteral("const_cast"), QStringLiteral("struct"), QStringLiteral("switch"),
        QStringLiteral("template"), QStringLiteral("this"), QStringLiteral("throw"), QStringLiteral("true"),
        QStringLiteral("try"), QStringLiteral("typedef"), QStringLiteral("typename"), QStringLiteral("union"),
        QStringLiteral("unsigned"), QStringLiteral("using"), QStringLiteral("virtual"), QStringLiteral("void"),
        QStringLiteral("volatile"), QStringLiteral("while"), QStringLiteral("signals"), QStringLiteral("slots"),
        QStringLiteral("emit"), QStringLiteral("Q_OBJECT"), QStringLiteral("Q_PROPERTY"), QStringLiteral("Q_INVOKABLE"),
    };
    static const QSet<QString> kTsQml = {
        QStringLiteral("import"), QStringLiteral("export"), QStringLiteral("from"), QStringLiteral("as"),
        QStringLiteral("function"), QStringLiteral("const"), QStringLiteral("let"), QStringLiteral("var"),
        QStringLiteral("return"), QStringLiteral("if"), QStringLiteral("else"), QStringLiteral("for"),
        QStringLiteral("while"), QStringLiteral("switch"), QStringLiteral("case"), QStringLiteral("break"),
        QStringLiteral("continue"), QStringLiteral("new"), QStringLiteral("class"), QStringLiteral("extends"),
        QStringLiteral("interface"), QStringLiteral("type"), QStringLiteral("enum"), QStringLiteral("async"),
        QStringLiteral("await"), QStringLiteral("try"), QStringLiteral("catch"), QStringLiteral("finally"),
        QStringLiteral("throw"), QStringLiteral("true"), QStringLiteral("false"), QStringLiteral("null"),
        QStringLiteral("undefined"), QStringLiteral("this"), QStringLiteral("readonly"), QStringLiteral("property"),
        QStringLiteral("signal"), QStringLiteral("required"), QStringLiteral("default"), QStringLiteral("pragma"),
        QStringLiteral("Component"), QStringLiteral("Qt"),
    };
    static const QSet<QString> kPython = {
        QStringLiteral("and"), QStringLiteral("as"), QStringLiteral("assert"), QStringLiteral("async"),
        QStringLiteral("await"), QStringLiteral("break"), QStringLiteral("class"), QStringLiteral("continue"),
        QStringLiteral("def"), QStringLiteral("del"), QStringLiteral("elif"), QStringLiteral("else"),
        QStringLiteral("except"), QStringLiteral("False"), QStringLiteral("finally"), QStringLiteral("for"),
        QStringLiteral("from"), QStringLiteral("global"), QStringLiteral("if"), QStringLiteral("import"),
        QStringLiteral("in"), QStringLiteral("is"), QStringLiteral("lambda"), QStringLiteral("None"),
        QStringLiteral("nonlocal"), QStringLiteral("not"), QStringLiteral("or"), QStringLiteral("pass"),
        QStringLiteral("raise"), QStringLiteral("return"), QStringLiteral("True"), QStringLiteral("try"),
        QStringLiteral("while"), QStringLiteral("with"), QStringLiteral("yield"),
    };
    static const QSet<QString> kRustGo = {
        QStringLiteral("fn"), QStringLiteral("func"), QStringLiteral("let"), QStringLiteral("mut"),
        QStringLiteral("pub"), QStringLiteral("struct"), QStringLiteral("enum"), QStringLiteral("impl"),
        QStringLiteral("trait"), QStringLiteral("match"), QStringLiteral("if"), QStringLiteral("else"),
        QStringLiteral("for"), QStringLiteral("while"), QStringLiteral("loop"), QStringLiteral("return"),
        QStringLiteral("use"), QStringLiteral("mod"), QStringLiteral("package"), QStringLiteral("import"),
        QStringLiteral("defer"), QStringLiteral("go"), QStringLiteral("chan"), QStringLiteral("select"),
        QStringLiteral("async"), QStringLiteral("await"), QStringLiteral("true"), QStringLiteral("false"),
        QStringLiteral("self"), QStringLiteral("Self"), QStringLiteral("const"), QStringLiteral("type"),
        QStringLiteral("interface"), QStringLiteral("var"), QStringLiteral("nil"), QStringLiteral("Some"),
        QStringLiteral("None"), QStringLiteral("Ok"), QStringLiteral("Err"),
    };
    static const QSet<QString> kShell = {
        QStringLiteral("if"), QStringLiteral("then"), QStringLiteral("else"), QStringLiteral("elif"),
        QStringLiteral("fi"), QStringLiteral("for"), QStringLiteral("in"), QStringLiteral("do"),
        QStringLiteral("done"), QStringLiteral("while"), QStringLiteral("case"), QStringLiteral("esac"),
        QStringLiteral("function"), QStringLiteral("return"), QStringLiteral("export"), QStringLiteral("local"),
        QStringLiteral("try"), QStringLiteral("catch"), QStringLiteral("finally"), QStringLiteral("param"),
        QStringLiteral("foreach"), QStringLiteral("switch"), QStringLiteral("exit"), QStringLiteral("true"),
        QStringLiteral("false"), QStringLiteral("echo"), QStringLiteral("cd"), QStringLiteral("git"),
        QStringLiteral("xmake"), QStringLiteral("python"),
    };
    static const QSet<QString> kLua = {
        QStringLiteral("and"), QStringLiteral("break"), QStringLiteral("do"), QStringLiteral("else"),
        QStringLiteral("elseif"), QStringLiteral("end"), QStringLiteral("false"), QStringLiteral("for"),
        QStringLiteral("function"), QStringLiteral("if"), QStringLiteral("in"), QStringLiteral("local"),
        QStringLiteral("nil"), QStringLiteral("not"), QStringLiteral("or"), QStringLiteral("repeat"),
        QStringLiteral("return"), QStringLiteral("then"), QStringLiteral("true"), QStringLiteral("until"),
        QStringLiteral("while"), QStringLiteral("target"), QStringLiteral("target_end"), QStringLiteral("task"),
        QStringLiteral("task_end"), QStringLiteral("add_files"), QStringLiteral("add_frameworks"),
    };
    static const QSet<QString> kEmpty;

    if (lang == QLatin1String("cpp")) return kCpp;
    if (lang == QLatin1String("ts") || lang == QLatin1String("qml")) return kTsQml;
    if (lang == QLatin1String("python")) return kPython;
    if (lang == QLatin1String("rust") || lang == QLatin1String("go")) return kRustGo;
    if (lang == QLatin1String("powershell") || lang == QLatin1String("bash")) return kShell;
    if (lang == QLatin1String("lua")) return kLua;
    return kEmpty;
}

bool isIdentStart(QChar c) { return c.isLetter() || c == QLatin1Char('_'); }
bool isIdentPart(QChar c) { return c.isLetterOrNumber() || c == QLatin1Char('_'); }

bool isLikelyTypeName(const QString &word)
{
    if (word.size() < 2) return false;
    if (word.startsWith(QLatin1Char('Q')) && word[1].isUpper()) return true;
    if (word[0].isUpper()) {
        for (int i = 1; i < word.size(); ++i) {
            if (word[i].isLower()) return true;
        }
    }
    static const QSet<QString> kBuiltinTypes = {
        QStringLiteral("size_t"), QStringLiteral("uint8_t"), QStringLiteral("uint16_t"),
        QStringLiteral("uint32_t"), QStringLiteral("uint64_t"), QStringLiteral("int32_t"),
        QStringLiteral("int64_t"), QStringLiteral("string"), QStringLiteral("number"),
        QStringLiteral("boolean"), QStringLiteral("any"), QStringLiteral("unknown"),
        QStringLiteral("std"), QStringLiteral("qreal"), QStringLiteral("quint16"),
        QStringLiteral("quintptr"), QStringLiteral("qintptr"), QStringLiteral("HWND"),
        QStringLiteral("HANDLE"), QStringLiteral("DWORD"), QStringLiteral("HPCON"),
    };
    return kBuiltinTypes.contains(word);
}

QString highlightDiff(const QString &code, const SyntaxPalette &pal)
{
    const QStringList lines = code.split(QLatin1Char('\n'));
    QString out;
    out.reserve(code.size() * 2);
    for (int i = 0; i < lines.size(); ++i) {
        const QString &line = lines[i];
        if (line.startsWith(QStringLiteral("@@"))) {
            out += wrapSpan(line, pal.diffHunkFg);
        } else if (line.startsWith(QLatin1Char('+')) && !line.startsWith(QStringLiteral("+++"))) {
            out += QStringLiteral("<span style=\"background:%1;color:%2;\">%3</span>")
                       .arg(pal.diffAddBg, pal.diffAddFg, escapeHtml(line));
        } else if (line.startsWith(QLatin1Char('-')) && !line.startsWith(QStringLiteral("---"))) {
            out += QStringLiteral("<span style=\"background:%1;color:%2;\">%3</span>")
                       .arg(pal.diffDelBg, pal.diffDelFg, escapeHtml(line));
        } else {
            out += escapeHtml(line);
        }
        if (i + 1 < lines.size()) out += QLatin1Char('\n');
    }
    return out;
}

// SAX state collector powered by official md4c (CommonMark + GFM tables/tasklists/strikethrough)
struct Md4cCollector {
    bool dark = false;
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

    int depth = 0;
    QString topKind;
    int headingLevel = 1;
    QString codeLang;
    QString rawCode;
    QString htmlBuf;
    bool inCodeBlock = false;
    bool inInlineCode = false;
    QList<int> listOrderedCounters; // -1 = unordered, >=1 = ordered counter

    explicit Md4cCollector(bool isDark)
        : dark(isDark)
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
        if (!a.text || a.size == 0) return QString();
        return QString::fromUtf8(a.text, static_cast<int>(a.size));
    }

    int onEnterBlock(MD_BLOCKTYPE type, void *detail)
    {
        if (type == MD_BLOCK_DOC) return 0;

        if (depth == 0) {
            htmlBuf.clear();
            rawCode.clear();
            codeLang.clear();
            inCodeBlock = false;
            switch (type) {
            case MD_BLOCK_H: {
                topKind = QStringLiteral("heading");
                auto *hd = static_cast<MD_BLOCK_H_DETAIL *>(detail);
                headingLevel = hd ? qBound(1, static_cast<int>(hd->level), 4) : 1;
                htmlBuf += QStringLiteral("<span style=\"color:%1;\">").arg(hColor);
                break;
            }
            case MD_BLOCK_P:
                topKind = QStringLiteral("paragraph");
                htmlBuf += QStringLiteral("<span style=\"color:%1;\">").arg(bodyColor);
                break;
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
            case MD_BLOCK_CODE:
                inCodeBlock = true;
                htmlBuf += QStringLiteral("<pre style=\"margin:4px 0;\">");
                break;
            case MD_BLOCK_UL:
                listOrderedCounters.push_back(-1);
                htmlBuf += QStringLiteral("<div style=\"margin-left:14px;\">");
                break;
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
            case MD_BLOCK_TR:
                htmlBuf += QStringLiteral("<tr>");
                break;
            case MD_BLOCK_TH:
                htmlBuf += QStringLiteral("<th align=\"left\" style=\"background:%1;border:1px solid %2;color:%3;font-weight:600;\">")
                               .arg(thBg, borderCol, hColor);
                break;
            case MD_BLOCK_TD:
                htmlBuf += QStringLiteral("<td style=\"border:1px solid %1;color:%2;\">").arg(borderCol, bodyColor);
                break;
            default:
                break;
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
                    {QStringLiteral("html"), MarkdownRenderer::highlightCodeToHtml(rawCode, codeLang, dark)},
                });
                inCodeBlock = false;
            } else if (topKind == QLatin1String("heading")) {
                htmlBuf += QStringLiteral("</span>");
                blocks.append(QVariantMap{
                    {QStringLiteral("kind"), QStringLiteral("heading")},
                    {QStringLiteral("level"), headingLevel},
                    {QStringLiteral("html"), htmlBuf},
                });
            } else if (topKind == QLatin1String("table")) {
                htmlBuf += QStringLiteral("</table>");
                blocks.append(QVariantMap{
                    {QStringLiteral("kind"), QStringLiteral("table")},
                    {QStringLiteral("html"), htmlBuf},
                });
            } else if (topKind == QLatin1String("list")) {
                if (!listOrderedCounters.isEmpty()) listOrderedCounters.removeLast();
                htmlBuf += QStringLiteral("</div>");
                blocks.append(QVariantMap{
                    {QStringLiteral("kind"), QStringLiteral("list")},
                    {QStringLiteral("html"), htmlBuf},
                });
            } else if (topKind == QLatin1String("quote")) {
                htmlBuf += QStringLiteral("</div>");
                blocks.append(QVariantMap{
                    {QStringLiteral("kind"), QStringLiteral("quote")},
                    {QStringLiteral("html"), htmlBuf},
                });
            } else {
                htmlBuf += QStringLiteral("</span>");
                blocks.append(QVariantMap{
                    {QStringLiteral("kind"), QStringLiteral("paragraph")},
                    {QStringLiteral("html"), htmlBuf},
                });
            }
            topKind.clear();
        } else {
            switch (type) {
            case MD_BLOCK_CODE:
                inCodeBlock = false;
                htmlBuf += QStringLiteral("</pre>");
                break;
            case MD_BLOCK_UL:
            case MD_BLOCK_OL:
                if (!listOrderedCounters.isEmpty()) listOrderedCounters.removeLast();
                htmlBuf += QStringLiteral("</div>");
                break;
            case MD_BLOCK_LI:
                htmlBuf += QStringLiteral("</p>");
                break;
            case MD_BLOCK_P:
                if (topKind == QLatin1String("quote")) htmlBuf += QStringLiteral("</p>");
                break;
            case MD_BLOCK_TR:
                htmlBuf += QStringLiteral("</tr>");
                break;
            case MD_BLOCK_TH:
                htmlBuf += QStringLiteral("</th>");
                break;
            case MD_BLOCK_TD:
                htmlBuf += QStringLiteral("</td>");
                break;
            default:
                break;
            }
        }
        return 0;
    }

    int onEnterSpan(MD_SPANTYPE type, void *detail)
    {
        switch (type) {
        case MD_SPAN_STRONG:
            htmlBuf += QStringLiteral("<strong style=\"font-weight:600;color:%1;\">").arg(strongColor);
            break;
        case MD_SPAN_EM:
            htmlBuf += QStringLiteral("<i>");
            break;
        case MD_SPAN_DEL:
            htmlBuf += QStringLiteral("<s>");
            break;
        case MD_SPAN_CODE:
            inInlineCode = true;
            htmlBuf += QStringLiteral("<span style=\"font-family:'Monaspace Xenon NF','Cascadia Mono','Consolas',monospace;background:%1;color:%2;\">&nbsp;")
                           .arg(codeBg, codeFg);
            break;
        case MD_SPAN_A: {
            auto *ad = static_cast<MD_SPAN_A_DETAIL *>(detail);
            const QString href = ad ? escapeHtml(attrToString(ad->href)) : QString();
            htmlBuf += QStringLiteral("<a href=\"%1\" style=\"color:%2;text-decoration:none;\">").arg(href, linkColor);
            break;
        }
        default:
            break;
        }
        return 0;
    }

    int onLeaveSpan(MD_SPANTYPE type, void *)
    {
        switch (type) {
        case MD_SPAN_STRONG: htmlBuf += QStringLiteral("</strong>"); break;
        case MD_SPAN_EM: htmlBuf += QStringLiteral("</i>"); break;
        case MD_SPAN_DEL: htmlBuf += QStringLiteral("</s>"); break;
        case MD_SPAN_CODE:
            inInlineCode = false;
            htmlBuf += QStringLiteral("&nbsp;</span>");
            break;
        case MD_SPAN_A: htmlBuf += QStringLiteral("</a>"); break;
        default: break;
        }
        return 0;
    }

    int onText(MD_TEXTTYPE type, const MD_CHAR *text, MD_SIZE size)
    {
        if (type == MD_TEXT_SOFTBR) {
            if (inCodeBlock && depth == 1) rawCode += QLatin1Char('\n');
            else htmlBuf += QLatin1Char(' ');
            return 0;
        }
        if (type == MD_TEXT_BR) {
            if (inCodeBlock && depth == 1) rawCode += QLatin1Char('\n');
            else htmlBuf += QStringLiteral("<br/>");
            return 0;
        }
        const QString s = QString::fromUtf8(text, static_cast<int>(size));
        if (inCodeBlock && depth == 1) {
            rawCode += s;
            return 0;
        }
        if (type == MD_TEXT_ENTITY) {
            htmlBuf += s; // Already a valid HTML entity from md4c
            return 0;
        }
        htmlBuf += escapeHtml(s);
        return 0;
    }
};

} // namespace

QString MarkdownRenderer::detectLanguageFromPath(const QString &filePath)
{
    const QFileInfo fi(filePath);
    const QString name = fi.fileName().toLower();
    if (name == QLatin1String("xmake.lua")) return QStringLiteral("lua");
    return normalizeLang(fi.suffix().toLower());
}

QString MarkdownRenderer::highlightCodeToHtml(const QString &code, const QString &language, bool dark)
{
    const SyntaxPalette pal = paletteFor(dark);
    const QString lang = normalizeLang(language);

    if (lang == QLatin1String("diff")) {
        return highlightDiff(code, pal);
    }

    const QSet<QString> &keywords = keywordsFor(lang);
    const bool hashComments = (lang == QLatin1String("python") || lang == QLatin1String("bash") ||
                               lang == QLatin1String("powershell") || lang == QLatin1String("yaml"));
    const bool dashComments = (lang == QLatin1String("lua"));
    const bool slashComments = !hashComments && !dashComments && lang != QLatin1String("json");
    const bool isJson = (lang == QLatin1String("json"));

    QString out;
    out.reserve(code.size() * 2);

    const qsizetype n = code.size();
    qsizetype i = 0;
    bool lineStart = true;

    while (i < n) {
        const QChar c = code[i];

        if (c == QLatin1Char('\n')) {
            out += QLatin1Char('\n');
            lineStart = true;
            ++i;
            continue;
        }

        if (c == QLatin1Char(' ') || c == QLatin1Char('\t') || c == QLatin1Char('\r')) {
            if (c != QLatin1Char('\r')) out += c;
            ++i;
            continue;
        }

        if (lang == QLatin1String("cpp") && lineStart && c == QLatin1Char('#')) {
            qsizetype j = i;
            while (j < n && code[j] != QLatin1Char('\n')) ++j;
            out += wrapSpan(code.mid(i, j - i), pal.preproc);
            i = j;
            lineStart = false;
            continue;
        }

        if ((slashComments && c == QLatin1Char('/') && i + 1 < n && code[i + 1] == QLatin1Char('/')) ||
            (hashComments && c == QLatin1Char('#')) ||
            (dashComments && c == QLatin1Char('-') && i + 1 < n && code[i + 1] == QLatin1Char('-'))) {
            qsizetype j = i;
            while (j < n && code[j] != QLatin1Char('\n')) ++j;
            out += wrapSpan(code.mid(i, j - i), pal.comment, true);
            i = j;
            lineStart = false;
            continue;
        }

        if (slashComments && c == QLatin1Char('/') && i + 1 < n && code[i + 1] == QLatin1Char('*')) {
            qsizetype j = i + 2;
            while (j + 1 < n && !(code[j] == QLatin1Char('*') && code[j + 1] == QLatin1Char('/'))) ++j;
            j = (j + 1 < n) ? j + 2 : n;
            out += wrapSpan(code.mid(i, j - i), pal.comment, true);
            i = j;
            lineStart = false;
            continue;
        }

        if (c == QLatin1Char('"') || c == QLatin1Char('\'') || c == QLatin1Char('`')) {
            const QChar quote = c;
            qsizetype j = i + 1;
            while (j < n) {
                if (code[j] == QLatin1Char('\\') && j + 1 < n) {
                    j += 2;
                    continue;
                }
                if (code[j] == quote) {
                    ++j;
                    break;
                }
                if (code[j] == QLatin1Char('\n') && quote != QLatin1Char('`')) {
                    break;
                }
                ++j;
            }
            bool jsonKey = false;
            if (isJson && quote == QLatin1Char('"')) {
                qsizetype k = j;
                while (k < n && (code[k] == QLatin1Char(' ') || code[k] == QLatin1Char('\t'))) ++k;
                if (k < n && code[k] == QLatin1Char(':')) jsonKey = true;
            }
            out += wrapSpan(code.mid(i, j - i), jsonKey ? pal.typeName : pal.stringLit);
            i = j;
            lineStart = false;
            continue;
        }

        if (c.isDigit()) {
            qsizetype j = i + 1;
            while (j < n && (code[j].isLetterOrNumber() || code[j] == QLatin1Char('.') || code[j] == QLatin1Char('_'))) {
                ++j;
            }
            out += wrapSpan(code.mid(i, j - i), pal.numberLit);
            i = j;
            lineStart = false;
            continue;
        }

        if ((lang == QLatin1String("powershell") || lang == QLatin1String("bash")) && c == QLatin1Char('$')) {
            qsizetype j = i + 1;
            while (j < n && (isIdentPart(code[j]) || code[j] == QLatin1Char(':'))) ++j;
            out += wrapSpan(code.mid(i, j - i), pal.typeName);
            i = j;
            lineStart = false;
            continue;
        }

        if (isIdentStart(c)) {
            qsizetype j = i + 1;
            while (j < n && isIdentPart(code[j])) ++j;
            const QString word = code.mid(i, j - i);

            if (isJson && (word == QLatin1String("true") || word == QLatin1String("false") || word == QLatin1String("null"))) {
                out += wrapSpan(word, pal.keyword);
            } else if (keywords.contains(word)) {
                out += wrapSpan(word, pal.keyword);
            } else if (isLikelyTypeName(word)) {
                out += wrapSpan(word, pal.typeName);
            } else {
                qsizetype k = j;
                while (k < n && code[k] == QLatin1Char(' ')) ++k;
                if (k < n && code[k] == QLatin1Char('(')) {
                    out += wrapSpan(word, pal.funcName);
                } else {
                    out += escapeHtml(word);
                }
            }
            i = j;
            lineStart = false;
            continue;
        }

        out += escapeHtml(QString(c));
        lineStart = false;
        ++i;
    }

    return out;
}

QVariantList MarkdownRenderer::parseMarkdownBlocks(const QString &markdown, bool dark)
{
    if (markdown.isEmpty()) return QVariantList{};

    const QByteArray utf8 = markdown.toUtf8();
    Md4cCollector collector(dark);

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
    const QString lang = detectLanguageFromPath(filePath);
    const QString clean = QString(content).replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    return QVariantList{
        QVariantMap{
            {QStringLiteral("kind"), QStringLiteral("code")},
            {QStringLiteral("language"), lang.isEmpty() ? QStringLiteral("text") : lang},
            {QStringLiteral("rawCode"), clean},
            {QStringLiteral("html"), highlightCodeToHtml(clean, lang, dark)},
            {QStringLiteral("fullFile"), true},
        },
    };
}

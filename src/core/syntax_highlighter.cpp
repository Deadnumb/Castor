#include "syntax_highlighter.h"

#include <QFileInfo>
#include <QSet>
#include <QStringList>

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
            QStringLiteral("#12291D"),
            QStringLiteral("#4ADE80"),
            QStringLiteral("#2E151A"),
            QStringLiteral("#FB7185"),
            QStringLiteral("#93C5FD"),
        };
    }
    return SyntaxPalette{
        QStringLiteral("#1F2328"),
        QStringLiteral("#CF222E"),
        QStringLiteral("#0550AE"),
        QStringLiteral("#0A3069"),
        QStringLiteral("#0550AE"),
        QStringLiteral("#6E7781"),
        QStringLiteral("#0550AE"),
        QStringLiteral("#8250DF"),
        QStringLiteral("#ECFDF3"),
        QStringLiteral("#166534"),
        QStringLiteral("#FEF2F2"),
        QStringLiteral("#991B1B"),
        QStringLiteral("#1D4ED8"),
    };
}

QString wrapSpan(const QString &text, const QString &color, bool italic = false)
{
    if (text.isEmpty()) return QString();
    if (italic) {
        return QStringLiteral("<span style=\"color:%1;font-style:italic;\">%2</span>").arg(color, text.toHtmlEscaped());
    }
    return QStringLiteral("<span style=\"color:%1;\">%2</span>").arg(color, text.toHtmlEscaped());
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
    if (l == QLatin1String("md") || l == QLatin1String("markdown")) return QStringLiteral("markdown");
    if (l == QLatin1String("html") || l == QLatin1String("htm") || l == QLatin1String("xml") || l == QLatin1String("svg")) {
        return QStringLiteral("html");
    }
    if (l == QLatin1String("css") || l == QLatin1String("scss") || l == QLatin1String("less")) return QStringLiteral("css");
    if (l == QLatin1String("sql") || l == QLatin1String("sqlite") || l == QLatin1String("postgres") || l == QLatin1String("mysql")) {
        return QStringLiteral("sql");
    }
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
    static const QSet<QString> kSql = {
        QStringLiteral("SELECT"), QStringLiteral("FROM"), QStringLiteral("WHERE"), QStringLiteral("JOIN"),
        QStringLiteral("LEFT"), QStringLiteral("RIGHT"), QStringLiteral("INNER"), QStringLiteral("OUTER"),
        QStringLiteral("FULL"), QStringLiteral("CROSS"), QStringLiteral("ON"), QStringLiteral("AS"),
        QStringLiteral("INSERT"), QStringLiteral("INTO"), QStringLiteral("VALUES"), QStringLiteral("UPDATE"),
        QStringLiteral("SET"), QStringLiteral("DELETE"), QStringLiteral("CREATE"), QStringLiteral("TABLE"),
        QStringLiteral("INDEX"), QStringLiteral("VIEW"), QStringLiteral("DROP"), QStringLiteral("ALTER"),
        QStringLiteral("ADD"), QStringLiteral("COLUMN"), QStringLiteral("PRIMARY"), QStringLiteral("KEY"),
        QStringLiteral("FOREIGN"), QStringLiteral("REFERENCES"), QStringLiteral("NOT"), QStringLiteral("NULL"),
        QStringLiteral("DEFAULT"), QStringLiteral("UNIQUE"), QStringLiteral("GROUP"), QStringLiteral("BY"),
        QStringLiteral("ORDER"), QStringLiteral("ASC"), QStringLiteral("DESC"), QStringLiteral("LIMIT"),
        QStringLiteral("OFFSET"), QStringLiteral("HAVING"), QStringLiteral("AND"), QStringLiteral("OR"),
        QStringLiteral("IN"), QStringLiteral("IS"), QStringLiteral("LIKE"), QStringLiteral("CASE"),
        QStringLiteral("WHEN"), QStringLiteral("THEN"), QStringLiteral("ELSE"), QStringLiteral("END"),
        QStringLiteral("DISTINCT"), QStringLiteral("UNION"), QStringLiteral("ALL"), QStringLiteral("EXISTS"),
        QStringLiteral("BEGIN"), QStringLiteral("COMMIT"), QStringLiteral("ROLLBACK"), QStringLiteral("WITH"),
        QStringLiteral("RETURNING"), QStringLiteral("TRUE"), QStringLiteral("FALSE"),
    };
    static const QSet<QString> kCss = {
        QStringLiteral("important"), QStringLiteral("none"), QStringLiteral("auto"), QStringLiteral("inherit"),
        QStringLiteral("initial"), QStringLiteral("unset"), QStringLiteral("flex"), QStringLiteral("grid"),
        QStringLiteral("block"), QStringLiteral("inline"), QStringLiteral("relative"), QStringLiteral("absolute"),
        QStringLiteral("fixed"), QStringLiteral("sticky"), QStringLiteral("solid"), QStringLiteral("dashed"),
        QStringLiteral("transparent"), QStringLiteral("center"), QStringLiteral("hidden"), QStringLiteral("visible"),
    };
    static const QSet<QString> kYaml = {
        QStringLiteral("true"), QStringLiteral("false"), QStringLiteral("null"), QStringLiteral("yes"),
        QStringLiteral("no"), QStringLiteral("on"), QStringLiteral("off"),
    };
    static const QSet<QString> kEmpty;

    if (lang == QLatin1String("cpp")) return kCpp;
    if (lang == QLatin1String("ts") || lang == QLatin1String("qml")) return kTsQml;
    if (lang == QLatin1String("python")) return kPython;
    if (lang == QLatin1String("rust") || lang == QLatin1String("go")) return kRustGo;
    if (lang == QLatin1String("powershell") || lang == QLatin1String("bash")) return kShell;
    if (lang == QLatin1String("lua")) return kLua;
    if (lang == QLatin1String("sql")) return kSql;
    if (lang == QLatin1String("css")) return kCss;
    if (lang == QLatin1String("yaml")) return kYaml;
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
                       .arg(pal.diffAddBg, pal.diffAddFg, line.toHtmlEscaped());
        } else if (line.startsWith(QLatin1Char('-')) && !line.startsWith(QStringLiteral("---"))) {
            out += QStringLiteral("<span style=\"background:%1;color:%2;\">%3</span>")
                       .arg(pal.diffDelBg, pal.diffDelFg, line.toHtmlEscaped());
        } else {
            out += line.toHtmlEscaped();
        }
        if (i + 1 < lines.size()) out += QLatin1Char('\n');
    }
    return out;
}

QString highlightHtml(const QString &code, const SyntaxPalette &pal)
{
    QString out;
    out.reserve(code.size() * 2);
    const qsizetype n = code.size();
    qsizetype i = 0;

    while (i < n) {
        if (code[i] == QLatin1Char('\r')) {
            ++i;
            continue;
        }
        if (code[i] == QLatin1Char('<') && i + 3 < n && code.mid(i, 4) == QLatin1String("<!--")) {
            const qsizetype end = code.indexOf(QLatin1String("-->"), i + 4);
            const qsizetype j = (end >= 0) ? (end + 3) : n;
            out += wrapSpan(code.mid(i, j - i), pal.comment, true);
            i = j;
            continue;
        }
        if (code[i] == QLatin1Char('<')) {
            out += QStringLiteral("&lt;");
            ++i;
            if (i < n && (code[i] == QLatin1Char('/') || code[i] == QLatin1Char('!') || code[i] == QLatin1Char('?'))) {
                out += QString(code[i]).toHtmlEscaped();
                ++i;
            }
            const qsizetype tagStart = i;
            while (i < n && (code[i].isLetterOrNumber() || code[i] == QLatin1Char('-') || code[i] == QLatin1Char(':') || code[i] == QLatin1Char('_'))) {
                ++i;
            }
            if (i > tagStart) {
                out += wrapSpan(code.mid(tagStart, i - tagStart), pal.keyword);
            }
            while (i < n && code[i] != QLatin1Char('>')) {
                const QChar c = code[i];
                if (c == QLatin1Char('\r')) {
                    ++i;
                    continue;
                }
                if (c == QLatin1Char('"') || c == QLatin1Char('\'')) {
                    const QChar q = c;
                    qsizetype j = i + 1;
                    while (j < n && code[j] != q) ++j;
                    if (j < n) ++j;
                    out += wrapSpan(code.mid(i, j - i), pal.stringLit);
                    i = j;
                    continue;
                }
                if (c.isLetter() || c == QLatin1Char('_') || c == QLatin1Char(':')) {
                    qsizetype j = i + 1;
                    while (j < n && (code[j].isLetterOrNumber() || code[j] == QLatin1Char('-') || code[j] == QLatin1Char(':') || code[j] == QLatin1Char('_'))) {
                        ++j;
                    }
                    out += wrapSpan(code.mid(i, j - i), pal.typeName);
                    i = j;
                    continue;
                }
                out += QString(c).toHtmlEscaped();
                ++i;
            }
            if (i < n && code[i] == QLatin1Char('>')) {
                out += QStringLiteral("&gt;");
                ++i;
            }
            continue;
        }
        out += QString(code[i]).toHtmlEscaped();
        ++i;
    }
    return out;
}

QString highlightMarkdown(const QString &code, const SyntaxPalette &pal)
{
    const QStringList lines = code.split(QLatin1Char('\n'));
    QString out;
    out.reserve(code.size() * 2);

    for (int idx = 0; idx < lines.size(); ++idx) {
        QString line = lines[idx];
        if (line.endsWith(QLatin1Char('\r'))) line.chop(1);
        const QString trimmed = line.trimmed();

        if (trimmed.startsWith(QLatin1String("```")) || trimmed.startsWith(QLatin1String("~~~"))) {
            out += wrapSpan(line, pal.preproc);
        } else if (trimmed.startsWith(QLatin1Char('#'))) {
            out += wrapSpan(line, pal.keyword);
        } else if (trimmed.startsWith(QLatin1Char('>'))) {
            out += wrapSpan(line, pal.comment, true);
        } else {
            const qsizetype n = line.size();
            qsizetype i = 0;
            while (i < n) {
                if (line[i] == QLatin1Char('`')) {
                    qsizetype j = i + 1;
                    while (j < n && line[j] != QLatin1Char('`')) ++j;
                    if (j < n) ++j;
                    out += wrapSpan(line.mid(i, j - i), pal.typeName);
                    i = j;
                    continue;
                }
                if (line[i] == QLatin1Char('[') || line[i] == QLatin1Char(']')) {
                    out += wrapSpan(QString(line[i]), pal.keyword);
                    ++i;
                    continue;
                }
                out += QString(line[i]).toHtmlEscaped();
                ++i;
            }
        }
        if (idx + 1 < lines.size()) out += QLatin1Char('\n');
    }
    return out;
}

} // namespace

QString SyntaxHighlighter::normalizeLanguage(const QString &language)
{
    return normalizeLang(language);
}

QString SyntaxHighlighter::detectLanguageFromPath(const QString &filePath)
{
    const QFileInfo fi(filePath);
    const QString name = fi.fileName().toLower();
    if (name == QLatin1String("xmake.lua")) return QStringLiteral("lua");
    return normalizeLang(fi.suffix().toLower());
}

QString SyntaxHighlighter::highlightToHtml(const QString &code, const QString &language, bool dark)
{
    const SyntaxPalette pal = paletteFor(dark);
    const QString lang = normalizeLang(language);

    if (lang == QLatin1String("diff")) {
        return highlightDiff(code, pal);
    }
    if (lang == QLatin1String("html")) {
        return highlightHtml(code, pal);
    }
    if (lang == QLatin1String("markdown")) {
        return highlightMarkdown(code, pal);
    }

    const QSet<QString> &keywords = keywordsFor(lang);
    const bool isSql = (lang == QLatin1String("sql"));
    const bool isCss = (lang == QLatin1String("css"));
    const bool isYaml = (lang == QLatin1String("yaml"));
    const bool isJson = (lang == QLatin1String("json"));
    const bool hashComments = (lang == QLatin1String("python") || lang == QLatin1String("bash") ||
                               lang == QLatin1String("powershell") || isYaml);
    const bool dashComments = (lang == QLatin1String("lua") || isSql);
    const bool slashLineComments = !hashComments && !dashComments && !isJson && !isCss;
    const bool slashBlockComments = !hashComments && !isJson;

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

        if (isCss && c == QLatin1Char('@')) {
            qsizetype j = i + 1;
            while (j < n && (code[j].isLetterOrNumber() || code[j] == QLatin1Char('-'))) ++j;
            out += wrapSpan(code.mid(i, j - i), pal.preproc);
            i = j;
            lineStart = false;
            continue;
        }

        if (isCss && c == QLatin1Char('#') && i + 1 < n && code[i + 1].isLetterOrNumber()) {
            qsizetype j = i + 1;
            while (j < n && (code[j].isLetterOrNumber() || code[j] == QLatin1Char('-'))) ++j;
            out += wrapSpan(code.mid(i, j - i), pal.numberLit);
            i = j;
            lineStart = false;
            continue;
        }

        if ((slashLineComments && c == QLatin1Char('/') && i + 1 < n && code[i + 1] == QLatin1Char('/')) ||
            (hashComments && c == QLatin1Char('#')) ||
            (dashComments && c == QLatin1Char('-') && i + 1 < n && code[i + 1] == QLatin1Char('-'))) {
            qsizetype j = i;
            while (j < n && code[j] != QLatin1Char('\n')) ++j;
            out += wrapSpan(code.mid(i, j - i), pal.comment, true);
            i = j;
            lineStart = false;
            continue;
        }

        if (slashBlockComments && c == QLatin1Char('/') && i + 1 < n && code[i + 1] == QLatin1Char('*')) {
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
            while (j < n && (isIdentPart(code[j]) || ((isCss || isYaml) && code[j] == QLatin1Char('-')))) ++j;
            const QString word = code.mid(i, j - i);

            bool keyProp = false;
            if (isCss || (isYaml && lineStart)) {
                qsizetype k = j;
                while (k < n && (code[k] == QLatin1Char(' ') || code[k] == QLatin1Char('\t'))) ++k;
                if (k < n && code[k] == QLatin1Char(':')) keyProp = true;
            }

            if (isJson && (word == QLatin1String("true") || word == QLatin1String("false") || word == QLatin1String("null"))) {
                out += wrapSpan(word, pal.keyword);
            } else if (keyProp) {
                out += wrapSpan(word, pal.typeName);
            } else if (isSql ? keywords.contains(word.toUpper()) : keywords.contains(word)) {
                out += wrapSpan(word, pal.keyword);
            } else if (!isCss && !isYaml && !isSql && isLikelyTypeName(word)) {
                out += wrapSpan(word, pal.typeName);
            } else {
                qsizetype k = j;
                while (k < n && code[k] == QLatin1Char(' ')) ++k;
                if (k < n && code[k] == QLatin1Char('(')) {
                    out += wrapSpan(word, pal.funcName);
                } else {
                    out += word.toHtmlEscaped();
                }
            }
            i = j;
            lineStart = false;
            continue;
        }

        out += QString(c).toHtmlEscaped();
        lineStart = false;
        ++i;
    }

    return out;
}

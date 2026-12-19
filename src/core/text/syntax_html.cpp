#include "core/text/syntax_html.h"

#include <QByteArray>

#include <algorithm>
#include <string>

namespace castor::text {

namespace {

QString escapeUtf8Slice(std::string_view slice, bool expandTabs) {
    if (slice.empty())
        return QString();
    QString escaped =
        QString::fromUtf8(slice.data(), static_cast<int>(slice.size())).toHtmlEscaped();
    if (expandTabs && escaped.contains(QLatin1Char('\t')))
        escaped.replace(QLatin1Char('\t'), QStringLiteral("    "));
    return escaped;
}

QString wrapPreSpan(const QString &inner) {
    if (inner.isEmpty())
        return QString();
    return QStringLiteral("<span style=\"white-space:pre;\">%1</span>").arg(inner);
}

} // namespace

SyntaxPalette SyntaxPalette::forTheme(bool dark) {
    if (dark) {
        return SyntaxPalette{
            QStringLiteral("#E2E8F0"),
            QStringLiteral("#C792EA"),
            QStringLiteral("#7DD3FC"),
            QStringLiteral("#A5E075"),
            QStringLiteral("#F78C6C"),
            QStringLiteral("#6B7A90"),
            QStringLiteral("#82AAFF"),
            QStringLiteral("#89DDFF"),
            QStringLiteral("#93C5FD"),
            QStringLiteral("#FBBF24"),
            QString(),
        };
    }
    return SyntaxPalette{
        QStringLiteral("#1F2328"),
        QStringLiteral("#CF222E"),
        QStringLiteral("#0550AE"),
        QStringLiteral("#0A3069"),
        QStringLiteral("#0550AE"),
        QStringLiteral("#6E7781"),
        QStringLiteral("#8250DF"),
        QStringLiteral("#1F2328"),
        QStringLiteral("#0550AE"),
        QStringLiteral("#953800"),
        QString(),
    };
}

SyntaxPalette SyntaxPalette::fromVariantMap(const QVariantMap &colors) {
    auto readColor = [&](const char *key) -> QString {
        const auto it = colors.constFind(QLatin1String(key));
        return (it != colors.constEnd()) ? it.value().toString() : QString();
    };
    return SyntaxPalette{
        readColor("text"),     readColor("keyword"),     readColor("type"),
        readColor("string"),   readColor("number"),      readColor("comment"),
        readColor("function"), readColor("operator"),    readColor("property"),
        readColor("constant"), readColor("punctuation"),
    };
}

QString SyntaxPalette::colorFor(TokenKind kind) const {
    switch (kind) {
    case TokenKind::Keyword:
        return keyword;
    case TokenKind::Type:
        return type;
    case TokenKind::String:
        return string;
    case TokenKind::Number:
        return number;
    case TokenKind::Comment:
        return comment;
    case TokenKind::Function:
        return function;
    case TokenKind::Operator:
        return op;
    case TokenKind::Property:
        return property;
    case TokenKind::Constant:
        return constant;
    case TokenKind::Punctuation:
        return punctuation;
    case TokenKind::Plain:
    default:
        return QString();
    }
}

QString formatHighlightedLineHtml(std::string_view utf8Line,
                                  const std::vector<HighlightSpan> &spans,
                                  const SyntaxPalette &palette, const SyntaxHtmlOptions &options) {
    if (utf8Line.empty())
        return QString();

    QString out;
    out.reserve(static_cast<qsizetype>(utf8Line.size() * 2));
    std::size_t cursor = 0;

    for (const HighlightSpan &span : spans) {
        if (span.startCol > utf8Line.size())
            break;
        const std::size_t s = span.startCol;
        const std::size_t e = std::min(span.endCol, utf8Line.size());
        if (e <= s)
            continue;
        if (s > cursor)
            out += escapeUtf8Slice(utf8Line.substr(cursor, s - cursor), options.expandTabsToSpaces);

        const QString color = palette.colorFor(span.kind);
        const QString escaped =
            escapeUtf8Slice(utf8Line.substr(s, e - s), options.expandTabsToSpaces);
        if (color.isEmpty()) {
            out += escaped;
        } else if (span.kind == TokenKind::Comment) {
            out += QStringLiteral("<span style=\"color:%1;font-style:italic;\">%2</span>")
                       .arg(color, escaped);
        } else {
            out += QStringLiteral("<span style=\"color:%1;\">%2</span>").arg(color, escaped);
        }
        cursor = e;
    }

    if (cursor < utf8Line.size())
        out += escapeUtf8Slice(utf8Line.substr(cursor), options.expandTabsToSpaces);

    return options.wrapWhiteSpacePre ? wrapPreSpan(out) : out;
}

QString highlightSnippetToHtml(const QString &code, const QString &language, bool dark,
                               const SyntaxHtmlOptions &options) {
    QString normalized = code;
    normalized.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    const QByteArray utf8 = normalized.toUtf8();
    const std::string_view src(utf8.constData(), static_cast<std::size_t>(utf8.size()));

    thread_local TreeSitterHighlighter highlighter;
    const std::string normLang = TreeSitterHighlighter::normalizeLanguage(language.toStdString());
    if (!highlighter.parse(normLang, src)) {
        QString escaped = normalized.toHtmlEscaped();
        if (options.expandTabsToSpaces && escaped.contains(QLatin1Char('\t')))
            escaped.replace(QLatin1Char('\t'), QStringLiteral("    "));
        return options.wrapWhiteSpacePre ? wrapPreSpan(escaped) : escaped;
    }

    const SyntaxPalette palette = SyntaxPalette::forTheme(dark);
    const SyntaxHtmlOptions lineOpts{options.expandTabsToSpaces, false};

    QString out;
    out.reserve(normalized.size() * 2);

    std::size_t lineStart = 0;
    std::size_t lineIndex = 0;
    while (lineStart <= src.size()) {
        const std::size_t nlPos = src.find('\n', lineStart);
        const bool hasNewline = (nlPos != std::string_view::npos);
        const std::size_t lineEnd = hasNewline ? nlPos : src.size();
        const std::string_view line = src.substr(lineStart, lineEnd - lineStart);

        out += formatHighlightedLineHtml(line, highlighter.highlightLine(lineIndex, line.size()),
                                         palette, lineOpts);
        if (!hasNewline)
            break;
        out += QLatin1Char('\n');
        lineStart = nlPos + 1;
        ++lineIndex;
    }

    return options.wrapWhiteSpacePre ? wrapPreSpan(out) : out;
}

} // namespace castor::text

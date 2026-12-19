#pragma once

#include "core/text/treesitter_highlighter.h"

#include <QString>
#include <QVariantMap>

#include <string_view>
#include <vector>

namespace castor::text {

struct SyntaxPalette {
    QString text;
    QString keyword;
    QString type;
    QString string;
    QString number;
    QString comment;
    QString function;
    QString op;
    QString property;
    QString constant;
    QString punctuation;

    static SyntaxPalette forTheme(bool dark);
    static SyntaxPalette fromVariantMap(const QVariantMap &colors);
    QString colorFor(TokenKind kind) const;
};

struct SyntaxHtmlOptions {
    bool expandTabsToSpaces = false;
    bool wrapWhiteSpacePre = false;
};

/** Serializes a single UTF-8 source line and its semantic spans into inline HTML. */
QString formatHighlightedLineHtml(std::string_view utf8Line,
                                  const std::vector<HighlightSpan> &spans,
                                  const SyntaxPalette &palette,
                                  const SyntaxHtmlOptions &options = {});

/** Highlights a source snippet into inline HTML using a reusable thread-local parser. */
QString highlightSnippetToHtml(const QString &code, const QString &language, bool dark,
                               const SyntaxHtmlOptions &options = {});

} // namespace castor::text

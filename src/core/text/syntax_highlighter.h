#pragma once

#include <QString>

/**
 * Lightweight lexical syntax highlighter that emits theme-aware inline HTML
 * spans for Qt RichText code blocks and unified diffs.
 */
class SyntaxHighlighter {
public:
    /** Normalizes a language tag or file extension alias into a canonical key. */
    static QString normalizeLanguage(const QString &language);

    /** Detects a normalized language key from a file path or filename. */
    static QString detectLanguageFromPath(const QString &filePath);

    /** Tokenizes source code or unified diffs into inline HTML for light or dark themes. */
    static QString highlightToHtml(const QString &code, const QString &language, bool dark);
};

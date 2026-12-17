#pragma once

#include <QString>
#include <QVariantList>

/**
 * CommonMark and GFM Markdown parser (backed by md4c) plus source-file block
 * formatter producing QVariantMap blocks for MarkdownBlockList.qml.
 */
class MarkdownRenderer {
public:
    /** Forwards to SyntaxHighlighter::detectLanguageFromPath for API compatibility. */
    static QString detectLanguageFromPath(const QString &filePath);

    /** Forwards to SyntaxHighlighter::highlightToHtml for API compatibility. */
    static QString highlightCodeToHtml(const QString &code, const QString &language, bool dark);

    /**
     * Parses Markdown into renderable QML block maps (heading, paragraph, code,
     * diff, quote, list, table, rule, image). Relative image paths resolve against baseDir.
     */
    static QVariantList parseMarkdownBlocks(const QString &markdown,
                                            bool dark,
                                            const QString &baseDir = QString());

    /** Wraps a full source file into a single syntax-highlighted code block. */
    static QVariantList renderSourceCodeBlocks(const QString &filePath,
                                               const QString &content,
                                               bool dark);
};

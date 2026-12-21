#pragma once

#include <QString>
#include <QVariantList>

/**
 * CommonMark and GFM Markdown parser (backed by md4c) plus source-file block
 * formatter producing QVariantMap blocks for MarkdownBlockList.qml.
 */
class MarkdownRenderer {
public:
    /** Detects a canonical language ID from a file path via TreeSitterHighlighter. */
    static QString detectLanguageFromPath(const QString &filePath);

    /**
     * Parses Markdown into renderable QML block maps (heading, paragraph, code,
     * diff, quote, list, table, rule, image). Relative image paths resolve against baseDir.
     */
    static QVariantList parseMarkdownBlocks(const QString &markdown,
                                            bool dark,
                                            const QString &baseDir = QString());

    /**
     * Coalesces consecutive prose blocks into rich-text "prose" display units
     * and assigns stable unitId values starting at baseUnitId.
     */
    static QVariantList buildDisplayUnits(const QVariantList &rawBlocks,
                                          bool compact,
                                          bool dark,
                                          int baseUnitId = 1000);

    /** Wraps a full source file into a single syntax-highlighted code block. */
    static QVariantList renderSourceCodeBlocks(const QString &filePath,
                                               const QString &content,
                                               bool dark);
};

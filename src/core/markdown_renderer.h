#pragma once

#include <QString>
#include <QVariantList>

class MarkdownRenderer {
public:
    static QString detectLanguageFromPath(const QString &filePath);
    static QString highlightCodeToHtml(const QString &code, const QString &language, bool dark);
    static QVariantList parseMarkdownBlocks(const QString &markdown, bool dark);
    static QVariantList renderSourceCodeBlocks(const QString &filePath, const QString &content, bool dark);
};

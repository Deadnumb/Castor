#pragma once

#include <QString>
#include <QVariantMap>

namespace MarkdownHelpers {

/**
 * Resolves a Markdown image src against baseDir. Allows http/https, qrc, and
 * data:image URLs verbatim; rejects protocol-relative, UNC, and unsupported
 * schemes; restricts local and file:// paths strictly within canonical baseDir.
 */
QString resolveImageSource(const QString &rawSrc, const QString &baseDir);

/**
 * Extracts GitHub alert callout tokens ([!NOTE], [!TIP], [!IMPORTANT],
 * [!WARNING], [!CAUTION]) from the first paragraph of a quote HTML buffer,
 * stripping the marker token and normalizing leading whitespace/margins.
 */
bool extractQuoteCallout(QString &html, QString &outType, QString &outTitle);

/**
 * Splits unified diff text into typed lines (add/del/hunk/ctx) with line counters
 * for native edge-to-edge QML diff rendering.
 */
QVariantMap buildDiffBlock(const QString &rawCode, const QString &language, bool fullFile = false);

/**
 * Ensures GFM tables preceded immediately by a non-blank paragraph line are
 * separated by a blank line outside fenced code blocks so md4c parses them.
 */
QString preprocessMarkdownForTables(const QString &markdown);

/**
 * Replaces a leading callout marker line in quote plain text with calloutTitle,
 * preserving any following body text cleanly.
 */
QString formatCalloutPlainText(const QString &plainText, const QString &calloutTitle);

} // namespace MarkdownHelpers

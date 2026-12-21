#pragma once

#include <QVariantList>

namespace castor::text {

/**
 * Coalesces consecutive prose Markdown blocks (heading, paragraph, list, plain
 * non-callout quote, rule) into single rich-text "prose" display units and
 * assigns monotonic stable unitId values starting at baseUnitId.
 *
 * Headings emit relative font-size percentages so merged rich text scales
 * automatically with the host TextEdit pixel size.
 */
QVariantList buildMarkdownDisplayUnits(const QVariantList &rawBlocks,
                                       bool compact,
                                       bool dark,
                                       int baseUnitId = 1000);

} // namespace castor::text

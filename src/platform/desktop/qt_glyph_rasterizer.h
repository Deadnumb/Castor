#pragma once

#include "app/terminal/glyph_rasterizer.h"

#include <QFont>
#include <QString>

/**
 * Cross-platform Qt-based glyph rasterizer used as the default non-Windows
 * backend and as a runtime fallback on Windows for color emoji or unsupported glyphs.
 */
class QtGlyphRasterizer final : public GlyphRasterizer {
public:
    QtGlyphRasterizer();
    ~QtGlyphRasterizer() override = default;

    void configure(const QString &family, int fontPx, int fontWeight,
                   qreal dpr, qreal cellW, qreal cellH, qreal baseline) override;

    GlyphRasterResult rasterize(const QString &text, char32_t primaryCp,
                                bool bold, bool italic, int cellSpan) override;

private:
    QString m_family = QStringLiteral("Cascadia Mono");
    int m_fontPx = 13;
    int m_fontWeight = QFont::Normal;
    qreal m_dpr = 1.0;
    qreal m_cellW = 8.0;
    qreal m_cellH = 18.0;
    qreal m_baseline = 14.0;
};

#pragma once

#include <QImage>
#include <QString>
#include <QtGlobal>
#include <cstdint>
#include <memory>

/**
 * Physical-pixel bitmap produced by a GlyphRasterizer backend for packing
 * into the GPU terminal glyph atlas.
 */
struct GlyphRasterResult {
    int width = 0;
    int height = 0;
    int offsetX = 0;            // Physical pixel offset relative to cell origin (left)
    int offsetY = 0;            // Physical pixel offset relative to cell origin (top)
    bool isSubpixelRgb = false; // R/G/B hold per-channel LCD coverage 0..255; A holds max coverage
    bool isColorBgra = false;   // Full-color glyph (e.g. color emoji), premultiplied RGBA8888
    QImage image;               // Format_RGBA8888 or Format_RGBA8888_Premultiplied
};

/**
 * Platform-agnostic terminal glyph rasterization contract separating CPU font
 * shaping/rasterization from TerminalSGNode's GPU atlas packing and batching.
 */
class GlyphRasterizer {
public:
    virtual ~GlyphRasterizer() = default;

    virtual void configure(const QString &family, int fontPx, int fontWeight,
                           qreal dpr, qreal cellW, qreal cellH, qreal baseline) = 0;

    virtual GlyphRasterResult rasterize(const QString &text, char32_t primaryCp,
                                        bool bold, bool italic, int cellSpan) = 0;

    static std::unique_ptr<GlyphRasterizer> createPlatformRasterizer();

    static bool isProceduralPowerline(char32_t cp) noexcept
    {
        return cp >= 0xE0B0 && cp <= 0xE0B7;
    }

    static bool isNerdFontPua(char32_t cp) noexcept
    {
        return (cp >= 0xE000 && cp <= 0xF8FF) || (cp >= 0xF0000 && cp <= 0xFFFFD);
    }

    // Crisp procedural vector caps for Powerline separators (0xE0B0..0xE0B7) at exact physical cell size.
    static GlyphRasterResult rasterizeProceduralPowerline(char32_t cp, qreal physW, qreal physH);
};

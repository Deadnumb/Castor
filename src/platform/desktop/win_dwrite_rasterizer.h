#pragma once

#include <QtGlobal>

#ifdef Q_OS_WIN

#include "app/terminal/glyph_rasterizer.h"

#include <memory>

/**
 * Windows native DirectWrite ClearType glyph rasterizer producing 3-channel
 * RGB LCD subpixel coverage bitmaps (DWRITE_RENDERING_MODE_CLEARTYPE_NATURAL_SYMMETRIC
 * + DWRITE_TEXTURE_CLEARTYPE_3x1), with automatic fallback to QtGlyphRasterizer
 * for color emoji and unsupported runs.
 */
class WinDWriteRasterizer final : public GlyphRasterizer {
public:
    WinDWriteRasterizer();
    ~WinDWriteRasterizer() override;

    WinDWriteRasterizer(const WinDWriteRasterizer &) = delete;
    WinDWriteRasterizer &operator=(const WinDWriteRasterizer &) = delete;

    bool isValid() const noexcept;

    void configure(const QString &family, int fontPx, int fontWeight,
                   qreal dpr, qreal cellW, qreal cellH, qreal baseline) override;

    GlyphRasterResult rasterize(const QString &text, char32_t primaryCp,
                                bool bold, bool italic, int cellSpan) override;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

#endif // Q_OS_WIN

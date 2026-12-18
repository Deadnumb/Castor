#pragma once

#include "glyph_rasterizer.h"
#include "terminal_buffer.h"

#include <QColor>
#include <QFont>
#include <QImage>
#include <QPoint>
#include <QSGGeometry>
#include <QSGNode>
#include <QString>
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <vector>

class GlyphAtlasMaterial;
class QQuickWindow;
class QSGGeometryNode;
class QSGTexture;

/**
 * Per-frame UI and typography parameters passed from TerminalItem to
 * TerminalSGNode during QQuickItem::updatePaintNode().
 */
struct TerminalFrameState {
    QString fontFamily;
    int fontSize = 13;
    int fontWeight = QFont::Normal;
    qreal cellW = 8.0;
    qreal cellH = 18.0;
    qreal baseline = 14.0;
    qreal padX = 12.0;
    qreal padY = 8.0;
    qreal itemWidth = 0.0;
    qreal itemHeight = 0.0;
    QColor defaultFg;
    QColor cursorColor;
    QString cursorShape;
    bool hasFocus = false;
    bool cursorBlinkOn = true;
    bool hasSelection = false;
    QPoint selStart{-1, -1};
    QPoint selEnd{-1, -1};
    QString preeditText;
    QColor defaultBg = QColor(0x13, 0x15, 0x1A);
};

/**
 * Scene-graph-owned 2-draw-call GPU terminal renderer.
 *
 * Child draw batches:
 *   1. m_bgNode: cell backgrounds, selection highlight, cursor, underlines,
 *      strikethroughs, IME preedit box, and scrollback indicator thumb using
 *      QSGVertexColorMaterial (premultiplied RGBA).
 *   2. m_glyphNode: all terminal glyphs in one indexed triangle batch backed
 *      by a dynamically grown (512 -> 1024 -> 2048) shelf-packed RGBA8888
 *      glyph atlas and a custom QSGMaterialShader loading
 *      :/shaders/glyph.{vert,frag}.qsb with ClearType RGB subpixel blending.
 *
 * Threading: owned and mutated exclusively on the Qt Quick render thread.
 */
class TerminalSGNode final : public QSGNode {
public:
    static constexpr int kInitialAtlasSize = 512;
    static constexpr int kMaxAtlasSize = 2048;

    struct GlyphVertex {
        float x, y;
        float u, v;
        float fgR, fgG, fgB, fgA;
        float bgR, bgG, bgB, bgA;
        float mode;
    };

    TerminalSGNode();
    ~TerminalSGNode() override;

    TerminalSGNode(const TerminalSGNode &) = delete;
    TerminalSGNode &operator=(const TerminalSGNode &) = delete;

    void syncFrame(QQuickWindow *win, const TermRenderSnapshot &snap, const TerminalFrameState &state);

private:
    struct GlyphKey {
        char32_t cp = 0;
        uint8_t style = 0; // bit 0 = bold, bit 1 = italic, bit 2 = double-width
        QString grapheme;  // empty for single-codepoint cells

        bool operator==(const GlyphKey &o) const noexcept
        {
            return cp == o.cp && style == o.style && grapheme == o.grapheme;
        }
    };

    struct GlyphKeyHash {
        size_t operator()(const GlyphKey &k) const noexcept
        {
            size_t h = (static_cast<size_t>(k.cp) * 2654435761u) ^ (static_cast<size_t>(k.style) << 24);
            if (!k.grapheme.isEmpty()) {
                h ^= static_cast<size_t>(qHash(k.grapheme)) + 0x9e3779b9u + (h << 6) + (h >> 2);
            }
            return h;
        }
    };

    struct GlyphEntry {
        float u0 = 0.0f;
        float v0 = 0.0f;
        float u1 = 0.0f;
        float v1 = 0.0f;
        float drawW = 0.0f;
        float drawH = 0.0f;
        float offsetX = 0.0f;
        float offsetY = 0.0f;
        float mode = 0.0f; // 0 = grayscale/Powerline, 1 = ClearType RGB, 2 = color glyph
        bool empty = false;
    };

    void ensureAtlasParams(const QString &family, int fontPx, int fontWeight,
                           qreal dpr, qreal cellW, qreal cellH, qreal baseline);
    void resetAtlas(const QString &family, int fontPx, int fontWeight,
                    qreal dpr, qreal cellW, qreal cellH, qreal baseline);
    void growAtlas(int targetSize);
    void blitToAtlas(const QImage &src, int dstX, int dstY);
    const GlyphEntry &getOrRasterize(const QString &grapheme, char32_t cp,
                                     bool bold, bool italic, int cellSpan);
    void syncAtlasTexture(QQuickWindow *win);

    QSGGeometryNode *m_bgNode = nullptr;
    QSGGeometryNode *m_glyphNode = nullptr;
    GlyphAtlasMaterial *m_glyphMaterial = nullptr;
    QSGTexture *m_atlasTexture = nullptr;
    std::unique_ptr<GlyphRasterizer> m_rasterizer;

    QImage m_atlasImage;
    int m_atlasSize = kInitialAtlasSize;
    std::unordered_map<GlyphKey, GlyphEntry, GlyphKeyHash> m_entries;
    QString m_cachedFamily;
    int m_cachedFontPx = 13;
    int m_cachedFontWeight = QFont::Normal;
    qreal m_cachedDpr = 1.0;
    qreal m_cachedCellW = 8.0;
    qreal m_cachedCellH = 18.0;
    qreal m_cachedBaseline = 14.0;
    int m_penX = 1;
    int m_penY = 1;
    int m_shelfH = 0;
    bool m_atlasDirty = true;
    quint64 m_atlasGeneration = 0;

    // Reused render-thread geometry buffers to avoid per-frame heap allocations at 120 Hz.
    std::vector<QSGGeometry::ColoredPoint2D> m_bgVerts;
    std::vector<uint32_t> m_bgIndices;
    std::vector<GlyphVertex> m_glyphVerts;
    std::vector<uint32_t> m_glyphIndices;
};

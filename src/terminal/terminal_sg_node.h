#pragma once

#include "terminal_buffer.h"

#include <QColor>
#include <QFont>
#include <QImage>
#include <QPoint>
#include <QSGNode>
#include <QString>
#include <cstdint>
#include <unordered_map>

class GlyphAtlasMaterial;
class QPainter;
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
};

/**
 * Scene-graph-owned 2-draw-call GPU terminal renderer.
 *
 * Child draw batches:
 *   1. m_bgNode: cell backgrounds, selection highlight, cursor, underlines,
 *      strikethroughs, IME preedit box, and scrollback indicator thumb using
 *      QSGVertexColorMaterial (premultiplied RGBA).
 *   2. m_glyphNode: all terminal glyphs in one indexed triangle batch backed
 *      by a shelf-packed RGBA8888 premultiplied glyph atlas and a custom
 *      QSGMaterialShader loading :/shaders/glyph.{vert,frag}.qsb.
 *
 * Threading: owned and mutated exclusively on the Qt Quick render thread.
 */
class TerminalSGNode final : public QSGNode {
public:
    static constexpr int kAtlasSize = 2048;

    TerminalSGNode();
    ~TerminalSGNode() override;

    TerminalSGNode(const TerminalSGNode &) = delete;
    TerminalSGNode &operator=(const TerminalSGNode &) = delete;

    void syncFrame(QQuickWindow *win, const TermRenderSnapshot &snap, const TerminalFrameState &state);

private:
    struct GlyphKey {
        char32_t cp;
        uint8_t style; // bit 0 = bold, bit 1 = italic, bit 2 = double-width
        bool operator==(const GlyphKey &o) const noexcept { return cp == o.cp && style == o.style; }
    };

    struct GlyphKeyHash {
        size_t operator()(const GlyphKey &k) const noexcept {
            return (static_cast<size_t>(k.cp) * 2654435761u) ^ (static_cast<size_t>(k.style) << 24);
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
    };

    void ensureAtlasParams(const QString &family, int fontPx, int fontWeight,
                           qreal dpr, qreal cellW, qreal cellH, qreal baseline);
    void resetAtlas(const QString &family, int fontPx, int fontWeight,
                    qreal dpr, qreal cellW, qreal cellH, qreal baseline);
    const GlyphEntry &getOrRasterize(char32_t cp, bool bold, bool italic, int cellSpan);
    void syncAtlasTexture(QQuickWindow *win);

    static bool isProceduralPowerline(char32_t cp) noexcept;
    static bool isNerdFontPua(char32_t cp) noexcept;
    static void drawProceduralPowerline(QPainter &painter, char32_t cp, qreal x, qreal y, qreal w, qreal h);

    QSGGeometryNode *m_bgNode = nullptr;
    QSGGeometryNode *m_glyphNode = nullptr;
    GlyphAtlasMaterial *m_glyphMaterial = nullptr;
    QSGTexture *m_atlasTexture = nullptr;

    QImage m_atlasImage;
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
    quint64 m_evictionCount = 0;
};
